#pragma once

// Backend macros must be visible before RGFW.h / showcase_host.h are included.
// The project CMakeLists defines LABGL_BACKEND_METAL for the Metal target
// (labfire_demo); the optional labfire_demo_opengl target builds against
// OpenGL (OFF by default, not acceptance-gated; compute unavailable on
// macOS GL 4.1).

#define RGFWDEF
#if defined(LABGL_BACKEND_METAL) || defined(LABGL_BACKEND_VULKAN)
#  define RGFW_NO_GL_HEADER
#else
#  define RGFW_OPENGL
#  define RGFW_NO_GL_HEADER
#endif
