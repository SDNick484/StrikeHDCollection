# Stereo 3D tests. A standalone project, so it builds with only a C
# compiler and CMake: no ROMs, no generated code, and no SDL.
cmake_minimum_required(VERSION 3.16)
project(stereo_tests C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(STEREO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../src/stereo)
set(HW_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../src/hw)

enable_testing()

function(stereo_test name)
    add_executable(test_${name} test_${name}.c ${ARGN})
    target_include_directories(test_${name} PRIVATE ${STEREO_DIR})
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(test_${name} PRIVATE -Wall -Wextra -Werror)
    endif()
    add_test(NAME stereo_${name} COMMAND test_${name})
endfunction()

stereo_test(depth ${STEREO_DIR}/stereo_depth.c)
stereo_test(warp ${STEREO_DIR}/stereo_warp.c ${STEREO_DIR}/stereo_depth.c)
# The real renderer, which includes the composition (vdp_stereo.inc); the
# test stands in for the rest of the hardware model.
stereo_test(render ${HW_DIR}/vdp_render.c ${STEREO_DIR}/stereo_warp.c ${STEREO_DIR}/stereo_depth.c
    ${STEREO_DIR}/stereo_sprites.c)
target_include_directories(test_render PRIVATE ${HW_DIR} ${HW_DIR}/..)
# The sprite tags, with the hardware model and the games stood in for by the test.
set(SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../src)
stereo_test(sprtag ${SRC_DIR}/runtime/sprtag.c)
target_include_directories(test_sprtag PRIVATE ${SRC_DIR} ${SRC_DIR}/runtime ${SRC_DIR}/../games)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_sprtag PRIVATE -Wno-misleading-indentation)   # one-line helpers in cpu.h
endif()
set_tests_properties(stereo_sprtag PROPERTIES ENVIRONMENT "DS_SPRTAG=0")   # not forced on
# The heights of the map's buildings, the same way.
stereo_test(heights ${SRC_DIR}/../games/strike_world.c)
target_include_directories(test_heights PRIVATE ${SRC_DIR} ${SRC_DIR}/runtime ${HW_DIR} ${SRC_DIR}/../games)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(test_heights PRIVATE -Wno-misleading-indentation -Wno-sign-compare)   # helpers in the headers
endif()
