#pragma once
#include <stdbool.h>

/* Current request only; never retained, retried or persisted. */
typedef enum {
    PANEL_CV_COMFORT, PANEL_CV_EFFICIENCY, PANEL_CV_QUIET, PANEL_CV_POWERFUL,
    PANEL_CV_SHIFT, PANEL_CV_HEATING,
} panel_cv_action_t;
typedef struct {
    bool available, busy, room_control, curve_pending;
    int curve_target;
    char message[128];
} panel_cv_command_snapshot_t;
bool panel_control_request(panel_cv_action_t action, int value);
/* Relative edits accumulate against the latest requested value, not old feedback. */
bool panel_control_adjust_curve(int step);
void panel_control_snapshot(panel_cv_command_snapshot_t *snapshot);
/* Serialized MQTT worker hooks, shared by internal broker and external client. */
void panel_control_broker_tick(void);
void panel_control_broker_stopped(void);
