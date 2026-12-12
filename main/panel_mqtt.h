#pragma once

#include "esp_err.h"

#include "panel_mqtt_broker.h"

/* Start once after panel_wifi_start(); apply the saved internal/external mode. */
esp_err_t panel_mqtt_start(void);
