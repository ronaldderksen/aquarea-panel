# Build the same published Espressif broker component as the firmware, using
# native POSIX sockets. Keep downloaded sources pristine and retain their licenses.
FetchContent_Declare(desktop_mosquitto
    URL "https://components.espressif.com/api/downloads/?object_id=921018a7-0aba-45a0-bfcc-7507e509a43d&object_type=component"
    URL_HASH SHA256=9fc4179f69fb80b5418573605fc061271b3d307a6db9bdfba99c945ffa46f95d
    DOWNLOAD_NAME mosquitto-2.0.20_9.zip
    SOURCE_SUBDIR unused-desktop-subdirectory)
FetchContent_MakeAvailable(desktop_mosquitto)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/compat")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/compat/config.h" CONTENT
    "#pragma once\n#undef _POSIX_C_SOURCE\n#include \"${desktop_mosquitto_SOURCE_DIR}/mosquitto/config.h\"\n#define VERSION \"v2.0.20~9\"\n#include <ctype.h>\n#if defined(__APPLE__)\n#include <sys/socket.h>\n#ifndef MSG_NOSIGNAL\n#define MSG_NOSIGNAL 0\n#endif\n#endif\n")

# Adapt only IDF's CMake registration, reusing the component's source list.
function(idf_build_get_property output property)
    set(${output} desktop PARENT_SCOPE)
endfunction()
function(idf_component_register)
    cmake_parse_arguments(COMP "" "" "SRCS;INCLUDE_DIRS;PRIV_INCLUDE_DIRS;REQUIRES;PRIV_REQUIRES" ${ARGN})
    set(sources "")
    foreach(source IN LISTS COMP_SRCS)
        # libc supplies sysconf and signals; never override the host's versions.
        if(NOT source STREQUAL "port/sysconf.c" AND NOT source STREQUAL "port/signals.c")
            list(APPEND sources "${desktop_mosquitto_SOURCE_DIR}/${source}")
        endif()
    endforeach()
    add_library(aquarea_mosquitto STATIC ${sources})
    target_include_directories(aquarea_mosquitto PUBLIC
        "${desktop_mosquitto_SOURCE_DIR}/port/include"
        "${desktop_mosquitto_SOURCE_DIR}/mosquitto/include"
        "${CMAKE_CURRENT_SOURCE_DIR}/compat"
        "${CMAKE_CURRENT_BINARY_DIR}/compat")
    foreach(directory IN LISTS COMP_PRIV_INCLUDE_DIRS)
        if(NOT directory MATCHES "^port/priv_include")
            target_include_directories(aquarea_mosquitto PRIVATE "${desktop_mosquitto_SOURCE_DIR}/${directory}")
        endif()
    endforeach()
    set(COMPONENT_LIB aquarea_mosquitto PARENT_SCOPE)
endfunction()
include("${desktop_mosquitto_SOURCE_DIR}/CMakeLists.txt")

# IDF uses GNU ld --wrap. Rename the same definitions per source instead, so
# callbacks and deferred teardown also work with Apple's linker.
set_property(TARGET aquarea_mosquitto PROPERTY INTERFACE_LINK_OPTIONS "")
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/security.c"
    APPEND PROPERTY COMPILE_DEFINITIONS mosquitto_unpwd_check=aquarea_mosquitto_unpwd_check_original)
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/port/callbacks.c"
    APPEND PROPERTY COMPILE_DEFINITIONS
    __wrap_mosquitto_unpwd_check=mosquitto_unpwd_check
    __real_mosquitto_unpwd_check=aquarea_mosquitto_unpwd_check_original)
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/mux.c"
    APPEND PROPERTY COMPILE_DEFINITIONS mux__cleanup=aquarea_mux_cleanup_original)
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/port/broker.c"
    APPEND PROPERTY COMPILE_DEFINITIONS
    __wrap_mux__cleanup=mux__cleanup __real_mux__cleanup=aquarea_mux_cleanup_original)
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/mosquitto.c"
    APPEND PROPERTY COMPILE_DEFINITIONS main=aquarea_unused_mosquitto_main fork=aquarea_unused_mosquitto_fork)
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/port/config.c"
    APPEND PROPERTY COMPILE_DEFINITIONS fork=aquarea_unused_mosquitto_fork)
target_compile_definitions(aquarea_mosquitto PRIVATE HAVE_NETINET_IN_H)
# The broker runs in a pthread. On macOS, sigprocmask() in its poll loop can
# mask SIGINT/SIGTERM for the GUI as well; only mask the broker worker's signals.
foreach(mux_source mux_poll.c mux_epoll.c)
    set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/${mux_source}"
        APPEND PROPERTY COMPILE_DEFINITIONS sigprocmask=pthread_sigmask)
endforeach()
find_package(Threads REQUIRED)
target_link_libraries(aquarea_mosquitto PUBLIC Threads::Threads)

# Like IDF, discard the unused command-line entry point and plugin loader paths.
target_compile_options(aquarea_mosquitto PRIVATE -ffunction-sections -fdata-sections)
if(APPLE)
    target_link_options(aquarea_mosquitto INTERFACE -Wl,-dead_strip)
else()
    target_link_options(aquarea_mosquitto INTERFACE -Wl,--gc-sections)
endif()

# Expose upstream broker publishing and replace the port's empty tick callback.
# Publish is invoked on the broker thread; upstream sources remain untouched.
target_sources(aquarea_mosquitto PRIVATE
    "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/plugin_public.c"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../../main/panel_mqtt_tick.c")
target_include_directories(aquarea_mosquitto PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/../../../main")
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/port/callbacks.c"
    APPEND PROPERTY COMPILE_DEFINITIONS plugin__handle_tick=aquarea_unused_plugin_tick)
set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/../../../main/panel_mqtt_tick.c"
    APPEND PROPERTY COMPILE_DEFINITIONS __wrap_plugin__handle_tick=plugin__handle_tick)
# The port already supplies this public accessor; retain that definition.
set_property(SOURCE "${desktop_mosquitto_SOURCE_DIR}/mosquitto/src/plugin_public.c"
    APPEND PROPERTY COMPILE_DEFINITIONS mosquitto_client_username=aquarea_unused_plugin_username)
