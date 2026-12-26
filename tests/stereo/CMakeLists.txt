# Stereo 3D tests. A standalone project, so it builds with only a C
# compiler and CMake: no ROMs, no generated code, and no SDL.
cmake_minimum_required(VERSION 3.16)
project(stereo_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(STEREO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../src/stereo)

enable_testing()

add_executable(test_depth test_depth.c ${STEREO_DIR}/stereo_depth.c)
target_include_directories(test_depth PRIVATE ${STEREO_DIR})
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_depth PRIVATE -Wall -Wextra -Werror)
endif()
add_test(NAME stereo_depth COMMAND test_depth)
