#include "panel_control.h"
#include "panel_heishamon.h"
#include "panel_mqtt_broker.h"
#include "panel_time.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct {
    enum { CV_IDLE, CV_QUEUED, CV_WAITING } phase;
    bool available;
    panel_cv_action_t action;
    int value;
    panel_hm_field_t field;
    const char *command;
    uint64_t revision, deadline, mqtt_generation;
    char message[128];
} request;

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

static bool cv_supported(panel_cv_action_t action, panel_hm_field_t field)
{
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    if (view.mqtt_status != PANEL_HM_LIVE || !view.fields[field].known) return false;
    if (action == PANEL_CV_SHIFT)
        return view.fields[PANEL_HM_ZONE_SENSOR].known && view.fields[PANEL_HM_ZONE_SENSOR].value == 0 &&
               view.fields[PANEL_HM_HEATING_MODE].known && view.fields[PANEL_HM_HEATING_MODE].value == 0;
    if (action == PANEL_CV_HEATING)
        return view.fields[PANEL_HM_MODE].value == 3 || view.fields[PANEL_HM_MODE].value == 4;
    return true;
}

bool panel_control_request(panel_cv_action_t action, int value)
{
    panel_hm_field_t field;
    const char *command;
    if (!cv_command_parameters(action, value, &field, &command)) return false;
    pthread_mutex_lock(&mutex);
    bool allowed = request.available && request.phase == CV_IDLE && cv_supported(action, field);
    if (allowed) {
        panel_hm_snapshot_t view;
        panel_heishamon_snapshot(panel_now_ms(), &view);
        /* HeishaMon publishes on change. Re-sending an active setting would
         * wait for feedback that may not be republished until the full snapshot. */
        if (view.fields[field].known && view.fields[field].value == value) {
            snprintf(request.message, sizeof(request.message), "Already set; no command sent");
            pthread_mutex_unlock(&mutex);
            return true;
        }
        request.mqtt_generation = view.mqtt_generation;
        request.phase = CV_QUEUED;
        request.action = action;
        request.value = value;
        request.field = field;
        request.command = command;
        request.deadline = panel_now_ms() + 15000;
        snprintf(request.message, sizeof(request.message), "Sending request...");
    }
    pthread_mutex_unlock(&mutex);
    return allowed;
}

void panel_control_snapshot(panel_cv_command_snapshot_t *snapshot)
{
    pthread_mutex_lock(&mutex);
    snapshot->available = request.available;
    snapshot->busy = request.phase != CV_IDLE;
    strcpy(snapshot->message, request.message);
    pthread_mutex_unlock(&mutex);
}

void panel_control_broker_stopped(void)
{
    pthread_mutex_lock(&mutex);
    request.available = false;
    if (request.phase != CV_IDLE)
        snprintf(request.message, sizeof(request.message), "Request cancelled; broker stopped");
    request.phase = CV_IDLE;
    pthread_mutex_unlock(&mutex);
}

void panel_control_broker_tick(void)
{
    pthread_mutex_lock(&mutex);
    request.available = true;
    if (request.phase == CV_IDLE) { pthread_mutex_unlock(&mutex); return; }
    panel_hm_snapshot_t view;
    panel_heishamon_snapshot(panel_now_ms(), &view);
    const char *cancel_reason = NULL;
    if (view.mqtt_generation != request.mqtt_generation)
        cancel_reason = "Request cancelled; MQTT session changed";
    else if (view.mqtt_status != PANEL_HM_LIVE)
        cancel_reason = "Request cancelled; MQTT feedback unavailable";
    else if (!cv_supported(request.action, request.field))
        cancel_reason = "Request cancelled; control settings unavailable or changed";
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
        if (panel_heishamon_command_topic(request.command, topic, sizeof(topic)) &&
            panel_mqtt_broker_publish_command(topic, payload)) {
            request.phase = CV_WAITING;
            snprintf(request.message, sizeof(request.message), "Waiting for heat pump feedback...");
        } else {
            request.phase = CV_IDLE;
            snprintf(request.message, sizeof(request.message), "Request unconfirmed; check pump status");
        }
    }
    pthread_mutex_unlock(&mutex);
}
