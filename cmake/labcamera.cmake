# LabCamera — find, use a local checkout, or fetch the LabCamera library.
#
# Resolution order:
#   1. find_package(LabCamera) (installed package or LABCAMERA_DIR hint)
#   2. LABCAMERA_SOURCE_DIR=/path/to/LabCamera explicit local checkout
#   3. FetchContent from codeberg (dev branch)
#
# The fetched/local source is built via LabCamera's own CMakeLists, which
# compiles LabCamera.cpp + LabCameraInteraction.cpp + LabCameraHitTest.cpp.
# After the first successful fetch, FETCHCONTENT_UPDATES_DISCONNECTED_LABCAMERA
# skips the git update check on later configures so reconfiguring offline does
# not trip a network round-trip. Mirrors LabGL's dependency helper.

include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED_LABCAMERA ON)

set(LABCAMERA_DIR "" CACHE PATH
    "Optional directory containing LabCameraConfig.cmake")
set(LABCAMERA_SOURCE_DIR "" CACHE PATH
    "Optional LabCamera checkout root used before fetching")

function(labfire_find_labcamera)
    if(NOT TARGET Lab::LabCamera)
        if(LABCAMERA_DIR)
            find_package(LabCamera CONFIG QUIET PATHS "${LABCAMERA_DIR}" NO_DEFAULT_PATH)
        else()
            find_package(LabCamera QUIET)
        endif()
    endif()

    if(NOT TARGET Lab::LabCamera)
        if(NOT TARGET LabCamera)
            if(LABCAMERA_SOURCE_DIR AND EXISTS "${LABCAMERA_SOURCE_DIR}/CMakeLists.txt")
                message(STATUS "LabCamera: using local source ${LABCAMERA_SOURCE_DIR}")
                add_subdirectory("${LABCAMERA_SOURCE_DIR}"
                    "${CMAKE_BINARY_DIR}/_deps/labcamera-build"
                    EXCLUDE_FROM_ALL)
            else()
                if(FETCHCONTENT_FULLY_DISCONNECTED AND
                   NOT EXISTS "${FETCHCONTENT_BASE_DIR}/labcamera-src/CMakeLists.txt")
                    message(FATAL_ERROR
                        "LabFire: LabCamera package not found and FetchContent is "
                        "disabled. Set LABCAMERA_DIR or LABCAMERA_SOURCE_DIR, or "
                        "populate ${FETCHCONTENT_BASE_DIR}/labcamera-src first.")
                endif()
                FetchContent_Declare(LabCamera
                    GIT_REPOSITORY https://codeberg.org/meshula/LabCamera.git
                    GIT_TAG        dev
                    GIT_SHALLOW    TRUE)
                FetchContent_MakeAvailable(LabCamera)
            endif()
        endif()
        if(NOT TARGET Lab::LabCamera)
            add_library(Lab::LabCamera ALIAS LabCamera)
        endif()
    endif()

    if(NOT TARGET Lab::LabCamera)
        message(FATAL_ERROR
            "LabFire: LabCamera dependency did not provide Lab::LabCamera")
    endif()
endfunction()
