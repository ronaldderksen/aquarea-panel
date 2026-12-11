#pragma once

#ifndef PANEL_MQTT_PORT
#define PANEL_MQTT_PORT 1883
#endif

/* Shared broker configuration. Run exactly one instance in a platform worker. */
int panel_mqtt_broker_run(void);
void panel_mqtt_broker_stop(void);

#include <stdbool.h>
/* Called only from the broker tick. QoS 0, non-retained, no replay. */
bool panel_mqtt_broker_publish_command(const char *topic, const char *payload);

/* Current room target state, published locally from the broker thread. */
bool panel_mqtt_broker_publish_target(const char *topic, int tenths);
