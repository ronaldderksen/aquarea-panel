#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PANEL_SETTINGS_HOST_MAX 127
typedef struct {
    char host[PANEL_SETTINGS_HOST_MAX + 1];
    char status[128];
    bool loading;
    uint64_t loaded_ms;
} panel_settings_snapshot_t;

/* Initialize before GUI/network startup. Saved configuration is only an address;
 * HTTP and MQTT values share panel_heishamon; no parameter cache lives here. */
void panel_settings_init(void);
bool panel_settings_start(void);
void panel_settings_stop(void);
bool panel_settings_save_host(const char *host);
void panel_settings_reload(void);
void panel_settings_snapshot(panel_settings_snapshot_t *snapshot);
bool panel_settings_normalize_host(const char *input, char *output, size_t capacity);
