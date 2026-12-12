#pragma once
#include "panel_mqtt_client.h"

/* Private second MQTT client: fixed client ID fences the preceding CV owner.
 * It never automatically reconnects after takeover by a newer panel. */
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_start(const char *host, int port, const char *client_id,
    const char *topic, const char *online, const char *offline);
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_poll(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_ready(void);
/* Sticky for this attempt: the broker accepted CONNECT, even if later displaced. */
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_claimed(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_announce(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_lease_cv(const char *topic, const char *payload);
PANEL_MQTT_CLIENT_API void panel_mqtt_lease_stop(void);
