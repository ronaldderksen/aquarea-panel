# Shared application sources; each board supplies its own IDF project/BSP.
get_filename_component(aquarea_root "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
set(aquarea_main "${aquarea_root}/main")
set(aquarea_sources "${aquarea_main}/main.c" "${aquarea_main}/panel_wifi.c" "${aquarea_main}/panel_gui.c" "${aquarea_main}/panel_mqtt.c" "${aquarea_main}/panel_mqtt_broker.c" "${aquarea_main}/panel_heishamon.c")
list(APPEND aquarea_sources "${aquarea_main}/panel_control.c" "${aquarea_main}/panel_master.c")
list(APPEND aquarea_sources "${aquarea_main}/panel_mqtt_service.c" "${aquarea_main}/panel_mqtt_client_esp.c")
set(aquarea_requires esp_wifi esp_netif esp_event esp_timer nvs_flash esp_system esp_hw_support mosquitto pthread)
list(APPEND aquarea_sources "${aquarea_main}/panel_settings.c" "${aquarea_main}/panel_settings_esp.c")
list(APPEND aquarea_requires esp_http_client mqtt)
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

# Extend the pinned broker port through its existing tick hook, without editing
# generated managed components. All publishing stays on the broker thread.
idf_component_get_property(aquarea_mosquitto_lib espressif__mosquitto COMPONENT_LIB)
idf_component_get_property(aquarea_mosquitto_dir espressif__mosquitto COMPONENT_DIR)
target_sources(${aquarea_mosquitto_lib} PRIVATE
    "${aquarea_mosquitto_dir}/mosquitto/src/plugin_public.c"
    "${aquarea_main}/panel_mqtt_tick.c")
target_include_directories(${aquarea_mosquitto_lib} PRIVATE "${aquarea_main}")
target_link_options(${aquarea_mosquitto_lib} INTERFACE "-Wl,--wrap=plugin__handle_tick")
# Avoid the accessor also supplied by port/config.c.
set_source_files_properties("${aquarea_mosquitto_dir}/mosquitto/src/plugin_public.c"
    PROPERTIES COMPILE_DEFINITIONS mosquitto_client_username=aquarea_unused_plugin_username)
