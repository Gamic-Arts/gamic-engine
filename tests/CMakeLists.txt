add_executable(gamic_tests test_engine.cpp test_world.cpp)
target_link_libraries(gamic_tests PRIVATE gamic_engine gamic_doctest)
gamic_set_warnings(gamic_tests)
target_compile_definitions(gamic_tests PRIVATE GAMIC_TEST_ASSETS="${PROJECT_SOURCE_DIR}/assets")
add_test(NAME unit COMMAND gamic_tests)

# Scenarios, validation, determinism and asset checks for the sample games in this repo.
gamic_add_game_tests(GAMES orbs testbed DETERMINISM orbs_smoke testbed_character testbed_music testbed_fx testbed_menu)

# The WebSocket client against a local echo server (tools/ws_scenario.py starts it, then runs the scenario).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME net.websocket
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/ws_scenario.py $<TARGET_FILE:gamic> ${PROJECT_SOURCE_DIR}/assets/scenarios/net/testbed_websocket.json 7781
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

# The project tools/new_game.py makes: its game builds against this engine and its own scenario, scene and asset
# checks pass.
set(starter ${CMAKE_CURRENT_BINARY_DIR}/starter)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/tools/new_game.py)
file(REMOVE_RECURSE ${starter})
execute_process(COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/new_game.py starter --into ${starter}
                OUTPUT_QUIET COMMAND_ERROR_IS_FATAL ANY)
gamic_add_game(starter ${starter}/src/starter.cpp)
add_test(NAME starter.scenario WORKING_DIRECTORY ${starter}
    COMMAND gamic --assets ${starter}/assets --scenario ${starter}/assets/scenarios/starter_smoke.json)
add_test(NAME starter.validate COMMAND gamic --assets ${starter}/assets --validate --game starter)
add_test(NAME starter.assets WORKING_DIRECTORY ${starter}
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/asset_pipeline.py verify)

# `gamic --serve` stops when asked to, so tools that start one don't leave it running.
add_test(NAME serve.stops COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/serve_stops.py $<TARGET_FILE:gamic>)
