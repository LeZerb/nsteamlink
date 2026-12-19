# webOS port: included by the top-level CMakeLists.txt after add_subdirectory(app)
# when configured with -DNSL_PLATFORM_OVERRIDE=webos. Everything webOS-specific in
# the build lives here, so upstream CMake files stay untouched apart from the hook.

option(NSL_WEBOS_AUTO_1080 "Auto resolution requests 1080p (default 720p for software decoding)" OFF)
file(STRINGS "${CMAKE_SOURCE_DIR}/packaging/webos/app-id" NSL_WEBOS_DEFAULT_APP_ID LIMIT_COUNT 1)
set(NSL_WEBOS_APP_ID "${NSL_WEBOS_DEFAULT_APP_ID}" CACHE STRING "webOS application id")

target_compile_definitions(nsl_platform PRIVATE
    NSL_WEBOS_AUTO_1080=$<BOOL:${NSL_WEBOS_AUTO_1080}>)
target_include_directories(nsl_platform PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos")
# Headers the NDK's older glibc lacks (sys/random.h), webOS build only.
target_include_directories(nsl_platform BEFORE PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos/compat")

# Dependency prefix inside the NDK sysroot (scripts/webos/env.sh). ihslib links
# protobuf-c by bare name (-lprotobuf-c) without its pkg-config library dir.
set(NSL_WEBOS_DEPS_PREFIX "/opt/nsteamlink" CACHE PATH "Sysroot-relative prefix of the port's dependencies")
target_link_directories(nsteamlink PRIVATE "${CMAKE_SYSROOT}${NSL_WEBOS_DEPS_PREFIX}/lib")

# The TV's libstdc++/libgcc can be older than the NDK's (GLIBCXX_* missing at
# start-up), so the C++ runtime is linked into the executable.
target_link_options(nsteamlink PRIVATE -static-libstdc++ -static-libgcc)
# pkg-config --static also lists private deps of shared system libraries
# (freetype -> png/bz2/z); record only libraries that are actually used.
target_link_options(nsteamlink PRIVATE "LINKER:--as-needed")

# Bundled shared libraries (the SDL2 backport) live in <pkg>/lib. The final
# search path is written by scripts/webos/package.sh (patchelf), because the NDK
# linker emits DT_RUNPATH and adds host directories regardless of options.
set_target_properties(nsteamlink PROPERTIES
    BUILD_WITH_INSTALL_RPATH ON
    INSTALL_RPATH "\$ORIGIN/../lib")

# Hardware video decoding (NDL DirectMedia): the webOS video pipeline and
# renderer wrap upstream's FFmpeg pipeline / SDL renderer and replace them in
# their libraries. Fails loudly if upstream renames the files.
function(nsl_webos_replace_source target upstream replacement)
    get_target_property(sources ${target} SOURCES)
    list(FIND sources "${upstream}" index)
    if(index EQUAL -1)
        message(FATAL_ERROR "webOS port: ${upstream} is no longer a source of ${target}; update cmake/platform-webos.cmake")
    endif()
    list(REMOVE_AT sources ${index})
    list(APPEND sources "${CMAKE_SOURCE_DIR}/app/platforms/webos/${replacement}")
    set_property(TARGET ${target} PROPERTY SOURCES ${sources})
endfunction()
nsl_webos_replace_source(nsl_video_pipeline platforms/common/video_pipeline.c video_pipeline.c)
nsl_webos_replace_source(nsl_gfx platforms/desktop/gfx.c gfx.c)
# SPS low-delay fix and repeat pictures for the hardware decoder (see
# app/platforms/webos/h264_sps.h and h264_repeat.h).
target_sources(nsl_video_pipeline PRIVATE
    "${CMAKE_SOURCE_DIR}/app/platforms/webos/h264_sps.c"
    "${CMAKE_SOURCE_DIR}/app/platforms/webos/h264_repeat.c")
target_link_libraries(nsl_video_pipeline PUBLIC ${CMAKE_DL_LIBS}) # libNDL_directmedia via dlopen

# Host mouse cursor: upstream registers no cursor callbacks. cursor.c wraps
# ihslib's IHS_SessionSetInputCallbacks at link time to add them (upstream's own
# callbacks stay as they are); gfx.c draws the cursor over the video.
target_sources(nsl_gfx PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos/cursor.c")
# Magic Remote pointer as the host mouse while streaming (pointer.h): used by
# gfx.c (video placement) and by events.c/sensors.c in nsl_platform.
target_sources(nsl_gfx PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos/pointer.c")
target_include_directories(nsl_gfx PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos")
# Controller touchpad without hidraw (touchpad_evdev.h), used by events.c.
target_sources(nsl_platform PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos/touchpad_evdev.c")
# Start and the Steam button when a controller change opens the stream menu
# (pause.h), sent by media.c.
target_sources(nsl_platform PRIVATE "${CMAKE_SOURCE_DIR}/app/platforms/webos/pause.c")
target_compile_definitions(nsl_platform PRIVATE NSL_PAUSE_ON_PAD_CHANGE=1)
# Host tests of the pointer, touchpad, pause and remote/controller logic (native builds with -DNSL_PLATFORM_OVERRIDE=webos).
if(NOT CMAKE_CROSSCOMPILING)
    add_executable(webos_pointer_test
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/tests/pointer_test.c"
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/pointer.c")
    target_include_directories(webos_pointer_test PRIVATE
        "${CMAKE_SOURCE_DIR}/app/platforms/webos" "${CMAKE_SOURCE_DIR}/third_party/ihslib/include")
    target_compile_options(webos_pointer_test PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
    target_link_libraries(webos_pointer_test PRIVATE m)
    add_test(NAME webos_pointer COMMAND webos_pointer_test)
    add_executable(webos_touchpad_evdev_test
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/tests/touchpad_evdev_test.c"
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/touchpad_evdev.c")
    target_include_directories(webos_touchpad_evdev_test PRIVATE
        "${CMAKE_SOURCE_DIR}/app/platforms/webos" "${CMAKE_SOURCE_DIR}/third_party/ihslib/include")
    target_compile_options(webos_touchpad_evdev_test PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
    target_link_libraries(webos_touchpad_evdev_test PRIVATE m)
    add_test(NAME webos_touchpad_evdev COMMAND webos_touchpad_evdev_test)
    add_executable(webos_pause_test
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/tests/pause_test.c"
        "${CMAKE_SOURCE_DIR}/app/platforms/webos/pause.c")
    target_compile_options(webos_pause_test PRIVATE -Wall -Wextra)
    add_test(NAME webos_pause COMMAND webos_pause_test)
    # Includes events.c and fakes SDL, so it takes only the SDL headers.
    add_executable(webos_events_test "${CMAKE_SOURCE_DIR}/app/platforms/webos/tests/events_test.c")
    target_include_directories(webos_events_test PRIVATE
        "${CMAKE_SOURCE_DIR}/app/src" "${CMAKE_SOURCE_DIR}/app/platforms/common"
        "${CMAKE_SOURCE_DIR}/app/platforms/desktop" "${CMAKE_SOURCE_DIR}/app/platforms/webos"
        "$<TARGET_PROPERTY:nsl_platform,INCLUDE_DIRECTORIES>")
    target_compile_options(webos_events_test PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
    add_test(NAME webos_events COMMAND webos_events_test)
endif()
# INTERFACE: every executable linking nsl_gfx (which contains cursor.c) needs it.
target_link_options(nsl_gfx INTERFACE "LINKER:--wrap=IHS_SessionSetInputCallbacks")

# cmake --build <dir> --target webos-package -> <dir>/dist/<id>_<version>_arm.ipk
add_custom_target(webos-package
    COMMAND "${CMAKE_SOURCE_DIR}/scripts/webos/package.sh"
        --binary "$<TARGET_FILE:nsteamlink>"
        --build-dir "${CMAKE_BINARY_DIR}"
        --app-id "${NSL_WEBOS_APP_ID}"
        --version "${PROJECT_VERSION}"
    DEPENDS nsteamlink
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    USES_TERMINAL VERBATIM)

message(STATUS "nsteamlink webOS port: app id ${NSL_WEBOS_APP_ID}, auto 1080p ${NSL_WEBOS_AUTO_1080}")

# Switch-only settings, hidden on webOS (services/special_settings.h):
# - "Steam Guide button": no Capture button; the Steam button comes from the
#   controller's Xbox/PS button or the remote's Yellow key in a stream. Always Off.
# - "Check for updates": the updater only replaces the Switch .nro.
# - "Add to HOME Menu": Switch HOME Menu shortcut.
target_compile_definitions(nsl_ui PRIVATE NSL_GUIDE_KEY_OPTION=0 NSL_UPDATE_OPTION=0
                                          NSL_SHORTCUT_OPTION=0)
target_compile_definitions(nsl_platform PRIVATE NSL_GUIDE_KEY_OPTION=0 NSL_HELP_OPTION=1)
# New installations start with a 10 Mbps limit (upstream 6) and error correction
# (upstream off); saved settings stay.
target_compile_definitions(nsl_ui PUBLIC NSL_DEFAULT_BITRATE_KBPS=10000 NSL_DEFAULT_FEC=1)
