#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR 1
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
#include <unistd.h>
#include <vulkan/vk_icd.h>
#include <vulkan/vulkan.h>

/*
 * Khronos Vulkan ICD v5 bridge + zero-copy Wayland WSI (VK_KHR_surface,
 * VK_KHR_wayland_surface, VK_KHR_swapchain) for PowerVR DDK 1.15@6133110
 * (MT6855 / IMG BXM-8-256).
 *
 * Stock Android vulkan.mtk.so (hwvulkan HAL vk0) intentionally omits WSI
 * extensions (Android's libvulkan implements WSI over VK_ANDROID_native_buffer),
 * while natively implementing VK_KHR_external_memory_fd and
 * VK_EXT_external_memory_dma_buf.
 *
 * This ICD wrapper bridges those extensions to Wayland zwp_linux_dmabuf_v1:
 *   /dev/dma_heap/system -> VkImportMemoryFdInfoKHR(DMA_BUF_BIT_EXT) ->
 *   linear VkImage -> zwp_linux_buffer_params_v1.create_immed -> keel (GLES2).
 */

/* ---- Android hwvulkan.h minimal ABI matching vendor_a vulkan.mtk.so ---- */
struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char *id;
    const char *name;
    const char *author;
    struct { int (*open)(const struct hw_module_t *, const char *, void **); } *methods;
    void *dso;
    uint64_t reserved[4];
};

struct hwvulkan_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t *module;
    uint64_t reserved[12];
    int (*close)(void *);
    VkResult (*EnumerateInstanceExtensionProperties)(const char *, uint32_t *, VkExtensionProperties *);
    VkResult (*CreateInstance)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *);
    PFN_vkVoidFunction (*GetInstanceProcAddr)(VkInstance, const char *);
};

/* ---- Minimal Wayland client ABI + zwp_linux_dmabuf_v1 (dlopen'd at runtime) ---- */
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

#define WL_MARSHAL_FLAG_DESTROY                 1U
#define WL_DISPLAY_GET_REGISTRY                 1U
#define WL_REGISTRY_BIND                        0U
#define WL_BUFFER_DESTROY                       0U
#define WL_SURFACE_ATTACH                       1U
#define WL_SURFACE_DAMAGE                       2U
#define WL_SURFACE_FRAME                        3U
#define WL_SURFACE_COMMIT                       6U
#define WL_SURFACE_DAMAGE_BUFFER                9U
#define ZWP_LINUX_DMABUF_V1_DESTROY             0U
#define ZWP_LINUX_DMABUF_V1_CREATE_PARAMS       1U
#define ZWP_LINUX_BUFFER_PARAMS_V1_DESTROY      0U
#define ZWP_LINUX_BUFFER_PARAMS_V1_ADD          1U
#define ZWP_LINUX_BUFFER_PARAMS_V1_CREATE_IMMED 3U

#define DRM_FORMAT_ARGB8888 0x34325241U
#define DRM_FORMAT_XRGB8888 0x34325258U
#define DRM_FORMAT_ABGR8888 0x34324241U
#define DRM_FORMAT_XBGR8888 0x34324258U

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
struct zwp_linux_dmabuf_v1_listener {
    void (*format)(void *data, void *dmabuf, uint32_t format);
    void (*modifier)(void *data, void *dmabuf, uint32_t format,
                     uint32_t modifier_hi, uint32_t modifier_lo);
};

static const struct wl_interface g_vk_zwp_params_iface;
static const struct wl_interface *g_vk_dmabuf_params_types[] = { &g_vk_zwp_params_iface };
static const struct wl_interface *g_vk_null_types[] = { NULL, NULL, NULL, NULL, NULL, NULL };
static const struct wl_interface *g_vk_create_immed_types[] = { NULL, NULL, NULL, NULL, NULL };
static const struct wl_interface *g_vk_created_types[] = { NULL };

static const struct wl_message g_vk_dmabuf_reqs[] = {
    { "destroy", "", g_vk_null_types },
    { "create_params", "n", g_vk_dmabuf_params_types },
};
static const struct wl_message g_vk_dmabuf_evts[] = {
    { "format", "u", g_vk_null_types },
    { "modifier", "3uuu", g_vk_null_types },
};
static const struct wl_interface g_vk_zwp_dmabuf_iface = {
    "zwp_linux_dmabuf_v1", 3, 2, g_vk_dmabuf_reqs, 2, g_vk_dmabuf_evts,
};
static const struct wl_message g_vk_params_reqs[] = {
    { "destroy", "", g_vk_null_types },
    { "add", "huuuuu", g_vk_null_types },
    { "create", "iiuu", g_vk_null_types },
    { "create_immed", "2niiuu", g_vk_create_immed_types },
};
static const struct wl_message g_vk_params_evts[] = {
    { "created", "n", g_vk_created_types },
    { "failed", "", g_vk_null_types },
};
static const struct wl_interface g_vk_zwp_params_iface = {
    "zwp_linux_buffer_params_v1", 3, 4, g_vk_params_reqs, 2, g_vk_params_evts,
};

static struct {
    int loaded;
    int ok;
    const struct wl_interface *registry_iface;
    const struct wl_interface *buffer_iface;
    const struct wl_interface *callback_iface;
    void *(*display_create_queue)(void *);
    void (*event_queue_destroy)(void *);
    int (*display_get_fd)(void *);
    int (*display_dispatch_queue_pending)(void *, void *);
    int (*display_roundtrip_queue)(void *, void *);
    int (*display_prepare_read_queue)(void *, void *);
    void (*display_cancel_read)(void *);
    int (*display_read_events)(void *);
    int (*display_flush)(void *);
    void *(*proxy_create_wrapper)(void *);
    void (*proxy_wrapper_destroy)(void *);
    void (*proxy_set_queue)(void *, void *);
    int (*proxy_add_listener)(void *, void (**)(void), void *);
    void *(*proxy_marshal_flags)(void *, uint32_t, const struct wl_interface *,
                                 uint32_t, uint32_t, ...);
    void (*proxy_destroy)(void *);
    uint32_t (*proxy_get_version)(void *);
} g_wl;

static int ensure_wl(void) {
    if (g_wl.loaded) return g_wl.ok;
    g_wl.loaded = 1;
    void *h = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (!h) h = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_GLOBAL);
    if (!h) return 0;

    g_wl.registry_iface                 = dlsym(h, "wl_registry_interface");
    g_wl.buffer_iface                   = dlsym(h, "wl_buffer_interface");
    g_wl.callback_iface                 = dlsym(h, "wl_callback_interface");
    g_wl.display_create_queue           = dlsym(h, "wl_display_create_queue");
    g_wl.event_queue_destroy            = dlsym(h, "wl_event_queue_destroy");
    g_wl.display_get_fd                 = dlsym(h, "wl_display_get_fd");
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

    g_wl.ok = (g_wl.registry_iface && g_wl.buffer_iface && g_wl.callback_iface &&
               g_wl.display_create_queue && g_wl.proxy_marshal_flags &&
               g_wl.proxy_create_wrapper && g_wl.proxy_add_listener);
    if (g_wl.buffer_iface) {
        g_vk_create_immed_types[0] = g_wl.buffer_iface;
        g_vk_created_types[0] = g_wl.buffer_iface;
    }
    return g_wl.ok;
}

/* ---- Underlying hwvulkan HAL + instance/device bookkeeping ---- */
static struct hwvulkan_device_t *g_vkdev = NULL;
static pthread_mutex_t g_vk_lock = PTHREAD_MUTEX_INITIALIZER;

#define MAX_INSTS 16
#define MAX_DEVS  16
#define MAX_SWAP_IMAGES 4

struct icd_inst_rec {
    int in_use;
    VkInstance inst;
    PFN_vkEnumerateDeviceExtensionProperties EnumDevExts;
    PFN_vkCreateDevice CreateDevice;
    PFN_vkDestroyInstance DestroyInstance;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkGetPhysicalDeviceMemoryProperties GetPDMemProps;
};

struct icd_dev_rec {
    int in_use;
    VkDevice dev;
    VkPhysicalDevice phys;
    VkInstance inst;
    VkQueue queue0;
    PFN_vkGetDeviceProcAddr GetDeviceProcAddr;
    PFN_vkDestroyDevice DestroyDevice;
    PFN_vkGetDeviceQueue GetDeviceQueue;
    PFN_vkDeviceWaitIdle DeviceWaitIdle;
    PFN_vkQueueWaitIdle QueueWaitIdle;
    PFN_vkQueueSubmit QueueSubmit;
    PFN_vkCreateImage CreateImage;
    PFN_vkDestroyImage DestroyImage;
    PFN_vkGetImageMemoryRequirements GetImageMemReqs;
    PFN_vkGetImageSubresourceLayout GetImageSubresLayout;
    PFN_vkAllocateMemory AllocateMemory;
    PFN_vkFreeMemory FreeMemory;
    PFN_vkBindImageMemory BindImageMemory;
    PFN_vkGetMemoryFdPropertiesKHR GetMemoryFdProps;
};

static struct icd_inst_rec g_insts[MAX_INSTS];
static struct icd_dev_rec g_devs[MAX_DEVS];
static VkInstance g_last_inst = VK_NULL_HANDLE;

static int ensure_vkdev(void) {
    if (g_vkdev) return 0;
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    char path[512];
    snprintf(path, sizeof(path), "%s/hw/vulkan.mtk.so", root);
    void *h = dlopen(path, RTLD_NOW | RTLD_DEEPBIND);
    if (!h) {
        fprintf(stderr, "[pvr-vk-icd] dlopen(%s) failed: %s\n", path, dlerror());
        return -1;
    }
    struct hw_module_t *mod = dlsym(h, "HMI");
    if (!mod || !mod->methods || !mod->methods->open) return -1;
    if (mod->methods->open(mod, "vk0", (void **)&g_vkdev) != 0 || !g_vkdev)
        return -1;
    return 0;
}

static struct icd_inst_rec *find_inst(VkInstance inst) {
    for (int i = 0; i < MAX_INSTS; i++)
        if (g_insts[i].in_use && g_insts[i].inst == inst)
            return &g_insts[i];
    if (g_last_inst) {
        for (int i = 0; i < MAX_INSTS; i++)
            if (g_insts[i].in_use && g_insts[i].inst == g_last_inst)
                return &g_insts[i];
    }
    return NULL;
}

static struct icd_dev_rec *find_dev(VkDevice dev) {
    for (int i = 0; i < MAX_DEVS; i++)
        if (g_devs[i].in_use && g_devs[i].dev == dev)
            return &g_devs[i];
    return NULL;
}

static struct icd_dev_rec *find_dev_by_queue(VkQueue q) {
    for (int i = 0; i < MAX_DEVS; i++)
        if (g_devs[i].in_use && g_devs[i].queue0 == q)
            return &g_devs[i];
    for (int i = 0; i < MAX_DEVS; i++)
        if (g_devs[i].in_use)
            return &g_devs[i];
    return NULL;
}

/* ---- Wayland Swapchain State ---- */
struct vk_wsi_slot {
    VkImage image;
    VkDeviceMemory mem;
    int fd;
    uint32_t stride;
    uint32_t offset;
    void *wl_buffer;
    int busy;
};

struct vk_wsi_swapchain {
    struct icd_dev_rec *drec;
    void *wl_dpy;
    void *wl_surf;
    void *queue;
    void *wl_dpy_wrap;
    void *wl_surf_wrap;
    void *registry;
    void *dmabuf;
    void *frame_cb;
    int frame_pending;
    int heap_fd;
    uint32_t width;
    uint32_t height;
    VkPresentModeKHR present_mode;
    uint32_t image_count;
    uint64_t present_count;
    struct vk_wsi_slot slots[MAX_SWAP_IMAGES];
};

static void vk_dmabuf_fmt_noop(void *d, void *dm, uint32_t f) { (void)d; (void)dm; (void)f; }
static void vk_dmabuf_mod_noop(void *d, void *dm, uint32_t f, uint32_t hi, uint32_t lo) {
    (void)d; (void)dm; (void)f; (void)hi; (void)lo;
}
static const struct zwp_linux_dmabuf_v1_listener g_vk_dmabuf_listener = {
    .format = vk_dmabuf_fmt_noop,
    .modifier = vk_dmabuf_mod_noop,
};

static void vk_reg_global(void *data, void *registry, uint32_t name,
                          const char *iface, uint32_t version) {
    struct vk_wsi_swapchain *sc = (struct vk_wsi_swapchain *)data;
    if (strcmp(iface, "zwp_linux_dmabuf_v1") == 0 && !sc->dmabuf && version >= 2) {
        uint32_t ver = version < 3 ? version : 3;
        sc->dmabuf = g_wl.proxy_marshal_flags(
            registry, WL_REGISTRY_BIND, &g_vk_zwp_dmabuf_iface, ver, 0,
            name, g_vk_zwp_dmabuf_iface.name, ver, NULL);
        if (sc->dmabuf)
            g_wl.proxy_add_listener(sc->dmabuf, (void (**)(void))&g_vk_dmabuf_listener, sc);
    }
}
static void vk_reg_global_remove(void *d, void *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener g_vk_reg_listener = {
    .global = vk_reg_global,
    .global_remove = vk_reg_global_remove,
};

static void vk_buf_release(void *data, void *wl_buffer) {
    (void)wl_buffer;
    struct vk_wsi_slot *s = (struct vk_wsi_slot *)data;
    if (s) s->busy = 0;
}
static const struct wl_buffer_listener g_vk_buf_listener = {
    .release = vk_buf_release,
};

static void vk_frame_done(void *data, void *wl_callback, uint32_t cb_data) {
    (void)cb_data;
    struct vk_wsi_swapchain *sc = (struct vk_wsi_swapchain *)data;
    if (wl_callback) g_wl.proxy_destroy(wl_callback);
    if (sc) {
        if (sc->frame_cb == wl_callback) sc->frame_cb = NULL;
        sc->frame_pending = 0;
    }
}
static const struct wl_callback_listener g_vk_frame_listener = {
    .done = vk_frame_done,
};

static void vk_wl_wait_event(void *wl_dpy, void *queue, int timeout_ms) {
    while (g_wl.display_prepare_read_queue(wl_dpy, queue) != 0) {
        g_wl.display_dispatch_queue_pending(wl_dpy, queue);
        return;
    }
    g_wl.display_flush(wl_dpy);
    struct pollfd pfd = { .fd = g_wl.display_get_fd(wl_dpy), .events = POLLIN };
    if (poll(&pfd, 1, timeout_ms) > 0) {
        g_wl.display_read_events(wl_dpy);
        g_wl.display_dispatch_queue_pending(wl_dpy, queue);
    } else {
        g_wl.display_cancel_read(wl_dpy);
    }
}

static uint32_t vk_format_to_drm_fourcc(VkFormat fmt, VkCompositeAlphaFlagBitsKHR alpha) {
    int opaque = (alpha == VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR);
    switch (fmt) {
    case VK_FORMAT_B8G8R8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_SRGB:
        return opaque ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_ARGB8888;
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_R8G8B8A8_SRGB:
    default:
        return opaque ? DRM_FORMAT_XBGR8888 : DRM_FORMAT_ABGR8888;
    }
}

/* ---- WSI Surface Entry Points ---- */
static VkResult icd_CreateWaylandSurfaceKHR(VkInstance instance,
                                            const VkWaylandSurfaceCreateInfoKHR *pCreateInfo,
                                            const VkAllocationCallbacks *pAllocator,
                                            VkSurfaceKHR *pSurface) {
    (void)instance; (void)pAllocator;
    if (!pCreateInfo || !pSurface) return VK_ERROR_INITIALIZATION_FAILED;
    VkIcdSurfaceWayland *surf = calloc(1, sizeof(*surf));
    if (!surf) return VK_ERROR_OUT_OF_HOST_MEMORY;
    surf->base.platform = VK_ICD_WSI_PLATFORM_WAYLAND;
    surf->display = pCreateInfo->display;
    surf->surface = pCreateInfo->surface;
    *pSurface = (VkSurfaceKHR)(uintptr_t)surf;
    return VK_SUCCESS;
}

static void icd_DestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                                  const VkAllocationCallbacks *pAllocator) {
    (void)instance; (void)pAllocator;
    free((void *)(uintptr_t)surface);
}

static VkBool32 icd_GetPhysicalDeviceWaylandPresentationSupportKHR(VkPhysicalDevice pd,
                                                                   uint32_t queueFamilyIndex,
                                                                   struct wl_display *display) {
    (void)pd; (void)queueFamilyIndex; (void)display;
    return VK_TRUE;
}

static VkResult icd_GetPhysicalDeviceSurfaceSupportKHR(VkPhysicalDevice pd,
                                                       uint32_t queueFamilyIndex,
                                                       VkSurfaceKHR surface,
                                                       VkBool32 *pSupported) {
    (void)pd; (void)queueFamilyIndex; (void)surface;
    if (pSupported) *pSupported = VK_TRUE;
    return VK_SUCCESS;
}

static VkResult icd_GetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice pd,
                                                            VkSurfaceKHR surface,
                                                            VkSurfaceCapabilitiesKHR *caps) {
    (void)pd; (void)surface;
    if (!caps) return VK_ERROR_INITIALIZATION_FAILED;
    memset(caps, 0, sizeof(*caps));
    caps->minImageCount = 2;
    caps->maxImageCount = MAX_SWAP_IMAGES;
    caps->currentExtent.width = 0xFFFFFFFFU;
    caps->currentExtent.height = 0xFFFFFFFFU;
    caps->minImageExtent.width = 1;
    caps->minImageExtent.height = 1;
    caps->maxImageExtent.width = 4096;
    caps->maxImageExtent.height = 4096;
    caps->maxImageArrayLayers = 1;
    caps->supportedTransforms = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    caps->supportedCompositeAlpha =
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR | VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR;
    caps->supportedUsageFlags =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
        VK_IMAGE_USAGE_TRANSFER_DST_BIT |
        VK_IMAGE_USAGE_SAMPLED_BIT;
    return VK_SUCCESS;
}

static VkResult icd_GetPhysicalDeviceSurfaceFormatsKHR(VkPhysicalDevice pd,
                                                       VkSurfaceKHR surface,
                                                       uint32_t *pCount,
                                                       VkSurfaceFormatKHR *pFormats) {
    (void)pd; (void)surface;
    static const VkSurfaceFormatKHR kFmts[] = {
        { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        { VK_FORMAT_B8G8R8A8_SRGB,  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        { VK_FORMAT_R8G8B8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
        { VK_FORMAT_R8G8B8A8_SRGB,  VK_COLOR_SPACE_SRGB_NONLINEAR_KHR },
    };
    const uint32_t n = (uint32_t)(sizeof(kFmts) / sizeof(kFmts[0]));
    if (!pFormats) {
        *pCount = n;
        return VK_SUCCESS;
    }
    uint32_t copy = *pCount < n ? *pCount : n;
    memcpy(pFormats, kFmts, copy * sizeof(kFmts[0]));
    *pCount = copy;
    return copy < n ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult icd_GetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice pd,
                                                            VkSurfaceKHR surface,
                                                            uint32_t *pCount,
                                                            VkPresentModeKHR *pModes) {
    (void)pd; (void)surface;
    static const VkPresentModeKHR kModes[] = {
        VK_PRESENT_MODE_FIFO_KHR,
        VK_PRESENT_MODE_IMMEDIATE_KHR,
        VK_PRESENT_MODE_MAILBOX_KHR,
    };
    const uint32_t n = (uint32_t)(sizeof(kModes) / sizeof(kModes[0]));
    if (!pModes) {
        *pCount = n;
        return VK_SUCCESS;
    }
    uint32_t copy = *pCount < n ? *pCount : n;
    memcpy(pModes, kModes, copy * sizeof(kModes[0]));
    *pCount = copy;
    return copy < n ? VK_INCOMPLETE : VK_SUCCESS;
}

/* ---- WSI Swapchain Entry Points ---- */
static void icd_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                    const VkAllocationCallbacks *pAllocator) {
    (void)device; (void)pAllocator;
    struct vk_wsi_swapchain *sc = (struct vk_wsi_swapchain *)(uintptr_t)swapchain;
    if (!sc) return;
    if (sc->drec && sc->drec->DeviceWaitIdle)
        sc->drec->DeviceWaitIdle(sc->drec->dev);
    if (sc->frame_cb) {
        g_wl.proxy_destroy(sc->frame_cb);
        sc->frame_cb = NULL;
    }
    for (uint32_t i = 0; i < sc->image_count; i++) {
        struct vk_wsi_slot *s = &sc->slots[i];
        if (s->wl_buffer) {
            g_wl.proxy_marshal_flags(s->wl_buffer, WL_BUFFER_DESTROY, NULL,
                                     g_wl.proxy_get_version(s->wl_buffer),
                                     WL_MARSHAL_FLAG_DESTROY);
            s->wl_buffer = NULL;
        }
        if (s->image && sc->drec && sc->drec->DestroyImage)
            sc->drec->DestroyImage(sc->drec->dev, s->image, NULL);
        if (s->mem && sc->drec && sc->drec->FreeMemory)
            sc->drec->FreeMemory(sc->drec->dev, s->mem, NULL);
        if (s->fd >= 0) close(s->fd);
    }
    if (sc->heap_fd >= 0) close(sc->heap_fd);
    if (sc->dmabuf) {
        g_wl.proxy_marshal_flags(sc->dmabuf, ZWP_LINUX_DMABUF_V1_DESTROY, NULL,
                                 g_wl.proxy_get_version(sc->dmabuf),
                                 WL_MARSHAL_FLAG_DESTROY);
    }
    if (sc->registry) g_wl.proxy_destroy(sc->registry);
    if (sc->wl_surf_wrap) g_wl.proxy_wrapper_destroy(sc->wl_surf_wrap);
    if (sc->wl_dpy_wrap) g_wl.proxy_wrapper_destroy(sc->wl_dpy_wrap);
    if (sc->queue) g_wl.event_queue_destroy(sc->queue);
    free(sc);
}

static VkResult icd_CreateSwapchainKHR(VkDevice device,
                                       const VkSwapchainCreateInfoKHR *pCI,
                                       const VkAllocationCallbacks *pAllocator,
                                       VkSwapchainKHR *pSwapchain) {
    (void)pAllocator;
    if (!pCI || !pSwapchain || !ensure_wl())
        return VK_ERROR_INITIALIZATION_FAILED;

    pthread_mutex_lock(&g_vk_lock);
    struct icd_dev_rec *drec = find_dev(device);
    pthread_mutex_unlock(&g_vk_lock);
    if (!drec) return VK_ERROR_DEVICE_LOST;

    VkIcdSurfaceWayland *wsurf = (VkIcdSurfaceWayland *)(uintptr_t)pCI->surface;
    if (!wsurf || wsurf->base.platform != VK_ICD_WSI_PLATFORM_WAYLAND ||
        !wsurf->display || !wsurf->surface)
        return VK_ERROR_SURFACE_LOST_KHR;

    struct vk_wsi_swapchain *sc = calloc(1, sizeof(*sc));
    if (!sc) return VK_ERROR_OUT_OF_HOST_MEMORY;
    sc->drec = drec;
    sc->wl_dpy = wsurf->display;
    sc->wl_surf = wsurf->surface;
    sc->heap_fd = -1;
    sc->width = pCI->imageExtent.width ? pCI->imageExtent.width : 1;
    sc->height = pCI->imageExtent.height ? pCI->imageExtent.height : 1;
    sc->present_mode = pCI->presentMode;
    sc->image_count = pCI->minImageCount < 3 ? 3 : pCI->minImageCount;
    if (sc->image_count > MAX_SWAP_IMAGES) sc->image_count = MAX_SWAP_IMAGES;
    for (uint32_t i = 0; i < MAX_SWAP_IMAGES; i++) sc->slots[i].fd = -1;

    sc->queue = g_wl.display_create_queue(sc->wl_dpy);
    sc->wl_dpy_wrap = g_wl.proxy_create_wrapper(sc->wl_dpy);
    g_wl.proxy_set_queue(sc->wl_dpy_wrap, sc->queue);
    sc->wl_surf_wrap = g_wl.proxy_create_wrapper(sc->wl_surf);
    g_wl.proxy_set_queue(sc->wl_surf_wrap, sc->queue);

    sc->registry = g_wl.proxy_marshal_flags(
        sc->wl_dpy_wrap, WL_DISPLAY_GET_REGISTRY, g_wl.registry_iface,
        g_wl.proxy_get_version(sc->wl_dpy_wrap), 0, NULL);
    g_wl.proxy_add_listener(sc->registry, (void (**)(void))&g_vk_reg_listener, sc);
    g_wl.display_roundtrip_queue(sc->wl_dpy, sc->queue);
    if (!sc->dmabuf) {
        fprintf(stderr, "[pvr-vk-wsi] compositor does not advertise zwp_linux_dmabuf_v1\n");
        icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
        return VK_ERROR_SURFACE_LOST_KHR;
    }

    sc->heap_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (sc->heap_fd < 0) {
        fprintf(stderr, "[pvr-vk-wsi] open(/dev/dma_heap/system) failed: %s\n", strerror(errno));
        icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
        return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }

    uint32_t drm_fmt = vk_format_to_drm_fourcc(pCI->imageFormat, pCI->compositeAlpha);
    uint32_t dmabuf_ver = g_wl.proxy_get_version(sc->dmabuf);

    for (uint32_t i = 0; i < sc->image_count; i++) {
        struct vk_wsi_slot *s = &sc->slots[i];

        VkExternalMemoryImageCreateInfo emici = {
            .sType = VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,
            .handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
        };
        VkImageCreateInfo ici = {
            .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
            .pNext = &emici,
            .imageType = VK_IMAGE_TYPE_2D,
            .format = pCI->imageFormat,
            .extent = { sc->width, sc->height, 1 },
            .mipLevels = 1,
            .arrayLayers = pCI->imageArrayLayers ? pCI->imageArrayLayers : 1,
            .samples = VK_SAMPLE_COUNT_1_BIT,
            .tiling = VK_IMAGE_TILING_LINEAR,
            .usage = pCI->imageUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            .sharingMode = pCI->imageSharingMode,
            .queueFamilyIndexCount = pCI->queueFamilyIndexCount,
            .pQueueFamilyIndices = pCI->pQueueFamilyIndices,
            .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
        };
        VkResult r = drec->CreateImage(device, &ici, NULL, &s->image);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "[pvr-vk-wsi] vkCreateImage[%u] failed: %d\n", i, r);
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return r;
        }

        VkMemoryRequirements mr;
        drec->GetImageMemReqs(device, s->image, &mr);
        VkImageSubresource sub = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
        VkSubresourceLayout lay;
        memset(&lay, 0, sizeof(lay));
        drec->GetImageSubresLayout(device, s->image, &sub, &lay);
        s->offset = (uint32_t)lay.offset;
        s->stride = (uint32_t)(lay.rowPitch ? lay.rowPitch : sc->width * 4);

        size_t alloc_size = mr.size;
        size_t min_size = (size_t)s->offset + (size_t)s->stride * sc->height;
        if (alloc_size < min_size) alloc_size = min_size;
        alloc_size = (alloc_size + 4095U) & ~4095U;

        struct dma_heap_allocation_data ha = {
            .len = alloc_size,
            .fd_flags = O_RDWR | O_CLOEXEC,
            .heap_flags = 0,
        };
        if (ioctl(sc->heap_fd, DMA_HEAP_IOCTL_ALLOC, &ha) < 0) {
            fprintf(stderr, "[pvr-vk-wsi] DMA_HEAP_IOCTL_ALLOC failed: %s\n", strerror(errno));
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        s->fd = (int)ha.fd;

        uint32_t mem_bits = mr.memoryTypeBits;
        if (drec->GetMemoryFdProps) {
            VkMemoryFdPropertiesKHR fdp = { .sType = VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR };
            if (drec->GetMemoryFdProps(device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
                                       s->fd, &fdp) == VK_SUCCESS && fdp.memoryTypeBits)
                mem_bits &= fdp.memoryTypeBits;
        }
        if (!mem_bits) mem_bits = mr.memoryTypeBits;

        int imp_fd = dup(s->fd);
        VkMemoryDedicatedAllocateInfo dai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,
            .image = s->image,
        };
        VkImportMemoryFdInfoKHR imfi = {
            .sType = VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,
            .pNext = &dai,
            .handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT,
            .fd = imp_fd,
        };
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = &imfi,
            .allocationSize = alloc_size,
            .memoryTypeIndex = (uint32_t)__builtin_ctz(mem_bits),
        };
        r = drec->AllocateMemory(device, &mai, NULL, &s->mem);
        if (r != VK_SUCCESS) {
            close(imp_fd);
            fprintf(stderr, "[pvr-vk-wsi] vkAllocateMemory(DMA_BUF import)[%u] failed: %d\n", i, r);
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return r;
        }
        r = drec->BindImageMemory(device, s->image, s->mem, 0);
        if (r != VK_SUCCESS) {
            fprintf(stderr, "[pvr-vk-wsi] vkBindImageMemory[%u] failed: %d\n", i, r);
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return r;
        }

        void *params = g_wl.proxy_marshal_flags(
            sc->dmabuf, ZWP_LINUX_DMABUF_V1_CREATE_PARAMS,
            &g_vk_zwp_params_iface, dmabuf_ver, 0, NULL);
        if (!params) {
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
        g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_ADD, NULL, dmabuf_ver, 0,
            s->fd, (uint32_t)0, s->offset, s->stride, (uint32_t)0, (uint32_t)0);
        s->wl_buffer = g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_CREATE_IMMED,
            g_wl.buffer_iface, 1, 0,
            NULL, (int32_t)sc->width, (int32_t)sc->height, drm_fmt, (uint32_t)0);
        g_wl.proxy_marshal_flags(
            params, ZWP_LINUX_BUFFER_PARAMS_V1_DESTROY, NULL, dmabuf_ver,
            WL_MARSHAL_FLAG_DESTROY);
        if (!s->wl_buffer) {
            icd_DestroySwapchainKHR(device, (VkSwapchainKHR)(uintptr_t)sc, NULL);
            return VK_ERROR_SURFACE_LOST_KHR;
        }
        g_wl.proxy_add_listener(s->wl_buffer, (void (**)(void))&g_vk_buf_listener, s);
        s->busy = 0;
    }

    if (getenv("PVR_WSI_LOG")) {
        fprintf(stderr, "[pvr-vk-wsi] created zero-copy dmabuf swapchain %p (%ux%u, %u images, vkfmt=%d drmfmt=0x%x stride=%u)\n",
                (void *)sc, sc->width, sc->height, sc->image_count,
                pCI->imageFormat, drm_fmt, sc->slots[0].stride);
    }

    *pSwapchain = (VkSwapchainKHR)(uintptr_t)sc;
    return VK_SUCCESS;
}

static VkResult icd_GetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain,
                                          uint32_t *pCount, VkImage *pImages) {
    (void)device;
    struct vk_wsi_swapchain *sc = (struct vk_wsi_swapchain *)(uintptr_t)swapchain;
    if (!sc || !pCount) return VK_ERROR_INITIALIZATION_FAILED;
    if (!pImages) {
        *pCount = sc->image_count;
        return VK_SUCCESS;
    }
    uint32_t copy = *pCount < sc->image_count ? *pCount : sc->image_count;
    for (uint32_t i = 0; i < copy; i++)
        pImages[i] = sc->slots[i].image;
    *pCount = copy;
    return copy < sc->image_count ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult icd_AcquireNextImageKHR(VkDevice device, VkSwapchainKHR swapchain,
                                        uint64_t timeout, VkSemaphore semaphore,
                                        VkFence fence, uint32_t *pImageIndex) {
    (void)device; (void)timeout;
    struct vk_wsi_swapchain *sc = (struct vk_wsi_swapchain *)(uintptr_t)swapchain;
    if (!sc || !pImageIndex) return VK_ERROR_INITIALIZATION_FAILED;

    g_wl.display_dispatch_queue_pending(sc->wl_dpy, sc->queue);
    int idx = -1;
    for (uint32_t i = 0; i < sc->image_count; i++) {
        if (!sc->slots[i].busy) { idx = (int)i; break; }
    }
    if (idx < 0) {
        vk_wl_wait_event(sc->wl_dpy, sc->queue, 50);
        for (uint32_t i = 0; i < sc->image_count; i++) {
            if (!sc->slots[i].busy) { idx = (int)i; break; }
        }
    }
    if (idx < 0) idx = (int)(sc->present_count % sc->image_count);

    if ((semaphore != VK_NULL_HANDLE || fence != VK_NULL_HANDLE) &&
        sc->drec && sc->drec->queue0 && sc->drec->QueueSubmit) {
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .signalSemaphoreCount = semaphore != VK_NULL_HANDLE ? 1U : 0U,
            .pSignalSemaphores = semaphore != VK_NULL_HANDLE ? &semaphore : NULL,
        };
        sc->drec->QueueSubmit(sc->drec->queue0, 1, &si, fence);
    }

    *pImageIndex = (uint32_t)idx;
    return VK_SUCCESS;
}

static VkResult icd_AcquireNextImage2KHR(VkDevice device,
                                         const VkAcquireNextImageInfoKHR *pInfo,
                                         uint32_t *pImageIndex) {
    if (!pInfo) return VK_ERROR_INITIALIZATION_FAILED;
    return icd_AcquireNextImageKHR(device, pInfo->swapchain, pInfo->timeout,
                                   pInfo->semaphore, pInfo->fence, pImageIndex);
}

static VkResult icd_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR *pPresentInfo) {
    if (!pPresentInfo) return VK_ERROR_INITIALIZATION_FAILED;

    pthread_mutex_lock(&g_vk_lock);
    struct icd_dev_rec *drec = find_dev_by_queue(queue);
    pthread_mutex_unlock(&g_vk_lock);

    if (drec && drec->QueueSubmit && pPresentInfo->waitSemaphoreCount > 0) {
        VkPipelineStageFlags stages[16];
        uint32_t n = pPresentInfo->waitSemaphoreCount;
        if (n > 16) n = 16;
        for (uint32_t i = 0; i < n; i++)
            stages[i] = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo si = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .waitSemaphoreCount = n,
            .pWaitSemaphores = pPresentInfo->pWaitSemaphores,
            .pWaitDstStageMask = stages,
        };
        drec->QueueSubmit(queue, 1, &si, VK_NULL_HANDLE);
    }
    if (drec && drec->QueueWaitIdle)
        drec->QueueWaitIdle(queue);

    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
        struct vk_wsi_swapchain *sc =
            (struct vk_wsi_swapchain *)(uintptr_t)pPresentInfo->pSwapchains[i];
        uint32_t idx = pPresentInfo->pImageIndices[i];
        if (!sc || idx >= sc->image_count) {
            if (pPresentInfo->pResults)
                pPresentInfo->pResults[i] = VK_ERROR_OUT_OF_DATE_KHR;
            continue;
        }
        struct vk_wsi_slot *slot = &sc->slots[idx];

        if (sc->present_mode == VK_PRESENT_MODE_FIFO_KHR && sc->frame_pending) {
            for (int tries = 0; tries < 2 && sc->frame_pending; tries++)
                vk_wl_wait_event(sc->wl_dpy, sc->queue, 50);
        } else {
            g_wl.display_dispatch_queue_pending(sc->wl_dpy, sc->queue);
        }

        if (sc->present_mode == VK_PRESENT_MODE_FIFO_KHR && !sc->frame_pending && sc->wl_surf_wrap) {
            sc->frame_cb = g_wl.proxy_marshal_flags(
                sc->wl_surf_wrap, WL_SURFACE_FRAME, g_wl.callback_iface,
                g_wl.proxy_get_version(sc->wl_surf_wrap), 0, NULL);
            if (sc->frame_cb) {
                g_wl.proxy_add_listener(sc->frame_cb, (void (**)(void))&g_vk_frame_listener, sc);
                sc->frame_pending = 1;
            }
        }

        slot->busy = 1;
        uint32_t sver = g_wl.proxy_get_version(sc->wl_surf);
        g_wl.proxy_marshal_flags(sc->wl_surf, WL_SURFACE_ATTACH, NULL, sver, 0,
                                 slot->wl_buffer, (int32_t)0, (int32_t)0);
        if (sver >= 4) {
            g_wl.proxy_marshal_flags(sc->wl_surf, WL_SURFACE_DAMAGE_BUFFER, NULL, sver, 0,
                                     (int32_t)0, (int32_t)0,
                                     (int32_t)sc->width, (int32_t)sc->height);
        } else {
            g_wl.proxy_marshal_flags(sc->wl_surf, WL_SURFACE_DAMAGE, NULL, sver, 0,
                                     (int32_t)0, (int32_t)0,
                                     (int32_t)sc->width, (int32_t)sc->height);
        }
        g_wl.proxy_marshal_flags(sc->wl_surf, WL_SURFACE_COMMIT, NULL, sver, 0);
        g_wl.display_flush(sc->wl_dpy);
        sc->present_count++;

        if (pPresentInfo->pResults)
            pPresentInfo->pResults[i] = VK_SUCCESS;
    }
    return VK_SUCCESS;
}

/* ---- Instance / Device Extension & Creation Hooks ---- */
static VkResult icd_EnumerateInstanceExtensionProperties(const char *layer,
                                                         uint32_t *cnt,
                                                         VkExtensionProperties *props) {
    if (ensure_vkdev() != 0) return VK_ERROR_INITIALIZATION_FAILED;
    if (layer != NULL)
        return g_vkdev->EnumerateInstanceExtensionProperties(layer, cnt, props);

    uint32_t base_cnt = 0;
    VkResult r = g_vkdev->EnumerateInstanceExtensionProperties(NULL, &base_cnt, NULL);
    if (r != VK_SUCCESS) return r;

    static const VkExtensionProperties kExtra[] = {
        { VK_KHR_SURFACE_EXTENSION_NAME, 25 },
        { VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME, 6 },
    };
    const uint32_t extra_cnt = 2;
    uint32_t total = base_cnt + extra_cnt;
    if (!props) {
        *cnt = total;
        return VK_SUCCESS;
    }
    uint32_t cap = *cnt;
    uint32_t got = cap < base_cnt ? cap : base_cnt;
    r = g_vkdev->EnumerateInstanceExtensionProperties(NULL, &got, props);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    uint32_t written = got;
    for (uint32_t i = 0; i < extra_cnt && written < cap; i++)
        props[written++] = kExtra[i];
    *cnt = written;
    return written < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static VkResult icd_CreateInstance(const VkInstanceCreateInfo *ici,
                                   const VkAllocationCallbacks *alloc,
                                   VkInstance *inst) {
    if (ensure_vkdev() != 0) return VK_ERROR_INITIALIZATION_FAILED;
    if (!ici || !inst) return VK_ERROR_INITIALIZATION_FAILED;

    /* Strip WSI extensions implemented by this ICD wrapper before calling Android hwvulkan */
    VkInstanceCreateInfo mod = *ici;
    const char *filt[64];
    uint32_t nf = 0;
    for (uint32_t i = 0; i < ici->enabledExtensionCount && nf < 64; i++) {
        const char *e = ici->ppEnabledExtensionNames[i];
        if (strcmp(e, VK_KHR_SURFACE_EXTENSION_NAME) == 0 ||
            strcmp(e, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME) == 0)
            continue;
        filt[nf++] = e;
    }
    mod.enabledExtensionCount = nf;
    mod.ppEnabledExtensionNames = filt;

    VkResult r = g_vkdev->CreateInstance(&mod, alloc, inst);
    if (r == VK_SUCCESS && *inst) {
        pthread_mutex_lock(&g_vk_lock);
        for (int i = 0; i < MAX_INSTS; i++) {
            if (!g_insts[i].in_use) {
                struct icd_inst_rec *ir = &g_insts[i];
                memset(ir, 0, sizeof(*ir));
                ir->in_use = 1;
                ir->inst = *inst;
                ir->EnumDevExts = (PFN_vkEnumerateDeviceExtensionProperties)
                    g_vkdev->GetInstanceProcAddr(*inst, "vkEnumerateDeviceExtensionProperties");
                ir->CreateDevice = (PFN_vkCreateDevice)
                    g_vkdev->GetInstanceProcAddr(*inst, "vkCreateDevice");
                ir->DestroyInstance = (PFN_vkDestroyInstance)
                    g_vkdev->GetInstanceProcAddr(*inst, "vkDestroyInstance");
                ir->GetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)
                    g_vkdev->GetInstanceProcAddr(*inst, "vkGetDeviceProcAddr");
                ir->GetPDMemProps = (PFN_vkGetPhysicalDeviceMemoryProperties)
                    g_vkdev->GetInstanceProcAddr(*inst, "vkGetPhysicalDeviceMemoryProperties");
                g_last_inst = *inst;
                break;
            }
        }
        pthread_mutex_unlock(&g_vk_lock);
    }
    return r;
}

static void icd_DestroyInstance(VkInstance inst, const VkAllocationCallbacks *alloc) {
    PFN_vkDestroyInstance fn = NULL;
    pthread_mutex_lock(&g_vk_lock);
    for (int i = 0; i < MAX_INSTS; i++) {
        if (g_insts[i].in_use && g_insts[i].inst == inst) {
            fn = g_insts[i].DestroyInstance;
            g_insts[i].in_use = 0;
            if (g_last_inst == inst) g_last_inst = VK_NULL_HANDLE;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_lock);
    if (fn) fn(inst, alloc);
}

static VkResult icd_EnumerateDeviceExtensionProperties(VkPhysicalDevice pd,
                                                       const char *layer,
                                                       uint32_t *cnt,
                                                       VkExtensionProperties *props) {
    pthread_mutex_lock(&g_vk_lock);
    struct icd_inst_rec *ir = find_inst(g_last_inst);
    PFN_vkEnumerateDeviceExtensionProperties fn = ir ? ir->EnumDevExts : NULL;
    pthread_mutex_unlock(&g_vk_lock);
    if (!fn) return VK_ERROR_INITIALIZATION_FAILED;
    if (layer != NULL) return fn(pd, layer, cnt, props);

    uint32_t base_cnt = 0;
    VkResult r = fn(pd, NULL, &base_cnt, NULL);
    if (r != VK_SUCCESS) return r;

    static const VkExtensionProperties kSwap = { VK_KHR_SWAPCHAIN_EXTENSION_NAME, 70 };
    uint32_t total = base_cnt + 1;
    if (!props) {
        *cnt = total;
        return VK_SUCCESS;
    }
    uint32_t cap = *cnt;
    uint32_t got = cap < base_cnt ? cap : base_cnt;
    r = fn(pd, NULL, &got, props);
    if (r != VK_SUCCESS && r != VK_INCOMPLETE) return r;
    uint32_t written = got;
    if (written < cap)
        props[written++] = kSwap;
    *cnt = written;
    return written < total ? VK_INCOMPLETE : VK_SUCCESS;
}

static int ext_in_list(const char **list, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(list[i], name) == 0) return 1;
    return 0;
}

static VkResult icd_CreateDevice(VkPhysicalDevice pd,
                                 const VkDeviceCreateInfo *dci,
                                 const VkAllocationCallbacks *alloc,
                                 VkDevice *dev) {
    pthread_mutex_lock(&g_vk_lock);
    struct icd_inst_rec *ir = find_inst(g_last_inst);
    PFN_vkCreateDevice fn = ir ? ir->CreateDevice : NULL;
    PFN_vkGetDeviceProcAddr gdpa = ir ? ir->GetDeviceProcAddr : NULL;
    VkInstance inst = ir ? ir->inst : VK_NULL_HANDLE;
    pthread_mutex_unlock(&g_vk_lock);
    if (!fn || !dci || !dev) return VK_ERROR_INITIALIZATION_FAILED;

    VkDeviceCreateInfo mod = *dci;
    const char *exts[128];
    uint32_t ne = 0;
    int want_swapchain = 0;
    for (uint32_t i = 0; i < dci->enabledExtensionCount && ne < 120; i++) {
        const char *e = dci->ppEnabledExtensionNames[i];
        if (strcmp(e, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) {
            want_swapchain = 1;
            continue;
        }
        exts[ne++] = e;
    }
    if (want_swapchain) {
        static const char *kReq[] = {
            VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
            VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
            VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
            VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
            VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
        };
        for (size_t i = 0; i < sizeof(kReq) / sizeof(kReq[0]); i++) {
            if (!ext_in_list(exts, ne, kReq[i]) && ne < 128)
                exts[ne++] = kReq[i];
        }
    }
    mod.enabledExtensionCount = ne;
    mod.ppEnabledExtensionNames = exts;

    VkResult r = fn(pd, &mod, alloc, dev);
    if (r == VK_SUCCESS && *dev && gdpa) {
        pthread_mutex_lock(&g_vk_lock);
        for (int i = 0; i < MAX_DEVS; i++) {
            if (!g_devs[i].in_use) {
                struct icd_dev_rec *dr = &g_devs[i];
                memset(dr, 0, sizeof(*dr));
                dr->in_use = 1;
                dr->dev = *dev;
                dr->phys = pd;
                dr->inst = inst;
                dr->GetDeviceProcAddr = gdpa;
                dr->DestroyDevice = (PFN_vkDestroyDevice)gdpa(*dev, "vkDestroyDevice");
                dr->GetDeviceQueue = (PFN_vkGetDeviceQueue)gdpa(*dev, "vkGetDeviceQueue");
                dr->DeviceWaitIdle = (PFN_vkDeviceWaitIdle)gdpa(*dev, "vkDeviceWaitIdle");
                dr->QueueWaitIdle = (PFN_vkQueueWaitIdle)gdpa(*dev, "vkQueueWaitIdle");
                dr->QueueSubmit = (PFN_vkQueueSubmit)gdpa(*dev, "vkQueueSubmit");
                dr->CreateImage = (PFN_vkCreateImage)gdpa(*dev, "vkCreateImage");
                dr->DestroyImage = (PFN_vkDestroyImage)gdpa(*dev, "vkDestroyImage");
                dr->GetImageMemReqs = (PFN_vkGetImageMemoryRequirements)gdpa(*dev, "vkGetImageMemoryRequirements");
                dr->GetImageSubresLayout = (PFN_vkGetImageSubresourceLayout)gdpa(*dev, "vkGetImageSubresourceLayout");
                dr->AllocateMemory = (PFN_vkAllocateMemory)gdpa(*dev, "vkAllocateMemory");
                dr->FreeMemory = (PFN_vkFreeMemory)gdpa(*dev, "vkFreeMemory");
                dr->BindImageMemory = (PFN_vkBindImageMemory)gdpa(*dev, "vkBindImageMemory");
                dr->GetMemoryFdProps = (PFN_vkGetMemoryFdPropertiesKHR)gdpa(*dev, "vkGetMemoryFdPropertiesKHR");
                if (dr->GetDeviceQueue && dci->queueCreateInfoCount > 0)
                    dr->GetDeviceQueue(*dev, dci->pQueueCreateInfos[0].queueFamilyIndex, 0, &dr->queue0);
                break;
            }
        }
        pthread_mutex_unlock(&g_vk_lock);
    }
    return r;
}

static void icd_DestroyDevice(VkDevice dev, const VkAllocationCallbacks *alloc) {
    PFN_vkDestroyDevice fn = NULL;
    pthread_mutex_lock(&g_vk_lock);
    for (int i = 0; i < MAX_DEVS; i++) {
        if (g_devs[i].in_use && g_devs[i].dev == dev) {
            fn = g_devs[i].DestroyDevice;
            g_devs[i].in_use = 0;
            break;
        }
    }
    pthread_mutex_unlock(&g_vk_lock);
    if (fn) fn(dev, alloc);
}

static PFN_vkVoidFunction icd_GetDeviceProcAddr(VkDevice dev, const char *pName) {
    if (!pName) return NULL;
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0)
        return (PFN_vkVoidFunction)icd_CreateSwapchainKHR;
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0)
        return (PFN_vkVoidFunction)icd_DestroySwapchainKHR;
    if (strcmp(pName, "vkGetSwapchainImagesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetSwapchainImagesKHR;
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0)
        return (PFN_vkVoidFunction)icd_AcquireNextImageKHR;
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0)
        return (PFN_vkVoidFunction)icd_AcquireNextImage2KHR;
    if (strcmp(pName, "vkQueuePresentKHR") == 0)
        return (PFN_vkVoidFunction)icd_QueuePresentKHR;
    if (strcmp(pName, "vkDestroyDevice") == 0)
        return (PFN_vkVoidFunction)icd_DestroyDevice;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0)
        return (PFN_vkVoidFunction)icd_GetDeviceProcAddr;

    pthread_mutex_lock(&g_vk_lock);
    struct icd_dev_rec *dr = find_dev(dev);
    PFN_vkGetDeviceProcAddr gdpa = dr ? dr->GetDeviceProcAddr : NULL;
    pthread_mutex_unlock(&g_vk_lock);
    return gdpa ? gdpa(dev, pName) : NULL;
}

static VkResult icd_EnumerateInstanceVersion(uint32_t *ver) {
    if (ver) *ver = VK_MAKE_VERSION(1, 1, 170);
    return VK_SUCCESS;
}

/* ---- Standard Khronos Vulkan Loader <-> ICD v5 interface ---- */
VkResult vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *pSupportedVersion) {
    if (!pSupportedVersion) return VK_ERROR_INITIALIZATION_FAILED;
    if (*pSupportedVersion > 5) *pSupportedVersion = 5;
    return VK_SUCCESS;
}

PFN_vkVoidFunction vk_icdGetInstanceProcAddr(VkInstance instance, const char *pName) {
    if (!pName || ensure_vkdev() != 0) return NULL;
    if (!instance) {
        if (strcmp(pName, "vkCreateInstance") == 0)
            return (PFN_vkVoidFunction)icd_CreateInstance;
        if (strcmp(pName, "vkEnumerateInstanceExtensionProperties") == 0)
            return (PFN_vkVoidFunction)icd_EnumerateInstanceExtensionProperties;
        if (strcmp(pName, "vkEnumerateInstanceVersion") == 0)
            return (PFN_vkVoidFunction)icd_EnumerateInstanceVersion;
    }
    if (strcmp(pName, "vkDestroyInstance") == 0)
        return (PFN_vkVoidFunction)icd_DestroyInstance;
    if (strcmp(pName, "vkEnumerateDeviceExtensionProperties") == 0)
        return (PFN_vkVoidFunction)icd_EnumerateDeviceExtensionProperties;
    if (strcmp(pName, "vkCreateDevice") == 0)
        return (PFN_vkVoidFunction)icd_CreateDevice;
    if (strcmp(pName, "vkDestroyDevice") == 0)
        return (PFN_vkVoidFunction)icd_DestroyDevice;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0)
        return (PFN_vkVoidFunction)icd_GetDeviceProcAddr;
    if (strcmp(pName, "vkCreateWaylandSurfaceKHR") == 0)
        return (PFN_vkVoidFunction)icd_CreateWaylandSurfaceKHR;
    if (strcmp(pName, "vkDestroySurfaceKHR") == 0)
        return (PFN_vkVoidFunction)icd_DestroySurfaceKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceWaylandPresentationSupportKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceWaylandPresentationSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceCapabilitiesKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceFormatsKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfacePresentModesKHR;
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0)
        return (PFN_vkVoidFunction)icd_CreateSwapchainKHR;
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0)
        return (PFN_vkVoidFunction)icd_DestroySwapchainKHR;
    if (strcmp(pName, "vkGetSwapchainImagesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetSwapchainImagesKHR;
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0)
        return (PFN_vkVoidFunction)icd_AcquireNextImageKHR;
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0)
        return (PFN_vkVoidFunction)icd_AcquireNextImage2KHR;
    if (strcmp(pName, "vkQueuePresentKHR") == 0)
        return (PFN_vkVoidFunction)icd_QueuePresentKHR;

    return g_vkdev->GetInstanceProcAddr(instance, pName);
}

PFN_vkVoidFunction vk_icdGetPhysicalDeviceProcAddr(VkInstance instance, const char *pName) {
    if (!instance || !pName || ensure_vkdev() != 0) return NULL;
    if (strcmp(pName, "vkEnumerateDeviceExtensionProperties") == 0)
        return (PFN_vkVoidFunction)icd_EnumerateDeviceExtensionProperties;
    if (strcmp(pName, "vkCreateDevice") == 0)
        return (PFN_vkVoidFunction)icd_CreateDevice;
    if (strcmp(pName, "vkGetPhysicalDeviceWaylandPresentationSupportKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceWaylandPresentationSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceSupportKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceCapabilitiesKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfaceFormatsKHR;
    if (strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0)
        return (PFN_vkVoidFunction)icd_GetPhysicalDeviceSurfacePresentModesKHR;
    return g_vkdev->GetInstanceProcAddr(instance, pName);
}
