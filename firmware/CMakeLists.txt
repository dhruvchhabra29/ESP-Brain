cmake_minimum_required(VERSION 3.16)

# GCC may record the physical path when CMake uses a symlinked build directory.
get_filename_component(physical_build_dir "${CMAKE_BINARY_DIR}" REALPATH)
if(NOT physical_build_dir STREQUAL CMAKE_BINARY_DIR)
    add_compile_options("-fdebug-prefix-map=${physical_build_dir}=/IDF_BUILD")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp_brain)
