cmake_minimum_required(VERSION 3.24)
project(vibe LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(VIBE_BUILD_TESTS "Build unit + scenario tests" ON)
option(VIBE_SANITIZE "Build with AddressSanitizer + UBSan" OFF)

# Everything runnable lands in build/<preset>/bin so the engine can find the game dylib next to itself.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
endif()

if(VIBE_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
    add_compile_definitions(VIBE_SANITIZE=1)
endif()

include(cmake/CPM.cmake)
include(cmake/Dependencies.cmake)
include(cmake/Warnings.cmake)

add_subdirectory(engine)
add_subdirectory(game)

if(VIBE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
