#include "panel_control.h"
#include "panel_heishamon.h"
#include "panel_mqtt_broker.h"
#include "panel_time.h"
#include "panel_master.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct {
    enum { CV_IDLE, CV_QUEUED, CV_WAITING } phase;
    bool available, automatic;
    panel_cv_action_t action;
    int value;
    panel_hm_field_t field;
    const char *command;
    uint64_t revision, deadline, mqtt_generation, room_configuration;
    char message[128];
} request;

/* One latest user edit, never a queue of intermediate curve commands. */
#define CURVE_SETTLE_MS 400
static struct {
    bool known, pending;
    int desired;
    uint64_t mqtt_generation, edited_ms;
} curve_edit;

/* Last evaluated demand only: feedback and repeated same-side readings must
 * never resend an automatic command, including after a confirmation timeout. */
static struct {
    bool evaluated, attempted;
    int desired;
    uint64_t configuration, mqtt_generation, master_generation;
} room_decision;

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
    case PANEL_CV_SHIFT:
        *field = PANEL_HM_ZONE_REQUEST; *command = "SetZ1HeatRequestTemperature";
        return value >= -5 && value <= 5;
    case PANEL_CV_HEATING:
        *field = PANEL_HM_MODE; *command = "SetOperationMode"; return value == 3 || value == 4;
    }
    return false;
}

static bool cv_supported(panel_cv_action_t action, panel_hm_field_t field,
                         const panel_hm_snapshot_t *view)
{
    if (view->mqtt_status != PANEL_HM_LIVE || !view->fields[field].known) return false;
    if (action == PANEL_CV_SHIFT)
        return view->fields[PANEL_HM_ZONE_SENSOR].known && view->fields[PANEL_HM_ZONE_SENSOR].value == 0 &&
               view->fields[PANEL_HM_HEATING_MODE].known && view->fields[PANEL_HM_HEATING_MODE].value == 0;
    if (action == PANEL_CV_HEATING)
        return view->fields[PANEL_HM_MODE].value == 3 || view->fields[PANEL_HM_MODE].value == 4;
    return true;
}

static bool room_ready(const panel_hm_snapshot_t *view, const panel_room_control_input_t *input)
{
    return input->temperature.known && input->target.known &&
        cv_supported(PANEL_CV_HEATING, PANEL_HM_MODE, view) &&
        view->fields[PANEL_HM_POWER_STATE].known && view->fields[PANEL_HM_POWER_STATE].value == 1 &&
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
                          bool automatic, uint64_t configuration, bool final_curve)
{
    panel_hm_field_t field;
    const char *command;
    if (!cv_command_parameters(action, value, &field, &command) || !request.available ||
        request.phase != CV_IDLE || !cv_supported(action, field, view)) return false;
    if (action == PANEL_CV_HEATING && !panel_master_can_heat()) return false;
    if (!final_curve && view->fields[field].value == value) {
        snprintf(request.message, sizeof(request.message), "Already set; no command sent");
        return true;
    }
    request.mqtt_generation = view->mqtt_generation;
    request.phase = CV_QUEUED;
    request.automatic = automatic;
    request.room_configuration = configuration;
    request.action = action;
    request.value = value;
    request.field = field;
    request.command = command;
    request.deadline = panel_now_ms() + 15000;
    snprintf(request.message, sizeof(request.message), "%s", automatic ?
        (value == 3 ? "Room control: switching heating Off" : "Room control: switching heating On") :
        "Sending request...");
    return true;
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
    bool immediate = request.phase == CV_IDLE && !curve_edit.pending;
    curve_edit.known = true;
    curve_edit.desired = value;
    curve_edit.mqtt_generation = view->mqtt_generation;
    curve_edit.edited_ms = panel_now_ms();
    if (immediate) {
        bool accepted = queue_request(PANEL_CV_SHIFT, value, view, false, 0, false);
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
    bool allowed = action == PANEL_CV_SHIFT ? edit_curve(value, &view) :
        (!curve_edit.pending && queue_request(action, value, &view, false, 0, false));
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

void panel_control_snapshot(panel_cv_command_snapshot_t *snapshot)
{
    pthread_mutex_lock(&mutex);
    snapshot->available = request.available;
    snapshot->busy = request.phase != CV_IDLE || curve_edit.pending;
    strcpy(snapshot->message, request.message);
    panel_hm_snapshot_t view;
    panel_room_control_input_t input;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    panel_room_control_input(&input);
    snapshot->room_control = request.available && panel_master_can_heat() && room_ready(&view, &input);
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
    int desired = room_demand(&input);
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
    if (!room_decision.attempted && view->fields[PANEL_HM_MODE].value != desired)
        queue_request(PANEL_CV_HEATING, desired, view, true, input.configuration_revision, false);
}

void panel_control_broker_stopped(void)
{
    pthread_mutex_lock(&mutex);
    request.available = false;
    memset(&curve_edit, 0, sizeof(curve_edit));
    if (request.phase != CV_IDLE)
        snprintf(request.message, sizeof(request.message), "Request cancelled; broker stopped");
    request.phase = CV_IDLE;
    pthread_mutex_unlock(&mutex);
}

static void prepare_curve_request(const panel_hm_snapshot_t *view)
{
    if (!curve_edit.pending) return;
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
    if (queue_request(PANEL_CV_SHIFT, curve_edit.desired, view, false, 0, true))
        curve_edit.pending = false;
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
    prepare_curve_request(&view);
    if (request.phase == CV_IDLE) prepare_room_request(&view);
    if (request.phase == CV_IDLE) { pthread_mutex_unlock(&mutex); return; }
    const char *cancel_reason = NULL;
    if (request.action == PANEL_CV_HEATING && !panel_master_can_heat())
        cancel_reason = "Request cancelled; this panel is no longer CV master";
    else if (view.mqtt_generation != request.mqtt_generation)
        cancel_reason = "Request cancelled; MQTT session changed";
    else if (view.mqtt_status != PANEL_HM_LIVE)
        cancel_reason = "Request cancelled; MQTT feedback unavailable";
    else if (!cv_supported(request.action, request.field, &view))
        cancel_reason = "Request cancelled; control settings unavailable or changed";
    if (!cancel_reason && request.phase == CV_QUEUED && request.automatic) {
        panel_room_control_input_t input;
        panel_room_control_input(&input);
        if (!room_ready(&view, &input) || room_demand(&input) != request.value ||
            input.configuration_revision != request.room_configuration)
            cancel_reason = "Request cancelled; room input changed";
    }
    if (cancel_reason || panel_now_ms() >= request.deadline) {
        request.phase = CV_IDLE;
        snprintf(request.message, sizeof(request.message), "%s", cancel_reason ? cancel_reason :
            "No fresh confirmation; check pump status");
    } else if (request.phase == CV_WAITING) {
        bool matches;
        uint64_t feedback = panel_heishamon_mqtt_revision(request.field, request.value, &matches);
        if (feedback > request.revision && matches) {
            request.phase = CV_IDLE;
            snprintf(request.message, sizeof(request.message), "Confirmed by heat pump feedback");
        }
    } else {
        char topic[PANEL_HEISHAMON_PREFIX_MAX + 64], payload[16];
        bool matches;
        request.revision = panel_heishamon_mqtt_revision(request.field, request.value, &matches);
        snprintf(payload, sizeof(payload), "%d", request.value);
        if (request.automatic) room_decision.attempted = true;
        if (panel_heishamon_command_topic(request.command, topic, sizeof(topic)) &&
            panel_mqtt_broker_publish_command(topic, payload, request.deadline, request.mqtt_generation)) {
            request.phase = CV_WAITING;
            snprintf(request.message, sizeof(request.message), "Waiting for heat pump feedback...");
        } else {
            request.phase = CV_IDLE;
            snprintf(request.message, sizeof(request.message), "Request unconfirmed; check pump status");
        }
    }
    if (!curve_edit.pending && request.phase == CV_IDLE) curve_edit.known = false;
    pthread_mutex_unlock(&mutex);
}
