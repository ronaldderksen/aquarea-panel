#pragma once

#ifndef PANEL_MQTT_PORT
#define PANEL_MQTT_PORT 1883
#endif

/* Shared broker configuration. Run exactly one instance in a platform worker. */
int panel_mqtt_broker_run(void);
void panel_mqtt_broker_stop(void);

#include <stdbool.h>
#include <stdint.h>
/* Called only from the selected MQTT worker. QoS 0, non-retained, no replay. */
bool panel_mqtt_broker_publish_command(const char *topic, const char *payload,
                                       uint64_t deadline_ms, uint64_t mqtt_generation);

/* Retained room target state on the selected MQTT transport. */
bool panel_mqtt_broker_publish_target(const char *topic, int tenths);
/* Shared bounded diagnostics and model parsing for broker/client adapters. */
void panel_mqtt_received(const char *client, const char *topic, const void *payload,
                         int length, int qos, int retain, bool external);

/* Retained UI goal, never a heat-pump command. */
bool panel_mqtt_broker_publish_tank_goal(int value);

/* Automatic controls use the exclusive master connection. */
bool panel_mqtt_broker_publish_owned_command(const char *topic, const char *payload,
                                             uint64_t deadline_ms, uint64_t mqtt_generation);

bool panel_mqtt_broker_publish_tank_function_command(const char *topic, const char *payload,
                                                     uint64_t deadline_ms, uint64_t mqtt_generation);
