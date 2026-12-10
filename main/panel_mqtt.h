#pragma once

#include "esp_err.h"

#include "panel_mqtt_broker.h"

/* Start once, after panel_wifi_start(). The broker waits for an IP address. */
esp_err_t panel_mqtt_start(void);
