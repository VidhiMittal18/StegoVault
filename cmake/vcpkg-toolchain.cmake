# Keep the Phase 0 foundation buildable without a local vcpkg checkout. Once
# dependencies are introduced, vcpkg manifest mode is activated automatically
# when VCPKG_ROOT is set or a checkout is found beside the source tree.
set(_stegovault_vcpkg_root "$ENV{VCPKG_ROOT}")
get_filename_component(_stegovault_project_root
    "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)

# CMake re-evaluates the toolchain for compiler capability checks in temporary
# try_compile projects. Those scratch trees do not contain the root manifest;
# the parent configure has already established the toolchain and package paths.
if(NOT CMAKE_SOURCE_DIR STREQUAL _stegovault_project_root)
    return()
endif()

if(NOT _stegovault_vcpkg_root AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/scripts/buildsystems/vcpkg.cmake")
    get_filename_component(_stegovault_vcpkg_root
        "${CMAKE_CURRENT_LIST_DIR}/../vcpkg" ABSOLUTE)
endif()

if(STEGOVAULT_USE_SYSTEM_DEPENDENCIES OR
   "$ENV{STEGOVAULT_USE_SYSTEM_DEPENDENCIES}" STREQUAL "1")
    message(STATUS "Using system-provided dependencies as requested")
elseif(_stegovault_vcpkg_root AND
   EXISTS "${_stegovault_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
    if(CMAKE_HOST_WIN32 AND NOT DEFINED VCPKG_TARGET_TRIPLET)
        set(VCPKG_TARGET_TRIPLET "x64-mingw-dynamic" CACHE STRING
            "Use the MinGW triplet for the GCC/Clang Windows configuration")
    endif()
    if(CMAKE_HOST_WIN32 AND NOT DEFINED VCPKG_HOST_TRIPLET)
        set(VCPKG_HOST_TRIPLET "x64-mingw-dynamic" CACHE STRING
            "Build vcpkg host tools with the MinGW toolchain")
    endif()
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "Use vcpkg manifest mode")
    include("${_stegovault_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
else()
    message(FATAL_ERROR
        "vcpkg is required for application dependencies. Install vcpkg and set VCPKG_ROOT, "
        "or set STEGOVAULT_USE_SYSTEM_DEPENDENCIES=1 to use system package configs.")
endif()

unset(_stegovault_vcpkg_root)
unset(_stegovault_project_root)
