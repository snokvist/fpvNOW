// SPDX-License-Identifier: GPL-2.0-only
// An OpenGL ES 3 context with no window (Mesa's surfaceless platform), for the tools and tests of what is done there.
#pragma once
#include <EGL/egl.h>
#include <EGL/eglext.h>

namespace fpv {

inline bool headless_gl() {
  const EGLDisplay d = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
  if (d == EGL_NO_DISPLAY || !eglInitialize(d, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API))
    return false;
  const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, 0, EGL_NONE}, attr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(d, want, &cfg, 1, &n) || n < 1)
    return false;
  const EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, attr);
  return c != EGL_NO_CONTEXT && eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c);
}

} // namespace fpv
