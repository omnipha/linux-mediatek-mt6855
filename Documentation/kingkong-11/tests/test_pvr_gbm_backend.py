#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for pvr_gbm.so and Chromium fence filtering (#93).

Covers:
1. tools/mt6855-pvr-shim/pvr_gbm.c compiles cleanly with -Wall -Wextra -Werror
   and links only against glibc (zero vendor blob dependencies).
2. Against live /dev/dri/renderD128 via GBM_BACKENDS_PATH:
   - gbm_create_device returns backend "pvr" (while /dev/dri/card0 stays "drm").
   - gbm_device_is_format_supported accepts the 6 linear packed RGB formats
     from libIMGegl.so and rejects NV12 / unknown formats / GBM_BO_USE_PROTECTED.
   - gbm_bo_create, gbm_bo_create_with_modifiers (LINEAR/INVALID accepted,
     unknown tiled modifier rejected), odd sizes (13x17), 1080x2400,
     gbm_bo_get_handle, gbm_bo_get_fd_for_plane, gbm_bo_map/unmap, and
     gbm_bo_import (FD and FD_MODIFIER) all behave properly.
   - PowerVR EGL imports a pvr_gbm.so buffer via EGL_LINUX_DMA_BUF_EXT as an
     FBO renderbuffer and GL_TEXTURE_2D, clears to RGBA(64,128,191,255), and
     both glReadPixels and gbm_bo_map observe the rendered pixels.
3. pvr_egl_bridge.c keeps EGL_ANDROID_native_fence_sync by default (for keel)
   and strips it cleanly when PVR_DISABLE_NATIVE_FENCE_SYNC=1.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
SHIM_DIR = REPO_ROOT / "tools/mt6855-pvr-shim"
PVR_GBM_C = SHIM_DIR / "pvr_gbm.c"
EGL_BRIDGE_C = SHIM_DIR / "pvr_egl_bridge.c"
PVR_ROOT = Path("/opt/pvr-ddk-1.15")
RENDER_NODE = Path("/dev/dri/renderD128")
CARD0_NODE = Path("/dev/dri/card0")
DMA_HEAP = Path("/dev/dma_heap/system")
LIBGBM = Path("/usr/lib/aarch64-linux-gnu/libgbm.so.1")
DRI_GBM = Path("/usr/lib/aarch64-linux-gnu/gbm/dri_gbm.so")

PROBE_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PVR_FOURCC(a, b, c, d) \
    ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))
#define FMT_AR24 PVR_FOURCC('A', 'R', '2', '4')
#define FMT_AB24 PVR_FOURCC('A', 'B', '2', '4')
#define FMT_XR24 PVR_FOURCC('X', 'R', '2', '4')
#define FMT_XB24 PVR_FOURCC('X', 'B', '2', '4')
#define FMT_AB30 PVR_FOURCC('A', 'B', '3', '0')
#define FMT_RG16 PVR_FOURCC('R', 'G', '1', '6')
#define FMT_NV12 PVR_FOURCC('N', 'V', '1', '2')

#define USE_SCANOUT   (1U << 0)
#define USE_RENDERING (1U << 2)
#define USE_PROTECTED (1U << 5)
#define MOD_LINEAR    0ULL
#define MOD_INVALID   0x00ffffffffffffffULL
#define MOD_FAKE      0x0100000000000099ULL
#define IMPORT_FD     0x5503U
#define IMPORT_FD_MOD 0x5504U
#define TRANSFER_RW   3U

struct import_fd_data {
    int fd;
    uint32_t width, height, stride, format;
};
struct import_fd_mod_data {
    uint32_t width, height, format, num_fds;
    int fds[4], strides[4], offsets[4];
    uint64_t modifier;
};
union bo_handle { void *ptr; int32_t s32; uint32_t u32; int64_t s64; uint64_t u64; };

typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef void *EGLImageKHR;

#define EGL_NO_CONTEXT ((EGLContext)0)
#define EGL_NO_IMAGE_KHR ((EGLImageKHR)0)
#define EGL_NONE 0x3038
#define EGL_RED_SIZE 0x3024
#define EGL_GREEN_SIZE 0x3023
#define EGL_BLUE_SIZE 0x3022
#define EGL_ALPHA_SIZE 0x3021
#define EGL_RENDERABLE_TYPE 0x3040
#define EGL_OPENGL_ES2_BIT 0x0004
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_WIDTH 0x3057
#define EGL_HEIGHT 0x3056
#define EGL_LINUX_DMA_BUF_EXT 0x3270
#define EGL_LINUX_DRM_FOURCC_EXT 0x3271
#define EGL_DMA_BUF_PLANE0_FD_EXT 0x3272
#define EGL_DMA_BUF_PLANE0_OFFSET_EXT 0x3273
#define EGL_DMA_BUF_PLANE0_PITCH_EXT 0x3274
#define EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT 0x3443
#define EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT 0x3444

int main(void) {
    void *hgbm = dlopen("/usr/lib/aarch64-linux-gnu/libgbm.so.1", RTLD_NOW);
    if (!hgbm) { fprintf(stderr, "dlopen libgbm: %s\n", dlerror()); return 2; }

    void *(*gbm_create_device)(int) = dlsym(hgbm, "gbm_create_device");
    void (*gbm_device_destroy)(void *) = dlsym(hgbm, "gbm_device_destroy");
    const char *(*gbm_device_get_backend_name)(void *) = dlsym(hgbm, "gbm_device_get_backend_name");
    int (*gbm_device_is_format_supported)(void *, uint32_t, uint32_t) = dlsym(hgbm, "gbm_device_is_format_supported");
    void *(*gbm_bo_create)(void *, uint32_t, uint32_t, uint32_t, uint32_t) = dlsym(hgbm, "gbm_bo_create");
    void *(*gbm_bo_create_with_modifiers)(void *, uint32_t, uint32_t, uint32_t, const uint64_t *, unsigned int) = dlsym(hgbm, "gbm_bo_create_with_modifiers");
    void *(*gbm_bo_import)(void *, uint32_t, void *, uint32_t) = dlsym(hgbm, "gbm_bo_import");
    void (*gbm_bo_destroy)(void *) = dlsym(hgbm, "gbm_bo_destroy");
    union bo_handle (*gbm_bo_get_handle)(void *) = dlsym(hgbm, "gbm_bo_get_handle");
    int (*gbm_bo_get_fd_for_plane)(void *, int) = dlsym(hgbm, "gbm_bo_get_fd_for_plane");
    uint32_t (*gbm_bo_get_stride_for_plane)(void *, int) = dlsym(hgbm, "gbm_bo_get_stride_for_plane");
    uint64_t (*gbm_bo_get_modifier)(void *) = dlsym(hgbm, "gbm_bo_get_modifier");
    void *(*gbm_bo_map)(void *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t *, void **) = dlsym(hgbm, "gbm_bo_map");
    void (*gbm_bo_unmap)(void *, void *) = dlsym(hgbm, "gbm_bo_unmap");

    int rfd = open("/dev/dri/renderD128", O_RDWR | O_CLOEXEC);
    if (rfd < 0) return 3;
    void *dev = gbm_create_device(rfd);
    if (!dev) return 4;
    if (strcmp(gbm_device_get_backend_name(dev), "pvr") != 0) return 5;

    uint32_t ok_fmts[] = { FMT_AB30, FMT_AR24, FMT_AB24, FMT_XR24, FMT_XB24, FMT_RG16 };
    for (size_t i = 0; i < sizeof(ok_fmts) / sizeof(ok_fmts[0]); i++) {
        if (!gbm_device_is_format_supported(dev, ok_fmts[i], USE_SCANOUT | USE_RENDERING)) return 6;
        if (gbm_device_is_format_supported(dev, ok_fmts[i], USE_PROTECTED)) return 7;
    }
    if (gbm_device_is_format_supported(dev, FMT_NV12, USE_SCANOUT)) return 8;
    if (gbm_device_is_format_supported(dev, 0x12345678U, USE_SCANOUT)) return 9;

    uint64_t bad_mod = MOD_FAKE;
    if (gbm_bo_create_with_modifiers(dev, 64, 64, FMT_AR24, &bad_mod, 1) != NULL) return 10;

    uint64_t mods[] = { MOD_LINEAR, MOD_INVALID };
    void *bo_odd = gbm_bo_create_with_modifiers(dev, 13, 17, FMT_AR24, mods, 2);
    if (!bo_odd) return 11;
    if (gbm_bo_get_stride_for_plane(bo_odd, 0) != 64) return 12;
    if (gbm_bo_get_modifier(bo_odd) != MOD_LINEAR) return 13;
    if (gbm_bo_get_handle(bo_odd).u32 == 0) return 14;
    gbm_bo_destroy(bo_odd);

    void *bo_big = gbm_bo_create(dev, 1080, 2400, FMT_AB24, USE_SCANOUT | USE_RENDERING);
    if (!bo_big) return 15;
    uint32_t stride = gbm_bo_get_stride_for_plane(bo_big, 0);
    int bo_fd = gbm_bo_get_fd_for_plane(bo_big, 0);
    if (bo_fd < 0 || stride < 1080 * 4 || (stride & 63) != 0) return 16;

    /* Round-trip import via FD and FD_MODIFIER */
    struct import_fd_data ifd = { .fd = bo_fd, .width = 1080, .height = 2400, .stride = stride, .format = FMT_AB24 };
    void *imp1 = gbm_bo_import(dev, IMPORT_FD, &ifd, USE_SCANOUT);
    if (!imp1) return 17;
    gbm_bo_destroy(imp1);

    struct import_fd_mod_data imd = {
        .width = 1080, .height = 2400, .format = FMT_AB24, .num_fds = 1,
        .fds = { bo_fd, -1, -1, -1 }, .strides = { (int)stride, 0, 0, 0 },
        .offsets = { 0, 0, 0, 0 }, .modifier = MOD_LINEAR,
    };
    void *imp2 = gbm_bo_import(dev, IMPORT_FD_MOD, &imd, USE_SCANOUT);
    if (!imp2) return 18;

    /* EGL import + FBO clear + glReadPixels + GL_TEXTURE_2D + gbm_bo_map readback */
    void *he = dlopen("libEGL.so.1", RTLD_NOW | RTLD_GLOBAL);
    void *hg = dlopen("libGLESv2.so.2", RTLD_NOW | RTLD_GLOBAL);
    if (!he || !hg) return 19;
    EGLDisplay (*eglGetDisplay)(void *) = dlsym(he, "eglGetDisplay");
    EGLBoolean (*eglInitialize)(EGLDisplay, EGLint *, EGLint *) = dlsym(he, "eglInitialize");
    EGLBoolean (*eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = dlsym(he, "eglChooseConfig");
    EGLContext (*eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = dlsym(he, "eglCreateContext");
    EGLSurface (*eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = dlsym(he, "eglCreatePbufferSurface");
    EGLBoolean (*eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = dlsym(he, "eglMakeCurrent");
    void *(*eglGetProcAddress)(const char *) = dlsym(he, "eglGetProcAddress");

    EGLDisplay dpy = eglGetDisplay(NULL);
    EGLint maj = 0, min = 0;
    if (!eglInitialize(dpy, &maj, &min)) return 20;
    EGLint ca[] = { EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                    EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE };
    EGLConfig cfg = NULL; EGLint ncfg = 0;
    eglChooseConfig(dpy, ca, &cfg, 1, &ncfg);
    EGLint ctxa[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
    EGLContext ctx = eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctxa);
    EGLint pba[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    EGLSurface pb = eglCreatePbufferSurface(dpy, cfg, pba);
    if (!eglMakeCurrent(dpy, pb, pb, ctx)) return 21;

    EGLImageKHR (*createImg)(EGLDisplay, EGLContext, EGLenum, void *, const EGLint *) = eglGetProcAddress("eglCreateImageKHR");
    EGLBoolean (*destroyImg)(EGLDisplay, EGLImageKHR) = eglGetProcAddress("eglDestroyImageKHR");
    void (*rbStorage)(unsigned int, void *) = eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES");
    void (*texTarget)(unsigned int, void *) = eglGetProcAddress("glEGLImageTargetTexture2DOES");
    void (*genRb)(int, unsigned int *) = dlsym(hg, "glGenRenderbuffers");
    void (*bindRb)(unsigned int, unsigned int) = dlsym(hg, "glBindRenderbuffer");
    void (*genFb)(int, unsigned int *) = dlsym(hg, "glGenFramebuffers");
    void (*bindFb)(unsigned int, unsigned int) = dlsym(hg, "glBindFramebuffer");
    void (*fbRb)(unsigned int, unsigned int, unsigned int, unsigned int) = dlsym(hg, "glFramebufferRenderbuffer");
    unsigned int (*checkFb)(unsigned int) = dlsym(hg, "glCheckFramebufferStatus");
    void (*clearColor)(float, float, float, float) = dlsym(hg, "glClearColor");
    void (*clear)(unsigned int) = dlsym(hg, "glClear");
    void (*finish)(void) = dlsym(hg, "glFinish");
    void (*readPx)(int, int, int, int, unsigned int, unsigned int, void *) = dlsym(hg, "glReadPixels");
    void (*genTex)(int, unsigned int *) = dlsym(hg, "glGenTextures");
    void (*bindTex)(unsigned int, unsigned int) = dlsym(hg, "glBindTexture");
    unsigned int (*getErr)(void) = dlsym(hg, "glGetError");

    EGLint iattrs[] = {
        EGL_WIDTH, 1080, EGL_HEIGHT, 2400,
        EGL_LINUX_DRM_FOURCC_EXT, (EGLint)FMT_AB24,
        EGL_DMA_BUF_PLANE0_FD_EXT, bo_fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, 0,
        EGL_DMA_BUF_PLANE0_PITCH_EXT, (EGLint)stride,
        EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, 0,
        EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, 0,
        EGL_NONE
    };
    EGLImageKHR img = createImg(dpy, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, NULL, iattrs);
    if (img == EGL_NO_IMAGE_KHR) return 22;
    unsigned int rbo = 0, fbo = 0, tex = 0;
    genRb(1, &rbo); bindRb(0x8D41, rbo); rbStorage(0x8D41, img);
    genFb(1, &fbo); bindFb(0x8D40, fbo); fbRb(0x8D40, 0x8CE0, 0x8D41, rbo);
    if (checkFb(0x8D40) != 0x8CD5 || getErr() != 0) return 23;
    clearColor(0.25f, 0.5f, 0.75f, 1.0f); clear(0x4000); finish();
    uint8_t px[4] = {0};
    readPx(540, 1200, 1, 1, 0x1908, 0x1401, px);
    if (px[0] != 64 || px[1] != 128 || px[2] != 191 || px[3] != 255) return 24;
    genTex(1, &tex); bindTex(0x0DE1, tex); texTarget(0x0DE1, img);
    if (getErr() != 0) return 25;

    uint32_t mstride = 0; void *mdata = NULL;
    uint8_t *mptr = gbm_bo_map(imp2, 540, 1200, 1, 1, TRANSFER_RW, &mstride, &mdata);
    if (!mptr || mstride != stride) return 26;
    if (mptr[0] != 64 || mptr[1] != 128 || mptr[2] != 191 || mptr[3] != 255) return 27;
    gbm_bo_unmap(imp2, mdata);

    destroyImg(dpy, img);
    gbm_bo_destroy(imp2);
    close(bo_fd);
    gbm_bo_destroy(bo_big);
    gbm_device_destroy(dev);
    close(rfd);

    int cfd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (cfd >= 0) {
        void *cdev = gbm_create_device(cfd);
        if (!cdev || strcmp(gbm_device_get_backend_name(cdev), "drm") != 0) return 28;
        gbm_device_destroy(cdev);
        close(cfd);
    }

    printf("PVR_GBM_BACKEND_OK\n");
    return 0;
}
"""

FENCE_PROBE_PY = r"""
import ctypes
egl = ctypes.CDLL("libEGL.so.1")
egl.eglGetDisplay.argtypes = [ctypes.c_void_p]
egl.eglGetDisplay.restype = ctypes.c_void_p
egl.eglInitialize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
egl.eglInitialize.restype = ctypes.c_uint
egl.eglQueryString.argtypes = [ctypes.c_void_p, ctypes.c_int]
egl.eglQueryString.restype = ctypes.c_char_p
egl.eglTerminate.argtypes = [ctypes.c_void_p]
dpy = egl.eglGetDisplay(None)
maj, minv = ctypes.c_int(), ctypes.c_int()
assert egl.eglInitialize(dpy, ctypes.byref(maj), ctypes.byref(minv))
exts = (egl.eglQueryString(dpy, 0x3055) or b"").decode("ascii", "replace")
egl.eglTerminate(dpy)
assert "EGL_KHR_fence_sync" in exts
assert "  " not in exts
print("HAS_NATIVE_FENCE=" + ("1" if "EGL_ANDROID_native_fence_sync" in exts else "0"))
"""


class TestPvrGbmBackend(unittest.TestCase):
    def test_pvr_gbm_builds_with_werror_and_only_libc(self) -> None:
        if not shutil.which("aarch64-linux-gnu-gcc"):
            self.skipTest("aarch64-linux-gnu-gcc not present")
        with tempfile.TemporaryDirectory() as tmp:
            out_so = Path(tmp) / "pvr_gbm.so"
            subprocess.run(
                [
                    "aarch64-linux-gnu-gcc", "-O2", "-fPIC", "-Wall", "-Wextra",
                    "-Werror", "-shared", "-Wl,-soname,pvr_gbm.so",
                    str(PVR_GBM_C), "-o", str(out_so),
                ],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            res = subprocess.run(
                ["ldd", str(out_so)],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            libs = [ln.strip().split()[0] for ln in res.stdout.splitlines() if ln.strip()]
            for lib in libs:
                self.assertIn(lib, ("linux-vdso.so.1", "libc.so.6", "/lib/ld-linux-aarch64.so.1"))

    def test_live_pvr_gbm_alloc_map_import_and_egl_render(self) -> None:
        for path in (PVR_ROOT / "egl/libEGL_mtk.so", PVR_ROOT / "shim/glibc-gl/libEGL.so.1",
                     RENDER_NODE, DMA_HEAP, LIBGBM, DRI_GBM):
            if not path.exists():
                self.skipTest(f"missing live runtime prerequisite: {path}")
        if not shutil.which("aarch64-linux-gnu-gcc"):
            self.skipTest("aarch64-linux-gnu-gcc not present")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            gdir = tmp_path / "gbm"
            gdir.mkdir()
            os.symlink(DRI_GBM, gdir / "dri_gbm.so")
            subprocess.run(
                [
                    "aarch64-linux-gnu-gcc", "-O2", "-fPIC", "-Wall", "-Wextra",
                    "-Werror", "-shared", "-Wl,-soname,pvr_gbm.so",
                    str(PVR_GBM_C), "-o", str(gdir / "pvr_gbm.so"),
                ],
                check=True,
            )
            probe_c = tmp_path / "probe.c"
            probe_bin = tmp_path / "probe"
            probe_c.write_text(PROBE_C, encoding="utf-8")
            subprocess.run(
                ["aarch64-linux-gnu-gcc", "-O2", "-Wall", "-Wextra", str(probe_c), "-o", str(probe_bin), "-ldl"],
                check=True,
            )
            env = os.environ.copy()
            env["PVR_DDK_ROOT"] = str(PVR_ROOT)
            env["LD_LIBRARY_PATH"] = f"{PVR_ROOT / 'shim/glibc-gl'}:{PVR_ROOT / 'shim'}:{PVR_ROOT / 'lib64'}"
            env["GBM_BACKENDS_PATH"] = str(gdir)
            res = subprocess.run(
                [str(probe_bin)],
                env=env,
                timeout=15,
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            self.assertIn("PVR_GBM_BACKEND_OK", res.stdout)

    def test_egl_native_fence_sync_filter_preserves_default(self) -> None:
        src = EGL_BRIDGE_C.read_text(encoding="utf-8")
        self.assertIn("EGL_ANDROID_native_fence_sync", src)
        self.assertIn("PVR_DISABLE_NATIVE_FENCE_SYNC", src)
        if not (PVR_ROOT / "shim/glibc-gl/libEGL.so.1").exists():
            self.skipTest("live libEGL.so.1 not installed")

        base_env = os.environ.copy()
        base_env["PVR_DDK_ROOT"] = str(PVR_ROOT)
        base_env["LD_LIBRARY_PATH"] = f"{PVR_ROOT / 'shim/glibc-gl'}:{PVR_ROOT / 'shim'}:{PVR_ROOT / 'lib64'}"

        env_default = base_env.copy()
        env_default.pop("PVR_DISABLE_NATIVE_FENCE_SYNC", None)
        r_def = subprocess.run(
            [sys.executable, "-c", FENCE_PROBE_PY],
            env=env_default, timeout=15, check=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertIn("HAS_NATIVE_FENCE=1", r_def.stdout)

        env_off = base_env.copy()
        env_off["PVR_DISABLE_NATIVE_FENCE_SYNC"] = "1"
        r_off = subprocess.run(
            [sys.executable, "-c", FENCE_PROBE_PY],
            env=env_off, timeout=15, check=True,
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True,
        )
        self.assertIn("HAS_NATIVE_FENCE=0", r_off.stdout)


if __name__ == "__main__":
    unittest.main()
