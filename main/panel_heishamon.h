#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PANEL_HEISHAMON_DEFAULT_PREFIX "panasonic_heat_pump"
#define PANEL_HEISHAMON_DEFAULT_STALE_MS 360000
#define PANEL_HEISHAMON_PREFIX_MAX 96

typedef enum {
    PANEL_HM_FLOW_TEMP, PANEL_HM_RETURN_TEMP, PANEL_HM_FLOW_TARGET,
    PANEL_HM_ZONE_TARGET, PANEL_HM_TANK_TEMP, PANEL_HM_TANK_TARGET,
    PANEL_HM_OUTDOOR_TEMP, PANEL_HM_FLOW_RATE, PANEL_HM_COMPRESSOR,
    PANEL_HM_POWER_STATE, PANEL_HM_VALVE, PANEL_HM_MODE, PANEL_HM_DEFROST,
    PANEL_HM_HEAT_IN, PANEL_HM_HEAT_OUT, PANEL_HM_DHW_IN, PANEL_HM_DHW_OUT,
    PANEL_HM_COOL_IN, PANEL_HM_COOL_OUT,
    PANEL_HM_EXTRA_HEAT_IN, PANEL_HM_EXTRA_HEAT_OUT,
    PANEL_HM_EXTRA_DHW_IN, PANEL_HM_EXTRA_DHW_OUT,
    PANEL_HM_EXTRA_COOL_IN, PANEL_HM_EXTRA_COOL_OUT,
    PANEL_HM_WATER_PRESSURE, PANEL_HM_CONTROLLER_TEMP,
    PANEL_HM_HEATING_MODE, PANEL_HM_ZONE_REQUEST,
    PANEL_HM_ZONE_SENSOR,
    PANEL_HM_HEATING_CONTROL, PANEL_HM_QUIET, PANEL_HM_POWERFUL, PANEL_HM_TANK_DELTA,
    PANEL_HM_FIELD_COUNT,
} panel_hm_field_t;

typedef enum {
    PANEL_HM_OPERATING_HOURS, PANEL_HM_STARTS,
    PANEL_HM_CV_HEATER_HOURS, PANEL_HM_TANK_HEATER_HOURS,
    PANEL_HM_COUNTER_COUNT,
} panel_hm_counter_t;

#define PANEL_HM_PARAMETER_COUNT (PANEL_HM_FIELD_COUNT + PANEL_HM_COUNTER_COUNT + 1)
#define PANEL_HM_ERROR_PARAMETER (PANEL_HM_PARAMETER_COUNT - 1)
typedef struct {
    const char *topic, *http_topic;
    float minimum, maximum;
    bool integer;
} panel_hm_definition_t;

/* Temporary HTTP input, consumed atomically into the same model as MQTT. */
typedef struct {
    unsigned parameter;
    size_t length;
    char payload[64];
} panel_hm_http_update_t;

const panel_hm_definition_t *panel_heishamon_definition(unsigned parameter);
uint64_t panel_heishamon_http_plan(uint64_t now_ms, bool force,
                                 bool wanted[PANEL_HM_PARAMETER_COUNT]);
bool panel_heishamon_http_apply(const panel_hm_http_update_t *updates, size_t count,
                               uint64_t request_revision, uint64_t now_ms);
void panel_heishamon_http_missing(unsigned parameter, uint64_t request_revision, uint64_t now_ms);
void panel_heishamon_clear_http(void);
/* Result of a completed HTTP refresh; transport metadata only, no value cache. */
void panel_heishamon_http_result(bool success, uint64_t now_ms);

typedef enum {
    PANEL_HM_POWER_UNKNOWN, PANEL_HM_POWER_LEGACY, PANEL_HM_POWER_EXTRA,
} panel_hm_power_source_t;

typedef enum {
    PANEL_HM_WAITING, PANEL_HM_LIVE, PANEL_HM_OFFLINE,
    PANEL_HM_STALE, PANEL_HM_UNAVAILABLE,
} panel_hm_status_t;

typedef struct {
    bool known;
    float value;
    uint64_t updated_ms;
} panel_hm_reading_t;

typedef struct {
    bool known;
    uint32_t value;
    uint64_t updated_ms;
} panel_hm_counter_reading_t;

typedef struct {
    panel_hm_status_t status;
    panel_hm_status_t mqtt_status, http_status;
    /* MQTT command lifetime: configure, explicit Offline or broker loss.
     * Repeated Online and HTTP resets do not change this generation. */
    uint64_t mqtt_generation;
    panel_hm_reading_t fields[PANEL_HM_FIELD_COUNT];
    panel_hm_counter_reading_t counters[PANEL_HM_COUNTER_COUNT];
    panel_hm_power_source_t power_source;
    panel_hm_reading_t delta_t, curve_correction;
    bool error_known;
    char error[12];
    bool cop_known;
    float cop;
    panel_hm_reading_t electrical_power, thermal_power;
} panel_hm_snapshot_t;

/* Configure before starting the broker; resets the bounded current-value model. */
bool panel_heishamon_configure(const char *prefix, uint64_t stale_ms);
/* Payloads are length-delimited, not necessarily strings. No GUI calls here. */
bool panel_heishamon_receive_mqtt(const char *topic, const void *payload, size_t length,
                                 uint64_t now_ms, bool replay);
static inline bool panel_heishamon_receive(const char *topic, const void *payload, size_t length, uint64_t now_ms)
{
    return panel_heishamon_receive_mqtt(topic, payload, length, now_ms, false);
}
void panel_heishamon_snapshot(uint64_t now_ms, panel_hm_snapshot_t *snapshot);
void panel_heishamon_transport_lost(void);

/* External room sensors: one topic level, bounded latest values, no history.
 * Values do not expire: publishers may report only temperature changes. */
#define PANEL_ROOM_SENSOR_MAX 16
#define PANEL_ROOM_TOPIC_MAX 127
typedef struct {
    char topic[PANEL_ROOM_TOPIC_MAX + 1];
    panel_hm_reading_t temperature;
} panel_room_sensor_t;
typedef struct {
    panel_room_sensor_t sensors[PANEL_ROOM_SENSOR_MAX];
    size_t count;
    char selected[PANEL_ROOM_TOPIC_MAX + 1];
    panel_hm_reading_t temperature;
} panel_room_snapshot_t;
bool panel_room_topic_valid(const char *topic);
bool panel_room_select(const char *topic);
void panel_room_snapshot(uint64_t now_ms, panel_room_snapshot_t *snapshot);

/* Shared room target topics, independent of pump feedback. */
bool panel_target_topic_valid(const char *topic);
bool panel_target_select(const char *topic);
void panel_target_snapshot(panel_room_snapshot_t *snapshot);
void panel_target_local(int tenths);
/* One explicit local edit for publication; incoming values never enqueue writes. */
bool panel_target_take_publication(char *topic, size_t capacity, int *tenths);
/* Restore a saved preference without overriding a selected MQTT target. */
void panel_target_restore_local(int tenths, bool known);
typedef struct {
    panel_hm_reading_t temperature, target;
    uint64_t configuration_revision;
} panel_room_control_input_t;
/* Atomic, compact view of the same selected room and effective UI target. */
void panel_room_control_input(panel_room_control_input_t *input);


/* Only incoming MQTT feedback can confirm a command, never cached HTTP data. */
uint64_t panel_heishamon_mqtt_revision(panel_hm_field_t field, int expected, bool *matches);

/* Configured local command topic; no broker/proxy address belongs in the model. */
bool panel_heishamon_command_topic(const char *command, char *topic, size_t capacity);
bool panel_heishamon_prefix(char *output, size_t capacity);

/* User tank goal: independent of the pump's operational DHW target. */
typedef struct { bool known; int value; uint64_t revision; } panel_tank_goal_t;
void panel_tank_goal_snapshot(panel_tank_goal_t *goal);
void panel_tank_goal_restore(int value, bool known);
bool panel_tank_goal_set(int value);
bool panel_tank_goal_topic(char *topic, size_t capacity);
bool panel_tank_goal_publication(int *value, uint64_t *revision);
void panel_tank_goal_published(uint64_t revision);
bool panel_tank_goal_save(int *value, uint64_t *revision);
void panel_tank_goal_saved(uint64_t revision);
