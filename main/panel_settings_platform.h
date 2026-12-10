#pragma once
#include <stdbool.h>
#include <stddef.h>

bool panel_settings_storage_load(char *host, size_t capacity);
bool panel_settings_storage_save(const char *host);
bool panel_settings_network_ready(void);
/* GET only, no redirects; return HTTP status or 0 on transport/size/cancel error. */
int panel_settings_http_get(const char *host, const char *path, char *body, size_t capacity);
bool panel_settings_cancelled(void);
