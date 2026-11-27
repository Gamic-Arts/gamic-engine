add_executable(gamic_tests test_engine.cpp test_world.cpp)
target_link_libraries(gamic_tests PRIVATE gamic_engine gamic_doctest)
gamic_set_warnings(gamic_tests)
target_compile_definitions(gamic_tests PRIVATE GAMIC_TEST_ASSETS="${PROJECT_SOURCE_DIR}/assets")
add_test(NAME unit COMMAND gamic_tests)

# Scenarios, validation, determinism and asset checks for the sample games in this repo.
gamic_add_game_tests(GAMES orbs testbed DETERMINISM orbs_smoke testbed_physics testbed_character)

# The committed shader fallbacks must match what shadercross produces from the HLSL.
if(GAMIC_SHADERCROSS)
    add_test(NAME shaders.up_to_date
        COMMAND ${CMAKE_COMMAND} -DA=${GAMIC_SHADER_OUT_DIR} -DB=${GAMIC_SHADER_COMMITTED_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/compare_dirs.cmake)
endif()
