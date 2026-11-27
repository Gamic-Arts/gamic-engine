# Runs a scenario twice (simulation only) and asserts the state dumps are byte-identical.
# Usage: cmake -DGAMIC=<exe> -DSCENARIO=<json> -DOUT=<dir> -P determinism.cmake
foreach(run a b)
    execute_process(
        COMMAND ${GAMIC} --scenario ${SCENARIO} --no-gpu --dump-state ${OUT}/determinism_${run}.json
        RESULT_VARIABLE rc
        OUTPUT_QUIET
    )
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "run ${run} exited with ${rc}")
    endif()
endforeach()
execute_process(
    COMMAND ${CMAKE_COMMAND} -E compare_files ${OUT}/determinism_a.json ${OUT}/determinism_b.json
    RESULT_VARIABLE diff
)
if(NOT diff EQUAL 0)
    message(FATAL_ERROR "non-deterministic: ${OUT}/determinism_a.json and determinism_b.json differ")
endif()
