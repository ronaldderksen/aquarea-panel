# Adapted from the Waveshare LVGL example for a standalone aquarea-panel project.
# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.5)

if(DEFINED IDF_TARGET AND NOT IDF_TARGET STREQUAL "esp32p4")
    message(FATAL_ERROR "This is the P4 project. Use ./build.sh s3 for the S3 profile.")
endif()

set(IDF_TARGET "esp32p4" CACHE STRING "Aquarea P4 target")
set(SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults.hardware")
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
    list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults")
endif()
if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/components/gen_bmgr_codes/board_manager.defaults")
    list(APPEND SDKCONFIG_DEFAULTS "${CMAKE_CURRENT_LIST_DIR}/components/gen_bmgr_codes/board_manager.defaults")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

add_compile_options(-Wno-format)
set(PROJECT_VER "0.2.0")
project(aquarea_panel)
