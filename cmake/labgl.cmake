# LabGL — host/graphics dependency
# Resolution order:
#   1. find_package(LabGL CONFIG QUIET) (LABGL_DIR optional explicit package hint)
#   2. LABGL_SOURCE_DIR=/path/to/LabGL explicit local checkout
#   3. FetchContent from codeberg, pinned to a known revision
#
# LABGL_SHOWCASE_DIR and LABGL_FONTS_DIR keep explicit overrides. When unset,
# they are derived from the known LabGL source tree (the local/fetched source
# root, or the parent of a build-tree LabGL_DIR such as LabGL/build-opt).
#
# After the first successful fetch, FETCHCONTENT_UPDATES_DISCONNECTED_LABGL
# skips the upstream-currency check on subsequent configures so reconfiguring
# offline does not trip a network round-trip.

include(FetchContent)
if(LABMULTIVERSE_OFFLINE_DEPS)
    set(FETCHCONTENT_UPDATES_DISCONNECTED_LABGL ON)
endif()

function(labmultiverse_find_labgl)
    set(_labmv_labgl_source_root "")

    # 1. Installed / build-tree CMake package.
    if(NOT (TARGET LabGL::labgl AND TARGET LabGL::labgl_rgfw))
        if(LABGL_DIR)
            find_package(LabGL CONFIG QUIET
                PATHS "${LABGL_DIR}" NO_DEFAULT_PATH)
        else()
            find_package(LabGL CONFIG QUIET)
        endif()
    endif()

    if(TARGET LabGL::labgl AND TARGET LabGL::labgl_rgfw)
        message(STATUS "LabGL: using CMake package")
        if(LABGL_SOURCE_DIR AND EXISTS "${LABGL_SOURCE_DIR}/CMakeLists.txt")
            set(_labmv_labgl_source_root "${LABGL_SOURCE_DIR}")
        endif()
    else()
        # 2. Explicit local checkout.
        if(LABGL_SOURCE_DIR)
            if(NOT EXISTS "${LABGL_SOURCE_DIR}/CMakeLists.txt")
                message(FATAL_ERROR
                    "labmultiverse_find_labgl: LABGL_SOURCE_DIR="
                    "'${LABGL_SOURCE_DIR}' does not contain CMakeLists.txt")
            endif()
            message(STATUS "LabGL: using local source ${LABGL_SOURCE_DIR}")
            set(_labmv_labgl_source_root "${LABGL_SOURCE_DIR}")
            # Subproject build: this host only needs the GL/Metal libraries,
            # not LabGL's own tests, demos, Vulkan backend, or optional avatar.
            set(LABGL_BUILD_TESTS OFF)
            set(LABGL_ENABLE_IMGUI OFF)
            set(LABGL_BUILD_VULKAN OFF)
            set(LABGL_FETCH_LABAVATAR OFF)
            set(_labmv_labgl_exclude_args "")
            if(NOT LABMULTIVERSE_BUILD_LABGL_EXAMPLES)
                set(_labmv_labgl_exclude_args EXCLUDE_FROM_ALL)
            endif()
            add_subdirectory("${_labmv_labgl_source_root}"
                "${CMAKE_BINARY_DIR}/_deps/labgl-build"
                ${_labmv_labgl_exclude_args})
        else()
            # 3. Pinned FetchContent fallback.
            if(FETCHCONTENT_FULLY_DISCONNECTED AND
               NOT EXISTS "${FETCHCONTENT_BASE_DIR}/labgl-src/CMakeLists.txt")
                message(FATAL_ERROR
                    "labmultiverse_find_labgl: LabGL package not found and "
                    "FetchContent is disabled (LABMULTIVERSE_FROZEN_DEPS=ON). "
                    "Set -DLABGL_DIR=/path/to/cmake/LabGL, "
                    "-DLABGL_SOURCE_DIR=/path/to/LabGL, or populate"
                    "${FETCHCONTENT_BASE_DIR}/labgl-src first.")
            endif()
            message(STATUS
                "LabGL: package not found; fetching from codeberg via FetchContent")
            set(LABGL_BUILD_TESTS OFF)
            set(LABGL_ENABLE_IMGUI OFF)
            set(LABGL_BUILD_VULKAN OFF)
            set(LABGL_FETCH_LABAVATAR OFF)
            if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.28)
                set(_labmv_labgl_exclude_args "")
                if(NOT LABMULTIVERSE_BUILD_LABGL_EXAMPLES)
                    set(_labmv_labgl_exclude_args EXCLUDE_FROM_ALL)
                endif()
                FetchContent_Declare(labgl
                    GIT_REPOSITORY https://codeberg.org/meshula/LabGL.git
                    GIT_TAG        021781c3d88f51ec08cc3902b6e2b3096e565c55
                    GIT_SHALLOW    TRUE
                    ${_labmv_labgl_exclude_args})
                FetchContent_MakeAvailable(labgl)
            else()
                # EXCLUDE_FROM_ALL for FetchContent_Declare requires CMake 3.28;
                # on older CMake populate first and add the subdirectory directly.
                FetchContent_Declare(labgl
                    GIT_REPOSITORY https://codeberg.org/meshula/LabGL.git
                    GIT_TAG        021781c3d88f51ec08cc3902b6e2b3096e565c55
                    GIT_SHALLOW    TRUE)
                FetchContent_Populate(labgl)
                set(_labmv_labgl_exclude_args "")
                if(NOT LABMULTIVERSE_BUILD_LABGL_EXAMPLES)
                    set(_labmv_labgl_exclude_args EXCLUDE_FROM_ALL)
                endif()
                add_subdirectory("${labgl_SOURCE_DIR}" "${labgl_BINARY_DIR}"
                    ${_labmv_labgl_exclude_args})
            endif()
            set(_labmv_labgl_source_root "${labgl_SOURCE_DIR}")
        endif()
    endif()

    if(NOT (TARGET LabGL::labgl AND TARGET LabGL::labgl_rgfw))
        message(FATAL_ERROR
            "labmultiverse_find_labgl: LabGL dependency did not provide "
            "LabGL::labgl and LabGL::labgl_rgfw")
    endif()

    # Derive showcase host / fonts directories when they were not overridden.
    if(_labmv_labgl_source_root STREQUAL "")
        set(_labmv_labgl_config_dir "")
        if(LABGL_DIR)
            set(_labmv_labgl_config_dir "${LABGL_DIR}")
        elseif(LabGL_DIR)
            set(_labmv_labgl_config_dir "${LabGL_DIR}")
        endif()
        if(_labmv_labgl_config_dir AND
           EXISTS "${_labmv_labgl_config_dir}/../showcase/showcase_host.h")
            get_filename_component(_labmv_labgl_source_root
                "${_labmv_labgl_config_dir}/.." ABSOLUTE)
        endif()
    endif()

    if(_labmv_labgl_source_root AND
       EXISTS "${_labmv_labgl_source_root}/showcase/showcase_host.h" AND
       EXISTS "${_labmv_labgl_source_root}/showcase/labgl_demo_trace.h")
        if(LABGL_SHOWCASE_DIR STREQUAL "")
            set(LABGL_SHOWCASE_DIR
                "${_labmv_labgl_source_root}/showcase"
                CACHE PATH "Directory containing showcase_host.h / labgl_demo_trace.h" FORCE)
        endif()
        if(LABGL_FONTS_DIR STREQUAL "" AND
           EXISTS "${_labmv_labgl_source_root}/fonts")
            set(LABGL_FONTS_DIR
                "${_labmv_labgl_source_root}/fonts"
                CACHE PATH "LabGL fonts source directory" FORCE)
        endif()
    endif()

    if(LABGL_SHOWCASE_DIR STREQUAL "" OR LABGL_FONTS_DIR STREQUAL "")
        message(FATAL_ERROR
            "labmultiverse_find_labgl: LabGL targets were found but the "
            "showcase host/fonts directories could not be derived. Set "
            "-DLABGL_SHOWCASE_DIR=/path/to/LabGL/showcase and "
            "-DLABGL_FONTS_DIR=/path/to/LabGL/fonts explicitly.")
    endif()
endfunction()
