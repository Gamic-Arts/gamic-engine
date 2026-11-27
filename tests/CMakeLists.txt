add_executable(vibe_tests test_engine.cpp test_world.cpp)
target_link_libraries(vibe_tests PRIVATE vibe_engine vibe_doctest)
vibe_set_warnings(vibe_tests)
add_test(NAME unit COMMAND vibe_tests)

# Every scenario in assets/scenarios is a test (the scenario names its game). Run from the build
# dir so out/ lands there.
file(GLOB VIBE_SCENARIOS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/assets/scenarios/*.json)
foreach(scenario ${VIBE_SCENARIOS})
    get_filename_component(name ${scenario} NAME_WE)
    add_test(NAME scenario.${name} COMMAND vibe --scenario ${scenario} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
endforeach()

foreach(game arena orbs)
    add_test(NAME validate.${game} COMMAND vibe --validate --game ${game})
endforeach()

# Same scenario twice (simulation only) must produce byte-identical state dumps.
foreach(scenario orbs_smoke arena_physics arena_walk)
    add_test(NAME determinism.${scenario}
        COMMAND ${CMAKE_COMMAND}
            -DVIBE=$<TARGET_FILE:vibe>
            -DSCENARIO=${PROJECT_SOURCE_DIR}/assets/scenarios/${scenario}.json
            -DOUT=${CMAKE_BINARY_DIR}/out/determinism_${scenario}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/determinism.cmake)
endforeach()

target_compile_definitions(vibe_tests PRIVATE VIBE_TEST_ASSETS="${PROJECT_SOURCE_DIR}/assets")

# Asset validation + manifest freshness (tools/asset_pipeline.py).
find_package(Python3 COMPONENTS Interpreter REQUIRED)
add_test(NAME assets.pipeline COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/asset_pipeline.py verify)

# The committed shader fallbacks must match what shadercross produces from the HLSL.
if(VIBE_SHADERCROSS)
    add_test(NAME shaders.up_to_date
        COMMAND ${CMAKE_COMMAND} -DA=${VIBE_SHADER_OUT_DIR} -DB=${VIBE_SHADER_COMMITTED_DIR}
                -P ${CMAKE_CURRENT_SOURCE_DIR}/compare_dirs.cmake)
endif()
