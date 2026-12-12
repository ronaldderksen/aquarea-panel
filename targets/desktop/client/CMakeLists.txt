# Isolate libmosquitto's client symbols from the broker's different layouts.
# Reuse the pinned archive, preserve upstream sources and their licenses.
FetchContent_GetProperties(desktop_mosquitto)
file(GLOB client_sources CONFIGURE_DEPENDS "${desktop_mosquitto_SOURCE_DIR}/mosquitto/lib/*.c")
add_library(aquarea_mqtt_client SHARED panel_mqtt_client_desktop.c panel_mqtt_lease_desktop.c ${client_sources})
set_target_properties(aquarea_mqtt_client PROPERTIES C_VISIBILITY_PRESET hidden)
target_compile_definitions(aquarea_mqtt_client PRIVATE WITH_THREADING)
find_package(Threads REQUIRED)
target_link_libraries(aquarea_mqtt_client PRIVATE Threads::Threads)
target_include_directories(aquarea_mqtt_client PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../../main")
target_include_directories(aquarea_mqtt_client PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/include"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/lib"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/deps")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/config.h"
    "#include \"${desktop_mosquitto_SOURCE_DIR}/mosquitto/config.h\"\n#define VERSION \"2.0.20\"\n#define HAVE_NETINET_IN_H\n")
set_source_files_properties(panel_mqtt_client_desktop.c panel_mqtt_lease_desktop.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
