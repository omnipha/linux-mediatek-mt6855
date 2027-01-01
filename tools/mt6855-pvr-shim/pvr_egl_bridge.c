#define _GNU_SOURCE
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/dma-heap.h>
#include <poll.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

/*
 * glibc-side libEGL.so.1 bridge + Wayland WSI adapter for PowerVR DDK 1.15
 * (MT6855 / IMG BXM-8-256).
 *
 * - Loads /opt/pvr-ddk-1.15/egl/libEGL_mtk.so & libGLESv2_mtk.so with
 *   RTLD_NOW | RTLD_DEEPBIND so stock Android blobs bind to our Bionic shim
 *   while native Debian arm64 Wayland/EGL apps (e.g. glmark2-es2-wayland,
 *   eglinfo) run unmodified in glibc.
 * - Implements EGL_KHR_platform_wayland / EGL_EXT_platform_wayland on top of
 *   libwayland-client.so.0 + libwayland-egl.so.1 (struct wl_egl_window v3):
 *     * Probes compositor globals on a private wl_event_queue for
 *       zwp_linux_dmabuf_v1 and wl_shm.
 *     * Renders hardware GLES 2.0/3.2 frames on the BXM-8-256 GPU into a
 *       dynamically resized backing Pbuffer and presents triple-buffered
 *       zero-swizzle WL_SHM_FORMAT_XBGR8888 / ABGR8888 frames directly to
 *       keel (wlroots pixman compositor, which exposes wl_shm without
 *       zwp_linux_dmabuf_v1).
 */

/* ---- Minimal EGL & GLES types/constants (zero external dev header deps) ---- */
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

#define EGL_FALSE               0
#define EGL_TRUE                1
#define EGL_DEFAULT_DISPLAY     ((EGLNativeDisplayType)0)
#define EGL_NO_DISPLAY          ((EGLDisplay)0)
#define EGL_NO_CONTEXT          ((EGLContext)0)
#define EGL_NO_SURFACE          ((EGLSurface)0)
#define EGL_NONE                0x3038
#define EGL_SURFACE_TYPE        0x3033
#define EGL_PBUFFER_BIT         0x0001
#define EGL_WINDOW_BIT          0x0004
#define EGL_EXTENSIONS          0x3055
#define EGL_HEIGHT              0x3056
#define EGL_WIDTH               0x3057
#define EGL_DRAW                0x3059
#define EGL_READ                0x305A
#define EGL_ALPHA_SIZE          0x3021
#define EGL_PLATFORM_DEVICE_EXT 0x313F
#define EGL_PLATFORM_GBM_KHR    0x31D7
#define EGL_PLATFORM_WAYLAND_KHR 0x31D8
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_DEVICE_EXT          0x322C
#define EGL_NO_DEVICE_EXT       ((void *)0)
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#define EGL_NO_IMAGE_KHR        ((EGLImage)0)
#define EGL_LINUX_DMA_BUF_EXT   0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444

#define GL_SCISSOR_TEST                 0x0C11
#define GL_PACK_ALIGNMENT               0x0D05
#define GL_NEAREST                      0x2600
#define GL_COLOR_BUFFER_BIT             0x4000
#define GL_FRAMEBUFFER                  0x8D40
#define GL_RENDERBUFFER                 0x8D41
#define GL_COLOR_ATTACHMENT0            0x8CE0
#define GL_FRAMEBUFFER_COMPLETE         0x8CD5
#define GL_DRAW_FRAMEBUFFER_BINDING     0x8CA6
#define GL_READ_FRAMEBUFFER             0x8CA8
#define GL_DRAW_FRAMEBUFFER             0x8CA9
#define GL_READ_FRAMEBUFFER_BINDING     0x8CAA
#define GL_PIXEL_PACK_BUFFER            0x88EB
#define GL_PIXEL_PACK_BUFFER_BINDING    0x88ED
#define GL_RGBA                         0x1908
#define GL_UNSIGNED_BYTE                0x1401

/* ---- Minimal Wayland client ABI (loaded dynamically via dlopen) ---- */
struct wl_interface;

struct wl_message {
    const char *name;
    const char *signature;
    const struct wl_interface **types;
};

struct wl_interface {
    const char *name;
    int version;
    int method_count;
    const struct wl_message *methods;
    int event_count;
    const struct wl_message *events;
};

/* ABI-frozen libwayland-egl v3 struct (verified 64 bytes on Debian arm64) */
struct wl_egl_window {
    const intptr_t version;
    int width;
    int height;
    int dx;
    int dy;
    int attached_width;
    int attached_height;
    void *driver_private;
    void (*resize_callback)(struct wl_egl_window *, void *);
    void (*destroy_window_callback)(void *);
    void *surface;
};

#define WL_MARSHAL_FLAG_DESTROY         1U
#define WL_DISPLAY_GET_REGISTRY         1U
#define WL_REGISTRY_BIND                0U
#define WL_SHM_CREATE_POOL              0U
#define WL_SHM_POOL_CREATE_BUFFER       0U
#define WL_SHM_POOL_DESTROY             1U
#define WL_BUFFER_DESTROY               0U
#define WL_SURFACE_ATTACH               1U
#define WL_SURFACE_DAMAGE               2U
#define WL_SURFACE_FRAME                3U
#define WL_SURFACE_COMMIT               6U
#define WL_SURFACE_DAMAGE_BUFFER        9U

#define WL_SHM_FORMAT_ABGR8888          0x34324241U /* 'AB24': R,G,B,A in mem */
#define WL_SHM_FORMAT_XBGR8888          0x34324258U /* 'XB24': R,G,B,X in mem */
#define DRM_FORMAT_ARGB8888             0x34325241U /* 'AR24' */
#define DRM_FORMAT_XRGB8888             0x34325258U /* 'XR24' */
#define DRM_FORMAT_ABGR8888             0x34324241U /* 'AB24' */
#define DRM_FORMAT_XBGR8888             0x34324258U /* 'XB24' */

/* zwp_linux_dmabuf_v1 / zwp_linux_buffer_params_v1 wire protocol (v1..v3) */
#define ZWP_LINUX_DMABUF_V1_DESTROY             0U
#define ZWP_LINUX_DMABUF_V1_CREATE_PARAMS       1U
#define ZWP_LINUX_BUFFER_PARAMS_V1_DESTROY      0U
#define ZWP_LINUX_BUFFER_PARAMS_V1_ADD          1U
#define ZWP_LINUX_BUFFER_PARAMS_V1_CREATE       2U
#define ZWP_LINUX_BUFFER_PARAMS_V1_CREATE_IMMED 3U

struct zwp_linux_dmabuf_v1_listener {
    void (*format)(void *data, void *dmabuf, uint32_t format);
    void (*modifier)(void *data, void *dmabuf, uint32_t format,
                     uint32_t modifier_hi, uint32_t modifier_lo);
};

static const struct wl_interface g_zwp_buffer_params_iface;
static const struct wl_interface *g_dmabuf_create_params_types[] = {
    &g_zwp_buffer_params_iface,
};
static const struct wl_interface *g_dmabuf_null_types[] = {
    NULL, NULL, NULL, NULL, NULL, NULL,
};
static const struct wl_interface *g_params_create_immed_types[] = {
    NULL, /* filled with wl_buffer_interface at runtime */
    NULL, NULL, NULL, NULL,
};
static const struct wl_interface *g_params_created_types[] = {
    NULL, /* filled with wl_buffer_interface at runtime */
};

static const struct wl_message g_zwp_dmabuf_requests[] = {
    { "destroy", "", g_dmabuf_null_types },
    { "create_params", "n", g_dmabuf_create_params_types },
};
static const struct wl_message g_zwp_dmabuf_events[] = {
    { "format", "u", g_dmabuf_null_types },
    { "modifier", "3uuu", g_dmabuf_null_types },
};
static const struct wl_interface g_zwp_dmabuf_iface = {
    "zwp_linux_dmabuf_v1", 3,
    2, g_zwp_dmabuf_requests,
    2, g_zwp_dmabuf_events,
};

static const struct wl_message g_zwp_params_requests[] = {
    { "destroy", "", g_dmabuf_null_types },
    { "add", "huuuuu", g_dmabuf_null_types },
    { "create", "iiuu", g_dmabuf_null_types },
    { "create_immed", "2niiuu", g_params_create_immed_types },
};
static const struct wl_message g_zwp_params_events[] = {
    { "created", "n", g_params_created_types },
    { "failed", "", g_dmabuf_null_types },
};
static const struct wl_interface g_zwp_buffer_params_iface = {
    "zwp_linux_buffer_params_v1", 3,
    4, g_zwp_params_requests,
    2, g_zwp_params_events,
};

struct wl_registry_listener {
    void (*global)(void *data, void *registry, uint32_t name,
                   const char *interface, uint32_t version);
    void (*global_remove)(void *data, void *registry, uint32_t name);
};

struct wl_buffer_listener {
    void (*release)(void *data, void *wl_buffer);
};

struct wl_callback_listener {
    void (*done)(void *data, void *wl_callback, uint32_t callback_data);
};

static struct {
    int loaded;
    int ok;
    const struct wl_interface *display_iface;
    const struct wl_interface *registry_iface;
    const struct wl_interface *shm_iface;
    const struct wl_interface *shm_pool_iface;
    const struct wl_interface *buffer_iface;
    const struct wl_interface *callback_iface;
    void *(*display_create_queue)(void *dpy);
    void (*event_queue_destroy)(void *queue);
    int (*display_get_fd)(void *dpy);
    int (*display_dispatch_queue)(void *dpy, void *queue);
    int (*display_dispatch_queue_pending)(void *dpy, void *queue);
    int (*display_roundtrip_queue)(void *dpy, void *queue);
    int (*display_prepare_read_queue)(void *dpy, void *queue);
    void (*display_cancel_read)(void *dpy);
    int (*display_read_events)(void *dpy);
    int (*display_flush)(void *dpy);
    void *(*proxy_create_wrapper)(void *proxy);
    void (*proxy_wrapper_destroy)(void *proxy_wrapper);
    void (*proxy_set_queue)(void *proxy, void *queue);
    int (*proxy_add_listener)(void *proxy, void (**impl)(void), void *data);
    void *(*proxy_marshal_flags)(void *proxy, uint32_t opcode,
                                 const struct wl_interface *iface,
                                 uint32_t version, uint32_t flags, ...);
    void (*proxy_destroy)(void *proxy);
    uint32_t (*proxy_get_version)(void *proxy);
} g_wl;

static int ensure_wl_loaded(void) {
    if (g_wl.loaded) return g_wl.ok;
    g_wl.loaded = 1;
    void *h = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!h) h = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_GLOBAL);
    if (!h) return 0;

    g_wl.display_iface  = dlsym(h, "wl_display_interface");
    g_wl.registry_iface = dlsym(h, "wl_registry_interface");
    g_wl.shm_iface      = dlsym(h, "wl_shm_interface");
    g_wl.shm_pool_iface = dlsym(h, "wl_shm_pool_interface");
    g_wl.buffer_iface   = dlsym(h, "wl_buffer_interface");
    g_wl.callback_iface = dlsym(h, "wl_callback_interface");

    g_wl.display_create_queue           = dlsym(h, "wl_display_create_queue");
    g_wl.event_queue_destroy            = dlsym(h, "wl_event_queue_destroy");
    g_wl.display_get_fd                 = dlsym(h, "wl_display_get_fd");
    g_wl.display_dispatch_queue         = dlsym(h, "wl_display_dispatch_queue");
    g_wl.display_dispatch_queue_pending = dlsym(h, "wl_display_dispatch_queue_pending");
    g_wl.display_roundtrip_queue        = dlsym(h, "wl_display_roundtrip_queue");
    g_wl.display_prepare_read_queue     = dlsym(h, "wl_display_prepare_read_queue");
    g_wl.display_cancel_read            = dlsym(h, "wl_display_cancel_read");
    g_wl.display_read_events            = dlsym(h, "wl_display_read_events");
    g_wl.display_flush                  = dlsym(h, "wl_display_flush");
    g_wl.proxy_create_wrapper           = dlsym(h, "wl_proxy_create_wrapper");
    g_wl.proxy_wrapper_destroy          = dlsym(h, "wl_proxy_wrapper_destroy");
    g_wl.proxy_set_queue                = dlsym(h, "wl_proxy_set_queue");
    g_wl.proxy_add_listener             = dlsym(h, "wl_proxy_add_listener");
    g_wl.proxy_marshal_flags            = dlsym(h, "wl_proxy_marshal_flags");
    g_wl.proxy_destroy                  = dlsym(h, "wl_proxy_destroy");
    g_wl.proxy_get_version              = dlsym(h, "wl_proxy_get_version");

    g_wl.ok = (g_wl.display_iface && g_wl.registry_iface && g_wl.shm_iface &&
               g_wl.shm_pool_iface && g_wl.buffer_iface && g_wl.callback_iface &&
               g_wl.display_create_queue && g_wl.proxy_marshal_flags &&
               g_wl.proxy_create_wrapper && g_wl.proxy_add_listener);
    if (g_wl.buffer_iface) {
        g_params_create_immed_types[0] = g_wl.buffer_iface;
        g_params_created_types[0] = g_wl.buffer_iface;
    }
    return g_wl.ok;
}

/* ---- Underlying PowerVR DDK 1.15 EGL & GLES2 handles ---- */
static void *g_h_egl = NULL;
static void *g_h_gles = NULL;

static struct {
    EGLDisplay (*eglGetDisplay)(EGLNativeDisplayType);
    EGLDisplay (*eglGetPlatformDisplay)(EGLenum, void *, const EGLAttrib *);
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint *, EGLint *);
    EGLBoolean (*eglTerminate)(EGLDisplay);
    const char *(*eglQueryString)(EGLDisplay, EGLint);
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *);
    EGLBoolean (*eglGetConfigAttrib)(EGLDisplay, EGLConfig, EGLint, EGLint *);
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *);
    EGLSurface (*eglCreateWindowSurface)(EGLDisplay, EGLConfig, EGLNativeWindowType, const EGLint *);
    EGLSurface (*eglCreatePlatformWindowSurface)(EGLDisplay, EGLConfig, void *, const EGLAttrib *);
    EGLBoolean (*eglDestroySurface)(EGLDisplay, EGLSurface);
    EGLBoolean (*eglQuerySurface)(EGLDisplay, EGLSurface, EGLint, EGLint *);
    EGLBoolean (*eglSurfaceAttrib)(EGLDisplay, EGLSurface, EGLint, EGLint);
    EGLBoolean (*eglSwapInterval)(EGLDisplay, EGLint);
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
    EGLContext (*eglGetCurrentContext)(void);
    EGLSurface (*eglGetCurrentSurface)(EGLint);
    EGLBoolean (*eglSwapBuffers)(EGLDisplay, EGLSurface);
    __eglMustCastToProperFunctionPointerType (*eglGetProcAddress)(const char *);
    EGLImage (*eglCreateImageKHR)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
    EGLBoolean (*eglDestroyImageKHR)(EGLDisplay, EGLImage);

    void (*glGetIntegerv)(unsigned int, int *);
    unsigned char (*glIsEnabled)(unsigned int);
    void (*glEnable)(unsigned int);
    void (*glDisable)(unsigned int);
    void (*glPixelStorei)(unsigned int, int);
    void (*glGenFramebuffers)(int, unsigned int *);
    void (*glDeleteFramebuffers)(int, const unsigned int *);
    void (*glBindFramebuffer)(unsigned int, unsigned int);
    void (*glGenRenderbuffers)(int, unsigned int *);
    void (*glDeleteRenderbuffers)(int, const unsigned int *);
    void (*glBindRenderbuffer)(unsigned int, unsigned int);
    void (*glFramebufferRenderbuffer)(unsigned int, unsigned int, unsigned int, unsigned int);
    unsigned int (*glCheckFramebufferStatus)(unsigned int);
    void (*glBlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned int, unsigned int);
    void (*glBindBuffer)(unsigned int, unsigned int);
    void (*glReadPixels)(int, int, int, int, unsigned int, unsigned int, void *);
    void (*glFinish)(void);
    void (*glFlush)(void);
    void (*glEGLImageTargetRenderbufferStorageOES)(unsigned int, void *);
} g_pvr;

static void ensure_egl_loaded(void) {
    if (g_h_egl) return;
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    char p1[512], p2[512];
    snprintf(p1, sizeof(p1), "%s/egl/libEGL_mtk.so", root);
    snprintf(p2, sizeof(p2), "%s/egl/libGLESv2_mtk.so", root);
    g_h_egl = dlopen(p1, RTLD_NOW | RTLD_DEEPBIND);
    g_h_gles = dlopen(p2, RTLD_NOW | RTLD_DEEPBIND);
    if (g_h_egl) {
        g_pvr.eglGetDisplay                  = dlsym(g_h_egl, "eglGetDisplay");
        g_pvr.eglGetPlatformDisplay          = dlsym(g_h_egl, "eglGetPlatformDisplay");
        g_pvr.eglInitialize                  = dlsym(g_h_egl, "eglInitialize");
        g_pvr.eglTerminate                   = dlsym(g_h_egl, "eglTerminate");
        g_pvr.eglQueryString                 = dlsym(g_h_egl, "eglQueryString");
        g_pvr.eglChooseConfig                = dlsym(g_h_egl, "eglChooseConfig");
        g_pvr.eglGetConfigAttrib             = dlsym(g_h_egl, "eglGetConfigAttrib");
        g_pvr.eglCreatePbufferSurface        = dlsym(g_h_egl, "eglCreatePbufferSurface");
        g_pvr.eglCreateWindowSurface         = dlsym(g_h_egl, "eglCreateWindowSurface");
        g_pvr.eglCreatePlatformWindowSurface = dlsym(g_h_egl, "eglCreatePlatformWindowSurface");
        g_pvr.eglDestroySurface              = dlsym(g_h_egl, "eglDestroySurface");
        g_pvr.eglQuerySurface                = dlsym(g_h_egl, "eglQuerySurface");
        g_pvr.eglSurfaceAttrib               = dlsym(g_h_egl, "eglSurfaceAttrib");
        g_pvr.eglSwapInterval                = dlsym(g_h_egl, "eglSwapInterval");
        g_pvr.eglMakeCurrent                 = dlsym(g_h_egl, "eglMakeCurrent");
        g_pvr.eglGetCurrentContext           = dlsym(g_h_egl, "eglGetCurrentContext");
        g_pvr.eglGetCurrentSurface           = dlsym(g_h_egl, "eglGetCurrentSurface");
        g_pvr.eglSwapBuffers                 = dlsym(g_h_egl, "eglSwapBuffers");
        g_pvr.eglGetProcAddress              = dlsym(g_h_egl, "eglGetProcAddress");
        if (g_pvr.eglGetProcAddress) {
            g_pvr.eglCreateImageKHR = (EGLImage (*)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *))
                g_pvr.eglGetProcAddress("eglCreateImageKHR");
            g_pvr.eglDestroyImageKHR = (EGLBoolean (*)(EGLDisplay, EGLImage))
                g_pvr.eglGetProcAddress("eglDestroyImageKHR");
            g_pvr.glEGLImageTargetRenderbufferStorageOES = (void (*)(unsigned int, void *))
                g_pvr.eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
        }
    }
    if (g_h_gles) {
        g_pvr.glGetIntegerv             = dlsym(g_h_gles, "glGetIntegerv");
        g_pvr.glIsEnabled               = dlsym(g_h_gles, "glIsEnabled");
        g_pvr.glEnable                  = dlsym(g_h_gles, "glEnable");
        g_pvr.glDisable                 = dlsym(g_h_gles, "glDisable");
        g_pvr.glPixelStorei             = dlsym(g_h_gles, "glPixelStorei");
        g_pvr.glGenFramebuffers         = dlsym(g_h_gles, "glGenFramebuffers");
        g_pvr.glDeleteFramebuffers      = dlsym(g_h_gles, "glDeleteFramebuffers");
        g_pvr.glBindFramebuffer         = dlsym(g_h_gles, "glBindFramebuffer");
        g_pvr.glGenRenderbuffers        = dlsym(g_h_gles, "glGenRenderbuffers");
        g_pvr.glDeleteRenderbuffers     = dlsym(g_h_gles, "glDeleteRenderbuffers");
        g_pvr.glBindRenderbuffer        = dlsym(g_h_gles, "glBindRenderbuffer");
        g_pvr.glFramebufferRenderbuffer = dlsym(g_h_gles, "glFramebufferRenderbuffer");
        g_pvr.glCheckFramebufferStatus  = dlsym(g_h_gles, "glCheckFramebufferStatus");
        g_pvr.glBlitFramebuffer         = dlsym(g_h_gles, "glBlitFramebuffer");
        g_pvr.glBindBuffer              = dlsym(g_h_gles, "glBindBuffer");
        g_pvr.glReadPixels              = dlsym(g_h_gles, "glReadPixels");
        g_pvr.glFinish                  = dlsym(g_h_gles, "glFinish");
        g_pvr.glFlush                   = dlsym(g_h_gles, "glFlush");
        if (!g_pvr.glEGLImageTargetRenderbufferStorageOES)
            g_pvr.glEGLImageTargetRenderbufferStorageOES =
                dlsym(g_h_gles, "glEGLImageTargetRenderbufferStorageOES");
    }
}

/* ---- EGL_EXT_device_* / EGL_EXT_platform_device (for wlroots/keel WLR_RENDERER=gles2) ---- */
static int g_pvr_egl_device_sentinel = 1;
static int g_drm_nodes_probed = 0;
static char g_pvr_render_node[320] = "/dev/dri/renderD128";
static char g_pvr_primary_node[320] = "/dev/dri/card1";

static int uevent_is_pvr(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[256];
    int match = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "DRIVER=pvrsrvkm", 15) == 0 ||
            strncmp(line, "DRIVER=pvr", 10) == 0) {
            match = 1;
            break;
        }
    }
    fclose(f);
    return match;
}

static void pvr_discover_drm_nodes(void) {
    if (g_drm_nodes_probed) return;
    g_drm_nodes_probed = 1;

    const char *env_r = getenv("PVR_DRM_RENDER_NODE");
    const char *env_p = getenv("PVR_DRM_PRIMARY_NODE");
    if (env_r && env_r[0]) {
        snprintf(g_pvr_render_node, sizeof(g_pvr_render_node), "%s", env_r);
    }
    if (env_p && env_p[0]) {
        snprintf(g_pvr_primary_node, sizeof(g_pvr_primary_node), "%s", env_p);
    }
    if ((env_r && env_r[0]) && (env_p && env_p[0]))
        return;

    DIR *dir = opendir("/sys/class/drm");
    if (!dir) return;
    struct dirent *de;
    while ((de = readdir(dir)) != NULL) {
        if (strncmp(de->d_name, "renderD", 7) == 0) {
            if (env_r && env_r[0]) continue;
            char upath[512];
            snprintf(upath, sizeof(upath), "/sys/class/drm/%s/device/uevent", de->d_name);
            if (uevent_is_pvr(upath))
                snprintf(g_pvr_render_node, sizeof(g_pvr_render_node), "/dev/dri/%s", de->d_name);
        } else if (strncmp(de->d_name, "card", 4) == 0 && !strchr(de->d_name, '-')) {
            if (env_p && env_p[0]) continue;
            char upath[512];
            snprintf(upath, sizeof(upath), "/sys/class/drm/%s/device/uevent", de->d_name);
            if (uevent_is_pvr(upath))
                snprintf(g_pvr_primary_node, sizeof(g_pvr_primary_node), "/dev/dri/%s", de->d_name);
        }
    }
    closedir(dir);
}

EGLBoolean eglQueryDevicesEXT(EGLint max_devices, void **devices, EGLint *num_devices) {
    ensure_egl_loaded();
    pvr_discover_drm_nodes();
    if (!num_devices) return EGL_FALSE;
    if (!devices || max_devices <= 0) {
        *num_devices = 1;
        return EGL_TRUE;
    }
    devices[0] = (void *)&g_pvr_egl_device_sentinel;
    *num_devices = 1;
    return EGL_TRUE;
}

const char *eglQueryDeviceStringEXT(void *device, EGLint name) {
    ensure_egl_loaded();
    pvr_discover_drm_nodes();
    if (device != (void *)&g_pvr_egl_device_sentinel)
        return NULL;
    if (name == EGL_EXTENSIONS)
        return "EGL_EXT_device_drm EGL_EXT_device_drm_render_node";
    if (name == EGL_DRM_DEVICE_FILE_EXT)
        return g_pvr_primary_node;
    if (name == EGL_DRM_RENDER_NODE_FILE_EXT)
        return g_pvr_render_node;
    return NULL;
}

EGLBoolean eglQueryDeviceAttribEXT(void *device, EGLint attribute, EGLAttrib *value) {
    ensure_egl_loaded();
    (void)attribute;
    /* Render-node sentinel has no DRM master FD or integer device attributes. */
    if (device != (void *)&g_pvr_egl_device_sentinel || !value)
        return EGL_FALSE;
    return EGL_FALSE;
}

EGLBoolean eglQueryDisplayAttribEXT(EGLDisplay dpy, EGLint attribute, EGLAttrib *value) {
    ensure_egl_loaded();
    if (!dpy || !value) return EGL_FALSE;
    if (attribute == EGL_DEVICE_EXT) {
        *value = (EGLAttrib)(uintptr_t)&g_pvr_egl_device_sentinel;
        return EGL_TRUE;
    }
    return EGL_FALSE;
}

/* ---- Wayland WSI Display & Surface State ---- */
#define PVR_WL_SURF_MAGIC 0x5056525753495346ULL /* "PVRWSISF" */
#define WSI_MAX_DPYS      16
#define WSI_SLOTS         3

struct pvr_wl_dpy {
    int in_use;
    EGLDisplay pvr_dpy;
    void *wl_dpy;
    void *queue;
    void *wl_dpy_wrap;
    void *registry;
    void *wl_shm;
    void *dmabuf;
    int has_dmabuf;
    uint32_t dmabuf_ver;
    uint32_t dmabuf_fmt_mask; /* bit0=XB24 bit1=AB24 bit2=XR24 bit3=AR24 */
    int swap_interval;
};

struct wsi_shm_slot {
    int fd;
    size_t size;
    void *data;
    void *pool;
    void *buffer;
    int busy;
};

struct wsi_dmabuf_slot {
    int fd;
    size_t size;
    uint32_t stride;
    EGLImage egl_img;
    unsigned int rbo;
    unsigned int fbo;
    EGLContext gl_ctx;
    void *buffer;
    int busy;
};

struct pvr_wl_surface {
    uint64_t magic;
    struct pvr_wl_dpy *wdpy;
    EGLDisplay pvr_dpy;
    EGLConfig cfg;
    EGLSurface pbuffer;
    struct wl_egl_window *win;
    void *wl_surf;
    void *wl_surf_wrap;
    void *wl_shm_wrap;
    void *dmabuf_wrap;
    void *queue;
    int w;
    int h;
    int pending_resize;
    int dmabuf_mode;
    uint32_t shm_fmt;
    uint32_t dmabuf_fmt;
    int heap_fd;
    struct wsi_shm_slot slots[WSI_SLOTS];
    struct wsi_dmabuf_slot dslots[WSI_SLOTS];
    uint8_t *read_buf;
    size_t read_buf_size;
    void *frame_cb;
    int frame_pending;
    uint64_t frame_count;
    double last_swap_ns;
    double *dt_ms;
    size_t dt_cap;
    size_t dt_len;
};

static pthread_mutex_t g_wsi_lock = PTHREAD_MUTEX_INITIALIZER;
static struct pvr_wl_dpy g_wl_dpys[WSI_MAX_DPYS];
static struct pvr_wl_surface *g_last_ws = NULL;
static __thread EGLSurface g_tls_draw_surf = EGL_NO_SURFACE;
static __thread EGLSurface g_tls_read_surf = EGL_NO_SURFACE;

static int wsi_log_enabled(void) {
    static int cached = -1;
    if (cached < 0) cached = getenv("PVR_WSI_LOG") ? 1 : 0;
    return cached;
}

static int wsi_stats_enabled(void) {
    static int cached = -1;
    if (cached < 0) cached = getenv("PVR_WSI_STATS") ? 1 : 0;
    return cached;
}

static double wsi_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e9 + (double)ts.tv_nsec;
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static void wsi_record_frame_time(struct pvr_wl_surface *ws) {
    if (!wsi_stats_enabled()) return;
    double now = wsi_now_ns();
    if (ws->last_swap_ns > 0.0) {
        double dt = (now - ws->last_swap_ns) * 1e-6;
        if (ws->dt_len == ws->dt_cap) {
            size_t nc = ws->dt_cap ? ws->dt_cap * 2 : 1024;
            double *nb = realloc(ws->dt_ms, nc * sizeof(double));
            if (nb) { ws->dt_ms = nb; ws->dt_cap = nc; }
        }
        if (ws->dt_len < ws->dt_cap)
            ws->dt_ms[ws->dt_len++] = dt;
    }
    ws->last_swap_ns = now;
}

static void wsi_print_stats(struct pvr_wl_surface *ws) {
    if (!wsi_stats_enabled() || !ws->dt_ms || ws->dt_len == 0) return;
    qsort(ws->dt_ms, ws->dt_len, sizeof(double), cmp_double);
    double sum = 0.0;
    size_t over_33 = 0, over_50 = 0;
    for (size_t i = 0; i < ws->dt_len; i++) {
        sum += ws->dt_ms[i];
        if (ws->dt_ms[i] > 33.333) over_33++;
        if (ws->dt_ms[i] > 50.0) over_50++;
    }
    double avg = sum / (double)ws->dt_len;
    double p50 = ws->dt_ms[ws->dt_len / 2];
    double p95 = ws->dt_ms[(size_t)((ws->dt_len - 1) * 0.95)];
    double p99 = ws->dt_ms[(size_t)((ws->dt_len - 1) * 0.99)];
    fprintf(stderr,
            "[pvr-wsi-stats] %dx%d frames=%lu intervals=%zu avg=%.2fms (%.1f FPS) "
            "min=%.2fms p50=%.2fms p95=%.2fms p99=%.2fms max=%.2fms jank(>33.3ms=%zu, >50ms=%zu)\n",
            ws->w, ws->h, (unsigned long)ws->frame_count, ws->dt_len,
            avg, avg > 0.0 ? 1000.0 / avg : 0.0,
            ws->dt_ms[0], p50, p95, p99, ws->dt_ms[ws->dt_len - 1],
            over_33, over_50);
}

static struct pvr_wl_surface *as_wl_surface(EGLSurface s) {
    if (!s || (uintptr_t)s < 0x1000) return NULL;
    struct pvr_wl_surface *ws = (struct pvr_wl_surface *)s;
    if (ws->magic == PVR_WL_SURF_MAGIC) return ws;
    return NULL;
}

static struct pvr_wl_dpy *find_wl_dpy(EGLDisplay pvr_dpy) {
    for (int i = 0; i < WSI_MAX_DPYS; i++) {
        if (g_wl_dpys[i].in_use && g_wl_dpys[i].pvr_dpy == pvr_dpy)
            return &g_wl_dpys[i];
    }
    return NULL;
}

static void wsi_dmabuf_record_fmt(struct pvr_wl_dpy *wd, uint32_t fmt) {
    if (fmt == DRM_FORMAT_XBGR8888) wd->dmabuf_fmt_mask |= 1U << 0;
    else if (fmt == DRM_FORMAT_ABGR8888) wd->dmabuf_fmt_mask |= 1U << 1;
    else if (fmt == DRM_FORMAT_XRGB8888) wd->dmabuf_fmt_mask |= 1U << 2;
    else if (fmt == DRM_FORMAT_ARGB8888) wd->dmabuf_fmt_mask |= 1U << 3;
}

static void wsi_dmabuf_format_cb(void *data, void *dmabuf, uint32_t format) {
    (void)dmabuf;
    struct pvr_wl_dpy *wd = (struct pvr_wl_dpy *)data;
    if (wd) wsi_dmabuf_record_fmt(wd, format);
}

static void wsi_dmabuf_modifier_cb(void *data, void *dmabuf, uint32_t format,
                                   uint32_t mod_hi, uint32_t mod_lo) {
    (void)dmabuf;
    struct pvr_wl_dpy *wd = (struct pvr_wl_dpy *)data;
    if (wd && mod_hi == 0 && mod_lo == 0)
        wsi_dmabuf_record_fmt(wd, format);
}

static const struct zwp_linux_dmabuf_v1_listener g_wsi_dmabuf_listener = {
    .format = wsi_dmabuf_format_cb,
    .modifier = wsi_dmabuf_modifier_cb,
};

static void wsi_registry_global(void *data, void *registry, uint32_t name,
                                const char *interface, uint32_t version) {
    struct pvr_wl_dpy *wd = (struct pvr_wl_dpy *)data;
    if (strcmp(interface, "wl_shm") == 0 && !wd->wl_shm) {
        uint32_t ver = version < 1 ? version : 1;
        wd->wl_shm = g_wl.proxy_marshal_flags(
            registry, WL_REGISTRY_BIND, g_wl.shm_iface, ver, 0,
            name, g_wl.shm_iface->name, ver, NULL);
    } else if (strcmp(interface, "zwp_linux_dmabuf_v1") == 0 && !wd->dmabuf) {
        wd->has_dmabuf = 1;
        wd->dmabuf_ver = version;
        if (version >= 2) {
            uint32_t ver = version < 3 ? version : 3;
            wd->dmabuf = g_wl.proxy_marshal_flags(
                registry, WL_REGISTRY_BIND, &g_zwp_dmabuf_iface, ver, 0,
                name, g_zwp_dmabuf_iface.name, ver, NULL);
            if (wd->dmabuf) {
                g_wl.proxy_add_listener(wd->dmabuf,
                                        (void (**)(void))&g_wsi_dmabuf_listener, wd);
            }
        }
    }
}

static void wsi_registry_global_remove(void *data, void *registry, uint32_t name) {
    (void)data; (void)registry; (void)name;
}

static const struct wl_registry_listener g_wsi_reg_listener = {
    .global = wsi_registry_global,
    .global_remove = wsi_registry_global_remove,
};

static struct pvr_wl_dpy *register_wl_dpy(void *wl_dpy, EGLDisplay pvr_dpy) {
    if (!wl_dpy || !pvr_dpy || !ensure_wl_loaded()) return NULL;
    pthread_mutex_lock(&g_wsi_lock);
    struct pvr_wl_dpy *wd = find_wl_dpy(pvr_dpy);
    if (wd) {
        if (wd->wl_dpy == wl_dpy) {
            pthread_mutex_unlock(&g_wsi_lock);
            return wd;
        }
    } else {
        for (int i = 0; i < WSI_MAX_DPYS; i++) {
            if (!g_wl_dpys[i].in_use) {
                wd = &g_wl_dpys[i];
                memset(wd, 0, sizeof(*wd));
                wd->in_use = 1;
                break;
            }
        }
    }
    if (!wd) {
        pthread_mutex_unlock(&g_wsi_lock);
        return NULL;
    }
    wd->pvr_dpy = pvr_dpy;
    wd->wl_dpy = wl_dpy;
    wd->swap_interval = 1;
    wd->queue = g_wl.display_create_queue(wl_dpy);
    wd->wl_dpy_wrap = g_wl.proxy_create_wrapper(wl_dpy);
    g_wl.proxy_set_queue(wd->wl_dpy_wrap, wd->queue);
    wd->registry = g_wl.proxy_marshal_flags(
        wd->wl_dpy_wrap, WL_DISPLAY_GET_REGISTRY, g_wl.registry_iface,
        g_wl.proxy_get_version(wd->wl_dpy_wrap), 0, NULL);
    g_wl.proxy_add_listener(wd->registry, (void (**)(void))&g_wsi_reg_listener, wd);
    g_wl.display_roundtrip_queue(wl_dpy, wd->queue);
    if (wd->dmabuf) {
        /* Second roundtrip to receive zwp_linux_dmabuf_v1 format/modifier events */
        g_wl.display_roundtrip_queue(wl_dpy, wd->queue);
    }
    if (wsi_log_enabled()) {
        fprintf(stderr,
                "[pvr-wsi] bound Wayland display=%p (wl_shm=%p, zwp_linux_dmabuf_v1=%s v%u fmt_mask=0x%x)\n",
                wl_dpy, wd->wl_shm, wd->dmabuf ? "yes" : "no",
                wd->dmabuf_ver, wd->dmabuf_fmt_mask);
    }
    pthread_mutex_unlock(&g_wsi_lock);
    return wd;
}

static int is_wl_display(void *ptr) {
    if (!ptr || (uintptr_t)ptr < 0x1000) return 0;
    if (!ensure_wl_loaded()) return 0;
    void *first_word = *(void **)ptr;
    return (first_word == (void *)g_wl.display_iface);
}

static int create_memfd_sized(size_t size) {
#ifdef __NR_memfd_create
    int fd = (int)syscall(__NR_memfd_create, "pvr-wsi-shm", 0x0001U /* MFD_CLOEXEC */);
#else
    int fd = -1;
#endif
    if (fd < 0) {
        char path[] = "/dev/shm/pvr-wsi-XXXXXX";
        fd = mkostemp(path, O_CLOEXEC);
        if (fd >= 0) unlink(path);
    }
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void wsi_buffer_release(void *data, void *wl_buffer) {
    (void)wl_buffer;
    struct wsi_shm_slot *slot = (struct wsi_shm_slot *)data;
    if (slot) slot->busy = 0;
}

static const struct wl_buffer_listener g_wsi_buf_listener = {
    .release = wsi_buffer_release,
};

static void wsi_frame_done(void *data, void *wl_callback, uint32_t cb_data) {
    (void)cb_data;
    struct pvr_wl_surface *ws = (struct pvr_wl_surface *)data;
    if (wl_callback) g_wl.proxy_destroy(wl_callback);
    if (ws) {
        if (ws->frame_cb == wl_callback) ws->frame_cb = NULL;
        ws->frame_pending = 0;
    }
}

static const struct wl_callback_listener g_wsi_frame_listener = {
    .done = wsi_frame_done,
};

static void wsi_free_shm_slots(struct pvr_wl_surface *ws) {
    for (int i = 0; i < WSI_SLOTS; i++) {
        struct wsi_shm_slot *s = &ws->slots[i];
        if (s->buffer) {
            g_wl.proxy_marshal_flags(s->buffer, WL_BUFFER_DESTROY, NULL,
                                     g_wl.proxy_get_version(s->buffer),
                                     WL_MARSHAL_FLAG_DESTROY);
            s->buffer = NULL;
        }
        if (s->pool) {
            g_wl.proxy_marshal_flags(s->pool, WL_SHM_POOL_DESTROY, NULL,
                                     g_wl.proxy_get_version(s->pool),
                                     WL_MARSHAL_FLAG_DESTROY);
            s->pool = NULL;
        }
        if (s->data && s->data != MAP_FAILED) {
            munmap(s->data, s->size);
            s->data = NULL;
        }
        if (s->fd >= 0) {
            close(s->fd);
            s->fd = -1;
        }
        s->size = 0;
        s->busy = 0;
    }
}

static int wsi_alloc_shm_slots(struct pvr_wl_surface *ws, int w, int h) {
    wsi_free_shm_slots(ws);
    if (!ws->wl_shm_wrap || w <= 0 || h <= 0) return -1;
    int32_t stride = w * 4;
    size_t size = (size_t)stride * (size_t)h;
    for (int i = 0; i < WSI_SLOTS; i++) {
        struct wsi_shm_slot *s = &ws->slots[i];
        s->fd = create_memfd_sized(size);
        if (s->fd < 0) return -1;
        s->data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, s->fd, 0);
        if (s->data == MAP_FAILED) {
            s->data = NULL;
            close(s->fd);
            s->fd = -1;
            return -1;
        }
        s->size = size;
        s->pool = g_wl.proxy_marshal_flags(
            ws->wl_shm_wrap, WL_SHM_CREATE_POOL, g_wl.shm_pool_iface,
            g_wl.proxy_get_version(ws->wl_shm_wrap), 0, NULL, s->fd, (int32_t)size);
        if (!s->pool) return -1;
        s->buffer = g_wl.proxy_marshal_flags(
            s->pool, WL_SHM_POOL_CREATE_BUFFER, g_wl.buffer_iface,
            g_wl.proxy_get_version(s->pool), 0, NULL,
            (int32_t)0, (int32_t)w, (int32_t)h, stride, ws->shm_fmt);
        if (!s->buffer) return -1;
        g_wl.proxy_add_listener(s->buffer, (void (**)(void))&g_wsi_buf_listener, s);
        s->busy = 0;
    }
    if (ws->read_buf_size < size) {
        uint8_t *nb = realloc(ws->read_buf, size);
        if (!nb) return -1;
        ws->read_buf = nb;
        ws->read_buf_size = size;
    }
    return 0;
}

static void wsi_dbuf_release(void *data, void *wl_buffer) {
    (void)wl_buffer;
    struct wsi_dmabuf_slot *slot = (struct wsi_dmabuf_slot *)data;
    if (slot) slot->busy = 0;
}

static const struct wl_buffer_listener g_wsi_dbuf_listener = {
    .release = wsi_dbuf_release,
};

static void wsi_free_dmabuf_slots(struct pvr_wl_surface *ws) {
    EGLContext cur_ctx = g_pvr.eglGetCurrentContext ? g_pvr.eglGetCurrentContext() : EGL_NO_CONTEXT;
    for (int i = 0; i < WSI_SLOTS; i++) {
        struct wsi_dmabuf_slot *s = &ws->dslots[i];
        if (cur_ctx != EGL_NO_CONTEXT && cur_ctx == s->gl_ctx) {
            if (s->fbo && g_pvr.glDeleteFramebuffers)
                g_pvr.glDeleteFramebuffers(1, &s->fbo);
            if (s->rbo && g_pvr.glDeleteRenderbuffers)
                g_pvr.glDeleteRenderbuffers(1, &s->rbo);
        }
        s->fbo = 0;
        s->rbo = 0;
        s->gl_ctx = EGL_NO_CONTEXT;
        if (s->egl_img != EGL_NO_IMAGE_KHR && g_pvr.eglDestroyImageKHR) {
            g_pvr.eglDestroyImageKHR(ws->pvr_dpy, s->egl_img);
            s->egl_img = EGL_NO_IMAGE_KHR;
        }
        if (s->buffer) {
            g_wl.proxy_marshal_flags(s->buffer, WL_BUFFER_DESTROY, NULL,
                                     g_wl.proxy_get_version(s->buffer),
                                     WL_MARSHAL_FLAG_DESTROY);
            s->buffer = NULL;
        }
        if (s->fd >= 0) {
            close(s->fd);
            s->fd = -1;
        }
        s->size = 0;
        s->stride = 0;
        s->busy = 0;
    }
}

static int wsi_alloc_dmabuf_slots(struct pvr_wl_surface *ws, int w, int h) {
    wsi_free_dmabuf_slots(ws);
    if (!ws->dmabuf_wrap || w <= 0 || h <= 0) return -1;
    if (!g_pvr.eglCreateImageKHR || !g_pvr.glEGLImageTargetRenderbufferStorageOES ||
        !g_pvr.glBlitFramebuffer || !g_pvr.glGenFramebuffers || !g_pvr.glGenRenderbuffers)
        return -1;
    if (ws->heap_fd < 0) {
        ws->heap_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
        if (ws->heap_fd < 0) return -1;
    }

    uint32_t stride = (uint32_t)((w * 4 + 63) & ~63);
    size_t size = (size_t)stride * (size_t)h;
    uint32_t dmabuf_ver = g_wl.proxy_get_version(ws->dmabuf_wrap);

    for (int i = 0; i < WSI_SLOTS; i++) {
        struct wsi_dmabuf_slot *s = &ws->dslots[i];
        struct dma_heap_allocation_data alloc = {
            .len = size,
            .fd_flags = O_RDWR | O_CLOEXEC,
            .heap_flags = 0,
        };
        if (ioctl(ws->heap_fd, DMA_HEAP_IOCTL_ALLOC, &alloc) < 0) {
            wsi_free_dmabuf_slots(ws);
            return -1;
        }
        s->fd = (int)alloc.fd;
        s->size = size;
        s->stride = stride;

        const EGLint img_attr[] = {
            EGL_WIDTH, w,
            EGL_HEIGHT, h,
            EGL_LINUX_DRM_FOURCC_EXT, (EGLint)ws->dmabuf_fmt,
            EGL_DMA_BUF_PLANE0_FD_EXT, s->fd,
            EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
            EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)stride,
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, 0,
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, 0,
            EGL_NONE,
        };
        s->egl_img = g_pvr.eglCreateImageKHR(ws->pvr_dpy, EGL_NO_CONTEXT,
                                             EGL_LINUX_DMA_BUF_EXT, NULL, img_attr);
        if (s->egl_img == EGL_NO_IMAGE_KHR) {
            wsi_free_dmabuf_slots(ws);
            return -1;
        }

        void *params = g_wl.proxy_marshal_flags(
            ws->dmabuf_wrap, ZWP_LINUX_DMABUF_V1_CREATE_PARAMS,
            &g_zwp_buffer_params_iface, dmabuf_ver, 0, NULL);
        if (!params) {
            wsi_free_dmabuf_slots(ws);
            return -1;
        }
        g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_ADD, NULL, dmabuf_ver, 0,
            s->fd, (uint32_t)0, (uint32_t)0, stride, (uint32_t)0, (uint32_t)0);
        s->buffer = g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_CREATE_IMMED,
            g_wl.buffer_iface, 1, 0,
            NULL, (int32_t)w, (int32_t)h, ws->dmabuf_fmt, (uint32_t)0);
        g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_DESTROY, NULL, dmabuf_ver,
            WL_MARSHAL_FLAG_DESTROY);
        if (!s->buffer) {
            wsi_free_dmabuf_slots(ws);
            return -1;
        }
        g_wl.proxy_add_listener(s->buffer, (void (**)(void))&g_wsi_dbuf_listener, s);
        s->busy = 0;
    }
    return 0;
}

static int wsi_resize_backing(struct pvr_wl_surface *ws, int new_w, int new_h) {
    if (new_w <= 0) new_w = 1;
    if (new_h <= 0) new_h = 1;
    if (new_w == ws->w && new_h == ws->h && ws->pbuffer != EGL_NO_SURFACE)
        return 0;

    const EGLint pb_attr[] = { EGL_WIDTH, new_w, EGL_HEIGHT, new_h, EGL_NONE };
    EGLSurface new_pb = g_pvr.eglCreatePbufferSurface(ws->pvr_dpy, ws->cfg, pb_attr);
    if (new_pb == EGL_NO_SURFACE) {
        fprintf(stderr, "[pvr-wsi] resize eglCreatePbufferSurface(%dx%d) failed\n", new_w, new_h);
        return -1;
    }

    EGLSurface old_pb = ws->pbuffer;
    EGLContext cur_ctx = g_pvr.eglGetCurrentContext ? g_pvr.eglGetCurrentContext() : EGL_NO_CONTEXT;
    EGLSurface cur_draw = g_pvr.eglGetCurrentSurface ? g_pvr.eglGetCurrentSurface(EGL_DRAW) : EGL_NO_SURFACE;
    EGLSurface cur_read = g_pvr.eglGetCurrentSurface ? g_pvr.eglGetCurrentSurface(EGL_READ) : EGL_NO_SURFACE;

    ws->pbuffer = new_pb;
    ws->w = new_w;
    ws->h = new_h;
    ws->pending_resize = 0;

    if (cur_ctx != EGL_NO_CONTEXT && (cur_draw == old_pb || cur_read == old_pb)) {
        EGLSurface nd = (cur_draw == old_pb) ? new_pb : cur_draw;
        EGLSurface nr = (cur_read == old_pb) ? new_pb : cur_read;
        g_pvr.eglMakeCurrent(ws->pvr_dpy, nd, nr, cur_ctx);
    }
    if (old_pb != EGL_NO_SURFACE)
        g_pvr.eglDestroySurface(ws->pvr_dpy, old_pb);

    if (ws->dmabuf_wrap && !getenv("PVR_WSI_FORCE_SHM")) {
        if (wsi_alloc_dmabuf_slots(ws, new_w, new_h) == 0) {
            ws->dmabuf_mode = 1;
            wsi_free_shm_slots(ws);
            if (wsi_log_enabled())
                fprintf(stderr, "[pvr-wsi] resized surface %p -> %dx%d (zero-copy zwp_linux_dmabuf_v1 fmt=0x%x)\n",
                        (void *)ws, new_w, new_h, ws->dmabuf_fmt);
            return 0;
        }
        if (wsi_log_enabled())
            fprintf(stderr, "[pvr-wsi] dmabuf slot alloc failed for %dx%d, falling back to wl_shm\n", new_w, new_h);
    }

    ws->dmabuf_mode = 0;
    wsi_free_dmabuf_slots(ws);
    if (wsi_alloc_shm_slots(ws, new_w, new_h) != 0)
        return -1;

    if (wsi_log_enabled())
        fprintf(stderr, "[pvr-wsi] resized surface %p -> %dx%d (wl_shm fmt=0x%x)\n",
                (void *)ws, new_w, new_h, ws->shm_fmt);
    return 0;
}

static void wsi_resize_cb(struct wl_egl_window *win, void *data) {
    struct pvr_wl_surface *ws = (struct pvr_wl_surface *)data;
    if (!ws || ws->magic != PVR_WL_SURF_MAGIC || !win) return;
    if (win->width == ws->w && win->height == ws->h) return;
    ws->pending_resize = 1;
    /* Resize immediately if this surface is current on the calling thread */
    if (g_tls_draw_surf == (EGLSurface)ws || g_tls_read_surf == (EGLSurface)ws)
        wsi_resize_backing(ws, win->width, win->height);
}

static void wsi_destroy_cb(void *data) {
    struct pvr_wl_surface *ws = (struct pvr_wl_surface *)data;
    if (!ws || ws->magic != PVR_WL_SURF_MAGIC) return;
    ws->win = NULL;
}

static void wsi_wait_queue_event(void *wl_dpy, void *queue, int timeout_ms) {
    while (g_wl.display_prepare_read_queue(wl_dpy, queue) != 0) {
        g_wl.display_dispatch_queue_pending(wl_dpy, queue);
        return;
    }
    g_wl.display_flush(wl_dpy);
    struct pollfd pfd = {
        .fd = g_wl.display_get_fd(wl_dpy),
        .events = POLLIN,
    };
    int r = poll(&pfd, 1, timeout_ms);
    if (r > 0) {
        g_wl.display_read_events(wl_dpy);
        g_wl.display_dispatch_queue_pending(wl_dpy, queue);
    } else {
        g_wl.display_cancel_read(wl_dpy);
    }
}

static EGLBoolean wsi_present_dmabuf(struct pvr_wl_surface *ws) {
    int w = ws->w;
    int h = ws->h;
    if (w <= 0 || h <= 0) return EGL_FALSE;

    void *wl_dpy = ws->wdpy->wl_dpy;

    /* Pace to Wayland frame callback when swap_interval > 0 */
    if (ws->wdpy->swap_interval > 0 && ws->frame_pending) {
        for (int tries = 0; tries < 2 && ws->frame_pending; tries++)
            wsi_wait_queue_event(wl_dpy, ws->queue, 50);
    } else {
        g_wl.display_dispatch_queue_pending(wl_dpy, ws->queue);
    }

    /* Acquire free DMA-BUF slot */
    int idx = -1;
    for (int i = 0; i < WSI_SLOTS; i++) {
        if (!ws->dslots[i].busy) { idx = i; break; }
    }
    if (idx < 0) {
        wsi_wait_queue_event(wl_dpy, ws->queue, 30);
        for (int i = 0; i < WSI_SLOTS; i++) {
            if (!ws->dslots[i].busy) { idx = i; break; }
        }
    }
    if (idx < 0) idx = (int)(ws->frame_count % WSI_SLOTS);

    struct wsi_dmabuf_slot *slot = &ws->dslots[idx];
    if (!slot->buffer || slot->egl_img == EGL_NO_IMAGE_KHR) return EGL_FALSE;

    EGLContext cur_ctx = g_pvr.eglGetCurrentContext ? g_pvr.eglGetCurrentContext() : EGL_NO_CONTEXT;
    int prev_rfbo = 0, prev_dfbo = 0;
    unsigned char prev_scissor = 0;
    if (g_pvr.glGetIntegerv) {
        g_pvr.glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_rfbo);
        g_pvr.glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prev_dfbo);
    }
    if (g_pvr.glIsEnabled)
        prev_scissor = g_pvr.glIsEnabled(GL_SCISSOR_TEST);

    if (!slot->fbo || slot->gl_ctx != cur_ctx) {
        unsigned int rbo = 0, fbo = 0;
        g_pvr.glGenRenderbuffers(1, &rbo);
        g_pvr.glBindRenderbuffer(GL_RENDERBUFFER, rbo);
        g_pvr.glEGLImageTargetRenderbufferStorageOES(GL_RENDERBUFFER, slot->egl_img);
        g_pvr.glGenFramebuffers(1, &fbo);
        g_pvr.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        g_pvr.glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                        GL_RENDERBUFFER, rbo);
        unsigned int st = g_pvr.glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER);
        if (st != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "[pvr-wsi] dmabuf FBO incomplete: 0x%x\n", st);
            g_pvr.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (unsigned int)prev_dfbo);
            g_pvr.glDeleteFramebuffers(1, &fbo);
            g_pvr.glDeleteRenderbuffers(1, &rbo);
            return EGL_FALSE;
        }
        slot->rbo = rbo;
        slot->fbo = fbo;
        slot->gl_ctx = cur_ctx;
    }

    if (prev_scissor && g_pvr.glDisable)
        g_pvr.glDisable(GL_SCISSOR_TEST);

    /* Pure GPU-to-GPU Y-flipped blit from Pbuffer FBO 0 into zero-copy DMA-BUF FBO */
    g_pvr.glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    g_pvr.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, slot->fbo);
    g_pvr.glBlitFramebuffer(0, 0, w, h, 0, h, w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);

    g_pvr.glBindFramebuffer(GL_READ_FRAMEBUFFER, (unsigned int)prev_rfbo);
    g_pvr.glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (unsigned int)prev_dfbo);
    if (prev_scissor && g_pvr.glEnable)
        g_pvr.glEnable(GL_SCISSOR_TEST);

    if (getenv("PVR_WSI_FLUSH_ONLY") && g_pvr.glFlush)
        g_pvr.glFlush();
    else if (g_pvr.glFinish)
        g_pvr.glFinish();

    /* Request next frame callback when vsync enabled */
    if (ws->wdpy->swap_interval > 0 && !ws->frame_pending && ws->wl_surf_wrap) {
        ws->frame_cb = g_wl.proxy_marshal_flags(
            ws->wl_surf_wrap, WL_SURFACE_FRAME, g_wl.callback_iface,
            g_wl.proxy_get_version(ws->wl_surf_wrap), 0, NULL);
        if (ws->frame_cb) {
            g_wl.proxy_add_listener(ws->frame_cb, (void (**)(void))&g_wsi_frame_listener, ws);
            ws->frame_pending = 1;
        }
    }

    slot->busy = 1;
    uint32_t sver = g_wl.proxy_get_version(ws->wl_surf);
    g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_ATTACH, NULL, sver, 0,
                             slot->buffer, (int32_t)0, (int32_t)0);
    if (sver >= 4) {
        g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0,
                                 (int32_t)0, (int32_t)0, (int32_t)w, (int32_t)h);
    } else {
        g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_DAMAGE, NULL, sver, 0,
                                 (int32_t)0, (int32_t)0, (int32_t)w, (int32_t)h);
    }
    g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_COMMIT, NULL, sver, 0);
    g_wl.display_flush(wl_dpy);

    if (ws->win) {
        ws->win->attached_width = w;
        ws->win->attached_height = h;
    }
    ws->frame_count++;
    wsi_record_frame_time(ws);

    /* Apply deferred resize for next frame if window size changed */
    if (ws->win && (ws->win->width != ws->w || ws->win->height != ws->h))
        wsi_resize_backing(ws, ws->win->width, ws->win->height);

    return EGL_TRUE;
}

static EGLBoolean wsi_present(struct pvr_wl_surface *ws) {
    if (!ws || !ws->wdpy || !ws->wl_surf) return EGL_FALSE;
    if (ws->dmabuf_mode)
        return wsi_present_dmabuf(ws);

    /* If resize was requested from another thread or before makeCurrent */
    if (ws->win && (ws->win->width != ws->w || ws->win->height != ws->h) && ws->pending_resize) {
        /* Note: current rendered contents match old ws->w x ws->h; present then resize next */
    }

    int w = ws->w;
    int h = ws->h;
    if (w <= 0 || h <= 0 || !ws->read_buf) return EGL_FALSE;

    /* Read GPU-rendered Pbuffer framebuffer (preserving GL read/pack state) */
    int prev_align = 4, prev_rfbo = 0, prev_pbo = 0;
    if (g_pvr.glGetIntegerv) {
        g_pvr.glGetIntegerv(GL_PACK_ALIGNMENT, &prev_align);
        g_pvr.glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_rfbo);
        g_pvr.glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prev_pbo);
    }
    if (prev_rfbo != 0 && g_pvr.glBindFramebuffer)
        g_pvr.glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    if (prev_pbo != 0 && g_pvr.glBindBuffer)
        g_pvr.glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    if (prev_align != 4 && g_pvr.glPixelStorei)
        g_pvr.glPixelStorei(GL_PACK_ALIGNMENT, 4);

    g_pvr.glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, ws->read_buf);

    if (prev_align != 4 && g_pvr.glPixelStorei)
        g_pvr.glPixelStorei(GL_PACK_ALIGNMENT, prev_align);
    if (prev_pbo != 0 && g_pvr.glBindBuffer)
        g_pvr.glBindBuffer(GL_PIXEL_PACK_BUFFER, (unsigned int)prev_pbo);
    if (prev_rfbo != 0 && g_pvr.glBindFramebuffer)
        g_pvr.glBindFramebuffer(GL_READ_FRAMEBUFFER, (unsigned int)prev_rfbo);

    void *wl_dpy = ws->wdpy->wl_dpy;

    /* Pace to Wayland frame callback when swap_interval > 0 */
    if (ws->wdpy->swap_interval > 0 && ws->frame_pending) {
        for (int tries = 0; tries < 2 && ws->frame_pending; tries++)
            wsi_wait_queue_event(wl_dpy, ws->queue, 50);
    } else {
        g_wl.display_dispatch_queue_pending(wl_dpy, ws->queue);
    }

    /* Acquire free wl_shm slot */
    int idx = -1;
    for (int i = 0; i < WSI_SLOTS; i++) {
        if (!ws->slots[i].busy) { idx = i; break; }
    }
    if (idx < 0) {
        wsi_wait_queue_event(wl_dpy, ws->queue, 30);
        for (int i = 0; i < WSI_SLOTS; i++) {
            if (!ws->slots[i].busy) { idx = i; break; }
        }
    }
    if (idx < 0) idx = (int)(ws->frame_count % WSI_SLOTS);

    struct wsi_shm_slot *slot = &ws->slots[idx];
    if (!slot->data || !slot->buffer) return EGL_FALSE;

    /* Y-flip GL (bottom-left) -> Wayland (top-left); zero R/B swizzle (ABGR/XBGR8888 == GL_RGBA) */
    size_t row_bytes = (size_t)w * 4;
    uint8_t *dst = (uint8_t *)slot->data;
    const uint8_t *src = ws->read_buf + (size_t)(h - 1) * row_bytes;
    for (int y = 0; y < h; y++) {
        memcpy(dst, src, row_bytes);
        dst += row_bytes;
        src -= row_bytes;
    }

    /* Request next frame callback when vsync enabled */
    if (ws->wdpy->swap_interval > 0 && !ws->frame_pending && ws->wl_surf_wrap) {
        ws->frame_cb = g_wl.proxy_marshal_flags(
            ws->wl_surf_wrap, WL_SURFACE_FRAME, g_wl.callback_iface,
            g_wl.proxy_get_version(ws->wl_surf_wrap), 0, NULL);
        if (ws->frame_cb) {
            g_wl.proxy_add_listener(ws->frame_cb, (void (**)(void))&g_wsi_frame_listener, ws);
            ws->frame_pending = 1;
        }
    }

    slot->busy = 1;
    uint32_t sver = g_wl.proxy_get_version(ws->wl_surf);
    g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_ATTACH, NULL, sver, 0,
                             slot->buffer, (int32_t)0, (int32_t)0);
    if (sver >= 4) {
        g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0,
                                 (int32_t)0, (int32_t)0, (int32_t)w, (int32_t)h);
    } else {
        g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_DAMAGE, NULL, sver, 0,
                                 (int32_t)0, (int32_t)0, (int32_t)w, (int32_t)h);
    }
    g_wl.proxy_marshal_flags(ws->wl_surf, WL_SURFACE_COMMIT, NULL, sver, 0);
    g_wl.display_flush(wl_dpy);

    if (ws->win) {
        ws->win->attached_width = w;
        ws->win->attached_height = h;
    }
    ws->frame_count++;
    wsi_record_frame_time(ws);

    /* Apply deferred resize for next frame if window size changed */
    if (ws->win && (ws->win->width != ws->w || ws->win->height != ws->h))
        wsi_resize_backing(ws, ws->win->width, ws->win->height);

    return EGL_TRUE;
}

/* ---- Standard EGL entry points (with Wayland WSI hooks) ---- */

#define FWD_EGL(ret, name, proto, args) \
    ret name proto { \
        ensure_egl_loaded(); \
        static ret (*fn) proto = NULL; \
        if (!fn && g_h_egl) fn = dlsym(g_h_egl, #name); \
        return fn ? fn args : (ret)0; \
    }

FWD_EGL(EGLint, eglGetError, (void), ())
FWD_EGL(EGLBoolean, eglInitialize, (EGLDisplay d, EGLint *maj, EGLint *min), (d, maj, min))
FWD_EGL(EGLBoolean, eglGetConfigs, (EGLDisplay d, EGLConfig *c, EGLint sz, EGLint *n), (d, c, sz, n))
FWD_EGL(EGLBoolean, eglGetConfigAttrib, (EGLDisplay d, EGLConfig c, EGLint a, EGLint *v), (d, c, a, v))
FWD_EGL(EGLSurface, eglCreatePbufferSurface, (EGLDisplay d, EGLConfig c, const EGLint *a), (d, c, a))
FWD_EGL(EGLSurface, eglCreatePixmapSurface, (EGLDisplay d, EGLConfig c, EGLNativePixmapType p, const EGLint *a), (d, c, p, a))
FWD_EGL(EGLBoolean, eglBindAPI, (EGLenum api), (api))
FWD_EGL(EGLenum, eglQueryAPI, (void), ())
FWD_EGL(EGLBoolean, eglWaitClient, (void), ())
FWD_EGL(EGLBoolean, eglReleaseThread, (void), ())
FWD_EGL(EGLSurface, eglCreatePbufferFromClientBuffer, (EGLDisplay d, EGLenum t, EGLClientBuffer b, EGLConfig c, const EGLint *a), (d, t, b, c, a))
FWD_EGL(EGLBoolean, eglBindTexImage, (EGLDisplay d, EGLSurface s, EGLint b), (d, s, b))
FWD_EGL(EGLBoolean, eglReleaseTexImage, (EGLDisplay d, EGLSurface s, EGLint b), (d, s, b))
FWD_EGL(EGLContext, eglCreateContext, (EGLDisplay d, EGLConfig c, EGLContext s, const EGLint *a), (d, c, s, a))
FWD_EGL(EGLBoolean, eglDestroyContext, (EGLDisplay d, EGLContext c), (d, c))
FWD_EGL(EGLContext, eglGetCurrentContext, (void), ())
FWD_EGL(EGLDisplay, eglGetCurrentDisplay, (void), ())
FWD_EGL(EGLBoolean, eglQueryContext, (EGLDisplay d, EGLContext c, EGLint a, EGLint *v), (d, c, a, v))
FWD_EGL(EGLBoolean, eglWaitGL, (void), ())
FWD_EGL(EGLBoolean, eglWaitNative, (EGLint e), (e))
FWD_EGL(EGLBoolean, eglCopyBuffers, (EGLDisplay d, EGLSurface s, EGLNativePixmapType t), (d, s, t))
FWD_EGL(EGLSync, eglCreateSync, (EGLDisplay d, EGLenum t, const EGLAttrib *a), (d, t, a))
FWD_EGL(EGLBoolean, eglDestroySync, (EGLDisplay d, EGLSync s), (d, s))
FWD_EGL(EGLint, eglClientWaitSync, (EGLDisplay d, EGLSync s, EGLint f, EGLTime t), (d, s, f, t))
FWD_EGL(EGLBoolean, eglGetSyncAttrib, (EGLDisplay d, EGLSync s, EGLint a, EGLAttrib *v), (d, s, a, v))
FWD_EGL(EGLImage, eglCreateImage, (EGLDisplay d, EGLContext c, EGLenum t, EGLClientBuffer b, const EGLAttrib *a), (d, c, t, b, a))
FWD_EGL(EGLBoolean, eglDestroyImage, (EGLDisplay d, EGLImage i), (d, i))
FWD_EGL(EGLSurface, eglCreatePlatformPixmapSurface, (EGLDisplay d, EGLConfig c, void *n, const EGLAttrib *a), (d, c, n, a))
FWD_EGL(EGLBoolean, eglWaitSync, (EGLDisplay d, EGLSync s, EGLint f), (d, s, f))

EGLDisplay eglGetDisplay(EGLNativeDisplayType native_display) {
    ensure_egl_loaded();
    if (!g_pvr.eglGetDisplay) return EGL_NO_DISPLAY;
    if (native_display && is_wl_display(native_display)) {
        EGLDisplay dpy = g_pvr.eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy != EGL_NO_DISPLAY)
            register_wl_dpy(native_display, dpy);
        return dpy;
    }
    return g_pvr.eglGetDisplay(native_display);
}

EGLDisplay eglGetPlatformDisplay(EGLenum platform, void *native_display, const EGLAttrib *attrib_list) {
    ensure_egl_loaded();
    if (platform == EGL_PLATFORM_WAYLAND_KHR) {
        if (!g_pvr.eglGetDisplay) return EGL_NO_DISPLAY;
        EGLDisplay dpy = g_pvr.eglGetDisplay(EGL_DEFAULT_DISPLAY);
        if (dpy != EGL_NO_DISPLAY && native_display)
            register_wl_dpy(native_display, dpy);
        return dpy;
    }
    if (platform == EGL_PLATFORM_DEVICE_EXT ||
        platform == EGL_PLATFORM_GBM_KHR ||
        platform == EGL_PLATFORM_SURFACELESS_MESA) {
        if (!g_pvr.eglGetDisplay) return EGL_NO_DISPLAY;
        return g_pvr.eglGetDisplay(EGL_DEFAULT_DISPLAY);
    }
    if (g_pvr.eglGetPlatformDisplay)
        return g_pvr.eglGetPlatformDisplay(platform, native_display, attrib_list);
    return g_pvr.eglGetDisplay ? g_pvr.eglGetDisplay(EGL_DEFAULT_DISPLAY) : EGL_NO_DISPLAY;
}

static EGLDisplay wsi_eglGetPlatformDisplayEXT(EGLenum platform, void *native_display, const EGLint *attrib_list) {
    (void)attrib_list;
    return eglGetPlatformDisplay(platform, native_display, NULL);
}

EGLBoolean eglTerminate(EGLDisplay dpy) {
    ensure_egl_loaded();
    if (g_last_ws && g_last_ws->pvr_dpy == dpy) {
        wsi_print_stats(g_last_ws);
        g_last_ws->dt_len = 0;
    }
    pthread_mutex_lock(&g_wsi_lock);
    struct pvr_wl_dpy *wd = find_wl_dpy(dpy);
    if (wd) {
        if (wd->dmabuf) {
            g_wl.proxy_marshal_flags(wd->dmabuf, ZWP_LINUX_DMABUF_V1_DESTROY, NULL,
                                     g_wl.proxy_get_version(wd->dmabuf),
                                     WL_MARSHAL_FLAG_DESTROY);
        }
        if (wd->wl_shm) g_wl.proxy_destroy(wd->wl_shm);
        if (wd->registry) g_wl.proxy_destroy(wd->registry);
        if (wd->wl_dpy_wrap) g_wl.proxy_wrapper_destroy(wd->wl_dpy_wrap);
        if (wd->queue) g_wl.event_queue_destroy(wd->queue);
        memset(wd, 0, sizeof(*wd));
    }
    pthread_mutex_unlock(&g_wsi_lock);
    return g_pvr.eglTerminate ? g_pvr.eglTerminate(dpy) : EGL_FALSE;
}

static int pvr_hide_native_fence_sync(void) {
    static int cached = -1;
    if (cached >= 0) return cached;

    const char *env = getenv("PVR_DISABLE_NATIVE_FENCE_SYNC");
    if (env && env[0]) {
        cached = (strcmp(env, "0") != 0);
        return cached;
    }

    /*
     * Inside Chromium's sandboxed GPU child process, eglQueryString() runs
     * before InitializeSandbox() (so open("/dev/pvr_sync") still succeeds),
     * while libsrv_um.so's PVRFDSyncOpen() opens /dev/pvr_sync lazily on the
     * first EGL_ANDROID_native_fence_sync call after seccomp activates and
     * fails with EACCES -> eglDupNativeFenceFDANDROID() = -1 -> exit_code=5.
     * Hide EGL_ANDROID_native_fence_sync only for Chromium's sandboxed GPU
     * process so it uses EGL_KHR_fence_sync, leaving keel and all other
     * unsandboxed callers untouched.
     */
    int fd = open("/proc/self/cmdline", O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        cached = 0;
        return 0;
    }
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) {
        cached = 0;
        return 0;
    }
    buf[n] = '\0';

    const char *argv0 = buf;
    const char *base = strrchr(argv0, '/');
    base = base ? (base + 1) : argv0;
    if (strcmp(base, "chromium") != 0 &&
        strcmp(base, "chromium-browser") != 0 &&
        strcmp(base, "chrome") != 0) {
        cached = 0;
        return 0;
    }

    int is_gpu = 0;
    int sandbox_off = 0;
    ssize_t pos = 0;
    while (pos < n) {
        const char *arg = buf + pos;
        if (strcmp(arg, "--type=gpu-process") == 0)
            is_gpu = 1;
        else if (strcmp(arg, "--no-sandbox") == 0 ||
                 strcmp(arg, "--disable-gpu-sandbox") == 0)
            sandbox_off = 1;
        pos += (ssize_t)strlen(arg) + 1;
    }
    cached = (is_gpu && !sandbox_off) ? 1 : 0;
    return cached;
}

static const char *pvr_strip_egl_ext(const char *exts, const char *tok) {
    if (!exts || !tok || !tok[0]) return exts;
    size_t tlen = strlen(tok);
    const char *p = exts;
    while ((p = strstr(p, tok)) != NULL) {
        int left_ok = (p == exts || p[-1] == ' ');
        int right_ok = (p[tlen] == '\0' || p[tlen] == ' ');
        if (left_ok && right_ok) break;
        p += tlen;
    }
    if (!p) return exts;

    static char filtered[2048];
    size_t pre = (size_t)(p - exts);
    const char *after = p + tlen;
    if (pre > 0 && exts[pre - 1] == ' ' && *after == ' ')
        pre--;
    else if (pre == 0 && *after == ' ')
        after++;
    else if (pre > 0 && exts[pre - 1] == ' ' && *after == '\0')
        pre--;

    size_t alen = strlen(after);
    if (pre + alen + 1 > sizeof(filtered))
        return exts;
    memcpy(filtered, exts, pre);
    memcpy(filtered + pre, after, alen + 1);
    return filtered;
}

const char *eglQueryString(EGLDisplay dpy, EGLint name) {
    ensure_egl_loaded();
    const char *base = g_pvr.eglQueryString ? g_pvr.eglQueryString(dpy, name) : NULL;
    if (dpy == EGL_NO_DISPLAY && name == EGL_EXTENSIONS) {
        static char ext_buf[1024];
        snprintf(ext_buf, sizeof(ext_buf),
                 "%s%sEGL_KHR_platform_wayland EGL_EXT_platform_wayland "
                 "EGL_EXT_device_base EGL_EXT_device_enumeration "
                 "EGL_EXT_device_query EGL_EXT_platform_device",
                 base ? base : "", (base && base[0]) ? " " : "");
        return ext_buf;
    }
    if (dpy != EGL_NO_DISPLAY && name == EGL_EXTENSIONS && pvr_hide_native_fence_sync())
        return pvr_strip_egl_ext(base, "EGL_ANDROID_native_fence_sync");
    return base;
}

EGLBoolean eglChooseConfig(EGLDisplay dpy, const EGLint *attrib_list,
                           EGLConfig *configs, EGLint config_size, EGLint *num_config) {
    ensure_egl_loaded();
    if (!g_pvr.eglChooseConfig) return EGL_FALSE;

    pthread_mutex_lock(&g_wsi_lock);
    int is_wl = (find_wl_dpy(dpy) != NULL);
    pthread_mutex_unlock(&g_wsi_lock);

    if (!is_wl)
        return g_pvr.eglChooseConfig(dpy, attrib_list, configs, config_size, num_config);

    /* Ensure chosen configs support PBUFFER_BIT so backing Pbuffers always succeed */
    EGLint mod[128];
    int n = 0;
    int saw_surface_type = 0;
    if (attrib_list) {
        for (int i = 0; attrib_list[i] != EGL_NONE && n < 122; i += 2) {
            EGLint k = attrib_list[i];
            EGLint v = attrib_list[i + 1];
            if (k == EGL_SURFACE_TYPE) {
                saw_surface_type = 1;
                if (v & EGL_WINDOW_BIT) v |= EGL_PBUFFER_BIT;
            }
            mod[n++] = k;
            mod[n++] = v;
        }
    }
    if (!saw_surface_type) {
        mod[n++] = EGL_SURFACE_TYPE;
        mod[n++] = EGL_WINDOW_BIT | EGL_PBUFFER_BIT;
    }
    mod[n++] = EGL_NONE;
    return g_pvr.eglChooseConfig(dpy, mod, configs, config_size, num_config);
}

EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config,
                                  EGLNativeWindowType win_arg, const EGLint *attrib_list) {
    ensure_egl_loaded();
    pthread_mutex_lock(&g_wsi_lock);
    struct pvr_wl_dpy *wd = find_wl_dpy(dpy);
    pthread_mutex_unlock(&g_wsi_lock);

    if (!wd) {
        return g_pvr.eglCreateWindowSurface
                   ? g_pvr.eglCreateWindowSurface(dpy, config, win_arg, attrib_list)
                   : EGL_NO_SURFACE;
    }

    struct wl_egl_window *win = (struct wl_egl_window *)win_arg;
    if (!win || !win->surface || !wd->wl_shm) {
        fprintf(stderr, "[pvr-wsi] invalid wl_egl_window=%p or missing wl_shm=%p\n",
                (void *)win, wd->wl_shm);
        return EGL_NO_SURFACE;
    }

    int w = win->width > 0 ? win->width : 1;
    int h = win->height > 0 ? win->height : 1;

    struct pvr_wl_surface *ws = calloc(1, sizeof(*ws));
    if (!ws) return EGL_NO_SURFACE;
    ws->heap_fd = -1;
    for (int i = 0; i < WSI_SLOTS; i++) {
        ws->slots[i].fd = -1;
        ws->dslots[i].fd = -1;
    }

    ws->magic = PVR_WL_SURF_MAGIC;
    ws->wdpy = wd;
    ws->pvr_dpy = dpy;
    ws->cfg = config;
    ws->win = win;
    ws->wl_surf = win->surface;
    int want_alpha = getenv("PVR_WSI_ALPHA") ? 1 : 0;
    ws->shm_fmt = want_alpha ? WL_SHM_FORMAT_ABGR8888 : WL_SHM_FORMAT_XBGR8888;
    if (want_alpha) {
        if (wd->dmabuf_fmt_mask & (1U << 1)) ws->dmabuf_fmt = DRM_FORMAT_ABGR8888;
        else if (wd->dmabuf_fmt_mask & (1U << 3)) ws->dmabuf_fmt = DRM_FORMAT_ARGB8888;
        else ws->dmabuf_fmt = DRM_FORMAT_ABGR8888;
    } else {
        if (wd->dmabuf_fmt_mask & (1U << 0)) ws->dmabuf_fmt = DRM_FORMAT_XBGR8888;
        else if (wd->dmabuf_fmt_mask & (1U << 2)) ws->dmabuf_fmt = DRM_FORMAT_XRGB8888;
        else ws->dmabuf_fmt = DRM_FORMAT_XBGR8888;
    }
    ws->queue = g_wl.display_create_queue(wd->wl_dpy);
    ws->wl_surf_wrap = g_wl.proxy_create_wrapper(ws->wl_surf);
    g_wl.proxy_set_queue(ws->wl_surf_wrap, ws->queue);
    ws->wl_shm_wrap = g_wl.proxy_create_wrapper(wd->wl_shm);
    g_wl.proxy_set_queue(ws->wl_shm_wrap, ws->queue);
    if (wd->dmabuf) {
        ws->dmabuf_wrap = g_wl.proxy_create_wrapper(wd->dmabuf);
        g_wl.proxy_set_queue(ws->dmabuf_wrap, ws->queue);
    }

    if (wsi_resize_backing(ws, w, h) != 0) {
        wsi_free_dmabuf_slots(ws);
        wsi_free_shm_slots(ws);
        free(ws->read_buf);
        if (ws->heap_fd >= 0) close(ws->heap_fd);
        if (ws->dmabuf_wrap) g_wl.proxy_wrapper_destroy(ws->dmabuf_wrap);
        if (ws->wl_surf_wrap) g_wl.proxy_wrapper_destroy(ws->wl_surf_wrap);
        if (ws->wl_shm_wrap) g_wl.proxy_wrapper_destroy(ws->wl_shm_wrap);
        if (ws->queue) g_wl.event_queue_destroy(ws->queue);
        free(ws);
        return EGL_NO_SURFACE;
    }

    win->driver_private = ws;
    win->resize_callback = wsi_resize_cb;
    win->destroy_window_callback = wsi_destroy_cb;
    win->attached_width = w;
    win->attached_height = h;
    g_last_ws = ws;

    if (wsi_log_enabled()) {
        fprintf(stderr, "[pvr-wsi] created Wayland EGLSurface %p (%dx%d, wl_surface=%p, pbuf=%p, transport=%s fmt=0x%x)\n",
                (void *)ws, w, h, ws->wl_surf, ws->pbuffer,
                ws->dmabuf_mode ? "zwp_linux_dmabuf_v1" : "wl_shm",
                ws->dmabuf_mode ? ws->dmabuf_fmt : ws->shm_fmt);
    }
    return (EGLSurface)ws;
}

EGLSurface eglCreatePlatformWindowSurface(EGLDisplay dpy, EGLConfig config,
                                          void *native_window, const EGLAttrib *attrib_list) {
    (void)attrib_list;
    pthread_mutex_lock(&g_wsi_lock);
    int is_wl = (find_wl_dpy(dpy) != NULL);
    pthread_mutex_unlock(&g_wsi_lock);
    if (is_wl)
        return eglCreateWindowSurface(dpy, config, (EGLNativeWindowType)native_window, NULL);
    return g_pvr.eglCreatePlatformWindowSurface
               ? g_pvr.eglCreatePlatformWindowSurface(dpy, config, native_window, attrib_list)
               : EGL_NO_SURFACE;
}

static EGLSurface wsi_eglCreatePlatformWindowSurfaceEXT(EGLDisplay dpy, EGLConfig config,
                                                        void *native_window, const EGLint *attrib_list) {
    (void)attrib_list;
    return eglCreatePlatformWindowSurface(dpy, config, native_window, NULL);
}

EGLBoolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface) {
    ensure_egl_loaded();
    struct pvr_wl_surface *ws = as_wl_surface(surface);
    if (!ws)
        return g_pvr.eglDestroySurface ? g_pvr.eglDestroySurface(dpy, surface) : EGL_FALSE;

    if (ws->win && ws->win->driver_private == ws) {
        ws->win->driver_private = NULL;
        ws->win->resize_callback = NULL;
        ws->win->destroy_window_callback = NULL;
    }
    if (ws->frame_cb) {
        g_wl.proxy_destroy(ws->frame_cb);
        ws->frame_cb = NULL;
    }
    wsi_print_stats(ws);
    free(ws->dt_ms);
    ws->dt_ms = NULL;
    if (g_last_ws == ws) g_last_ws = NULL;
    wsi_free_dmabuf_slots(ws);
    wsi_free_shm_slots(ws);
    free(ws->read_buf);
    if (ws->heap_fd >= 0) close(ws->heap_fd);
    if (ws->dmabuf_wrap) g_wl.proxy_wrapper_destroy(ws->dmabuf_wrap);
    if (ws->wl_surf_wrap) g_wl.proxy_wrapper_destroy(ws->wl_surf_wrap);
    if (ws->wl_shm_wrap) g_wl.proxy_wrapper_destroy(ws->wl_shm_wrap);
    if (ws->queue) g_wl.event_queue_destroy(ws->queue);
    EGLBoolean ret = EGL_TRUE;
    if (ws->pbuffer != EGL_NO_SURFACE && g_pvr.eglDestroySurface)
        ret = g_pvr.eglDestroySurface(dpy, ws->pbuffer);
    ws->magic = 0;
    free(ws);
    return ret;
}

EGLBoolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint *value) {
    ensure_egl_loaded();
    struct pvr_wl_surface *ws = as_wl_surface(surface);
    if (ws) {
        if (attribute == EGL_WIDTH && value) {
            *value = ws->win ? ws->win->width : ws->w;
            return EGL_TRUE;
        }
        if (attribute == EGL_HEIGHT && value) {
            *value = ws->win ? ws->win->height : ws->h;
            return EGL_TRUE;
        }
        surface = ws->pbuffer;
    }
    return g_pvr.eglQuerySurface ? g_pvr.eglQuerySurface(dpy, surface, attribute, value) : EGL_FALSE;
}

EGLBoolean eglSurfaceAttrib(EGLDisplay dpy, EGLSurface surface, EGLint attribute, EGLint value) {
    ensure_egl_loaded();
    struct pvr_wl_surface *ws = as_wl_surface(surface);
    if (ws) surface = ws->pbuffer;
    return g_pvr.eglSurfaceAttrib ? g_pvr.eglSurfaceAttrib(dpy, surface, attribute, value) : EGL_FALSE;
}

EGLBoolean eglSwapInterval(EGLDisplay dpy, EGLint interval) {
    ensure_egl_loaded();
    pthread_mutex_lock(&g_wsi_lock);
    struct pvr_wl_dpy *wd = find_wl_dpy(dpy);
    if (wd) wd->swap_interval = interval;
    pthread_mutex_unlock(&g_wsi_lock);
    if (wd) return EGL_TRUE;
    return g_pvr.eglSwapInterval ? g_pvr.eglSwapInterval(dpy, interval) : EGL_FALSE;
}

EGLBoolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx) {
    ensure_egl_loaded();
    struct pvr_wl_surface *wdraw = as_wl_surface(draw);
    struct pvr_wl_surface *wread = as_wl_surface(read);
    if (wdraw && wdraw->win && (wdraw->win->width != wdraw->w || wdraw->win->height != wdraw->h))
        wsi_resize_backing(wdraw, wdraw->win->width, wdraw->win->height);
    if (wread && wread != wdraw && wread->win && (wread->win->width != wread->w || wread->win->height != wread->h))
        wsi_resize_backing(wread, wread->win->width, wread->win->height);

    EGLSurface p_draw = wdraw ? wdraw->pbuffer : draw;
    EGLSurface p_read = wread ? wread->pbuffer : read;
    EGLBoolean ok = g_pvr.eglMakeCurrent ? g_pvr.eglMakeCurrent(dpy, p_draw, p_read, ctx) : EGL_FALSE;
    if (ok) {
        g_tls_draw_surf = draw;
        g_tls_read_surf = read;
    }
    return ok;
}

EGLSurface eglGetCurrentSurface(EGLint readdraw) {
    ensure_egl_loaded();
    if (readdraw == EGL_DRAW && g_tls_draw_surf != EGL_NO_SURFACE)
        return g_tls_draw_surf;
    if (readdraw == EGL_READ && g_tls_read_surf != EGL_NO_SURFACE)
        return g_tls_read_surf;
    return g_pvr.eglGetCurrentSurface ? g_pvr.eglGetCurrentSurface(readdraw) : EGL_NO_SURFACE;
}

EGLBoolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface) {
    ensure_egl_loaded();
    struct pvr_wl_surface *ws = as_wl_surface(surface);
    if (ws) return wsi_present(ws);
    return g_pvr.eglSwapBuffers ? g_pvr.eglSwapBuffers(dpy, surface) : EGL_FALSE;
}

static EGLBoolean wsi_eglSwapBuffersWithDamage(EGLDisplay dpy, EGLSurface surface,
                                               const EGLint *rects, EGLint n_rects) {
    (void)rects; (void)n_rects;
    return eglSwapBuffers(dpy, surface);
}

__eglMustCastToProperFunctionPointerType eglGetProcAddress(const char *procname) {
    ensure_egl_loaded();
    if (!procname) return NULL;

    /* Intercept wrapped WSI entry points so glad/epoxy/glmark2 never bypass us */
    if (strcmp(procname, "eglGetDisplay") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglGetDisplay;
    if (strcmp(procname, "eglGetPlatformDisplay") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglGetPlatformDisplay;
    if (strcmp(procname, "eglGetPlatformDisplayEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)wsi_eglGetPlatformDisplayEXT;
    if (strcmp(procname, "eglTerminate") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglTerminate;
    if (strcmp(procname, "eglQueryString") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQueryString;
    if (strcmp(procname, "eglChooseConfig") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglChooseConfig;
    if (strcmp(procname, "eglCreateWindowSurface") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglCreateWindowSurface;
    if (strcmp(procname, "eglCreatePlatformWindowSurface") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglCreatePlatformWindowSurface;
    if (strcmp(procname, "eglCreatePlatformWindowSurfaceEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)wsi_eglCreatePlatformWindowSurfaceEXT;
    if (strcmp(procname, "eglDestroySurface") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglDestroySurface;
    if (strcmp(procname, "eglQuerySurface") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQuerySurface;
    if (strcmp(procname, "eglSurfaceAttrib") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglSurfaceAttrib;
    if (strcmp(procname, "eglSwapInterval") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglSwapInterval;
    if (strcmp(procname, "eglMakeCurrent") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglMakeCurrent;
    if (strcmp(procname, "eglGetCurrentSurface") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglGetCurrentSurface;
    if (strcmp(procname, "eglSwapBuffers") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglSwapBuffers;
    if (strcmp(procname, "eglSwapBuffersWithDamageKHR") == 0 ||
        strcmp(procname, "eglSwapBuffersWithDamageEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)wsi_eglSwapBuffersWithDamage;
    if (strcmp(procname, "eglQueryDevicesEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQueryDevicesEXT;
    if (strcmp(procname, "eglQueryDeviceAttribEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQueryDeviceAttribEXT;
    if (strcmp(procname, "eglQueryDeviceStringEXT") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQueryDeviceStringEXT;
    if (strcmp(procname, "eglQueryDisplayAttribEXT") == 0 ||
        strcmp(procname, "eglQueryDisplayAttribKHR") == 0)
        return (__eglMustCastToProperFunctionPointerType)eglQueryDisplayAttribEXT;

    __eglMustCastToProperFunctionPointerType p =
        g_pvr.eglGetProcAddress ? g_pvr.eglGetProcAddress(procname) : NULL;
    if (!p && g_h_gles)
        p = (__eglMustCastToProperFunctionPointerType)dlsym(g_h_gles, procname);
    return p;
}
