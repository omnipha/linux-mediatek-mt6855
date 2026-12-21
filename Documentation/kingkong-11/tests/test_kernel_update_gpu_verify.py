#!/usr/bin/python3
# SPDX-License-Identifier: BSD-3-Clause
"""Issue #98: kingkong-11-kernel-update must verify GPU module staging.

Builds synthetic modules.tar.gz trees in a temp dir (no UFS, no flashing, no
watchdog interaction: verify_gpu_modules is pure tarball analysis) and asserts
that every kernel release in the tarball carries mt6855-mfg-pwr.ko and
pvrsrvkm_mt6855.ko with a matching vermagic.
"""

import gzip
import gzip
import io
import os
import struct
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))

import importlib.util
import importlib.machinery

_loader = importlib.machinery.SourceFileLoader(
    "kk11_kernel_update",
    str(Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"),
)
_spec = importlib.util.spec_from_loader("kk11_kernel_update", _loader)
kk11 = importlib.util.module_from_spec(_spec)
_loader.exec_module(kk11)


def _fake_ko(vermagic: str) -> bytes:
    """Minimal fake .ko payload carrying the vermagic string."""
    return b"\x7fELF fake ko\nvermagic=" + vermagic.encode() + b" SMP preempt mod_unload aarch64\x00"


def _make_tar(path: Path, entries: dict[str, bytes]) -> Path:
    with gzip.open(path, "wb") as gz:
        with tarfile.open(fileobj=gz, mode="w") as tf:
            for name, data in entries.items():
                info = tarfile.TarInfo(name)
                info.size = len(data)
                info.mode = 0o644
                tf.addfile(info, io.BytesIO(data))
    return path


class TestGpuModuleVerification(unittest.TestCase):
    """verify_gpu_modules gates a kernel install on staged GPU modules."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-kernel-update-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()
        self.tar_path = self.root / "modules.tar.gz"

    def test_passes_with_matching_gpu_modules(self):
        krel = "7.3.8-gaaaa1111bbbb"
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko":
                _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
        })
        krels = kk11.verify_gpu_modules(str(self.tar_path))
        self.assertEqual(krels, [krel])

    def test_fails_when_pvrsrvkm_missing(self):
        """Exactly the #98 regression: no pvrsrvkm_mt6855.ko staged."""
        krel = "7.3.8-gcccc3333dddd"
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko":
                _fake_ko(krel),
            f"lib/modules/{krel}/extra/wmt_drv.ko": _fake_ko(krel),
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("pvrsrvkm_mt6855.ko missing", str(ctx.exception))

    def test_fails_when_mfg_pwr_missing(self):
        krel = "7.3.8-geeee5555ffff"
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("mt6855-mfg-pwr.ko missing", str(ctx.exception))

    def test_fails_on_vermagic_mismatch(self):
        """Stale pvrsrvkm built for another kernel must be rejected."""
        krel = "7.3.8-g9999aaaa7777"
        stale = "7.3.8-gOLDkernel1234"
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko":
                _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(stale),
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("vermagic", str(ctx.exception))
        self.assertIn(stale, str(ctx.exception))

    def test_fails_when_no_modules_tree(self):
        """A tarball without lib/modules is not a modules tarball at all."""
        _make_tar(self.tar_path, {"etc/something": b"x\n"})
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("no kernel module tree", str(ctx.exception))

    def test_multi_krel_tarball_all_checked(self):
        """A/OTA tarballs carry one tree per kernel; each must be complete."""
        good = "7.3.8-g1111goodkernel"
        bad = "7.3.8-g2222badkernelx"
        _make_tar(self.tar_path, {
            f"lib/modules/{good}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko":
                _fake_ko(good),
            f"lib/modules/{good}/extra/pvrsrvkm_mt6855.ko": _fake_ko(good),
            f"lib/modules/{bad}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko":
                _fake_ko(bad),
            # pvrsrvkm for `bad` is missing entirely.
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn(bad, str(ctx.exception))
        self.assertIn("pvrsrvkm_mt6855.ko missing", str(ctx.exception))

    def test_required_modules_constant(self):
        self.assertEqual(
            kk11.REQUIRED_MODULES, ("mt6855-mfg-pwr.ko", "pvrsrvkm_mt6855.ko")
        )

    def test_fails_when_mfg_pwr_missing_mod_unload(self):
        """Regression #98 (22:25): mt6855-mfg-pwr.ko without mod_unload must fail."""
        krel = "7.3.8-g0e1256c31112"
        bad_ko = (
            b"\x7fELF fake ko\nvermagic="
            + krel.encode()
            + b" SMP preempt aarch64\x00"
        )
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": bad_ko,
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("mt6855-mfg-pwr.ko", str(ctx.exception))
        self.assertIn("mod_unload", str(ctx.exception))

    def test_fails_when_pvrsrvkm_missing_mod_unload(self):
        """pvrsrvkm_mt6855.ko without mod_unload must fail (#98)."""
        krel = "7.3.8-g0e1256c31112"
        bad_ko = (
            b"\x7fELF fake ko\nvermagic="
            + krel.encode()
            + b" SMP preempt aarch64\x00"
        )
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": bad_ko,
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("pvrsrvkm_mt6855.ko", str(ctx.exception))
        self.assertIn("mod_unload", str(ctx.exception))

    def test_fails_when_other_module_missing_mod_unload(self):
        """A stale modem module in a tarball must also fail (#98)."""
        krel = "7.3.8-g0e1256c31112"
        bad_ko = (
            b"\x7fELF fake ko\nvermagic="
            + krel.encode()
            + b" SMP preempt aarch64\x00"
        )
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mtk-md1-boot.ko": bad_ko,
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("mtk-md1-boot.ko", str(ctx.exception))
        self.assertIn("mod_unload", str(ctx.exception))

    def test_vermagic_extraction_real_module(self):
        """The regex works on the freshly built real GPU module too."""
        ko = Path(__file__).resolve().parents[3] / "out" / "gpu-modules" / "pvrsrvkm_mt6855.ko"
        if not ko.is_file():
            self.skipTest("out/gpu-modules/pvrsrvkm_mt6855.ko not built")
        data = ko.read_bytes()
        vm = kk11.module_vermagic(data)
        self.assertTrue(vm.startswith("7.3.8-"), vm)
        self.assertIn("mod_unload", kk11.module_vermagic_full(data).split())

    def test_fails_when_vermagic_flags_inconsistent(self):
        """Mixed flags across modules for the same kernel release must fail (#98)."""
        krel = "7.3.8-g0e1256c31112"
        other = (
            b"\x7fELF fake ko\nvermagic="
            + krel.encode()
            + b" SMP mod_unload aarch64\x00"
        )
        _make_tar(self.tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mtk-at-bridge.ko": other,
        })
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_gpu_modules(str(self.tar_path))
        self.assertIn("inconsistent vermagic", str(ctx.exception))

    def _make_boot_v4(self, path: Path, kernel_payload: bytes) -> Path:
        hdr = kk11.BOOT_V4.pack(
            kk11.BOOT_MAGIC,
            len(kernel_payload),
            0,
            0,
            0,
            0,
            0,
            0,
            0,
            4,
            b"",
            0,
        )
        hdr = hdr.ljust(4096, b"\x00")
        path.write_bytes(hdr + kernel_payload)
        return path

    def test_extract_boot_kernel_release_gzip_and_raw(self):
        banner = b"junk Linux version 7.3.8-g5a940a57a (omnipha@mt6855) #1 SMP\x00"
        boot_gz = self._make_boot_v4(self.root / "boot-gz.img", gzip.compress(banner))
        self.assertEqual(kk11.extract_boot_kernel_release(str(boot_gz)), "7.3.8-g5a940a57a")
        boot_raw = self._make_boot_v4(self.root / "boot-raw.img", banner)
        self.assertEqual(kk11.extract_boot_kernel_release(str(boot_raw)), "7.3.8-g5a940a57a")

    def test_extract_boot_kernel_release_missing_banner_fails(self):
        boot = self._make_boot_v4(self.root / "boot-bad.img", gzip.compress(b"no banner"))
        with self.assertRaises(ValueError) as ctx:
            kk11.extract_boot_kernel_release(str(boot))
        self.assertIn("Linux version", str(ctx.exception))

    def test_verify_boot_matches_modules(self):
        kk11.verify_boot_matches_modules("7.3.8-g5a940a57a", ["7.3.8-g5a940a57a"])
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_boot_matches_modules("7.3.8-g4906f547ef70", ["7.3.8-g5a940a57a"])
        self.assertIn("does not match", str(ctx.exception))


class TestReadbackAndReleaseGate(unittest.TestCase):
    """Issue #111: readback verification, kernel-release identity, and loud failure."""

    def setUp(self):
        self.tmpdir = tempfile.TemporaryDirectory(prefix="kk11-readback-test-")
        self.addCleanup(self.tmpdir.cleanup)
        self.root = Path(self.tmpdir.name).resolve()

    def _make_full_boot(self, path: Path, krel: str, total_size: int = 16384) -> Path:
        payload = gzip.compress(
            f"Linux version {krel} (omnipha@mt6855) #1 SMP PREEMPT\x00".encode()
        )
        hdr = kk11.BOOT_V4.pack(
            kk11.BOOT_MAGIC,
            len(payload),
            64,
            0,
            0,
            0,
            0,
            0,
            0,
            4,
            b"panic=10\x00",
            0,
        ).ljust(kk11.PAGE_SIZE, b"\x00")
        body = hdr + payload
        self.assertLessEqual(len(body), total_size)
        path.write_bytes(body.ljust(total_size, b"\x00"))
        return path

    def test_resolve_expected_release_explicit_and_sibling(self):
        boot = self.root / "boot.img"
        boot.write_bytes(b"x")
        self.assertEqual(kk11.resolve_expected_release(str(boot), None), ("", ""))
        self.assertEqual(
            kk11.resolve_expected_release(str(boot), "7.3.8-00071-g9d5b2db374d1\n"),
            ("7.3.8-00071-g9d5b2db374d1", "--expected-release"),
        )
        rel_file = self.root / "kernel-release"
        rel_file.write_text("7.3.8-00071-g9d5b2db374d1\n", encoding="utf-8")
        self.assertEqual(
            kk11.resolve_expected_release(str(boot), None),
            ("7.3.8-00071-g9d5b2db374d1", str(rel_file)),
        )
        rel_file.write_text("   \n", encoding="utf-8")
        with self.assertRaises(ValueError):
            kk11.resolve_expected_release(str(boot), None)
        self.assertEqual(
            kk11.resolve_expected_release("http://example.invalid/boot.img", None),
            ("", ""),
        )

    def test_flash_and_verify_roundtrip_and_failures(self):
        krel = "7.3.8-00071-g9d5b2db374d1"
        src = self._make_full_boot(self.root / "src.img", krel)
        dst = self.root / "dst.img"
        dst.write_bytes(b"\xff" * src.stat().st_size)
        sha = kk11.sha256_file(str(src))

        got_sha, got_krel, mode = kk11.flash_and_verify(
            str(src), str(dst), sha, expected_krel=krel
        )
        self.assertEqual(got_sha, sha)
        self.assertEqual(got_krel, krel)
        self.assertEqual(mode, "buffered")

        # Expected release mismatch must fail even when bytes & SHA match.
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_readback(str(src), str(dst), sha, "7.3.8-g76551e4c9508")
        self.assertIn("kernel release mismatch", str(ctx.exception))
        self.assertIn("7.3.8-00071-g9d5b2db374d1", str(ctx.exception))
        self.assertIn("7.3.8-g76551e4c9508", str(ctx.exception))

        # Expected SHA mismatch must fail.
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_readback(str(src), str(dst), "0" * 64, krel)
        self.assertIn("SHA-256 mismatch", str(ctx.exception))

        # Single-byte flip in destination must report exact offset.
        data = bytearray(dst.read_bytes())
        data[5000] ^= 0x01
        dst.write_bytes(bytes(data))
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_readback(str(src), str(dst), sha, krel)
        self.assertIn("offset 5000", str(ctx.exception))

        # Truncated readback must fail loudly.
        dst.write_bytes(src.read_bytes()[:-100])
        with self.assertRaises(RuntimeError) as ctx:
            kk11.verify_readback(str(src), str(dst), sha, krel)
        self.assertIn("short readback", str(ctx.exception))

    def test_backup_and_verify_copies_exact_bytes(self):
        src = self._make_full_boot(self.root / "part.img", "7.3.8-00056-g845a69a53e29")
        bak = self.root / "boot_a.prev.img"
        kk11.backup_and_verify(str(src), str(bak), src.stat().st_size)
        self.assertEqual(src.read_bytes(), bak.read_bytes())

    def test_cli_fails_loudly_on_kernel_release_mismatch(self):
        import subprocess

        krel_img = "7.3.8-00056-g845a69a53e29"
        krel_want = "7.3.8-00071-g9d5b2db374d1"
        boot = self.root / "boot.img"
        payload = gzip.compress(f"Linux version {krel_img} #1 SMP\x00".encode())
        ramdisk = b"R" * 16
        hdr = kk11.BOOT_V4.pack(
            kk11.BOOT_MAGIC,
            len(payload),
            len(ramdisk),
            0,
            0,
            0,
            0,
            0,
            0,
            4,
            b"panic=10 root=PARTLABEL=linux rootfstype=ext4 rw rootwait\x00",
            0,
        ).ljust(kk11.PAGE_SIZE, b"\x00")
        vbmeta_off = 16384
        footer = struct.pack("!4s2LQQQ28x", kk11.AVB_FOOTER_MAGIC, 1, 0, vbmeta_off, vbmeta_off, 64)
        img = bytearray(kk11.BOOT_PARTITION_SIZE)
        img[: len(hdr)] = hdr
        img[kk11.PAGE_SIZE : kk11.PAGE_SIZE + len(payload)] = payload
        img[vbmeta_off : vbmeta_off + 4] = kk11.AVB_META_MAGIC
        img[-64:] = footer
        boot.write_bytes(bytes(img))
        (self.root / "kernel-release").write_text(krel_want + "\n", encoding="utf-8")

        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"
        proc = subprocess.run(
            [sys.executable, str(script), "--boot", str(boot), "--dry-run"],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("DO NOT REPORT SUCCESS", proc.stderr)
        self.assertIn(krel_img, proc.stderr)
        self.assertIn(krel_want, proc.stderr)

    def test_cli_fails_loudly_on_missing_mod_unload(self):
        import subprocess

        krel = "7.3.8-00071-g9d5b2db374d1"
        boot = self.root / "boot.img"
        payload = gzip.compress(f"Linux version {krel} #1 SMP\x00".encode())
        hdr = kk11.BOOT_V4.pack(
            kk11.BOOT_MAGIC,
            len(payload),
            16,
            0,
            0,
            0,
            0,
            0,
            0,
            4,
            b"panic=10 root=PARTLABEL=linux rootfstype=ext4 rw rootwait\x00",
            0,
        ).ljust(kk11.PAGE_SIZE, b"\x00")
        vbmeta_off = 16384
        footer = struct.pack("!4s2LQQQ28x", kk11.AVB_FOOTER_MAGIC, 1, 0, vbmeta_off, vbmeta_off, 64)
        img = bytearray(kk11.BOOT_PARTITION_SIZE)
        img[: len(hdr)] = hdr
        img[kk11.PAGE_SIZE : kk11.PAGE_SIZE + len(payload)] = payload
        img[vbmeta_off : vbmeta_off + 4] = kk11.AVB_META_MAGIC
        img[-64:] = footer
        boot.write_bytes(bytes(img))
        (self.root / "kernel-release").write_text(krel + "\n", encoding="utf-8")

        bad_ko = b"\x7fELF fake ko\nvermagic=" + krel.encode() + b" SMP preempt aarch64\x00"
        tar_path = self.root / "modules.tar.gz"
        _make_tar(tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": bad_ko,
        })

        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--boot",
                str(boot),
                "--modules",
                str(tar_path),
                "--dry-run",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("DO NOT REPORT SUCCESS", proc.stderr)
        self.assertIn("mod_unload", proc.stderr)

    def _make_avb_boot(
        self,
        path: Path,
        krel: str,
        cmdline: bytes = b"panic=10 root=PARTLABEL=linux rootfstype=ext4 rw rootwait\x00",
        raw_payload: bytes | None = None,
    ) -> Path:
        if raw_payload is None:
            payload = gzip.compress(f"Linux version {krel} #1 SMP\x00".encode())
        else:
            payload = raw_payload
        hdr = kk11.BOOT_V4.pack(
            kk11.BOOT_MAGIC,
            len(payload),
            16,
            0,
            0,
            0,
            0,
            0,
            0,
            4,
            cmdline,
            0,
        ).ljust(kk11.PAGE_SIZE, b"\x00")
        vbmeta_off = 16384
        footer = struct.pack("!4s2LQQQ28x", kk11.AVB_FOOTER_MAGIC, 1, 0, vbmeta_off, vbmeta_off, 64)
        img = bytearray(kk11.BOOT_PARTITION_SIZE)
        img[: len(hdr)] = hdr
        img[kk11.PAGE_SIZE : kk11.PAGE_SIZE + len(payload)] = payload
        img[vbmeta_off : vbmeta_off + 4] = kk11.AVB_META_MAGIC
        img[-64:] = footer
        path.write_bytes(bytes(img))
        return path

    def _make_mod_dir(self, modules_root: Path, krel: str, entries: dict[str, bytes]) -> Path:
        base = modules_root / krel
        base.mkdir(parents=True, exist_ok=True)
        for rel, data in entries.items():
            p = base / rel
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(data)
        return base

    def test_verify_only_passes_and_prints_all_vermagics(self):
        """#112: --verify-only compares decompressed boot.img, expected, and 100% of .ko."""
        import subprocess

        krel = "7.3.8-g49413585c8ec"
        boot = self._make_avb_boot(self.root / "boot.img", krel)
        tar_path = self.root / "modules.tar.gz"
        _make_tar(tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
            f"lib/modules/{krel}/kernel/drivers/net/wwan/wwan.ko": _fake_ko(krel),
        })

        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--modules",
                str(tar_path),
                "--expected-release",
                krel,
                "--print-vermagics",
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("VERIFY-ONLY OK", proc.stdout)
        self.assertIn("Verified 3/3 staged .ko modules", proc.stdout)
        self.assertIn("mt6855-mfg-pwr.ko", proc.stdout)
        self.assertIn("pvrsrvkm_mt6855.ko", proc.stdout)
        self.assertIn("wwan.ko", proc.stdout)

    def test_verify_only_rejects_00074_style_release_vs_vermagic_mismatch(self):
        """Exact #112 reproduction: boot.img 7.3.8-g49413585c8ec vs .ko 7.3.8-00074-g49413585c8ec."""
        import subprocess

        boot_krel = "7.3.8-g49413585c8ec"
        mod_krel = "7.3.8-00074-g49413585c8ec"
        boot = self._make_avb_boot(self.root / "boot.img", boot_krel)
        tar_path = self.root / "modules.tar.gz"
        _make_tar(tar_path, {
            f"lib/modules/{mod_krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(mod_krel),
            f"lib/modules/{mod_krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(mod_krel),
        })

        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--modules",
                str(tar_path),
                "--expected-release",
                boot_krel,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("DO NOT REPORT SUCCESS", proc.stderr)
        self.assertIn(boot_krel, proc.stderr)
        self.assertIn(mod_krel, proc.stderr)

    def test_verify_only_rejects_single_mismatched_or_corrupt_ko(self):
        """One stale or unreadable .ko in modules.tar.gz must fail the pre-flash gate."""
        import subprocess

        krel = "7.3.8-g49413585c8ec"
        boot = self._make_avb_boot(self.root / "boot.img", krel)
        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"

        for label, bad_data, expect in (
            ("mismatch", _fake_ko("7.3.8-00074-g49413585c8ec"), "7.3.8-00074-g49413585c8ec"),
            ("corrupt", b"\x7fELF no vermagic here", "empty/unreadable vermagic"),
            ("no_mod_unload", b"\x7fELF\nvermagic=" + krel.encode() + b" SMP preempt aarch64\x00", "mod_unload"),
        ):
            tar_path = self.root / f"modules-{label}.tar.gz"
            _make_tar(tar_path, {
                f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
                f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
                f"lib/modules/{krel}/kernel/drivers/net/wwan/wwan.ko": bad_data,
            })
            proc = subprocess.run(
                [
                    sys.executable,
                    str(script),
                    "--verify-only",
                    "--boot",
                    str(boot),
                    "--modules",
                    str(tar_path),
                    "--expected-release",
                    krel,
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0, label)
            self.assertIn("wwan.ko", proc.stderr, label)
            self.assertIn(expect, proc.stderr, label)

    def test_verify_only_rejects_multi_krel_tarball_with_extra_release(self):
        """A tarball carrying a second release directory != boot.img must fail."""
        import subprocess

        krel = "7.3.8-g49413585c8ec"
        extra = "7.3.8-00074-g49413585c8ec"
        boot = self._make_avb_boot(self.root / "boot.img", krel)
        tar_path = self.root / "modules-multi.tar.gz"
        _make_tar(tar_path, {
            f"lib/modules/{krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            f"lib/modules/{krel}/extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
            f"lib/modules/{extra}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(extra),
            f"lib/modules/{extra}/extra/pvrsrvkm_mt6855.ko": _fake_ko(extra),
        })
        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--modules",
                str(tar_path),
                "--expected-release",
                krel,
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("unexpected release", proc.stderr)
        self.assertIn(extra, proc.stderr)

    def test_verify_only_checks_installed_modules_root_when_no_tarball(self):
        """Without --modules, the gate must check <modules-root>/<krel>/*.ko."""
        import subprocess

        krel = "7.3.8-g49413585c8ec"
        boot = self._make_avb_boot(self.root / "boot.img", krel)
        mods_root = self.root / "lib-modules"
        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"

        # Missing directory must fail.
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--expected-release",
                krel,
                "--modules-root",
                str(mods_root),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("staged module directory missing", proc.stderr)

        # Matching directory must pass.
        self._make_mod_dir(mods_root, krel, {
            "kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            "extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
        })
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--expected-release",
                krel,
                "--modules-root",
                str(mods_root),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("Verified 2/2 staged .ko modules", proc.stdout)

        # Stale .ko copied into <modules-root>/<krel> must fail loudly.
        (mods_root / krel / "kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko").write_bytes(
            _fake_ko("7.3.8-00074-g49413585c8ec")
        )
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(boot),
                "--expected-release",
                krel,
                "--modules-root",
                str(mods_root),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("7.3.8-00074-g49413585c8ec", proc.stderr)

    def test_verify_only_rejects_corrupt_gzip_and_missing_or_ram_root(self):
        """Corrupt gzip payload, missing root=, and root=/dev/ram* must fail loudly even without --require-root."""
        import subprocess

        krel = "7.3.8-g49413585c8ec"
        mods_root = self.root / "lib-modules"
        self._make_mod_dir(mods_root, krel, {
            "kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko": _fake_ko(krel),
            "extra/pvrsrvkm_mt6855.ko": _fake_ko(krel),
        })
        script = Path(__file__).resolve().parent.parent / "kingkong-11-kernel-update"

        bad_gz = self._make_avb_boot(
            self.root / "bad-gz.img", krel, raw_payload=b"\x1f\x8b\x08\x00corrupt"
        )
        proc = subprocess.run(
            [
                sys.executable,
                str(script),
                "--verify-only",
                "--boot",
                str(bad_gz),
                "--expected-release",
                krel,
                "--modules-root",
                str(mods_root),
            ],
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("DO NOT REPORT SUCCESS", proc.stderr)

        for label, cmdline, expect in (
            ("no_root", b"panic=10\x00", "missing required root="),
            ("myroot_only", b"panic=10 myroot=PARTLABEL=linux\x00", "missing required root="),
            ("empty_root", b"panic=10 root=\x00", "empty root="),
            ("dev_ram", b"panic=10 root=/dev/ram\x00", "forbidden root=/dev/ram"),
            ("dev_ram0", b"panic=10 root=/dev/ram0\x00", "forbidden root=/dev/ram0"),
            (
                "dev_ram_and_linux",
                b"panic=10 root=/dev/ram root=PARTLABEL=linux\x00",
                "forbidden root=/dev/ram",
            ),
            ("unsupported_label", b"panic=10 root=LABEL=linux\x00", "unsupported root="),
            ("no_panic", b"root=PARTLABEL=linux\x00", "missing panic="),
        ):
            bad_img = self._make_avb_boot(
                self.root / f"{label}.img", krel, cmdline=cmdline
            )
            proc = subprocess.run(
                [
                    sys.executable,
                    str(script),
                    "--verify-only",
                    "--boot",
                    str(bad_img),
                    "--expected-release",
                    krel,
                    "--modules-root",
                    str(mods_root),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(proc.returncode, 0, label)
            self.assertIn("DO NOT REPORT SUCCESS", proc.stderr, label)
            self.assertIn(expect, proc.stderr, label)

        # Valid real rootfs specs must pass.
        for label, cmdline in (
            ("partlabel", b"panic=10 root=PARTLABEL=linux rootfstype=ext4 rw rootwait\x00"),
            ("partuuid", b"panic=10 root=PARTUUID=12345678-1234-1234-1234-123456789abc rw rootwait\x00"),
            ("dev_sdc66", b"panic=10 root=/dev/sdc66 rw rootwait\x00"),
        ):
            ok_img = self._make_avb_boot(self.root / f"ok-{label}.img", krel, cmdline=cmdline)
            proc = subprocess.run(
                [
                    sys.executable,
                    str(script),
                    "--verify-only",
                    "--boot",
                    str(ok_img),
                    "--expected-release",
                    krel,
                    "--modules-root",
                    str(mods_root),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 0, f"{label}: {proc.stderr}")
            self.assertIn("VERIFY-ONLY OK", proc.stdout, label)


if __name__ == "__main__":
    unittest.main(verbosity=2)
