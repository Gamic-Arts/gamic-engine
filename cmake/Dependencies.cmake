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
find_package(Threads REQUIRED)
if(EMSCRIPTEN)
    # Browser: emdawnwebgpu maps webgpu.h onto navigator.gpu (an Emscripten "port").
    CPMAddPackage(
        NAME emdawnwebgpu
        URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/emdawnwebgpu_pkg-${GAMIC_DAWN_TAG}.zip
        URL_HASH SHA256=e1ca8224db0e9a62ba043d52a29dc9f1c33ab1437d6ae8f549318879073301cb
        DOWNLOAD_ONLY YES
    )
    add_library(gamic_dawn INTERFACE)
    target_compile_options(gamic_dawn INTERFACE "--use-port=${emdawnwebgpu_SOURCE_DIR}/emdawnwebgpu.port.py")
    target_link_options(gamic_dawn INTERFACE "--use-port=${emdawnwebgpu_SOURCE_DIR}/emdawnwebgpu.port.py")
    add_library(dawn::webgpu_dawn ALIAS gamic_dawn)
elseif(APPLE)
    # The macOS package has the headers (and the macOS library); iOS links the xcframework's slice.
    if(NOT CMAKE_HOST_SYSTEM_PROCESSOR MATCHES "arm64|aarch64" AND NOT IOS)
        message(FATAL_ERROR "gamic: no pinned Dawn build for Intel macOS yet (add the macos-15-intel package hash in "
                            "cmake/Dependencies.cmake)")
    endif()
    CPMAddPackage(
        NAME dawn
        URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/Dawn-${GAMIC_DAWN_COMMIT}-macos-latest-Release.tar.gz
        URL_HASH SHA256=4ae29af28f6c376dab9af430013ea9b42d303c3943335df83b74de91d84ebf9b
        DOWNLOAD_ONLY YES
    )
    if(IOS)
        CPMAddPackage(
            NAME dawn_apple
            URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/dawn-apple-${GAMIC_DAWN_COMMIT}.xcframework.tar.gz
            URL_HASH SHA256=50e52fd132ed11d926c7cea260f01a5e49596b1ac8279004153be2fcc2b73727
            DOWNLOAD_ONLY YES
        )
        if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
            set(_gamic_dawn_slice ios-arm64_x86_64-simulator)
        else()
            set(_gamic_dawn_slice ios-arm64)
        endif()
        file(GLOB _gamic_dawn_lib "${dawn_apple_SOURCE_DIR}/${_gamic_dawn_slice}/libwebgpu_dawn.a"
                                  "${dawn_apple_SOURCE_DIR}/*/${_gamic_dawn_slice}/libwebgpu_dawn.a")
        if(NOT _gamic_dawn_lib)
            message(FATAL_ERROR "gamic: ${_gamic_dawn_slice}/libwebgpu_dawn.a not found in ${dawn_apple_SOURCE_DIR}")
        endif()
        add_library(dawn::webgpu_dawn STATIC IMPORTED GLOBAL)
        set_target_properties(dawn::webgpu_dawn PROPERTIES
            IMPORTED_LOCATION "${_gamic_dawn_lib}"
            INTERFACE_INCLUDE_DIRECTORIES "${dawn_SOURCE_DIR}/include"
            INTERFACE_LINK_LIBRARIES "-framework Foundation;-framework CoreFoundation;-framework IOSurface;-framework QuartzCore;-framework Metal;-framework UIKit;Threads::Threads")
    else()
        find_package(Dawn CONFIG REQUIRED PATHS ${dawn_SOURCE_DIR}/lib/cmake/Dawn NO_DEFAULT_PATH)
    endif()
elseif(ANDROID)
    # Android: static libraries per ABI (Vulkan backend) + the headers package
    CPMAddPackage(
        NAME dawn_headers
        URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/dawn-headers-${GAMIC_DAWN_COMMIT}.tar.gz
        URL_HASH SHA256=569558ff0550b65d834611b454164eebb6dbd1b85135ae9505180d723b46118b
        DOWNLOAD_ONLY YES
    )
    CPMAddPackage(
        NAME dawn_android
        URL https://github.com/google/dawn/releases/download/${GAMIC_DAWN_TAG}/dawn-android-${GAMIC_DAWN_COMMIT}.tar.gz
        URL_HASH SHA256=8eac290ed6c422608dfabb28031987522fc0d91cdc25c2609c80d0f6524d9a7b
        DOWNLOAD_ONLY YES
    )
    set(_gamic_dawn_lib "${dawn_android_SOURCE_DIR}/${CMAKE_ANDROID_ARCH_ABI}/libwebgpu_dawn.a")
    if(NOT EXISTS "${_gamic_dawn_lib}")
        message(FATAL_ERROR "gamic: no Dawn library for ABI ${CMAKE_ANDROID_ARCH_ABI} in ${dawn_android_SOURCE_DIR} "
                            "(arm64-v8a, armeabi-v7a, x86_64, x86)")
    endif()
    add_library(dawn::webgpu_dawn STATIC IMPORTED GLOBAL)
    set_target_properties(dawn::webgpu_dawn PROPERTIES
        IMPORTED_LOCATION "${_gamic_dawn_lib}"
        INTERFACE_INCLUDE_DIRECTORIES "${dawn_headers_SOURCE_DIR}/include"
        INTERFACE_LINK_LIBRARIES "android;log;Threads::Threads")
else()
    message(FATAL_ERROR "gamic: no pinned Dawn build for ${CMAKE_SYSTEM_NAME} yet; see cmake/Dependencies.cmake")
endif()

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
        "JPH_USE_DX12 OFF"   # Jolt's GPU compute (hair) isn't used: no shader compilers needed
        "JPH_USE_VK OFF"
        "JPH_USE_MTL OFF"
)
