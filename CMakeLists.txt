cmake_minimum_required(VERSION 3.16)

# ---- ESP32 firmware: PlatformIO runs CMake with IDF_TARGET set (`pio run`) ----
if(DEFINED IDF_TARGET)
    list(APPEND EXTRA_COMPONENT_DIRS ${CMAKE_CURRENT_LIST_DIR}/lib/lvgl)
    # Firmware version = OS_VERSION from config.h (the SD / OTA installer reads it)
    file(STRINGS ${CMAKE_CURRENT_LIST_DIR}/src/config.h ver_line REGEX "define OS_VERSION")
    string(REGEX MATCH "\"([^\"]+)\"" _ "${ver_line}")
    set(PROJECT_VER ${CMAKE_MATCH_1})
    # PlatformIO doesn't re-run CMake when config.h changes: tools/pio_version.py handles a bump
    include($ENV{IDF_PATH}/tools/cmake/project.cmake)
    # One lv_conf.h for both builds (LVGL looks for it on the include path)
    idf_build_set_property(COMPILE_OPTIONS "-I${CMAKE_CURRENT_LIST_DIR}/include" APPEND)
    project(tonyos)
    return()
endif()

# ---- macOS simulator (`make sim`) ----
project(TonyOS C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# ---- SDL2 (simulator window + mouse) ----
find_package(SDL2 REQUIRED)
# LVGL includes <SDL2/SDL.h>, so the parent of each SDL include dir is needed too
foreach(dir ${SDL2_INCLUDE_DIRS})
    get_filename_component(parent ${dir} DIRECTORY)
    include_directories(${dir} ${parent})
endforeach()

add_compile_definitions(TONYOS_SIM)

# ---- LVGL ----
set(LV_CONF_PATH ${CMAKE_SOURCE_DIR}/include/lv_conf.h CACHE STRING "" FORCE)
set(LV_CONF_BUILD_DISABLE_EXAMPLES ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_DEMOS ON CACHE BOOL "" FORCE)
set(LV_CONF_BUILD_DISABLE_THORVG_INTERNAL ON CACHE BOOL "" FORCE)
add_subdirectory(lib/lvgl)

# ---- TonyOS ----
file(GLOB_RECURSE TONYOS_SOURCES
    src/core/*.cpp
    src/ui/*.cpp
    src/shell/*.cpp
    src/apps/*.cpp
    src/fonts/*.c
    src/hal/sim/*.cpp)

add_executable(tonyos_sim src/main_sim.cpp src/shots_sim.cpp ${TONYOS_SOURCES})
target_include_directories(tonyos_sim PRIVATE src)
target_link_libraries(tonyos_sim PRIVATE lvgl SDL2::SDL2 z)
