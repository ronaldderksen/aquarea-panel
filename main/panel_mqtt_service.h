#pragma once

/* Called once by the platform MQTT worker; settings changes are applied here. */
void panel_mqtt_service_run(void);
void panel_mqtt_service_stop(void);
