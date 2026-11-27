add_executable(vibe_tests test_engine.cpp)
target_link_libraries(vibe_tests PRIVATE vibe_engine vibe_doctest)
vibe_set_warnings(vibe_tests)
add_test(NAME unit COMMAND vibe_tests)

# Every scenario in assets/scenarios is a test. Run from the build dir so out/ lands there.
file(GLOB VIBE_SCENARIOS CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/assets/scenarios/*.json)
foreach(scenario ${VIBE_SCENARIOS})
    get_filename_component(name ${scenario} NAME_WE)
    add_test(NAME scenario.${name}
        COMMAND vibe --scenario ${scenario}
        WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
endforeach()

add_test(NAME determinism.smoke
    COMMAND ${CMAKE_COMMAND}
        -DVIBE=$<TARGET_FILE:vibe>
        -DSCENARIO=${PROJECT_SOURCE_DIR}/assets/scenarios/smoke.json
        -DOUT=${CMAKE_BINARY_DIR}/out
        -P ${CMAKE_CURRENT_SOURCE_DIR}/determinism.cmake)
