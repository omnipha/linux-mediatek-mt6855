#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-3-Clause
"""Host unit tests for kingkong-11-preflight-gate (#119 stage 8)."""

from __future__ import annotations

import gzip
import importlib.machinery
import importlib.util
import io
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
from unittest import mock

sys.dont_write_bytecode = True

REPO_ROOT = Path(__file__).resolve().parents[3]
GATE_PATH = REPO_ROOT / "Documentation/kingkong-11/kingkong-11-preflight-gate"
BUILD_SCRIPT = REPO_ROOT / "build-kingkong11.sh"
DTS_PATH = REPO_ROOT / "arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts"
DEFCONFIG = REPO_ROOT / "arch/arm64/configs/omnipha_mt6855_defconfig"

BOOT_V4 = struct.Struct("<8s9I1536sI")
PAGE_SIZE = 4096
BOOT_SIZE = 64 * 1024 * 1024
HEX64_RE = re.compile(r"\b[0-9a-f]{64}\b")

VALID_RAMOOPS_CMDLINE = (
    "rdinit=/init.omnipha console=tty0 panic=10 oops=panic "
    "ramoops.record_size=0x10000 ramoops.console_size=0x80000 "
    "ramoops.pmsg_size=0x20000 ramoops.ftrace_size=0 "
    "ramoops.max_reason=4 ramoops.ecc=1 "
    "root=PARTLABEL=linux rootfstype=ext4 rw rootwait"
)


def load_gate():
    loader = importlib.machinery.SourceFileLoader("kk11_preflight_gate", str(GATE_PATH))
    spec = importlib.util.spec_from_loader("kk11_preflight_gate", loader)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


gate = load_gate()


def _fake_ko(krel: str, *, flags: str = "SMP preempt mod_unload aarch64") -> bytes:
    return f"\x7fELF fake ko\nvermagic={krel} {flags}\x00".encode()


def _write_modules_dir(
    base: Path,
    krel: str,
    *,
    extra_mods: dict[str, bytes] | None = None,
    include_pvrsrv: bool = True,
    include_mfg: bool = True,
    flags: str = "SMP preempt mod_unload aarch64",
) -> Path:
    modroot = base / krel
    if include_mfg:
        mfg = modroot / "kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko"
        mfg.parent.mkdir(parents=True, exist_ok=True)
        mfg.write_bytes(_fake_ko(krel, flags=flags))
    if include_pvrsrv:
        pvr = modroot / "extra/pvrsrvkm_mt6855.ko"
        pvr.parent.mkdir(parents=True, exist_ok=True)
        pvr.write_bytes(_fake_ko(krel, flags=flags))
    if extra_mods:
        for rel, data in extra_mods.items():
            dst = modroot / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            dst.write_bytes(data)
    return modroot


def _write_modules_tar(tar_path: Path, entries: dict[str, bytes]) -> Path:
    tar_path.parent.mkdir(parents=True, exist_ok=True)
    with tarfile.open(tar_path, "w:gz") as tf:
        for arcname, data in sorted(entries.items()):
            info = tarfile.TarInfo(name=arcname)
            info.size = len(data)
            info.mode = 0o644
            tf.addfile(info, io.BytesIO(data))
    return tar_path


def _std_tar_entries(
    krel: str, *, flags: str = "SMP preempt mod_unload aarch64"
) -> dict[str, bytes]:
    return {
        f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(
            krel, flags=flags
        ),
        f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel, flags=flags),
        f"lib/modules/{krel}/extra/wlan_drv_gen4m_6855.ko": _fake_ko(krel, flags=flags),
    }


def _write_fake_boot_v4_avb(path: Path, krel: str, cmdline: str) -> Path:
    """Create a sparse 64 MiB ANDROID! v4 image with AVBf/AVB0 markers."""
    kdata = gzip.compress(f"Linux version {krel} (test@host)\x00".encode("ascii"))
    ramdisk = b"070701fake"
    hdr = BOOT_V4.pack(
        b"ANDROID!",
        len(kdata),
        len(ramdisk),
        0,
        0,
        0,
        0,
        0,
        0,
        4,
        cmdline.encode("utf-8"),
        0,
    )
    hdr_page = hdr.ljust(PAGE_SIZE, b"\x00")
    vbmeta_off = 1024 * 1024
    footer = struct.pack(">4sIIQQQ", b"AVBf", 1, 0, 512 * 1024, vbmeta_off, 256)
    footer = footer.ljust(64, b"\x00")
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "wb") as fh:
        fh.truncate(BOOT_SIZE)
        fh.seek(0)
        fh.write(hdr_page)
        fh.write(kdata)
        fh.seek(vbmeta_off)
        fh.write(b"AVB0")
        fh.seek(BOOT_SIZE - 64)
        fh.write(footer)
    return path


def _snapshot_tree(root: Path) -> dict[str, tuple[int, int]]:
    snap: dict[str, tuple[int, int]] = {}
    for p in sorted(root.rglob("*")):
        st = p.lstat()
        snap[str(p.relative_to(root))] = (st.st_size, st.st_mtime_ns)
    return snap


class TestPreflightGate(unittest.TestCase):
    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-preflight-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()
        self.running_krel = "7.3.8-g111111111111"
        self.next_krel = "7.3.8-g222222222222"
        self.dist = self.root / "dist"
        self.dist.mkdir()
        self.rollback_dir = self.root / "rollbacks"
        self.rollback_dir.mkdir()
        self.out_dir = self.root / "out"
        self.out_dir.mkdir()

    def _make_passing_fixture(self) -> tuple[Path, Path, Path]:
        tar_path = _write_modules_tar(
            self.dist / "modules.tar.gz", _std_tar_entries(self.next_krel)
        )
        (self.dist / "kernel-release").write_text(self.next_krel + "\n", encoding="utf-8")
        boot_path = _write_fake_boot_v4_avb(
            self.dist / "boot.img", self.next_krel, VALID_RAMOOPS_CMDLINE
        )
        mod_parent = self.root / "staged-mods"
        _write_modules_dir(mod_parent, self.next_krel)
        rb_path = self.rollback_dir / f"boot_a-rollback-{self.running_krel}-111111111.img"
        rb_path.write_bytes(b"fake-small-readable-rollback")
        return tar_path, boot_path, mod_parent

    def _run_cli(self, argv: list[str]) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [sys.executable, str(GATE_PATH), *argv],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=30,
            check=False,
        )

    def test_full_dry_run_passes_without_writes_or_checksums(self):
        _, _, mod_parent = self._make_passing_fixture()
        before = _snapshot_tree(self.root)
        res = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(mod_parent),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        after = _snapshot_tree(self.root)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual(before, after, "dry-run must not create or modify any files")
        self.assertIn("mode=dry-run", res.stdout)
        self.assertIn("PASS build_script_helpers:", res.stdout)
        self.assertIn("PASS modules_tar: 3/3 .ko", res.stdout)
        self.assertIn("PASS modules_dir: 2/2 .ko", res.stdout)
        self.assertIn("PASS rollback_image: present:", res.stdout)
        self.assertIn("PASS cmdline_ramoops:", res.stdout)
        self.assertIn("PASS boot_img:", res.stdout)
        self.assertIn("PASS dts_ramoops:", res.stdout)
        self.assertIn("PREFLIGHT_RESULT=PASS failed_gates=none", res.stdout)
        self.assertIsNone(HEX64_RE.search(res.stdout), "must never print checksums")

    def test_json_output_and_nonzero_exit_on_failure(self):
        self._make_passing_fixture()
        # Remove rollback image so gate fails loudly.
        for p in self.rollback_dir.iterdir():
            p.unlink()
        res = self._run_cli([
            "--dry-run",
            "--json",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res.returncode, 0)
        payload = json.loads(res.stdout)
        self.assertEqual(payload["mode"], "dry-run")
        self.assertEqual(payload["result"], "FAIL")
        self.assertEqual(payload["failed_gates"], ["rollback_image"])
        rb = next(g for g in payload["gates"] if g["gate"] == "rollback_image")
        self.assertEqual(rb["meta"]["status"], "absent")
        self.assertIn("absent:", rb["detail"])

    def test_modules_tar_rejects_missing_mod_unload_gpu_and_mixed_vermagic(self):
        self._make_passing_fixture()
        cases = {
            "missing_mod_unload": _std_tar_entries(
                self.next_krel, flags="SMP preempt aarch64"
            ),
            "missing_pvrsrv": {
                k: v
                for k, v in _std_tar_entries(self.next_krel).items()
                if "pvrsrvkm_mt6855.ko" not in k
            },
            "missing_mfg": {
                k: v
                for k, v in _std_tar_entries(self.next_krel).items()
                if "mt6855-mfg-pwr.ko" not in k
            },
            "mixed_flags": {
                **_std_tar_entries(self.next_krel),
                f"lib/modules/{self.next_krel}/extra/wlan_drv_gen4m_6855.ko": _fake_ko(
                    self.next_krel, flags="SMP preempt mod_unload modversions aarch64"
                ),
            },
            "two_releases": {
                **_std_tar_entries(self.next_krel),
                f"lib/modules/{self.running_krel}/extra/extra.ko": _fake_ko(self.running_krel),
            },
            "wrong_release": _std_tar_entries(self.running_krel),
        }
        for label, entries in cases.items():
            tar_path = _write_modules_tar(self.root / f"{label}.tar.gz", entries)
            res = self._run_cli([
                "--dry-run",
                "--dist-dir", str(self.dist),
                "--out-dir", str(self.out_dir),
                "--modules-tar", str(tar_path),
                "--expected-release", self.next_krel,
                "--rollback-dir", str(self.rollback_dir),
                "--running-release", self.running_krel,
            ])
            self.assertNotEqual(res.returncode, 0, f"{label} should fail")
            self.assertIn("FAIL modules_tar:", res.stdout, f"{label}: {res.stdout}")

    def test_modules_dir_reuses_verify_module_vermagic_and_catches_stale_autoconf(self):
        _, _, mod_parent = self._make_passing_fixture()

        # Bad module lacking mod_unload must fail loudly.
        bad_parent = self.root / "bad-mods"
        _write_modules_dir(bad_parent, self.next_krel, flags="SMP preempt aarch64")
        res_bad = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(bad_parent),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_bad.returncode, 0)
        self.assertIn("FAIL modules_dir:", res_bad.stdout)
        self.assertIn("mod_unload", res_bad.stdout)

        # Missing target release dir must NOT fall through to sibling release dirs.
        other_parent = self.root / "other-mods"
        _write_modules_dir(other_parent, self.running_krel)
        res_miss = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(other_parent),
            "--expected-release", self.next_krel,
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_miss.returncode, 0)
        self.assertIn("FAIL modules_dir:", res_miss.stdout)
        self.assertIn("missing", res_miss.stdout)

        # Stale autoconf.h vs .config for target release must fail expected_vermagic.
        (self.out_dir / ".config").write_text(
            "CONFIG_SMP=y\nCONFIG_PREEMPT_BUILD=y\nCONFIG_MODULE_UNLOAD=y\nCONFIG_PSTORE_RAM=y\n",
            encoding="utf-8",
        )
        gen = self.out_dir / "include/generated"
        cfg = self.out_dir / "include/config"
        gen.mkdir(parents=True)
        cfg.mkdir(parents=True)
        (cfg / "kernel.release").write_text(self.next_krel + "\n", encoding="utf-8")
        (gen / "autoconf.h").write_text(
            "#define CONFIG_SMP 1\n#define CONFIG_PREEMPT_BUILD 1\n",
            encoding="utf-8",
        )
        res_stale = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(mod_parent),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_stale.returncode, 0)
        self.assertIn("FAIL expected_vermagic:", res_stale.stdout)
        self.assertIn("CONFIG_MODULE_UNLOAD", res_stale.stdout)

        # Fixing autoconf.h makes expected_vermagic + verify_module_vermagic pass.
        (gen / "autoconf.h").write_text(
            "#define CONFIG_SMP 1\n#define CONFIG_PREEMPT_BUILD 1\n#define CONFIG_MODULE_UNLOAD 1\n",
            encoding="utf-8",
        )
        res_ok = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(mod_parent),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertEqual(res_ok.returncode, 0, res_ok.stdout)
        self.assertIn("verify_module_vermagic", res_ok.stdout)

    def test_explicit_modules_tar_does_not_leak_default_dist_release(self):
        # Put a stale release in default out/dist/kernel-release.
        stale_dist = self.out_dir / "dist"
        stale_dist.mkdir()
        (stale_dist / "kernel-release").write_text(self.running_krel + "\n", encoding="utf-8")
        other_dir = self.root / "other-bundle"
        tar_path = _write_modules_tar(
            other_dir / "modules.tar.gz", _std_tar_entries(self.next_krel)
        )
        rb_path = self.rollback_dir / f"boot_a-rollback-{self.running_krel}.img"
        rb_path.write_bytes(b"rb")
        res = self._run_cli([
            "--dry-run",
            "--out-dir", str(self.out_dir),
            "--modules-tar", str(tar_path),
            "--no-boot-img",
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertEqual(res.returncode, 0, res.stdout)
        self.assertIn("PASS modules_tar:", res.stdout)

    def test_rollback_matching_edge_cases(self):
        kk11 = gate.load_kernel_update_module()
        krel = "7.3.8-gabcdef012345"

        # Matching patterns: plain, short-sha suffix, and prefix.
        for name in (
            f"boot_a-rollback-{krel}.img",
            f"boot_a-rollback-{krel}-abcdef012.img",
            f"boot_a-rollback-pre-119-reflash-{krel}.img",
        ):
            d = self.root / f"rb-ok-{name}"
            d.mkdir()
            (d / name).write_bytes(b"ok")
            ok, msg, meta = gate.check_rollback_image(d, krel, "a", kk11)
            self.assertTrue(ok, f"{name}: {msg}")
            self.assertEqual(meta["status"], "present")
            self.assertIsNone(HEX64_RE.search(msg))

        # Non-matching patterns: -dirty suffix, prefix collision, wrong slot, sidecar.
        for name in (
            f"boot_a-rollback-{krel}-dirty.img",
            f"boot_a-rollback-{krel}9.img",
            f"boot_b-rollback-{krel}.img",
            f"boot_a-rollback-{krel}.img.sha256",
        ):
            d = self.root / f"rb-bad-{name}"
            d.mkdir()
            (d / name).write_bytes(b"nope")
            ok, msg, meta = gate.check_rollback_image(d, krel, "a", kk11)
            self.assertFalse(ok, f"{name} must not match")
            self.assertEqual(meta["status"], "absent")

        # Empty file must fail loudly.
        d_empty = self.root / "rb-empty"
        d_empty.mkdir()
        (d_empty / f"boot_a-rollback-{krel}.img").write_bytes(b"")
        ok, msg, _ = gate.check_rollback_image(d_empty, krel, "a", kk11)
        self.assertFalse(ok)
        self.assertIn("empty=1", msg)

        # Full 64 MiB dump with wrong embedded release must fail loudly.
        d_wrong = self.root / "rb-wrong-rel"
        d_wrong.mkdir()
        _write_fake_boot_v4_avb(
            d_wrong / f"boot_a-rollback-{krel}.img",
            "7.3.8-g000000000000",
            VALID_RAMOOPS_CMDLINE,
        )
        ok, msg, _ = gate.check_rollback_image(d_wrong, krel, "a", kk11)
        self.assertFalse(ok)
        self.assertIn("header_or_release_mismatch=1", msg)

        # Full 64 MiB dump matching running release passes without printing checksums.
        d_good64 = self.root / "rb-good-64"
        d_good64.mkdir()
        _write_fake_boot_v4_avb(
            d_good64 / f"boot_a-rollback-{krel}.img", krel, VALID_RAMOOPS_CMDLINE
        )
        ok, msg, meta = gate.check_rollback_image(d_good64, krel, "a", kk11)
        self.assertTrue(ok, msg)
        self.assertEqual(meta["status"], "present")
        self.assertIsNone(HEX64_RE.search(msg))

        # PermissionError when listing directory must fail cleanly.
        with mock.patch("os.listdir", side_effect=PermissionError("denied")):
            ok, msg, meta = gate.check_rollback_image(d_empty, krel, "a", kk11)
            self.assertFalse(ok)
            self.assertEqual(meta["status"], "unreadable")
            self.assertIn("PermissionError", msg)

    def test_cmdline_ramoops_and_boot_img_reject_duplicates_and_drift(self):
        self._make_passing_fixture()
        bad_cmds = {
            "dup_key": VALID_RAMOOPS_CMDLINE + " ramoops.ecc=1",
            "redundant_mem_addr": VALID_RAMOOPS_CMDLINE + " ramoops.mem_address=0x48090000",
            "redundant_mem_size": VALID_RAMOOPS_CMDLINE + " ramoops.mem_size=0xe0000",
            "ecc_zero": VALID_RAMOOPS_CMDLINE.replace("ramoops.ecc=1", "ramoops.ecc=0"),
            "missing_ecc": VALID_RAMOOPS_CMDLINE.replace(" ramoops.ecc=1", ""),
            "malformed_tok": VALID_RAMOOPS_CMDLINE + " ramoops.ecc",
            "ftrace_enabled": VALID_RAMOOPS_CMDLINE.replace(
                "ramoops.ftrace_size=0", "ramoops.ftrace_size=0x10000"
            ),
            "forbidden_root": VALID_RAMOOPS_CMDLINE.replace(
                "root=PARTLABEL=linux", "root=/dev/ram"
            ),
        }
        for label, cmd in bad_cmds.items():
            res = self._run_cli([
                "--dry-run",
                "--dist-dir", str(self.dist),
                "--out-dir", str(self.out_dir),
                "--rollback-dir", str(self.rollback_dir),
                "--running-release", self.running_krel,
                "--cmdline", cmd,
            ])
            self.assertNotEqual(res.returncode, 0, f"{label} should fail")
            self.assertIn("FAIL cmdline_ramoops:", res.stdout, f"{label}: {res.stdout}")

        # boot.img with wrong embedded release fails.
        bad_boot_rel = _write_fake_boot_v4_avb(
            self.root / "bad-rel-boot.img", self.running_krel, VALID_RAMOOPS_CMDLINE
        )
        res_rel = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--boot-img", str(bad_boot_rel),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_rel.returncode, 0)
        self.assertIn("FAIL boot_img:", res_rel.stdout)

        # boot.img with duplicate ramoops key fails.
        bad_boot_cmd = _write_fake_boot_v4_avb(
            self.root / "bad-cmd-boot.img",
            self.next_krel,
            VALID_RAMOOPS_CMDLINE + " ramoops.max_reason=4",
        )
        res_cmd = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--boot-img", str(bad_boot_cmd),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_cmd.returncode, 0)
        self.assertIn("FAIL boot_img:", res_cmd.stdout)
        self.assertIn("duplicate", res_cmd.stdout)

        # Pre-stage-7 boot.img with redundant vendor_boot_a keys fails.
        bad_boot_redundant = _write_fake_boot_v4_avb(
            self.root / "bad-redundant-boot.img",
            self.next_krel,
            VALID_RAMOOPS_CMDLINE + " ramoops.mem_address=0x48090000 ramoops.mem_size=0xe0000",
        )
        res_red = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--boot-img", str(bad_boot_redundant),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_red.returncode, 0)
        self.assertIn("FAIL boot_img:", res_red.stdout)
        self.assertIn("redundant", res_red.stdout)

        # boot.img built from build-kingkong11.sh DEFAULT_CMDLINE passes cleanly.
        default_cmd = gate.extract_default_cmdline(
            BUILD_SCRIPT.read_text(encoding="utf-8"), BUILD_SCRIPT
        )
        good_boot_default = _write_fake_boot_v4_avb(
            self.root / "good-default-boot.img",
            self.next_krel,
            f"{default_cmd} root=PARTLABEL=linux rootfstype=ext4 rw rootwait",
        )
        res_def = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--boot-img", str(good_boot_default),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertEqual(res_def.returncode, 0, res_def.stdout)
        self.assertIn("PASS boot_img:", res_def.stdout)
        self.assertIn("PREFLIGHT_RESULT=PASS failed_gates=none", res_def.stdout)

    def test_dts_and_build_helper_gates_fail_loudly(self):
        self._make_passing_fixture()
        dts_text = DTS_PATH.read_text(encoding="utf-8")
        bad_dts = self.root / "bad.dts"
        bad_dts.write_text(
            dts_text.replace(
                'bootargs = "console=ttyS0,921600n8',
                'bootargs = "ramoops.ecc=1 console=ttyS0,921600n8',
                1,
            ),
            encoding="utf-8",
        )
        res_dts = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--dts", str(bad_dts),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_dts.returncode, 0)
        self.assertIn("FAIL dts_ramoops:", res_dts.stdout)

        bad_build = self.root / "build-broken.sh"
        bad_build.write_text("#!/usr/bin/env bash\n", encoding="utf-8")
        res_bld = self._run_cli([
            "--dry-run",
            "--build-script", str(bad_build),
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_bld.returncode, 0)
        self.assertIn("FAIL build_script_helpers:", res_bld.stdout)

        # build-kingkong11.sh missing post-pack boot_cmdline check in pack_boot_img must fail.
        bld_text = BUILD_SCRIPT.read_text(encoding="utf-8")
        weak_build = self.root / "build-weak.sh"
        weak_build.write_text(
            bld_text.replace(
                'validate_cmdline_ramoops "${boot_cmdline}" "${RAMOOPS_CFG_CHECK}"',
                "# removed post-pack check",
            ),
            encoding="utf-8",
        )
        res_weak = self._run_cli([
            "--dry-run",
            "--build-script", str(weak_build),
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
        ])
        self.assertNotEqual(res_weak.returncode, 0)
        self.assertIn("FAIL build_script_helpers:", res_weak.stdout)
        self.assertIn("pack_boot_img", res_weak.stdout)

    def test_bundle_with_sha256sums_passes_silently_without_leaking_hashes(self):
        """#119 stage 10: staged bundle layout (incl. SHA256SUMS) passes all 7
        gates with zero writes and never echoes checksums."""
        _, _, mod_parent = self._make_passing_fixture()
        default_cmd = gate.extract_default_cmdline(
            BUILD_SCRIPT.read_text(encoding="utf-8"), BUILD_SCRIPT
        )
        _write_fake_boot_v4_avb(
            self.dist / "boot.img",
            self.next_krel,
            f"{default_cmd} root=PARTLABEL=linux rootfstype=ext4 rw rootwait",
        )
        dummy_hash = "0" * 64
        (self.dist / "SHA256SUMS").write_text(
            f"{dummy_hash}  boot.img\n{dummy_hash}  modules.tar.gz\n",
            encoding="utf-8",
        )
        before = _snapshot_tree(self.root)
        res = self._run_cli([
            "--dry-run",
            "--dist-dir", str(self.dist),
            "--out-dir", str(self.out_dir),
            "--modules-dir", str(mod_parent),
            "--rollback-dir", str(self.rollback_dir),
            "--running-release", self.running_krel,
            "--slot", "a",
        ])
        after = _snapshot_tree(self.root)
        self.assertEqual(res.returncode, 0, res.stdout + res.stderr)
        self.assertEqual(before, after)
        self.assertIn("PREFLIGHT_RESULT=PASS failed_gates=none", res.stdout)
        self.assertIn("PASS journald_dropin:", res.stdout)
        self.assertIsNone(HEX64_RE.search(res.stdout))

    def _make_journald_fixture(
        self,
        *,
        repo_max: str = "512M",
        next_max: str = "2G",
        sync_max: str = "2G",
        installed_max: str | None = "512M",
        sync_extra_heredoc: bool = False,
    ) -> dict[str, Path]:
        jd_dir = self.root / "jd-fixture"
        jd_dir.mkdir(exist_ok=True)
        etc_dir = jd_dir / "etc-journald"
        etc_dir.mkdir(exist_ok=True)

        def conf_text(max_use: str) -> str:
            return (
                "# test drop-in\n"
                "[Journal]\n"
                "Storage=persistent\n"
                f"SystemMaxUse={max_use}\n"
                "SystemKeepFree=4G\n"
                "RuntimeMaxUse=64M\n"
                "SyncIntervalSec=5s\n"
            )

        repo_conf = jd_dir / "journald-persistent.conf"
        repo_conf.write_text(conf_text(repo_max), encoding="utf-8")
        next_conf = jd_dir / "journald-persistent-next.conf"
        next_conf.write_text(conf_text(next_max), encoding="utf-8")

        block = (
            'cat > "${ROOT}/etc/systemd/journald.conf.d/99-kingkong11-persistent.conf" <<\'EOF\'\n'
            + conf_text(sync_max)
            + "EOF\n"
        )
        rootfs_sync = jd_dir / "kingkong-11-rootfs-sync"
        rootfs_sync.write_text(
            "#!/bin/sh\n" + block + (block if sync_extra_heredoc else ""),
            encoding="utf-8",
        )
        installed_conf = etc_dir / "99-kingkong11-persistent.conf"
        if installed_max is not None:
            installed_conf.write_text(conf_text(installed_max), encoding="utf-8")
        elif installed_conf.exists():
            installed_conf.unlink()
        return {
            "repo": repo_conf,
            "next": next_conf,
            "sync": rootfs_sync,
            "installed": installed_conf,
            "etc_dir": etc_dir,
        }

    def test_journald_dropin_gate_pass_absent_and_divergent_fixtures(self):
        """#119 stage 12: journald_dropin checks repo/installed parity and
        next/rootfs-sync consistency, reports MISSING_INSTALLED cleanly when
        absent, fails loudly on divergence/override/unreadable, and never writes."""
        _, _, mod_parent = self._make_passing_fixture()

        def base_args(fx: dict[str, Path]) -> list[str]:
            return [
                "--dry-run",
                "--dist-dir", str(self.dist),
                "--out-dir", str(self.out_dir),
                "--modules-dir", str(mod_parent),
                "--rollback-dir", str(self.rollback_dir),
                "--running-release", self.running_krel,
                "--journald-repo-conf", str(fx["repo"]),
                "--journald-next-conf", str(fx["next"]),
                "--journald-rootfs-sync", str(fx["sync"]),
                "--journald-installed-conf", str(fx["installed"]),
            ]

        # 1. Passing parity with pending SystemMaxUse 512M->2G noted, zero writes.
        fx_ok = self._make_journald_fixture()
        before = _snapshot_tree(self.root)
        res_ok = self._run_cli(base_args(fx_ok))
        after = _snapshot_tree(self.root)
        self.assertEqual(res_ok.returncode, 0, res_ok.stdout + res_ok.stderr)
        self.assertEqual(before, after, "dry-run must never write")
        self.assertIn("PASS journald_dropin:", res_ok.stdout)
        self.assertIn("pending_next_diff=SystemMaxUse(repo=512M != next=2G)", res_ok.stdout)
        self.assertIn("PREFLIGHT_RESULT=PASS failed_gates=none", res_ok.stdout)

        # 2. Absent installed drop-in yields explicit MISSING_INSTALLED (non-fatal).
        fx_absent = self._make_journald_fixture(installed_max=None)
        res_abs = self._run_cli([*base_args(fx_absent), "--json"])
        self.assertEqual(res_abs.returncode, 0, res_abs.stdout + res_abs.stderr)
        payload = json.loads(res_abs.stdout)
        self.assertEqual(payload["result"], "PASS")
        self.assertEqual(payload["failed_gates"], [])
        self.assertEqual(payload["absent_gates"], ["journald_dropin"])
        jd = next(g for g in payload["gates"] if g["gate"] == "journald_dropin")
        self.assertEqual(jd["status"], "MISSING_INSTALLED")
        self.assertEqual(jd["meta"]["installed_state"], "absent")
        self.assertIn("installed_absent:", jd["detail"])

        # 3. Divergent installed drop-in fails loudly with exact directive name.
        fx_div_inst = self._make_journald_fixture(installed_max="128M")
        res_di = self._run_cli(base_args(fx_div_inst))
        self.assertNotEqual(res_di.returncode, 0)
        self.assertIn("FAIL journald_dropin:", res_di.stdout)
        self.assertIn("SystemMaxUse(repo=512M != installed=128M)", res_di.stdout)
        self.assertIn("PREFLIGHT_RESULT=FAIL failed_gates=journald_dropin", res_di.stdout)

        # 4. Divergent next-conf vs rootfs-sync fails loudly even if installed is absent.
        fx_div_sync = self._make_journald_fixture(sync_max="512M", installed_max=None)
        res_ds = self._run_cli(base_args(fx_div_sync))
        self.assertNotEqual(res_ds.returncode, 0)
        self.assertIn("FAIL journald_dropin:", res_ds.stdout)
        self.assertIn("SystemMaxUse(next=2G != rootfs_sync=512M)", res_ds.stdout)
        self.assertIn("PREFLIGHT_RESULT=FAIL failed_gates=journald_dropin", res_ds.stdout)

        # 5. Duplicate heredoc in rootfs-sync fails loudly.
        fx_dup = self._make_journald_fixture(sync_extra_heredoc=True)
        res_dup = self._run_cli(base_args(fx_dup))
        self.assertNotEqual(res_dup.returncode, 0)
        self.assertIn("FAIL journald_dropin:", res_dup.stdout)
        self.assertIn("found 2", res_dup.stdout)

        # 6. Later-sorting sibling override in drop-in dir fails loudly.
        fx_ov = self._make_journald_fixture()
        (fx_ov["etc_dir"] / "99-zz-override.conf").write_text(
            "[Journal]\nSystemMaxUse=64M\n", encoding="utf-8"
        )
        res_ov = self._run_cli(base_args(fx_ov))
        self.assertNotEqual(res_ov.returncode, 0)
        self.assertIn("FAIL journald_dropin:", res_ov.stdout)
        self.assertIn("99-zz-override.conf(SystemMaxUse)", res_ov.stdout)

        # 7. Unreadable installed drop-in (PermissionError) fails loudly.
        fx_perm = self._make_journald_fixture()
        with mock.patch("pathlib.Path.read_text", side_effect=PermissionError("denied")):
            status, detail, meta = gate.check_journald_dropin_gate(
                fx_perm["repo"], fx_perm["next"], fx_perm["sync"], fx_perm["installed"]
            )
            self.assertEqual(status, "FAIL")
            self.assertIn("unreadable", detail)

        # 8. Broken symlink fails loudly.
        fx_sym = self._make_journald_fixture(installed_max=None)
        fx_sym["installed"].symlink_to(fx_sym["etc_dir"] / "nonexistent.conf")
        status_sym, detail_sym, meta_sym = gate.check_journald_dropin_gate(
            fx_sym["repo"], fx_sym["next"], fx_sym["sync"], fx_sym["installed"]
        )
        self.assertEqual(status_sym, "FAIL")
        self.assertEqual(meta_sym["installed_state"], "broken_symlink")
        self.assertIn("broken symlink", detail_sym)


if __name__ == "__main__":
    unittest.main(verbosity=2)
