#!/usr/bin/env python3
"""Exercise broker startup with simulated Wi-Fi/tasks and the real broker API header.

Run after ESP-IDF reconfigure has downloaded Mosquitto for either board.
This does not compile firmware or test real sockets, Wi-Fi, or broker internals.
"""

import os
from pathlib import Path
import shlex
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
component = next(
    (root / f"targets/{profile}/managed_components/espressif__mosquitto"
     for profile in ("s3", "p4")
     if (root / f"targets/{profile}/managed_components/espressif__mosquitto/port/include/mosq_broker.h").exists()),
    None,
)
if component is None:
    raise SystemExit("Mosquitto headers not found; run ESP-IDF reconfigure first.")

headers = {
    "esp_err.h": """
#pragma once
typedef int esp_err_t;
#define ESP_OK 0
#define ESP_ERR_INVALID_STATE 1
#define ESP_ERR_NO_MEM 2
""",
    "esp_log.h": """
#pragma once
#include <stdarg.h>
static inline void test_log(const char *tag, const char *format, ...) {
    (void)tag; (void)format;
}
#define ESP_LOGI test_log
#define ESP_LOGW test_log
#define ESP_LOGE test_log
""",
    "esp_tls.h": "#pragma once\ntypedef struct esp_tls_cfg_server esp_tls_cfg_server_t;\n",
    "freertos/FreeRTOS.h": """
#pragma once
#include <stddef.h>
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
""",
    "freertos/task.h": """
#pragma once
typedef void (*TaskFunction_t)(void *);
int xTaskCreate(TaskFunction_t task, const char *name, unsigned stack,
                void *argument, unsigned priority, void *handle);
void vTaskDelay(unsigned ticks);
void vTaskDelete(void *handle);
""",
}
harness = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "panel_mqtt.h"
#include "panel_heishamon.h"
#include "panel_time.h"
#include "panel_wifi.h"
#include "mosq_broker.h"
#include "freertos/task.h"

static panel_wifi_state_t wifi = PANEL_WIFI_CONNECTED;
static TaskFunction_t worker;
static int create_fails, delays, runs, deleted, wifi_fails;

panel_wifi_state_t panel_wifi_state(void) { return wifi; }
int xTaskCreate(TaskFunction_t task, const char *name, unsigned stack,
                void *argument, unsigned priority, void *handle) {
    (void)name; (void)argument; (void)priority; (void)handle;
    assert(stack >= 8192);
    if(create_fails) return 0;
    assert(worker == NULL);
    worker = task;
    return 1;
}
void vTaskDelay(unsigned ticks) {
    assert(ticks > 0);
    assert(++delays == 1);
    assert(runs == 0);
    wifi = wifi_fails ? PANEL_WIFI_FAILED : PANEL_WIFI_CONNECTED;
}
void vTaskDelete(void *handle) { assert(handle == NULL); ++deleted; }
int mosq_broker_run(struct mosq_broker_config *config) {
    assert(wifi == PANEL_WIFI_CONNECTED);
    assert(++runs == 1);
    assert(strcmp(config->host, "0.0.0.0") == 0);
    assert(config->port == 1883);
    assert(config->tls_cfg == NULL);
    assert(config->handle_connect_cb != NULL);
    assert(config->handle_connect_cb("test", NULL, NULL, 0) == 0);
    assert(config->handle_message_cb != NULL);
    config->handle_message_cb("test", "panasonic_heat_pump/main/Main_Outlet_Temp", "32", 2, 0, 1);
    panel_hm_snapshot_t state;
    panel_heishamon_snapshot(panel_now_ms(), &state);
    assert(state.fields[PANEL_HM_FLOW_TEMP].known && state.fields[PANEL_HM_FLOW_TEMP].value == 32);
    assert(panel_room_select("sensors/living_room/temperature"));
    config->handle_message_cb("homey", "sensors/living_room/temperature", "19.6", 4, 1, 1);
    panel_room_snapshot_t room;
    panel_room_snapshot(panel_now_ms(), &room);
    assert(room.count == 1 && room.temperature.known && room.temperature.value > 19);
    assert(panel_target_select("thermostat/living_room/target_temperature"));
    config->handle_message_cb("homey", "thermostat/living_room/target_temperature", "21.6", 4, 1, 1);
    panel_target_snapshot(&room);
    assert(room.temperature.known && room.temperature.value > 21);
    char binary[] = {0, '\n', '"', '\\', (char)0xFF};
    config->handle_message_cb("test", "unrelated/binary", binary, sizeof(binary), 1, 0);
    char large[2048]; memset(large, 'x', sizeof(large));
    config->handle_message_cb("test", "unrelated/large", large, sizeof(large), 0, 1);
    return 1; /* Simulate startup failure: no unsafe automatic retry. */
}
void mosq_broker_stop(void) {}
void panel_mqtt_service_run(void) { panel_mqtt_broker_run(); }
void panel_mqtt_set_tick(void (*callback)(void)) { (void)callback; }
bool panel_mqtt_publish_target(const char *topic, const char *payload) {
    (void)topic; (void)payload; return false;
}
bool panel_mqtt_publish(const char *topic, const char *payload) {
    (void)topic; (void)payload; return false;
}
int main(int argc, char **argv) {
    assert(argc == 2);
    if(strcmp(argv[1], "disabled") == 0) {
        wifi = PANEL_WIFI_DISABLED;
        assert(panel_mqtt_start() == ESP_OK);
        assert(worker == NULL && runs == 0);
        return 0;
    }
    if(strcmp(argv[1], "allocation") == 0) {
        create_fails = 1;
        assert(panel_mqtt_start() == ESP_ERR_NO_MEM);
        assert(worker == NULL);
        create_fails = 0;
    }
    if(strcmp(argv[1], "waiting") == 0 || strcmp(argv[1], "wifi_failed") == 0) {
        wifi = PANEL_WIFI_CONNECTING;
        wifi_fails = strcmp(argv[1], "wifi_failed") == 0;
    }
    assert(panel_mqtt_start() == ESP_OK);
    assert(worker != NULL && runs == 0);
    assert(panel_mqtt_start() == ESP_ERR_INVALID_STATE);
    worker(NULL);
    assert(deleted == 1);
    assert(runs == (wifi_fails ? 0 : 1));
    assert(panel_mqtt_start() == ESP_ERR_INVALID_STATE);
    return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="aquarea-mqtt-test-") as temporary:
    directory = Path(temporary)
    for name, content in headers.items():
        path = directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content)
    source = directory / "test_panel_mqtt.c"
    source.write_text(harness)
    binary = directory / "test_panel_mqtt"
    subprocess.run([
        *shlex.split(os.environ.get("HOST_CC", "cc")),
        "-std=c11", "-D_POSIX_C_SOURCE=200809L", "-Wall", "-Wextra", "-Werror", "-pthread",
        "-I", str(directory), "-I", str(root / "main"),
        "-I", str(component / "port/include"),
        "-I", str(component / "mosquitto/include"),
        str(root / "main/panel_control.c"), str(root / "main/panel_mqtt.c"), str(root / "main/panel_mqtt_broker.c"), str(root / "main/panel_heishamon.c"), str(root / "tests/panel_master_stub.c"), "-lm", str(source), "-o", str(binary),
    ], check=True)
    for scenario in ("disabled", "connected", "waiting", "wifi_failed", "allocation"):
        result = subprocess.run([str(binary), scenario], check=True, timeout=5, capture_output=True, text=True)
        if scenario == "connected":
            assert 'MQTT RX PUBLISH client="test"' in result.stderr
            assert 'topic="unrelated/binary"' in result.stderr
            assert 'payload="\\x00\\x0A\\\"\\\\\\xFF"' in result.stderr
            assert 'bytes=2048' in result.stderr and '[payload truncated]' in result.stderr
            assert max(map(len, result.stderr.splitlines())) < 1024
        print(f"PASS: {scenario}")
