# Fails if any file in A differs from (or is missing in) B. Usage: cmake -DA=dir -DB=dir -P compare_dirs.cmake
file(GLOB files RELATIVE ${A} ${A}/*)
foreach(f ${files})
    execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${A}/${f} ${B}/${f} RESULT_VARIABLE diff)
    if(NOT diff EQUAL 0)
        message(FATAL_ERROR "${B}/${f} is stale: run `cmake --build --preset dev --target update_compiled_shaders`")
    endif()
endforeach()
