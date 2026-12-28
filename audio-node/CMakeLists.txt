cmake_minimum_required(VERSION 3.28.0)

# hal_espressif is kept here because the shared Zephyr workspace does not include it.
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/modules/hal/espressif)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(audio_node)

target_sources(app PRIVATE src/main.c)
