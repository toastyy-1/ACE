#pragma once

// OpenGL's own header. Most GL work goes through rlgl, this is for the few calls it
// doesn't wrap. Files that include it can't include raylib.h: on Windows this pulls
// in windows.h, which clashes with it.

#if defined(_WIN32)
#  define WIN32_LEAN_AND_MEAN
#  define NOMINMAX
#  include <windows.h>
#  include <GL/gl.h>
#elif defined(__APPLE__)
#  define GL_SILENCE_DEPRECATION
#  include <OpenGL/gl3.h>
#else
#  define GL_GLEXT_PROTOTYPES
#  include <GL/gl.h>
#  include <GL/glext.h>
#endif
#ifndef GL_DEPTH_CLAMP
#  define GL_DEPTH_CLAMP 0x864F
#endif
#ifndef GL_RENDERBUFFER
#  define GL_RENDERBUFFER 0x8D41
#endif
#ifndef GL_DRAW_FRAMEBUFFER_BINDING
#  define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#endif
#ifndef GL_R11F_G11F_B10F
#  define GL_R11F_G11F_B10F 0x8C3A
#endif
#ifndef GL_DEPTH_COMPONENT24
#  define GL_DEPTH_COMPONENT24 0x81A6
#endif
