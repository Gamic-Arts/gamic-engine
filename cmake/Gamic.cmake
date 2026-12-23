# Functions for projects built on Gamic (this repo's sample games, or a game repo using the engine
# as a submodule).

set(GAMIC_ROOT ${CMAKE_CURRENT_LIST_DIR}/.. CACHE INTERNAL "Gamic engine source root")
include(${CMAKE_CURRENT_LIST_DIR}/GamicAndroid.cmake)

# gamic_add_game(<name> <sources...>)
# Builds a hot-reloadable game dylib: <build>/bin/libgame_<name>.dylib, next to the gamic executable.
function(gamic_add_game name)
    if(GAMIC_SHIPPING)
        gamic_add_shipping_app(${name} ${ARGN})
        return()
    endif()
    add_library(game_${name} SHARED ${ARGN})
    target_link_libraries(game_${name} PRIVATE gamic_game_api gamic_json)
    set_target_properties(game_${name} PROPERTIES
        OUTPUT_NAME game_${name}
        CXX_EXTENSIONS OFF
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
        XCODE_GENERATE_SCHEME ON) # Xcode: build this scheme while gamic runs to hot reload
    gamic_set_warnings(game_${name})
    # Building the engine always builds the games next to it.
    add_dependencies(gamic game_${name})
endfunction()

# Shipping build of a game (GAMIC_SHIPPING=ON; called by gamic_add_game): target game_<name>, an app <name> with
# the game and engine linked in, and the project's assets/ + the engine's shaders (as gamic_shaders/)
# bundled: <name>.app on macOS/iOS, <name>.html + .wasm + .data in the browser, <name>.apk on Android.
# Optional cache variables: GAMIC_APP_NAME (display name), GAMIC_BUNDLE_ID, GAMIC_APP_ICON (a square PNG), GAMIC_ORIENTATIONS (iOS,
# e.g. "UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight"), GAMIC_APP_VERSION ("1.0") and
# GAMIC_APP_BUILD ("1"). Platform services (iOS; game_api.h): GAMIC_IOS_GAME_CENTER and GAMIC_IOS_ICLOUD_KV (ON: the
# app's entitlements), GAMIC_ADMOB_APP_ID_IOS (AdMob's app ID: Info.plist, with Google's SKAdNetwork IDs and
# GAMIC_IOS_TRACKING_TEXT for Apple's tracking prompt) and GAMIC_ADMOB_SDK_DIR (Google's xcframeworks; set before
# the engine is added, it builds the AdMob backend).
function(gamic_add_shipping_app name)
    if(IOS OR (APPLE AND NOT EMSCRIPTEN))
        add_executable(game_${name} MACOSX_BUNDLE ${ARGN} ${GAMIC_ROOT}/engine/src/ship_main.cpp)
    elseif(ANDROID)
        add_library(game_${name} SHARED ${ARGN} ${GAMIC_ROOT}/engine/src/ship_main.cpp)   # libmain.so (GamicAndroid.cmake)
    else()
        add_executable(game_${name} ${ARGN} ${GAMIC_ROOT}/engine/src/ship_main.cpp)
    endif()
    # Same target name as the dev dylib, so a game's CMakeLists works unchanged in both modes.
    set(app game_${name})
    target_link_libraries(${app} PRIVATE gamic_engine)
    set_target_properties(${app} PROPERTIES OUTPUT_NAME ${name} CXX_EXTENSIONS OFF RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
    gamic_set_warnings(${app})
    # Functions nothing reaches are left out of the app (the web's linker does this by itself; Android's needs to
    # know what the app exports: GamicAndroid.cmake).
    if(APPLE)
        target_link_options(${app} PRIVATE "LINKER:-dead_strip")
    endif()
    if(NOT GAMIC_APP_NAME)
        set(GAMIC_APP_NAME ${name})
    endif()
    if(NOT GAMIC_BUNDLE_ID)
        set(GAMIC_BUNDLE_ID "dev.gamic.${name}")
    endif()
    if(NOT GAMIC_ORIENTATIONS)
        set(GAMIC_ORIENTATIONS "UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight")
    endif()

    if(ANDROID)
        gamic_android_app(${name} ${app})
        return()
    endif()

    if(EMSCRIPTEN)
        set_target_properties(${app} PROPERTIES SUFFIX ".html")
        # GAMIC_WEB_SPLIT_ASSETS: the assets go in several data packages under GAMIC_WEB_PACK_MIB each (hosts with a
        # per-file cap) instead of one, loaded by the shell (assets.packs.js) before the game starts.
        if(GAMIC_WEB_SPLIT_ASSETS)
            if(NOT GAMIC_WEB_PACK_MIB)
                set(GAMIC_WEB_PACK_MIB 20)
            endif()
            find_package(Python3 COMPONENTS Interpreter REQUIRED)
            # its own step that runs on every build (an asset change alone does not relink the game); packing
            # 100+ MB takes about a second.
            add_custom_target(${app}_assets ALL
                COMMAND ${Python3_EXECUTABLE} ${GAMIC_ROOT}/tools/web_pack.py ${EMSCRIPTEN_ROOT_PATH} ${GAMIC_ASSET_DIR} ${CMAKE_BINARY_DIR}/bin ${GAMIC_WEB_PACK_MIB}
                COMMENT "Packing ${name}'s assets for the web" VERBATIM)
            target_link_options(${app} PRIVATE "-sFORCE_FILESYSTEM=1")
        else()
            target_link_options(${app} PRIVATE "--preload-file=${GAMIC_ASSET_DIR}@/assets")
            file(WRITE ${CMAKE_BINARY_DIR}/bin/assets.packs.js "// assets are preloaded with the game (no split packages)\n")
        endif()
        # GAMIC_WEB_SHELL: the game's own page (its loading screen); cmake/web_shell.html by default
        if(NOT GAMIC_WEB_SHELL)
            set(GAMIC_WEB_SHELL ${GAMIC_ROOT}/cmake/web_shell.html)
        endif()
        target_link_options(${app} PRIVATE
            "--preload-file=${GAMIC_ROOT}/engine/shaders@/gamic_shaders"
            "--shell-file=${GAMIC_WEB_SHELL}"
            "-sALLOW_MEMORY_GROWTH=1" "-sSTACK_SIZE=1048576" "-sASYNCIFY=1" "-sEXIT_RUNTIME=0")
        set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${GAMIC_WEB_SHELL})
        return()
    endif()

    # Apple: Info.plist + resources copied into the bundle after linking. GAMIC_APP_ICON (a 1024 px PNG): the iOS
    # home screen icons, resized with sips (iPhone 60 pt @2x/@3x, iPad 76 pt @2x).
    set(GAMIC_PLIST_ICONS "")
    set(_icon_cmds "")
    if(GAMIC_APP_ICON AND IOS)
        set(GAMIC_PLIST_ICONS "    <key>CFBundleIcons</key><dict><key>CFBundlePrimaryIcon</key><dict><key>CFBundleIconFiles</key><array><string>AppIcon60x60</string></array></dict></dict>
    <key>CFBundleIcons~ipad</key><dict><key>CFBundlePrimaryIcon</key><dict><key>CFBundleIconFiles</key><array><string>AppIcon60x60</string><string>AppIcon76x76</string></array></dict></dict>")
    endif()
    if(NOT GAMIC_APP_VERSION)
        set(GAMIC_APP_VERSION "1.0")
    endif()
    if(NOT GAMIC_APP_BUILD)
        set(GAMIC_APP_BUILD "1")
    endif()
    # Platform services: Info.plist keys and entitlements
    set(GAMIC_PLIST_EXTRA "")
    if(IOS AND NOT GAMIC_WITH_SERVICES AND (GAMIC_IOS_GAME_CENTER OR GAMIC_IOS_ICLOUD_KV OR GAMIC_ADMOB_APP_ID_IOS))
        message(FATAL_ERROR "gamic: GAMIC_IOS_GAME_CENTER, GAMIC_IOS_ICLOUD_KV and GAMIC_ADMOB_APP_ID_IOS need the platform "
                            "services: set(GAMIC_WITH_SERVICES ON) before add_subdirectory(gamic)")
    endif()
    if(GAMIC_WITH_VOICE)   # (an app that asks for no permission must not carry its text)
        string(APPEND GAMIC_PLIST_EXTRA "    <key>NSMicrophoneUsageDescription</key><string>${GAMIC_APP_NAME} listens when you speak to it (voice input).</string>
    <key>NSSpeechRecognitionUsageDescription</key><string>${GAMIC_APP_NAME} turns what you say into text for voice input.</string>\n")
    endif()
    set(_entitlements "")
    if(IOS AND GAMIC_ADMOB_APP_ID_IOS)
        if(NOT GAMIC_IOS_TRACKING_TEXT)
            set(GAMIC_IOS_TRACKING_TEXT "Your data is used to show you more relevant ads.")
        endif()
        file(STRINGS ${GAMIC_ROOT}/cmake/admob_skadnetworks.txt _skan REGEX "skadnetwork$")
        set(_items "")
        foreach(_id ${_skan})
            string(APPEND _items "<dict><key>SKAdNetworkIdentifier</key><string>${_id}</string></dict>")
        endforeach()
        string(APPEND GAMIC_PLIST_EXTRA "    <key>GADApplicationIdentifier</key><string>${GAMIC_ADMOB_APP_ID_IOS}</string>
    <key>NSUserTrackingUsageDescription</key><string>${GAMIC_IOS_TRACKING_TEXT}</string>
    <key>SKAdNetworkItems</key><array>${_items}</array>")
    endif()
    if(IOS AND GAMIC_IOS_GAME_CENTER)
        string(APPEND _entitlements "    <key>com.apple.developer.game-center</key><true/>\n")
    endif()
    if(IOS AND GAMIC_IOS_ICLOUD_KV)
        string(APPEND _entitlements "    <key>com.apple.developer.ubiquity-kvstore-identifier</key><string>$(TeamIdentifierPrefix)${GAMIC_BUNDLE_ID}</string>\n")
    endif()
    set(_entitlements_file "")
    if(_entitlements)
        set(_entitlements_file ${CMAKE_CURRENT_BINARY_DIR}/${name}.entitlements)
        # (CONFIGURE: rewritten only when it changes; Xcode fails a build whose entitlements change mid-build, and a
        # re-configure runs inside the build)
        file(CONFIGURE OUTPUT ${_entitlements_file} @ONLY CONTENT "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n${_entitlements}</dict>\n</plist>\n")
        set_target_properties(${app} PROPERTIES XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS ${_entitlements_file})
        if(NOT CMAKE_GENERATOR STREQUAL "Xcode")
            # Simulator builds (Ninja, ad-hoc signed): like Xcode, the entitlements go in the binary (a signature can't
            # carry them unprovisioned); Game Center's only: iCloud's needs the team's prefix
            set(_sim_entitlements ${CMAKE_CURRENT_BINARY_DIR}/${name}-simulator.entitlements)
            set(_sim_keys "")
            if(GAMIC_IOS_GAME_CENTER)
                set(_sim_keys "    <key>com.apple.developer.game-center</key><true/>\n")
            endif()
            file(CONFIGURE OUTPUT ${_sim_entitlements} @ONLY CONTENT "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n<plist version=\"1.0\">\n<dict>\n${_sim_keys}</dict>\n</plist>\n")
            target_link_options(${app} PRIVATE "LINKER:-sectcreate,__TEXT,__entitlements,${_sim_entitlements}")
            set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${_sim_entitlements})
        endif()
    endif()
    if(IOS AND GAMIC_ADMOB_SDK_DIR)   # Google's static SDK carries Swift: link the Swift runtime, keep its ObjC categories
        if(CMAKE_GENERATOR STREQUAL "Xcode")
            set_target_properties(${app} PROPERTIES
                XCODE_ATTRIBUTE_LIBRARY_SEARCH_PATHS "$(TOOLCHAIN_DIR)/usr/lib/swift/$(PLATFORM_NAME) $(SDKROOT)/usr/lib/swift"
                XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "/usr/lib/swift @executable_path/Frameworks")
        else()
            execute_process(COMMAND xcrun --find swiftc OUTPUT_VARIABLE _swiftc OUTPUT_STRIP_TRAILING_WHITESPACE)
            get_filename_component(_toolchain "${_swiftc}/../.." ABSOLUTE)
            set(_plat iphoneos)
            if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
                set(_plat iphonesimulator)
            endif()
            target_link_options(${app} PRIVATE "-L${_toolchain}/lib/swift/${_plat}" "-L${CMAKE_OSX_SYSROOT}/usr/lib/swift" "-Wl,-rpath,/usr/lib/swift")
        endif()
        target_link_options(${app} PRIVATE "-ObjC")
    endif()
    string(REPLACE " " "</string><string>" _orientations "${GAMIC_ORIENTATIONS}")
    set(GAMIC_PLIST_ORIENTATIONS "<string>${_orientations}</string>")
    set(GAMIC_PLIST_EXECUTABLE ${name})
    configure_file(${GAMIC_ROOT}/cmake/ShipInfo.plist.in ${CMAKE_CURRENT_BINARY_DIR}/${name}-Info.plist @ONLY)
    set_target_properties(${app} PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_BINARY_DIR}/${name}-Info.plist
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER ${GAMIC_BUNDLE_ID}
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2")
    if(IOS)
        set(_res "$<TARGET_BUNDLE_DIR:${app}>")
    else()
        set(_res "$<TARGET_BUNDLE_CONTENT_DIR:${app}>/Resources")
    endif()
    if(GAMIC_APP_ICON AND IOS)
        set(_icon_cmds COMMAND sips -s format png -z 120 120 ${GAMIC_APP_ICON} --out ${_res}/AppIcon60x60@2x.png
                       COMMAND sips -s format png -z 180 180 ${GAMIC_APP_ICON} --out ${_res}/AppIcon60x60@3x.png
                       COMMAND sips -s format png -z 152 152 ${GAMIC_APP_ICON} --out ${_res}/AppIcon76x76@2x~ipad.png)
    endif()
    # Bundling is its own step that runs on every build (an asset change alone does not relink the app),
    # then the ad-hoc signature (Ninja simulator builds), which a changed resource invalidates.
    set(_sign "")
    if(IOS AND NOT CMAKE_GENERATOR STREQUAL "Xcode")
        # (no entitlements: an ad-hoc signature can't carry provisioned ones and the simulator refuses to launch the
        # app; Game Center still signs in there, iCloud stays off. Device builds go through Xcode with them.)
        set(_sign COMMAND codesign --force --sign - --timestamp=none $<TARGET_BUNDLE_DIR:${app}>)
    endif()
    if(CMAKE_GENERATOR STREQUAL "Xcode")
        # Xcode (device builds): part of the app target, so building its scheme alone bundles them, and before
        # the link (a POST_BUILD step runs after Xcode's CodeSign and breaks the signature).
        add_custom_command(TARGET ${app} PRE_LINK
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ASSET_DIR} ${_res}/assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ROOT}/engine/shaders ${_res}/gamic_shaders
            ${_icon_cmds}
            COMMENT "Bundling assets and engine shaders into ${name}" VERBATIM)
    else()
        add_custom_target(${app}_bundle ALL
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ASSET_DIR} ${_res}/assets
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ROOT}/engine/shaders ${_res}/gamic_shaders
            ${_icon_cmds}
            ${_sign}
            COMMENT "Bundling assets and engine shaders into ${name}" VERBATIM)
        add_dependencies(${app}_bundle ${app})
    endif()
endfunction()

# gamic_add_game_tests(GAMES <names...> [DETERMINISM <scenario names...>])
# Registers ctests for a project's assets: every assets/scenarios/*.json as scenario.<name>,
# validate.<game> per game, determinism.<scenario> (two runs, byte-identical dumps),
# assets.pipeline (asset validation + manifest freshness), and lint.format / lint.tidy: the
# project's C++ against the engine's code conventions (docs/CONVENTIONS.md; skipped without LLVM: brew install llvm).
# Call after enable_testing().
function(gamic_add_game_tests)
    if(GAMIC_SHIPPING)
        return() # scenarios run against the dev build (`gamic`), which shipping configures don't have
    endif()
    cmake_parse_arguments(ARG "" "" "GAMES;DETERMINISM" ${ARGN})
    file(GLOB scenarios CONFIGURE_DEPENDS ${GAMIC_ASSET_DIR}/scenarios/*.json)
    foreach(scenario ${scenarios})
        get_filename_component(name ${scenario} NAME_WE)
        add_test(NAME scenario.${name} COMMAND gamic --scenario ${scenario} WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    endforeach()
    foreach(game ${ARG_GAMES})
        add_test(NAME validate.${game} COMMAND gamic --validate --game ${game})
    endforeach()
    foreach(scenario ${ARG_DETERMINISM})
        add_test(NAME determinism.${scenario}
            COMMAND ${CMAKE_COMMAND}
                -DGAMIC=$<TARGET_FILE:gamic>
                -DSCENARIO=${GAMIC_ASSET_DIR}/scenarios/${scenario}.json
                -DOUT=${CMAKE_BINARY_DIR}/out/determinism_${scenario}
                -P ${GAMIC_ROOT}/cmake/determinism.cmake)
    endforeach()
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    get_filename_component(project_root ${GAMIC_ASSET_DIR} DIRECTORY)
    add_test(NAME assets.pipeline COMMAND ${Python3_EXECUTABLE} ${GAMIC_ROOT}/tools/asset_pipeline.py verify
             WORKING_DIRECTORY ${project_root})
    foreach(check format tidy)
        add_test(NAME lint.${check}
                 COMMAND ${Python3_EXECUTABLE} ${GAMIC_ROOT}/tools/lint.py ${check} --root ${project_root}
                         --build ${CMAKE_BINARY_DIR} --paths .)
        set_tests_properties(lint.${check} PROPERTIES SKIP_RETURN_CODE 77)   # no LLVM installed
    endforeach()
endfunction()
