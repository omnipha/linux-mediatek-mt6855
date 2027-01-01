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

    # --- stage 7 (#119) next-cycle change set tests -----------------------

    def _extract_shell_func(self, path: Path, name: str) -> str:
        text = path.read_text(encoding="utf-8")
        m = re.search(rf"^{re.escape(name)}\(\) \{{.*?^\}}", text, re.M | re.S)
        self.assertIsNotNone(m, f"{name}() not found in {path}")
        return m.group(0)

    def test_ramoops_cmdline_dedup_ecc_and_validator(self):
        """#119 stage 7: DEFAULT_CMDLINE has no duplicate ramoops.* keys, sets
        ftrace_size=0/max_reason=4/ecc=1, and validate_cmdline_ramoops rejects bad inputs."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m_cmd = re.search(r'^DEFAULT_CMDLINE="([^"]+)"$', text, re.M)
        self.assertIsNotNone(m_cmd, "DEFAULT_CMDLINE not found")
        default_cmd = m_cmd.group(1)

        tokens = default_cmd.split()
        ramoops_kv = {}
        for tok in tokens:
            if tok.startswith("ramoops.") and "=" in tok:
                k, v = tok.split("=", 1)
                self.assertNotIn(k, ramoops_kv, f"duplicate {k} in DEFAULT_CMDLINE")
                ramoops_kv[k] = v

        # mem_address/mem_size are supplied by stock vendor_boot_a; do not duplicate them.
        self.assertNotIn("ramoops.mem_address", ramoops_kv)
        self.assertNotIn("ramoops.mem_size", ramoops_kv)
        self.assertEqual(ramoops_kv.get("ramoops.record_size"), "0x10000")
        self.assertEqual(ramoops_kv.get("ramoops.console_size"), "0x80000")
        self.assertEqual(ramoops_kv.get("ramoops.pmsg_size"), "0x20000")
        self.assertEqual(ramoops_kv.get("ramoops.ftrace_size"), "0")
        self.assertEqual(ramoops_kv.get("ramoops.max_reason"), "4")
        self.assertEqual(ramoops_kv.get("ramoops.ecc"), "1")
        self.assertIn('validate_cmdline_ramoops "${CMDLINE}"', text)

        harness = self.root / "ramoops_harness.sh"
        harness.write_text(
            "#!/usr/bin/env bash\nset -euo pipefail\n"
            + self._extract_shell_func(BUILD_SCRIPT, "validate_cmdline_ramoops")
            + '\nvalidate_cmdline_ramoops "$1" "$2"\n',
            encoding="utf-8",
        )
        os.chmod(harness, 0o755)
        defconfig = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"
        res_ok = subprocess.run(
            ["bash", str(harness), default_cmd + " root=PARTLABEL=linux", str(defconfig)],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res_ok.returncode, 0, res_ok.stderr)

        cfg_no_ftrace = self.root / "cfg_no_ft"
        cfg_no_ftrace.write_text("CONFIG_PSTORE_RAM=y\n# CONFIG_PSTORE_FTRACE is not set\n", encoding="utf-8")
        cfg_with_ftrace = self.root / "cfg_ft"
        cfg_with_ftrace.write_text("CONFIG_PSTORE_RAM=y\nCONFIG_PSTORE_FTRACE=y\n", encoding="utf-8")
        cfg_no_ram = self.root / "cfg_no_ram"
        cfg_no_ram.write_text("CONFIG_PSTORE=y\n", encoding="utf-8")

        bad_cases = [
            ("dup_key", "ramoops.ecc=1 ramoops.ecc=1 ramoops.record_size=0x10000", cfg_no_ftrace),
            ("redundant_mem_addr", default_cmd + " ramoops.mem_address=0x48090000", cfg_no_ftrace),
            ("redundant_mem_size", default_cmd + " ramoops.mem_size=0xe0000", cfg_no_ftrace),
            ("malformed_valueless", default_cmd + " ramoops.ecc", cfg_no_ftrace),
            ("ecc_zero", default_cmd.replace("ramoops.ecc=1", "ramoops.ecc=0"), cfg_no_ftrace),
            ("missing_ecc", default_cmd.replace(" ramoops.ecc=1", ""), cfg_no_ftrace),
            ("missing_max_reason", default_cmd.replace(" ramoops.max_reason=4", ""), cfg_no_ftrace),
            ("non_pow2", "ramoops.record_size=0x10000 ramoops.console_size=0x30000", cfg_no_ftrace),
            ("ftrace_off", "ramoops.record_size=0x10000 ramoops.ftrace_size=0x10000", cfg_no_ftrace),
            ("bad_ecc_val", "ramoops.record_size=0x10000 ramoops.ecc=2", cfg_no_ftrace),
            ("ecc_no_ram", "ramoops.record_size=0x10000 ramoops.ecc=1", cfg_no_ram),
            ("bad_reason", "ramoops.record_size=0x10000 ramoops.max_reason=6", cfg_no_ftrace),
            ("too_few_zones", "ramoops.record_size=0x10000 ramoops.console_size=0x80000 ramoops.pmsg_size=0x50000", cfg_no_ftrace),
            ("overflow_mem", "ramoops.console_size=0x80000 ramoops.pmsg_size=0x80000", cfg_no_ftrace),
        ]
        for label, cmd, cfg in bad_cases:
            res = subprocess.run(["bash", str(harness), cmd, str(cfg)], capture_output=True, text=True, check=False)
            self.assertNotEqual(res.returncode, 0, f"expected failure for {label}")
            self.assertIn("ERROR:", res.stderr, f"expected ERROR for {label}")

        # ftrace_size > 0 passes only when CONFIG_PSTORE_FTRACE=y and budget fits.
        res_ft = subprocess.run(
            ["bash", str(harness),
             "ramoops.record_size=0x10000 ramoops.console_size=0x40000 ramoops.pmsg_size=0x20000 ramoops.ftrace_size=0x20000 ramoops.max_reason=4 ramoops.ecc=1",
             str(cfg_with_ftrace)],
            capture_output=True, text=True, check=False,
        )
        self.assertEqual(res_ft.returncode, 0, res_ft.stderr)

    def test_build_script_rejects_redundant_ramoops_and_verifies_packed_cmdline(self):
        """#119 stage 9: build-kingkong11.sh rejects redundant/non-ECC ramoops
        overrides and validates the packed boot.img cmdline inside pack_boot_img."""
        text = BUILD_SCRIPT.read_text(encoding="utf-8")
        m_cmd = re.search(r'^DEFAULT_CMDLINE="([^"]+)"$', text, re.M)
        self.assertIsNotNone(m_cmd)
        default_cmd = m_cmd.group(1)

        pack_boot = self._extract_shell_func(BUILD_SCRIPT, "pack_boot_img")
        self.assertIn('validate_cmdline_ramoops "${CMDLINE}"', pack_boot)
        self.assertIn('validate_cmdline_ramoops "${boot_cmdline}"', pack_boot)
        self.assertIn("Verified boot.img cmdline: single stage-7 ramoops.* key set", pack_boot)

        for label, bad_cmd in (
            ("mem_address", default_cmd + " ramoops.mem_address=0x48090000"),
            ("mem_size", default_cmd + " ramoops.mem_size=0xe0000"),
            ("ecc_zero", default_cmd.replace("ramoops.ecc=1", "ramoops.ecc=0")),
            ("missing_ecc", default_cmd.replace(" ramoops.ecc=1", "")),
        ):
            proc = subprocess.run(
                ["bash", str(BUILD_SCRIPT), "--root", "PARTLABEL=linux", "--cmdline", bad_cmd],
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0, f"expected non-zero for {label}")
            self.assertIn("ERROR:", proc.stderr, f"expected ERROR for {label}")

    def test_dts_ramoops_aligned_and_not_duplicated_in_bootargs(self):
        """#119 stage 7: chosen/bootargs must not duplicate ramoops@48090000."""
        dts_path = REPO_ROOT / "arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts"
        dts = dts_path.read_text(encoding="utf-8")
        m_bootargs = re.search(r'bootargs\s*=\s*"([^"]*)";', dts)
        self.assertIsNotNone(m_bootargs)
        self.assertNotIn("ramoops.", m_bootargs.group(1))
        m_node = re.search(r"ramoops@48090000\s*\{(.*?)\n\t\t\};", dts, re.S)
        self.assertIsNotNone(m_node)
        node = m_node.group(1)
        self.assertIn("record-size = <0x00010000>;", node)
        self.assertIn("console-size = <0x00080000>;", node)
        self.assertIn("pmsg-size = <0x00020000>;", node)
        self.assertIn("ftrace-size = <0x0>;", node)
        self.assertIn("max-reason = <4>;", node)
        self.assertIn("ecc-size = <16>;", node)

    def test_journald_next_proposal_dropin_and_headroom(self):
        """#119 stage 7: proposed journald drop-in relieves 91.6% pressure and documents restart gate."""
        import configparser
        import importlib.machinery
        import importlib.util

        prop = REPO_ROOT / "Documentation/kingkong-11/journald-persistent-next.conf"
        text = prop.read_text(encoding="utf-8")
        self.assertIn("NOT installed", text)
        self.assertIn("systemctl restart systemd-journald", text)
        self.assertIn("91.6%", text)

        cp = configparser.ConfigParser()
        cp.optionxform = str
        cp.read_string(text)
        j = cp["Journal"]
        self.assertEqual(j["Storage"], "persistent")
        self.assertEqual(j["SystemMaxUse"], "2G")
        self.assertEqual(j["SystemKeepFree"], "4G")
        self.assertEqual(j["RuntimeMaxUse"], "64M")
        self.assertEqual(j["SyncIntervalSec"], "5s")

        # Validate live 469.2 MiB drops well below soak-report warn threshold (80%).
        report_path = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-soak-report"
        loader = importlib.machinery.SourceFileLoader("kk11_soak_rep_cfg", str(report_path))
        spec = importlib.util.spec_from_loader("kk11_soak_rep_cfg", loader)
        rep_mod = importlib.util.module_from_spec(spec)
        loader.exec_module(rep_mod)
        max_bytes = rep_mod.parse_size_bytes(j["SystemMaxUse"])
        used_bytes = rep_mod.parse_size_bytes("469.2M")
        self.assertLess(used_bytes * 100.0 / max_bytes, 30.0)

    def test_wifi_builder_quiet_rx_replay_patch_helper(self):
        """#119 stage 7: patch_wlan_quiet_rx_replay demotes exact WARN line to TRACE and fails loudly otherwise."""
        text = WIFI_BUILDER.read_text(encoding="utf-8")
        self.assertIn('WLAN_QUIET_RX_REPLAY="${WLAN_QUIET_RX_REPLAY:-1}"', text)
        self.assertIn("patch_wlan_quiet_rx_replay", text)

        harness = self.root / "wifi_patch_harness.sh"
        harness.write_text(
            "#!/usr/bin/env bash\nset -euo pipefail\n"
            + self._extract_shell_func(WIFI_BUILDER, "patch_wlan_quiet_rx_replay")
            + '\npatch_wlan_quiet_rx_replay "$1"\n',
            encoding="utf-8",
        )
        os.chmod(harness, 0o755)

        good = self.root / "que_mgt_ok.c"
        good.write_text(
            'if (qmRxDetectReplay(a, b)) {\n'
            '\tDBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");\n'
            '\treturn TRUE;\n'
            '}\n',
            encoding="utf-8",
        )
        res = subprocess.run(["bash", str(harness), str(good)], capture_output=True, text=True, check=False)
        self.assertEqual(res.returncode, 0, res.stderr)
        patched = good.read_text(encoding="utf-8")
        self.assertIn('DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\\n");', patched)
        self.assertIn("return TRUE;", patched)
        self.assertNotIn('DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");', patched)

        # Missing file, missing line, and duplicate line must all fail loudly.
        missing_line = self.root / "que_mgt_missing.c"
        missing_line.write_text("return TRUE;\n", encoding="utf-8")
        dup_line = self.root / "que_mgt_dup.c"
        dup_line.write_text(
            'DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");\n'
            'DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");\n',
            encoding="utf-8",
        )
        for label, target in (
            ("missing_file", self.root / "nope.c"),
            ("missing_line", missing_line),
            ("dup_line", dup_line),
        ):
            r = subprocess.run(["bash", str(harness), str(target)], capture_output=True, text=True, check=False)
            self.assertNotEqual(r.returncode, 0, f"expected failure for {label}")
            self.assertIn("ERROR:", r.stderr, f"expected ERROR for {label}")

    # --- stage 10 (#119) gated WLAN diff & next-cycle runbook tests -------

    def test_wifi_quiet_rx_replay_diff_and_flag_validation(self):
        """#119 stage 10: repo-versioned wlan-quiet-rx-replay.diff matches
        patch_wlan_quiet_rx_replay() with zero fuzz, and invalid flag values fail loudly."""
        diff_path = REPO_ROOT / "Documentation/kingkong-11/wlan-quiet-rx-replay.diff"
        self.assertTrue(diff_path.is_file(), f"missing {diff_path}")
        diff_text = diff_path.read_text(encoding="utf-8")
        self.assertIn("SOURCE-ONLY / GATED", diff_text)
        self.assertIn("OWNER-APPROVED flash", diff_text)
        self.assertIn("WLAN_QUIET_RX_REPLAY=0", diff_text)
        self.assertIn("0x17:0x13", diff_text)
        self.assertIn('--- a/drivers/wlan_gen4m/nic/que_mgt.c', diff_text)
        self.assertIn('-		DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");', diff_text)
        self.assertIn('+		DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\\n");', diff_text)
        diff_body = diff_text.split("--- a/", 1)[1]
        self.assertNotIn("hs20.c", diff_body)
        self.assertNotIn("Drop Gratuitous ARP", diff_body)
        self.assertNotIn("Mark NULL the Packet", diff_body)

        # scripts/build-mt6855-wifi.sh must reject invalid WLAN_QUIET_RX_REPLAY values.
        wifi_text = WIFI_BUILDER.read_text(encoding="utf-8")
        self.assertIn("Documentation/kingkong-11/wlan-quiet-rx-replay.diff", wifi_text)
        for bad_val in ("2", "yes", "true", "-1", "01", "false", " "):
            env = os.environ.copy()
            env["WLAN_QUIET_RX_REPLAY"] = bad_val
            res = subprocess.run(
                ["bash", str(WIFI_BUILDER)],
                env=env,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                timeout=30,
                check=False,
            )
            self.assertNotEqual(res.returncode, 0, f"expected rejection for {bad_val!r}")
            self.assertIn("ERROR: WLAN_QUIET_RX_REPLAY must be 0 or 1", res.stderr)

        # WLAN_QUIET_RX_REPLAY=0 leaves que_mgt.c untouched; =1 and unset apply exactly once.
        case_m = re.search(
            r'^case "\$\{WLAN_QUIET_RX_REPLAY\}" in.*?^esac$',
            wifi_text,
            re.M | re.S,
        )
        guard_m = re.search(
            r'^if \[ "\$\{WLAN_QUIET_RX_REPLAY\}" = "1" \]; then.*?^fi$',
            wifi_text,
            re.M | re.S,
        )
        self.assertIsNotNone(case_m)
        self.assertIsNotNone(guard_m)
        guard_harness = self.root / "wifi_guard.sh"
        guard_harness.write_text(
            "#!/usr/bin/env bash\nset -euo pipefail\n"
            'SCRATCH="$1"\n'
            'WLAN_QUIET_RX_REPLAY="${WLAN_QUIET_RX_REPLAY:-1}"\n'
            + case_m.group(0)
            + "\n"
            + self._extract_shell_func(WIFI_BUILDER, "patch_wlan_quiet_rx_replay")
            + "\n"
            + guard_m.group(0)
            + "\n",
            encoding="utf-8",
        )
        os.chmod(guard_harness, 0o755)
        orig_snippet = (
            '\t\tprDetRplyInfo->arReplayPNInfo[ucKeyID].auPN[5]);\n'
            '\tif (qmRxDetectReplay(pucPN,\n'
            '\t\t\tprDetRplyInfo->arReplayPNInfo[ucKeyID].auPN)) {\n'
            '\t\tDBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");\n'
            '\t\treturn TRUE;\n'
            '\t}\n\n'
        )
        expected_patched = orig_snippet.replace(
            'DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");',
            'DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\\n");',
            1,
        )
        staged = self.root / "scratch-zero"
        qm = staged / "wifi_port/wlan_gen4m/nic/que_mgt.c"
        qm.parent.mkdir(parents=True)
        qm.write_text(orig_snippet, encoding="utf-8")
        env0 = os.environ.copy()
        env0["WLAN_QUIET_RX_REPLAY"] = "0"
        res0 = subprocess.run(
            ["bash", str(guard_harness), str(staged)],
            env=env0,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(res0.returncode, 0, res0.stderr)
        self.assertEqual(qm.read_text(encoding="utf-8"), orig_snippet)

        # Unset (default=1) and explicit =1 each apply the patch once; re-running fails loudly.
        for label, flag_val in (("default_unset", None), ("explicit_one", "1")):
            d = self.root / f"scratch-{label}"
            target = d / "wifi_port/wlan_gen4m/nic/que_mgt.c"
            target.parent.mkdir(parents=True)
            target.write_text(orig_snippet, encoding="utf-8")
            env_i = os.environ.copy()
            if flag_val is None:
                env_i.pop("WLAN_QUIET_RX_REPLAY", None)
            else:
                env_i["WLAN_QUIET_RX_REPLAY"] = flag_val
            first = subprocess.run(
                ["bash", str(guard_harness), str(d)],
                env=env_i,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(first.returncode, 0, f"{label}: {first.stderr}")
            after = target.read_text(encoding="utf-8")
            self.assertEqual(after, expected_patched)
            self.assertEqual(after.count('DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\\n");'), 1)
            self.assertEqual(after.count('DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\\n");'), 0)

            second = subprocess.run(
                ["bash", str(guard_harness), str(d)],
                env=env_i,
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(second.returncode, 0, f"{label}: second apply must fail loudly")
            self.assertIn("ERROR: expected qmHandleRxReplay WARN log line not found", second.stderr)
            self.assertEqual(target.read_text(encoding="utf-8"), expected_patched)

        # If the rewrite step silently does nothing, post-patch verification must fail loudly.
        noop_bin = self.root / "noop-bin"
        noop_bin.mkdir()
        fake_py = noop_bin / "python3"
        fake_py.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
        os.chmod(fake_py, 0o755)
        d_noop = self.root / "scratch-noop-verify"
        t_noop = d_noop / "wifi_port/wlan_gen4m/nic/que_mgt.c"
        t_noop.parent.mkdir(parents=True)
        t_noop.write_text(orig_snippet, encoding="utf-8")
        env_noop = os.environ.copy()
        env_noop["WLAN_QUIET_RX_REPLAY"] = "1"
        env_noop["PATH"] = f"{noop_bin}:{env_noop['PATH']}"
        r_noop = subprocess.run(
            ["bash", str(guard_harness), str(d_noop)],
            env=env_noop,
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(r_noop.returncode, 0, "post-patch verification must fail loudly")
        self.assertIn("ERROR: failed to verify WLAN_QUIET_RX_REPLAY patch", r_noop.stderr)

        # Against real read-only beryl source (when present), diff and helper must match byte-for-byte.
        beryl_qm = Path.home() / "github_repos/beryl-mainline-linux/drivers/wlan_gen4m/nic/que_mgt.c"
        if beryl_qm.is_file() and shutil.which("patch"):
            copy_diff = self.root / "que_mgt.diff.c"
            copy_fn = self.root / "que_mgt.fn.c"
            shutil.copyfile(beryl_qm, copy_diff)
            shutil.copyfile(beryl_qm, copy_fn)
            patch_body = "".join(
                ln for ln in diff_text.splitlines(keepends=True) if not ln.startswith("#")
            )
            p_res = subprocess.run(
                ["patch", "--fuzz=0", "--quiet", str(copy_diff)],
                input=patch_body,
                text=True,
                capture_output=True,
                check=False,
            )
            self.assertEqual(p_res.returncode, 0, p_res.stdout + p_res.stderr)
            fn_harness = self.root / "wifi_fn_only.sh"
            fn_harness.write_text(
                "#!/usr/bin/env bash\nset -euo pipefail\n"
                + self._extract_shell_func(WIFI_BUILDER, "patch_wlan_quiet_rx_replay")
                + '\npatch_wlan_quiet_rx_replay "$1"\n',
                encoding="utf-8",
            )
            os.chmod(fn_harness, 0o755)
            f_res = subprocess.run(
                ["bash", str(fn_harness), str(copy_fn)],
                stdin=subprocess.DEVNULL,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(f_res.returncode, 0, f_res.stderr)
            self.assertEqual(copy_diff.read_bytes(), copy_fn.read_bytes())

    def test_issue119_next_cycle_runbook_contract(self):
        """#119 stage 10/11: runbook documents bundle, stage-11 Wi-Fi module,
        reload-vs-reboot guidance, separate owner approvals, single flash command
        without --reboot, post-flash checks, rollback path, and zero checksums/raw dd."""
        runbook = REPO_ROOT / "Documentation/kingkong-11/ISSUE-119-NEXT-CYCLE-RUNBOOK.md"
        self.assertTrue(runbook.is_file(), f"missing {runbook}")
        text = runbook.read_text(encoding="utf-8")
        self.assertIn("out/dist-next-119-stage10/", text)
        self.assertIn("out/dist-next-119-stage11/", text)
        self.assertIn("wifi-modules-stage11/wlan_drv_gen4m_6855.ko", text)
        self.assertIn("module reload only", text)
        self.assertIn("reboot required", text)
        self.assertIn("OWNER APPROVAL REQUIRED", text)
        self.assertIn("SEPARATE OWNER APPROVAL REQUIRED", text)
        self.assertIn("PREFLIGHT_RESULT=PASS failed_gates=none", text)
        self.assertIn("/usr/local/sbin/kingkong-11-kernel-update", text)
        self.assertIn("/root/boot_a-rollback-7.3.8-g7422c739310e.img", text)
        self.assertIn("/var/backups/kingkong11-ota/boot_a.prev.img", text)
        self.assertIn("wlan_drv_gen4m_6855.ko.pre-stage11", text)
        self.assertIn("wlan-quiet-rx-replay.diff", text)
        self.assertIn("journald-persistent-next.conf", text)
        self.assertIn("mtk-wdt/status", text)
        self.assertIn("kingkong-11-soak-report --dry-run", text)
        flash_block = re.search(
            r"## 3\. Single flash command.*?```sh\n(.*?)```", text, re.S
        ).group(1)
        self.assertNotIn("--reboot", flash_block)
        self.assertIn("out/dist-next-119-stage11/boot.img", flash_block)
        self.assertNotRegex(text, r"\b[0-9a-f]{64}\b")
        self.assertNotIn("dd if=", text)

    def test_issue119_post_soak_maintenance_runbook_contract(self):
        """#119 stage 12: section 8 defines separate owner-approved steps
        (a) journald -> (b) optional WLAN reload -> (c) boot_a flash -> (d) reboot,
        each with approval, verification, and rollback, plus hand-off command."""
        import configparser

        runbook = REPO_ROOT / "Documentation/kingkong-11/ISSUE-119-NEXT-CYCLE-RUNBOOK.md"
        text = runbook.read_text(encoding="utf-8")
        self.assertIn("## 8. Post-soak maintenance sequence", text)
        sec8 = text.split("## 8. Post-soak maintenance sequence", 1)[1]

        markers = [
            "### 8.0 One-command soak-milestone hand-off",
            "### Step (a): `journald` drop-in install + `systemd-journald` restart",
            "### Step (b): Optional standalone `wlan_drv_gen4m_6855.ko` swap + module reload",
            "### Step (c): `boot_a` flash of the stage-11 bundle",
            "### Step (d): Separate reboot decision",
        ]
        positions = [sec8.index(m) for m in markers]
        self.assertEqual(positions, sorted(positions), "steps must be ordered (a)->(b)->(c)->(d)")

        # Every step (a)-(d) must state its own approval, verification, and rollback.
        for idx, heading in enumerate(markers[1:], start=1):
            start = sec8.index(heading)
            end = sec8.index(markers[idx + 1]) if idx + 1 < len(markers) else len(sec8)
            chunk = sec8[start:end]
            self.assertIn("**Approval requirement:**", chunk, heading)
            self.assertIn("SEPARATE OWNER APPROVAL REQUIRED", chunk, heading)
            self.assertIn("**Verification command:**", chunk, heading)
            self.assertIn("**Rollback:**", chunk, heading)

        # Specific guardrails.
        self.assertIn("--with-preflight", sec8)
        self.assertIn("--target-milestone-utc 2027-01-01T07:16:32Z", sec8)
        self.assertIn("Non-Wi-Fi fallback", sec8)
        self.assertIn("modules.tar.gz", sec8)
        self.assertIn("99-kingkong11-persistent.conf.pre-stage12", sec8)
        self.assertIn("journald_dropin", text)

        # In-repo kingkong-11-rootfs-sync heredoc must match journald-persistent-next.conf.
        prop = REPO_ROOT / "Documentation/kingkong-11/journald-persistent-next.conf"
        sync = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-rootfs-sync"
        m = re.search(
            r'^cat > "\$\{ROOT\}/etc/systemd/journald\.conf\.d/99-kingkong11-persistent\.conf" <<\'EOF\'\n(.*?)\nEOF$',
            sync.read_text(encoding="utf-8"),
            re.M | re.S,
        )
        self.assertIsNotNone(m, "journald heredoc missing in kingkong-11-rootfs-sync")
        cp_prop = configparser.ConfigParser()
        cp_prop.optionxform = str
        cp_prop.read_string(prop.read_text(encoding="utf-8"))
        cp_sync = configparser.ConfigParser()
        cp_sync.optionxform = str
        cp_sync.read_string(m.group(1))
        self.assertEqual(dict(cp_prop["Journal"]), dict(cp_sync["Journal"]))

    def test_issue119_stage13_milestone_note_and_warnings(self):
        """#119 stage 13: runbook records reached >=48h milestone, journal
        pressure rationale for step (a), default-bundle warning, and preserves
        separate ordered owner approvals and rollback safety."""
        runbook = REPO_ROOT / "Documentation/kingkong-11/ISSUE-119-NEXT-CYCLE-RUNBOOK.md"
        text = runbook.read_text(encoding="utf-8")
        self.assertIn("Milestone reached (`2027-01-01T07:16:32Z` passed", text)
        self.assertIn("soak acceptance criterion of `#119` is **met**", text)
        self.assertIn("Issue `#119` stays **OPEN**", text)
        self.assertIn("`190`", text)
        self.assertIn("172869", text)
        self.assertIn("48.02h", text)
        self.assertIn("reset_detected=0", text)
        self.assertIn("alert_samples=0", text)
        self.assertIn("8/8", text)
        self.assertIn("Default-bundle warning:", text)
        self.assertIn("out/dist-next-119-stage11", text)
        self.assertIn("out/dist", text)
        self.assertIn("517.8MiB/512M", text)
        self.assertIn("101.1%", text)
        self.assertIn("unclean=5", text)
        self.assertIn("Why step (a) matters", text)
        self.assertIn("`(a) -> (b) -> (c) -> (d)`", text)
        self.assertIn("## 6. Rollback path", text)
        self.assertNotRegex(text, r"\b[0-9a-f]{64}\b")


if __name__ == "__main__":
    unittest.main(verbosity=2)
