cmake_minimum_required(VERSION 3.24)
project(aquarea_panel_desktop LANGUAGES C CXX)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
include(FetchContent)

find_package(SDL2 QUIET CONFIG)
if(NOT TARGET SDL2::SDL2)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(SDL2 QUIET IMPORTED_TARGET sdl2)
        if(TARGET PkgConfig::SDL2)
            add_library(SDL2::SDL2 ALIAS PkgConfig::SDL2)
        endif()
    endif()
endif()
if(NOT TARGET SDL2::SDL2)
    message(FATAL_ERROR "SDL2 development files not found. Install libsdl2-dev (Debian/Ubuntu), SDL2-devel (Rocky/EPEL), or brew install sdl2 (macOS). SDL2 is never downloaded by this project.")
endif()

set(LV_BUILD_CONF_PATH "${CMAKE_CURRENT_SOURCE_DIR}/lv_conf.h" CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(lvgl
    GIT_REPOSITORY https://github.com/lvgl/lvgl.git
    GIT_TAG 108e5aff3c90cc4d969331ed61aff2bbd365d430)
FetchContent_MakeAvailable(lvgl)
target_link_libraries(lvgl PUBLIC SDL2::SDL2 m)

add_subdirectory(mosquitto)

add_executable(aquarea_panel_desktop main.c panel_mqtt_desktop.c
    ../../main/panel_gui.c ../../main/panel_mqtt_broker.c ../../main/panel_heishamon.c)
target_include_directories(aquarea_panel_desktop PRIVATE ../../main)
target_link_libraries(aquarea_panel_desktop PRIVATE lvgl::lvgl aquarea_mosquitto)
target_compile_options(aquarea_panel_desktop PRIVATE -Wall -Wextra -Werror)
