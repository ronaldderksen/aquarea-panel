#pragma once

/* Set/clear on the broker thread, before/after mosq_broker_run. */
void panel_mqtt_set_tick(void (*callback)(void));

#include <stdbool.h>
/* Broker-thread only: upstream API, QoS 0 and retain=false. */
bool panel_mqtt_publish(const char *topic, const char *payload);

/* Retained current room target state; separate from non-retained pump commands. */
bool panel_mqtt_publish_target(const char *topic, const char *payload);
/* Set only after the previous transport worker has stopped. NULL selects broker. */
void panel_mqtt_set_publisher(bool (*publish)(const char *, const char *, bool));
/* Broker-thread implementation, bypassing the selected transport callback. */
bool panel_mqtt_publish_local(const char *topic, const char *payload, bool retain);
