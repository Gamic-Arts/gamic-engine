# All third-party code is pinned here. Bump versions in one place.
# Downloads are cached in CPM_SOURCE_CACHE (set by CMakePresets.json) so fresh build dirs are fast.

CPMAddPackage(
    NAME SDL3
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.4.18.tar.gz
    OPTIONS
        "SDL_SHARED OFF"
        "SDL_STATIC ON"
        "SDL_TEST_LIBRARY OFF"
        "SDL_TESTS OFF"
        "SDL_EXAMPLES OFF"
        "SDL_INSTALL OFF"
)

# Header-only deps are DOWNLOAD_ONLY: we wrap them in our own INTERFACE targets, which avoids
# their CMake scripts (some still declare cmake_minimum_required < 3.5, rejected by CMake 4).
CPMAddPackage(
    NAME nlohmann_json
    URL https://github.com/nlohmann/json/archive/refs/tags/v3.12.0.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_json INTERFACE)
target_include_directories(gamic_json SYSTEM INTERFACE ${nlohmann_json_SOURCE_DIR}/single_include)

CPMAddPackage(
    NAME stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_stb INTERFACE)
target_include_directories(gamic_stb SYSTEM INTERFACE ${stb_SOURCE_DIR})

CPMAddPackage(
    NAME doctest
    URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_doctest INTERFACE)
target_include_directories(gamic_doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR})

CPMAddPackage(
    NAME cgltf
    URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.15.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_cgltf INTERFACE)
target_include_directories(gamic_cgltf SYSTEM INTERFACE ${cgltf_SOURCE_DIR})

CPMAddPackage(
    NAME miniaudio
    URL https://github.com/mackron/miniaudio/archive/refs/tags/0.11.25.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_miniaudio INTERFACE)
target_include_directories(gamic_miniaudio SYSTEM INTERFACE ${miniaudio_SOURCE_DIR})

# Dear ImGui (inspector) with the SDL3 platform + SDL GPU renderer backends.
CPMAddPackage(
    NAME imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.0.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(gamic_imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_sdlgpu3.cpp
)
target_include_directories(gamic_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(gamic_imgui PUBLIC SDL3::SDL3-static)
target_compile_options(gamic_imgui PRIVATE -w)

# Jolt Physics. Single-threaded job system + cross-platform determinism for replayable runs.
CPMAddPackage(
    NAME JoltPhysics
    URL https://github.com/jrouwe/JoltPhysics/archive/refs/tags/v5.6.0.tar.gz
    SOURCE_SUBDIR Build
    OPTIONS
        "TARGET_UNIT_TESTS OFF"
        "TARGET_HELLO_WORLD OFF"
        "TARGET_PERFORMANCE_TEST OFF"
        "TARGET_SAMPLES OFF"
        "TARGET_VIEWER OFF"
        "ENABLE_ALL_WARNINGS OFF"
        "INTERPROCEDURAL_OPTIMIZATION OFF"
        "CROSS_PLATFORM_DETERMINISTIC ON"
        "DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF"
        "PROFILER_IN_DEBUG_AND_RELEASE OFF"
        "ENABLE_INSTALL OFF"
)
