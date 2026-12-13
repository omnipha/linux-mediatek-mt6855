#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Thin glibc-side EGL/GLES2 trampoline loading PowerVR DDK 1.15 with RTLD_DEEPBIND
 * so native Debian arm64 tools (e.g. eglinfo) can query PowerVR directly.
 */
static void *g_h_egl = NULL;
static void *g_h_gles = NULL;

static void ensure_egl_loaded(void) {
    if (g_h_egl) return;
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s/egl/libEGL_mtk.so", root);
    snprintf(p2, sizeof(p2), "%s/egl/libGLESv2_mtk.so", root);
    g_h_egl = dlopen(p1, RTLD_NOW | RTLD_DEEPBIND);
    g_h_gles = dlopen(p2, RTLD_NOW | RTLD_DEEPBIND);
}

#define FWD_EGL(ret, name, proto, args) \
    ret name proto { \
        ensure_egl_loaded(); \
        static ret (*fn) proto = NULL; \
        if (!fn && g_h_egl) fn = dlsym(g_h_egl, #name); \
        return fn ? fn args : (ret)0; \
    }

#define FWD_EGL_VOID(name, proto, args) \
    void name proto { \
        ensure_egl_loaded(); \
        static void (*fn) proto = NULL; \
        if (!fn && g_h_egl) fn = dlsym(g_h_egl, #name); \
        if (fn) fn args; \
    }

typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef void *EGLNativeDisplayType;
typedef void *EGLNativeWindowType;
typedef void *EGLNativePixmapType;
typedef void *EGLClientBuffer;
typedef void *EGLImage;
typedef void *EGLSync;
typedef intptr_t EGLAttrib;
typedef uint64_t EGLTime;
typedef void (*__eglMustCastToProperFunctionPointerType)(void);

FWD_EGL(EGLint, eglGetError, (void), ())
FWD_EGL(EGLDisplay, eglGetDisplay, (EGLNativeDisplayType d), (d))
FWD_EGL(EGLBoolean, eglInitialize, (EGLDisplay d, EGLint *maj, EGLint *min), (d, maj, min))
FWD_EGL(EGLBoolean, eglTerminate, (EGLDisplay d), (d))
FWD_EGL(const char *, eglQueryString, (EGLDisplay d, EGLint n), (d, n))
FWD_EGL(EGLBoolean, eglGetConfigs, (EGLDisplay d, EGLConfig *c, EGLint sz, EGLint *n), (d, c, sz, n))
FWD_EGL(EGLBoolean, eglChooseConfig, (EGLDisplay d, const EGLint *a, EGLConfig *c, EGLint sz, EGLint *n), (d, a, c, sz, n))
FWD_EGL(EGLBoolean, eglGetConfigAttrib, (EGLDisplay d, EGLConfig c, EGLint a, EGLint *v), (d, c, a, v))
FWD_EGL(EGLSurface, eglCreateWindowSurface, (EGLDisplay d, EGLConfig c, EGLNativeWindowType w, const EGLint *a), (d, c, w, a))
FWD_EGL(EGLSurface, eglCreatePbufferSurface, (EGLDisplay d, EGLConfig c, const EGLint *a), (d, c, a))
FWD_EGL(EGLSurface, eglCreatePixmapSurface, (EGLDisplay d, EGLConfig c, EGLNativePixmapType p, const EGLint *a), (d, c, p, a))
FWD_EGL(EGLBoolean, eglDestroySurface, (EGLDisplay d, EGLSurface s), (d, s))
FWD_EGL(EGLBoolean, eglQuerySurface, (EGLDisplay d, EGLSurface s, EGLint a, EGLint *v), (d, s, a, v))
FWD_EGL(EGLBoolean, eglBindAPI, (EGLenum api), (api))
FWD_EGL(EGLenum, eglQueryAPI, (void), ())
FWD_EGL(EGLBoolean, eglWaitClient, (void), ())
FWD_EGL(EGLBoolean, eglReleaseThread, (void), ())
FWD_EGL(EGLSurface, eglCreatePbufferFromClientBuffer, (EGLDisplay d, EGLenum t, EGLClientBuffer b, EGLConfig c, const EGLint *a), (d, t, b, c, a))
FWD_EGL(EGLBoolean, eglSurfaceAttrib, (EGLDisplay d, EGLSurface s, EGLint a, EGLint v), (d, s, a, v))
FWD_EGL(EGLBoolean, eglBindTexImage, (EGLDisplay d, EGLSurface s, EGLint b), (d, s, b))
FWD_EGL(EGLBoolean, eglReleaseTexImage, (EGLDisplay d, EGLSurface s, EGLint b), (d, s, b))
FWD_EGL(EGLBoolean, eglSwapInterval, (EGLDisplay d, EGLint i), (d, i))
FWD_EGL(EGLContext, eglCreateContext, (EGLDisplay d, EGLConfig c, EGLContext s, const EGLint *a), (d, c, s, a))
FWD_EGL(EGLBoolean, eglDestroyContext, (EGLDisplay d, EGLContext c), (d, c))
FWD_EGL(EGLBoolean, eglMakeCurrent, (EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c), (d, dr, rd, c))
FWD_EGL(EGLContext, eglGetCurrentContext, (void), ())
FWD_EGL(EGLSurface, eglGetCurrentSurface, (EGLint r), (r))
FWD_EGL(EGLDisplay, eglGetCurrentDisplay, (void), ())
FWD_EGL(EGLBoolean, eglQueryContext, (EGLDisplay d, EGLContext c, EGLint a, EGLint *v), (d, c, a, v))
FWD_EGL(EGLBoolean, eglWaitGL, (void), ())
FWD_EGL(EGLBoolean, eglWaitNative, (EGLint e), (e))
FWD_EGL(EGLBoolean, eglSwapBuffers, (EGLDisplay d, EGLSurface s), (d, s))
FWD_EGL(EGLBoolean, eglCopyBuffers, (EGLDisplay d, EGLSurface s, EGLNativePixmapType t), (d, s, t))
FWD_EGL(EGLSync, eglCreateSync, (EGLDisplay d, EGLenum t, const EGLAttrib *a), (d, t, a))
FWD_EGL(EGLBoolean, eglDestroySync, (EGLDisplay d, EGLSync s), (d, s))
FWD_EGL(EGLint, eglClientWaitSync, (EGLDisplay d, EGLSync s, EGLint f, EGLTime t), (d, s, f, t))
FWD_EGL(EGLBoolean, eglGetSyncAttrib, (EGLDisplay d, EGLSync s, EGLint a, EGLAttrib *v), (d, s, a, v))
FWD_EGL(EGLImage, eglCreateImage, (EGLDisplay d, EGLContext c, EGLenum t, EGLClientBuffer b, const EGLAttrib *a), (d, c, t, b, a))
FWD_EGL(EGLBoolean, eglDestroyImage, (EGLDisplay d, EGLImage i), (d, i))
FWD_EGL(EGLDisplay, eglGetPlatformDisplay, (EGLenum p, void *n, const EGLAttrib *a), (p, n, a))
FWD_EGL(EGLSurface, eglCreatePlatformWindowSurface, (EGLDisplay d, EGLConfig c, void *n, const EGLAttrib *a), (d, c, n, a))
FWD_EGL(EGLSurface, eglCreatePlatformPixmapSurface, (EGLDisplay d, EGLConfig c, void *n, const EGLAttrib *a), (d, c, n, a))
FWD_EGL(EGLBoolean, eglWaitSync, (EGLDisplay d, EGLSync s, EGLint f), (d, s, f))

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *procname) {
    ensure_egl_loaded();
    if (!procname) return NULL;
    static __eglMustCastToProperFunctionPointerType (*fn)(const char *) = NULL;
    if (!fn && g_h_egl) fn = dlsym(g_h_egl, "eglGetProcAddress");
    __eglMustCastToProperFunctionPointerType p = fn ? fn(procname) : NULL;
    if (!p && g_h_gles)
        p = (__eglMustCastToProperFunctionPointerType)dlsym(g_h_gles, procname);
    return p;
}
