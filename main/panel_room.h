#pragma once

#include "panel_heishamon.h"
#include <math.h>
#include <string.h>

/* Zone 1 uses the same wire command for curve shift, water and room targets.
 * Only the internal thermostat may receive an automatic room setpoint. */
static inline bool panel_internal_thermostat(const panel_hm_snapshot_t *view)
{
    return view->fields[PANEL_HM_ZONE_SENSOR].known && view->fields[PANEL_HM_ZONE_SENSOR].value == 2;
}

static inline bool panel_room_setpoint_valid(int value)
{
    return value >= 10 && value <= 30;
}

/* Zero means no permitted request. Compare before rounding, including equality
 * on the no-demand side. Re-evaluate this at dispatch after any network wait. */
static inline int panel_room_setpoint(const panel_hm_snapshot_t *view, const panel_room_control_input_t *room)
{
    const panel_hm_reading_t *f = view->fields;
    if (!panel_internal_thermostat(view) || view->mqtt_status != PANEL_HM_LIVE ||
        !room->temperature.known || !room->target.known ||
        !f[PANEL_HM_ZONE_REQUEST].known || !panel_room_setpoint_valid((int)f[PANEL_HM_ZONE_REQUEST].value) ||
        !f[PANEL_HM_POWER_STATE].known || f[PANEL_HM_POWER_STATE].value != 1 ||
        !f[PANEL_HM_MODE].known || (f[PANEL_HM_MODE].value != 0 && f[PANEL_HM_MODE].value != 4) ||
        !f[PANEL_HM_DEFROST].known || f[PANEL_HM_DEFROST].value != 0 ||
        (view->error_known && strcmp(view->error, "No error"))) return 0;
    int offset = room->temperature.value < room->target.value ? 2 : -2;
    int target = (int)ceilf(room->target.value) + offset;
    return panel_room_setpoint_valid(target) ? target : 0;
}
