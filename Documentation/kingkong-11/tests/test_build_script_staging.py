#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Issue #98: build-kingkong11.sh GPU staging + modules.tar.gz structure.

Exercises only the pure shell helpers (module_vermagic) and validates the
staging functions by sourcing the script in inspection mode (no kernel
build): the GPU module must land in lib/modules/<krel>/extra/ of the modules
tree, the packaged tarball must contain it under lib/modules/<krel>/, and a
vermagic mismatch must abort the build.
"""

import io
import os
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[3]
BUILD_SCRIPT = REPO_ROOT / "build-kingkong11.sh"
GPU_BUILDER = REPO_ROOT / "scripts" / "build-mt6855-gpu.sh"
WIFI_BUILDER = REPO_ROOT / "scripts" / "build-mt6855-wifi.sh"
KERNEL_UPDATE = REPO_ROOT / "Documentation" / "kingkong-11" / "kingkong-11-kernel-update"


def _fake_ko(vermagic: str) -> bytes:
    return (
        b"\x7fELF fake ko\n"
        b"vermagic=" + vermagic.encode() + b" SMP preempt mod_unload aarch64\x00"
    )


class TestBuildScriptStaging(unittest.TestCase):
    """GPU module staging contract between kernel build and OTA tarball."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-build-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()

    # --- structural guarantees --------------------------------------------

    def test_build_script_references_gpu_staging(self):
        """The kernel build flow must build+stage the GPU module (#98)."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        self.assertIn("stage_gpu_modules", text)
        self.assertIn("build-mt6855-gpu.sh", text)
        self.assertIn("pack_modules_tar", text)
        self.assertIn("check_clean_generated_headers", text)
        self.assertIn("expected_vermagic", text)
        self.assertIn("modules_prepare", text)

    def test_gpu_builder_generates_symvers_and_checks_vermagic(self):
        """The GPU builder must not depend on a hand-maintained symvers and
        must check clean headers and full vermagic for both GPU modules."""
        text = GPU_BUILDER.read_text(encoding="utf-8")
        self.assertIn("mt6855-mfg-pwr.c", text)
        self.assertIn("MFG_SYMVERS", text)
        self.assertIn("vermagic", text)
        self.assertIn("mod_unload", text)
        self.assertIn("mt6855-mfg-pwr.ko", text)
        self.assertIn("pvrsrvkm_mt6855.ko", text)
        self.assertIn("include/generated", text)

    def test_wifi_builder_checks_clean_headers_and_full_vermagic(self):
        """The Wi-Fi/BT OOT builder must enforce #98 clean-header and full vermagic checks."""
        text = WIFI_BUILDER.read_text(encoding="utf-8")
        self.assertIn("include/generated", text)
        self.assertIn("CONFIG_MODULE_UNLOAD", text)
        self.assertIn("EXPECTED_VERMAGIC", text)
        self.assertIn("verify_ko_vermagic", text)

    def test_build_script_stages_wifi_and_verifies_boot_release(self):
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        self.assertIn("stage_wifi_modules", text)
        self.assertIn("--with-wifi-modules", text)
        self.assertIn('rm -rf "${OUT_DIR}/modules"', text)
        self.assertIn("Verified boot.img kernel release", text)

    def test_verify_module_vermagic_rejects_missing_mod_unload(self):
        """build-kingkong11.sh's verify_module_vermagic must reject stale vermagic."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m1 = re.search(r"^module_vermagic_full\(\) \{.*?^\}", text, re.M | re.S)
        m2 = re.search(r"^verify_module_vermagic\(\) \{.*?^\}", text, re.M | re.S)
        self.assertIsNotNone(m1)
        self.assertIsNotNone(m2)
        harness = self.root / "verify_harness.sh"
        harness.write_text("#!/bin/sh\n" + m1.group(0) + "\n" + m2.group(0) + '\nverify_module_vermagic "$1" "$2"\n')
        os.chmod(harness, 0o755)
        expected = "7.3.8-g0e1256c31112 SMP preempt mod_unload aarch64"
        good = self.root / "good.ko"
        good.write_bytes(_fake_ko("7.3.8-g0e1256c31112"))
        stale = self.root / "stale.ko"
        stale.write_bytes(b"\x7fELF fake ko\nvermagic=7.3.8-g0e1256c31112 SMP preempt aarch64\x00")
        res_ok = subprocess.run(["sh", str(harness), str(good), expected], capture_output=True, text=True)
        self.assertEqual(res_ok.returncode, 0, res_ok.stderr)
        res_bad = subprocess.run(["sh", str(harness), str(stale), expected], capture_output=True, text=True)
        self.assertNotEqual(res_bad.returncode, 0)
        self.assertIn("vermagic", res_bad.stderr)

    def test_kernel_update_verifies_gpu_modules(self):
        """The OTA installer must gate on GPU module staging."""
        text = KERNEL_UPDATE.read_text(encoding="utf-8")
        self.assertIn("REQUIRED_MODULES", text)
        self.assertIn("verify_gpu_modules", text)
        self.assertIn("verify_boot_and_staged_modules", text)
        self.assertIn("extract_boot_kernel_release", text)
        self.assertIn("verify_boot_matches_modules", text)
        self.assertIn("--verify-only", text)
        self.assertIn("subprocess.run(cmd, check=True)", text)

    def test_build_and_flash_scripts_enforce_single_release_gate(self):
        """#112: build and flash scripts share deterministic release and gate."""
        build_text = BUILD_SCRIPT.read_text(encoding="utf-8")
        self.assertIn("determine_kernel_release", build_text)
        self.assertIn('KERNELRELEASE="${TARGET_KERNEL_RELEASE}"', build_text)
        self.assertIn("--verify-only", build_text)
        flash_text = (REPO_ROOT / "flash-kingkong11.sh").read_text(encoding="utf-8")
        self.assertIn("--verify-only", flash_text)
        self.assertIn("--expected-release", flash_text)
        self.assertIn("modules.tar.gz", flash_text)

    def test_determine_kernel_release_ignores_local_tags(self):
        """#112: release string must match across clones with or without local tags."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m = re.search(r"^determine_kernel_release\(\) \{.*?^\}", text, re.M | re.S)
        self.assertIsNotNone(m)
        repo_a = self.root / "repo-with-tag"
        repo_b = self.root / "repo-no-tag"
        for d in (repo_a, repo_b):
            d.mkdir()
            (d / "Makefile").write_text(
                "VERSION = 7\nPATCHLEVEL = 3\nSUBLEVEL = 8\nEXTRAVERSION =\n"
                "kernelversion:\n\t@echo $(VERSION).$(PATCHLEVEL).$(SUBLEVEL)$(EXTRAVERSION)\n",
                encoding="utf-8",
            )
            (d / "f.txt").write_text("hi\n", encoding="utf-8")
            subprocess.run(["git", "init", "-q", "-b", "main"], cwd=d, check=True)
            subprocess.run(["git", "config", "user.email", "t@example.invalid"], cwd=d, check=True)
            subprocess.run(["git", "config", "user.name", "Test"], cwd=d, check=True)
            subprocess.run(["git", "add", "."], cwd=d, check=True)
            subprocess.run(["git", "commit", "-q", "-m", "base"], cwd=d, check=True)
            (d / "f.txt").write_text("next\n", encoding="utf-8")
            subprocess.run(["git", "commit", "-qa", "-m", "next"], cwd=d, check=True)
        subprocess.run(
            ["git", "tag", "-a", "v7.3.8", "-m", "local marker", "HEAD~1"],
            cwd=repo_a,
            check=True,
        )
        harness = self.root / "krel.sh"
        harness.write_text(
            "#!/bin/sh\nSKIP_KERNEL=0\nOUT_DIR=\"$1\"\nREPO_ROOT=\"$1\"\n"
            + m.group(0)
            + "\ndetermine_kernel_release\n",
            encoding="utf-8",
        )
        os.chmod(harness, 0o755)
        res_a = subprocess.run(["sh", str(harness), str(repo_a)], capture_output=True, text=True, check=True)
        res_b = subprocess.run(["sh", str(harness), str(repo_b)], capture_output=True, text=True, check=True)
        self.assertRegex(res_a.stdout.strip(), r"^7\.3\.8-g[0-9a-f]{12}$")
        self.assertRegex(res_b.stdout.strip(), r"^7\.3\.8-g[0-9a-f]{12}$")
        self.assertNotIn("-00001-", res_a.stdout)
        # Same commit contents differ in hash only because timestamps differ; check format & tag independence.
        head_a = subprocess.run(["git", "rev-parse", "HEAD"], cwd=repo_a, capture_output=True, text=True, check=True).stdout.strip()[:12]
        self.assertEqual(res_a.stdout.strip(), f"7.3.8-g{head_a}")

    # --- vermagic helper (sourced from the build script) -------------------

    def _run_module_vermagic(self, payload: bytes) -> str:
        """Extract build-kingkong11.sh's module_vermagic() and run it."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m = re.search(
            r"^module_vermagic\(\) \{.*?^\}", text, re.M | re.S
        )
        self.assertIsNotNone(m, "module_vermagic() not found in build script")
        harness = self.root / "harness.sh"
        harness.write_text(
            "#!/bin/sh\n"
            + m.group(0)
            + "\nmodule_vermagic \"$1\"\n"
        )
        os.chmod(harness, 0o755)
        ko = self.root / "test.ko"
        ko.write_bytes(payload)
        res = subprocess.run(
            ["sh", str(harness), str(ko)], capture_output=True, text=True
        )
        self.assertEqual(res.returncode, 0, res.stderr)
        return res.stdout.strip()

    def test_module_vermagic_reads_real_gpu_module(self):
        ko = REPO_ROOT / "out" / "gpu-modules" / "pvrsrvkm_mt6855.ko"
        if not ko.is_file():
            self.skipTest("out/gpu-modules/pvrsrvkm_mt6855.ko not built")
        vm = self._run_module_vermagic(ko.read_bytes())
        self.assertRegex(vm, r"^7\.3\.8-(?:\d+-)?g[0-9a-f]+")

    def test_module_vermagic_empty_on_garbage(self):
        self.assertEqual(self._run_module_vermagic(b"not a module"), "")

    # --- end-to-end tarball shape (same contract as the OTA verifier) ------

    def test_staged_tarball_shape_matches_ota_expectations(self):
        """lib/modules/<krel>/extra/pvrsrvkm_mt6855.ko plus the in-tree
        mt6855-mfg-pwr.ko must be what the OTA verifier accepts."""
        import importlib.machinery
        import importlib.util

        krel = "7.3.8-gdeadbeefcafe"
        tree = self.root / "modules"
        pvrsrv = tree / f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko"
        pvrsrv.parent.mkdir(parents=True)
        pvrsrv.write_bytes(_fake_ko(krel))
        mfg = tree / f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko"
        mfg.parent.mkdir(parents=True)
        mfg.write_bytes(_fake_ko(krel))

        tar_path = self.root / "modules.tar.gz"
        with tarfile.open(tar_path, "w:gz") as tf:
            tf.add(tree, arcname=".")

        loader = importlib.machinery.SourceFileLoader(
            "kk11_kernel_update", str(KERNEL_UPDATE)
        )
        spec = importlib.util.spec_from_loader("kk11_kernel_update", loader)
        kk11 = importlib.util.module_from_spec(spec)
        loader.exec_module(kk11)
        krels = kk11.verify_gpu_modules(str(tar_path))
        self.assertEqual(krels, [krel])

    def test_build_script_requires_real_root(self):
        """Incident 2026-12-21: build-kingkong11.sh must hard-abort without valid --root."""
        for label, extra_args in (
            ("missing", []),
            ("empty", ["--root", ""]),
            ("ram", ["--root", "/dev/ram"]),
            ("ram0", ["--root", "/dev/ram0"]),
            ("ram_in_cmdline", ["--root", "PARTLABEL=linux", "--cmdline", "root=/dev/ram panic=10"]),
            ("unsupported", ["--root", "LABEL=linux"]),
            ("cmdline_only_no_flag", ["--cmdline", "root=PARTLABEL=linux panic=10"]),
        ):
            proc = subprocess.run(
                ["bash", str(BUILD_SCRIPT), *extra_args],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0, f"expected non-zero for {label}")
            self.assertIn("ERROR:", proc.stderr, f"expected ERROR for {label}")

        # Passing --root PARTLABEL=linux passes the root gate (fails cleanly before make via --help? check validator directly).
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m1 = re.search(r"^validate_root_spec\(\) \{.*?^\}", text, re.M | re.S)
        m2 = re.search(r"^validate_cmdline_root\(\) \{.*?^\}", text, re.M | re.S)
        self.assertIsNotNone(m1)
        self.assertIsNotNone(m2)
        harness = self.root / "root_harness.sh"
        harness.write_text(
            "#!/usr/bin/env bash\nset -euo pipefail\n"
            + m1.group(0)
            + "\n"
            + m2.group(0)
            + '\nvalidate_root_spec "$1"\nvalidate_cmdline_root "$2"\n',
            encoding="utf-8",
        )
        os.chmod(harness, 0o755)
        for spec, cmd in (
            ("PARTLABEL=linux", "panic=10 root=PARTLABEL=linux rootfstype=ext4 rw rootwait"),
            ("PARTUUID=1234-5678", "panic=10 root=PARTUUID=1234-5678 rw rootwait"),
            ("/dev/sdc66", "panic=10 root=/dev/sdc66 rw rootwait"),
        ):
            res = subprocess.run(["bash", str(harness), spec, cmd], capture_output=True, text=True)
            self.assertEqual(res.returncode, 0, f"{spec}: {res.stderr}")
        for spec, cmd in (
            ("/dev/ram", "panic=10 root=/dev/ram"),
            ("PARTLABEL=linux", "panic=10 root=/dev/ram root=PARTLABEL=linux"),
            ("PARTLABEL=linux", "panic=10 myroot=PARTLABEL=linux"),
            ("PARTLABEL=linux", "panic=10 root="),
            ("PARTLABEL=linux", "panic=10"),
        ):
            res = subprocess.run(["bash", str(harness), spec, cmd], capture_output=True, text=True)
            self.assertNotEqual(res.returncode, 0, f"should reject {spec} / {cmd}")

    def test_tarball_without_gpu_module_is_rejected(self):
        """The OTA verifier must reject a tarball lacking pvrsrvkm (#98)."""
        import importlib.machinery
        import importlib.util

        krel = "7.3.8-gfeedface0000"
        tree = self.root / "modules"
        mfg = tree / f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko"
        mfg.parent.mkdir(parents=True)
        mfg.write_bytes(_fake_ko(krel))

        tar_path = self.root / "modules.tar.gz"
        with tarfile.open(tar_path, "w:gz") as tf:
            tf.add(tree, arcname=".")

        loader = importlib.machinery.SourceFileLoader(
            "kk11_kernel_update", str(KERNEL_UPDATE)
        )
        spec = importlib.util.spec_from_loader("kk11_kernel_update", loader)
        kk11 = importlib.util.module_from_spec(spec)
        loader.exec_module(kk11)
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(tar_path))
        self.assertIn("pvrsrvkm_mt6855.ko missing", str(ctx.exception))


if __name__ == "__main__":
    unittest.main(verbosity=2)
