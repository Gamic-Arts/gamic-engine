cmake_minimum_required(VERSION 3.24)
project(gamic VERSION 0.1.0 LANGUAGES C CXX)

# Gamic works standalone (this repo: engine + sample games + engine tests) or as a subdirectory
# of a game repo (git submodule): add_subdirectory(gamic), then gamic_add_game(...). See README.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    set(GAMIC_TOP_LEVEL ON)
else()
    set(GAMIC_TOP_LEVEL OFF)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Shipping: each game becomes a standalone app (game linked in, assets bundled; no dylib, hot reload,
# debug server, inspector or tests). Required for iOS and the web; see README "Shipping builds".
option(GAMIC_SHIPPING "Build games as standalone apps" OFF)
if(GAMIC_SHIPPING)
    set(_gamic_tests_default OFF)
else()
    set(_gamic_tests_default ${GAMIC_TOP_LEVEL})
endif()
option(GAMIC_BUILD_TESTS "Build the engine's own unit + scenario tests" ${_gamic_tests_default})
option(GAMIC_SANITIZE "Build with AddressSanitizer + UBSan" OFF)
# Optional parts. A game turns one on or off with a line before add_subdirectory(gamic), e.g.
# set(GAMIC_WITH_VOICE ON). Calls into a part that is off fail with an error naming the setting. This repo's own
# build has them all, for the tests.
option(GAMIC_WITH_VOICE "Speech recognition and microphone loudness (speech_*, mic_*); iOS apps then carry the permission texts" ${GAMIC_TOP_LEVEL})
option(GAMIC_WITH_SERVICES "Platform services: ads, Game Center, iCloud, reminders, an earlier version's files" ${GAMIC_TOP_LEVEL})
option(GAMIC_WITH_RMLUI "RmlUi documents: screens and menus from assets/ui (ui_load, ui_show, ui_actions)" ON)
if(GAMIC_ADMOB_SDK_DIR AND NOT GAMIC_WITH_SERVICES)
    message(FATAL_ERROR "gamic: GAMIC_ADMOB_SDK_DIR needs the platform services: set(GAMIC_WITH_SERVICES ON) before "
                        "add_subdirectory(gamic)")
endif()
# The project using the engine owns the assets and picks the game `gamic` runs with no --game.
set(GAMIC_ASSET_DIR "${CMAKE_SOURCE_DIR}/assets" CACHE PATH "Project assets directory")
set(GAMIC_DEFAULT_GAME "testbed" CACHE STRING "Game run when --game is not given")

# Everything runnable lands in <build>/bin so the engine finds game dylibs next to itself.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_program(CCACHE_PROGRAM ccache)
if(CCACHE_PROGRAM)
    set(CMAKE_C_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
    set(CMAKE_CXX_COMPILER_LAUNCHER ${CCACHE_PROGRAM})
endif()

if(GAMIC_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
    add_compile_definitions(GAMIC_SANITIZE=1)
endif()

include(cmake/CPM.cmake)
include(cmake/Dependencies.cmake)
include(cmake/Warnings.cmake)
include(cmake/Gamic.cmake)

add_subdirectory(engine)

if(GAMIC_TOP_LEVEL)
    enable_testing()
    add_subdirectory(games/orbs)
    add_subdirectory(games/testbed)
endif()
if(GAMIC_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
