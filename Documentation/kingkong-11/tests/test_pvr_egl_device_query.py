#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for EGL_EXT_device_query exports in pvr_egl_bridge.c (#93).

Verifies that libEGL.so.1 exports and returns via eglGetProcAddress() every
entry point required by the advertised EGL_EXT_device_base / EGL_EXT_device_query
extensions, including eglQueryDeviceAttribEXT, and handles attribute queries
safely without null function-pointer calls.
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
EGL_BRIDGE_C = SHIM_DIR / "pvr_egl_bridge.c"
PVR_ROOT = Path("/opt/pvr-ddk-1.15")

PROBE_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int EGLBoolean;
typedef int EGLint;
typedef intptr_t EGLAttrib;
typedef void *EGLDisplay;
typedef void (*fn_t)(void);

#define EGL_NO_DISPLAY ((EGLDisplay)0)
#define EGL_DEFAULT_DISPLAY ((void *)0)
#define EGL_EXTENSIONS 0x3055
#define EGL_DEVICE_EXT 0x322C
#define EGL_DRM_DEVICE_FILE_EXT 0x3233
#define EGL_DRM_RENDER_NODE_FILE_EXT 0x3377
#define EGL_DRM_MASTER_FD_EXT 0x3376

int main(void) {
    void *h = dlopen("libEGL.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 2;
    }

    fn_t (*gpa)(const char *) = dlsym(h, "eglGetProcAddress");
    const char *(*qstr)(EGLDisplay, EGLint) = dlsym(h, "eglQueryString");
    EGLDisplay (*getdpy)(void *) = dlsym(h, "eglGetDisplay");
    EGLBoolean (*init)(EGLDisplay, EGLint *, EGLint *) = dlsym(h, "eglInitialize");
    EGLBoolean (*term)(EGLDisplay) = dlsym(h, "eglTerminate");
    if (!gpa || !qstr || !getdpy || !init || !term)
        return 3;

    const char *client_exts = qstr(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!client_exts || !strstr(client_exts, "EGL_EXT_device_query") ||
        !strstr(client_exts, "EGL_EXT_device_base") ||
        !strstr(client_exts, "EGL_EXT_device_enumeration")) {
        fprintf(stderr, "missing device extension in: %s\n", client_exts ? client_exts : "(null)");
        return 4;
    }

    const char *names[] = {
        "eglQueryDevicesEXT",
        "eglQueryDeviceStringEXT",
        "eglQueryDeviceAttribEXT",
        "eglQueryDisplayAttribEXT",
    };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (!gpa(names[i]) || !dlsym(h, names[i])) {
            fprintf(stderr, "missing proc %s (gpa=%p dlsym=%p)\n",
                    names[i], (void *)gpa(names[i]), dlsym(h, names[i]));
            return 5;
        }
    }

    EGLBoolean (*qdevs)(EGLint, void **, EGLint *) =
        (EGLBoolean (*)(EGLint, void **, EGLint *))gpa("eglQueryDevicesEXT");
    const char *(*qdevstr)(void *, EGLint) =
        (const char *(*)(void *, EGLint))gpa("eglQueryDeviceStringEXT");
    EGLBoolean (*qdevattr)(void *, EGLint, EGLAttrib *) =
        (EGLBoolean (*)(void *, EGLint, EGLAttrib *))gpa("eglQueryDeviceAttribEXT");
    EGLBoolean (*qdpyattr)(EGLDisplay, EGLint, EGLAttrib *) =
        (EGLBoolean (*)(EGLDisplay, EGLint, EGLAttrib *))gpa("eglQueryDisplayAttribEXT");

    void *devs[4] = {0};
    EGLint ndev = 0;
    if (!qdevs(4, devs, &ndev) || ndev < 1 || !devs[0])
        return 6;
    if (!qdevstr(devs[0], EGL_DRM_RENDER_NODE_FILE_EXT))
        return 7;

    EGLAttrib val = 0x1234;
    if (qdevattr(devs[0], EGL_DRM_MASTER_FD_EXT, &val) != 0 || val != 0x1234)
        return 8;
    if (qdevattr(NULL, EGL_DRM_MASTER_FD_EXT, &val) != 0)
        return 9;
    if (qdevattr(devs[0], EGL_DRM_MASTER_FD_EXT, NULL) != 0)
        return 10;

    EGLDisplay dpy = getdpy(EGL_DEFAULT_DISPLAY);
    EGLint maj = 0, min = 0;
    if (!dpy || !init(dpy, &maj, &min))
        return 11;
    EGLAttrib dpy_dev = 0;
    if (!qdpyattr(dpy, EGL_DEVICE_EXT, &dpy_dev) || (void *)(uintptr_t)dpy_dev != devs[0]) {
        term(dpy);
        return 12;
    }
    term(dpy);
    dlclose(h);
    printf("EGL_DEVICE_QUERY_OK ndev=%d render=%s\n",
           ndev, qdevstr ? "ok" : "bad");
    return 0;
}
"""


class TestPvrEglDeviceQuery(unittest.TestCase):
    def test_egl_bridge_exports_query_device_attrib(self) -> None:
        src = EGL_BRIDGE_C.read_text(encoding="utf-8")
        for sym in (
            "eglQueryDevicesEXT",
            "eglQueryDeviceAttribEXT",
            "eglQueryDeviceStringEXT",
            "eglQueryDisplayAttribEXT",
        ):
            self.assertIn(f'"{sym}"', src)
            self.assertIn(f"{sym}(", src)

    def test_dlopen_egl_device_query_entrypoints(self) -> None:
        if not (PVR_ROOT / "egl/libEGL_mtk.so").exists():
            self.skipTest("PowerVR DDK blobs not present on host")
        if not shutil.which("aarch64-linux-gnu-gcc") or not shutil.which("gcc"):
            self.skipTest("GCC toolchain not present")

        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            shim_copy = tmp_path / "shim_src"
            shutil.copytree(
                SHIM_DIR,
                shim_copy,
                ignore=shutil.ignore_patterns(
                    "out", "gen_libc*", "gen_libm*", "gen_libz*",
                    "gen_libdl*", "gen_liblog*", "gen_libnativewindow*",
                    "gen_gles2*", "gen_empty.c",
                ),
            )
            out_dir = tmp_path / "out"
            subprocess.run(
                ["bash", str(shim_copy / "build.sh"), str(out_dir)],
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )

            probe_src = tmp_path / "probe.c"
            probe_bin = tmp_path / "probe"
            probe_src.write_text(PROBE_C, encoding="utf-8")
            subprocess.run(
                ["gcc", "-O2", "-Wall", "-Wextra", str(probe_src), "-o", str(probe_bin), "-ldl"],
                check=True,
            )

            env = os.environ.copy()
            env["PVR_DDK_ROOT"] = str(PVR_ROOT)
            env["LD_LIBRARY_PATH"] = f"{out_dir / 'glibc-gl'}:{out_dir}:{PVR_ROOT / 'lib64'}"
            res = subprocess.run(
                [str(probe_bin)],
                env=env,
                timeout=15,
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            self.assertIn("EGL_DEVICE_QUERY_OK ndev=1", res.stdout)


if __name__ == "__main__":
    unittest.main()
