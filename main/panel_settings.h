#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PANEL_SETTINGS_HOST_MAX 127
typedef struct {
    char host[PANEL_SETTINGS_HOST_MAX + 1];
    char status[128];
    bool room_target_set;
    int room_target_tenths;
    bool loading;
    uint64_t loaded_ms;
    bool mqtt_external;
    char mqtt_address[PANEL_SETTINGS_HOST_MAX + 1];
    unsigned mqtt_revision;
} panel_settings_snapshot_t;

/* Initialize before GUI/network startup. Saved configuration contains preferences;
 * HTTP and MQTT values share panel_heishamon; no parameter cache lives here. */
void panel_settings_init(void);
bool panel_settings_start(void);
void panel_settings_stop(void);
bool panel_settings_save_host(const char *host);
void panel_settings_reload(void);
void panel_settings_snapshot(panel_settings_snapshot_t *snapshot);
bool panel_settings_normalize_host(const char *input, char *output, size_t capacity);
/* Plain MQTT TCP. External addresses accept a hostname/IP and optional port. */
bool panel_settings_mqtt_address(const char *input, char *host, size_t capacity, int *port);
bool panel_settings_save_mqtt(bool external, const char *address);

/* Empty topic disables the external room temperature. */
bool panel_settings_save_room_sensor(const char *topic);

/* Saved room target for automatic CV control. Integer tenths, 5 to 35 °C. */
#define PANEL_ROOM_TARGET_MIN 50
#define PANEL_ROOM_TARGET_MAX 350
#define PANEL_ROOM_TARGET_STEP 5
bool panel_settings_save_room_target(int tenths);

/* Empty keeps the room target local; otherwise receive and publish on this topic. */
bool panel_settings_save_target_topic(const char *topic);
