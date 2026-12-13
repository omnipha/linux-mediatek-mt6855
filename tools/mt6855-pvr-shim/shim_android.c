#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <link.h>
#include <linux/dma-heap.h>
#include <linux/sync_file.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

/* ---- liblog.so (LIBLOG) ---- */
int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
    if (!getenv("PVR_SHIM_LOG") && prio < 6)
        return 0;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[alog/%d %s] ", prio, tag ? tag : "");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    return 0;
}

/* ---- libsync.so (real Linux sync_file ioctls) ---- */
int sync_wait(int fd, int timeout) {
    struct pollfd fds = { .fd = fd, .events = POLLIN };
    int ret;
    do {
        ret = poll(&fds, 1, timeout);
        if (ret > 0) {
            if (fds.revents & (POLLERR | POLLNVAL)) {
                errno = EINVAL;
                return -1;
            }
            return 0;
        } else if (ret == 0) {
            errno = ETIME;
            return -1;
        }
    } while (ret == -1 && (errno == EINTR || errno == EAGAIN));
    return ret;
}

int sync_merge(const char *name, int fd1, int fd2) {
    struct sync_merge_data data;
    memset(&data, 0, sizeof(data));
    if (name) strncpy(data.name, name, sizeof(data.name) - 1);
    data.fd2 = fd2;
    if (ioctl(fd1, SYNC_IOC_MERGE, &data) < 0)
        return -1;
    return data.fence;
}

struct legacy_sync_file_info {
    char name[32];
    int32_t status;
    uint32_t flags;
    uint32_t num_fences;
    uint32_t pad;
    uint64_t sync_fence_info;
};

struct sync_file_info *sync_file_info(int fd) {
    struct sync_file_info *info = calloc(1, sizeof(*info));
    if (!info) return NULL;
    if (ioctl(fd, SYNC_IOC_FILE_INFO, info) < 0) {
        free(info);
        return NULL;
    }
    if (info->num_fences > 0) {
        size_t sz = sizeof(*info) + info->num_fences * sizeof(struct sync_fence_info);
        struct sync_file_info *full = calloc(1, sz);
        if (!full) { free(info); return NULL; }
        full->num_fences = info->num_fences;
        full->sync_fence_info = (uint64_t)(uintptr_t)(full + 1);
        free(info);
        if (ioctl(fd, SYNC_IOC_FILE_INFO, full) < 0) {
            free(full);
            return NULL;
        }
        return full;
    }
    return info;
}

/* ---- libdmabufheap.so (real /dev/dma_heap/system allocator) ---- */
struct dma_heap_alloc_ctx {
    int heap_fd;
};

void *CreateDmabufHeapBufferAllocator(void) {
    struct dma_heap_alloc_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    ctx->heap_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    return ctx;
}

void FreeDmabufHeapBufferAllocator(void *allocator) {
    struct dma_heap_alloc_ctx *ctx = allocator;
    if (!ctx) return;
    if (ctx->heap_fd >= 0) close(ctx->heap_fd);
    free(ctx);
}

int DmabufHeapAlloc(void *allocator, const char *heap_name, size_t len,
                    unsigned int heap_flags, size_t legacy_align) {
    (void)heap_name; (void)heap_flags; (void)legacy_align;
    struct dma_heap_alloc_ctx *ctx = allocator;
    if (!ctx || ctx->heap_fd < 0) return -ENODEV;
    struct dma_heap_allocation_data data = {
        .len = len,
        .fd_flags = O_RDWR | O_CLOEXEC,
        .heap_flags = 0,
    };
    if (ioctl(ctx->heap_fd, DMA_HEAP_IOCTL_ALLOC, &data) < 0)
        return -errno;
    return (int)data.fd;
}

/* ---- libPVRMtkutils.so + libhardware.so (loads real gralloc.rogue.so HMI!) ---- */
static void *g_gralloc_hmi = NULL;

static int load_gralloc_rogue(const void **pModule) {
    if (!g_gralloc_hmi) {
        const char *root = getenv("PVR_DDK_ROOT");
        if (!root) root = "/opt/pvr-ddk-1.15";
        char path[512];
        snprintf(path, sizeof(path), "%s/hw/gralloc.rogue.so", root);
        void *h = dlopen(path, RTLD_NOW | RTLD_DEEPBIND);
        if (!h) {
            fprintf(stderr, "[pvr-shim] dlopen(%s) failed: %s\n", path, dlerror());
            return -ENOENT;
        }
        g_gralloc_hmi = dlsym(h, "HMI");
        if (!g_gralloc_hmi) {
            fprintf(stderr, "[pvr-shim] dlsym(HMI) failed: %s\n", dlerror());
            return -ENOENT;
        }
    }
    *pModule = g_gralloc_hmi;
    return 0;
}

int mtk_gralloc_get_module(const char *id, const void **pModule) {
    (void)id;
    return load_gralloc_rogue(pModule);
}

int hw_get_module(const char *id, const void **pModule) {
    if (id && strcmp(id, "gralloc") == 0)
        return load_gralloc_rogue(pModule);
    return -ENOENT;
}

void MTKLogPrintf(int prio, const char *tag, const char *fmt, ...) {
    if (!getenv("PVR_SHIM_LOG")) return;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[mtk/%d %s] ", prio, tag ? tag : "");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
}
void MTKDebugDumpStack(void) {}
int MTK_IsLowRamDevice(void) { return 0; }
int MTK_Is512RamDevice(void) { return 0; }
int MTK_IsVKAUXEnabled(void) { return 0; }
int MTK_CheckProcessName(const char *name) { (void)name; return 0; }
const char *MTKGetProcessName(void) { return "pvr_client"; }
int MTK_getThreadCmdline(char *buf, size_t len) {
    if (buf && len > 0) snprintf(buf, len, "pvr_client");
    return 0;
}
void MTK_report_appiot_issue_cb(void) {}
void mtk_set_alloc_no_fbc(void) {}
uint64_t mtk_get_consumers(void) { return 0; }
uint64_t mtk_get_producers(void) { return 0; }
int mtk_get_usage_mode(void) { return 0; }
int mtk_usage_alloc_no_fbc(void) { return 0; }
int mtk_usage_camera_input(void) { return 0; }
int mtk_usage_camera_output(void) { return 0; }
int mtk_usage_private_camera(void) { return 0; }
int mtk_usage_secure_display(void) { return 0; }
int mtk_usage_smvr(void) { return 0; }

/* ---- libcutils.so ---- */
int32_t property_get_int32(const char *key, int32_t default_value) {
    (void)key;
    return default_value;
}

/* ---- libged.so (optional MTK perf/watchdog hooks) ---- */
void *ged_create(void) { return (void *)1; }
void ged_destroy(void *h) { (void)h; }
int ged_event_notify(void) { return 0; }
int ged_gpu_hint_cpu(void) { return 0; }
void *ged_swd_create(void) { return (void *)1; }
void ged_swd_destroy(void *h) { (void)h; }
int ged_swd_push_fence(void) { return 0; }

/* ---- libgralloc_extra.so / libion.so ---- */
int gralloc_extra_perform(void) { return 0; }
int gralloc_extra_query(void) { return 0; }
int gralloc_extra_sf_set_status(void) { return 0; }
int gralloc_extra_sf_set_status2(void) { return 0; }
int gralloc_extra_get_platform_format(int fmt, uint64_t usage) { (void)usage; return fmt; }
int ge_alloc(void) { return -1; }
int ge_release(void) { return 0; }
int ion_close(int fd) { return fd >= 0 ? close(fd) : 0; }
int ion_custom_ioctl(void) { return -ENOSYS; }
int ion_free(void) { return 0; }
int ion_import(void) { return -ENOSYS; }

/* ---- libgpu_aux.so ---- */
int GpuAuxCheckAuxPath(void) { return 0; }
void *GpuAuxCreateContext(void) { return NULL; }
void GpuAuxDestoryContext(void *c) { (void)c; }
int GpuAuxDoConversionIfNeed(void) { return 0; }
int GpuAuxDoConversionIfNeedV2(void) { return 0; }
int GpuAuxGetAuxOutFormat(void) { return 0; }
void *GpuAuxGetCurrentAuxBuffer(void) { return NULL; }
int GpuAuxGetCurrentIdx(void) { return 0; }
int GpuAuxPrepareBuffer(void) { return 0; }

/* ---- libgpud.so (MTK GPU debug/hack hooks - disabled) ---- */
uint8_t g_gpud_context[4096];
void gpudInitialize(void) {}
int gpudIsEnabled(void) { return 0; }
int gpudIsGlBindFramebufferDumpEnabled(void) { return 0; }
int gpudFBCDisable(void) { return 0; }
void gpudAuxShowConversionStatus(void) {}
void gpudGrallocDumpAllocInfo(void) {}
void gpudGlDumpBindFramebuffer(void) {}
void gpudGlDumpCompressedTexImage2D(void) {}
void gpudGlDumpCompressedTexImage3D(void) {}
void gpudGlDumpCompressedTexSubImage2D(void) {}
void gpudGlDumpCopyTexImage2D(void) {}
void gpudGlDumpCopyTexSubImage2D(void) {}
void gpudGlDumpCopyTexSubImage3D(void) {}
void gpudGlDumpEGLImageTargetTexture2DOES(void) {}
void gpudGlDumpPresentFrame(void) {}
void gpudGlDumpReadPixels(void) {}
void gpudGlDumpStateError(void) {}
void gpudGlDumpTexImage2D(void) {}
void gpudGlDumpTexImage3D(void) {}
void gpudGlDumpTexSubImage2D(void) {}
void gpudGlDumpTexSubImage3D(void) {}
void gpudGlHackClear(void) {}
void gpudGlHackClearColor(void) {}
void gpudGlHackClearDepthf(void) {}
void gpudGlHackClearStencil(void) {}
void gpudGlHackGetString(void) {}
void gpudGlHackOrDumpShaderSource(void) {}
void gpudGlHackPolygonOffset(void) {}
void gpudGlHackScissor(void) {}
void gpudGlHackUseProgram(void) {}
void gpudGlHackViewport(void) {}
void gpudGlShowCurrentContext(void) {}
void gpudVkDumpAllocateMemory(void) {}
void gpudVkHackCreateDevice(void) {}
void gpudVkHackCreateInstance(void) {}
void gpudVkHackGetPhysicalDeviceProperties(void) {}
void gpudVkHackGetPhysicalDeviceProperties2(void) {}
void gpudVkHackGetPhysicalDeviceQueueFamilyProperties(void) {}
void gpudVkHackGetPhysicalDeviceQueueFamilyProperties2(void) {}

/* ---- libnativewindow.so (LIBNATIVEWINDOW) ---- */
void AHardwareBuffer_acquire(void *b) { (void)b; }
void AHardwareBuffer_release(void *b) { (void)b; }
int AHardwareBuffer_allocate(const void *d, void **out) { (void)d; (void)out; return -ENOSYS; }
int AHardwareBuffer_createFromHandle(const void *d, const void *h, int m, void **out) {
    (void)d; (void)h; (void)m; (void)out; return -ENOSYS;
}
void AHardwareBuffer_describe(const void *b, void *d) { (void)b; (void)d; }
const void *AHardwareBuffer_getNativeHandle(const void *b) { (void)b; return NULL; }

/* ---- Host glibc libdl forwarders (non-recursive helpers for shim libdl.so) ---- */
void *pvr_shim_host_dlopen(const char *p, int f) { return dlopen(p, f); }
void *pvr_shim_host_dlsym(void *h, const char *s) { return dlsym(h, s); }
int pvr_shim_host_dlclose(void *h) { return dlclose(h); }
char *pvr_shim_host_dlerror(void) { return dlerror(); }
int pvr_shim_host_dl_iterate_phdr(int (*cb)(struct dl_phdr_info *, size_t, void *), void *d) {
    return dl_iterate_phdr(cb, d);
}
