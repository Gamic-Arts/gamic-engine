# Android packaging for a shipping game (included by Gamic.cmake when ANDROID). The game, engine and SDL3 are one
# shared library, libmain.so; this turns it into a signed APK with the SDK's own tools (no Gradle):
#   javac + d8   SDL's Java activity and cmake/android/GamicActivity.java -> classes.dex
#   aapt2 link   the manifest (cmake/android/AndroidManifest.xml.in) + assets/bundle/{assets,gamic_shaders}
#   zip          classes.dex and lib/<abi>/libmain.so into the package
#   zipalign + apksigner (a debug keystore made in the build dir, or GAMIC_ANDROID_KEYSTORE)
# Output: <build>/bin/<name>.apk. The SDK is found from ANDROID_HOME / ANDROID_SDK_ROOT or next to the NDK.
#
# Optional cache variables: GAMIC_ANDROID_MIN_SDK (26), GAMIC_ANDROID_TARGET_SDK (35), GAMIC_ANDROID_VERSION_CODE (1),
# GAMIC_ANDROID_VERSION_NAME ("1.0"), GAMIC_ANDROID_KEYSTORE / _KEY_ALIAS / _STORE_PASS (release signing).

function(gamic_android_app name app)
    # Find the SDK and its tools
    set(_sdk "$ENV{ANDROID_HOME}")
    if(NOT _sdk)
        set(_sdk "$ENV{ANDROID_SDK_ROOT}")
    endif()
    if(NOT _sdk AND CMAKE_ANDROID_NDK)
        get_filename_component(_sdk "${CMAKE_ANDROID_NDK}/../.." ABSOLUTE)
    endif()
    if(NOT _sdk AND ANDROID_NDK)
        get_filename_component(_sdk "${ANDROID_NDK}/../.." ABSOLUTE)
    endif()
    if(NOT GAMIC_ANDROID_TARGET_SDK)
        set(GAMIC_ANDROID_TARGET_SDK 35)
    endif()
    if(NOT GAMIC_ANDROID_MIN_SDK)
        set(GAMIC_ANDROID_MIN_SDK 26)
    endif()
    set(_jar "${_sdk}/platforms/android-${GAMIC_ANDROID_TARGET_SDK}/android.jar")
    file(GLOB _build_tools LIST_DIRECTORIES true "${_sdk}/build-tools/*")
    list(SORT _build_tools COMPARE NATURAL ORDER DESCENDING)
    list(GET _build_tools 0 _bt)
    if(NOT EXISTS "${_jar}" OR NOT EXISTS "${_bt}/aapt2")
        message(FATAL_ERROR "gamic: Android SDK not found or incomplete at '${_sdk}': need platforms/android-${GAMIC_ANDROID_TARGET_SDK} "
                            "and build-tools (sdkmanager \"platforms;android-${GAMIC_ANDROID_TARGET_SDK}\" \"build-tools;35.0.0\"); "
                            "set ANDROID_HOME to the SDK")
    endif()
    find_package(Java 17 REQUIRED COMPONENTS Development)
    get_filename_component(_jdk_bin "${Java_JAVAC_EXECUTABLE}" DIRECTORY)

    # libmain.so: SDL's Java activity loads it and calls SDL_main (ship_main.cpp). The JNI entry points live in
    # SDL3's static library, which nothing in C++ references: link all of it.
    set(_dir ${CMAKE_BINARY_DIR}/apk/${name})   # staging, per app
    # (built with symbols into unstripped/, for symbolicating crashes; the APK gets a stripped copy: 146 -> 27 MB)
    set_target_properties(${app} PROPERTIES OUTPUT_NAME main LIBRARY_OUTPUT_DIRECTORY ${_dir}/unstripped)
    target_link_options(${app} PRIVATE "-Wl,--whole-archive" "$<TARGET_FILE:SDL3::SDL3-static>" "-Wl,--no-whole-archive"
                        "-Wl,--no-undefined" "-u" "SDL_main")
    # Only what Java calls is exported, so the linker can leave out the functions nothing reaches.
    set(_exports ${GAMIC_ROOT}/cmake/android/exports.map)
    target_link_options(${app} PRIVATE "-Wl,--gc-sections" "-Wl,--version-script=${_exports}")
    set_property(TARGET ${app} APPEND PROPERTY LINK_DEPENDS ${_exports})
    target_link_libraries(${app} PRIVATE android log)

    # Manifest
    if(NOT GAMIC_ANDROID_VERSION_CODE)
        set(GAMIC_ANDROID_VERSION_CODE 1)
    endif()
    if(NOT GAMIC_ANDROID_VERSION_NAME)
        set(GAMIC_ANDROID_VERSION_NAME "1.0")
    endif()
    set(GAMIC_ANDROID_ORIENTATION fullSensor)   # from the iOS orientations
    if(GAMIC_ORIENTATIONS MATCHES "Portrait" AND NOT GAMIC_ORIENTATIONS MATCHES "Landscape")
        set(GAMIC_ANDROID_ORIENTATION sensorPortrait)
    elseif(GAMIC_ORIENTATIONS MATCHES "Landscape" AND NOT GAMIC_ORIENTATIONS MATCHES "Portrait")
        set(GAMIC_ANDROID_ORIENTATION sensorLandscape)
    endif()
    string(REGEX REPLACE "[^A-Za-z0-9_.]" "_" GAMIC_BUNDLE_ID "${GAMIC_BUNDLE_ID}")
    # Launcher icon (GAMIC_APP_ICON: a square PNG, 1024 px ideally): 192 px, resized with sips where there is one
    set(_res_cmds "")
    set(_res_link "")
    set(GAMIC_ANDROID_ICON_ATTR "")
    if(GAMIC_APP_ICON)
        find_program(_sips sips)
        set(_icon ${_dir}/res/mipmap-xxxhdpi/ic_launcher.png)
        if(_sips)
            set(_res_cmds COMMAND ${CMAKE_COMMAND} -E make_directory ${_dir}/res/mipmap-xxxhdpi
                          COMMAND ${_sips} -s format png -z 192 192 ${GAMIC_APP_ICON} --out ${_icon})
        else()
            set(_res_cmds COMMAND ${CMAKE_COMMAND} -E make_directory ${_dir}/res/mipmap-xxxhdpi
                          COMMAND ${CMAKE_COMMAND} -E copy ${GAMIC_APP_ICON} ${_icon})
        endif()
        list(APPEND _res_cmds COMMAND ${_bt}/aapt2 compile --dir ${_dir}/res -o ${_dir}/res.zip)
        set(_res_link ${_dir}/res.zip)
        set(GAMIC_ANDROID_ICON_ATTR "android:icon=\"@mipmap/ic_launcher\"")
    endif()
    configure_file(${GAMIC_ROOT}/cmake/android/AndroidManifest.xml.in ${_dir}/AndroidManifest.xml @ONLY)

    # Signing: a debug keystore unless a release one is given
    if(GAMIC_ANDROID_KEYSTORE)
        set(_ks "${GAMIC_ANDROID_KEYSTORE}")
        set(_alias "${GAMIC_ANDROID_KEY_ALIAS}")
        set(_pass "${GAMIC_ANDROID_STORE_PASS}")
    else()
        set(_ks ${_dir}/debug.keystore)
        set(_alias androiddebugkey)
        set(_pass android)
        add_custom_command(OUTPUT ${_ks}
            COMMAND ${_jdk_bin}/keytool -genkeypair -keystore ${_ks} -storepass android -keypass android -alias androiddebugkey
                    -keyalg RSA -keysize 2048 -validity 10000 -dname "CN=Android Debug,O=Android,C=US"
            COMMENT "Making a debug keystore" VERBATIM)
    endif()

    # Java: SDL's activity + GamicActivity -> classes.dex
    file(GLOB _sdl_java "${SDL3_SOURCE_DIR}/android-project/app/src/main/java/org/libsdl/app/*.java")
    set(_java ${_sdl_java} ${GAMIC_ROOT}/cmake/android/GamicActivity.java)
    add_custom_command(OUTPUT ${_dir}/dex/classes.dex
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${_dir}/classes ${_dir}/dex
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_dir}/classes ${_dir}/dex
        COMMAND ${Java_JAVAC_EXECUTABLE} -nowarn -Xlint:-options --release 11 -classpath ${_jar} -d ${_dir}/classes ${_java}
        COMMAND ${_jdk_bin}/jar cf ${_dir}/classes.jar -C ${_dir}/classes .
        COMMAND ${CMAKE_COMMAND} -E env JAVA_HOME=${_jdk_bin}/..
                ${_bt}/d8 --min-api ${GAMIC_ANDROID_MIN_SDK} --lib ${_jar} --output ${_dir}/dex --release ${_dir}/classes.jar
        DEPENDS ${_java}
        COMMENT "Compiling the Android activity" VERBATIM)

    # The package: manifest + assets, then dex and the library, aligned and signed. Runs on every build (assets).
    set(_apk ${CMAKE_BINARY_DIR}/bin/${name}.apk)
    add_custom_target(${app}_apk ALL
        COMMAND ${CMAKE_COMMAND} -E rm -rf ${_dir}/stage ${_dir}/unsigned.apk ${_dir}/aligned.apk
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_dir}/stage/bundle
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ASSET_DIR} ${_dir}/stage/bundle/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory ${GAMIC_ROOT}/engine/shaders ${_dir}/stage/bundle/gamic_shaders
        COMMAND ${CMAKE_COMMAND} -E make_directory ${_dir}/lib/${CMAKE_ANDROID_ARCH_ABI}
        COMMAND ${CMAKE_STRIP} --strip-unneeded -o ${_dir}/lib/${CMAKE_ANDROID_ARCH_ABI}/libmain.so ${_dir}/unstripped/libmain.so
        ${_res_cmds}
        COMMAND ${_bt}/aapt2 link -o ${_dir}/unsigned.apk -I ${_jar} --manifest ${_dir}/AndroidManifest.xml -A ${_dir}/stage ${_res_link}
                --min-sdk-version ${GAMIC_ANDROID_MIN_SDK} --target-sdk-version ${GAMIC_ANDROID_TARGET_SDK} -0 png -0 ttf -0 otf
        COMMAND ${CMAKE_COMMAND} -E chdir ${_dir}/dex zip -q ${_dir}/unsigned.apk classes.dex
        COMMAND ${CMAKE_COMMAND} -E chdir ${_dir} zip -q -0 ${_dir}/unsigned.apk lib/${CMAKE_ANDROID_ARCH_ABI}/libmain.so
        COMMAND ${_bt}/zipalign -f -P 16 4 ${_dir}/unsigned.apk ${_dir}/aligned.apk
        COMMAND ${CMAKE_COMMAND} -E env JAVA_HOME=${_jdk_bin}/.. ${_bt}/apksigner sign --ks ${_ks} --ks-key-alias ${_alias}
                --ks-pass pass:${_pass} --out ${_apk} ${_dir}/aligned.apk
        DEPENDS ${app} ${_dir}/dex/classes.dex ${_ks} ${_dir}/AndroidManifest.xml
        BYPRODUCTS ${_apk}
        COMMENT "Packaging ${name}.apk" VERBATIM)
endfunction()
