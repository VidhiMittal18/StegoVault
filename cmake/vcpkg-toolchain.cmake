# Keep the Phase 0 foundation buildable without a local vcpkg checkout. Once
# dependencies are introduced, vcpkg manifest mode is activated automatically
# when VCPKG_ROOT is set or a checkout is found beside the source tree.
set(_stegovault_vcpkg_root "$ENV{VCPKG_ROOT}")

if(NOT _stegovault_vcpkg_root AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../vcpkg/scripts/buildsystems/vcpkg.cmake")
    get_filename_component(_stegovault_vcpkg_root
        "${CMAKE_CURRENT_LIST_DIR}/../vcpkg" ABSOLUTE)
endif()

if(_stegovault_vcpkg_root AND
   EXISTS "${_stegovault_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
    set(VCPKG_MANIFEST_MODE ON CACHE BOOL "Use vcpkg manifest mode")
    include("${_stegovault_vcpkg_root}/scripts/buildsystems/vcpkg.cmake")
else()
    message(STATUS "vcpkg not found; configuring the dependency-free foundation target")
endif()

unset(_stegovault_vcpkg_root)
