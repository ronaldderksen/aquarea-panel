#define _POSIX_C_SOURCE 200809L
#include "panel_master.h"
#include "panel_mqtt_lease.h"
#include "panel_tank.h"
#include "panel_room.h"
#include "panel_time.h"
#include <inttypes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#define HEARTBEAT_MS 2000
#define FAILOVER_MS 12000
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static panel_master_snapshot_t state;
static char master_topic[160], fixed_id[24], online[48], offline[48];
static bool initialized, first_claim = true, lease_started, pending, pending_tank;
static char pending_topic[160], pending_payload[4];
static int pending_mode, pending_power, pending_room_target, pending_sensor;
static bool pending_power_known;
static uint64_t command_generation;
static uint64_t last_owner_ms, next_announce_ms, attempt_deadline, retry_at;
static uint64_t pending_deadline, pending_session;
static unsigned jitter_ms;

static void authority(bool allowed)
{
    if (state.master != allowed) {
        state.master = allowed;
        ++state.generation;
        pending = false;
        fprintf(stderr, "CV role: %s panel=%.8s\n", allowed ? "master" : "follower", state.self);
    }
}

bool panel_master_init(void)
{
    if (initialized) return true;
    unsigned char random[16];
#ifdef ESP_PLATFORM
    esp_fill_random(random, sizeof(random));
#else
    int descriptor = open("/dev/urandom", O_RDONLY);
    if (descriptor < 0) return false;
    ssize_t count = read(descriptor, random, sizeof(random));
    close(descriptor);
    if (count != (ssize_t)sizeof(random)) return false;
#endif
    char prefix[PANEL_HEISHAMON_PREFIX_MAX + 1];
    if (!panel_heishamon_prefix(prefix, sizeof(prefix))) return false;
    uint64_t hash = UINT64_C(14695981039346656037);
    for (const unsigned char *p = (const unsigned char *)prefix; *p; ++p)
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    snprintf(fixed_id, sizeof(fixed_id), "aq-cv-%016" PRIx64, hash);
    snprintf(master_topic, sizeof(master_topic), "aquarea_panel/%s/cv_master", prefix);
    pthread_mutex_lock(&mutex);
    for (unsigned i = 0; i < sizeof(random); ++i) snprintf(state.self + i * 2, 3, "%02x", random[i]);
    snprintf(online, sizeof(online), "online %s", state.self);
    snprintf(offline, sizeof(offline), "offline %s", state.self);
    jitter_ms = ((unsigned)random[0] * 256 + random[1]) % 3000;
    initialized = true;
    pthread_mutex_unlock(&mutex);
    return true;
}

void panel_master_snapshot(panel_master_snapshot_t *snapshot)
{
    pthread_mutex_lock(&mutex);
    *snapshot = state;
    pthread_mutex_unlock(&mutex);
}

bool panel_master_can_heat(void)
{
    pthread_mutex_lock(&mutex);
    bool allowed = state.master;
    pthread_mutex_unlock(&mutex);
    return allowed;
}

void panel_master_receive(const char *topic, const void *payload, size_t length)
{
    pthread_mutex_lock(&mutex);
    if (!initialized || !topic || strcmp(topic, master_topic) || !payload ||
        (length != 39 && length != 40)) { pthread_mutex_unlock(&mutex); return; }
    const char *text = payload;
    bool is_online = length == 39 && !memcmp(text, "online ", 7);
    bool is_offline = length == 40 && !memcmp(text, "offline ", 8);
    const char *id = text + (is_online ? 7 : 8);
    bool valid = is_online || is_offline;
    for (unsigned i = 0; valid && i < 32; ++i)
        valid = (id[i] >= '0' && id[i] <= '9') || (id[i] >= 'a' && id[i] <= 'f');
    if (valid && is_online) {
        memcpy(state.owner, id, 32); state.owner[32] = 0;
        last_owner_ms = panel_now_ms();
        /* Observation never grants authority. A broker-acknowledged ownership
         * connection is the only way to become master. */
    } else if (valid && is_offline && !memcmp(state.owner, id, 32)) {
        state.owner[0] = 0;
        if (!memcmp(state.self, id, 32)) authority(false);
    }
    pthread_mutex_unlock(&mutex);
}

void panel_master_cancel_cv(void)
{
    pthread_mutex_lock(&mutex);
    pending = false;
    ++command_generation;
    pthread_mutex_unlock(&mutex);
}

static bool room_target_current(const panel_hm_snapshot_t *model, int target)
{
    panel_room_control_input_t room;
    panel_room_control_input(&room);
    return panel_room_setpoint(model, &room) == target;
}

static int zone_sensor(const panel_hm_snapshot_t *model)
{
    return model->fields[PANEL_HM_ZONE_SENSOR].known ? (int)model->fields[PANEL_HM_ZONE_SENSOR].value : -1;
}

bool panel_master_queue_cv(const char *topic, const char *payload,
                           uint64_t deadline_ms, uint64_t mqtt_generation)
{
    if (!topic || !payload || strlen(topic) >= sizeof(pending_topic) || panel_now_ms() >= deadline_ms) return false;
    char prefix[PANEL_HEISHAMON_PREFIX_MAX + 1], expected[160];
    if (!panel_heishamon_prefix(prefix, sizeof(prefix))) return false;
    snprintf(expected, sizeof(expected), "%s/commands/SetOperationMode", prefix);
    bool mode = !strcmp(topic, expected);
    snprintf(expected, sizeof(expected), "%s/commands/SetDHWTemp", prefix);
    bool tank = !strcmp(topic, expected);
    snprintf(expected, sizeof(expected), "%s/commands/SetHeatpump", prefix);
    bool power = !strcmp(topic, expected);
    snprintf(expected, sizeof(expected), "%s/commands/SetZ1HeatRequestTemperature", prefix);
    bool room = !strcmp(topic, expected);
    int target = 0;
    if (room || tank) {
        if (strlen(payload) != 2 || payload[0] < '0' || payload[0] > '9' ||
            payload[1] < '0' || payload[1] > '9') return false;
        target = (payload[0] - '0') * 10 + payload[1] - '0';
        if (room ? !panel_room_setpoint_valid(target) : (target < 40 || target > 75)) return false;
    } else if (mode) {
        if (strcmp(payload, "0") && strcmp(payload, "3") && strcmp(payload, "4")) return false;
    } else if (!power || (strcmp(payload, "0") && strcmp(payload, "1"))) return false;
    panel_hm_snapshot_t model;
    panel_heishamon_snapshot(panel_now_ms(), &model);
    if (room && !room_target_current(&model, target)) return false;
    pthread_mutex_lock(&mutex);
    bool allowed = state.master && !pending && model.mqtt_status == PANEL_HM_LIVE &&
        model.mqtt_generation == mqtt_generation && model.fields[PANEL_HM_MODE].known && (!tank || panel_tank_write_allowed(&model));
    if (allowed) {
        strcpy(pending_topic, topic);
        strcpy(pending_payload, payload);
        pending_deadline = deadline_ms;
        pending_session = mqtt_generation;
        pending_mode = (int)model.fields[PANEL_HM_MODE].value;
        pending_tank = tank;
        pending_room_target = room ? target : 0;
        pending_sensor = zone_sensor(&model);
        pending_power_known = model.fields[PANEL_HM_POWER_STATE].known;
        pending_power = (int)model.fields[PANEL_HM_POWER_STATE].value;
        pending = true;
        ++command_generation;
    }
    pthread_mutex_unlock(&mutex);
    return allowed;
}

void panel_master_stop(void)
{
    pthread_mutex_lock(&mutex);
    authority(false);
    pending = false;
    if (!strcmp(state.owner, state.self)) state.owner[0] = 0;
    last_owner_ms = panel_now_ms();
    pthread_mutex_unlock(&mutex);
    panel_mqtt_lease_stop();
    lease_started = false;
}

void panel_master_join(void)
{
    panel_master_stop();
    first_claim = true;
    retry_at = 0;
}

void panel_master_tick(const char *host, int port)
{
    if (!initialized) return;
    uint64_t now = panel_now_ms();
    if (!lease_started) {
        pthread_mutex_lock(&mutex);
        bool due = first_claim || (now >= last_owner_ms && now - last_owner_ms >= FAILOVER_MS + jitter_ms);
        pthread_mutex_unlock(&mutex);
        if (!due || now < retry_at) return;
        lease_started = panel_mqtt_lease_start(host, port, fixed_id, master_topic, online, offline);
        attempt_deadline = now + 5000;
        next_announce_ms = now + HEARTBEAT_MS;
        if (!lease_started) { panel_mqtt_lease_stop(); retry_at = now + 2000; return; }
    }
    bool healthy = panel_mqtt_lease_poll();
    if (panel_mqtt_lease_claimed()) first_claim = false;
    if (!healthy || (!panel_mqtt_lease_ready() && now >= attempt_deadline)) {
        panel_master_stop();
        retry_at = now + 2000;
        return;
    }
    if (!panel_mqtt_lease_ready()) return;
    pthread_mutex_lock(&mutex);
    /* Ownership follows the broker connection, never the arrival order of
     * announcements on the independent telemetry connection. */
    authority(true);
    strcpy(state.owner, state.self);
    last_owner_ms = now;
    char topic[sizeof(pending_topic)], value[sizeof(pending_payload)];
    uint64_t deadline = pending_deadline, session = pending_session, generation = state.generation;
    int source_mode = pending_mode;
    bool sends_tank = pending_tank;
    int room_target = pending_room_target, source_sensor = pending_sensor;
    bool source_power_known = pending_power_known;
    int source_power = pending_power;
    uint64_t command_revision = command_generation;
    bool send = pending;
    if (send) { strcpy(topic, pending_topic); strcpy(value, pending_payload); pending = false; }
    pthread_mutex_unlock(&mutex);
    if (now >= next_announce_ms) {
        next_announce_ms = now + HEARTBEAT_MS;
        if (!panel_mqtt_lease_announce()) { panel_master_stop(); return; }
    }
    if (send) {
        now = panel_now_ms();
        panel_hm_snapshot_t model;
        panel_master_snapshot_t master;
        panel_heishamon_snapshot(now, &model);
        panel_master_snapshot(&master);
        pthread_mutex_lock(&mutex);
        bool cancelled = command_generation != command_revision;
        pthread_mutex_unlock(&mutex);
        /* Dispatch may have waited behind networking. Recheck the original
         * command deadline, MQTT session and ownership immediately before send. */
        if (!cancelled && now < deadline && model.mqtt_status == PANEL_HM_LIVE && model.mqtt_generation == session &&
            model.fields[PANEL_HM_MODE].known && model.fields[PANEL_HM_MODE].value == source_mode &&
            (sends_tank ? panel_tank_write_allowed(&model) : zone_sensor(&model) == source_sensor) &&
            (!room_target || room_target_current(&model, room_target)) &&
            (!source_power_known || (model.fields[PANEL_HM_POWER_STATE].known && model.fields[PANEL_HM_POWER_STATE].value == source_power)) &&
            master.master && master.generation == generation && !panel_mqtt_lease_cv(topic, value))
            panel_master_stop();
    }
}
