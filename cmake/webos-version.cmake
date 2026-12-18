# Included by CMake right after the top-level project() command
# (CMAKE_PROJECT_nsteamlink_INCLUDE, set by scripts/webos/build.sh): lets a
# release build take its version from the tag without editing CMakeLists.txt.
# Empty NSL_WEBOS_VERSION keeps the version of project().
set(NSL_WEBOS_VERSION "" CACHE STRING "Version of the webOS build (x.y.z); empty: version of project()")
if(NSL_WEBOS_VERSION)
    if(NOT NSL_WEBOS_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "NSL_WEBOS_VERSION must be x.y.z, got \"${NSL_WEBOS_VERSION}\"")
    endif()
    set(PROJECT_VERSION "${NSL_WEBOS_VERSION}")
endif()
