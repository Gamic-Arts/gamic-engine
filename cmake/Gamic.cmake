# Functions for projects built on Gamic (this repo's sample games, or a game repo using the engine
# as a submodule).

set(GAMIC_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. CACHE INTERNAL "Gamic engine source root")

# gamic_add_game(<name> <sources...>)
# Builds a hot-reloadable game dylib: <build>/bin/libgame_<name>.dylib, next to the gamic executable.
function(gamic_add_game name)
    add_library(game_${name} SHARED ${ARGN})
    target_link_libraries(game_${name} PRIVATE gamic_game_api gamic_json)
    set_target_properties(game_${name} PROPERTIES
        OUTPUT_NAME game_${name}
        CXX_EXTENSIONS OFF
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        XCODE_GENERATE_SCHEME ON) # Xcode: build this scheme while gamic runs to hot reload
    gamic_set_warnings(game_${name})
    # Building the engine always builds the games next to it.
    add_dependencies(gamic game_${name})
endfunction()

# gamic_add_game_tests(GAMES <names...> [DETERMINISM <scenario names...>])
# Registers ctests for a project's assets: every assets/scenarios/*.json as scenario.<name>,
# validate.<game> per game, determinism.<scenario> (two runs, byte-identical dumps), and
# assets.pipeline (asset validation + manifest freshness). Call after enable_testing().
function(gamic_add_game_tests)
    cmake_parse_arguments(ARG "" "" "GAMES;DETERMINISM" ${ARGN})
    file(GLOB scenarios CONFIGURE_DEPENDS ${GAMIC_ASSET_DIR}/scenarios/*.json)
    foreach(scenario ${scenarios})
        get_filename_component(name ${scenario} NAME_WE)
        add_test(NAME scenario.${name} COMMAND gamic --scenario ${scenario} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    endforeach()
    foreach(game ${ARG_GAMES})
        add_test(NAME validate.${game} COMMAND gamic --validate --game ${game})
    endforeach()
    foreach(scenario ${ARG_DETERMINISM})
        add_test(NAME determinism.${scenario}
            COMMAND ${CMAKE_COMMAND}
                -DGAMIC=$<TARGET_FILE:gamic>
                -DSCENARIO=${GAMIC_ASSET_DIR}/scenarios/${scenario}.json
                -DOUT=${CMAKE_BINARY_DIR}/out/determinism_${scenario}
                -P ${GAMIC_ROOT}/cmake/determinism.cmake)
    endforeach()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    get_filename_component(project_root ${GAMIC_ASSET_DIR} DIRECTORY)
    add_test(NAME assets.pipeline COMMAND ${Python3_EXECUTABLE} ${GAMIC_ROOT}/tools/asset_pipeline.py verify
             WORKING_DIRECTORY ${project_root})
endfunction()
