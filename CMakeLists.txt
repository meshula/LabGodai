cmake_minimum_required(VERSION 3.21)
project(LabFire VERSION 0.1.0
    DESCRIPTION "LabFire — AnyFire ported to LabGL Metal"
    LANGUAGES CXX C)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# LabGL dependency (showcase host, graphics/backend libraries, LabFx, fonts)
# ---------------------------------------------------------------------------
option(LABMULTIVERSE_OFFLINE_DEPS
    "Skip FetchContent update checks on reconfigure (deps still fetch once)" ON)
option(LABMULTIVERSE_FROZEN_DEPS
    "Never contact the network for deps (requires build/_deps or local overrides)" OFF)
option(LABMULTIVERSE_BUILD_LABGL_EXAMPLES
    "Also build LabGL's own showcase/example executables when LabGL is built in-tree" OFF)
option(LABFIRE_USE_LOCAL_LABGL
    "Prefer LABGL_SOURCE_DIR checkout over an installed LabGL CMake package" ON)

# The OpenGL target is a debug/CPU-probe build only: macOS GL 4.1 has no
# compute stage, so it cannot run the GPU fire simulation, volume, burnables,
# embers or post chain. Metal (`labfire_demo`) is the only viable acceptance
# target, so the OpenGL build is OFF by default.
option(LABFIRE_BUILD_OPENGL
    "Build the non-gating OpenGL debug/CPU-probe target labfire_demo_opengl (OFF: GL has no compute stage)" OFF)

set(LABGL_DIR "" CACHE PATH
    "Optional directory containing LabGLConfig.cmake")
set(LABGL_SOURCE_DIR "" CACHE PATH
    "Optional LabGL checkout root")
set(LABGL_SHOWCASE_DIR "" CACHE PATH
    "Directory containing showcase_host.h / labgl_demo_trace.h (derived from LabGL when possible)")
set(LABGL_FONTS_DIR "" CACHE PATH
    "LabGL fonts source directory (derived from LabGL when possible)")

if(NOT LABGL_SOURCE_DIR AND NOT LABGL_DIR AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../LabGL/CMakeLists.txt")
    set(LABGL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../LabGL"
        CACHE PATH "LabGL checkout root" FORCE)
endif()

# Prefer the local LabGL checkout when available: LabFire links LabGL's
# labfx/labgl_assets/LabScene targets and the in-tree showcase host directly.
# Set LABGL_DIR explicitly or LABFIRE_USE_LOCAL_LABGL=OFF to use a package.
if(LABFIRE_USE_LOCAL_LABGL AND LABGL_SOURCE_DIR AND NOT LABGL_DIR)
    set(CMAKE_DISABLE_FIND_PACKAGE_LabGL TRUE)
endif()

# Resolve LabText and LabCamera in this project first: they are needed by
# LabFire directly and by LabGL's LabFx/LabScene targets, and resolving them
# here keeps their targets visible in this directory scope whether they come
# from an installed package, a local checkout, or FetchContent.
include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/labtext.cmake)
labfire_find_labtext()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/labcamera.cmake)
labfire_find_labcamera()

include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/labgl.cmake)
labmultiverse_find_labgl()

foreach(_labfire_req labgl_assets Lab::LabCamera Lab::LabText labfx::parser labfx::shaders labfx::runtime)
    if(NOT TARGET ${_labfire_req})
        message(FATAL_ERROR
            "LabFire requires LabGL target '${_labfire_req}', which the "
            "resolved LabGL dependency (${LabGL_DIR}) did not provide. Use a "
            "LabGL source checkout via LABGL_SOURCE_DIR (or the default "
            "sibling ../LabGL).")
    endif()
endforeach()

if(NOT EXISTS "${LABGL_SHOWCASE_DIR}/showcase_host.h")
    message(FATAL_ERROR
        "LabFire: missing ${LABGL_SHOWCASE_DIR}/showcase_host.h "
        "(set LABGL_SOURCE_DIR or LABGL_SHOWCASE_DIR)")
endif()
if(NOT EXISTS "${LABGL_FONTS_DIR}/CascadiaMono.ttf")
    message(FATAL_ERROR
        "LabFire: missing ${LABGL_FONTS_DIR}/CascadiaMono.ttf "
        "(set LABGL_SOURCE_DIR or LABGL_FONTS_DIR)")
endif()

# Derive the LabGL source root for headers exposed only in the build tree
# (vendor/stb_image.h etc). Installed packages still work through target usage
# requirements for the public headers.
set(_labfire_labgl_root "")
if(LABGL_SOURCE_DIR AND EXISTS "${LABGL_SOURCE_DIR}/CMakeLists.txt")
    set(_labfire_labgl_root "${LABGL_SOURCE_DIR}")
elseif(LABGL_SHOWCASE_DIR)
    get_filename_component(_labfire_labgl_root "${LABGL_SHOWCASE_DIR}/.." ABSOLUTE)
endif()

set(LABFIRE_LABGL_ASSETS_TARGET "")
if(TARGET labgl_assets)
    set(LABFIRE_LABGL_ASSETS_TARGET labgl_assets)
elseif(TARGET LabGL::labgl_assets)
    set(LABFIRE_LABGL_ASSETS_TARGET LabGL::labgl_assets)
endif()

set(LABFIRE_LABGL_METAL_TARGETS "")
if(TARGET labgl_rgfw_metal AND TARGET labgl_metal)
    set(LABFIRE_LABGL_METAL_TARGETS labgl_rgfw_metal labgl_metal)
elseif(TARGET LabGL::labgl_rgfw_metal AND TARGET LabGL::labgl_metal)
    set(LABFIRE_LABGL_METAL_TARGETS LabGL::labgl_rgfw_metal LabGL::labgl_metal)
endif()

set(LABFIRE_LABGL_GL_TARGETS "")
if(TARGET labgl_rgfw AND TARGET labgl)
    set(LABFIRE_LABGL_GL_TARGETS labgl_rgfw labgl)
elseif(TARGET LabGL::labgl_rgfw AND TARGET LabGL::labgl)
    set(LABFIRE_LABGL_GL_TARGETS LabGL::labgl_rgfw LabGL::labgl)
endif()

# ---------------------------------------------------------------------------
# Runtime assets: mirror into the build tree next to fonts/ so
# labgl_resolvePath("assets/labfire/...") resolves them from the executable's
# ancestor build root.
# ---------------------------------------------------------------------------
add_custom_target(labfire_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/labfire"
            "${CMAKE_BINARY_DIR}/assets/labfire"
    BYPRODUCTS "${CMAKE_BINARY_DIR}/assets/labfire/.mirror-stamp"
    COMMENT "Mirroring assets/labfire into the build tree")

add_custom_target(labfire_post_assets ALL
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_BINARY_DIR}/assets/labfx"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/labfx/labfire-post.labfx"
            "${CMAKE_BINARY_DIR}/assets/labfx/labfire-post.labfx"
    COMMENT "Publishing assets/labfx/labfire-post.labfx into the build tree")

# ---------------------------------------------------------------------------
# Authored MSL is embedded into a generated header at build time (no runtime
# shader file lookup). Editing a .msl file rebuilds the demo.
# ---------------------------------------------------------------------------
set(LABFIRE_MSL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/shaders)
set(LABFIRE_MSL_HEADER ${CMAKE_BINARY_DIR}/generated/labfire_sim_msl_embedded.h)
set(LABFIRE_MSL_FILES
    ${LABFIRE_MSL_DIR}/sim_common.msl
    ${LABFIRE_MSL_DIR}/gas_forward.msl
    ${LABFIRE_MSL_DIR}/gas_correct.msl
    ${LABFIRE_MSL_DIR}/mac_advect.msl
    ${LABFIRE_MSL_DIR}/mac_center.msl
    ${LABFIRE_MSL_DIR}/mac_to_faces.msl
    ${LABFIRE_MSL_DIR}/vel_advect.msl
    ${LABFIRE_MSL_DIR}/vel_sources.msl
    ${LABFIRE_MSL_DIR}/vel_curl.msl
    ${LABFIRE_MSL_DIR}/vel_confine.msl
    ${LABFIRE_MSL_DIR}/gas_sources.msl
    ${LABFIRE_MSL_DIR}/mac_divergence.msl
    ${LABFIRE_MSL_DIR}/vel_divergence.msl
    ${LABFIRE_MSL_DIR}/vel_jacobi.msl
    ${LABFIRE_MSL_DIR}/mac_project.msl
    ${LABFIRE_MSL_DIR}/vel_project.msl
    ${LABFIRE_MSL_DIR}/diag_divergence.msl
    ${LABFIRE_MSL_DIR}/light_moon.msl
    ${LABFIRE_MSL_DIR}/light_gather.msl
    ${LABFIRE_MSL_DIR}/light_diffuse.msl
    ${LABFIRE_MSL_DIR}/light_far.msl
    ${LABFIRE_MSL_DIR}/volume_common.msl
    ${LABFIRE_MSL_DIR}/sim_view_march.msl
    ${LABFIRE_MSL_DIR}/scene_forward.msl
    ${LABFIRE_MSL_DIR}/scene_present.msl
    ${LABFIRE_MSL_DIR}/volume_march.msl
    ${LABFIRE_MSL_DIR}/volume_resolve.msl
    ${LABFIRE_MSL_DIR}/volume_scene_copy.msl
    ${LABFIRE_MSL_DIR}/lens_bright.msl
    ${LABFIRE_MSL_DIR}/lens_blur.msl
    ${LABFIRE_MSL_DIR}/volume_composite.msl
    ${LABFIRE_MSL_DIR}/body_common.msl
    ${LABFIRE_MSL_DIR}/body_heat.msl
    ${LABFIRE_MSL_DIR}/body_seed.msl
    ${LABFIRE_MSL_DIR}/body_jfa.msl
    ${LABFIRE_MSL_DIR}/body_resolve.msl
    ${LABFIRE_MSL_DIR}/body_pose.msl
    ${LABFIRE_MSL_DIR}/body_step.msl
    ${LABFIRE_MSL_DIR}/body_finalize.msl
    ${LABFIRE_MSL_DIR}/body_parts.msl
    ${LABFIRE_MSL_DIR}/body_stats.msl
    ${LABFIRE_MSL_DIR}/burnable.msl
    ${LABFIRE_MSL_DIR}/lava_pool.msl
    ${LABFIRE_MSL_DIR}/burnable_drip.msl
    ${LABFIRE_MSL_DIR}/embers_step.msl
    ${LABFIRE_MSL_DIR}/embers_draw.msl
    ${LABFIRE_MSL_DIR}/dragon.msl
    ${LABFIRE_MSL_DIR}/sky.msl
    ${LABFIRE_MSL_DIR}/ground.msl
    ${LABFIRE_MSL_DIR}/ridge.msl
    ${LABFIRE_MSL_DIR}/shadow.msl
    ${LABFIRE_MSL_DIR}/shadow_point.msl
    ${LABFIRE_MSL_DIR}/embed_msl.cmake
)
add_custom_command(
    OUTPUT ${LABFIRE_MSL_HEADER}
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND} -DINPUT_DIR=${LABFIRE_MSL_DIR} -DOUTPUT=${LABFIRE_MSL_HEADER}
            -P ${LABFIRE_MSL_DIR}/embed_msl.cmake
    DEPENDS ${LABFIRE_MSL_FILES}
    COMMENT "Embedding LabFire simulation MSL shaders")
add_custom_target(labfire_sim_msl DEPENDS ${LABFIRE_MSL_HEADER})

# ---------------------------------------------------------------------------
# LabFire executable (Metal acceptance target + non-gating GL debug build)
# ---------------------------------------------------------------------------
set(LABFIRE_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/main.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/app.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/config.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/assets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/sha256.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/gpu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/noise_lut.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/scene_target.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/volume.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/post.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/burnable.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/burnable_look.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/targets.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/embers.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/scenes/dragon.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/scenes/world.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/scenes/dragon_scene.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/sim.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/sim_view.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/ui_kit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/localization.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/input.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/ui_sample.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/hud.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/ui/tunables.cpp)

set(LABFIRE_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire
    ${LABGL_SHOWCASE_DIR}
    ${CMAKE_BINARY_DIR}/generated)
if(_labfire_labgl_root)
    foreach(_inc include support vendor vendor/RGFW)
        if(EXISTS "${_labfire_labgl_root}/${_inc}")
            list(APPEND LABFIRE_INCLUDE_DIRS "${_labfire_labgl_root}/${_inc}")
        endif()
    endforeach()
endif()

set(LABFIRE_LINK_LIBS
    ${LABFIRE_LABGL_ASSETS_TARGET}
    Lab::LabCamera
    labfx::parser
    labfx::shaders
    labfx::runtime)

if(APPLE AND LABFIRE_LABGL_METAL_TARGETS)
    add_executable(labfire_demo ${LABFIRE_SOURCES})
    target_include_directories(labfire_demo PRIVATE ${LABFIRE_INCLUDE_DIRS})
    target_compile_definitions(labfire_demo PRIVATE LABGL_BACKEND_METAL)
    target_link_libraries(labfire_demo PRIVATE
        ${LABFIRE_LABGL_METAL_TARGETS} ${LABFIRE_LINK_LIBS})
    set_target_properties(labfire_demo PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/labgodai")
    add_dependencies(labfire_demo
        labfire_sim_msl labfire_assets labfire_post_assets)
    if(TARGET labfx_assets)
        add_dependencies(labfire_demo labfx_assets)
    endif()

    add_custom_target(labfire_smoke
        COMMAND ${CMAKE_COMMAND} -E env
                LABFIRE_DIR=${CMAKE_SOURCE_DIR}
                LABGL_DIR=${_labfire_labgl_root}
                BUILD_DIR=${CMAKE_BINARY_DIR}
                ${CMAKE_CURRENT_SOURCE_DIR}/labgodai/labfire/smoke.sh
        DEPENDS labfire_demo
        USES_TERMINAL
        COMMENT "Running LabFire smoke checks")
endif()

if(LABFIRE_BUILD_OPENGL AND LABFIRE_LABGL_GL_TARGETS)
    add_executable(labfire_demo_opengl ${LABFIRE_SOURCES})
    target_include_directories(labfire_demo_opengl PRIVATE ${LABFIRE_INCLUDE_DIRS})
    target_link_libraries(labfire_demo_opengl PRIVATE
        ${LABFIRE_LABGL_GL_TARGETS} ${LABFIRE_LINK_LIBS})
    set_target_properties(labfire_demo_opengl PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/labgodai")
    add_dependencies(labfire_demo_opengl
        labfire_sim_msl labfire_assets labfire_post_assets)
    if(TARGET labfx_assets)
        add_dependencies(labfire_demo_opengl labfx_assets)
    endif()
endif()
