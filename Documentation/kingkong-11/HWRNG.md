# Cubot KingKong 11 · Hardware RNG (`#39`)

> **Status:** Measured live on `7.3.8-gff47de154272` (`#39` **CLOSED** as firmware-blocked, 2026-12-14): MT6855 TF-A does **not** expose Arm DEN 0098 SMCCC TRNG (`smccc_trng` unbound, `rng_available=none`, `/dev/hwrng` read `-ENODEV`), and legacy MTK `arm,sec-rng` stays out-of-tree.

## Stock Configuration (`vendor_boot_a` FDT)

Verified from the archived stock `vendor_boot_a.bin` FDT (`/hwrng`):

```dts
hwrng {
	compatible = "arm,sec-rng";
	methods = "smc";
	method-fid = [02 6a];
	quality = [03 84]; /* 900 */
};
```

- Stock Android calls into MediaTek's TF-A / secure world using a vendor-specific legacy SMC RNG interface (`arm,sec-rng`, raw `method-fid = [02 6a]`, reported quality `900`), not an MMIO TRNG block.
- Mainline Linux has **no** driver for `arm,sec-rng` or MediaTek's legacy SMC RNG FID.

## Mainline Mechanism (`arm_smccc_trng`)

Mainline `drivers/char/hw_random/arm_smccc_trng.c` implements the **Arm DEN 0098 SMCCC TRNG** specification (`ARM_SMCCC_TRNG_VERSION` = `0x84000050`, `ARM_SMCCC_TRNG_FEATURES` = `0x84000051`, `ARM_SMCCC_TRNG_RND64` = `0xc4000053`):

- `arm_smccc_trng` does **not** use a Device Tree node (`of_match_table` is not present).
- Instead, `arm_smccc_version_init()` in `drivers/firmware/smccc/smccc.c` calls `smccc_probe_trng()` automatically during early arm64 boot, invoking `ARM_SMCCC_TRNG_VERSION`.
- If firmware answers with DEN 0098 version `>= 1.0`, `smccc_devices_init()` registers the `"smccc_trng"` platform device, `arm_smccc_trng` binds automatically, and `/dev/hwrng` exposes `smccc_trng`.
- If firmware returns `SMCCC_RET_NOT_SUPPORTED` (`-1`), `smccc_trng_available` stays `false` and no platform device is registered — enabling `CONFIG_HW_RANDOM=y` and `CONFIG_HW_RANDOM_ARM_SMCCC_TRNG=y` is completely harmless without any DT node.

## Repo-Side Prep (`#39`)

- Enabled `CONFIG_HW_RANDOM=y` and `CONFIG_HW_RANDOM_ARM_SMCCC_TRNG=y` in `arch/arm64/configs/omnipha_mt6855_defconfig` (previously unset in defconfig, falling back to `=m` modules that never auto-bound at boot).
- Intentionally did **not** add an `/hwrng` DT node: `arm_smccc_trng` probes via SMCCC directly without DT, and stock `arm,sec-rng` has no mainline consumer.

## Live SMCCC Probe (`2026-12-14`, `7.3.8-gff47de154272`, `#39` CLOSED — Blocked on Firmware)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gff47de154272` (uptime `>1000 s`):

- `/proc/config.gz`: `CONFIG_HW_RANDOM=y`, `CONFIG_HW_RANDOM_ARM_SMCCC_TRNG=y`, `CONFIG_HW_RANDOM_MTK=y`.
- `smccc_trng_driver_init` and `smccc_devices_init` ran (`rc=0`, `/sys/bus/platform/drivers/smccc_trng` registered), but **no `smccc_trng` platform device was created** → MT6855 TF-A firmware does not implement Arm DEN 0098 `SMCCC_TRNG_VERSION` (similarly `SMCCC: SOC_ID: ARCH_SOC_ID not implemented`).
- Stock DT nodes `/hwrng` (`compatible = "arm,sec-rng"`, `methods = "smc"`, `method-fid = [02 6a]`, `quality = 900`) and `/soc/trng@1020f000` (`compatible = "mediatek,trng"`, TZ-protected) are both UNBOUND.
- `/dev/hwrng` (`10, 183`) exists with `/sys/devices/virtual/misc/hw_random/rng_available = none` and `rng_current = none`.
- Read & entropy probe: `/proc/sys/kernel/random/entropy_avail = 256` before, `dd if=/dev/hwrng bs=32 count=1` returned `No such device` (`-ENODEV`, `rc=1`), `entropy_avail = 256` after.
- **Verdict:** Marked `🔴 blocked` on TF-A firmware in `STATUS.md`; legacy MTK `arm,sec-rng` SMC stays out-of-tree; `#39` closed.
