# Cubot KingKong 11 (`kingkong-11`) · GPU Bring-Up Status (#17)

- **Hardware:** MediaTek MT6855 (Dimensity 7025) — **IMG BXM-8-256** (Volcanic architecture, **BVNC `35.3.408.101`**, `0x0023000301980065`)
- **MMIO / IRQ (stock DTB `rgx@13000000`):** `0x13000000` (`0x100000`), GIC SPI 269 (`IRQ_TYPE_LEVEL_HIGH`), default `480 MHz`
- **Measured on:** Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g464777ed4dd6` (`boot_a`), 2026-12-13
- **Current state:** 🔴 Blocked on MFG power-on (Route C1) + firmware/DDK ABI mismatch (Routes B1/B2). Display session (`deck`/`keel`/`rudder`) remains unaffected on CPU software rendering (`WLR_RENDERER=pixman`).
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
| Live Debian rootfs `/lib/firmware/powervr/` | KK11 `/dev/sdc66` | Not staged yet | — | Extract on-device read-only when ready (see below) |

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

## 2. Route B1 — Mainline `drivers/gpu/drm/imagination` (`powervr.ko`) Build Plan & Blockers

### Dry-Compile Result (2026-12-13)

- **Compile status: ✅ NOT blocked.** Dry-building `CONFIG_DRM_POWERVR=m` on vanilla `v7.3.8` (`ARCH=arm64 LLVM=1`, selecting `DRM_EXEC=m`, `DRM_GPUVM=m`, `DRM_GEM_SHMEM_HELPER=m`, `DRM_SCHED=m`) compiled every object file cleanly and linked `powervr.o` in `21 s` with **0 errors**.

### Ordered Blockers (First Named Blocker First)

| Order | Stage | Exact Blocker | Concrete Evidence / Fix |
|---|---|---|---|
| **1 (FIRST)** | **Probe / MMIO read** | **MFG1/MFG2 powered OFF & bus-protected** | Live `/dev/mem`: `MFG1_PWR_CON (0x1c001ebc) = 0x00001112`, `MFG2_PWR_CON (0x1c001ec0) = 0x00001112`, `EMISYS0_STA (0x10001c6c) = 0xff8c1038`. `pvr_gpuid_decode_reg()` reading `0x13000020` will AXI-fault/SError until Route C1 powers MFG up. |
| **2** | **BVNC whitelist** | `35.3.408.101` not in `pvr_gpu_support_level()` (`pvr_device.c:530`) | Whitelist only accepts `33.15.11.3`, `36.52.104.182`, `36.53.104.796`; returns `-ENODEV` unless `powervr.exp_hw_support=1` or patched. |
| **3 (HARD)** | **Firmware validation (`pvr_fw_validate()`)** | **Closed-source DDK v1 trailer & FWIF ABI mismatch** | `pvr_fw.c:105` immediately fails on KK11's `rgx.fw` with `Unsupported fw info version 1` (`-EINVAL`): expects `info_version == 3`, `header_len == 48` (actual `32`), `PVR_FW_FLAGS_OPEN_SOURCE` set (actual `0`), and embedded `pvr_fw_device_info_header` (absent in v1). Even bypassing header checks, DDK `1.15` FWIF structs and Volcanic registers are incompatible with mainline Rogue `pvr_rogue_cr_defs.h` / OSDDK v1 FWIF. |

### Route B1 Concrete Steps

1. Complete Route C1 first so `0x13000020` (`ROGUE_CR_CORE_ID__PBVNC`) safely reads `0x0023000301980065` (`35.3.408.101`) without SError.
2. Enable `CONFIG_DRM_POWERVR=m` in `omnipha_mt6855_defconfig` and add a minimal `gpu@13000000` render-only node in `mt6855-cubot-kingkong-11.dts` (after owner flash approval).
3. Load `powervr exp_hw_support=1` with KK11's `rgx.fw` staged as `powervr/rogue_35.3.408.101_v1.fw` to capture live `dmesg` confirming hardware BVNC readback + exact `pvr_fw_validate()` failure line.
4. Full Route B1 rendering remains externally gated on Imagination publishing `powervr/rogue_35.3.408.101_v1.fw` + upstream Volcanic kernel support.

---

## 3. Route B2 — Vendor DDK KM Port (`pvrsrvkm`) Build Plan & Blockers

### FIRST Named Blocker: DDK Version / Firmware Mismatch

KK11's own `rgx.fw` (`5c956dc4…`) and `gpueb_a` (`5bc5a9f0…`) are **DDK `1.15@6133110` (`m1.15RTM26133109`)**, whereas the public 6.12/6.18 mirrors in beryl's `GPU_ORBITAL_FEASIBILITY.md` §1.8 are **DDK `25.1` (`m25.1RTM6715691`)**. Vendor `pvrsrvkm` enforces strict DDK version matching (`RGXDevInitCompatCheck` → `PVRSRV_ERROR_DDK_VERSION_MISMATCH`).

| Sub-Route | Kernel Source | Firmware Compatibility | Port Delta | Primary Blockers |
|---|---|---|---|---|
| **B2a (DDK 25.1 `m25.1RTM6715691`)** | Public `6.18` mirror (`alps-vendor_mediatek_kernel_modules` `x6871-android17-6.18`, `mt6855/mtk_mfgsys.c`) | **Mismatch with KK11 `rgx.fw` (`1.15`)**; requires a DDK 25.1 `rgx.fw` (e.g. beryl `184e4c15…`, not in local clone) | Smallest (`6.18 → 7.3.8`) + Mesa `winsys/pvrsrvkm` MR `!45578` matches DDK 25.1 | **1.** No DDK 25.1 `rgx.fw` on KK11 or local clone; **2.** Replace MTK `gpufreq`/`ged`/`gpueb` glue with Route C1 stubs; **3.** Port `6.18 → 7.3.8` DRM/VM/fence APIs |
| **B2b (DDK 1.15 `m1.15RTM26133109`)** | Stock MT6855 Android 12/15 GKI `5.10` GPL KM source (must locate public mirror) | **Exact match** with KK11's own `rgx.fw` (`5c956dc4…`) and `gpueb_a` (`5bc5a9f0…`) | Large (`5.10 → 7.3.8`, ~16 kernel releases of DRM/DMA-buf/MM API churn) | **1.** Locate clean GPL `m1.15RTM26133109` source; **2.** Large `5.10 → 7.3.8` port; **3.** Route C1 stubs; **4.** Mesa `winsys/pvrsrvkm` ABI compatibility with DDK 1.15 |

### Route B2 Concrete Steps

1. **Shared Milestone 0 (Route C1):** Implement MT6855 `MFG1`/`MFG2` SCPSYS + `MFG_PLL` + `mfg_top_config` + `MFG_RPC`/HWAPM/SMC `0xc2000530` power-on so `0x13000020` safely reads `0x0023000301980065` on-device (no SError, `deck`/`keel` untouched).
2. Decide B2a vs B2b (B2a if a matching DDK 25.1 `rgx.fw` is legally sourced from an owner-held MT6855 OTA; B2b if staying strictly on KK11's `m1.15RTM26133109` `rgx.fw`).
3. Build out-of-tree `pvrsrvkm.ko` against `v7.3.8` with minimal MTK platform glue (`mtk_mfgsys.c` calling Route C1 power-on instead of `ged`/`gpufreq`/`gpueb`), target `/dev/dri/renderD128`.
4. **Route B3 (Userspace smoke test):** Only after `/dev/dri/renderD128` initializes cleanly — test with Mesa `pvr` (`winsys/pvrsrvkm` + `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1`).

---

## 4. Route C1 — Platform Prerequisites Summary

Full register-level sequence is documented in [GPU_MT6855_POWER.md](GPU_MT6855_POWER.md):

1. Live `/dev/mem` proved `MFG1` (`0x1c001ebc`) and `MFG2` (`0x1c001ec0`) are `0x00001112` (**OFF**) and `INFRACFG_AO` `EMISYS0_MFG1` (`0x10001c6c`) is bus-protected (`0xff8c1038`).
2. `mt6855-scpsys-ufs.c` currently exposes only `CONN(1)`, `UFS0(2)`, `DISP(12)` as always-on no-ops; `MFG1(16)` and `MFG2(17)` need real MTCMOS + bus-protect toggling (register tables already verified in beryl's `0012-pmdomain-mediatek-scpsys-mt6855.patch`).
3. Complete 8-step power-on sequence recovered verbatim from KK11's `mtk_gpufreq_mt6855.ko` & `gpueb.ko`:
   `AOC (0x1c0016ac)` → `VGPU buck (mt6363_vbuck5)` → `MTCMOS MFG1 (0x1c001ebc + INFRACFG_AO MD0/EMISYS0)` → `MFG_RPC (0x13f91034 bits 5,4) + MFG_PLL (0x13fa0000)` → `HWAPM (0x13fbfc10..c34, 0x13fbfc00)` → `HW DCM (0x13fbf010/020/0b0)` → `AXI QoS (0x13fbf8a0/8b0/700..724)` → `SMC 0xc2000530 (arg0=1)`.
4. `gpu_fdvfs@00112800` is disabled (`fdvfs-policy-support = <0>`) and `gpu-power-throttling` is purely a software frequency-ceiling listener — neither blocks initial power-on.
5. **No `boot_a` flash performed in this turn** (awaiting owner approval before the first Route C1 / `CONFIG_DRM_POWERVR=m` flash cycle).
