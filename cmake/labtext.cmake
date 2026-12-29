# LabText — find, use a local checkout, or fetch the LabText library.
#
# Resolution order:
#   1. find_package(LabText) (installed package or LABTEXT_DIR hint)
#   2. LABTEXT_SOURCE_DIR=/path/to/LabText explicit local checkout
#   3. FetchContent from codeberg (dev branch)
#
# After the first successful fetch, FETCHCONTENT_UPDATES_DISCONNECTED_LABTEXT
# skips the git update check on later configures so reconfiguring offline does
# not trip a network round-trip. Mirrors LabGL's dependency helper.

include(FetchContent)
set(FETCHCONTENT_UPDATES_DISCONNECTED_LABTEXT ON)

set(LABTEXT_DIR "" CACHE PATH
    "Optional directory containing LabTextConfig.cmake")
set(LABTEXT_SOURCE_DIR "" CACHE PATH
    "Optional LabText checkout root used before fetching")

function(labfire_find_labtext)
    if(NOT TARGET Lab::LabText)
        if(LABTEXT_DIR)
            find_package(LabText CONFIG QUIET PATHS "${LABTEXT_DIR}" NO_DEFAULT_PATH)
        else()
            find_package(LabText QUIET)
        endif()
    endif()

    if(NOT TARGET Lab::LabText)
        if(NOT TARGET LabText)
            if(LABTEXT_SOURCE_DIR AND EXISTS "${LABTEXT_SOURCE_DIR}/CMakeLists.txt")
                message(STATUS "LabText: using local source ${LABTEXT_SOURCE_DIR}")
                add_subdirectory("${LABTEXT_SOURCE_DIR}"
                    "${CMAKE_BINARY_DIR}/_deps/labtext-build"
                    EXCLUDE_FROM_ALL)
            else()
                if(FETCHCONTENT_FULLY_DISCONNECTED AND
                   NOT EXISTS "${FETCHCONTENT_BASE_DIR}/labtext-src/CMakeLists.txt")
                    message(FATAL_ERROR
                        "LabFire: LabText package not found and FetchContent is "
                        "disabled. Set LABTEXT_DIR or LABTEXT_SOURCE_DIR, or "
                        "populate ${FETCHCONTENT_BASE_DIR}/labtext-src first.")
                endif()
                FetchContent_Declare(LabText
                    GIT_REPOSITORY https://codeberg.org/meshula/LabText.git
                    GIT_TAG        dev
                    GIT_SHALLOW    TRUE)
                FetchContent_MakeAvailable(LabText)
            endif()
        endif()
        if(NOT TARGET Lab::LabText)
            add_library(Lab::LabText ALIAS LabText)
        endif()
    endif()

    if(NOT TARGET Lab::LabText)
        message(FATAL_ERROR
            "LabFire: LabText dependency did not provide Lab::LabText")
    endif()
endfunction()
