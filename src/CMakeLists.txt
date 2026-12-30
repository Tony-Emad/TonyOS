# ESP-IDF "main" component for the board build (the simulator build uses the
# root CMakeLists.txt and never reads this file).
file(GLOB_RECURSE TONYOS_SOURCES
    core/*.cpp
    ui/*.cpp
    shell/*.cpp
    apps/*.cpp
    fonts/*.c
    hal/esp32/*.cpp
    hal/esp32/*.c)

idf_component_register(
    SRCS main_esp32.cpp ${TONYOS_SOURCES}
    INCLUDE_DIRS ".")

# LVGL's `LV_PART_X | LV_STATE_Y` style selectors mix two enums, which C++20 flags
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-deprecated-enum-enum-conversion)
