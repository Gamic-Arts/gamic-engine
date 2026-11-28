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

# Dawn (WebGPU) — prebuilt release, pinned by tag + commit. One renderer for Metal/Vulkan/D3D12 and,
# via emdawnwebgpu, the browser. Shaders are WGSL (engine/shaders), compiled by Dawn at load time.
set(GAMIC_DAWN_TAG v20261110.181728)
set(GAMIC_DAWN_COMMIT 37f80f91a029d37019995d4bfa9141fa73fe1cc6)
if(APPLE AND NOT IOS)
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "arm64|aarch64")
        set(_gamic_dawn_pkg macos-latest)
        set(_gamic_dawn_sha 4ae29af28f6c376dab9af430013ea9b42d303c3943335df83b74de91d84ebf9b)
    else()
        message(FATAL_ERROR "gamic: no pinned Dawn build for Intel macOS yet (add the macos-15-intel package hash in "
                            "cmake/Dependencies.cmake)")
    endif()
else()
    message(FATAL_ERROR "gamic: no pinned Dawn build for ${CMAKE_SYSTEM_NAME} yet; see cmake/Dependencies.cmake")
endif()
CPMAddPackage(
    NAME dawn
    URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/Dawn-${GAMIC_DAWN_COMMIT}-${_gamic_dawn_pkg}-Release.tar.gz
    URL_HASH SHA256=${_gamic_dawn_sha}
    DOWNLOAD_ONLY YES
)
find_package(Threads REQUIRED)
find_package(Dawn CONFIG REQUIRED PATHS ${dawn_SOURCE_DIR}/lib/cmake/Dawn NO_DEFAULT_PATH)

# FreeType: TrueType/OpenType text (engine fonts; RmlUi uses it too). No optional codecs.
CPMAddPackage(
    NAME freetype
    URL https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz
    OPTIONS
        "FT_DISABLE_ZLIB ON"
        "FT_DISABLE_BZIP2 ON"
        "FT_DISABLE_PNG ON"
        "FT_DISABLE_HARFBUZZ ON"
        "FT_DISABLE_BROTLI ON"
        "BUILD_SHARED_LIBS OFF"
)
target_compile_options(freetype PRIVATE -w)

# RmlUi: HTML/CSS-like documents for screens and menus (assets/ui/*.rml + *.rcss), rendered through
# the engine's renderer. Uses our FreeType target (it only needs a Freetype::Freetype target to exist).
add_library(Freetype::Freetype ALIAS freetype)
CPMAddPackage(
    NAME RmlUi
    URL https://github.com/mikke89/RmlUi/archive/refs/tags/6.3.tar.gz
    OPTIONS
        "BUILD_SHARED_LIBS OFF"
        "RMLUI_SAMPLES OFF"
        "BUILD_TESTING OFF"
        "RMLUI_FONT_ENGINE freetype"
        "RMLUI_LUA_BINDINGS OFF"
        "RMLUI_SVG_PLUGIN OFF"
        "RMLUI_LOTTIE_PLUGIN OFF"
        "RMLUI_WARNINGS_AS_ERRORS OFF"
        "RMLUI_INSTALL_LICENSES_AND_BUILD_INFO OFF"
)

# Dear ImGui (inspector) with the SDL3 platform + WebGPU renderer backends.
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
    ${imgui_SOURCE_DIR}/backends/imgui_impl_wgpu.cpp
)
target_include_directories(gamic_imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(gamic_imgui PUBLIC IMGUI_IMPL_WEBGPU_BACKEND_DAWN)
target_link_libraries(gamic_imgui PUBLIC SDL3::SDL3-static dawn::webgpu_dawn)
target_compile_options(gamic_imgui PRIVATE -w)
if(APPLE) # its optional surface helper includes Cocoa
    set_source_files_properties(${imgui_SOURCE_DIR}/backends/imgui_impl_wgpu.cpp PROPERTIES COMPILE_OPTIONS "-xobjective-c++")
endif()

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
