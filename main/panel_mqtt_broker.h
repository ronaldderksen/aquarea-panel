#pragma once

#define PANEL_MQTT_PORT 1883

/* Shared broker configuration. Run exactly one instance in a platform worker. */
int panel_mqtt_broker_run(void);
void panel_mqtt_broker_stop(void);
