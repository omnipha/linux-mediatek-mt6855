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


if __name__ == "__main__":
    unittest.main(verbosity=2)
