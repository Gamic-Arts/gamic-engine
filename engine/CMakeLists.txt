# Header-only public API the game dylibs compile against. Games link NOTHING from the engine.
add_library(vibe_game_api INTERFACE)
target_include_directories(vibe_game_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Engine core as a static library so tests can link it.
add_library(vibe_engine STATIC
    src/app/app.cpp
    src/app/app_api.cpp
    src/app/app_debug.cpp
    src/app/app_render.cpp
    src/assets/assets.cpp
    src/assets/skeleton.cpp
    src/audio/audio.cpp
    src/audio/miniaudio_impl.c
    src/core/args.cpp
    src/core/log.cpp
    src/debug/debug_server.cpp
    src/debug/inspector.cpp
    src/host/game_module.cpp
    src/input/input.cpp
    src/physics/physics.cpp
    src/render/renderer.cpp
    src/render/third_party_impl.cpp
    src/scenario/scenario.cpp
    src/world/serialize.cpp
    src/world/types.cpp
    src/world/world.cpp
)
target_include_directories(vibe_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vibe_engine PUBLIC
    vibe_game_api vibe_json vibe_stb vibe_cgltf vibe_miniaudio vibe_imgui Jolt SDL3::SDL3-static)
target_compile_definitions(vibe_engine PRIVATE
    VIBE_DEFAULT_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets"
    VIBE_SHADER_DIR="${VIBE_SHADER_OUT_DIR}")
add_dependencies(vibe_engine shaders)
vibe_set_warnings(vibe_engine)
# Third-party implementation units: don't hold them to our warning flags.
set_source_files_properties(src/render/third_party_impl.cpp src/audio/miniaudio_impl.c PROPERTIES COMPILE_OPTIONS "-w")
if(APPLE)
    target_link_libraries(vibe_engine PUBLIC "-framework CoreAudio" "-framework AudioToolbox")
endif()

add_executable(vibe src/main.cpp)
target_link_libraries(vibe PRIVATE vibe_engine)
vibe_set_warnings(vibe)
# Building the engine always builds the games next to it.
add_dependencies(vibe game_arena game_orbs)

# Xcode: a "vibe" scheme that runs from the repo root (so out/ lands there), and headers + HLSL in the
# navigator. Edit the scheme's arguments for --game orbs, --scenario ..., --serve.
if(CMAKE_GENERATOR STREQUAL "Xcode")
    file(GLOB_RECURSE VIBE_BROWSE_FILES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.hlsl)
    target_sources(vibe_engine PRIVATE ${VIBE_BROWSE_FILES})
    set_source_files_properties(${VIBE_BROWSE_FILES} PROPERTIES HEADER_FILE_ONLY ON)
    get_target_property(VIBE_ENGINE_SOURCES vibe_engine SOURCES)
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${VIBE_ENGINE_SOURCES})
    set_target_properties(vibe PROPERTIES
        XCODE_GENERATE_SCHEME ON
        XCODE_SCHEME_WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
        XCODE_SCHEME_ARGUMENTS "--game;arena")
endif()
