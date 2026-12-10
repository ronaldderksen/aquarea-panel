# Shared application sources; each board supplies its own IDF project/BSP.
get_filename_component(aquarea_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(aquarea_main "${aquarea_root}/main")
set(aquarea_sources "${aquarea_main}/main.c" "${aquarea_main}/panel_wifi.c" "${aquarea_main}/panel_gui.c" "${aquarea_main}/panel_mqtt.c" "${aquarea_main}/panel_mqtt_broker.c" "${aquarea_main}/panel_heishamon.c")
set(aquarea_requires esp_wifi esp_netif esp_event esp_timer nvs_flash esp_system mosquitto pthread)
list(APPEND aquarea_sources "${aquarea_main}/panel_settings.c" "${aquarea_main}/panel_settings_esp.c")
list(APPEND aquarea_requires esp_http_client)
set(aquarea_embedded "")

if(IDF_TARGET STREQUAL "esp32p4" OR IDF_TARGET STREQUAL "esp32s3")
    list(APPEND aquarea_sources "${aquarea_main}/panel_ota.c" "${aquarea_main}/ota_upload.c")
    list(APPEND aquarea_requires app_update esp_app_format esp_http_server)
    list(APPEND aquarea_embedded "${aquarea_main}/ota.html")
else()
    message(FATAL_ERROR "Aquarea Panel supports only ESP32-P4 and ESP32-S3.")
endif()

idf_component_register(
    SRCS ${aquarea_sources}
    INCLUDE_DIRS "${aquarea_main}"
    PRIV_REQUIRES ${aquarea_requires}
    EMBED_TXTFILES ${aquarea_embedded}
)
