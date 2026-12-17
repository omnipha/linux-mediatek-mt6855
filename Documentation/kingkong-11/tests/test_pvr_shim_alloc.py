#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Regression tests for Bionic shim allocator interposition (#93).

Verifies that tools/mt6855-pvr-shim/shim_libc.c resolves heap allocator symbols
(malloc, calloc, realloc, free, aligned_alloc, mallinfo) from the host
process global scope (dlopen(NULL)) rather than bypassing interposers via
dlsym(h_libc, ...) or hitting RTLD_DEEPBIND self-lookup via RTLD_DEFAULT.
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
SHIM_LIBC_C = SHIM_DIR / "shim_libc.c"
PVR_LIB64 = Path("/opt/pvr-ddk-1.15/lib64")


HOST_INTERPOSE_C = r"""
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <vulkan/vulkan.h>

static char *arena = NULL;
static size_t used = 0;
static size_t free_calls = 0;

void *malloc(size_t sz) {
    if (!arena) {
        arena = mmap((void *)0x1800000000ULL, 32 * 1024 * 1024,
                     PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (arena == MAP_FAILED) abort();
    }
    size_t align = (sz + 15) & ~15ULL;
    if (align == 0) align = 16;
    if (used + align > 32 * 1024 * 1024) abort();
    void *p = arena + used;
    used += align;
    return p;
}

void free(void *p) {
    if (!p) return;
    if ((uintptr_t)p < (uintptr_t)arena || (uintptr_t)p >= (uintptr_t)arena + used) {
        fprintf(stderr, "non-arena pointer %p passed to interposed free()\n", p);
        abort();
    }
    free_calls++;
}

void *calloc(size_t n, size_t s) {
    void *p = malloc(n * s);
    memset(p, 0, n * s);
    return p;
}

void *realloc(void *p, size_t sz) {
    if (p && ((uintptr_t)p < (uintptr_t)arena || (uintptr_t)p >= (uintptr_t)arena + used)) {
        fprintf(stderr, "non-arena pointer %p passed to interposed realloc()\n", p);
        abort();
    }
    void *n = malloc(sz);
    if (p) memcpy(n, p, sz);
    return n;
}

int main(void) {
    uint32_t cnt = 0;
    VkResult r = vkEnumerateInstanceExtensionProperties(NULL, &cnt, NULL);
    if (r != VK_SUCCESS || cnt == 0) return 2;

    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkInstance inst = VK_NULL_HANDLE;
    r = vkCreateInstance(&ici, NULL, &inst);
    if (r != VK_SUCCESS || !inst) return 3;

    uint32_t pd_cnt = 0;
    r = vkEnumeratePhysicalDevices(inst, &pd_cnt, NULL);
    vkDestroyInstance(inst, NULL);
    if (r != VK_SUCCESS || pd_cnt == 0) return 4;

    if (free_calls == 0) return 5;
    printf("OK cnt=%u pd=%u free_calls=%zu\n", cnt, pd_cnt, free_calls);
    return 0;
}
"""

PRELOAD_ALLOC_C = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static char *arena = NULL;
static size_t used = 0;

void *malloc(size_t sz) {
    if (!arena) {
        arena = mmap(NULL, 32 * 1024 * 1024,
                     PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (arena == MAP_FAILED) abort();
    }
    size_t align = (sz + 15) & ~15ULL;
    if (align == 0) align = 16;
    if (used + align > 32 * 1024 * 1024) abort();
    void *p = arena + used;
    used += align;
    return p;
}

void free(void *p) {
    if (!p) return;
    if ((uintptr_t)p < (uintptr_t)arena || (uintptr_t)p >= (uintptr_t)arena + used) {
        fprintf(stderr, "non-arena pointer %p passed to LD_PRELOAD free()\n", p);
        abort();
    }
}

void *calloc(size_t n, size_t s) {
    void *p = malloc(n * s);
    memset(p, 0, n * s);
    return p;
}

void *realloc(void *p, size_t sz) {
    if (p && ((uintptr_t)p < (uintptr_t)arena || (uintptr_t)p >= (uintptr_t)arena + used)) {
        fprintf(stderr, "non-arena pointer %p passed to LD_PRELOAD realloc()\n", p);
        abort();
    }
    void *n = malloc(sz);
    if (p) memcpy(n, p, sz);
    return n;
}
"""

PLAIN_CALLER_C = r"""
#include <stdio.h>
#include <vulkan/vulkan.h>

int main(void) {
    uint32_t cnt = 0;
    if (vkEnumerateInstanceExtensionProperties(NULL, &cnt, NULL) != VK_SUCCESS || cnt == 0)
        return 2;
    VkInstanceCreateInfo ici = { .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkInstance inst = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS || !inst)
        return 3;
    vkDestroyInstance(inst, NULL);
    printf("PRELOAD_OK cnt=%u\n", cnt);
    return 0;
}
"""


class TestPvrShimAllocator(unittest.TestCase):
    def test_shim_libc_resolves_interposable_allocs_from_host_scope(self) -> None:
        src = SHIM_LIBC_C.read_text(encoding="utf-8")
        for sym in ("malloc", "calloc", "realloc", "free", "aligned_alloc", "mallinfo"):
            self.assertIn(f'"{sym}"', src)
        self.assertIn("dlopen(NULL, RTLD_LAZY", src)
        self.assertIn('dlsym(h_libc, "strcmp")', src)
        self.assertIn("dladdr(", src)
        self.assertIn("dli_fbase != self_info.dli_fbase", src)

    def test_interposed_vulkan_caller_no_invalid_free(self) -> None:
        if not (PVR_LIB64 / "libsrv_um.so").exists():
            self.skipTest("PowerVR DDK blobs not present on host")
        if not shutil.which("aarch64-linux-gnu-gcc") or not shutil.which("gcc"):
            self.skipTest("GCC toolchain not present")
        if not Path("/usr/include/vulkan/vulkan.h").exists():
            self.skipTest("Vulkan headers not present")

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

            host_src = tmp_path / "host_interpose.c"
            host_bin = tmp_path / "host_interpose"
            host_src.write_text(HOST_INTERPOSE_C, encoding="utf-8")
            subprocess.run(
                ["gcc", "-O2", "-fno-builtin", "-rdynamic", str(host_src), "-o", str(host_bin), "-lvulkan", "-ldl"],
                check=True,
            )

            preload_src = tmp_path / "preload_alloc.c"
            preload_so = tmp_path / "preload_alloc.so"
            preload_src.write_text(PRELOAD_ALLOC_C, encoding="utf-8")
            subprocess.run(
                ["gcc", "-O2", "-fno-builtin", "-shared", "-fPIC", str(preload_src), "-o", str(preload_so)],
                check=True,
            )

            plain_src = tmp_path / "plain_caller.c"
            plain_bin = tmp_path / "plain_caller"
            plain_src.write_text(PLAIN_CALLER_C, encoding="utf-8")
            subprocess.run(
                ["gcc", "-O2", str(plain_src), "-o", str(plain_bin), "-lvulkan"],
                check=True,
            )

            env = os.environ.copy()
            env["LD_LIBRARY_PATH"] = f"{out_dir / 'glibc-gl'}:{out_dir}:{PVR_LIB64}"
            env["VK_ICD_FILENAMES"] = str(out_dir / "pvr_ddk115_icd.json")

            res1 = subprocess.run(
                [str(host_bin)],
                env=env,
                timeout=15,
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            self.assertIn("OK cnt=", res1.stdout)

            env_preload = env.copy()
            env_preload["LD_PRELOAD"] = str(preload_so)
            res2 = subprocess.run(
                [str(plain_bin)],
                env=env_preload,
                timeout=15,
                check=True,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            self.assertIn("PRELOAD_OK cnt=", res2.stdout)


if __name__ == "__main__":
    unittest.main()
