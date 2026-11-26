cmake_minimum_required(VERSION 3.18)
project(sm64ds_vita C CXX ASM)
include("$ENV{VITASDK}/share/vita.cmake")

# The decomp (https://github.com/tangosdev/sm64ds-decomp), pinned as the decomp/ submodule and only read.
set(DECOMP_ROOT "${CMAKE_SOURCE_DIR}/decomp" CACHE PATH "SM64DS decomp checkout (read-only)")
if(NOT EXISTS "${DECOMP_ROOT}/src")
    message(FATAL_ERROR "No decomp at ${DECOMP_ROOT}: run git submodule update --init")
endif()
option(SM64DS_BUILD_TESTS "Build the hardware tests in tests/ (display probe, opening clouds)" OFF)
option(SM64DS_BUILD_GAME "Build the game code library" ON)

if(SM64DS_BUILD_GAME)
    include(cmake/game.cmake)
    include(cmake/vita.cmake)
endif()

if(SM64DS_BUILD_TESTS)
    add_subdirectory(tests)
endif()
