#pragma once
#include <stdbool.h>

/* Current request only; never retained, retried or persisted. */
typedef enum {
    PANEL_CV_COMFORT, PANEL_CV_EFFICIENCY, PANEL_CV_QUIET, PANEL_CV_POWERFUL,
    PANEL_CV_SHIFT, PANEL_CV_HEATING, PANEL_CV_TANK_TARGET, PANEL_CV_POWER,
    PANEL_CV_ROOM_TARGET,
} panel_cv_action_t;
typedef struct {
    bool available, busy, cv_busy, room_control, curve_pending, tank_control;
    bool tank_pending, tank_failed, tank_target_known, tank_heating;
    bool functions_known, cv_on, tank_on, function_busy;
    int curve_target, tank_target;
    char message[128];
} panel_cv_command_snapshot_t;
/* Independent tank regulation; disabled by default. No DHW mode switching. */
void panel_control_set_tank_control(bool enabled);
bool panel_control_set_function(bool tank, bool enabled);
bool panel_control_request(panel_cv_action_t action, int value);
/* Relative edits accumulate against the latest requested value, not old feedback. */
bool panel_control_adjust_curve(int step);
#define PANEL_TANK_TARGET_DEFAULT 55
#define PANEL_TANK_TARGET_MIN 40
#define PANEL_TANK_TARGET_MAX 75
bool panel_control_adjust_tank(int step);
void panel_control_snapshot(panel_cv_command_snapshot_t *snapshot);
/* Serialized MQTT worker hooks, shared by internal broker and external client. */
void panel_control_broker_tick(void);
void panel_control_broker_stopped(void);
