# Cubot KingKong 11 · Hardware RNG (`#39`, `#83`)

> **Status (`#83`, 2026-12-17):** Legacy `arm,sec-rng` SMC interface **confirmed and verified live** via module smoke test on `7.3.8-gbaaaa3604772`: `mtk-sec-rng` binds `/hwrng` (`smc` FID `0x8200026a`, quality `900`), `rng_current=mtk-sec-rng`, and 1 MiB read from `/dev/hwrng` succeeds at `50.75 KiB/s` with non-zero, non-repeating output (`65536/65536` unique 16-byte blocks). Across-reboot binding in `omnipha_mt6855_defconfig` remains pending the next planned kernel image (`#83` stays open).
>
> **Earlier (`#39`, 2026-12-14):** MT6855 TF-A does **not** expose Arm DEN 0098 SMCCC TRNG (`smccc_trng` unbound).

## Stock Configuration (`vendor_boot_a` FDT)

Verified in both the archived stock `vendor_boot_a.bin` FDT and live `/sys/firmware/devicetree/base/hwrng`:

```dts
hwrng {
	compatible = "arm,sec-rng";
	methods = "smc";
	method-fid = /bits/ 16 <0x26a>; /* raw FDT bytes [02 6a], big-endian u16 = 0x026a */
	quality = /bits/ 16 <900>;    /* raw FDT bytes [03 84], big-endian u16 = 900 */
};
```

Note that FDT byte dump `[02 6a]` is big-endian `0x026a` (`618`), not `0x6a02`.

## Downstream `arm,sec-rng` SMC Convention (`#83`)

Verified against downstream MediaTek `drivers/char/hw_random/sec-rng.c` implementations (Motorola `kernel-mtk` including `mt6855.dts`, Nothing `mt6886`, TCL `mt9653`, and `android_kernel_ikko_mindone`):

- **SMCCC FID construction:**
  ```c
  ARM_SMCCC_CALL_VAL(ARM_SMCCC_FAST_CALL, ARM_SMCCC_SMC_32,
                     ARM_SMCCC_OWNER_SIP, func_num)
  ```
  For `method-fid = 0x026a`, the 32-bit fast SiP SMCCC FID is **`0x8200026a`**.
- **Call arguments:** `x0 = fid`, `x1 = 0x74726e67` (`MTK_SEC_RNG_MAGIC`, ASCII `"trng"`), `x2..x7 = 0`, invoked via `arm_smccc_smc()` (or `arm_smccc_hvc()` when `methods = "hvc"`).
- **Returned buffer semantics (`struct arm_smccc_res`):**
  - Unlike DEN 0098 `ARM_SMCCC_TRNG_RND` or `MTK_SIP_KERNEL_GET_RND` (`0x550`) where `a0` is a status code, **all four registers `res.a0..res.a3` return 32-bit random words** (`4 x u32 = 16` bytes per SMC call, packed little-endian into the output buffer).
  - All-zero `res.a0 == res.a1 == res.a2 == res.a3 == 0` indicates no entropy available.
  - `(s32)res.a0 == SMCCC_RET_NOT_SUPPORTED` (`-1`) with `res.a1..res.a3 == 0` indicates an unimplemented SiP FID.

## Mainline Mechanism (`arm_smccc_trng`, Unsupported on MT6855 TF-A)

Mainline `drivers/char/hw_random/arm_smccc_trng.c` implements **Arm DEN 0098** (`ARM_SMCCC_TRNG_VERSION = 0x84000050`), probed automatically by `smccc_probe_trng()` without DT. On MT6855 TF-A it returns `SMCCC_RET_NOT_SUPPORTED` (`-1`), so no `smccc_trng` platform device is registered.

## Driver & Board DT Implementation (`#83`)

- **Driver:** [`drivers/char/hw_random/mtk-sec-rng.c`](../../drivers/char/hw_random/mtk-sec-rng.c) (`CONFIG_HW_RANDOM_MTK_SEC`, `depends on HAVE_ARM_SMCCC && OF`, compile-guarded and disabled by default in `omnipha_mt6855_defconfig` with no reboot required).
  - Parses `"methods"` (`"smc"` / `"hvc"`), 16-bit `"method-fid"`, and optional 16-bit `"quality"` (clamped to `1024`, default `900`).
  - Performs one bounded SMC probe read during `.probe()` before calling `devm_hwrng_register()`, failing cleanly with `-ENODEV` if firmware returns `SMCCC_RET_NOT_SUPPORTED`, and uses `memzero_explicit()` on temporary stack buffers.
- **Board DT reference:** [`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`](../../arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts) adds the matching `/hwrng` node for mainline-DTB builds (live stock-FDT boots already inherit `/hwrng` from `vendor_boot_a`).
- **Smoke test tool & unit tests:** [`tests/hwrng_smoke.py`](tests/hwrng_smoke.py) and [`tests/test_hwrng_smoke.py`](tests/test_hwrng_smoke.py).

## Module-Load Smoke Test Procedure

To test on a running kernel (`out/` matching `uname -r`) without rebooting:

```sh
# 1. Build standalone module against the running kernel's out/ tree
mkdir -p /tmp/mtk-sec-rng-mod
ln -sf "$PWD/drivers/char/hw_random/mtk-sec-rng.c" /tmp/mtk-sec-rng-mod/mtk-sec-rng.c
printf 'obj-m := mtk-sec-rng.o\n' > /tmp/mtk-sec-rng-mod/Makefile
make -C out M=/tmp/mtk-sec-rng-mod ARCH=arm64 LLVM=1 W=1 modules

# 2. Load, verify 1 MiB read diagnostics, and verify unload/reload
sudo /sbin/insmod /tmp/mtk-sec-rng-mod/mtk-sec-rng.ko
sudo python3 Documentation/kingkong-11/tests/hwrng_smoke.py --bytes 1048576
sudo /sbin/rmmod mtk_sec_rng
sudo /sbin/insmod /tmp/mtk-sec-rng-mod/mtk-sec-rng.ko
```

Note: use raw `os.open()`/`os.read()` or unbuffered reads (`buffering=0`) for small diagnostic reads on `/dev/hwrng`; Python 3.14's default `BufferedReader` (`128 KiB` buffer) issues ~`2.5 s` of readahead per `open()`.

## Live Module Verification (`2026-12-17`, `7.3.8-gbaaaa3604772`, `#83`)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gbaaaa3604772` (no reboot, `mtk-sec-rng.ko` compiled with `LLVM=1 W=1`, 0 compiler warnings, `checkpatch.pl` 0 errors / 0 warnings):

- **DTB compile check:** `make O=out ARCH=arm64 LLVM=1 mediatek/mt6855-cubot-kingkong-11.dtb` succeeded (`method-fid = [02 6a]`, `quality = [03 84]`).
- **Unit tests (`test_hwrng_smoke.py`):** `4/4` passed (`0.024 s`).
- **Module probe & sysfs:**
  - `dmesg`: `mtk-sec-rng hwrng: registered legacy sec-rng (smc FID 0x8200026a, quality 900)` (`probe ... returned 0 after 613 usecs`).
  - `/sys/devices/virtual/misc/hw_random/rng_available`: `mtk-sec-rng none`
  - `/sys/devices/virtual/misc/hw_random/rng_current`: `mtk-sec-rng`
  - `/sys/devices/virtual/misc/hw_random/rng_quality`: `900`
- **Read path & 1 MiB diagnostic (`hwrng_smoke.py`):**
  - Distinct 64-byte reads, unaligned short reads (`1`, `7`, `17`, `31` bytes), and `O_NONBLOCK` 32-byte read all succeeded with non-zero output.
  - 1 MiB (`1,048,576` B) read: `elapsed=20.176 s`, `rate=50.75 KiB/s` (`~1.2 ms` per 64 B), `sha256_prefix=441b70a7514bc28d`, `unique16=65536/65536`, `unique32=262136/262144`, `byte_range=[3930, 4296]`, `ones_ratio=0.49982`, `shannon_entropy=7.99981 bits/byte`, `chi2_df255=276.84`.
- **Unload/reload lifecycle:** `rmmod mtk_sec_rng` cleared `rng_available`/`rng_current` back to `none`; subsequent `insmod` re-bound cleanly (`probe ... returned 0 after 562 usecs`, re-verified 16 KiB read at `50.72 KiB/s`).

## Next Step (`#83`)

- Enable `CONFIG_HW_RANDOM_MTK_SEC=y` in `arch/arm64/configs/omnipha_mt6855_defconfig` on the next planned kernel image build and verify `rng_current=mtk-sec-rng` + `/dev/hwrng` 1 MiB read cleanly across reboot before closing `#83`.
