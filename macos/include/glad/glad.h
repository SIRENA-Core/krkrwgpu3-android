// Minimal glad compatibility shim for macOS OpenGL 3.3 core. The macOS host
// renders through wgpu Metal; the legacy GL backend still compiles and links
// against the system OpenGL framework.
#pragma once
#ifndef GL_SILENCE_DEPRECATION
#define GL_SILENCE_DEPRECATION 1
#endif
#include <OpenGL/gl3.h>
#ifndef GLADloadproc
typedef void* (*GLADloadproc)(const char* name);
#endif
static inline int gladLoadGLLoader(GLADloadproc load)
{
    (void)load;
    return 1;
}
