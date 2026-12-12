#!/usr/bin/env python3
"""Check arbitration state with a fake clock and ownership transport."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#define _POSIX_C_SOURCE 200809L
#include "panel_master.h"
#include "panel_mqtt_lease.h"
#include "panel_heishamon.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
static uint64_t now_ms = 100;
static bool ready, healthy = true;
static int starts, sends;
static int reported_mode = 3, sensor = 0;
static float measured = 20.4f;
void panel_room_control_input(panel_room_control_input_t *input) {
    *input = (panel_room_control_input_t){
        .temperature = {.known = true, .value = measured},
        .target = {.known = true, .value = 20.5f}
    };
}
static int reported_power = 1;
static bool defrost;
static const char *expected_payload = "3", *expected_command = "pump/commands/SetOperationMode";
static uint64_t session = 1;
static bool mqtt_live = true, slow_announcement, cancel_announcement;
int aquarea_test_clock(clockid_t clock, struct timespec *time) {
    (void)clock; time->tv_sec = now_ms / 1000; time->tv_nsec = (now_ms % 1000) * 1000000; return 0;
}
bool panel_heishamon_prefix(char *output, size_t capacity)
{ assert(capacity > 4); strcpy(output, "pump"); return true; }
bool panel_mqtt_lease_start(const char *host, int port, const char *id,
                            const char *topic, const char *online, const char *offline) {
    assert(!strcmp(host, "fixture") && port == 1883);
    assert(strlen(id) == 22 && !strncmp(id, "aq-cv-", 6));
    assert(!strcmp(topic, "aquarea_panel/pump/cv_master"));
    assert(strlen(online) == 39 && strlen(offline) == 40);
    ++starts; return true;
}
bool panel_mqtt_lease_poll(void) { return healthy; }
bool panel_mqtt_lease_ready(void) { return ready; }
bool panel_mqtt_lease_claimed(void) { return ready; }
bool panel_mqtt_lease_announce(void) { if (slow_announcement) now_ms += 16000; if (cancel_announcement) panel_master_cancel_cv(); return healthy; }
void panel_heishamon_snapshot(uint64_t now, panel_hm_snapshot_t *state) {
    (void)now; memset(state, 0, sizeof(*state)); state->mqtt_generation = session;
    state->mqtt_status = mqtt_live ? PANEL_HM_LIVE : PANEL_HM_UNAVAILABLE;
    state->fields[PANEL_HM_ZONE_SENSOR] = (panel_hm_reading_t){.known=true, .value=sensor};
    state->fields[PANEL_HM_ZONE_REQUEST] = (panel_hm_reading_t){.known=true, .value=20};
    state->fields[PANEL_HM_MODE].known = true;
    state->fields[PANEL_HM_MODE].value = reported_mode;
    state->fields[PANEL_HM_POWER_STATE].known = true;
    state->fields[PANEL_HM_POWER_STATE].value = reported_power;
    state->fields[PANEL_HM_TANK_TARGET].known = true;
    state->fields[PANEL_HM_DEFROST].known = true;
    state->fields[PANEL_HM_DEFROST].value = defrost;
}
bool panel_mqtt_lease_cv(const char *topic, const char *payload) {
    assert(!strcmp(topic, expected_command) && !strcmp(payload, expected_payload)); ++sends; return healthy;
}
void panel_mqtt_lease_stop(void) {}
int main(int argc, char **argv) {
    (void)argv;
    assert(!panel_master_can_heat());
    assert(panel_master_init());
    panel_master_join();
    if (argc > 1) {
        healthy = false;
        panel_master_tick("fixture", 1883); assert(starts == 1);
        healthy = true; now_ms += 2001;
        panel_master_tick("fixture", 1883); assert(starts == 2);
        puts("Initial connect failure retries the new panel's claim promptly.");
        return 0;
    }
    panel_master_tick("fixture", 1883); assert(starts == 1 && !panel_master_can_heat());
    ready = true;
    panel_master_tick("fixture", 1883); assert(panel_master_can_heat());
    assert(!panel_master_queue_cv("pump/commands/SetOperationMode", "1", now_ms + 15000, session));
    assert(!panel_master_queue_cv("other", "3", now_ms + 15000, session));
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 15000, session));
    assert(!panel_master_queue_cv("pump/commands/SetOperationMode", "4", now_ms + 15000, session));
    panel_master_tick("fixture", 1883); assert(sends == 1);
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 1, session));
    now_ms += 2;
    panel_master_tick("fixture", 1883); assert(sends == 1); // Expired while queued.
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 15000, session));
    ++session;
    panel_master_tick("fixture", 1883); assert(sends == 1); // MQTT settings/session changed.
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 15000, session));
    mqtt_live = false;
    panel_master_tick("fixture", 1883); assert(sends == 1); // Feedback lost.
    mqtt_live = true;
    now_ms += 2000;
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 15000, session));
    slow_announcement = true;
    panel_master_tick("fixture", 1883); assert(sends == 1); // Network call crossed deadline.
    slow_announcement = false;
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "3", now_ms + 15000, session));
    healthy = false;
    panel_master_tick("fixture", 1883); assert(!panel_master_can_heat());
    healthy = true;
    const char *peer = "online 11111111111111111111111111111111";
    for (unsigned i = 0; i < 20; ++i) {
        now_ms += 2000;
        panel_master_receive("aquarea_panel/pump/cv_master", peer, strlen(peer));
        panel_master_tick("fixture", 1883);
        assert(starts == 1 && !panel_master_can_heat() && sends == 1);
    }
    panel_master_stop(); // A normal data reconnect cannot steal from a live peer.
    panel_master_receive("aquarea_panel/pump/cv_master", peer, strlen(peer));
    panel_master_tick("fixture", 1883); assert(starts == 1);
    now_ms += 16000;
    panel_master_tick("fixture", 1883); assert(starts == 2 && panel_master_can_heat());
    assert(sends == 1); // No replay of the command cancelled on handover.
    panel_master_snapshot_t state;
    panel_master_snapshot(&state);
    assert(strlen(state.self) == 32 && !strcmp(state.self, state.owner));
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "4", now_ms + 15000, session));
    panel_master_cancel_cv();
    panel_master_tick("fixture", 1883); assert(sends == 1);
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "4", now_ms + 15000, session));
    now_ms += 2001; cancel_announcement = true;
    panel_master_tick("fixture", 1883); assert(sends == 1); // Cancel while dispatch waits for heartbeat.
    cancel_announcement = false;
    assert(!panel_master_queue_cv("pump/commands/SetOperationMode", "9", now_ms + 15000, session));
    assert(!panel_master_queue_cv("pump/commands/SetDHWTemp", "39", now_ms + 15000, session));
    expected_payload = "53"; expected_command = "pump/commands/SetDHWTemp";
    assert(panel_master_queue_cv(expected_command, "53", now_ms + 15000, session));
    defrost = true;
    panel_master_tick("fixture", 1883); assert(sends == 1);
    assert(!panel_master_queue_cv(expected_command, "53", now_ms + 15000, session));
    defrost = false;
    assert(panel_master_queue_cv("pump/commands/SetDHWTemp", "53", now_ms + 15000, session));
    panel_master_tick("fixture", 1883); assert(sends == 2);
    assert(panel_master_queue_cv("pump/commands/SetOperationMode", "4", now_ms + 15000, session));
    reported_mode = 0;
    panel_master_tick("fixture", 1883); assert(sends == 2); // External mode change before dispatch.
    assert(!panel_master_queue_cv("pump/commands/SetDHWTemp", "53", now_ms + 15000, session)); // DHW externally Off.
    expected_command = "pump/commands/SetHeatpump"; expected_payload = "1"; reported_power = 0;
    assert(panel_master_queue_cv(expected_command, "1", now_ms + 15000, session));
    panel_master_tick("fixture", 1883); assert(sends == 3);
    reported_power = 1;
    assert(panel_master_queue_cv(expected_command, "0", now_ms + 15000, session));
    reported_power = 0;
    panel_master_tick("fixture", 1883); assert(sends == 3); // External power change cancels pending command.
    expected_command = "pump/commands/SetZ1HeatRequestTemperature"; expected_payload = "23";
    reported_power = 1;
    assert(!panel_master_queue_cv(expected_command, "23", now_ms+15000, session));
    sensor = 2;
    assert(!panel_master_queue_cv(expected_command, "19", now_ms+15000, session));
    assert(!panel_master_queue_cv(expected_command, "23.5", now_ms+15000, session));
    assert(panel_master_queue_cv(expected_command, "23", now_ms+15000, session));
    sensor = 0;
    panel_master_tick("fixture", 1883); assert(sends == 3);
    sensor = 2;
    assert(panel_master_queue_cv(expected_command, "23", now_ms+15000, session));
    measured = 20.5f;
    panel_master_tick("fixture", 1883); assert(sends == 3);
    expected_payload = "19";
    assert(panel_master_queue_cv(expected_command, "19", now_ms+15000, session));
    panel_master_tick("fixture", 1883); assert(sends == 4);
    uint64_t generation = state.generation;
    panel_master_stop();
    char own[48]; snprintf(own, sizeof(own), "online %s", state.self);
    panel_master_receive("aquarea_panel/pump/cv_master", own, strlen(own));
    assert(!panel_master_can_heat()); // A retained claim cannot grant authority.
    panel_master_receive(NULL, peer, strlen(peer));
    panel_master_receive("aquarea_panel/pump/cv_master", "online invalid", 14);
    panel_master_join();
    panel_master_tick("fixture", 1883);
    panel_master_snapshot(&state);
    assert(starts == 3 && state.master && state.generation > generation);
    puts("Master state: takeover, reconnect, failover, validation and cancellation passed.");
}
'''
with tempfile.TemporaryDirectory(prefix='aquarea-master-test-') as temporary:
    directory = Path(temporary)
    (directory / 'test.c').write_text(HARNESS)
    binary = directory / 'probe'
    subprocess.run([*shlex.split(os.environ.get('HOST_CC', 'cc')), '-std=c11', '-D_POSIX_C_SOURCE=200809L',
        '-Dclock_gettime=aquarea_test_clock', '-Wall', '-Wextra', '-Werror', '-pthread',
        '-fsanitize=address,undefined', '-I', str(ROOT / 'main'), str(ROOT / 'main/panel_master.c'),
        str(directory / 'test.c'), '-lm', '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=5)
    subprocess.run([str(binary), 'initial-connect-retry'], check=True, timeout=5)
