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
add_library(vibe_json INTERFACE)
target_include_directories(vibe_json SYSTEM INTERFACE ${nlohmann_json_SOURCE_DIR}/single_include)

CPMAddPackage(
    NAME stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(vibe_stb INTERFACE)
target_include_directories(vibe_stb SYSTEM INTERFACE ${stb_SOURCE_DIR})

CPMAddPackage(
    NAME doctest
    URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
    DOWNLOAD_ONLY YES
)
add_library(vibe_doctest INTERFACE)
target_include_directories(vibe_doctest SYSTEM INTERFACE ${doctest_SOURCE_DIR})

# Jolt Physics is added when the 3D phase starts (see docs/ARCHITECTURE.md).
