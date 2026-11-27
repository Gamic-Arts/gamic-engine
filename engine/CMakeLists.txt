# Header-only public API the game dylib compiles against. The game links NOTHING from the engine.
add_library(vibe_game_api INTERFACE)
target_include_directories(vibe_game_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)

# Engine core as a static library so tests can link it.
add_library(vibe_engine STATIC
    src/app/app.cpp
    src/core/args.cpp
    src/core/log.cpp
    src/host/game_module.cpp
    src/input/input.cpp
    src/render/renderer.cpp
    src/render/stb_impl.cpp
    src/scenario/scenario.cpp
)
target_include_directories(vibe_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vibe_engine PUBLIC vibe_game_api vibe_json vibe_stb SDL3::SDL3-static)
target_compile_definitions(vibe_engine PRIVATE VIBE_DEFAULT_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
vibe_set_warnings(vibe_engine)
# stb implementations are third-party: don't hold them to our warning flags.
set_source_files_properties(src/render/stb_impl.cpp PROPERTIES COMPILE_OPTIONS "-w")

add_executable(vibe src/main.cpp)
target_link_libraries(vibe PRIVATE vibe_engine)
vibe_set_warnings(vibe)
# Building the engine always builds the game next to it.
add_dependencies(vibe game)
