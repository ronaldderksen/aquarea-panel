# Build a private client from the same pinned upstream archive as the broker.
# Its internal symbols overlap the broker's, with different struct layouts.
# A shared library with hidden symbols keeps the two implementations isolated
# on both ELF and Mach-O. No downloaded or managed source is modified.
FetchContent_GetProperties(desktop_mosquitto)
file(GLOB client_sources CONFIGURE_DEPENDS
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/lib/*.c")
add_library(aquarea_forward SHARED panel_mqtt_forward.c ${client_sources})
set_target_properties(aquarea_forward PROPERTIES C_VISIBILITY_PRESET hidden)
target_compile_definitions(aquarea_forward PRIVATE WITH_THREADING)
target_include_directories(aquarea_forward PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_include_directories(aquarea_forward PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/include"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/lib"
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/deps")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/config.h"
    "#include \"${desktop_mosquitto_SOURCE_DIR}/mosquitto/config.h\"\n#define VERSION \"2.0.20\"\n#define HAVE_NETINET_IN_H\n")
find_package(Threads REQUIRED)
target_link_libraries(aquarea_forward PRIVATE Threads::Threads)
set_source_files_properties(panel_mqtt_forward.c PROPERTIES
    COMPILE_OPTIONS "-Wall;-Wextra;-Werror")
