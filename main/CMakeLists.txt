idf_component_register(
    SRCS "main.c" "panel_ota.c" "ota_upload.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES app_update esp_app_format esp_http_server esp_wifi esp_netif
                  esp_event esp_timer nvs_flash esp_system
    EMBED_TXTFILES "ota.html"
)
