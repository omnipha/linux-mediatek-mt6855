# Cubot KingKong 11 (`kingkong-11`) · GPU Bring-Up Status (#17)

- **Hardware:** MediaTek MT6855 (Dimensity 7025) — **IMG BXM-8-256** (Volcanic architecture, **BVNC `35.3.408.101`**, `0x0023000301980065`)
- **MMIO / IRQ (stock DTB `rgx@13000000`):** `0x13000000` (`0x100000`), GIC SPI 269 (`IRQ_TYPE_LEVEL_HIGH`), default `480 MHz`
- **Measured on:** Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gb43e534ab6aa` (commit `b43e534ab`, `boot_a`), 2026-12-13
- **Current state:** 🟡 **KERNEL DRIVER + META FIRMWARE + `/dev/dri/renderD128` + KCCB + GICv3 IRQs LIVE ON SILICON (`HWR Event Count: 0`)**! Route C1 (`mt6855-mfg-pwr`) + Route B2 (`pvrsrvkm_mt6855.ko`, exact `m1.15RTM26133109` / `1.15@6133110` built via [`scripts/build-mt6855-gpu.sh`](../../scripts/build-mt6855-gpu.sh)) boot KK11's own `rgx.fw` + `rgx.sh` cleanly on cold boot (`Driver Status: OK`, `Firmware Status: OK`, `HWR=0`, userspace `DRM_IOCTL_PVR_SRVKM_CMD` KCCB round-trip verified). Remaining open gap for 3D/Vulkan rendering: **userspace driver** (Mesa `26.2.8` `pvr` Vulkan ICD currently only lists Rogue GPUs, not Volcanic `35.3.408.101`). Display session (`deck`/`keel`/`rudder`) and Wi-Fi verified healthy (`NRestarts=0`, `grim` pre/post-GPU `22K`).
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
| Live Debian rootfs `/lib/firmware/powervr/` | KK11 `/dev/sdc66` | `rgx.fw` (`118,784` B), `rgx.sh` (`707,444` B), symlinks `/vendor/firmware/rgx.{fw,sh}` & `/lib/firmware/rgx.{fw,sh}` | `5c956dc4…` / `93e4d222…` | Staged read-only out-of-git on device; booted live by `pvrsrvkm_mt6855.ko` |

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

## 3. Route B2 — Vendor DDK KM Port (`pvrsrvkm_mt6855.ko`, `1.15@6133110`) — LIVE ON SILICON

### Reproducible Out-of-Tree Builder

[`scripts/build-mt6855-gpu.sh`](../../scripts/build-mt6855-gpu.sh) (committed in `b43e534ab`, zero proprietary blobs in git) sparse-clones the Dual MIT/GPLv2 `m1.15RTM26133109` (`1.15@6133110`) kernel module sources matching KK11's own `rgx.fw`, applies minimal Linux `7.3.8` API adaptations, and produces a stripped `1.8 MiB` `pvrsrvkm_mt6855.ko`:

- **Exact DDK match (`RGX_FW_HEAP_SHIFT=26`, 64 MiB):** Testing `m1.15ED6070602` first showed a META MMU Page Directory fault at `0xE1C3FF0000` (`0xE1C0000000 + 64 MiB - 64 KiB`) because `m1.15ED6070602` capped `RGX_FW_HEAP_SHIFT` at `25` (32 MiB), whereas KK11's `1.15@6133110` `rgx.fw` expects 64 MiB (`SHIFT=26`). Switching to exact `m1.15RTM26133109` booted META firmware cleanly on the first attempt.
- **Linux `7.3.8` port adaptations (applied cleanly by `scripts/build-mt6855-gpu.sh`):**
  - `sysconfig.c`: `platform_get_irq(gpsPVRCfgDev, 0)` (replaces removed `IORESOURCE_IRQ` OF resource lookup).
  - `pvr_drm.c`: `.fop_flags = FOP_UNSIGNED_OFFSET` (required by Linux `6.12+` `drm_open_helper`), `.driver_features = DRIVER_RENDER` (render-only, prevents `keel`/`seatd` from mistaking `card1` for a modeset display).
  - `pvr_platform_drv.c`: `void pvr_remove(...)` + `MODULE_IMPORT_NS("DMA_BUF")`.
  - `osfunc.c` / `pmr_os.c`: `vm_flags_set`/`vm_flags_clear`, `timer_container_of`, `timer_delete_sync`, `linux/pfn_t.h` stub.
  - `physmem_osmem_linux.c`: dynamic `shrinker_alloc`/`shrinker_register`/`shrinker_free`.
  - `pvr_fence.c` / `pvr_sw_fence.c` / `pvr_sync_file.c` / `pvr_counting_timeline.c`: `dma_fence_enable_signaling`, drop removed `fence_value_str`/`timeline_value_str`.
  - `pvr_debug.c`: `#include <linux/pid.h>` for `task_tgid_nr`.

### Clean Cold-Boot Measurement (`7.3.8-gb43e534ab6aa`, `b43e534ab`, 2026-12-13)

After cold boot on `boot_a` (`deck.service` `active (running)`, `NRestarts=0`, `grim` pre-GPU `22K`, Wi-Fi `wlan0 UP`):

```text
# modprobe mt6855-mfg-pwr
mt6855-mfg-pwr: step1 AOC before: sema=0x00000000 f30=0x00011711
mt6855-mfg-pwr: step1 AOC after:  sema=0x00000000 f30=0x00011111
mt6855-mfg-pwr: step0 MT6363 BUCK0_EN=0xdf VBUCK5_VOSEL=0x60 (600.00 mV) -> BUCK0_EN after=0xff
mt6855-mfg-pwr: MFG1 on=0xc000000d EMISYS0_STA=0xff801038 MD0_STA=0xffffffef MFG01_STA=0x000ffe0f
mt6855-mfg-pwr: step4 MFG_RPC SLP_PROT before set=0x000f000f sta=0xffffffff
mt6855-mfg-pwr: step4 MFG_RPC SLP_PROT after  set=0x00000000 sta=0xfffafffa
mt6855-mfg-pwr: step4 MFG_RPC+0x1034: 0x00000040 -> 0x00000070
mt6855-mfg-pwr: step5 MFGPLL: CON0=0xff03f47d CON1=0x02134ec5 PWR=0x80000001 (480 MHz)
mt6855-mfg-pwr: step6 HWAPM armed (0xc00=0x8004001b)
mt6855-mfg-pwr: step8 SMC 0xc2000530(1) -> a0=0x0 a1=0x0
mt6855-mfg-pwr: step9 RGX CORE_ID=0x08470000 PBVNC=0x0023000301980065 (35.3.408.101)

# insmod /usr/local/lib/modules/7.3.8-gb43e534ab6aa/pvrsrvkm_mt6855.ko
PVR_K: irq = 184, reg_res = 0x13000000, size = 0x100000
PVR_K: Read BVNC 35.3.408.101 from HW device registers
PVR_K: RGX Device registered with BVNC 35.3.408.101
[drm] Initialized pvr 1.15.6133110 for 13000000.rgx on minor 1
PVR_K: AXI fabric coherency (RGX_CR_SOC_AXI): 0xc
PVR_K: RGX Firmware image 'rgx.fw' loaded
PVR_K: Shader binary image 'rgx.sh' loaded
```

- **Device nodes:** `/dev/dri/renderD128` (`226, 128`, `root:render`), `/dev/dri/card1` (`226, 1`, render-only).
- **`/proc/pvr/version`:** `Driver Version: Rogue_DDK_Android rogueddk 1.15@6133110 (volcanic) (release)`, `GPU variant BVNC: 35.3.408.101 (HW)`, `Firmware Version: 1.15 @ 6133110 (release) build options: 0x80000010 mtk_android`.
- **`/proc/pvr/status`:** `Driver Status: OK`, `Firmware Status: OK`, **`HWR Event Count: 0`**, `CRR/SLR/WGP/TRP/FWF/APM Event Count: 0` (`Server Errors: 2` is only the two fallback filename probes `rgx.fw.35.3.408.101` / `rgx.fw.35.3p.408.101` prior to loading `rgx.fw`).
- **`/proc/interrupts`:** GICv3 hwirq 301 (SPI 269, Linux IRQ 184) active (`pvrsrvkm`, count `2` after FW boot -> `4` after userspace KCCB kick).

---

## 4. Route B3 — Userspace Smoke Tests & Remaining 3D/Vulkan Gap

### Live `/dev/dri/renderD128` Bridge + META FW KCCB Verification (`7.3.8-gb43e534ab6aa`)

Verified end-to-end from userspace (`python3` `ioctl` client on `/dev/dri/renderD128`):

| Call | Result | Notes |
|---|---|---|
| `DRM_IOCTL_VERSION` | `1.15.6133110` (`name=pvr`, `desc=Imagination Technologies PVR DRM`) | Render node open & DRM core intact |
| `PVRSRV_BRIDGE_SRVCORE_CONNECT` | `eError=0`, `BVNC=35.3.408.101`, `caps=0x400`, `karch=64-bit` | Full DDK `1.15@6133110` ABI handshake |
| `PVRSRV_BRIDGE_SRVCORE_GETDEVCLOCKSPEED` | `eError=0`, `core_clk=480000000 Hz` (`480.0 MHz`) | Matches `MFGPLL` lock |
| `PVRSRV_BRIDGE_SRVCORE_GETDEVICESTATUS` | `eError=0`, `status=1` (`PVRSRV_DEVICE_STATUS_OK`) | Active healthy GPU |
| `PVRSRV_BRIDGE_RGXFWDBG_RGXCURRENTTIME` | `e0=0`, `e1=0`, `dt=100102462 ns` (`100.10 ms` over `100 ms` sleep) | Live monotonic RGX timer |
| `PVRSRV_BRIDGE_RGXFWDBG_RGXFWDEBUGSETFWLOG` | `eError=0`, IRQ 184 `2 -> 4`, `/proc/pvr/firmware_trace`: `T0-MAIN> Host Sync Partition marker: 1` | Real KCCB command submitted to & executed by META FW with hardware IRQ completion, `HWR Event Count: 0` |

### Mesa `26.2.8` Vulkan ICD Probe (`mesa-vulkan-drivers_26.2.8-2_arm64.deb`)

- Tested in `/tmp` (not installed): `libvulkan_powervr_mesa.so` includes the `pvrsrvkm` winsys backend, **but** its hardcoded BVNC device table only supports Rogue GPUs (`AXE-1-16M`, `BXE-2-32`, `BXE-4-32`, `BXM-4-64`, `GX6110`/`GX6250`/`GX6650`), not Volcanic `35.3.408.101`.
- Against live `/dev/dri/renderD128`: `vkCreateInstance = 0`, `vkEnumeratePhysicalDevices = -3 (VK_ERROR_INITIALIZATION_FAILED), count = 0`.

### Remaining Open Path to 3D / Vulkan Rendering

With the kernel driver, MFG power/clock/AXI fabric, META firmware, KCCB, and GICv3 IRQs 100% live and verified with zero HWR faults, the sole remaining gap for userspace 3D/Vulkan rendering is the **userspace driver**:

1. **Upstream Mesa `pvr` (open-source long-term path):** Add Volcanic `35.3.408.101` device info + DDK `1.15` `pvrsrvkm` winsys compatibility (or upgrade to DDK `25.1` if a DDK `25.1` `rgx.fw` for `35.3.408.101` becomes available to match Mesa MR `!45578`).
2. **Stock Android DDK `1.15@6133110` userspace libs (short-term GLES/Vulkan test path):** Bridge KK11's own `vendor_a` `libGLESv2_powervr_mtk.so` / `vulkan.mt6855.so` (matching `1.15@6133110` ABI) via `libhybris`/bionic shim.

---

## 5. Route C1 & Regression Verification Summary

Full register-level power/clock/AXI sequence and live readbacks are documented in [GPU_MT6855_POWER.md](GPU_MT6855_POWER.md):

1. ✅ **Complete cold-boot MFG power-on (`7.3.8-gb43e534ab6aa`, `drivers/soc/mediatek/mt6855-mfg-pwr.c`):** `SLEEP+0xf30` AOC ISO/LATCH clear via `SPM_SEMA_M4` (`0x00011711 -> 0x00011111`) -> `MT6363 VBUCK5` enable (`0xdf -> 0xff`) -> `MFG1`/`MFG2` + `INFRACFG_AO` `MD0`/`EMISYS0` unprotect -> **`MFG_RPC_SLP_PROT_EN_CLR` (`0x13f91044`: `0x000f000f -> 0x00000000`, `sta: 0xffffffff -> 0xfffafffa`, unblocking GPU AXI master to DRAM)** -> `MFG_RPC_AO_CLK_CFG` (`0x40 -> 0x70`) -> **`MFGPLL` lock (`480 MHz`, `PWR=0x80000001`)** + `BG3D` CG -> `HWAPM` + `HW DCM` + `AXI QoS` -> `SMC 0xc2000530(1) -> a0=0` -> live **`RGX CORE_ID=0x08470000 PBVNC=0x0023000301980065 (35.3.408.101)`** in `1.46 ms`, zero SError.
2. ✅ **Display & connectivity regression verified intact after cold boot and after GPU/KCCB execution:** `deck.service` `active (running)`, `NRestarts=0`, `grim` pre-GPU `22K` and post-GPU `22K`, Wi-Fi `wlan0 UP`.
