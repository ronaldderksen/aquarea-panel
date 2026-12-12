#define _POSIX_C_SOURCE 200809L
#include "panel_settings.h"
#include "panel_control.h"
#include "panel_settings_platform.h"
#include "panel_time.h"
#include "panel_heishamon.h"
#include "cJSON.h"
#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <arpa/inet.h>
#ifdef ESP_PLATFORM
#include "esp_pthread.h"
#endif

#define RESPONSE_CAPACITY (64 * 1024)
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
/* Serialize storage with the revision check, without holding the model lock during I/O. */
static pthread_mutex_t tank_storage_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_t worker;
static atomic_bool stopping;
static bool started, requested;
static unsigned generation;
static panel_settings_snapshot_t state;

bool panel_settings_cancelled(void) { return atomic_load(&stopping); }

bool panel_settings_normalize_host(const char *input, char *output, size_t capacity)
{
    if (!input || !output || !capacity) return false;
    while (isspace((unsigned char)*input)) ++input;
    if (!strncmp(input, "http://", 7)) input += 7;
    size_t length = strlen(input);
    while (length && isspace((unsigned char)input[length - 1])) --length;
    if (length && input[length - 1] == '/') --length;
    if (length > PANEL_SETTINGS_HOST_MAX || length >= capacity) return false;
    char host[PANEL_SETTINGS_HOST_MAX + 1];
    memcpy(host, input, length); host[length] = 0;
    if (!length) { output[0] = 0; return true; }
    const char *port = NULL;
    if (host[0] == '[') {
        char *end = strchr(host, ']');
        if (!end || (end[1] && end[1] != ':')) return false;
        *end = 0;
        struct in6_addr ipv6;
        if (inet_pton(AF_INET6, host + 1, &ipv6) != 1) return false;
        *end = ']';
        if (end[1]) port = end + 2;
    } else {
        char *colon = strchr(host, ':');
        size_t hostname_length = colon ? (size_t)(colon - host) : length;
        if (!hostname_length || !isalnum((unsigned char)host[0]) ||
            !isalnum((unsigned char)host[hostname_length - 1])) return false;
        for (size_t i = 0; i < hostname_length; ++i)
            if (!isalnum((unsigned char)host[i]) && host[i] != '-' && host[i] != '.') return false;
        if (colon) port = colon + 1;
    }
    if (port) {
        unsigned value = 0;
        if (!*port) return false;
        for (; *port; ++port) {
            if (*port < '0' || *port > '9' || value > 65535) return false;
            value = value * 10 + (unsigned)(*port - '0');
        }
        if (!value || value > 65535) return false;
    }
    memcpy(output, host, length + 1);
    return true;
}

void panel_settings_init(void)
{
    char tank[8] = "";
    bool tank_known = panel_settings_tank_load(tank, sizeof(tank)) && strlen(tank) == 2 &&
        tank[0] >= '4' && tank[0] <= '7' && tank[1] >= '0' && tank[1] <= '9';
    int tank_value = tank_known ? (tank[0] - '0') * 10 + tank[1] - '0' : 0;
    panel_tank_goal_restore(tank_known && tank_value <= PANEL_TANK_TARGET_MAX ? tank_value : PANEL_TANK_TARGET_DEFAULT, true);
    char dhw[8] = "";
    bool dhw_enabled = panel_settings_dhw_load(dhw, sizeof(dhw)) && !strcmp(dhw, "1");
    panel_control_set_tank_control(dhw_enabled);
    char mqtt[144] = "", mqtt_host[PANEL_SETTINGS_HOST_MAX + 1];
    int mqtt_port;
    bool mqtt_loaded = panel_settings_mqtt_load(mqtt, sizeof(mqtt));
    bool mqtt_external = !strncmp(mqtt, "external ", 9);
    const char *mqtt_address = mqtt_external ? mqtt + 9 :
        !strncmp(mqtt, "internal ", 9) ? mqtt + 9 : "";
    bool mqtt_valid = mqtt_loaded && (!*mqtt || !strncmp(mqtt, "internal ", 9) || mqtt_external) &&
        ((!*mqtt_address && !mqtt_external) ||
         panel_settings_mqtt_address(mqtt_address, mqtt_host, sizeof(mqtt_host), &mqtt_port));
    char target_text[16] = "";
    int target = 0;
    bool target_valid = panel_settings_target_load(target_text, sizeof(target_text)) && *target_text;
    for (size_t i = 0; target_valid && target_text[i]; ++i) {
        if (target_text[i] < '0' || target_text[i] > '9' || target > PANEL_ROOM_TARGET_MAX) target_valid = false;
        else target = target * 10 + target_text[i] - '0';
    }
    target_valid &= target >= PANEL_ROOM_TARGET_MIN && target <= PANEL_ROOM_TARGET_MAX;
    panel_target_restore_local(target, target_valid);
    char listen[PANEL_ROOM_TOPIC_MAX + 1] = "";
    bool listen_loaded = panel_settings_listen_load(listen, sizeof(listen));
    panel_target_select(listen_loaded && (!*listen || panel_target_topic_valid(listen)) ? listen : "");
    char topic[PANEL_ROOM_TOPIC_MAX + 1] = "";
    bool room_loaded = panel_settings_room_load(topic, sizeof(topic));
    bool room_valid = room_loaded && (!*topic || panel_room_topic_valid(topic));
    panel_room_select(room_valid ? topic : "");
    char stored[PANEL_SETTINGS_HOST_MAX + 1] = "", normalized[sizeof(stored)] = "";
    bool loaded = panel_settings_storage_load(stored, sizeof(stored));
    bool valid = panel_settings_normalize_host(stored, normalized, sizeof(normalized));
    pthread_mutex_lock(&mutex);
    memset(&state, 0, sizeof(state));
    /* A corrupt external configuration must not silently enable a listener. */
    state.mqtt_external = !mqtt_valid || mqtt_external;
    if (mqtt_valid) strcpy(state.mqtt_address, mqtt_address);
    state.mqtt_revision = 1;
    panel_heishamon_clear_http();
    if (loaded && valid) strcpy(state.host, normalized);
    snprintf(state.status, sizeof(state.status), "%s", !loaded || !valid ?
        "Cannot read saved address; enter and save it again" :
        *state.host ? "Waiting to load HeishaMon settings" : "Set a HeishaMon address to read settings");
    requested = *state.host != 0;
    ++generation;
    pthread_mutex_unlock(&mutex);
}

bool panel_settings_mqtt_address(const char *input, char *host, size_t capacity, int *port)
{
    if (!input || !host || !capacity || !port) return false;
    while (isspace((unsigned char)*input)) ++input;
    if (!strncmp(input, "mqtt://", 7)) input += 7;
    if (strstr(input, "://") || strchr(input, '/') || strchr(input, '@')) return false;
    char normalized[PANEL_SETTINGS_HOST_MAX + 1];
    if (!panel_settings_normalize_host(input, normalized, sizeof(normalized)) || !*normalized) return false;
    char *start = normalized, *separator;
    if (*start == '[') {
        char *end = strchr(start, ']');
        separator = end[1] ? end + 1 : NULL;
        *end = 0;
        ++start;
    } else separator = strchr(start, ':');
    *port = separator ? atoi(separator + 1) : 1883;
    if (separator) *separator = 0;
    if (strlen(start) >= capacity) return false;
    strcpy(host, start);
    return true;
}

bool panel_settings_save_mqtt(bool external, const char *address)
{
    if (!address) return false;
    char host[PANEL_SETTINGS_HOST_MAX + 1], normalized[PANEL_SETTINGS_HOST_MAX + 1] = "";
    int port;
    if (*address) {
        if (!panel_settings_mqtt_address(address, host, sizeof(host), &port)) return false;
        int length = snprintf(normalized, sizeof(normalized), strchr(host, ':') ? "[%s]:%d" : "%s:%d", host, port);
        if (length <= 0 || (size_t)length >= sizeof(normalized)) return false;
    } else if (external) return false;
    char stored[144];
    snprintf(stored, sizeof(stored), "%s %s", external ? "external" : "internal", normalized);
    if (!panel_settings_mqtt_save(stored)) return false;
    pthread_mutex_lock(&mutex);
    bool changed = state.mqtt_external != external || (external && strcmp(state.mqtt_address, normalized));
    state.mqtt_external = external;
    strcpy(state.mqtt_address, normalized);
    if (changed) {
        ++state.mqtt_revision;
        panel_heishamon_transport_lost();
    }
    pthread_mutex_unlock(&mutex);
    return true;
}

bool panel_settings_save_tank_target(int value)
{
    if (value < PANEL_TANK_TARGET_MIN || value > PANEL_TANK_TARGET_MAX) return false;
    char text[8]; snprintf(text, sizeof(text), "%d", value);
    pthread_mutex_lock(&tank_storage_mutex);
    bool saved = panel_settings_tank_save(text) && panel_tank_goal_set(value);
    if (saved) {
        panel_tank_goal_t goal;
        panel_tank_goal_snapshot(&goal);
        if (goal.known && goal.value == value) panel_tank_goal_saved(goal.revision);
    }
    pthread_mutex_unlock(&tank_storage_mutex);
    return saved;
}

bool panel_settings_adjust_tank_target(int step)
{
    if (step != -1 && step != 1) return false;
    panel_cv_command_snapshot_t control;
    panel_control_snapshot(&control);
    return control.tank_target_known && panel_settings_save_tank_target(control.tank_target + step);
}

bool panel_settings_save_independent_tank_control(bool enabled)
{
    if (enabled) {
        panel_tank_goal_t goal; panel_tank_goal_snapshot(&goal);
        if (!goal.known && !panel_settings_save_tank_target(PANEL_TANK_TARGET_DEFAULT)) return false;
    }
    if (!panel_settings_dhw_save(enabled ? "1" : "0")) return false;
    panel_control_set_tank_control(enabled);
    return true;
}

bool panel_settings_save_target_topic(const char *topic)
{
    if (!topic || (*topic && !panel_target_topic_valid(topic))) return false;
    if (!panel_settings_listen_save(topic)) return false;
    return panel_target_select(topic);
}

bool panel_settings_save_room_target(int tenths)
{
    if (tenths < PANEL_ROOM_TARGET_MIN || tenths > PANEL_ROOM_TARGET_MAX) return false;
    char text[16];
    snprintf(text, sizeof(text), "%d", tenths);
    if (!panel_settings_target_save(text)) return false;
    panel_target_local(tenths);
    return true;
}

bool panel_settings_save_room_sensor(const char *topic)
{
    if (!topic || (*topic && !panel_room_topic_valid(topic))) return false;
    if (!panel_settings_room_save(topic)) return false;
    return panel_room_select(topic);
}

bool panel_settings_save_host(const char *input)
{
    char host[PANEL_SETTINGS_HOST_MAX + 1];
    if (!panel_settings_normalize_host(input, host, sizeof(host))) return false;
    if (!panel_settings_storage_save(host)) return false;
    pthread_mutex_lock(&mutex);
    strcpy(state.host, host);
    ++generation;
    panel_heishamon_clear_http();
    requested = *host != 0;
    snprintf(state.status, sizeof(state.status), "%s", *host ?
             "Saved; waiting to load settings" : "Saved; automatic reading disabled");
    pthread_mutex_unlock(&mutex);
    return true;
}

void panel_settings_reload(void)
{
    pthread_mutex_lock(&mutex);
    if (*state.host) {
        ++generation;
        requested = true;
        snprintf(state.status, sizeof(state.status), "Waiting to reload settings");
    }
    pthread_mutex_unlock(&mutex);
}

void panel_settings_snapshot(panel_settings_snapshot_t *snapshot)
{
    pthread_mutex_lock(&mutex);
    *snapshot = state;
    pthread_mutex_unlock(&mutex);
}

/* Bound recursion before entering cJSON, including IDF's default build. */
static cJSON *parse_json(const char *text)
{
    unsigned depth = 0;
    bool string = false, escape = false;
    for (const char *p = text; *p; ++p) {
        if (string) {
            if (escape) escape = false;
            else if (*p == '\\') {
                if (!strncmp(p, "\\u0000", 6)) return NULL;
                escape = true;
            }
            else if (*p == '"') string = false;
        } else if (*p == '"') string = true;
        else if (*p == '{' || *p == '[') { if (++depth > 16) return NULL; }
        else if (*p == '}' || *p == ']') { if (!depth--) return NULL; }
    }
    if (string || depth) return NULL;
    return cJSON_ParseWithOpts(text, NULL, true);
}

static bool current(unsigned version)
{
    pthread_mutex_lock(&mutex);
    bool same = version == generation;
    pthread_mutex_unlock(&mutex);
    return same && !panel_settings_cancelled();
}

/* Temporary request buffers only. Parameter definitions and live values belong
 * exclusively to panel_heishamon, shared with the MQTT receiver. */
static int parse_entry(const cJSON *entry, const bool *wanted, panel_hm_http_update_t *updates,
                       bool *seen, bool extra)
{
    const cJSON *topic = cJSON_GetObjectItemCaseSensitive(entry, "Topic");
    const cJSON *name = cJSON_GetObjectItemCaseSensitive(entry, "Name");
    const cJSON *value = cJSON_GetObjectItemCaseSensitive(entry, "Value");
    if (!cJSON_IsString(topic) || !cJSON_IsString(name)) return -1;
    for (unsigned i = 0; i < PANEL_HM_PARAMETER_COUNT; ++i) {
        const panel_hm_definition_t *definition = panel_heishamon_definition(i);
        if (!wanted[i] || strcmp(topic->valuestring, definition->http_topic) ||
            strcmp(name->valuestring, strchr(definition->topic, '/') + 1) ||
            (!strncmp(definition->topic, "extra/", 6)) != extra) continue;
        updates[i].parameter = i;
        updates[i].length = 0;
        if (seen[i]) return (int)i; // Duplicate values invalidate instead of picking one.
        seen[i] = true;
        if (cJSON_IsString(value)) {
            size_t length = strlen(value->valuestring);
            if (length < sizeof(updates[i].payload)) {
                memcpy(updates[i].payload, value->valuestring, length);
                updates[i].length = length;
            }
        } else if (cJSON_IsNumber(value) && isfinite(value->valuedouble) &&
                   (i >= PANEL_HM_FIELD_COUNT || (value->valuedouble >= definition->minimum &&
                                                value->valuedouble <= definition->maximum)) &&
                   (!definition->integer || trunc(value->valuedouble) == value->valuedouble)) {
            // Decimal notation keeps exact uint32 counters and uses the same
            // strict scalar parser as MQTT, without locale/exponent surprises.
            int count = snprintf(updates[i].payload, sizeof(updates[i].payload), "%.10f", value->valuedouble);
            if (count > 0 && (size_t)count < sizeof(updates[i].payload)) {
                while (count && updates[i].payload[count - 1] == '0') --count;
                if (count && updates[i].payload[count - 1] == '.') --count;
                updates[i].length = (size_t)count;
            }
        }
        return (int)i;
    }
    return -1;
}

static bool apply(unsigned version, const panel_hm_http_update_t *updates, const bool *seen,
                  uint64_t ticket)
{
    panel_hm_http_update_t batch[PANEL_HM_PARAMETER_COUNT];
    unsigned count = 0;
    for (unsigned i = 0; i < PANEL_HM_PARAMETER_COUNT; ++i)
        if (seen[i]) batch[count++] = updates[i];
    pthread_mutex_lock(&mutex);
    bool same = version == generation && !panel_settings_cancelled();
    if (same) panel_heishamon_http_apply(batch, count, ticket, panel_now_ms());
    pthread_mutex_unlock(&mutex);
    return same;
}

static void missing(unsigned version, unsigned parameter, uint64_t ticket)
{
    pthread_mutex_lock(&mutex);
    if (version == generation && !panel_settings_cancelled())
        panel_heishamon_http_missing(parameter, ticket, panel_now_ms());
    pthread_mutex_unlock(&mutex);
}

static int http_get(const char *host, const char *path, char *body, size_t capacity)
{
    uint64_t started_ms = panel_now_ms();
    fprintf(stderr, "HeishaMon HTTP: GET http://%s%s\n", host, path);
    int status = panel_settings_http_get(host, path, body, capacity);
    if (status)
        fprintf(stderr, "HeishaMon HTTP: GET http://%s%s -> HTTP %d (%llu ms)\n",
                host, path, status, (unsigned long long)(panel_now_ms() - started_ms));
    else
        fprintf(stderr, "HeishaMon HTTP: GET http://%s%s -> failed or cancelled (%llu ms)\n",
                host, path, (unsigned long long)(panel_now_ms() - started_ms));
    return status;
}

typedef struct { bool success, attempted, readable; } fetch_result_t;

static fetch_result_t fetch(const char *host, unsigned version, bool force, const bool *wanted, uint64_t ticket)
{
    fetch_result_t result = {0};
    char *body = malloc(RESPONSE_CAPACITY);
    if (!body) return result;
    panel_hm_http_update_t updates[PANEL_HM_PARAMETER_COUNT] = {0};
    bool seen[PANEL_HM_PARAMETER_COUNT] = {false};
    unsigned count = 0;
    for (unsigned i = 0; i < PANEL_HM_PARAMETER_COUNT; ++i) count += wanted[i];
    bool success = true, extra_available = true;
    if (force || count > 1) {
        result.attempted = true;
        int status = http_get(host, "/json", body, RESPONSE_CAPACITY);
        cJSON *document = status == 200 ? parse_json(body) : NULL;
        const cJSON *main_values = cJSON_GetObjectItemCaseSensitive(document, "heatpump");
        if (status != 404 && !cJSON_IsArray(main_values)) success = false;
        if (cJSON_IsArray(main_values)) {
            result.readable = true;
            const cJSON *extra_values = cJSON_GetObjectItemCaseSensitive(document, "heatpump extra");
            extra_available = cJSON_IsArray(extra_values) && cJSON_GetArraySize(extra_values) > 0;
            const cJSON *entry;
            cJSON_ArrayForEach(entry, main_values) parse_entry(entry, wanted, updates, seen, false);
            if (cJSON_IsArray(extra_values)) {
                cJSON_ArrayForEach(entry, extra_values) parse_entry(entry, wanted, updates, seen, true);
            }
        }
        cJSON_Delete(document);
        if (success) success = apply(version, updates, seen, ticket);
    }
    // Query only missing parameters used by this app. An absent extra block is
    // unsupported, not a reason to probe six nonexistent power channels.
    for (unsigned i = 0; success && i < PANEL_HM_PARAMETER_COUNT && current(version); ++i) {
        if (!wanted[i] || seen[i]) continue;
        const panel_hm_definition_t *definition = panel_heishamon_definition(i);
        if (!extra_available && !strncmp(definition->topic, "extra/", 6)) {
            missing(version, i, ticket);
            continue;
        }
        // A newly arrived MQTT publication makes a formerly stale HTTP query
        // unnecessary. Force/reload still reads all originally requested values.
        bool due[PANEL_HM_PARAMETER_COUNT];
        panel_heishamon_http_plan(panel_now_ms(), force, due);
        if (!force && !due[i]) continue;
        char path[40]; snprintf(path, sizeof(path), "/json?topic=%s", definition->http_topic);
        result.attempted = true;
        int status = http_get(host, path, body, RESPONSE_CAPACITY);
        if (status == 404) { missing(version, i, ticket); continue; }
        if (status != 200) { success = false; break; }
        cJSON *document = parse_json(body);
        if (!document) { success = false; break; }
        int parsed = parse_entry(document, wanted, updates, seen, !strncmp(definition->topic, "extra/", 6));
        cJSON_Delete(document);
        if (parsed != (int)i) { success = false; break; }
        result.readable = true;
        // Commit just this response, using the cycle's original revision so an
        // intervening MQTT update is never replaced by an older HTTP result.
        bool single[PANEL_HM_PARAMETER_COUNT] = {false}; single[i] = true;
        success = apply(version, updates, single, ticket);
    }
    free(body);
    result.success = success;
    return result;
}

static void *settings_worker(void *argument)
{
    (void)argument;
    unsigned retry_seconds = 5, retry_version = 0;
    uint64_t retry_at = 0, tank_save_retry = 0;
    const struct timespec delay = {.tv_nsec = 100000000};
    while (!panel_settings_cancelled()) {
        if (panel_now_ms() >= tank_save_retry) {
            int goal;
            uint64_t goal_revision;
            pthread_mutex_lock(&tank_storage_mutex);
            if (panel_tank_goal_save(&goal, &goal_revision)) {
                char text[8];
                snprintf(text, sizeof(text), "%d", goal);
                if (panel_settings_tank_save(text)) panel_tank_goal_saved(goal_revision);
                else {
                    fprintf(stderr, "Cannot save received tank target, retrying in 5 seconds\n");
                    tank_save_retry = panel_now_ms() + 5000;
                }
            }
            pthread_mutex_unlock(&tank_storage_mutex);
        }
        char host[PANEL_SETTINGS_HOST_MAX + 1];
        bool wanted[PANEL_HM_PARAMETER_COUNT];
        pthread_mutex_lock(&mutex);
        unsigned version = generation;
        bool force = requested;
        bool run = *state.host && (force || version != retry_version || panel_now_ms() >= retry_at);
        uint64_t ticket = 0;
        if (run) {
            ticket = panel_heishamon_http_plan(panel_now_ms(), force, wanted);
            run = false;
            for (unsigned i = 0; i < PANEL_HM_PARAMETER_COUNT; ++i) run |= wanted[i];
        }
        if (run && !panel_settings_network_ready()) {
            snprintf(state.status, sizeof(state.status), "Waiting for network to read HeishaMon data");
            run = false;
        }
        if (run) {
            strcpy(host, state.host);
            snprintf(state.status, sizeof(state.status), "Reading HeishaMon data...");
            requested = false;
        }
        pthread_mutex_unlock(&mutex);
        if (!run) { nanosleep(&delay, NULL); continue; }
        if (version != retry_version) retry_seconds = 5;
        fetch_result_t result = fetch(host, version, force, wanted, ticket);
        pthread_mutex_lock(&mutex);
        if (version == generation && !panel_settings_cancelled()) {
            if (result.attempted)
                panel_heishamon_http_result(result.success && result.readable, panel_now_ms());
            retry_version = version;
            if (result.success) {
                snprintf(state.status, sizeof(state.status), "%s", result.readable ? "HeishaMon data refreshed" :
                    result.attempted ? "Used HeishaMon JSON parameters are unavailable" : "HeishaMon data already current via MQTT");
                retry_at = 0;
                retry_seconds = 5;
            } else {
                snprintf(state.status, sizeof(state.status), "Cannot read HeishaMon data; retrying in %u s", retry_seconds);
                retry_at = panel_now_ms() + retry_seconds * 1000;
                retry_seconds = retry_seconds < 20 ? retry_seconds * 2 : 30;
            }
            fprintf(stderr, "HeishaMon HTTP: %s\n", state.status);
        }
        pthread_mutex_unlock(&mutex);
    }
    return NULL;
}

bool panel_settings_start(void)
{
    if (started) return false;
    atomic_store(&stopping, false);
#ifdef ESP_PLATFORM
    esp_pthread_cfg_t config = esp_pthread_get_default_config();
    config.stack_size = 16384;
    config.prio = 3;
    config.thread_name = "panel_settings";
    if (esp_pthread_set_cfg(&config) != ESP_OK) return false;
#endif
    started = pthread_create(&worker, NULL, settings_worker, NULL) == 0;
    return started;
}

void panel_settings_stop(void)
{
    if (!started) return;
    atomic_store(&stopping, true);
    pthread_join(worker, NULL);
    started = false;
}
