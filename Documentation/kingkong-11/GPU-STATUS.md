# Cubot KingKong 11 (`kingkong-11`) · GPU Bring-Up Status (#17)

- **Hardware:** MediaTek MT6855 (Dimensity 7025) — **IMG BXM-8-256** (Volcanic architecture, **BVNC `35.3.408.101`**, `0x0023000301980065`)
- **MMIO / IRQ (stock DTB `rgx@13000000`):** `0x13000000` (`0x100000`), GIC SPI 269 (`IRQ_TYPE_LEVEL_HIGH`), default `480 MHz`
- **Measured on:** Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-ge3f6dd581a68` (`boot_a`), 2026-12-13
- **Current state:** 🟡 **Route C1 LIVE ON SILICON (`MT6363 VBUCK5` + `MFG1`/`MFG2` + `SMC 0xc2000530` + live `0x13000020` BVNC `35.3.408.101` readback, 0 SErrors)**; Route B1 live-probed to exact `pvr_fw_validate()` ABI mismatch (`Unsupported fw info version 1`); next active step is **Route B2 (`pvrsrvkm` KM port to `7.3.8`)**. Display session (`deck`/`keel`/`rudder`) verified healthy (`NRestarts=0`, `grim` OK) after flash and after GPU power-on.
- **Power/clock reference:** [GPU_MT6855_POWER.md](GPU_MT6855_POWER.md)

---

## 1. Route A — Firmware & Stock Module SHA-256 Inventory

Per `AGENTS.md` and [STATUS.md](STATUS.md), proprietary vendor firmware binaries stay **out of git** and are extracted read-only from the device's own UFS partitions (same policy as touch `chipone_firmware.bin` and Wi-Fi NVRAM/firmware).

| Artifact | Source / Location | Size | SHA-256 | Findings |
|---|---|---|---|---|
| `rgx.fw` | KK11 UFS `/dev/sdc63` (`super` LP v10.2 → `vendor_a` ext4 @ sector `10364928`) `/firmware/rgx.fw` | `118,784` B (`0x1d000`) | `5c956dc4b7150db10ed42a6e1533d09b43b3394031d3208acd5486710f2e605c` | **META** `.ldr` (`0055aa01`), BVNC **`35.3.408.101`**, DDK **`1.15@6133110`** (`m1.15RTM26133109`), closed-source trailer `info_version=1`, `header_len=32`, `flags=0` |
| `rgx.sh` | KK11 UFS `/dev/sdc63` (`vendor_a`) `/firmware/rgx.sh` | `707,444` B | `93e4d222ba2ee084bdd4aa584998b0d1169310049b78863e058ce042e51dfb7a` | DDK `1.15` shader binary companion |
| `gpueb_a` | KK11 UFS `/dev/sdc27` (`gpueb_a`, host backup `gpueb_a.bin`) | `1,048,576` B | `5bc5a9f08a1336a541120872631bc15ccf6aefa5546435862fa87529c54babb9` | `tinysys-gpueb-RV33_A` (FreeRTOS v10.1.0), embeds `mt6855/gpufreq/v2/gpufreq_mt6855.c` + `securegpu/m1.15RTM26133109/secgpu_ipi.c` |
| `pvrsrvkm_mt6855.ko` | KK11 UFS `/dev/sdc63` (`vendor_dlkm_a` ext4 @ sector `12357632`) | `2,609,024` B | `7d997b905c1e91040d2125dbeca03c66ca0a1f0c71fce53f1191f67680a934d6` | `Rogue_DDK_Android rogueddk 1.15@6133110` (`m1.15RTM26133109`, Volcanic `rgxmmuinit.c`) |
| `mtk_gpufreq_mt6855.ko` | KK11 UFS `/dev/sdc63` (`vendor_dlkm_a`) | `153,168` B | `7229a9a2b2153eca1b461843d8a79110de1aff22d8e8f1438abaa997d088b1c3` | Source of verified 8-step MT6855 MFG power-on sequence |
| `gpueb.ko` | KK11 UFS `/dev/sdc63` (`vendor_dlkm_a`) | `113,048` B | `7b11a12dd92fa49931f56938bae334e8da9bcb4687b8608425fa98d21bcd58ea` | Exports `gpu_set_rgx_bus_secure()` (`SMC 0xc2000530`, arg0=`1`) |
| Beryl `rgx.fw` (DDK 25.1 ref) | `~/github_repos/beryl-mainline-linux` | **Not present in local clone** (`0` `rgx*` binaries) | `184e4c15…` (cited in beryl `GPU_ORBITAL_FEASIBILITY.md` §1.8) | Different DDK (`m25.1RTM6715691`) vs KK11 stock Android 15 GKI `5.10.218` (`m1.15RTM26133109`) |
| `powervr/rogue_35.3.408.101_v1.fw` | `gitlab.freedesktop.org/imagination/linux-firmware` | **Does not exist / unpublished** | — | No `35.*` or Volcanic OSDDK v3 firmware published upstream |
| Live Debian rootfs `/lib/firmware/powervr/` | KK11 `/dev/sdc66` | `rgx.fw` (`118,784` B), `rgx.sh` (`707,444` B), symlink `rogue_35.3.408.101_v1.fw -> rgx.fw` | `5c956dc4…` / `93e4d222…` | Staged read-only out-of-git on device and loaded live by `powervr.ko` |

### Key Hardware Discovery from KK11 `rgx.fw`

Contrary to the assumption in beryl's `GPU_ORBITAL_FEASIBILITY.md` §1.5 (which assumed Volcanic `35.3.408.101` uses a RISC-V firmware processor), KK11's extracted `rgx.fw` proves **MT6855's BXM-8-256 (`35.3.408.101`) uses a META firmware processor**:

- **Offset `0x0000`:** `00 55 aa 01` (`META_LDR_MAGIC`, not ELF / not RISC-V), embedded build path `.../m1.15RTM26133109/.../metafirmware/rgxmetafirmware_t0.elf`, `RGX_META_IS_COREMEM_FUNC(rgxfw_hwr_reset_hardware_s8xt)`.
- **Trailer at `0x1c000` (`FILE_SIZE - 4096`):**
  - `info_version = 1` (mainline `pvr_fw_validate()` requires `PVR_FW_INFO_VERSION == 3`)
  - `header_len = 32` (mainline requires `sizeof(struct pvr_fw_info_header) == 48`)
  - `layout_entry_num = 4`, `layout_entry_size = 24`
  - `bvnc = 0x0023000301980065` → **`35.3.408.101`**
  - `flags = 0x00000000` (`PVR_FW_FLAGS_OPEN_SOURCE` clear; v1 header has no `flags`, no `fw_version`, and no embedded `pvr_fw_device_info_header`)
  - 4 layout entries (all META sections):
    - `[0] META_CODE (id=0, FW_CODE)`: `base=0x40000000`, `max=0x36000`, `alloc=0xabe0`
    - `[1] META_PRIVATE_DATA (id=1, FW_DATA)`: `base=0x38880000`, `max=0x15000`, `alloc=0x45a0`
    - `[2] META_COREMEM_CODE (id=2, FW_COREMEM_CODE)`: `base=0x80005680`, `max=0x12980`, `alloc=0x12980`
    - `[3] META_COREMEM_DATA (id=3, FW_COREMEM_DATA)`: `base=0x82002000`, `max=0x2000`, `alloc=0x2000`

### Reproducible Read-Only Extraction (On-Device)

```sh
L_VEND=$(losetup -r -f --show -o $((10364928*512)) --sizelimit $((1991856*512)) /dev/sdc63)
install -d /lib/firmware/powervr
debugfs -R 'cat /firmware/rgx.fw' "$L_VEND" > /lib/firmware/powervr/rgx.fw
debugfs -R 'cat /firmware/rgx.sh' "$L_VEND" > /lib/firmware/powervr/rgx.sh
losetup -d "$L_VEND"
sha256sum /lib/firmware/powervr/rgx.fw /lib/firmware/powervr/rgx.sh
```

### Route A3 — Upstream Firmware Request (Non-Blocking)

Filing a community firmware request at `https://gitlab.freedesktop.org/imagination/linux-firmware/-/issues` (precedent: BXM-4-64 `36.56.104.183`, issue `#12` → commit `0fb5cfd8`, 9-day turnaround) requires a GitLab account (owner action). Requested artifact: `powervr/rogue_35.3.408.101_v1.fw` (BXM-8-256, Volcanic, BVNC `35.3.408.101`, META FW processor, MediaTek MT6855 / Dimensity 7025).

---

## 2. Route B1 — Mainline `drivers/gpu/drm/imagination` (`powervr.ko`) Live Probe Result

### Live Hardware Measurement (`7.3.8-ge3f6dd581a68`, 2026-12-13)

- **Compile & boot:** ✅ `CONFIG_DRM_POWERVR=m` + `CONFIG_MTK_MT6855_MFG_PWR=m` built cleanly and booted on `boot_a` (`deck.service` `active`, `NRestarts=0`, `grim` screenshot OK, Wi-Fi live). `!pvr_exp_hw_support` guard on `mediatek,rgx` prevented any boot-time MMIO probe while MFG was off.
- **Route C1 live MFG power-on (`mt6855_mfg_pwr`):** ✅ Enabled `MT6363 VBUCK5` (`0x0241 = 0x20`, `BUCK0_EN: 0xdf → 0xff`, `600.00 mV`), powered on `MFG1` (`0xc000000d`) & `MFG2` (`0xc000000d`), cleared `EMISYS0_MFG1` bus protection (`0xff8c1038 → 0xff801038`), programmed `MFG_RPC`/`HWAPM`/`HW DCM`/`AXI QoS`, executed `SMC 0xc2000530(1) → a0=0`, and read live silicon registers in `272 µs` with zero SError:
  ```text
  mt6855-mfg-pwr: step9 RGX CORE_ID=0x08470000 PBVNC=0x0023000301980065 (35.3.408.101)
  ```
- **Route B1 live `powervr.ko` probe (`insmod powervr.ko exp_hw_support=1`):** ✅ Bound to `13000000.rgx`, read live BVNC `35.3.408.101` from hardware, requested and loaded `/lib/firmware/powervr/rogue_35.3.408.101_v1.fw` (KK11 `rgx.fw`), and hit the exact predicted firmware ABI blocker in `pvr_fw_validate()` (`drivers/gpu/drm/imagination/pvr_fw.c:105`):
  ```text
  powervr 13000000.rgx: [drm] Running on unsupported hardware; you may encounter bugs!
  powervr 13000000.rgx: [drm] loaded firmware powervr/rogue_35.3.408.101_v1.fw
  powervr 13000000.rgx: [drm] *ERROR* Unsupported fw info version 1
  powervr 13000000.rgx: probe with driver powervr failed with error -22
  ```
- **Conclusion for Route B1:** Probe, power, and live silicon BVNC readback are **solved**. Remaining hard blocker is purely external: Imagination publishing an OSDDK v3 firmware (`powervr/rogue_35.3.408.101_v1.fw`) + upstream Volcanic register/FWIF support in `drivers/gpu/drm/imagination`.

---

## 3. Route B2 — Vendor DDK KM Port (`pvrsrvkm`) Build Plan & Blockers

### Live GitHub Source Audit (2026-12-13)

- **B2a (`m25.1RTM6715691` on Linux `7.3`!):** `ramabondanp/alps-vendor_mediatek_kernel_modules` has a live **`x6871-android18-7.3`** branch (HEAD `57d846709`) containing `gpu/mt6855/m25.1RTM6715691`, `gpu/gpu_rgx/m25.1RTM6715691/services/system/volcanic/rgx_mtk/mt6855/mtk_mfgsys.c`, AND `gpu/gpu_rgx/m1.15ED6070602`!
- **B2b (`m1.15RTM26133109` matching KK11 `rgx.fw`):** 66 public GitHub repos contain exact `m1.15RTM26133109` (`xiaomi-mt6789-devs/kernel_mediatek-modules_gpu`, `nomnomshark41/android_kernel_lenovo_TB125FU-modules`, `techyminati/android_kernel_realme_mt6833`).

### FIRST Named Blocker: DDK Version / Firmware Mismatch

KK11's own `rgx.fw` (`5c956dc4…`) and `gpueb_a` (`5bc5a9f0…`) are **DDK `1.15@6133110` (`m1.15RTM26133109`)**, whereas `m25.1RTM6715691` is **DDK `25.1`**. Vendor `pvrsrvkm` enforces exact DDK version matching (`RGXDevInitCompatCheck` → `PVRSRV_ERROR_DDK_VERSION_MISMATCH`).

| Sub-Route | Kernel Source | Firmware Compatibility | Port Delta | Primary Blockers |
|---|---|---|---|---|
| **B2a (DDK 25.1 `m25.1RTM6715691`)** | `ramabondanp/alps-vendor_mediatek_kernel_modules` branch **`x6871-android18-7.3`** (`mt6855/mtk_mfgsys.c`) | **Mismatch with KK11 `rgx.fw` (`1.15`)**; requires a DDK 25.1 `rgx.fw` (e.g. beryl `184e4c15…`, not in local clone) | **Near-zero kernel delta (`7.3 → 7.3.8`)** + Mesa `winsys/pvrsrvkm` MR `!45578` matches DDK 25.1 | **1.** Source DDK 25.1 `rgx.fw`; **2.** Wire `mtk_mfgsys.c` power callbacks to our proven `mt6855-mfg-pwr` (stubbing `ged`/`gpufreq`/`gpueb`) |
| **B2b (DDK 1.15 `m1.15RTM26133109`)** | Public `m1.15RTM26133109` (66 GitHub repos) or `m1.15ED6070602` in `x6871-android18-7.3` | **Exact match** with KK11's own `rgx.fw` (`5c956dc4…`) and `gpueb_a` (`5bc5a9f0…`) | Medium-to-large (`5.10 → 7.3.8`, or `m1.15ED6070602` already on `7.3` branch — check `RGXDevInitCompatCheck` build version tolerance) | **1.** Port/build `pvrsrvkm.ko` on `7.3.8` using `mt6855-mfg-pwr` power callbacks; **2.** Target `/dev/dri/renderD128` + META FW boot; **3.** Mesa `winsys/pvrsrvkm` ABI check |

### Next Concrete Steps

1. **Immediate Route B2b test:** Inspect `m1.15ED6070602` in `x6871-android18-7.3` (already ported to Linux 7.3!) vs `m1.15RTM26133109` — notice `pvrsrvkm` only **warns** on build-number differences within the same `1.15` major.minor (`(WARN) RGXDevInitCompatCheck: Different driver DDK build version (%d) / Firmware DDK build version (%d)`), whereas it **fails** on major.minor mismatch! If `m1.15ED6070602` boots KK11's `1.15@6133110` `rgx.fw` directly on top of our proven `mt6855-mfg-pwr`, we reach `/dev/dri/renderD128` with **zero** foreign firmware!
2. **Route B3 (Userspace smoke test):** Once `/dev/dri/renderD128` + META FW boot is live, test Mesa `pvr` (`winsys/pvrsrvkm`).

---

## 4. Route C1 — Live Hardware Verification Summary

Full register-level sequence and live readbacks are documented in [GPU_MT6855_POWER.md](GPU_MT6855_POWER.md):

1. ✅ **Boot-time state confirmed:** `MT6363 VBUCK5 (0x0240) = 0xdf` (OFF, `600 mV` at `0x0251`), `MFG1 (0x1c001ebc) = 0x00001112`, `MFG2 (0x1c001ec0) = 0x00001112`, `EMISYS0_STA = 0xff8c1038`.
2. ✅ **Live power-on achieved (`7.3.8-ge3f6dd581a68`, `drivers/soc/mediatek/mt6855-mfg-pwr.c`):** `MT6363 VBUCK5` enabled (`0x0241 = 0x20`, `0xdf → 0xff`) → `AOC (0x1c0016ac)` → `MFG1 (0xc000000d)` + `MD0`/`EMISYS0` cleared (`0xff801038`) → `MFG2 (0xc000000d)` → `MFG_RPC (0x13f91034 = 0x70)` → `HWAPM (0x8004001b)` → `HW DCM` + `AXI QoS` → `SMC 0xc2000530(1) → a0=0` → live read **`RGX CORE_ID=0x08470000 PBVNC=0x0023000301980065 (35.3.408.101)`** in `272 µs`, zero SError.
3. ✅ **Display path verified intact after flash and after GPU power-on:** `deck.service` `active (running)`, `NRestarts=0`, `tty7`, `grim` captures succeeded (`21K` post-flash, `22K` post-GPU), Wi-Fi live.
