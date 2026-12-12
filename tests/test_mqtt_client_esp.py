#!/usr/bin/env python3
"""Host-check the actual ESP-MQTT adapter, including fragmented data and errors."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
HEADER = r'''
#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef int esp_err_t;
typedef void *esp_mqtt_client_handle_t;
typedef const char *esp_event_base_t;
#define ESP_OK 0
#define ESP_EVENT_ANY_ID -1
#define MQTT_TRANSPORT_OVER_TCP 1
#define MQTT_PROTOCOL_V_3_1_1 4
enum { MQTT_EVENT_CONNECTED, MQTT_EVENT_SUBSCRIBED, MQTT_EVENT_DATA, MQTT_EVENT_DISCONNECTED, MQTT_EVENT_ERROR, MQTT_EVENT_PUBLISHED };
#define MQTT_ERROR_TYPE_SUBSCRIBE_FAILED 4
typedef struct { int error_type; } esp_mqtt_error_codes_t;
typedef struct {
    char *topic, *data;
    int topic_len, data_len, current_data_offset, total_data_len, qos, retain, msg_id;
    esp_mqtt_error_codes_t *error_handle;
} esp_mqtt_event_t, *esp_mqtt_event_handle_t;
typedef struct {
    struct { struct { const char *hostname; int port, transport; } address; } broker;
    struct { const char *client_id; } credentials;
    struct { int protocol_ver, keepalive;
        struct { const char *topic, *msg; int msg_len, qos; bool retain; } last_will;
    } session;
    struct { int timeout_ms; bool disable_auto_reconnect; } network;
    struct { int stack_size, priority; } task;
    struct { int size, out_size; } buffer;
    struct { int limit; } outbox;
} esp_mqtt_client_config_t;
typedef void (*event_callback_t)(void *, esp_event_base_t, int32_t, void *);
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *);
int esp_mqtt_client_register_event(esp_mqtt_client_handle_t, int, event_callback_t, void *);
int esp_mqtt_client_start(esp_mqtt_client_handle_t);
int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t, const char *, int);
int esp_mqtt_client_publish(esp_mqtt_client_handle_t, const char *, const char *, int, int, int);
int esp_mqtt_client_stop(esp_mqtt_client_handle_t);
int esp_mqtt_client_destroy(esp_mqtt_client_handle_t);
'''
HARNESS = r'''
#include "panel_mqtt_client.h"
#include "panel_mqtt_lease.h"
#include "mqtt_client.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include <time.h>
static event_callback_t callback;
static int subscriptions, publications, deliveries, disconnected, invalid, destroyed;
static uint64_t clock_ms;
static bool early_puback;
int aquarea_test_clock(clockid_t clock, struct timespec *time) {
    (void)clock; time->tv_sec = clock_ms / 1000; time->tv_nsec = clock_ms % 1000 * 1000000; return 0;
}
static char received[128];
esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *config) {
    assert(!strcmp(config->broker.address.hostname, "broker.local") && config->broker.address.port == 1883);
    assert(config->network.disable_auto_reconnect && config->network.timeout_ms <= 4000);
    assert(config->session.protocol_ver == MQTT_PROTOCOL_V_3_1_1);
    if (config->credentials.client_id) {
        assert(!strcmp(config->credentials.client_id, "aq-cv-fixed"));
        assert(config->session.last_will.retain && config->session.last_will.qos == 1);
        assert(!strcmp(config->session.last_will.msg, "offline fixture"));
    }
    return (void *)1;
}
int esp_mqtt_client_register_event(void *client, int id, event_callback_t function, void *argument)
{ (void)client; (void)id; (void)argument; callback = function; return 0; }
int esp_mqtt_client_start(void *client) { (void)client; return 0; }
int esp_mqtt_client_subscribe(void *client, const char *topic, int qos) {
    (void)client; assert(qos == 0 && !strstr(topic, "commands")); ++subscriptions; return subscriptions;
}
int esp_mqtt_client_publish(void *client, const char *topic, const char *payload, int length, int qos, int retain) {
    (void)client; (void)payload; assert(length > 0);
    bool coordination = strstr(topic, "cv_master") != NULL;
    assert(qos == 0 || (coordination && qos == 1));
    assert(retain == (strstr(topic, "target_temperature") != NULL || coordination));
    int mid = ++publications;
    if (coordination && qos == 1 && early_puback) {
        esp_mqtt_event_t ack = {.msg_id = mid};
        callback(NULL, NULL, MQTT_EVENT_PUBLISHED, &ack);
    }
    return mid;
}
int esp_mqtt_client_stop(void *client) { (void)client; return 0; }
int esp_mqtt_client_destroy(void *client) { (void)client; ++destroyed; return 0; }
static void receive(const char *topic, const void *value, int length, int qos, int retain) {
    assert(!strcmp(topic, "pump/main/Main_Outlet_Temp")); (void)qos; (void)retain;
    ++deliveries;
    if (!value) { assert(length == 0); ++invalid; }
    else { assert(length < (int)sizeof(received)); memcpy(received, value, length); received[length] = 0; }
}
static void disconnect(void) { ++disconnected; }
static void event(int id, esp_mqtt_event_t *data) { callback(NULL, NULL, id, data); }
int main(void) {
    assert(panel_mqtt_client_start("broker.local", 1883, "pump", receive, disconnect));
    assert(!panel_mqtt_client_ready());
    esp_mqtt_event_t data = {0};
    event(MQTT_EVENT_CONNECTED, &data); assert(subscriptions == 6);
    for (int i = 0; i < 6; ++i) event(MQTT_EVENT_SUBSCRIBED, &data);
    assert(panel_mqtt_client_ready() && panel_mqtt_client_poll());
    assert(panel_mqtt_client_publish("pump/commands/SetQuietMode", "1", false));
    assert(panel_mqtt_client_publish("thermostat/room/target_temperature", "20.5", true));
    assert(publications == 2);
    data = (esp_mqtt_event_t){.topic = "pump/main/Main_Outlet_Temp", .topic_len = 26,
        .data = "33", .data_len = 2, .total_data_len = 4};
    data.topic_len = (int)strlen(data.topic);
    event(MQTT_EVENT_DATA, &data); assert(deliveries == 0);
    data.topic = NULL; data.topic_len = 0; data.data = ".5"; data.current_data_offset = 2;
    event(MQTT_EVENT_DATA, &data); assert(deliveries == 1 && !strcmp(received, "33.5"));
    data = (esp_mqtt_event_t){.topic = "pump/main/Main_Outlet_Temp", .data = "too long",
        .topic_len = (int)strlen("pump/main/Main_Outlet_Temp"), .data_len = 8, .total_data_len = 100000};
    event(MQTT_EVENT_DATA, &data); assert(deliveries == 2 && invalid == 1);
    event(MQTT_EVENT_DISCONNECTED, &data);
    assert(disconnected == 1 && !panel_mqtt_client_ready() && !panel_mqtt_client_poll());
    assert(!panel_mqtt_client_publish("pump/commands/SetQuietMode", "2", false));
    panel_mqtt_client_stop(); assert(destroyed == 1);
    assert(panel_mqtt_client_start("broker.local", 1883, "pump", receive, disconnect));
    esp_mqtt_error_codes_t error = {.error_type = MQTT_ERROR_TYPE_SUBSCRIBE_FAILED};
    data.error_handle = &error;
    event(MQTT_EVENT_SUBSCRIBED, &data);
    assert(!panel_mqtt_client_poll() && !panel_mqtt_client_ready());
    panel_mqtt_client_stop(); assert(destroyed == 2);
    assert(panel_mqtt_lease_start("broker.local", 1883, "aq-cv-fixed", "aquarea_panel/pump/cv_master",
                                 "online fixture", "offline fixture"));
    assert(!panel_mqtt_lease_ready());
    event(MQTT_EVENT_CONNECTED, &data);
    assert(panel_mqtt_lease_claimed());
    assert(!panel_mqtt_lease_ready()); // CONNACK alone does not confirm the announcement.
    data.msg_id = publications;
    event(MQTT_EVENT_PUBLISHED, &data);
    assert(panel_mqtt_lease_poll());
    assert(panel_mqtt_lease_ready());
    assert(panel_mqtt_lease_cv("pump/commands/SetOperationMode", "4"));
    event(MQTT_EVENT_DISCONNECTED, &data);
    assert(!panel_mqtt_lease_ready() && !panel_mqtt_lease_poll());
    assert(!panel_mqtt_lease_cv("pump/commands/SetOperationMode", "3"));
    panel_mqtt_lease_stop(); assert(destroyed == 3);
    early_puback = true;
    assert(panel_mqtt_lease_start("broker.local", 1883, "aq-cv-fixed", "aquarea_panel/pump/cv_master",
                                 "online fixture", "offline fixture"));
    event(MQTT_EVENT_CONNECTED, &data); // ACK fires before publish returns its ID.
    assert(panel_mqtt_lease_poll() && panel_mqtt_lease_ready());
    early_puback = false;
    int sent = publications;
    assert(panel_mqtt_lease_announce());
    assert(panel_mqtt_lease_announce());
    assert(publications == sent + 1); // Only one unacknowledged heartbeat.
    clock_ms += 5001;
    assert(!panel_mqtt_lease_poll() && !panel_mqtt_lease_ready());
    panel_mqtt_lease_stop(); assert(destroyed == 4);
    puts("ESP MQTT adapter: fragments, subscriptions, retention and disconnect checks passed.");
}
'''
with tempfile.TemporaryDirectory(prefix='aquarea-esp-mqtt-test-') as temporary:
    directory = Path(temporary)
    (directory / 'mqtt_client.h').write_text(HEADER)
    (directory / 'test.c').write_text(HARNESS)
    binary = directory / 'probe'
    subprocess.run([*shlex.split(os.environ.get('HOST_CC', 'cc')), '-std=c11', '-D_POSIX_C_SOURCE=200809L',
        '-Dclock_gettime=aquarea_test_clock', '-Wall', '-Wextra', '-Werror',
        '-fsanitize=address,undefined', '-I', str(directory), '-I', str(ROOT / 'main'),
        str(ROOT / 'main/panel_mqtt_client_esp.c'), str(directory / 'test.c'), '-o', str(binary)], check=True)
    subprocess.run([str(binary)], check=True, timeout=5)
