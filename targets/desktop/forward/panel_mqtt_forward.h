#pragma once

/* Only these entry points are exported; client-library symbols stay private. */
#define PANEL_FORWARD_API __attribute__((visibility("default")))
PANEL_FORWARD_API int panel_mqtt_forward_start(const char *address, int port);
PANEL_FORWARD_API void panel_mqtt_forward_receive(const char *topic, const void *payload,
                                                int length, int qos, int retain);
PANEL_FORWARD_API void panel_mqtt_forward_stop(void);
