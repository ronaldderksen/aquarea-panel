#pragma once
#include <stdbool.h>

/* One client, owned by the MQTT service worker. It is never a bridge. */
#ifdef __GNUC__
#define PANEL_MQTT_CLIENT_API __attribute__((visibility("default")))
#else
#define PANEL_MQTT_CLIENT_API
#endif
typedef void (*panel_mqtt_receive_fn)(const char *, const void *, int, int, int);
typedef void (*panel_mqtt_disconnect_fn)(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_client_start(const char *host, int port, const char *prefix,
    panel_mqtt_receive_fn receive, panel_mqtt_disconnect_fn disconnected);
/* Poll for at most a short interval. False means this client must be destroyed. */
PANEL_MQTT_CLIENT_API bool panel_mqtt_client_poll(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_client_ready(void);
PANEL_MQTT_CLIENT_API bool panel_mqtt_client_publish(const char *topic, const char *payload, bool retain);
PANEL_MQTT_CLIENT_API void panel_mqtt_client_stop(void);
