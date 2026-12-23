# Header-only public API the game dylibs compile against. Games link NOTHING from the engine.
add_library(gamic_game_api INTERFACE)
target_include_directories(gamic_game_api INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
# Games built in another project inherit the language level from here.
target_compile_features(gamic_game_api INTERFACE cxx_std_20)

# Engine core as a static library so tests can link it.
add_library(gamic_engine STATIC
    src/app/app.cpp
    src/app/app_setup.cpp
    src/app/app_animation.cpp
    src/app/app_display.cpp
    src/app/app_windowed.cpp
    src/app/app_api.cpp
    src/app/app_api_platform.cpp
    src/app/app_commands.cpp
    src/app/app_debug.cpp
    src/app/app_render.cpp
    src/app/app_scenario.cpp
    src/app/app_state.cpp
    src/app/app_observe.cpp
    src/assets/assets.cpp
    src/assets/assets_meshes.cpp
    src/assets/skeleton.cpp
    src/assets/skeleton_gltf.cpp
    src/audio/audio.cpp
    src/audio/decode.cpp
    src/audio/music.cpp
    src/audio/miniaudio_impl.c
    src/core/args.cpp
    src/core/log.cpp
    src/core/i18n.cpp
    src/debug/debug_server.cpp
    src/fx/effects.cpp
    src/host/game_module.cpp
    src/input/input.cpp
    src/input/back_swipe.cpp
    src/input/input_events.cpp
    src/input/gamepad.cpp
    src/net/websocket.cpp
    src/platform/platform.cpp
    src/platform/services.cpp
    src/render/fonts.cpp
    src/render/renderer.cpp
    src/render/renderer_device.cpp
    src/render/renderer_resources.cpp
    src/render/renderer_lit2d.cpp
    src/render/renderer_pipelines.cpp
    src/render/renderer_submit.cpp
    src/render/third_party_impl.cpp
    src/scenario/scenario.cpp
    src/voice/mic.cpp
    src/voice/speech.cpp
    src/world/serialize.cpp
    src/world/serialize_fields.cpp
    src/world/types.cpp
    src/world/world.cpp
)
target_include_directories(gamic_engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(gamic_engine PUBLIC
    gamic_game_api gamic_json gamic_stb gamic_cgltf gamic_miniaudio SDL3::SDL3-static dawn::webgpu_dawn freetype)
target_compile_definitions(gamic_engine PRIVATE
    GAMIC_DEFAULT_ASSET_DIR="${GAMIC_ASSET_DIR}"
    GAMIC_DEFAULT_GAME="${GAMIC_DEFAULT_GAME}"
    GAMIC_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders")
gamic_set_warnings(gamic_engine)
# The ImGui inspector: dev builds only
if(GAMIC_SHIPPING)
    target_sources(gamic_engine PRIVATE src/debug/inspector_none.cpp)
else()
    target_sources(gamic_engine PRIVATE src/debug/inspector.cpp)
    target_link_libraries(gamic_engine PUBLIC gamic_imgui)
endif()
# Optional parts (GAMIC_WITH_*, see the top CMakeLists.txt). The definitions pick what the code reports as missing.
target_compile_definitions(gamic_engine PRIVATE
    GAMIC_WITH_VOICE=$<BOOL:${GAMIC_WITH_VOICE}>
    GAMIC_WITH_SERVICES=$<BOOL:${GAMIC_WITH_SERVICES}>)
if(GAMIC_WITH_RMLUI)
    target_sources(gamic_engine PRIVATE src/ui/ui_model.cpp src/ui/ui_system.cpp src/ui/ui_bridges.cpp
                   src/ui/ui_inspect.cpp src/ui/ui_scroll.cpp src/ui/ui_transitions.cpp)
    target_link_libraries(gamic_engine PUBLIC RmlUi::RmlUi)
else()
    target_sources(gamic_engine PRIVATE src/ui/ui_none.cpp)
endif()
# Third-party implementation units: don't hold them to our warning flags.
set_source_files_properties(src/render/third_party_impl.cpp src/audio/miniaudio_impl.c PROPERTIES COMPILE_OPTIONS "-w")
if(APPLE)
    target_link_libraries(gamic_engine PUBLIC "-framework CoreAudio" "-framework AudioToolbox" "-framework Foundation")
    # WebSockets: NSURLSessionWebSocketTask (Objective-C++, ARC).
    target_sources(gamic_engine PRIVATE src/net/websocket_apple.mm)
    set_source_files_properties(src/net/websocket_apple.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    # Speech: SFSpeechRecognizer fed by AVAudioEngine (Objective-C++, ARC).
    if(GAMIC_WITH_VOICE)
        target_sources(gamic_engine PRIVATE src/voice/speech_apple.mm src/voice/mic_apple.mm)
        set_source_files_properties(src/voice/speech_apple.mm src/voice/mic_apple.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
        target_link_libraries(gamic_engine PUBLIC "-framework Speech" "-framework AVFoundation")
    endif()
endif()
if(EMSCRIPTEN)
    target_link_options(gamic_engine PUBLIC "-lwebsocket.js")   # the browser's WebSocket (emscripten/websocket.h)
endif()
# Device haptics
if(IOS)
    target_sources(gamic_engine PRIVATE src/platform/haptics_ios.mm)
    set_source_files_properties(src/platform/haptics_ios.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(gamic_engine PUBLIC "-framework UIKit")
elseif(ANDROID)
    target_sources(gamic_engine PRIVATE src/platform/haptics_android.cpp)
else()
    target_sources(gamic_engine PRIVATE src/platform/haptics_none.cpp)
endif()
# Platform services (platform/services.h): GameKit, iCloud key-value, UserNotifications on iOS; AdMob when the
# game supplies Google's SDK (GAMIC_ADMOB_SDK_DIR: a folder holding GoogleMobileAds.xcframework and
# UserMessagingPlatform.xcframework); JNI into GamicActivity on Android; nothing elsewhere,
# or without GAMIC_WITH_SERVICES.
if(IOS AND GAMIC_WITH_SERVICES)
    target_sources(gamic_engine PRIVATE src/platform/services_apple.mm)
    set_source_files_properties(src/platform/services_apple.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc")
    target_link_libraries(gamic_engine PUBLIC "-framework GameKit" "-framework UserNotifications" "-framework AppTrackingTransparency")
    if(GAMIC_ADMOB_SDK_DIR)
        target_sources(gamic_engine PRIVATE src/platform/services_admob.mm)
        set_source_files_properties(src/platform/services_admob.mm PROPERTIES LANGUAGE CXX COMPILE_OPTIONS "-xobjective-c++;-fobjc-arc;-fmodules")
        target_compile_definitions(gamic_engine PRIVATE GAMIC_HAS_ADMOB=1)
        target_link_libraries(gamic_engine PUBLIC "${GAMIC_ADMOB_SDK_DIR}/GoogleMobileAds.xcframework" "${GAMIC_ADMOB_SDK_DIR}/UserMessagingPlatform.xcframework"
                              "-framework JavaScriptCore")   # (the SDK's measurement code; not auto-linked)
    endif()
elseif(ANDROID AND GAMIC_WITH_SERVICES)
    target_sources(gamic_engine PRIVATE src/platform/services_android.cpp)
else()
    target_sources(gamic_engine PRIVATE src/platform/services_none.cpp)
endif()
if(IOS)
    target_link_libraries(gamic_engine PUBLIC "-framework AVFoundation")
    # miniaudio's iOS backend uses AVAudioSession (Objective-C).
    set_property(SOURCE src/audio/miniaudio_impl.c APPEND PROPERTY COMPILE_OPTIONS "-xobjective-c")
endif()
if(GAMIC_SHIPPING)
    target_compile_definitions(gamic_engine PUBLIC GAMIC_SHIPPING=1)
    # Games link ship_main.cpp themselves (gamic_add_game); there is no `gamic` dev executable.
    return()
endif()

add_executable(gamic src/main.cpp)
target_link_libraries(gamic PRIVATE gamic_engine)
if(APPLE AND NOT IOS)
    # A command-line tool has no bundle: embed an Info.plist (privacy usage strings for the microphone/speech)
    target_link_options(gamic PRIVATE "LINKER:-sectcreate,__TEXT,__info_plist,${CMAKE_CURRENT_SOURCE_DIR}/../cmake/DevInfo.plist")
    set_property(TARGET gamic APPEND PROPERTY LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../cmake/DevInfo.plist)
endif()
gamic_set_warnings(gamic)

# Xcode: a "gamic" scheme that runs from the project root (so out/ lands there), and headers + WGSL in the
# navigator. Edit the scheme's arguments for --game <name>, --scenario ..., --serve.
if(CMAKE_GENERATOR STREQUAL "Xcode")
    file(GLOB_RECURSE GAMIC_BROWSE_FILES CONFIGURE_DEPENDS
        ${CMAKE_CURRENT_SOURCE_DIR}/include/*.h ${CMAKE_CURRENT_SOURCE_DIR}/src/*.h
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/*.wgsl)
    target_sources(gamic_engine PRIVATE ${GAMIC_BROWSE_FILES})
    set_source_files_properties(${GAMIC_BROWSE_FILES} PROPERTIES HEADER_FILE_ONLY ON)
    get_target_property(GAMIC_ENGINE_SOURCES gamic_engine SOURCES)
    source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${GAMIC_ENGINE_SOURCES})
    set_target_properties(gamic PROPERTIES
        XCODE_GENERATE_SCHEME ON
        XCODE_SCHEME_WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        XCODE_SCHEME_ARGUMENTS "--game;${GAMIC_DEFAULT_GAME}")
endif()
