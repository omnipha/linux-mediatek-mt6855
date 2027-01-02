#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Host and safe live-enumeration tests for MT6855 PowerVR llama.cpp Vulkan (#122).

Default tests never submit Vulkan compute (CDM) workloads to the GPU, so they
cannot trigger the PowerVR DDK 1.15@6133110 Guilty Lockup HWR blocker recorded
in issue #122.
"""

from __future__ import annotations

import json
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
BUILD_SCRIPT = REPO_ROOT / "scripts/build-mt6855-llama-vulkan.sh"
PATCH_FILE = REPO_ROOT / "tools/mt6855-llama-vulkan/0001-ggml-vulkan-vk11-khr-features.patch"
PATCH2_FILE = REPO_ROOT / "tools/mt6855-llama-vulkan/0002-ggml-vulkan-pvr-bk8-matmul.patch"
CPU_LLAMA = Path("/home/user/.openclaw/tools/llama.cpp/b10809/linux-arm64/llama-server")
VK_LLAMA = Path("/home/user/.local/opt/llama-cpp-vulkan-b10809/llama-b10809/llama-server")
VK_LIB = VK_LLAMA.parent / "libggml-vulkan.so"
OPENCLAW_JSON = Path("/home/user/.openclaw/openclaw.json")
PVR_ROOT = Path("/opt/pvr-ddk-1.15")
PVR_ENV = {
    "LD_LIBRARY_PATH": f"{PVR_ROOT}/shim/glibc-gl:{PVR_ROOT}/shim:{PVR_ROOT}/lib64",
    "VK_ICD_FILENAMES": f"{PVR_ROOT}/shim/pvr_ddk115_icd.json",
}

VK_PROBE_C = r"""
#include <stdio.h>
#include <vulkan/vulkan.h>

int main(void) {
    VkApplicationInfo app = {
        VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "pvr_vk11_probe", 1,
        "pvr_vk11_probe", 1, VK_API_VERSION_1_2,
    };
    VkInstanceCreateInfo ici = {
        VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, NULL, 0, &app, 0, NULL, 0, NULL,
    };
    VkInstance inst = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, NULL, &inst) != VK_SUCCESS)
        return 2;

    uint32_t n = 1;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    if (vkEnumeratePhysicalDevices(inst, &n, &pd) != VK_SUCCESS || n < 1) {
        vkDestroyInstance(inst, NULL);
        return 3;
    }

    VkPhysicalDeviceProperties p = {0};
    vkGetPhysicalDeviceProperties(pd, &p);

    VkPhysicalDeviceSubgroupProperties sg = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES, NULL,
    };
    VkPhysicalDeviceProperties2 p2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &sg,
    };
    vkGetPhysicalDeviceProperties2(pd, &p2);

    VkPhysicalDeviceVulkan12Features f12 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, NULL,
    };
    VkPhysicalDeviceFeatures2 f2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f12,
    };
    vkGetPhysicalDeviceFeatures2(pd, &f2);

    VkPhysicalDeviceTimelineSemaphoreFeaturesKHR ktl = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR, NULL,
    };
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR kf16 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR, &ktl,
    };
    VkPhysicalDevice16BitStorageFeaturesKHR k16 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES_KHR, &kf16,
    };
    VkPhysicalDeviceFeatures2 kf2 = {
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &k16,
    };
    vkGetPhysicalDeviceFeatures2(pd, &kf2);

    const char *exts[] = {
        "VK_KHR_16bit_storage",
        "VK_KHR_shader_float16_int8",
        "VK_KHR_timeline_semaphore",
    };
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {
        VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, 0, 1, &prio,
    };
    VkDeviceCreateInfo dci = {
        VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &kf2, 0, 1, &qci, 0, NULL, 3, exts, NULL,
    };
    VkDevice dev = VK_NULL_HANDLE;
    VkResult cr = vkCreateDevice(pd, &dci, NULL, &dev);
    void *p_core = (cr == VK_SUCCESS) ? (void *)vkGetDeviceProcAddr(dev, "vkWaitSemaphores") : NULL;
    void *p_khr = (cr == VK_SUCCESS) ? (void *)vkGetDeviceProcAddr(dev, "vkWaitSemaphoresKHR") : NULL;

    printf("name=%s api=%u.%u.%u shmem=%u subgroup=%u max_storage=%u\n",
           p.deviceName,
           VK_VERSION_MAJOR(p.apiVersion),
           VK_VERSION_MINOR(p.apiVersion),
           VK_VERSION_PATCH(p.apiVersion),
           p.limits.maxComputeSharedMemorySize,
           sg.subgroupSize,
           p.limits.maxStorageBufferRange);
    printf("vk12_fp16=%d khr_fp16=%d khr_s16=%d khr_tl=%d\n",
           f12.shaderFloat16, kf16.shaderFloat16,
           k16.storageBuffer16BitAccess, ktl.timelineSemaphore);
    printf("create_rc=%d wait_core=%d wait_khr=%d\n",
           (int)cr, p_core != NULL, p_khr != NULL);

    if (dev != VK_NULL_HANDLE)
        vkDestroyDevice(dev, NULL);
    vkDestroyInstance(inst, NULL);
    return cr == VK_SUCCESS ? 0 : 4;
}
"""


def _clean_env(extra: dict[str, str] | None = None) -> dict[str, str]:
    env = {
        "HOME": os.environ.get("HOME", "/home/user"),
        "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
    }
    if extra:
        env.update(extra)
    return env


class TestLlamaVulkanPatchAndScript(unittest.TestCase):
    def test_build_script_syntax_and_pin(self) -> None:
        self.assertTrue(BUILD_SCRIPT.is_file(), f"missing {BUILD_SCRIPT}")
        res = subprocess.run(
            ["bash", "-n", str(BUILD_SCRIPT)],
            capture_output=True,
            text=True,
            timeout=10,
            stdin=subprocess.DEVNULL,
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        self.assertIn("fc6cd3084aea0f63244a8a29231a8499642a0235958619cb80c3eedc0629fbaf", text)
        self.assertIn("0001-ggml-vulkan-vk11-khr-features.patch", text)
        self.assertIn("JOBS=\"${JOBS:-2}\"", text)

    def test_patch_covers_vk11_khr_and_wait_semaphores(self) -> None:
        self.assertTrue(PATCH_FILE.is_file(), f"missing {PATCH_FILE}")
        text = PATCH_FILE.read_text(encoding="utf-8")
        for needle in (
            "VK_API_VERSION_1_2",
            "VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES_KHR",
            "VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR",
            "VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR",
            "VK_KHR_timeline_semaphore",
            "vkWaitSemaphoresKHR",
            "subgroup_props.supportedStages",
            "VK_VENDOR_ID_IMAGINATION",
            "force_f32acc",
            "device->support_async = !is_pvr_vk11",
            "device->subgroup_basic = false;",
            "device->mul_mat_m[i] = allow_m;",
        ):
            self.assertIn(needle, text, f"missing {needle} in patch")

    def test_patch2_covers_pvr_bk8_mmv_and_perf_logger_guard(self) -> None:
        self.assertTrue(PATCH2_FILE.is_file(), f"missing {PATCH2_FILE}")
        text = PATCH2_FILE.read_text(encoding="utf-8")
        for needle in (
            "pvr_f32_bk8_spv.inc",
            "timestampComputeAndGraphics",
            "pvr_q8_s_wt = { 128, 64, 32, 8, 32, 32, 1, 2, 2, 1, 64 }",
            "pvr_q8_m_wt = { 128, 64, 64, 8, 32, 64, 2, 4, 2, 1, 64 }",
            "pvr_f32_s_wt = { 64, 32, 32, 8, 32, 32, 1, 4, 2, 1, 64 }",
            "GGML_VK_PVR_KEEP_MMV",
            "GGML_VK_PVR_DISABLE_Q8_OPT",
            "GGML_VK_PVR_DISABLE_F32_BK8",
        ):
            self.assertIn(needle, text, f"missing {needle} in patch2")
        script_text = BUILD_SCRIPT.read_text(encoding="utf-8")
        self.assertIn("0002-ggml-vulkan-pvr-bk8-matmul.patch", script_text)
        self.assertIn("pvr_f32_bk8_spv.inc", script_text)


class TestLlamaVulkanDeviceEnumeration(unittest.TestCase):
    def test_cpu_binary_has_no_vulkan_backend(self) -> None:
        if not CPU_LLAMA.is_file():
            self.skipTest(f"{CPU_LLAMA} not installed")
        self.assertFalse((CPU_LLAMA.parent / "libggml-vulkan.so").exists())
        for label, extra in (("no-env", None), ("pvr-env", PVR_ENV)):
            with self.subTest(env=label):
                res = subprocess.run(
                    [str(CPU_LLAMA), "--list-devices"],
                    env=_clean_env(extra),
                    capture_output=True,
                    text=True,
                    timeout=15,
                    stdin=subprocess.DEVNULL,
                )
                self.assertEqual(res.returncode, 0, res.stderr)
                self.assertIn("(none)", res.stdout + res.stderr)

    def test_vulkan_binary_enumerates_pvr_and_falls_back_to_cpu(self) -> None:
        if not VK_LLAMA.is_file() or not (PVR_ROOT / "shim/pvr_ddk115_icd.json").is_file():
            self.skipTest("staged Vulkan llama-server or PVR shim not present")
        self.assertTrue(VK_LIB.is_file())

        no_env = subprocess.run(
            [str(VK_LLAMA), "--list-devices"],
            env=_clean_env(),
            capture_output=True,
            text=True,
            timeout=15,
            stdin=subprocess.DEVNULL,
        )
        self.assertEqual(no_env.returncode, 0, no_env.stderr)
        self.assertIn("(none)", no_env.stdout + no_env.stderr)

        pvr_env = subprocess.run(
            [str(VK_LLAMA), "--list-devices"],
            env=_clean_env(PVR_ENV),
            capture_output=True,
            text=True,
            timeout=15,
            stdin=subprocess.DEVNULL,
        )
        self.assertEqual(pvr_env.returncode, 0, pvr_env.stderr)
        self.assertIn("PowerVR BXM-8-256", pvr_env.stdout + pvr_env.stderr)

    def test_openclaw_keeps_cpu_binary_while_blocked(self) -> None:
        if not OPENCLAW_JSON.is_file():
            self.skipTest(f"{OPENCLAW_JSON} not readable")
        cfg = json.loads(OPENCLAW_JSON.read_text(encoding="utf-8"))
        cmd = cfg.get("models", {}).get("providers", {}).get("llama-cpp", {}).get("localService", {}).get("command")
        self.assertEqual(cmd, str(CPU_LLAMA))

    def test_vk11_feature_and_semaphore_boundary(self) -> None:
        if not shutil.which("gcc") or not (PVR_ROOT / "shim/pvr_ddk115_icd.json").is_file():
            self.skipTest("gcc or PVR shim not present")
        with tempfile.TemporaryDirectory(prefix="pvr-vk11-probe-") as td:
            src = Path(td) / "probe.c"
            bin_path = Path(td) / "probe"
            src.write_text(VK_PROBE_C, encoding="utf-8")
            cc = subprocess.run(
                ["gcc", str(src), "-lvulkan", "-o", str(bin_path)],
                capture_output=True,
                text=True,
                timeout=20,
                stdin=subprocess.DEVNULL,
            )
            self.assertEqual(cc.returncode, 0, cc.stderr)
            run = subprocess.run(
                [str(bin_path)],
                env=_clean_env(PVR_ENV),
                capture_output=True,
                text=True,
                timeout=15,
                stdin=subprocess.DEVNULL,
            )
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            out = run.stdout
            self.assertIn("api=1.1.170", out)
            self.assertIn("shmem=16384", out)
            self.assertIn("subgroup=128", out)
            self.assertIn("vk12_fp16=0", out)
            self.assertIn("khr_fp16=1", out)
            self.assertIn("khr_s16=1", out)
            self.assertIn("khr_tl=1", out)
            self.assertIn("wait_core=0", out)
            self.assertIn("wait_khr=1", out)


if __name__ == "__main__":
    unittest.main()
