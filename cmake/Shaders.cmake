# HLSL shaders (engine/shaders/*.hlsl) -> MSL + SPIR-V via SDL_shadercross, into build/<preset>/shaders.
#
# shadercross is found in ~/.cache/gamic/toolchain/bin (run tools/build_shadercross.sh once) or via
# -DGAMIC_SHADERCROSS=<path>. Without it, the committed outputs in engine/shaders/compiled/ are copied
# instead so the engine still builds; edit HLSL only with the toolchain present.
# Each shader name provides vs_main + fs_main; shared code is #included (mesh_skinned -> mesh).

set(GAMIC_SHADER_NAMES sprite line mesh mesh_skinned shadow shadow_skinned)
set(GAMIC_SHADER_SRC_DIR ${PROJECT_SOURCE_DIR}/engine/shaders)
set(GAMIC_SHADER_COMMITTED_DIR ${GAMIC_SHADER_SRC_DIR}/compiled)
set(GAMIC_SHADER_OUT_DIR ${CMAKE_BINARY_DIR}/shaders)

option(GAMIC_USE_SHADERCROSS "Compile HLSL with shadercross when available (OFF = use committed outputs)" ON)
if(GAMIC_USE_SHADERCROSS)
    find_program(GAMIC_SHADERCROSS shadercross HINTS $ENV{HOME}/.cache/gamic/toolchain/bin)
else()
    set(GAMIC_SHADERCROSS "")
endif()
file(GLOB GAMIC_SHADER_SOURCES CONFIGURE_DEPENDS ${GAMIC_SHADER_SRC_DIR}/*.hlsl)

set(GAMIC_SHADER_OUTPUTS)
foreach(name ${GAMIC_SHADER_NAMES})
    foreach(stage vert frag)
        if(stage STREQUAL "vert")
            set(sc_stage vertex)
            set(entry vs_main)
        else()
            set(sc_stage fragment)
            set(entry fs_main)
        endif()
        foreach(fmt msl spv)
            set(out ${GAMIC_SHADER_OUT_DIR}/${name}.${stage}.${fmt})
            if(fmt STREQUAL "msl")
                set(dest MSL)
            else()
                set(dest SPIRV)
            endif()
            if(GAMIC_SHADERCROSS)
                add_custom_command(OUTPUT ${out}
                    COMMAND ${CMAKE_COMMAND} -E make_directory ${GAMIC_SHADER_OUT_DIR}
                    COMMAND ${GAMIC_SHADERCROSS} ${GAMIC_SHADER_SRC_DIR}/${name}.hlsl -s HLSL -d ${dest}
                            -t ${sc_stage} -e ${entry} -I ${GAMIC_SHADER_SRC_DIR} -o ${out}
                    DEPENDS ${GAMIC_SHADER_SOURCES}
                    COMMENT "shadercross ${name}.hlsl (${sc_stage}) -> ${dest}"
                    VERBATIM)
            else()
                add_custom_command(OUTPUT ${out}
                    COMMAND ${CMAKE_COMMAND} -E copy ${GAMIC_SHADER_COMMITTED_DIR}/${name}.${stage}.${fmt} ${out}
                    DEPENDS ${GAMIC_SHADER_COMMITTED_DIR}/${name}.${stage}.${fmt}
                    COMMENT "copy precompiled ${name}.${stage}.${fmt} (shadercross not found)"
                    VERBATIM)
            endif()
            list(APPEND GAMIC_SHADER_OUTPUTS ${out})
        endforeach()
    endforeach()
endforeach()

add_custom_target(shaders ALL DEPENDS ${GAMIC_SHADER_OUTPUTS})

if(GAMIC_SHADERCROSS)
    message(STATUS "gamic: compiling HLSL shaders with ${GAMIC_SHADERCROSS}")
    # Refresh the committed fallbacks after changing HLSL: cmake --build --preset dev --target update_compiled_shaders
    add_custom_target(update_compiled_shaders
        COMMAND ${CMAKE_COMMAND} -E make_directory ${GAMIC_SHADER_COMMITTED_DIR}
        COMMAND ${CMAKE_COMMAND} -E copy ${GAMIC_SHADER_OUTPUTS} ${GAMIC_SHADER_COMMITTED_DIR}
        DEPENDS shaders
        COMMENT "Updating engine/shaders/compiled from freshly compiled HLSL")
else()
    message(WARNING "gamic: shadercross not found; using precompiled shaders from engine/shaders/compiled. "
                    "Run tools/build_shadercross.sh to edit HLSL.")
endif()
