// SPDX-License-Identifier: MIT
/*
 * Minimal Mesa GBM backend (GBM_BACKEND_ABI_VERSION 1) for the MT6855
 * PowerVR DDK 1.15 render node (/dev/dri/renderD128, driver "pvr").
 *
 * Why this exists (issue #93):
 * - Linux DRM core forbids DRM_IOCTL_MODE_CREATE_DUMB on render nodes
 *   (drivers/gpu/drm/drm_ioctl.c: !DRM_RENDER_ALLOW -> -EACCES), and
 *   pvrsrvkm_mt6855.ko sets DRIVER_RENDER | DRIVER_GEM with no .dumb_create
 *   (card1 returns -ENOSYS).
 * - Neither Debian Mesa nor /opt/pvr-ddk-1.15 ships pvr_gbm.so, so Mesa
 *   libgbm falls back to dri_gbm.so -> create_dumb() -> -EACCES.
 * - mediatek-drm (card0) dumb buffers allocate physically contiguous CMA
 *   (~14-29 MiB CmaFree live on KingKong 11; 3rd 1080x2400 buffer returns
 *   -ENOMEM) and require group "video".
 * - /dev/dma_heap/system matches renderD128 permissions (root:render 0660),
 *   draws from normal system RAM, uses the same 64-byte-aligned linear layout
 *   already used by pvr_egl_bridge.c and pvr_vk_icd.c, and exports real
 *   DMA-BUF FDs that import into renderD128 (DRM_IOCTL_PRIME_FD_TO_HANDLE),
 *   libIMGegl.so (EGL_LINUX_DMA_BUF_EXT), and keel (zwp_linux_dmabuf_v1).
 *
 * Caveat:
 * - Buffers from /dev/dma_heap/system are scatter-gather (not physically
 *   contiguous); mediatek-drm (card0) rejects them with -EIO on direct KMS
 *   PRIME import, so keel composites them via GLES2 on renderD128 (same path
 *   as glmark2-es2-wayland and vkcube --wsi wayland).
 * - The heap FD is opened once in pvr_gbm_create_device() so allocations work
 *   after a caller enters a sandbox that blocks openat() (e.g. Chromium GPU
 *   process), provided DMA_HEAP_IOCTL_ALLOC is permitted.
 */

#define _GNU_SOURCE
#include <drm/drm.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---- Frozen Mesa GBM ABI (src/gbm/main/gbm.h & gbm_backend_abi.h v1) ---- */
#define GBM_BACKEND_ABI_VERSION 1

#define PVR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

#define GBM_FORMAT_RGB565       PVR_FOURCC('R', 'G', '1', '6')
#define GBM_FORMAT_XRGB8888     PVR_FOURCC('X', 'R', '2', '4')
#define GBM_FORMAT_XBGR8888     PVR_FOURCC('X', 'B', '2', '4')
#define GBM_FORMAT_ARGB8888     PVR_FOURCC('A', 'R', '2', '4')
#define GBM_FORMAT_ABGR8888     PVR_FOURCC('A', 'B', '2', '4')
#define GBM_FORMAT_ABGR2101010  PVR_FOURCC('A', 'B', '3', '0')

#define DRM_FORMAT_MOD_LINEAR   0ULL
#define DRM_FORMAT_MOD_INVALID  0x00ffffffffffffffULL

#define GBM_BO_USE_SCANOUT      (1U << 0)
#define GBM_BO_USE_CURSOR       (1U << 1)
#define GBM_BO_USE_RENDERING    (1U << 2)
#define GBM_BO_USE_WRITE        (1U << 3)
#define GBM_BO_USE_LINEAR       (1U << 4)
#define GBM_BO_USE_PROTECTED    (1U << 5)
#define GBM_BO_USE_FRONT_RENDERING (1U << 6)

#define GBM_BO_IMPORT_FD          0x5503U
#define GBM_BO_IMPORT_FD_MODIFIER 0x5504U

#define GBM_BO_TRANSFER_READ       (1U << 0)
#define GBM_BO_TRANSFER_WRITE      (1U << 1)

#define GBM_MAX_PLANES 4

union gbm_bo_handle {
    void *ptr;
    int32_t s32;
    uint32_t u32;
    int64_t s64;
    uint64_t u64;
};

struct gbm_import_fd_data {
    int fd;
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
};

struct gbm_import_fd_modifier_data {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t num_fds;
    int fds[GBM_MAX_PLANES];
    int strides[GBM_MAX_PLANES];
    int offsets[GBM_MAX_PLANES];
    uint64_t modifier;
};

struct gbm_device;
struct gbm_bo;
struct gbm_surface;
struct gbm_backend_desc;

struct gbm_device_v0 {
    const struct gbm_backend_desc *backend_desc;
    uint32_t backend_version;
    int fd;
    const char *name;

    void (*destroy)(struct gbm_device *gbm);
    int (*is_format_supported)(struct gbm_device *gbm, uint32_t format, uint32_t usage);
    int (*get_format_modifier_plane_count)(struct gbm_device *device, uint32_t format, uint64_t modifier);
    struct gbm_bo *(*bo_create)(struct gbm_device *gbm, uint32_t width, uint32_t height,
                                uint32_t format, uint32_t usage,
                                const uint64_t *modifiers, const unsigned int count);
    struct gbm_bo *(*bo_import)(struct gbm_device *gbm, uint32_t type, void *buffer, uint32_t usage);
    void *(*bo_map)(struct gbm_bo *bo, uint32_t x, uint32_t y, uint32_t width, uint32_t height,
                    uint32_t flags, uint32_t *stride, void **map_data);
    void (*bo_unmap)(struct gbm_bo *bo, void *map_data);
    int (*bo_write)(struct gbm_bo *bo, const void *buf, size_t data);
    int (*bo_get_fd)(struct gbm_bo *bo);
    int (*bo_get_planes)(struct gbm_bo *bo);
    union gbm_bo_handle (*bo_get_handle)(struct gbm_bo *bo, int plane);
    int (*bo_get_plane_fd)(struct gbm_bo *bo, int plane);
    uint32_t (*bo_get_stride)(struct gbm_bo *bo, int plane);
    uint32_t (*bo_get_offset)(struct gbm_bo *bo, int plane);
    uint64_t (*bo_get_modifier)(struct gbm_bo *bo);
    void (*bo_destroy)(struct gbm_bo *bo);
    struct gbm_surface *(*surface_create)(struct gbm_device *gbm, uint32_t width, uint32_t height,
                                          uint32_t format, uint32_t flags,
                                          const uint64_t *modifiers, const unsigned count);
    struct gbm_bo *(*surface_lock_front_buffer)(struct gbm_surface *surface);
    void (*surface_release_buffer)(struct gbm_surface *surface, struct gbm_bo *bo);
    int (*surface_has_free_buffers)(struct gbm_surface *surface);
    void (*surface_destroy)(struct gbm_surface *surface);
};

struct gbm_device {
    struct gbm_device *(*dummy)(int);
    struct gbm_device_v0 v0;
};

struct gbm_bo_v0 {
    uint32_t width;
    uint32_t height;
    uint32_t stride;
    uint32_t format;
    union gbm_bo_handle handle;
    void *user_data;
    void (*destroy_user_data)(struct gbm_bo *, void *);
};

struct gbm_bo {
    struct gbm_device *gbm;
    struct gbm_bo_v0 v0;
};

struct gbm_backend_v0 {
    uint32_t backend_version;
    const char *backend_name;
    struct gbm_device *(*create_device)(int fd, uint32_t gbm_backend_version);
};

struct gbm_backend {
    struct gbm_backend_v0 v0;
};

struct gbm_core_v0 {
    uint32_t core_version;
    uint32_t (*format_canonicalize)(uint32_t gbm_format);
};

struct gbm_core {
    struct gbm_core_v0 v0;
};

/* ---- Backend-private structs ---- */
struct pvr_gbm_device {
    struct gbm_device base;
    int heap_fd;
};

struct pvr_gbm_bo {
    struct gbm_bo base;
    int dmabuf_fd;
    uint32_t gem_handle;
    uint32_t offset;
    size_t size;
    uint64_t modifier;
};

struct pvr_gbm_map {
    void *base;
    size_t len;
    uint64_t sync_flags;
};

static const struct gbm_core *g_gbm_core = NULL;

static uint32_t pvr_canonicalize_format(uint32_t format) {
    if (g_gbm_core && g_gbm_core->v0.format_canonicalize)
        return g_gbm_core->v0.format_canonicalize(format);
    /* Fallback matching Mesa gbm_format_canonicalize for legacy constants */
    if (format == 0U /* GBM_BO_FORMAT_XRGB8888 */)
        return GBM_FORMAT_XRGB8888;
    if (format == 1U /* GBM_BO_FORMAT_ARGB8888 */)
        return GBM_FORMAT_ARGB8888;
    return format;
}

/* Single-plane packed RGB formats verified non-external-only (LINEAR=0x0)
 * in libIMGegl.so eglQueryDmaBufFormatsEXT / eglQueryDmaBufModifiersEXT. */
static uint32_t pvr_format_bpp(uint32_t format) {
    switch (pvr_canonicalize_format(format)) {
    case GBM_FORMAT_ARGB8888:
    case GBM_FORMAT_ABGR8888:
    case GBM_FORMAT_XRGB8888:
    case GBM_FORMAT_XBGR8888:
    case GBM_FORMAT_ABGR2101010:
        return 4;
    case GBM_FORMAT_RGB565:
        return 2;
    default:
        return 0;
    }
}

static size_t align_up_size(size_t val, size_t align) {
    return (val + align - 1) & ~(align - 1);
}

static uint32_t pvr_prime_import(int drm_fd, int dmabuf_fd) {
    struct drm_prime_handle args;
    memset(&args, 0, sizeof(args));
    args.fd = dmabuf_fd;
    if (ioctl(drm_fd, DRM_IOCTL_PRIME_FD_TO_HANDLE, &args) < 0)
        return 0;
    return args.handle;
}

static void pvr_gem_close(int drm_fd, uint32_t handle) {
    if (!handle) return;
    struct drm_gem_close args;
    memset(&args, 0, sizeof(args));
    args.handle = handle;
    (void)ioctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &args);
}

static int pvr_is_drm_pvr(int fd) {
    char name[32];
    struct drm_version ver;
    memset(name, 0, sizeof(name));
    memset(&ver, 0, sizeof(ver));
    ver.name_len = sizeof(name) - 1;
    ver.name = name;
    if (ioctl(fd, DRM_IOCTL_VERSION, &ver) < 0)
        return 0;
    return (strcmp(name, "pvr") == 0);
}

static int pvr_gbm_is_format_supported(struct gbm_device *gbm, uint32_t format, uint32_t usage) {
    (void)gbm;
    if (!pvr_format_bpp(format))
        return 0;
    if (usage & GBM_BO_USE_PROTECTED)
        return 0;
    return 1;
}

static int pvr_gbm_get_format_modifier_plane_count(struct gbm_device *gbm,
                                                   uint32_t format, uint64_t modifier) {
    (void)gbm;
    if (!pvr_format_bpp(format))
        return 0;
    if (modifier == DRM_FORMAT_MOD_LINEAR || modifier == DRM_FORMAT_MOD_INVALID)
        return 1;
    return 0;
}

static int pvr_check_modifiers(const uint64_t *modifiers, unsigned int count) {
    if (!modifiers || count == 0)
        return 1;
    for (unsigned int i = 0; i < count; i++) {
        if (modifiers[i] == DRM_FORMAT_MOD_LINEAR || modifiers[i] == DRM_FORMAT_MOD_INVALID)
            return 1;
    }
    return 0;
}

static void pvr_gbm_bo_destroy(struct gbm_bo *bo) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo) return;
    if (pbo->base.v0.destroy_user_data && pbo->base.v0.user_data)
        pbo->base.v0.destroy_user_data(bo, pbo->base.v0.user_data);
    if (pbo->gem_handle && pbo->base.gbm)
        pvr_gem_close(pbo->base.gbm->v0.fd, pbo->gem_handle);
    if (pbo->dmabuf_fd >= 0)
        close(pbo->dmabuf_fd);
    free(pbo);
}

static struct gbm_bo *pvr_gbm_bo_create(struct gbm_device *gbm,
                                        uint32_t width, uint32_t height,
                                        uint32_t format, uint32_t usage,
                                        const uint64_t *modifiers,
                                        const unsigned int count) {
    struct pvr_gbm_device *pdev = (struct pvr_gbm_device *)gbm;
    uint32_t canon_fmt = pvr_canonicalize_format(format);
    uint32_t bpp = pvr_format_bpp(canon_fmt);

    if (!pdev || width == 0 || height == 0 || !bpp) {
        errno = EINVAL;
        return NULL;
    }
    if (!pvr_gbm_is_format_supported(gbm, canon_fmt, usage)) {
        errno = ENOSYS;
        return NULL;
    }
    if (!pvr_check_modifiers(modifiers, count)) {
        errno = EINVAL;
        return NULL;
    }

    if (width > (UINT32_MAX - 63U) / bpp) {
        errno = EOVERFLOW;
        return NULL;
    }
    uint32_t stride = (width * bpp + 63U) & ~63U;
    if ((size_t)height > SIZE_MAX / (size_t)stride) {
        errno = EOVERFLOW;
        return NULL;
    }
    size_t raw_size = (size_t)stride * (size_t)height;
    long page_sz = sysconf(_SC_PAGESIZE);
    size_t align = (page_sz > 0) ? (size_t)page_sz : 4096U;
    if (raw_size > SIZE_MAX - (align - 1U)) {
        errno = EOVERFLOW;
        return NULL;
    }
    size_t alloc_size = align_up_size(raw_size, align);

    struct dma_heap_allocation_data alloc;
    memset(&alloc, 0, sizeof(alloc));
    alloc.len = alloc_size;
    alloc.fd_flags = O_RDWR | O_CLOEXEC;
    alloc.heap_flags = 0;
    if (ioctl(pdev->heap_fd, DMA_HEAP_IOCTL_ALLOC, &alloc) < 0)
        return NULL;

    int dmabuf_fd = (int)alloc.fd;
    uint32_t handle = pvr_prime_import(gbm->v0.fd, dmabuf_fd);
    if (!handle) {
        int err = errno ? errno : EIO;
        close(dmabuf_fd);
        errno = err;
        return NULL;
    }

    struct pvr_gbm_bo *pbo = calloc(1, sizeof(*pbo));
    if (!pbo) {
        pvr_gem_close(gbm->v0.fd, handle);
        close(dmabuf_fd);
        errno = ENOMEM;
        return NULL;
    }
    pbo->base.gbm = gbm;
    pbo->base.v0.width = width;
    pbo->base.v0.height = height;
    pbo->base.v0.stride = stride;
    pbo->base.v0.format = canon_fmt;
    pbo->base.v0.handle.u32 = handle;
    pbo->dmabuf_fd = dmabuf_fd;
    pbo->gem_handle = handle;
    pbo->offset = 0;
    pbo->size = alloc_size;
    pbo->modifier = DRM_FORMAT_MOD_LINEAR;
    return &pbo->base;
}

static struct gbm_bo *pvr_gbm_bo_import(struct gbm_device *gbm, uint32_t type,
                                        void *buffer, uint32_t usage) {
    if (!gbm || !buffer) {
        errno = EINVAL;
        return NULL;
    }
    int src_fd = -1;
    uint32_t width = 0, height = 0, stride = 0, offset = 0, format = 0;
    uint64_t modifier = DRM_FORMAT_MOD_LINEAR;

    if (type == GBM_BO_IMPORT_FD) {
        const struct gbm_import_fd_data *d = (const struct gbm_import_fd_data *)buffer;
        src_fd = d->fd;
        width = d->width;
        height = d->height;
        stride = d->stride;
        format = pvr_canonicalize_format(d->format);
    } else if (type == GBM_BO_IMPORT_FD_MODIFIER) {
        const struct gbm_import_fd_modifier_data *d =
            (const struct gbm_import_fd_modifier_data *)buffer;
        if (d->num_fds != 1 || d->strides[0] <= 0 || d->offsets[0] < 0) {
            errno = EINVAL;
            return NULL;
        }
        if (d->modifier != DRM_FORMAT_MOD_LINEAR && d->modifier != DRM_FORMAT_MOD_INVALID) {
            errno = EINVAL;
            return NULL;
        }
        src_fd = d->fds[0];
        width = d->width;
        height = d->height;
        stride = (uint32_t)d->strides[0];
        offset = (uint32_t)d->offsets[0];
        format = pvr_canonicalize_format(d->format);
        modifier = DRM_FORMAT_MOD_LINEAR;
    } else {
        errno = ENOSYS;
        return NULL;
    }

    uint32_t bpp = pvr_format_bpp(format);
    if (src_fd < 0 || width == 0 || height == 0 || !bpp ||
        !pvr_gbm_is_format_supported(gbm, format, usage)) {
        errno = EINVAL;
        return NULL;
    }
    if (width > UINT32_MAX / bpp || stride < width * bpp) {
        errno = EINVAL;
        return NULL;
    }
    if ((size_t)(height - 1U) > SIZE_MAX / (size_t)stride) {
        errno = EOVERFLOW;
        return NULL;
    }
    size_t row_span = (size_t)(height - 1U) * (size_t)stride;
    size_t last_row = (size_t)width * (size_t)bpp;
    if (row_span > SIZE_MAX - last_row || (size_t)offset > SIZE_MAX - (row_span + last_row)) {
        errno = EOVERFLOW;
        return NULL;
    }
    size_t min_len = (size_t)offset + row_span + last_row;
    off_t fd_len = lseek(src_fd, 0, SEEK_END);
    if (fd_len >= 0 && (size_t)fd_len < min_len) {
        errno = EINVAL;
        return NULL;
    }
    size_t buf_size = (fd_len > 0) ? (size_t)fd_len : min_len;

    int dup_fd = fcntl(src_fd, F_DUPFD_CLOEXEC, 0);
    if (dup_fd < 0)
        return NULL;

    uint32_t handle = pvr_prime_import(gbm->v0.fd, dup_fd);
    if (!handle) {
        int err = errno ? errno : EIO;
        close(dup_fd);
        errno = err;
        return NULL;
    }

    struct pvr_gbm_bo *pbo = calloc(1, sizeof(*pbo));
    if (!pbo) {
        pvr_gem_close(gbm->v0.fd, handle);
        close(dup_fd);
        errno = ENOMEM;
        return NULL;
    }
    pbo->base.gbm = gbm;
    pbo->base.v0.width = width;
    pbo->base.v0.height = height;
    pbo->base.v0.stride = stride;
    pbo->base.v0.format = format;
    pbo->base.v0.handle.u32 = handle;
    pbo->dmabuf_fd = dup_fd;
    pbo->gem_handle = handle;
    pbo->offset = offset;
    pbo->size = buf_size;
    pbo->modifier = modifier;
    return &pbo->base;
}

static void *pvr_gbm_bo_map(struct gbm_bo *bo, uint32_t x, uint32_t y,
                            uint32_t width, uint32_t height, uint32_t flags,
                            uint32_t *stride, void **map_data) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo || !stride || !map_data || pbo->dmabuf_fd < 0) {
        errno = EINVAL;
        return NULL;
    }
    uint32_t bpp = pvr_format_bpp(pbo->base.v0.format);
    if (!bpp || x >= pbo->base.v0.width || y >= pbo->base.v0.height ||
        width == 0 || height == 0 ||
        width > pbo->base.v0.width - x || height > pbo->base.v0.height - y) {
        errno = EINVAL;
        return NULL;
    }

    int prot = 0;
    uint64_t sync_flags = 0;
    if (flags & GBM_BO_TRANSFER_READ) {
        prot |= PROT_READ;
        sync_flags |= DMA_BUF_SYNC_READ;
    }
    if (flags & GBM_BO_TRANSFER_WRITE) {
        prot |= PROT_WRITE;
        sync_flags |= DMA_BUF_SYNC_WRITE;
    }
    if (!prot) {
        prot = PROT_READ | PROT_WRITE;
        sync_flags = DMA_BUF_SYNC_RW;
    }

    struct pvr_gbm_map *mp = calloc(1, sizeof(*mp));
    if (!mp) {
        errno = ENOMEM;
        return NULL;
    }
    void *ptr = mmap(NULL, pbo->size, prot, MAP_SHARED, pbo->dmabuf_fd, 0);
    if (ptr == MAP_FAILED) {
        int err = errno;
        free(mp);
        errno = err;
        return NULL;
    }
    struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_START | sync_flags };
    (void)ioctl(pbo->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &sync);

    mp->base = ptr;
    mp->len = pbo->size;
    mp->sync_flags = sync_flags;
    *map_data = mp;
    *stride = pbo->base.v0.stride;
    return (uint8_t *)ptr + (size_t)pbo->offset +
           (size_t)y * (size_t)pbo->base.v0.stride + (size_t)x * bpp;
}

static void pvr_gbm_bo_unmap(struct gbm_bo *bo, void *map_data) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    struct pvr_gbm_map *mp = (struct pvr_gbm_map *)map_data;
    if (!mp) return;
    if (pbo && pbo->dmabuf_fd >= 0) {
        struct dma_buf_sync sync = { .flags = DMA_BUF_SYNC_END | mp->sync_flags };
        (void)ioctl(pbo->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &sync);
    }
    if (mp->base && mp->base != MAP_FAILED)
        munmap(mp->base, mp->len);
    free(mp);
}

static int pvr_gbm_bo_write(struct gbm_bo *bo, const void *buf, size_t data) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo || !buf || pbo->dmabuf_fd < 0 || data > pbo->size - pbo->offset) {
        errno = EINVAL;
        return -1;
    }
    void *ptr = mmap(NULL, pbo->size, PROT_WRITE, MAP_SHARED, pbo->dmabuf_fd, 0);
    if (ptr == MAP_FAILED)
        return -1;
    struct dma_buf_sync s_start = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE };
    (void)ioctl(pbo->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &s_start);
    memcpy((uint8_t *)ptr + pbo->offset, buf, data);
    struct dma_buf_sync s_end = { .flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE };
    (void)ioctl(pbo->dmabuf_fd, DMA_BUF_IOCTL_SYNC, &s_end);
    munmap(ptr, pbo->size);
    return 0;
}

static int pvr_gbm_bo_get_fd(struct gbm_bo *bo) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo || pbo->dmabuf_fd < 0) {
        errno = EINVAL;
        return -1;
    }
    return fcntl(pbo->dmabuf_fd, F_DUPFD_CLOEXEC, 0);
}

static int pvr_gbm_bo_get_planes(struct gbm_bo *bo) {
    (void)bo;
    return 1;
}

static union gbm_bo_handle pvr_gbm_bo_get_handle(struct gbm_bo *bo, int plane) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    union gbm_bo_handle h = { .s32 = -1 };
    if (!pbo || plane != 0) {
        errno = EINVAL;
        return h;
    }
    h.u32 = pbo->gem_handle;
    return h;
}

static int pvr_gbm_bo_get_plane_fd(struct gbm_bo *bo, int plane) {
    if (plane != 0) {
        errno = EINVAL;
        return -1;
    }
    return pvr_gbm_bo_get_fd(bo);
}

static uint32_t pvr_gbm_bo_get_stride(struct gbm_bo *bo, int plane) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo || plane != 0) return 0;
    return pbo->base.v0.stride;
}

static uint32_t pvr_gbm_bo_get_offset(struct gbm_bo *bo, int plane) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo || plane != 0) return 0;
    return pbo->offset;
}

static uint64_t pvr_gbm_bo_get_modifier(struct gbm_bo *bo) {
    struct pvr_gbm_bo *pbo = (struct pvr_gbm_bo *)bo;
    if (!pbo) return DRM_FORMAT_MOD_INVALID;
    return pbo->modifier;
}

static struct gbm_surface *pvr_gbm_surface_create(struct gbm_device *gbm,
                                                  uint32_t width, uint32_t height,
                                                  uint32_t format, uint32_t flags,
                                                  const uint64_t *modifiers,
                                                  const unsigned count) {
    (void)gbm; (void)width; (void)height; (void)format; (void)flags;
    (void)modifiers; (void)count;
    errno = ENOSYS;
    return NULL;
}

static struct gbm_bo *pvr_gbm_surface_lock_front_buffer(struct gbm_surface *s) {
    (void)s;
    errno = ENOSYS;
    return NULL;
}

static void pvr_gbm_surface_release_buffer(struct gbm_surface *s, struct gbm_bo *bo) {
    (void)s; (void)bo;
}

static int pvr_gbm_surface_has_free_buffers(struct gbm_surface *s) {
    (void)s;
    return 0;
}

static void pvr_gbm_surface_destroy(struct gbm_surface *s) {
    (void)s;
}

static void pvr_gbm_device_destroy(struct gbm_device *gbm) {
    struct pvr_gbm_device *pdev = (struct pvr_gbm_device *)gbm;
    if (!pdev) return;
    if (pdev->heap_fd >= 0)
        close(pdev->heap_fd);
    free(pdev);
}

static struct gbm_device *pvr_gbm_dummy(int fd) {
    (void)fd;
    return NULL;
}

static struct gbm_device *pvr_gbm_create_device(int fd, uint32_t gbm_backend_version) {
    if (fd < 0 || !pvr_is_drm_pvr(fd))
        return NULL;

    int heap_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
    if (heap_fd < 0)
        return NULL;

    struct pvr_gbm_device *pdev = calloc(1, sizeof(*pdev));
    if (!pdev) {
        close(heap_fd);
        return NULL;
    }

    uint32_t ver = gbm_backend_version;
    if (ver > GBM_BACKEND_ABI_VERSION)
        ver = GBM_BACKEND_ABI_VERSION;

    pdev->heap_fd = heap_fd;
    pdev->base.dummy = pvr_gbm_dummy;
    pdev->base.v0.backend_version = ver;
    pdev->base.v0.fd = fd;
    pdev->base.v0.name = "pvr";
    pdev->base.v0.destroy = pvr_gbm_device_destroy;
    pdev->base.v0.is_format_supported = pvr_gbm_is_format_supported;
    pdev->base.v0.get_format_modifier_plane_count = pvr_gbm_get_format_modifier_plane_count;
    pdev->base.v0.bo_create = pvr_gbm_bo_create;
    pdev->base.v0.bo_import = pvr_gbm_bo_import;
    pdev->base.v0.bo_map = pvr_gbm_bo_map;
    pdev->base.v0.bo_unmap = pvr_gbm_bo_unmap;
    pdev->base.v0.bo_write = pvr_gbm_bo_write;
    pdev->base.v0.bo_get_fd = pvr_gbm_bo_get_fd;
    pdev->base.v0.bo_get_planes = pvr_gbm_bo_get_planes;
    pdev->base.v0.bo_get_handle = pvr_gbm_bo_get_handle;
    pdev->base.v0.bo_get_plane_fd = pvr_gbm_bo_get_plane_fd;
    pdev->base.v0.bo_get_stride = pvr_gbm_bo_get_stride;
    pdev->base.v0.bo_get_offset = pvr_gbm_bo_get_offset;
    pdev->base.v0.bo_get_modifier = pvr_gbm_bo_get_modifier;
    pdev->base.v0.bo_destroy = pvr_gbm_bo_destroy;
    pdev->base.v0.surface_create = pvr_gbm_surface_create;
    pdev->base.v0.surface_lock_front_buffer = pvr_gbm_surface_lock_front_buffer;
    pdev->base.v0.surface_release_buffer = pvr_gbm_surface_release_buffer;
    pdev->base.v0.surface_has_free_buffers = pvr_gbm_surface_has_free_buffers;
    pdev->base.v0.surface_destroy = pvr_gbm_surface_destroy;

    return &pdev->base;
}

static const struct gbm_backend g_pvr_gbm_backend = {
    .v0 = {
        .backend_version = GBM_BACKEND_ABI_VERSION,
        .backend_name = "pvr",
        .create_device = pvr_gbm_create_device,
    },
};

__attribute__((visibility("default")))
const struct gbm_backend *gbmint_get_backend(const struct gbm_core *gbm_core) {
    g_gbm_core = gbm_core;
    return &g_pvr_gbm_backend;
}
