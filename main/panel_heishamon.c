#include "panel_heishamon.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* One fixed-size model, protected across the MQTT worker and the LVGL thread. */
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static char prefix[PANEL_HEISHAMON_PREFIX_MAX + 1] = PANEL_HEISHAMON_DEFAULT_PREFIX;
static uint64_t stale_ms = PANEL_HEISHAMON_DEFAULT_STALE_MS;
static struct {
    panel_hm_reading_t fields[PANEL_HM_FIELD_COUNT];
    panel_hm_counter_reading_t counters[PANEL_HM_COUNTER_COUNT];
    bool received, offline, unavailable, extra_seen, legacy_seen, error_known, power_epoch_known;
    uint64_t power_epoch_ms;
    uint64_t last_message_ms, error_ms;
    char error[12];
} model;

static const struct {
    const char *topic;
    float minimum, maximum;
    bool integer;
} definitions[PANEL_HM_FIELD_COUNT] = {
    [PANEL_HM_FLOW_TEMP] = {"main/Main_Outlet_Temp", -40, 120, false},
    [PANEL_HM_RETURN_TEMP] = {"main/Main_Inlet_Temp", -40, 120, false},
    [PANEL_HM_FLOW_TARGET] = {"main/Main_Target_Temp", 5, 80, false},
    [PANEL_HM_ZONE_TARGET] = {"main/Z1_Water_Target_Temp", 5, 80, false},
    [PANEL_HM_TANK_TEMP] = {"main/DHW_Temp", -20, 90, false},
    [PANEL_HM_TANK_TARGET] = {"main/DHW_Target_Temp", 20, 75, false},
    [PANEL_HM_OUTDOOR_TEMP] = {"main/Outside_Temp", -60, 65, false},
    [PANEL_HM_FLOW_RATE] = {"main/Pump_Flow", 0, 200, false},
    [PANEL_HM_COMPRESSOR] = {"main/Compressor_Freq", 0, 200, true},
    [PANEL_HM_POWER_STATE] = {"main/Heatpump_State", 0, 1, true},
    [PANEL_HM_VALVE] = {"main/ThreeWay_Valve_State", 0, 1, true},
    [PANEL_HM_MODE] = {"main/Operating_Mode_State", 0, 8, true},
    [PANEL_HM_DEFROST] = {"main/Defrosting_State", 0, 1, true},
    [PANEL_HM_HEAT_IN] = {"main/Heat_Power_Consumption", 0, 60000, false},
    [PANEL_HM_HEAT_OUT] = {"main/Heat_Power_Production", 0, 60000, false},
    [PANEL_HM_DHW_IN] = {"main/DHW_Power_Consumption", 0, 60000, false},
    [PANEL_HM_DHW_OUT] = {"main/DHW_Power_Production", 0, 60000, false},
    [PANEL_HM_COOL_IN] = {"main/Cool_Power_Consumption", 0, 60000, false},
    [PANEL_HM_COOL_OUT] = {"main/Cool_Power_Production", 0, 60000, false},
    [PANEL_HM_EXTRA_HEAT_IN] = {"extra/Heat_Power_Consumption_Extra", 0, 60000, false},
    [PANEL_HM_EXTRA_HEAT_OUT] = {"extra/Heat_Power_Production_Extra", 0, 60000, false},
    [PANEL_HM_EXTRA_DHW_IN] = {"extra/DHW_Power_Consumption_Extra", 0, 60000, false},
    [PANEL_HM_EXTRA_DHW_OUT] = {"extra/DHW_Power_Production_Extra", 0, 60000, false},
    [PANEL_HM_EXTRA_COOL_IN] = {"extra/Cool_Power_Consumption_Extra", 0, 60000, false},
    [PANEL_HM_EXTRA_COOL_OUT] = {"extra/Cool_Power_Production_Extra", 0, 60000, false},
    [PANEL_HM_WATER_PRESSURE] = {"main/Water_Pressure", 0, 10, false},
    [PANEL_HM_CONTROLLER_TEMP] = {"main/Room_Thermostat_Temp", -20, 50, false},
    [PANEL_HM_HEATING_MODE] = {"main/Heating_Mode", 0, 1, true},
    [PANEL_HM_ZONE_REQUEST] = {"main/Z1_Heat_Request_Temp", -5, 80, true},
};

static const char *counter_topics[PANEL_HM_COUNTER_COUNT] = {
    "main/Operations_Hours", "main/Operations_Counter",
    "main/Room_Heater_Operations_Hours", "main/DHW_Heater_Operations_Hours",
};

/* Counters remain exact throughout uint32_t range; never round through float. */
static bool counter_number(const char *text, uint32_t *value)
{
    if (!*text) return false;
    uint32_t result = 0;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9') return false;
        unsigned digit = (unsigned)(*text - '0');
        if (result > (UINT32_MAX - digit) / 10) return false;
        result = result * 10 + digit;
    }
    *value = result;
    return true;
}

static void clear_readings(void)
{
    memset(model.fields, 0, sizeof(model.fields));
    memset(model.counters, 0, sizeof(model.counters));
    model.error_known = false;
}

bool panel_heishamon_configure(const char *value, uint64_t expiry)
{
    if (!value || expiry < 1000) return false;
    size_t length = 0;
    while (value[length] && length <= PANEL_HEISHAMON_PREFIX_MAX) ++length;
    if (!length || length > PANEL_HEISHAMON_PREFIX_MAX || value[0] == '/' || value[length - 1] == '/') return false;
    if (strchr(value, '+') || strchr(value, '#')) return false;
    if (pthread_mutex_lock(&mutex) != 0) return false;
    memcpy(prefix, value, length + 1);
    stale_ms = expiry;
    memset(&model, 0, sizeof(model));
    pthread_mutex_unlock(&mutex);
    return true;
}

static bool number(const char *text, float minimum, float maximum, bool integer, float *value)
{
    /* strtof alone also accepts hex, NaN and infinity; accept decimal data only. */
    const char *cursor = text;
    if (*cursor == '-' || *cursor == '+') ++cursor;
    bool digit = false, dot = false;
    for (; *cursor; ++cursor) {
        if (*cursor >= '0' && *cursor <= '9') digit = true;
        else if (*cursor == '.' && !dot) dot = true;
        else return false;
    }
    if (!digit) return false;
    errno = 0;
    char *end;
    float parsed = strtof(text, &end);
    if (errno || *end || !isfinite(parsed) || parsed < minimum || parsed > maximum) return false;
    if (integer && truncf(parsed) != parsed) return false;
    *value = parsed;
    return true;
}

bool panel_heishamon_receive(const char *topic, const void *payload, size_t length, uint64_t now_ms)
{
    if (!topic || (!payload && length)) return false;
    if (pthread_mutex_lock(&mutex) != 0) return false;
    bool handled = false;
    size_t prefix_length = strlen(prefix);
    if (strncmp(topic, prefix, prefix_length) || topic[prefix_length] != '/') goto done;
    const char *name = topic + prefix_length + 1;
    int field = -1;
    for (int i = 0; i < PANEL_HM_FIELD_COUNT; ++i) {
        if (!strcmp(name, definitions[i].topic)) { field = i; break; }
    }
    int counter = -1;
    for (int i = 0; i < PANEL_HM_COUNTER_COUNT; ++i) {
        if (!strcmp(name, counter_topics[i])) { counter = i; break; }
    }
    bool availability = !strcmp(name, "LWT");
    bool error = !strcmp(name, "main/Error");
    if (field < 0 && counter < 0 && !availability && !error) goto done;
    handled = true;
    char text[64] = {0};
    bool text_valid = length > 0 && length < sizeof(text);
    if (text_valid) {
        memcpy(text, payload, length);
        text_valid = memchr(text, '\0', length) == NULL;
        if (text_valid) {
            while (length && isspace((unsigned char)text[length - 1])) text[--length] = '\0';
            size_t start = 0;
            while (isspace((unsigned char)text[start])) ++start;
            memmove(text, text + start, strlen(text + start) + 1);
        }
    }
    if (availability) {
        if (text_valid && !strcmp(text, "Offline")) {
            model.offline = true;
            clear_readings();
        } else if (text_valid && !strcmp(text, "Online")) {
            model.offline = false;
            model.unavailable = false;
        }
        goto done;
    }
    if (model.offline) goto done;  // Require a new Online after an explicit Offline.
    model.received = true;
    model.unavailable = false;
    model.last_message_ms = now_ms;
    if (counter >= 0) {
        panel_hm_counter_reading_t *reading = &model.counters[counter];
        reading->known = text_valid && counter_number(text, &reading->value);
        reading->updated_ms = now_ms;
    } else if (error) {
        model.error_known = text_valid && (!strcmp(text, "No error") ||
            (strlen(text) == 3 && (text[0] == 'H' || text[0] == 'F') &&
             isxdigit((unsigned char)text[1]) && isxdigit((unsigned char)text[2])));
        if (model.error_known) {
            memcpy(model.error, text, strlen(text) + 1);
            model.error_ms = now_ms;
        }
    } else {
        panel_hm_reading_t *reading = &model.fields[field];
        bool legacy_power = field >= PANEL_HM_HEAT_IN && field <= PANEL_HM_COOL_OUT;
        bool extra_power = field >= PANEL_HM_EXTRA_HEAT_IN && field <= PANEL_HM_EXTRA_COOL_OUT;
        // A missing legacy sensor (-200) alone does not prove that the model
        // supports extra data. Switch only after an actual extra topic arrives.
        if (extra_power) model.extra_seen = true;
        if (legacy_power) model.legacy_seen = true;
        float value = 0;
        bool known = text_valid && number(text, definitions[field].minimum,
            definitions[field].maximum, definitions[field].integer, &value);
        if ((field == PANEL_HM_MODE || field == PANEL_HM_VALVE) && known && reading->known && reading->value != value) {
            model.power_epoch_ms = now_ms;
            model.power_epoch_known = true;
        }
        reading->known = known;
        reading->value = value;
        reading->updated_ms = now_ms;
    }
done:
    pthread_mutex_unlock(&mutex);
    return handled;
}

static bool fresh(uint64_t now, uint64_t then)
{
    return now >= then && now - then <= stale_ms;
}

void panel_heishamon_snapshot(uint64_t now_ms, panel_hm_snapshot_t *snapshot)
{
    if (!snapshot) return;
    memset(snapshot, 0, sizeof(*snapshot));
    if (pthread_mutex_lock(&mutex) != 0) return;
    snapshot->status = model.unavailable ? PANEL_HM_UNAVAILABLE : model.offline ? PANEL_HM_OFFLINE :
        !model.received ? PANEL_HM_WAITING : !fresh(now_ms, model.last_message_ms) ? PANEL_HM_STALE : PANEL_HM_LIVE;
    snapshot->power_source = model.extra_seen ? PANEL_HM_POWER_EXTRA :
        model.legacy_seen ? PANEL_HM_POWER_LEGACY : PANEL_HM_POWER_UNKNOWN;
    if (snapshot->status != PANEL_HM_LIVE) goto done;
    for (int i = 0; i < PANEL_HM_FIELD_COUNT; ++i) {
        snapshot->fields[i] = model.fields[i];
        snapshot->fields[i].known &= fresh(now_ms, model.fields[i].updated_ms);
    }
    for (int i = 0; i < PANEL_HM_COUNTER_COUNT; ++i) {
        snapshot->counters[i] = model.counters[i];
        snapshot->counters[i].known &= fresh(now_ms, model.counters[i].updated_ms);
    }
    if (model.extra_seen) {
        for (int i = PANEL_HM_HEAT_IN; i <= PANEL_HM_COOL_OUT; ++i) snapshot->fields[i].known = false;
    }
    snapshot->error_known = model.error_known && fresh(now_ms, model.error_ms);
    if (snapshot->error_known) memcpy(snapshot->error, model.error, sizeof(snapshot->error));
    panel_hm_reading_t *fields = snapshot->fields;
    if (fields[PANEL_HM_FLOW_TEMP].known && fields[PANEL_HM_RETURN_TEMP].known) {
        snapshot->delta_t = fields[PANEL_HM_FLOW_TEMP];
        snapshot->delta_t.value -= fields[PANEL_HM_RETURN_TEMP].value;
    }
    if (fields[PANEL_HM_HEATING_MODE].known && fields[PANEL_HM_HEATING_MODE].value == 0 &&
        fields[PANEL_HM_ZONE_REQUEST].known && fields[PANEL_HM_ZONE_REQUEST].value >= -5 &&
        fields[PANEL_HM_ZONE_REQUEST].value <= 5) snapshot->curve_correction = fields[PANEL_HM_ZONE_REQUEST];
    if (!fields[PANEL_HM_VALVE].known || !fields[PANEL_HM_MODE].known) goto done;
    int mode = (int)fields[PANEL_HM_MODE].value;
    if (mode == 3 && fields[PANEL_HM_VALVE].value == 0) goto done;
    bool cooling = mode == 1 || mode == 5 || mode == 7 || mode == 8;
    int input = fields[PANEL_HM_VALVE].value == 1 ? PANEL_HM_DHW_IN : cooling ? PANEL_HM_COOL_IN : PANEL_HM_HEAT_IN;
    if (model.extra_seen) input += PANEL_HM_EXTRA_HEAT_IN - PANEL_HM_HEAT_IN;
    if (model.power_epoch_known) {
        // HeishaMon publishes on change: an unchanged power value can be older
        // than its counterpart. Keep it until expiry, but never carry it across
        // a real mode/valve change. Allow two seconds for one decoded data burst.
        for (int i = input; i <= input + 1; ++i) {
            if (model.power_epoch_ms > fields[i].updated_ms && model.power_epoch_ms - fields[i].updated_ms > 2000)
                fields[i].known = false;
        }
    }
    snapshot->electrical_power = fields[input];
    snapshot->thermal_power = fields[input + 1];
    if (!fields[input].known || !fields[input + 1].known || fields[input].value <= 0 ||
        !fields[PANEL_HM_COMPRESSOR].known || fields[PANEL_HM_COMPRESSOR].value <= 0 ||
        !fields[PANEL_HM_POWER_STATE].known || fields[PANEL_HM_POWER_STATE].value == 0 ||
        !fields[PANEL_HM_DEFROST].known || fields[PANEL_HM_DEFROST].value != 0) goto done;
    snapshot->cop = fields[input + 1].value / fields[input].value;
    snapshot->cop_known = isfinite(snapshot->cop) && snapshot->cop > 0 && snapshot->cop <= 20;
done:
    pthread_mutex_unlock(&mutex);
}

void panel_heishamon_transport_lost(void)
{
    if (pthread_mutex_lock(&mutex) != 0) return;
    model.unavailable = true;
    clear_readings();
    pthread_mutex_unlock(&mutex);
}
