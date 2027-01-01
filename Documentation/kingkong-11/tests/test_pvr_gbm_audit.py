#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for the PowerVR DDK 1.15 / Mesa libgbm boundary (#93).

Verifies the measured ABI boundary and pvr_gbm.so fix behind the Chromium
Wayland GPU-child GBM failure:
1. pvr_egl_bridge.c does not advertise unsupported EGL GBM / DMA-BUF export
   extensions (EGL_KHR_platform_gbm, EGL_MESA_platform_gbm,
   EGL_MESA_image_dma_buf_export).
2. On the live device, libIMGegl.so exposes import-only DMA-BUF extensions
   (16 formats, DRM_FORMAT_MOD_LINEAR only) with NULL export entry points,
   /dev/dri/renderD128 ("pvr") still rejects raw DRM_IOCTL_MODE_CREATE_DUMB
   with EACCES (DRM core !DRM_RENDER_ALLOW) while supporting PRIME
   import/export on /dev/dma_heap/system, and Mesa libgbm.so.1 loads
   pvr_gbm.so ("pvr") on /dev/dri/renderD128 and allocates AR24
   SCANOUT|RENDERING buffers cleanly while keeping dri_gbm.so ("drm") on
   /dev/dri/card0.
3. GPU-STATUS.md records the missing vendor interfaces, the pvr_gbm.so fix,
   and keeps the omnipha-browser Mesa workaround (4f849ab) referenced.
"""

from __future__ import annotations

import os
import subprocess
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

TESTS_DIR = Path(__file__).resolve().parent
REPO_ROOT = TESTS_DIR.parent.parent.parent
EGL_BRIDGE_C = REPO_ROOT / "tools/mt6855-pvr-shim/pvr_egl_bridge.c"
GPU_STATUS_MD = REPO_ROOT / "Documentation/kingkong-11/GPU-STATUS.md"
PVR_ROOT = Path("/opt/pvr-ddk-1.15")
RENDER_NODE = Path("/dev/dri/renderD128")
DMA_HEAP = Path("/dev/dma_heap/system")
LIBGBM = Path("/usr/lib/aarch64-linux-gnu/libgbm.so.1")
GBM_BACKENDS_DIR = Path("/usr/lib/aarch64-linux-gnu/gbm")

LIVE_PROBE_PY = r"""
import ctypes
import errno
import fcntl
import os
import struct

# 1. Verify /dev/dri/renderD128 driver name ("pvr"), CREATE_DUMB -> EACCES,
#    and PRIME FD<->handle import/export round-trip on /dev/dma_heap/system.
drm_fd = os.open("/dev/dri/renderD128", os.O_RDWR | os.O_CLOEXEC)
try:
    name_buf = ctypes.create_string_buffer(32)
    ver = bytearray(struct.pack("iii4xQQQQQQ", 0, 0, 0, 32, ctypes.addressof(name_buf), 0, 0, 0, 0))
    fcntl.ioctl(drm_fd, 0xc0406400, ver)  # DRM_IOCTL_VERSION
    maj, minv, pat, nlen, _, _, _, _, _ = struct.unpack("iii4xQQQQQQ", ver)
    drv_name = name_buf.raw[:nlen].rstrip(b"\x00").decode("ascii")
    assert drv_name == "pvr", f"unexpected DRM driver {drv_name!r}"

    dumb = bytearray(struct.pack("IIIIQQ", 64, 64, 32, 0, 0, 0))
    try:
        fcntl.ioctl(drm_fd, 0xc02064b2, dumb)  # DRM_IOCTL_MODE_CREATE_DUMB
        raise AssertionError("DRM_IOCTL_MODE_CREATE_DUMB unexpectedly succeeded on renderD128")
    except OSError as exc:
        assert exc.errno == errno.EACCES, f"expected EACCES, got {exc.errno}"

    heap_fd = os.open("/dev/dma_heap/system", os.O_RDONLY | os.O_CLOEXEC)
    try:
        alloc = bytearray(struct.pack("QIIQ", 4096, 0, os.O_RDWR | os.O_CLOEXEC, 0))
        fcntl.ioctl(heap_fd, 0xc0184800, alloc)  # DMA_HEAP_IOCTL_ALLOC
        _, dmabuf_fd, _, _ = struct.unpack("QIIQ", alloc)
        try:
            p2h = bytearray(struct.pack("IIi", 0, 0, dmabuf_fd))
            fcntl.ioctl(drm_fd, 0xc00c642e, p2h)  # DRM_IOCTL_PRIME_FD_TO_HANDLE
            handle, _, _ = struct.unpack("IIi", p2h)
            assert handle != 0
            try:
                h2p = bytearray(struct.pack("IIi", handle, os.O_CLOEXEC | os.O_RDWR, -1))
                fcntl.ioctl(drm_fd, 0xc00c642d, h2p)  # DRM_IOCTL_PRIME_HANDLE_TO_FD
                _, _, exported_fd = struct.unpack("IIi", h2p)
                assert exported_fd >= 0
                os.close(exported_fd)
            finally:
                fcntl.ioctl(drm_fd, 0x40086409, struct.pack("II", handle, 0))  # DRM_IOCTL_GEM_CLOSE
        finally:
            os.close(dmabuf_fd)
    finally:
        os.close(heap_fd)
finally:
    os.close(drm_fd)

# 2. Verify PVR EGL DMA-BUF import is present and MESA export is absent.
egl = ctypes.CDLL("libEGL.so.1")
egl.eglGetDisplay.argtypes = [ctypes.c_void_p]
egl.eglGetDisplay.restype = ctypes.c_void_p
egl.eglInitialize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int)]
egl.eglInitialize.restype = ctypes.c_uint
egl.eglTerminate.argtypes = [ctypes.c_void_p]
egl.eglTerminate.restype = ctypes.c_uint
egl.eglQueryString.argtypes = [ctypes.c_void_p, ctypes.c_int]
egl.eglQueryString.restype = ctypes.c_char_p
egl.eglGetProcAddress.argtypes = [ctypes.c_char_p]
egl.eglGetProcAddress.restype = ctypes.c_void_p

dpy = egl.eglGetDisplay(None)
assert dpy, "eglGetDisplay failed"
maj, minv = ctypes.c_int(), ctypes.c_int()
assert egl.eglInitialize(dpy, ctypes.byref(maj), ctypes.byref(minv)), "eglInitialize failed"
try:
    exts = (egl.eglQueryString(dpy, 0x3055) or b"").decode("ascii", "replace")
    assert "EGL_EXT_image_dma_buf_import" in exts
    assert "EGL_EXT_image_dma_buf_import_modifiers" in exts
    assert "EGL_MESA_image_dma_buf_export" not in exts

    assert egl.eglGetProcAddress(b"eglExportDMABUFImageQueryMESA") is None
    assert egl.eglGetProcAddress(b"eglExportDMABUFImageMESA") is None

    qfmt = ctypes.CFUNCTYPE(
        ctypes.c_uint, ctypes.c_void_p, ctypes.c_int,
        ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
    )(egl.eglGetProcAddress(b"eglQueryDmaBufFormatsEXT"))
    qmod = ctypes.CFUNCTYPE(
        ctypes.c_uint, ctypes.c_void_p, ctypes.c_int, ctypes.c_int,
        ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_uint),
        ctypes.POINTER(ctypes.c_int),
    )(egl.eglGetProcAddress(b"eglQueryDmaBufModifiersEXT"))

    n_fmt = ctypes.c_int()
    assert qfmt(dpy, 0, None, ctypes.byref(n_fmt)) and n_fmt.value == 16
    n_mod = ctypes.c_int()
    assert qmod(dpy, 0x34324241, 0, None, None, ctypes.byref(n_mod)) and n_mod.value == 1
    mods = (ctypes.c_uint64 * 1)()
    ext_only = (ctypes.c_uint * 1)()
    assert qmod(dpy, 0x34324241, 1, mods, ext_only, ctypes.byref(n_mod))
    assert mods[0] == 0 and ext_only[0] == 0
finally:
    egl.eglTerminate(dpy)

# 3. Verify Mesa libgbm loads pvr_gbm.so ("pvr") on renderD128 and allocates
#    AR24 SCANOUT|RENDERING buffers cleanly, while keeping dri_gbm.so ("drm")
#    on card0 (if accessible).
gbm = ctypes.CDLL("/usr/lib/aarch64-linux-gnu/libgbm.so.1", use_errno=True)
gbm.gbm_create_device.argtypes = [ctypes.c_int]
gbm.gbm_create_device.restype = ctypes.c_void_p
gbm.gbm_device_get_backend_name.argtypes = [ctypes.c_void_p]
gbm.gbm_device_get_backend_name.restype = ctypes.c_char_p
gbm.gbm_bo_create.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_uint32]
gbm.gbm_bo_create.restype = ctypes.c_void_p
gbm.gbm_bo_destroy.argtypes = [ctypes.c_void_p]
gbm.gbm_device_destroy.argtypes = [ctypes.c_void_p]

fd = os.open("/dev/dri/renderD128", os.O_RDWR | os.O_CLOEXEC)
try:
    dev = gbm.gbm_create_device(fd)
    assert dev, "gbm_create_device failed"
    try:
        bname = gbm.gbm_device_get_backend_name(dev)
        assert bname == b"pvr", f"unexpected gbm backend {bname!r}"
        bo = gbm.gbm_bo_create(dev, 64, 64, 0x34325241, 5)
        assert bo is not None, "gbm_bo_create(AR24, SCANOUT|RENDERING) failed on pvr_gbm.so"
        gbm.gbm_bo_destroy(bo)
    finally:
        gbm.gbm_device_destroy(dev)
finally:
    os.close(fd)

if os.path.exists("/dev/dri/card0") and os.access("/dev/dri/card0", os.R_OK | os.W_OK):
    cfd = os.open("/dev/dri/card0", os.O_RDWR | os.O_CLOEXEC)
    try:
        cdev = gbm.gbm_create_device(cfd)
        assert cdev, "gbm_create_device(card0) failed"
        try:
            cbname = gbm.gbm_device_get_backend_name(cdev)
            assert cbname == b"drm", f"unexpected card0 gbm backend {cbname!r}"
        finally:
            gbm.gbm_device_destroy(cdev)
    finally:
        os.close(cfd)

print("LIVE_PVR_GBM_BOUNDARY_OK")
"""


class TestPvrGbmAudit(unittest.TestCase):
    def test_shim_does_not_claim_gbm_or_dmabuf_export(self) -> None:
        src = EGL_BRIDGE_C.read_text(encoding="utf-8")
        self.assertNotIn("EGL_KHR_platform_gbm", src)
        self.assertNotIn("EGL_MESA_platform_gbm", src)
        self.assertNotIn("EGL_MESA_image_dma_buf_export", src)

    def test_gpu_status_documents_gbm_blocker_and_keeps_workaround(self) -> None:
        doc = GPU_STATUS_MD.read_text(encoding="utf-8")
        self.assertIn("DRM_IOCTL_MODE_CREATE_DUMB", doc)
        self.assertIn("EGL_MESA_image_dma_buf_export", doc)
        self.assertIn("GBM_BO_USE_SCANOUT", doc)
        self.assertIn("4f849ab", doc)

    def test_live_pvr_egl_and_gbm_boundary(self) -> None:
        required = [
            PVR_ROOT / "egl/libEGL_mtk.so",
            PVR_ROOT / "shim/glibc-gl/libEGL.so.1",
            RENDER_NODE,
            DMA_HEAP,
            LIBGBM,
        ]
        for path in required:
            if not path.exists():
                self.skipTest(f"missing live runtime prerequisite: {path}")

        self.assertTrue((GBM_BACKENDS_DIR / "dri_gbm.so").exists())
        self.assertTrue((GBM_BACKENDS_DIR / "pvr_gbm.so").exists())

        env = os.environ.copy()
        env["PVR_DDK_ROOT"] = str(PVR_ROOT)
        env["LD_LIBRARY_PATH"] = (
            f"{PVR_ROOT / 'shim/glibc-gl'}:{PVR_ROOT / 'shim'}:{PVR_ROOT / 'lib64'}"
        )
        res = subprocess.run(
            [sys.executable, "-c", LIVE_PROBE_PY],
            env=env,
            timeout=15,
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        self.assertIn("LIVE_PVR_GBM_BOUNDARY_OK", res.stdout)


if __name__ == "__main__":
    unittest.main()
