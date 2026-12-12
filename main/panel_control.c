#include "panel_control.h"
#include "panel_tank.h"
#include "panel_room.h"
#include "panel_mqtt_broker.h"
#include "panel_time.h"
#include "panel_master.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static bool tank_control_enabled;
static struct {
    enum { CV_IDLE, CV_QUEUED, CV_WAITING } phase;
    bool available;
    panel_cv_action_t action;
    int value, source_mode;
    bool owned, function_command, tank_function;
    panel_hm_field_t field;
    const char *command;
    uint64_t revision, deadline, mqtt_generation, master_generation, goal_revision;
    char message[128];
} request;

static struct {
    bool active, tank, automatic;
    int mode, power, source_mode, source_power, demand;
    uint64_t mqtt_generation, master_generation, room_configuration;
} function_change;
static bool cv_manual_paused, room_power_off_owned;
static uint64_t room_power_session, room_power_master;
static bool start_function(bool tank, bool enabled, const panel_hm_snapshot_t *view,
                           bool automatic, uint64_t configuration);
static void prepare_function_change(const panel_hm_snapshot_t *view);
static int mode_class(int mode) { return mode == 7 ? 2 : mode == 8 ? 6 : mode; }

/* One latest user edit, never a queue of intermediate curve commands. */
#define CURVE_SETTLE_MS 400
static struct {
    bool known, pending;
    int desired;
    uint64_t mqtt_generation, edited_ms;
} curve_edit;
static struct {
    bool known, pending, failed;
    int desired;
    uint64_t mqtt_generation, edited_ms;
} tank_edit;

/* Last evaluated demand only: feedback and repeated same-side readings must
 * never resend an automatic command, including after a confirmation timeout. */
static struct {
    bool evaluated, attempted;
    int desired;
    uint64_t configuration, mqtt_generation, master_generation;
} room_decision;

/* Pump target and persistent UI goal are deliberately independent. */
static struct {
    bool initialized, heating, attempted;
    int attempted_target;
    uint64_t mqtt_generation, master_generation, goal_revision;
} tank_control;
static uint64_t last_goal_revision, goal_retry_ms, observed_goal_revision, goal_edited_ms;
static bool restore_goal;
static struct {
    bool known; int target;
    uint64_t mqtt_generation, master_generation, goal_revision;
} failed_tank;

static void remember_tank_failure(void)
{
    if (!request.owned || request.action != PANEL_CV_TANK_TARGET) return;
    failed_tank.known = true; failed_tank.target = request.value;
    failed_tank.mqtt_generation = request.mqtt_generation;
    failed_tank.master_generation = request.master_generation;
    failed_tank.goal_revision = request.goal_revision;
}

void panel_control_set_tank_control(bool enabled)
{
    pthread_mutex_lock(&mutex);
    bool changed = tank_control_enabled != enabled;
    tank_control_enabled = enabled;
    if (changed) {
        if (request.phase != CV_IDLE && request.owned && request.action == PANEL_CV_TANK_TARGET) panel_master_cancel_cv();
        tank_control.initialized = tank_control.heating = false;
        failed_tank.known = false;
        if (request.phase != CV_IDLE && request.owned && request.action == PANEL_CV_TANK_TARGET) request.phase = CV_IDLE;
        if (!enabled) restore_goal = true;
    }
    pthread_mutex_unlock(&mutex);
}

static bool tank_ready(const panel_hm_snapshot_t *view)
{
    return panel_tank_write_allowed(view) && view->fields[PANEL_HM_TANK_TEMP].known &&
           view->fields[PANEL_HM_TANK_DELTA].known;
}

static int idle_tank_target(const panel_hm_snapshot_t *view, int goal)
{
    int target = goal + (int)view->fields[PANEL_HM_TANK_DELTA].value;
    if (target < PANEL_TANK_TARGET_MIN) return PANEL_TANK_TARGET_MIN;
    if (target > PANEL_TANK_TARGET_MAX) return PANEL_TANK_TARGET_MAX;
    return target;
}

static bool cv_command_parameters(panel_cv_action_t action, int value,
                                  panel_hm_field_t *field, const char **command)
{
    switch (action) {
    case PANEL_CV_COMFORT: case PANEL_CV_EFFICIENCY:
        *field = PANEL_HM_HEATING_CONTROL; *command = "SetHeatingControl";
        return value == (action == PANEL_CV_EFFICIENCY ? 1 : 0);
    case PANEL_CV_QUIET:
        *field = PANEL_HM_QUIET; *command = "SetQuietMode"; return value >= 0 && value <= 3;
    case PANEL_CV_POWERFUL:
        *field = PANEL_HM_POWERFUL; *command = "SetPowerfulMode"; return value >= 0 && value <= 3;
    case PANEL_CV_ROOM_TARGET:
        *field = PANEL_HM_ZONE_REQUEST; *command = "SetZ1HeatRequestTemperature";
        return panel_room_setpoint_valid(value);
    case PANEL_CV_SHIFT:
        *field = PANEL_HM_ZONE_REQUEST; *command = "SetZ1HeatRequestTemperature";
        return value >= -5 && value <= 5;
    case PANEL_CV_TANK_TARGET:
        *field = PANEL_HM_TANK_TARGET; *command = "SetDHWTemp";
        return value >= PANEL_TANK_TARGET_MIN && value <= PANEL_TANK_TARGET_MAX;
    case PANEL_CV_HEATING:
        *field = PANEL_HM_MODE; *command = "SetOperationMode"; return value >= 0 && value <= 8;
    case PANEL_CV_POWER:
        *field = PANEL_HM_POWER_STATE; *command = "SetHeatpump"; return value == 0 || value == 1;
    }
    return false;
}

static bool cv_supported(panel_cv_action_t action, panel_hm_field_t field,
                         const panel_hm_snapshot_t *view)
{
    if (view->mqtt_status != PANEL_HM_LIVE || !view->fields[field].known) return false;
    if (action == PANEL_CV_ROOM_TARGET) return panel_internal_thermostat(view);
    if (action == PANEL_CV_SHIFT)
        return view->fields[PANEL_HM_ZONE_SENSOR].known && view->fields[PANEL_HM_ZONE_SENSOR].value == 0 &&
               view->fields[PANEL_HM_HEATING_MODE].known && view->fields[PANEL_HM_HEATING_MODE].value == 0;
    if (action == PANEL_CV_HEATING)
        return view->fields[PANEL_HM_MODE].value == 0 || view->fields[PANEL_HM_MODE].value == 3 ||
            view->fields[PANEL_HM_MODE].value == 4 || (function_change.active && function_change.tank);
    return true;
}

static bool room_ready(const panel_hm_snapshot_t *view, const panel_room_control_input_t *input)
{
    if (cv_manual_paused || !view->fields[PANEL_HM_ZONE_SENSOR].known) return false;
    if (panel_internal_thermostat(view)) return panel_room_setpoint(view, input) != 0;
    return view->fields[PANEL_HM_ZONE_SENSOR].value == 0 && input->temperature.known && input->target.known &&
        cv_supported(PANEL_CV_HEATING, PANEL_HM_MODE, view) &&
        view->fields[PANEL_HM_POWER_STATE].known && (view->fields[PANEL_HM_POWER_STATE].value == 1 || room_power_off_owned) &&
        view->fields[PANEL_HM_DEFROST].known && view->fields[PANEL_HM_DEFROST].value == 0 &&
        (!view->error_known || !strcmp(view->error, "No error"));
}

static int room_demand(const panel_room_control_input_t *input)
{
    if (input->temperature.value > input->target.value) return 3;
    if (input->temperature.value < input->target.value) return 4;
    return 0; /* Exact equality keeps the present state. */
}

/* Caller holds mutex; the broker thread is the only publisher. */
static bool queue_request(panel_cv_action_t action, int value, const panel_hm_snapshot_t *view,
                          bool force_publish, bool owned)
{
    panel_hm_field_t field;
    const char *command;
    if (!cv_command_parameters(action, value, &field, &command) || !request.available ||
        !cv_supported(action, field, view)) return false;
    panel_master_snapshot_t master;
    panel_master_snapshot(&master);
    if (action == PANEL_CV_HEATING && !(function_change.active && function_change.tank) && !master.master) return false;
    if (owned && !master.master) return false;
    /* A pending autonomous tank target must not hold up an explicit CV change. */
    if (action == PANEL_CV_HEATING && request.phase != CV_IDLE && request.owned &&
        request.action == PANEL_CV_TANK_TARGET) {
        panel_master_cancel_cv();
        request.phase = CV_IDLE;
        tank_control.attempted = false;
    }
    if (request.phase != CV_IDLE) return false;
    if (action == PANEL_CV_TANK_TARGET && !owned) {
        tank_edit.known = true;
        tank_edit.pending = tank_edit.failed = false;
        tank_edit.desired = value;
        tank_edit.mqtt_generation = view->mqtt_generation;
    }
    if (!force_publish && view->fields[field].value == value) {
        snprintf(request.message, sizeof(request.message), "Already set; no command sent");
        return true;
    }
    panel_tank_goal_t current_goal; panel_tank_goal_snapshot(&current_goal);
    request.goal_revision = current_goal.revision;
    request.mqtt_generation = view->mqtt_generation;
    request.master_generation = master.generation;
    request.source_mode = (int)view->fields[PANEL_HM_MODE].value;
    request.phase = CV_QUEUED;
    request.action = action;
    request.value = value;
    request.owned = owned;
    request.function_command = function_change.active;
    request.tank_function = function_change.active && function_change.tank;
    request.field = field;
    request.command = command;
    request.deadline = panel_now_ms() + 15000;
    snprintf(request.message, sizeof(request.message), "Sending request...");
    return true;
}

static bool start_function(bool tank, bool enabled, const panel_hm_snapshot_t *view,
                           bool automatic, uint64_t configuration)
{
    const panel_hm_reading_t *f = view->fields;
    panel_master_snapshot_t master; panel_master_snapshot(&master);
    if (!request.available || function_change.active || curve_edit.pending ||
        view->mqtt_status != PANEL_HM_LIVE || !f[PANEL_HM_MODE].known || !f[PANEL_HM_POWER_STATE].known ||
        (!tank && !master.master)) return false;
    int mode = (int)f[PANEL_HM_MODE].value, power = (int)f[PANEL_HM_POWER_STATE].value;
    if (!tank && mode != 0 && mode != 3 && mode != 4) return false;
    if (request.phase != CV_IDLE) {
        if (!request.owned || (request.action != PANEL_CV_TANK_TARGET && request.action != PANEL_CV_ROOM_TARGET)) return false;
        panel_master_cancel_cv();
        if (request.action == PANEL_CV_TANK_TARGET) tank_control.attempted = false;
        else room_decision.evaluated = false;
        request.phase = CV_IDLE;
    }
    bool actual = power && (tank ? panel_mode_has_tank(mode) : mode == 0 || mode == 4);
    if (!tank && !automatic) {
        cv_manual_paused = !enabled; room_power_off_owned = false; room_decision.evaluated = false;
    }
    if (actual == enabled) {
        snprintf(request.message, sizeof(request.message), "Already set; no command sent"); return true;
    }
    int desired_mode = mode, desired_power = power;
    if (tank) {
        if (enabled) {
            desired_mode = !power || mode == 3 ? 3 : mode == 0 ? 4 : mode == 1 ? 5 : mode == 2 ? 6 : mode == 7 ? 8 : mode;
            desired_power = 1;
        } else if (mode == 3) desired_power = 0;
        else desired_mode = mode == 4 ? 0 : mode == 5 ? 1 : mode == 6 ? 2 : mode == 8 ? 7 : mode;
    } else {
        bool dhw = power && panel_mode_has_tank(mode);
        desired_mode = enabled ? (dhw ? 4 : 0) : (dhw ? 3 : mode);
        desired_power = enabled || dhw ? 1 : 0;
    }
    function_change.active = true; function_change.tank = tank; function_change.automatic = automatic;
    function_change.mode = desired_mode; function_change.power = desired_power;
    function_change.source_mode = mode; function_change.source_power = power;
    function_change.mqtt_generation = view->mqtt_generation; function_change.master_generation = master.generation;
    function_change.room_configuration = configuration; function_change.demand = enabled ? 4 : 3;
    if (automatic) room_decision.attempted = true;
    prepare_function_change(view);
    return function_change.active || request.phase != CV_IDLE;
}

static void prepare_function_change(const panel_hm_snapshot_t *view)
{
    if (!function_change.active) return;
    panel_master_snapshot_t master; panel_master_snapshot(&master);
    const panel_hm_reading_t *f = view->fields;
    bool valid = view->mqtt_status == PANEL_HM_LIVE && view->mqtt_generation == function_change.mqtt_generation &&
        f[PANEL_HM_MODE].known && f[PANEL_HM_POWER_STATE].known &&
        (function_change.tank || (master.master && master.generation == function_change.master_generation));
    if (valid && function_change.automatic) {
        panel_room_control_input_t room; panel_room_control_input(&room);
        int demand = room_demand(&room);
        valid = f[PANEL_HM_ZONE_SENSOR].known && f[PANEL_HM_ZONE_SENSOR].value == 0 &&
            !cv_manual_paused && room.temperature.known && room.target.known &&
            (!demand || demand == function_change.demand) && room.configuration_revision == function_change.room_configuration &&
            f[PANEL_HM_DEFROST].known && f[PANEL_HM_DEFROST].value == 0 &&
            (!view->error_known || !strcmp(view->error, "No error"));
    }
    bool waiting_mode = request.phase != CV_IDLE && request.function_command && request.action == PANEL_CV_HEATING;
    bool waiting_power = request.phase != CV_IDLE && request.function_command && request.action == PANEL_CV_POWER;
    if (valid) valid = (mode_class((int)f[PANEL_HM_MODE].value) == mode_class(function_change.source_mode) ||
        (waiting_mode && mode_class((int)f[PANEL_HM_MODE].value) == mode_class(function_change.mode))) &&
        ((int)f[PANEL_HM_POWER_STATE].value == function_change.source_power ||
         (waiting_power && (int)f[PANEL_HM_POWER_STATE].value == function_change.power));
    if (!valid) {
        if (!function_change.tank) panel_master_cancel_cv();
        if (request.function_command) request.phase = CV_IDLE;
        function_change.active = false;
        snprintf(request.message, sizeof(request.message), "Request cancelled; function state changed"); return;
    }
    if (request.phase != CV_IDLE) return;
    panel_cv_action_t action;
    int value;
    if (mode_class((int)f[PANEL_HM_MODE].value) != mode_class(function_change.mode)) {
        action = PANEL_CV_HEATING; value = function_change.mode;
    } else if ((int)f[PANEL_HM_POWER_STATE].value != function_change.power) {
        action = PANEL_CV_POWER; value = function_change.power;
    } else {
        /* Only the room controller may resume its own confirmed shutdown. */
        room_power_off_owned = function_change.automatic && !function_change.power;
        room_power_session = view->mqtt_generation;
        room_power_master = master.generation;
        function_change.active = false;
        return;
    }
    if (!queue_request(action, value, view, false, !function_change.tank)) function_change.active = false;
}

bool panel_control_set_function(bool tank, bool enabled)
{
    pthread_mutex_lock(&mutex);
    panel_hm_snapshot_t view; panel_heishamon_snapshot(panel_now_ms(), &view);
    bool accepted = start_function(tank, enabled, &view, false, 0);
    pthread_mutex_unlock(&mutex); return accepted;
}

static bool curve_active(const panel_hm_snapshot_t *view)
{
    return curve_edit.known && curve_edit.mqtt_generation == view->mqtt_generation &&
        (curve_edit.pending || (request.phase != CV_IDLE && request.action == PANEL_CV_SHIFT));
}

static bool edit_curve(int value, const panel_hm_snapshot_t *view)
{
    if (!request.available || value < -5 || value > 5 || !view->curve_correction.known ||
        !cv_supported(PANEL_CV_SHIFT, PANEL_HM_ZONE_REQUEST, view)) return false;
    bool immediate = !function_change.active && request.phase == CV_IDLE && !curve_edit.pending;
    curve_edit.known = true;
    curve_edit.desired = value;
    curve_edit.mqtt_generation = view->mqtt_generation;
    curve_edit.edited_ms = panel_now_ms();
    if (immediate) {
        bool accepted = queue_request(PANEL_CV_SHIFT, value, view, false, false);
        if (request.phase == CV_IDLE) curve_edit.known = false;
        return accepted;
    }
    curve_edit.pending = true;
    return true;
}

bool panel_control_request(panel_cv_action_t action, int value)
{
    pthread_mutex_lock(&mutex);
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    bool allowed = action == PANEL_CV_HEATING ?
        ((value == 3 || value == 4) && start_function(false, value == 4, &view, false, 0)) :
        action == PANEL_CV_SHIFT ? edit_curve(value, &view) :
        (!function_change.active && !curve_edit.pending && action != PANEL_CV_POWER && action != PANEL_CV_ROOM_TARGET &&
         queue_request(action, value, &view, false, false));
    pthread_mutex_unlock(&mutex);
    return allowed;
}

bool panel_control_adjust_curve(int step)
{
    if (step != -1 && step != 1) return false;
    pthread_mutex_lock(&mutex);
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    int base = curve_active(&view) ? curve_edit.desired : (int)view.curve_correction.value;
    bool allowed = edit_curve(base + step, &view);
    pthread_mutex_unlock(&mutex);
    return allowed;
}

static bool tank_active(const panel_hm_snapshot_t *view)
{
    return tank_edit.known && tank_edit.mqtt_generation == view->mqtt_generation &&
        (tank_edit.pending || (request.phase != CV_IDLE && request.action == PANEL_CV_TANK_TARGET));
}

bool panel_control_adjust_tank(int step)
{
    if (step != -1 && step != 1) return false;
    pthread_mutex_lock(&mutex);
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
    if (tank_control_enabled && goal.known) {
        bool accepted = panel_tank_goal_set(goal.value + step);
        pthread_mutex_unlock(&mutex); return accepted;
    }
    int base = tank_active(&view) ? tank_edit.desired : (int)view.fields[PANEL_HM_TANK_TARGET].value;
    int next = base + step;
    bool allowed = request.available && cv_supported(PANEL_CV_TANK_TARGET, PANEL_HM_TANK_TARGET, &view) &&
        view.fields[PANEL_HM_TANK_TARGET].value == (int)view.fields[PANEL_HM_TANK_TARGET].value &&
        next >= PANEL_TANK_TARGET_MIN && next <= PANEL_TANK_TARGET_MAX;
    if (allowed) {
        tank_edit.known = true;
        tank_edit.failed = false;
        tank_edit.desired = next;
        tank_edit.mqtt_generation = view.mqtt_generation;
        tank_edit.edited_ms = panel_now_ms();
        tank_edit.pending = true;
        if (!function_change.active && request.phase == CV_IDLE && !curve_edit.pending) {
            allowed = queue_request(PANEL_CV_TANK_TARGET, next, &view, false, false);
            tank_edit.pending = !allowed;
        }
    }
    pthread_mutex_unlock(&mutex);
    return allowed;
}

void panel_control_snapshot(panel_cv_command_snapshot_t *snapshot)
{
    pthread_mutex_lock(&mutex);
    snapshot->available = request.available;
    snapshot->tank_control = tank_control_enabled;
    snapshot->tank_heating = tank_control.initialized && tank_control.heating;
    snapshot->busy = request.phase != CV_IDLE || curve_edit.pending || tank_edit.pending || function_change.active;
    snapshot->cv_busy = function_change.active || curve_edit.pending ||
        (request.phase != CV_IDLE && !(request.owned && (request.action == PANEL_CV_TANK_TARGET || request.action == PANEL_CV_ROOM_TARGET)));
    strcpy(snapshot->message, request.message);
    panel_hm_snapshot_t view;
    panel_room_control_input_t input;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    panel_room_control_input(&input);
    snapshot->room_control = request.available && panel_master_can_heat() && room_ready(&view, &input);
    int pending_goal; uint64_t pending_version;
    snapshot->tank_pending = tank_active(&view) ||
        (request.phase != CV_IDLE && request.action == PANEL_CV_TANK_TARGET) ||
        (!tank_control_enabled && panel_tank_goal_publication(&pending_goal, &pending_version));
    snapshot->tank_failed = tank_edit.failed;
    panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
    snapshot->functions_known = view.fields[PANEL_HM_MODE].known && view.fields[PANEL_HM_POWER_STATE].known;
    snapshot->cv_on = snapshot->functions_known && view.fields[PANEL_HM_POWER_STATE].value == 1 &&
        (view.fields[PANEL_HM_MODE].value == 0 || view.fields[PANEL_HM_MODE].value == 4);
    snapshot->tank_on = panel_tank_on(&view);
    snapshot->function_busy = function_change.active;
    snapshot->tank_target_known = true;
    snapshot->tank_target = goal.known ? goal.value : PANEL_TANK_TARGET_DEFAULT;
    snapshot->curve_pending = curve_active(&view);
    snapshot->curve_target = snapshot->curve_pending ? curve_edit.desired : (int)view.curve_correction.value;
    pthread_mutex_unlock(&mutex);
}

static void prepare_room_request(const panel_hm_snapshot_t *view)
{
    panel_room_control_input_t input;
    panel_room_control_input(&input);
    if (!panel_master_can_heat() || !room_ready(view, &input)) return;
    panel_master_snapshot_t master;
    panel_master_snapshot(&master);
    bool thermostat = panel_internal_thermostat(view);
    int desired = thermostat ? panel_room_setpoint(view, &input) : room_demand(&input);
    if (!desired) return;
    if (!room_decision.evaluated || room_decision.desired != desired ||
        room_decision.configuration != input.configuration_revision ||
        room_decision.mqtt_generation != view->mqtt_generation ||
        room_decision.master_generation != master.generation) {
        room_decision.evaluated = true;
        room_decision.attempted = false;
        room_decision.desired = desired;
        room_decision.configuration = input.configuration_revision;
        room_decision.mqtt_generation = view->mqtt_generation;
        room_decision.master_generation = master.generation;
    }
    if (thermostat) {
        if (room_decision.attempted) return;
        bool replacing = request.phase != CV_IDLE && request.action == PANEL_CV_ROOM_TARGET;
        if (replacing) {
            /* The previous value may already be on the wire, even if TOP27
             * still matches the newly requested value. */
            panel_master_cancel_cv();
            request.phase = CV_IDLE;
        }
        if (request.phase == CV_IDLE &&
            ((!replacing && view->fields[PANEL_HM_ZONE_REQUEST].value == desired) ||
             queue_request(PANEL_CV_ROOM_TARGET, desired, view, replacing, true)))
            room_decision.attempted = true;
        return;
    }
    bool actual = view->fields[PANEL_HM_POWER_STATE].value == 1 &&
        (view->fields[PANEL_HM_MODE].value == 0 || view->fields[PANEL_HM_MODE].value == 4);
    if (!room_decision.attempted && actual != (desired == 4))
        start_function(false, desired == 4, view, true, input.configuration_revision);
}

void panel_control_broker_stopped(void)
{
    pthread_mutex_lock(&mutex);
    request.available = false;
    room_power_off_owned = false;
    memset(&curve_edit, 0, sizeof(curve_edit));
    memset(&tank_edit, 0, sizeof(tank_edit));
    function_change.active = false;
    if (request.phase != CV_IDLE)
        snprintf(request.message, sizeof(request.message), "Request cancelled; broker stopped");
    request.phase = CV_IDLE;
    pthread_mutex_unlock(&mutex);
}

static void prepare_curve_request(const panel_hm_snapshot_t *view)
{
    if (!curve_edit.pending || function_change.active) return;
    if (curve_edit.mqtt_generation != view->mqtt_generation || !view->curve_correction.known ||
        !cv_supported(PANEL_CV_SHIFT, PANEL_HM_ZONE_REQUEST, view)) {
        memset(&curve_edit, 0, sizeof(curve_edit));
        return;
    }
    if (panel_now_ms() - curve_edit.edited_ms < CURVE_SETTLE_MS ||
        (request.phase != CV_IDLE && request.action != PANEL_CV_SHIFT)) return;
    /* A settled new user edit supersedes an older curve request. Do not wait
     * for old feedback or let it replace the final requested value. */
    request.phase = CV_IDLE;
    if (queue_request(PANEL_CV_SHIFT, curve_edit.desired, view, true, false))
        curve_edit.pending = false;
}

static void prepare_tank_request(const panel_hm_snapshot_t *view)
{
    if (!tank_edit.pending || function_change.active) return;
    if (tank_edit.mqtt_generation != view->mqtt_generation ||
        !cv_supported(PANEL_CV_TANK_TARGET, PANEL_HM_TANK_TARGET, view)) {
        tank_edit.pending = tank_edit.known = false;
        tank_edit.failed = true;
        return;
    }
    if (panel_now_ms() - tank_edit.edited_ms < CURVE_SETTLE_MS ||
        (request.phase != CV_IDLE && request.action != PANEL_CV_TANK_TARGET)) return;
    request.phase = CV_IDLE;
    if (queue_request(PANEL_CV_TANK_TARGET, tank_edit.desired, view, true, false))
        tank_edit.pending = false;
}

static void prepare_goal_change(void)
{
    panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
    if (goal.revision != observed_goal_revision) {
        observed_goal_revision = goal.revision;
        goal_edited_ms = panel_now_ms();
    }
    if (goal.known && request.phase != CV_IDLE && request.owned &&
        request.action == PANEL_CV_TANK_TARGET && request.goal_revision != goal.revision &&
        panel_now_ms() - goal_edited_ms >= CURVE_SETTLE_MS) {
        panel_master_cancel_cv();
        request.phase = CV_IDLE;
        tank_control.attempted = false;
    }
}

static void prepare_tank_control(const panel_hm_snapshot_t *view)
{
    panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
    panel_master_snapshot_t master; panel_master_snapshot(&master);
    if (!goal.known) return;
    if (!tank_control_enabled) {
        if (function_change.active || request.phase != CV_IDLE || tank_edit.pending || curve_edit.pending ||
            !master.master || !panel_tank_write_allowed(view)) return;
        if (restore_goal || last_goal_revision != goal.revision) {
            if (queue_request(PANEL_CV_TANK_TARGET, goal.value, view, false, true)) {
                restore_goal = false; last_goal_revision = goal.revision;
            }
        }
        return;
    }
    /* Followers and busy panels must observe the end of the cycle too. */
    if (view->mqtt_status != PANEL_HM_LIVE || !view->fields[PANEL_HM_TANK_TEMP].known ||
        !view->fields[PANEL_HM_TANK_DELTA].known) return;
    float measured = view->fields[PANEL_HM_TANK_TEMP].value;
    float threshold = goal.value + view->fields[PANEL_HM_TANK_DELTA].value;
    bool previous_heating = tank_control.heating;
    bool changed = !tank_control.initialized || tank_control.mqtt_generation != view->mqtt_generation ||
        tank_control.master_generation != master.generation;
    const panel_hm_reading_t *fields = view->fields;
    bool activity_known = fields[PANEL_HM_VALVE].known && fields[PANEL_HM_COMPRESSOR].known;
    /* The compressor may continue running for space heating after DHW ends.
     * A space valve reading alone is inconclusive in tank-only mode. */
    bool stopped = activity_known && tank_ready(view) &&
        (fields[PANEL_HM_COMPRESSOR].value == 0 ||
         (fields[PANEL_HM_VALVE].value == 0 && fields[PANEL_HM_MODE].value != 3));
    if (!tank_control.initialized) {
        /* Startup feedback can arrive in any order. Never assume an idle tank
         * while waiting for the pump to report an existing heating cycle. */
        if (measured > threshold && !stopped &&
            (!activity_known || !tank_ready(view) || fields[PANEL_HM_VALVE].value != 1 ||
             fields[PANEL_HM_TANK_TARGET].value != goal.value)) return;
        tank_control.initialized = true;
        tank_control.heating = !stopped;
    }
    if (measured <= threshold) tank_control.heating = true;
    else if (measured >= goal.value && stopped) tank_control.heating = false;
    bool phase_changed = tank_control.heating != previous_heating;
    if (changed || phase_changed || tank_control.goal_revision != goal.revision) tank_control.attempted = false;
    tank_control.goal_revision = goal.revision;
    tank_control.mqtt_generation = view->mqtt_generation;
    tank_control.master_generation = master.generation;
    if (!master.master || !tank_ready(view)) return;
    int target = tank_control.heating ? goal.value : idle_tank_target(view, goal.value);
    if (request.phase != CV_IDLE && request.owned && request.action == PANEL_CV_TANK_TARGET &&
        request.value != target && (phase_changed || request.goal_revision == goal.revision ||
        panel_now_ms() - goal_edited_ms >= CURVE_SETTLE_MS)) {
        panel_master_cancel_cv(); request.phase = CV_IDLE; tank_control.attempted = false;
    }
    if (function_change.active || request.phase != CV_IDLE || tank_edit.pending || curve_edit.pending) return;
    if (failed_tank.known && failed_tank.target == target &&
        failed_tank.mqtt_generation == view->mqtt_generation && failed_tank.master_generation == master.generation &&
        failed_tank.goal_revision == goal.revision) return;
    if (view->fields[PANEL_HM_TANK_TARGET].value != target &&
        (!tank_control.attempted || tank_control.attempted_target != target)) {
        tank_control.attempted = true; tank_control.attempted_target = target;
        queue_request(PANEL_CV_TANK_TARGET, target, view, false, true);
    }
    last_goal_revision = goal.revision;
}

void panel_control_broker_tick(void)
{
    pthread_mutex_lock(&mutex);
    request.available = true;
    char target_topic[PANEL_ROOM_TOPIC_MAX + 1];
    int target_tenths;
    if (panel_target_take_publication(target_topic, sizeof(target_topic), &target_tenths))
        panel_mqtt_broker_publish_target(target_topic, target_tenths);
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    if (room_power_off_owned) {
        panel_master_snapshot_t owner;
        panel_master_snapshot(&owner);
        if (!view.fields[PANEL_HM_ZONE_SENSOR].known || view.fields[PANEL_HM_ZONE_SENSOR].value != 0 ||
            !owner.master || owner.generation != room_power_master || view.mqtt_generation != room_power_session ||
            !view.fields[PANEL_HM_POWER_STATE].known || view.fields[PANEL_HM_POWER_STATE].value != 0 ||
            !view.fields[PANEL_HM_MODE].known || view.fields[PANEL_HM_MODE].value != 0)
            room_power_off_owned = false;
    }
    prepare_goal_change();
    prepare_function_change(&view);
    prepare_curve_request(&view); prepare_tank_request(&view);
    if (!function_change.active && (request.phase == CV_IDLE ||
        (request.owned && request.action == PANEL_CV_TANK_TARGET) ||
        (request.action == PANEL_CV_ROOM_TARGET && panel_internal_thermostat(&view))))
        prepare_room_request(&view);
    prepare_tank_control(&view);
    int goal; uint64_t goal_version;
    if (view.mqtt_status == PANEL_HM_LIVE && panel_now_ms() >= goal_retry_ms &&
        panel_tank_goal_publication(&goal, &goal_version)) {
        if (panel_mqtt_broker_publish_tank_goal(goal)) panel_tank_goal_published(goal_version);
        else goal_retry_ms = panel_now_ms() + 5000;
    }
    if (request.phase == CV_IDLE) { pthread_mutex_unlock(&mutex); return; }
    const char *cancel_reason = NULL;
    panel_master_snapshot_t master;
    panel_master_snapshot(&master);
    if (((request.action == PANEL_CV_HEATING && !request.tank_function) || request.owned) &&
        (!master.master || master.generation != request.master_generation))
        cancel_reason = "Request cancelled; control unavailable";
    else if (view.mqtt_generation != request.mqtt_generation)
        cancel_reason = "Request cancelled; MQTT session changed";
    else if (view.mqtt_status != PANEL_HM_LIVE)
        cancel_reason = "Request cancelled; MQTT feedback unavailable";
    else if (!cv_supported(request.action, request.field, &view))
        cancel_reason = "Request cancelled; control settings unavailable or changed";
    if (!cancel_reason && request.action == PANEL_CV_ROOM_TARGET) {
        panel_room_control_input_t room;
        panel_room_control_input(&room);
        if (cv_manual_paused || panel_room_setpoint(&view, &room) != request.value)
            cancel_reason = "Request cancelled; room input changed";
    }
    if (!cancel_reason && request.owned && request.action == PANEL_CV_TANK_TARGET &&
        !(tank_control_enabled ? tank_ready(&view) : panel_tank_write_allowed(&view)))
        cancel_reason = "Request cancelled; tank control inputs unavailable";
    if (!cancel_reason && request.action == PANEL_CV_HEATING && request.phase == CV_QUEUED &&
        view.fields[PANEL_HM_MODE].value != request.source_mode)
        cancel_reason = "Request cancelled; operating mode changed";
    if (cancel_reason || panel_now_ms() >= request.deadline) {
        if (!cancel_reason) remember_tank_failure();
        else if (request.owned && request.action == PANEL_CV_TANK_TARGET) tank_control.attempted = false;
        if (request.action == PANEL_CV_TANK_TARGET) tank_edit.failed = true;
        if (request.owned) panel_master_cancel_cv();
        if (request.function_command) function_change.active = false;
        request.phase = CV_IDLE;
        snprintf(request.message, sizeof(request.message), "%s", cancel_reason ? cancel_reason :
            "No fresh confirmation; check pump status");
    } else if (request.phase == CV_WAITING) {
        bool matches;
        int expected = request.value;
        if (request.function_command && request.action == PANEL_CV_HEATING && view.fields[PANEL_HM_MODE].known &&
            mode_class((int)view.fields[PANEL_HM_MODE].value) == mode_class(request.value)) expected = (int)view.fields[PANEL_HM_MODE].value;
        uint64_t feedback = panel_heishamon_mqtt_revision(request.field, expected, &matches);
        if (feedback > request.revision && matches) {
            if (request.owned) panel_master_cancel_cv();
            if (request.owned && request.action == PANEL_CV_TANK_TARGET) failed_tank.known = false;
            if (request.action == PANEL_CV_TANK_TARGET) tank_edit.failed = false;
            if (request.function_command) {
                function_change.source_mode = (int)view.fields[PANEL_HM_MODE].value;
                function_change.source_power = (int)view.fields[PANEL_HM_POWER_STATE].value;
            }
            request.phase = CV_IDLE;
            snprintf(request.message, sizeof(request.message), "Confirmed by heat pump feedback");
        }
    } else {
        char topic[PANEL_HEISHAMON_PREFIX_MAX + 64], payload[16];
        bool matches;
        request.revision = panel_heishamon_mqtt_revision(request.field, request.value, &matches);
        snprintf(payload, sizeof(payload), "%d", request.action == PANEL_CV_HEATING ? mode_class(request.value) : request.value);
        if (panel_heishamon_command_topic(request.command, topic, sizeof(topic)) &&
            (request.tank_function ? panel_mqtt_broker_publish_tank_function_command :
             request.owned ? panel_mqtt_broker_publish_owned_command : panel_mqtt_broker_publish_command)
                (topic, payload, request.deadline, request.mqtt_generation)) {
            request.phase = CV_WAITING;
            snprintf(request.message, sizeof(request.message), "Waiting for heat pump feedback...");
        } else {
            remember_tank_failure();
            if (request.function_command) function_change.active = false;
            request.phase = CV_IDLE;
            if (request.action == PANEL_CV_TANK_TARGET) tank_edit.failed = true;
            snprintf(request.message, sizeof(request.message), "Request unconfirmed; check pump status");
        }
    }
    if (!curve_edit.pending && request.phase == CV_IDLE) curve_edit.known = false;
    pthread_mutex_unlock(&mutex);
}
