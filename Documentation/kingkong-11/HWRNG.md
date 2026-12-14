# Cubot KingKong 11 · Hardware RNG (`#39`)

> **Status:** Repo-side prep only (no device access during active 12 h soak). The firmware SMCCC probe on silicon is the real gate.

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

## Post-Soak Device Probe Gate (`#39`)

1. Cold-boot the new kernel and check whether MT6855 TF-A already answers DEN 0098:
   ```bash
   cat /sys/devices/virtual/misc/hw_random/rng_available
   cat /sys/devices/virtual/misc/hw_random/rng_current
   ls -la /dev/hwrng
   dmesg | grep -iE 'smccc|trng|hwrng|rng'
   ```
2. If `smccc_trng` is present: measure readback and randomness quality (`dd if=/dev/hwrng bs=1024 count=64 | rngtest -c 25` or equivalent) and update `STATUS.md` to ✅.
3. If `smccc_trng` is absent: run a read-only SMC feature probe (`ARM_SMCCC_VERSION`, `ARM_SMCCC_TRNG_VERSION`, `ARM_SMCCC_TRNG_FEATURES`) to record the exact firmware return codes. If MT6855 ATF only implements MediaTek's legacy `arm,sec-rng` SMC call (`0x026a`/`0x6a02`) and not DEN 0098, keep the vendor-specific SMC out of tree and mark the `STATUS.md` row 🔴 blocked on firmware.
