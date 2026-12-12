cmake_minimum_required(VERSION 3.16)
project(standable_linux_bridge LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

find_path(OPENVR_INCLUDE_DIR openvr_driver.h PATH_SUFFIXES openvr REQUIRED)

add_library(driver_standable SHARED native/driver_main.cpp)
target_include_directories(driver_standable PRIVATE "${OPENVR_INCLUDE_DIR}" include)
target_compile_options(driver_standable PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(driver_standable PROPERTIES PREFIX "" OUTPUT_NAME "driver_standable")

find_library(OPENVR_API_LIBRARY openvr_api REQUIRED)
add_executable(standable-list-devices tools/list_devices.cpp)
target_include_directories(standable-list-devices PRIVATE "${OPENVR_INCLUDE_DIR}")
target_link_libraries(standable-list-devices PRIVATE "${OPENVR_API_LIBRARY}")
