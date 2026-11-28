add_executable(gamic_tests test_engine.cpp test_world.cpp)
target_link_libraries(gamic_tests PRIVATE gamic_engine gamic_doctest)
gamic_set_warnings(gamic_tests)
target_compile_definitions(gamic_tests PRIVATE GAMIC_TEST_ASSETS="${PROJECT_SOURCE_DIR}/assets")
add_test(NAME unit COMMAND gamic_tests)

# Scenarios, validation, determinism and asset checks for the sample games in this repo.
gamic_add_game_tests(GAMES orbs testbed DETERMINISM orbs_smoke testbed_physics testbed_character testbed_music testbed_fx testbed_menu)

# The WebSocket client against a local echo server (tools/ws_scenario.py starts it, then runs the scenario).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME net.websocket
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/ws_scenario.py $<TARGET_FILE:gamic> ${PROJECT_SOURCE_DIR}/assets/scenarios/net/testbed_websocket.json 7781
    WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
