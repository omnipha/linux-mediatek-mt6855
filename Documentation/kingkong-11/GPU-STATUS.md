# Cubot KingKong 11 (`kingkong-11`) · GPU Bring-Up Status (#17)

- **Hardware:** MediaTek MT6855 (Dimensity 7025) — **IMG BXM-8-256** (Volcanic architecture, **BVNC `35.3.408.101`**, `0x0023000301980065`)
- **MMIO / IRQ (stock DTB `rgx@13000000`):** `0x13000000` (`0x100000`), GIC SPI 269 (`IRQ_TYPE_LEVEL_HIGH`), default `480 MHz`
- **Measured on:** Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gb43e534ab6aa` (commit `b43e534ab` + `pvrsrvkm_mt6855.ko` `VM_MAYWRITE` fix, `boot_a`), 2026-12-14
- **Current state:** 🟡 **HARDWARE 3D (EGL 1.5 / OpenGL ES 3.2) + ZERO-COPY `zwp_linux_dmabuf_v1` + GPU-COMPOSITED `keel` DESKTOP (`WLR_RENDERER=gles2`) + VULKAN 1.1.170 WAYLAND WSI + GPUEB DVFS (`390–950 MHz`) + FULL-RAIL ACTIVE PM (`VBUCK5`/`MFG1`/`MFG2` OFF AT IDLE) + `s2idle` SUSPEND/RESUME LIVE ON SILICON (`HWR=0`, `NRestarts=0`)**! Route C1 (`mt6855-mfg-pwr` w/ GPUEB RV33 mailbox IPI) + Route B2 (`pvrsrvkm_mt6855.ko`, `1.15@6133110` w/ GEM PRIME, `ondemand` DVFS, `enable_apm=1`, auto-loaded before `deck.service` via `kingkong11-gpu-init.service`) + Bionic-to-glibc shim & EGL/Vulkan Wayland WSI bridge ([`tools/mt6855-pvr-shim/`](../../tools/mt6855-pvr-shim/)) bind KK11's own stock DDK `1.15@6133110` userspace blobs (staged out-of-git in `/opt/pvr-ddk-1.15/`) to `/dev/dri/renderD128`. Live `keel` runs **`WLR_RENDERER=gles2`** on PowerVR BXM-8-256 with **`zwp_linux_dmabuf_v1` v5** ([desktop capture](images/gpu-keel-gles2-desktop-2026-12-14.png)): with GPUEB DVFS (`390–950 MHz`, `VGPU 575–756.25 mV` eFuse AVS, `VSRAM 750–800 mV`), `glmark2-es2-wayland` (`1080×2306`) scales cleanly from Score **112** (`terrain` **23 FPS**) @ `390 MHz` to Score **213** (`build` **276**, `phong` **277**, `bump` **256**, `terrain` **49 FPS**) @ **`950 MHz`** (+75% `terrain` vs `480 MHz`), and `vkcube --wsi wayland` reaches **59.6 FPS FIFO / 1,263.5 FPS IMMEDIATE**. Full-rail Active PM (`enable_apm=1, apm_latency_ms=100`) automatically disables `VBUCK5`/`MFG1`/`MFG2`/`MFGPLL` at idle (saving **~90–121 mW** vs always-on `APM=0`, matching complete GPU-off at `1,369.5 mW` vs `1,379.5 mW` on MT6375 ADC), and **`s2idle` suspend/resume passed 7/7 cycles** (including mid-render suspend during live `950 MHz` `glmark2 terrain`, `exit=0`, `HWR=0`, `NRestarts=0`). Verified across a 10-min continuous soak and clean cold boot. Remaining open gap: long-term open-source Mesa `pvr` Volcanic driver / upstream OSDDK v3 firmware (external).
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
  - `pvr_drm.c`: `.fop_flags = FOP_UNSIGNED_OFFSET` (required by Linux `6.12+` `drm_open_helper`), `.driver_features = DRIVER_RENDER | DRIVER_GEM` + `pvr_gem_prime_import_sg_table` (render-only with GEM PRIME import so `DRM_IOCTL_PRIME_FD_TO_HANDLE` succeeds on `/dev/dri/renderD128` for wlroots `wlr_linux_dmabuf_v1`, while keeping `card1` non-modeset).
  - `pvr_platform_drv.c`: `void pvr_remove(...)` + `MODULE_IMPORT_NS("DMA_BUF")`.
  - `osfunc.c` / `pmr_os.c`: `vm_flags_set`/`vm_flags_clear`, `timer_container_of`, `timer_delete_sync`, `linux/pfn_t.h` stub.
  - `physmem_osmem_linux.c`: dynamic `shrinker_alloc`/`shrinker_register`/`shrinker_free`.
  - `pvr_fence.c` / `pvr_sw_fence.c` / `pvr_sync_file.c` / `pvr_counting_timeline.c`: `dma_fence_enable_signaling`, drop removed `fence_value_str`/`timeline_value_str`.
  - `pvr_debug.c`: `#include <linux/pid.h>` for `task_tgid_nr`.
  - **`pvr_bridge_k.c` (`VM_MAYWRITE` fix for Linux `6.12+/7.x`):** Stock DDK `1.15` unconditionally cleared `VM_MAYWRITE` in `PVRSRV_MMap()`. On ARM64 Linux `7.3.8`, `PAGE_SHARED` starts with `PTE_RDONLY | PTE_WRITE` for dirty tracking; the first userspace write to any `rw-s` `/dev/dri/renderD128` PMR VMA triggers a write fault where `sanitize_fault_flags()` (`mm/memory.c:6878`) returns `VM_FAULT_SIGSEGV` if `VM_MAYWRITE` is clear. Restricting `vm_flags_clear(ps_vma, VM_MAYWRITE)` to read-only VMAs (`!(ps_vma->vm_flags & VM_WRITE)`) makes all userspace GPU PMR CPU mappings writable without fault.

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

## 4. Route B3 — Live Userspace 3D (EGL 1.5 / GLES 3.2) & Vulkan 1.1.170 via Stock DDK `1.15@6133110`

### 4.1 Stock DDK `1.15@6133110` Userspace Blobs (Out-of-Git Provenance & SHA-256)

Extracted read-only on-device from KK11's own UFS `/dev/sdc63` (`super` LP v10.2: `vendor_a` @ sector `10364928` and `system_a` @ sector `5515264`) into `/opt/pvr-ddk-1.15/` via [`tools/mt6855-extract-pvr-ddk.sh`](../../tools/mt6855-extract-pvr-ddk.sh) (issue #20). The script parses `super` LP v10.2 metadata strictly `O_RDONLY`, attaches read-only loop slices (`losetup -r`, never mounting `super` or any logical partition), extracts all 11 DDK blobs + `rgx.fw`/`rgx.sh` via `debugfs -R cat` into `tmpfs`, verifies all 13 SHA-256 checksums against the tables in §1 & §4.1, asserts `0` sectors written in `/sys/class/block/sdc63/stat`, and stages atomically into `/opt/pvr-ddk-1.15/` (preserving `shim/`) and `/lib/firmware/powervr/`. Supports `--check` for idempotent preflight verification (wired into `/usr/local/sbin/kingkong11-gpu-init` before `deck.service`). Per `AGENTS.md`, **no proprietary blobs are committed to git**.

| Artifact | Source Partition & Path | Size | SHA-256 | Role |
|---|---|---|---|---|
| `libEGL_mtk.so` | `vendor_a:/lib64/egl/mt6855/libEGL_mtk.so` | `12,216` B | `49a721ea298fbb5444c92473b05cd61f16081c4af1e4744dde749a3d8eb063ce` | EGL 1.5 entry-point dispatcher |
| `libGLESv1_CM_mtk.so` | `vendor_a:/lib64/egl/mt6855/libGLESv1_CM_mtk.so` | `770,544` B | `922a8e05de2c09c3c6b297eda8d21ff75371e08dfc5d06f6305bf1c4cc2f87cb` | OpenGL ES 1.1 CM driver |
| `libGLESv2_mtk.so` | `vendor_a:/lib64/egl/mt6855/libGLESv2_mtk.so` | `1,912,672` B | `35ecbb3055b125b9142664793132ba4a80c9861c150fb729fae570a3ad0bcacd` | OpenGL ES 3.2 driver |
| `vulkan.mtk.so` | `vendor_a:/lib64/hw/mt6855/vulkan.mtk.so` | `845,448` B | `245d2d96629784f8a82f1502feb37501c9911b9c6a41c84b75186e74c847b69e` | Android `hwvulkan` HAL (`vk0`, Vulkan 1.1.170) |
| `gralloc.rogue.so` | `vendor_a:/lib64/hw/mt6855/gralloc.rogue.so` | `157,880` B | `17151eec099ccc430f7b7fff420ac0807ec88521fa4c41e22fd36c0d8cf4f856` | IMG Gralloc1 module (`HMI`, pixel format table + `PVRSRVConnect`) |
| `libIMGegl.so` | `vendor_a:/lib64/mt6855/libIMGegl.so` | `385,936` B | `579f4d2a1c5c286094b84072bdc2ecc95486cea63f5438547163b06cd2dcc63b` | IMG EGL core implementation |
| `libsrv_um.so` | `vendor_a:/lib64/mt6855/libsrv_um.so` | `2,613,968` B | `24e0a554f291ad5f73f0e3dd076066ddc2ab052e80291f018b5dc42d0fc99a07` | PVR Services UM (`1.15@6133110` bridge client for `/dev/dri/renderD128` + `/dev/pvr_sync`) |
| `libusc.so` | `vendor_a:/lib64/mt6855/libusc.so` | `2,147,584` B | `da2407b359be2e3918c3b7ee3988f8d2d113d44b5d448150b4153eacdb492de7` | PowerVR Volcanic USC shader compiler backend |
| `libufwriter.so` | `vendor_a:/lib64/mt6855/libufwriter.so` | `14,180,848` B | `31dee70bbe269e9cdc1259bdb90ec9dea074617ed028d6dc366b579d1674c2f2` | GLSL / SPIR-V to UniFlex compiler frontend |
| `libmpvr.so` | `vendor_a:/lib64/mt6855/libmpvr.so` | `7,184` B | `867cfdffb0792bd0968eec98c8bf86dfd4eceea497a204fd58b7cb00c4e63902` | MTK PVR helper |
| `libc++.so` | `system_a:/system/lib64/libc++.so` | `1,083,168` B | `794eb8fafd7be35da3725e9ec0b15189c6f4f2544f5b78afd8a647dde5b69195` | LLVM `libc++` (`std::__1::`) runtime needed by `libufwriter.so` |

### 4.2 `DT_NEEDED` Mapping & Minimal Bionic-to-glibc Shim (`tools/mt6855-pvr-shim/`)

ELF inspection showed all 11 blobs use standard `DT_RELA` relocations (no `ANDROID_RELA`/`RELR` patching needed) and bind cleanly to glibc's `ld.so` via `dlopen(..., RTLD_DEEPBIND)` once Bionic symbol versions and ABI differences are bridged by [`tools/mt6855-pvr-shim/`](../../tools/mt6855-pvr-shim/):

| Bionic `DT_NEEDED` | Required `VERNEED` | Debian arm64 Mapping / Shim Implementation |
|---|---|---|
| `libc.so` | `LIBC`, `LIBC_N`, `LIBC_O`, `LIBC_P`, `LIBC_R` | `shim/libc.so`: 226 AArch64 `x16` tail-call trampolines to `libc.so.6`/`libm.so.6`/`libgcc_s.so.1`; custom ABI wrappers for `__errno`, 4-byte-aligned Bionic `pthread_mutex_t`/`pthread_cond_t`/`pthread_rwlock_t` (40B/48B/56B), 8-byte Bionic `sigset_t` (`sigaction`/`pthread_sigmask`), Bionic `sysconf()` (`_SC_PAGESIZE=39`→`30`, `_SC_NPROCESSORS_ONLN=97`→`84`), 176-byte AArch64 `setjmp`/`longjmp`, fortify `__*_chk`, `__system_property_get`, `stdout`/`stderr`/`stdin`/`environ` |
| `libm.so` | `LIBC` | `shim/libm.so`: 22 AArch64 tail-call trampolines to `libm.so.6` |
| `libdl.so` | `LIBC` | `shim/libdl.so`: redirects `/system/vendor/lib64/egl/*` and `/vendor/lib64/*` to `/opt/pvr-ddk-1.15/*`, adds `RTLD_DEEPBIND` |
| `libz.so` | *(unversioned)* | `shim/libz.so`: 3 trampolines to `libz.so.1` |
| `liblog.so` | `LIBLOG` | `shim/liblog.so`: `__android_log_print` |
| `libsync.so` | *(unversioned)* | Real Linux `poll()` + `SYNC_IOC_MERGE` + `SYNC_IOC_FILE_INFO` |
| `libdmabufheap.so` | *(unversioned)* | Real `/dev/dma_heap/system` `DMA_HEAP_IOCTL_ALLOC` |
| `libPVRMtkutils.so`, `libhardware.so` | *(unversioned)* | `mtk_gralloc_get_module()` / `hw_get_module("gralloc")` load `gralloc.rogue.so` `HMI` |
| `libged.so`, `libgpud.so`, `libgpu_aux.so`, `libgralloc_extra.so`, `libcutils.so`, `libnativewindow.so`, `libion*.so`, `libdrm.so` | `LIBNATIVEWINDOW` (nativewindow) | Minimal no-op/default stubs (MTK perf/debug/Android SurfaceFlinger hooks not needed for render-node EGL/GLES/Vulkan) |
| **Debian tool & Wayland WSI bridges** | — | `glibc-gl/libEGL.so.1` (Android + `EGL_KHR_platform_wayland` / `wl_egl_window` v3 / `wl_surface` WSI adapter), `glibc-gl/libGLESv2.so.2` (358 AArch64 `x16` GLES 2.0/3.2 trampolines to `libGLESv2_mtk.so`), `pvr-wayland-run` launcher, `libvulkan_pvr_ddk115.so` + `pvr_ddk115_icd.json` (Khronos ICD v5 wrapper over `vulkan.mtk.so` `HMI`/`vk0`) |

### 4.3 Live Hardware 3D & Vulkan Verification (`7.3.8-gb43e534ab6aa`, 2026-12-14)

1. **Unmodified Debian `eglinfo.aarch64-linux-gnu -B` (`mesa-utils-bin 9.0.0-2+b3`, `EXIT=0`):**
   ```text
   Android platform:
   EGL API version: 1.5
   EGL vendor string: Imagination Technologies
   EGL version string: 1.5 build 1.15@6133110
   EGL client APIs: OpenGL_ES
   OpenGL ES profile vendor: Imagination Technologies
   OpenGL ES profile renderer: PowerVR B-Series BXM-8-256
   OpenGL ES profile version: OpenGL ES 3.2 build 1.15@6133110
   OpenGL ES profile shading language version: OpenGL ES GLSL ES 3.20 build 1.15@6133110
   ```
2. **Unmodified Debian `vulkaninfo --summary` (`vulkan-tools 1.4.341.0`, Khronos Loader `1.4.363`, `EXIT=0`):**
   ```text
   Devices:
   ========
   GPU0:
   	apiVersion         = 1.1.170
   	driverVersion      = 1.473.1398
   	vendorID           = 0x1010
   	deviceID           = 0x35010101
   	deviceType         = PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU
   	deviceName         = PowerVR BXM-8-256
   	driverID           = DRIVER_ID_IMAGINATION_PROPRIETARY
   	driverName         = PowerVR B-Series Vulkan Driver
   	driverInfo         = 1.15@6133110
   	conformanceVersion = 1.2.6.0
   ```
3. **First REAL Hardware-Rendered 3D Frame + Benchmark (`pvr_3d_test`, 800×800 Pbuffer, GLSL ES vertex+fragment shaders compiled by `libufwriter.so` + `libusc.so`, `EXIT=0`):**
   - `glFinish()` complete, `glGetError=0x0`
   - Verified `glReadPixels()` samples across framebuffer:
     - `bg(10,10) = RGBA(20, 31, 61, 255)` (navy clear color)
     - `center = RGBA(131, 115, 108, 255)` (interpolated triangle interior)
     - `top(red) = RGBA(242, 46, 45, 255)`, `bot-left(green) = RGBA(48, 237, 72, 255)`, `bot-right(blue) = RGBA(48, 95, 236, 255)`
   - **Benchmark:** `240 frames (800×800, glFinish each) in 0.112 s = 2,143.1 FPS`
   - **Kernel/HW telemetry during & after 3D rendering:** `Driver Status: OK`, `Firmware Status: OK`, **`HWR Event Count: 0`**, `GPU Utilisation: 31%` (during burst) → `0%` (idle), GICv3 IRQ 184 (`pvrsrvkm`) incremented cleanly to `1,889`.
   - **Direct GPU framebuffer proof (800×800 PNG):** [`images/gpu-bxm8-256-gles32-triangle-2026-12-14.png`](images/gpu-bxm8-256-gles32-triangle-2026-12-14.png)
   - **Post-3D session regression check:** `deck.service` `active (running)`, `NRestarts=0`, `grim` screenshot `22K`, `wlan0 UP`.

### 4.4 Zero-Copy `zwp_linux_dmabuf_v1` + GPU-Composited `keel` (`WLR_RENDERER=gles2`) (`7.3.8-gb43e534ab6aa`, 2026-12-14)

[`tools/mt6855-pvr-shim/pvr_egl_bridge.c`](../../tools/mt6855-pvr-shim/pvr_egl_bridge.c) + [`pvr_gles2_bridge.c`](../../tools/mt6855-pvr-shim/pvr_gles2_bridge.c) + `pvrsrvkm_mt6855.ko` (DRM `DRIVER_GEM` + `pvr_gem_prime_import_sg_table`) enable **full hardware GPU composition in `keel` (`WLR_RENDERER=gles2`) and zero-copy `zwp_linux_dmabuf_v1` client presentation**:

- **Measured EGL / DMA-BUF capabilities on stock `libIMGegl.so` (`1.15@6133110`):**
  - `EGL_EXT_image_dma_buf_import` + `EGL_EXT_image_dma_buf_import_modifiers`: ✅ **Native.** `eglQueryDmaBufFormatsEXT` returns 16 formats (`AB30`, `AR24`, `AB24`, `XR24`, `XB24`, `RG16`, `NV12`, `NV21`, `YV12`, `YU12`, `YUYV`, `NV16`, `IMG2`, `YU24`, `IMG3`, `IMG4`) with `DRM_FORMAT_MOD_LINEAR` (`0x0`, `external_only=0` on all 6 RGB formats).
  - `EGL_MESA_image_dma_buf_export`: ❌ **Not implemented** by stock DDK `1.15` (`eglGetProcAddress("eglExportDMABUFImageMESA") = NULL`, `eglExportDMABUFImageQueryMESA = NULL`). Not needed because DMA-BUFs allocated directly from `/dev/dma_heap/system` or `mediatek-drm` (`card0`) import directly into PVR EGL via `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)` and attach cleanly as both FBO render targets (`glEGLImageTargetRenderbufferStorageOES`, `GL_FRAMEBUFFER_COMPLETE`) and textures (`glEGLImageTargetTexture2DOES` on `GL_TEXTURE_2D` and `GL_TEXTURE_EXTERNAL_OES`).
  - **Compositor (`keel` / wlroots) enablement:**
    1. `pvr_egl_bridge.c` implements `EGL_EXT_device_base`, `EGL_EXT_device_enumeration`, `EGL_EXT_device_query`, `EGL_EXT_platform_device` (`EGL_DRM_RENDER_NODE_FILE_EXT=/dev/dri/renderD128`, `EGL_DRM_DEVICE_FILE_EXT=/dev/dri/card1`) so wlroots `WLR_RENDERER=gles2` + `WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128` initializes `PowerVR B-Series BXM-8-256` directly.
    2. `pvr_gles2_bridge.c` appends `GL_EXT_unpack_subimage` to `glGetString(GL_EXTENSIONS)` (PowerVR DDK `1.15` exposes ES `3.2` even on ES `2.0` contexts and supports `GL_UNPACK_ROW_LENGTH`/`SKIP_ROWS`/`SKIP_PIXELS` natively with `GL_NO_ERROR`, omitting only the legacy ES 2.0 extension token wlroots checks).
    3. `pvrsrvkm_mt6855.ko` (`scripts/build-mt6855-gpu.sh`) adds `DRIVER_GEM` + `pvr_gem_prime_import_sg_table` so wlroots's `wlr_linux_dmabuf_v1` `drmPrimeFDToHandle(/dev/dri/renderD128, fd)` validation succeeds (`handle=1`, `GEM_CLOSE OK`).
    4. `deck.service` runs `WLR_RENDERER=gles2` + `WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128` (`After=kingkong11-gpu-init.service`, `kingkong11-gpu-init.service` `Before=deck.service`). Live `wayland-info` confirms **`zwp_linux_dmabuf_v1` v5** (`main device: 0xE280 /dev/dri/renderD128`, all 16 formats with `LINEAR`/`INVALID` modifiers).
  - **Zero-copy client transport (`pvr_egl_bridge.c`):** When the compositor advertises `zwp_linux_dmabuf_v1`, allocates triple-buffered linear `/dev/dma_heap/system` DMA-BUFs (`stride` 64B-aligned, `DRM_FORMAT_XBGR8888`/`ABGR8888`), imports each via `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)` into an FBO renderbuffer, creates a `wl_buffer` via `zwp_linux_buffer_params_v1.create_immed`, and performs a pure GPU-to-GPU Y-flipped `glBlitFramebuffer` from the client's Pbuffer into the DMA-BUF (zero CPU `glReadPixels`, zero `memcpy`, automatic fallback to `wl_shm` if `zwp_linux_dmabuf_v1` is unavailable).

- **Unmodified Debian `glmark2-es2-wayland` (`2023.01+dfsg-3+b1`, `1080×2306` native window) inside live `keel` session — Zero-copy `zwp_linux_dmabuf_v1` + `keel` GLES2 vs previous `wl_shm` + `keel` pixman vs software `llvmpipe`:**

| Scene (`1080×2306`, 4 s each) | Zero-copy `zwp_linux_dmabuf_v1` + `keel` GLES2 | Previous `wl_shm` + `keel` pixman | Software `llvmpipe` | Speedup (vs `wl_shm` / vs SW) |
|---|---:|---:|---:|---:|
| `build:use-vbo=true` | **188 FPS** (`5.32 ms`) | 27 FPS (`37.1 ms`) | 19 FPS (`53.2 ms`) | **7.0× / 9.9×** |
| `shading:shading=phong` | **180 FPS** (`5.57 ms`) | 30 FPS (`33.4 ms`) | 13 FPS (`80.9 ms`) | **6.0× / 13.8×** |
| `texture:texture-filter=linear` | **196 FPS** (`5.12 ms`) | 30 FPS (`33.4 ms`) | — | **6.5× / —** |
| `bump:bump-render=high-poly` | **178 FPS** (`5.63 ms`) | 30 FPS (`33.4 ms`) | — | **5.9× / —** |
| `ideas:speed=duration` | **166 FPS** (`6.05 ms`) | 30 FPS (`33.4 ms`) | — | **5.5× / —** |
| `terrain` (heavy fragment shader) | **29 FPS** (`35.42 ms`) | 14–16 FPS (`65.9–75.5 ms`) | 1 FPS (`5,937.8 ms`) | **1.9× / ~168×** |
| **glmark2 Score (6-scene)** | **155** | 25 | 10 *(3-scene)* | **6.2× vs `wl_shm`** |

- **Vsync (`--swap-mode=fifo`, `swap_interval=1`) & uncapped per-frame telemetry (`PVR_WSI_STATS=1`, `1080×2306`):**
  - **Vsync (`shading:phong` + `bump:high-poly`, 599 intervals):** **60.0 FPS locked** (`shading:phong` `60 FPS / 16.83 ms`, `bump:high-poly` `60 FPS / 16.68 ms`), `avg=16.90 ms`, `min=7.19 ms`, **`p50=16.76 ms`**, **`p95=16.80 ms`**, **`p99=17.06 ms`**, `max=84.77 ms` (scene transition), `jank >50 ms = 1/599 (0.17%)`, `GPU Utilisation: 12%`, `HWR Event Count: 0`, zero `keel` errors.
  - **Uncapped 6-scene run (3,742 intervals):** `avg=6.62 ms` (**151.2 FPS**), `min=4.52 ms`, **`p50=5.38 ms`**, **`p95=7.36 ms`**, `p99=35.45 ms` (`terrain`), `GPU Utilisation: 61%`, `HWR Event Count: 0`.
  - **Live `grim` captures on the actual GPU-composited `keel`/`deck` panel:**
    - [`images/gpu-keel-gles2-desktop-2026-12-14.png`](images/gpu-keel-gles2-desktop-2026-12-14.png) (live `deck` desktop composited by `keel` `WLR_RENDERER=gles2` on PowerVR BXM-8-256)
    - [`images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png`](images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png) (`shading:phong` specular blue cat over zero-copy `zwp_linux_dmabuf_v1` inside `keel` GLES2)
    - Previous `wl_shm`/pixman captures: [`build`](images/gpu-glmark2-keel-build-2026-12-14.png), [`phong`](images/gpu-glmark2-keel-phong-2026-12-14.png), [`terrain`](images/gpu-glmark2-keel-terrain-2026-12-14.jpg)

### 4.5 Vulkan 1.1.170 Wayland WSI (`VK_KHR_wayland_surface` + Zero-Copy `VK_KHR_swapchain`) (`7.3.8-gb43e534ab6aa`, 2026-12-14)

- **Raw stock `vulkan.mtk.so` (`1.15@6133110`) baseline measurement:**
  - Stock `vulkan.mtk.so` is an Android `hwvulkan` HAL (`vk0`) exposing **9 instance extensions** (no `VK_KHR_surface`, no `VK_KHR_wayland_surface`) and **68 device extensions** (no `VK_KHR_swapchain`; Android's loader implements WSI on top of `VK_ANDROID_native_buffer`), so unmodified `vkcube --wsi wayland` fails with `vkEnumerateInstanceExtensionProperties failed to find the VK_KHR_surface instance extension`.
  - Crucially, stock `vulkan.mtk.so` **natively implements** `VK_KHR_external_memory_fd`, `VK_EXT_external_memory_dma_buf`, `VK_KHR_external_fence_fd`, `VK_KHR_external_semaphore_fd`, and `VK_IMAGE_LAYOUT_PRESENT_SRC_KHR` (`vkCreateRenderPass(finalLayout=PRESENT_SRC_KHR) = VK_SUCCESS`). Direct probe confirmed both `vkGetMemoryFdKHR(DMA_BUF_BIT_EXT)` export and `/dev/dma_heap/system` `VkImportMemoryFdInfoKHR(DMA_BUF_BIT_EXT)` import into linear `VkImage` succeed with `VK_SUCCESS`.
- **Zero-copy Vulkan Wayland WSI ICD bridge ([`tools/mt6855-pvr-shim/pvr_vk_icd.c`](../../tools/mt6855-pvr-shim/pvr_vk_icd.c)):**
  - Implements `VK_KHR_surface` (rev 25), `VK_KHR_wayland_surface` (rev 6), and `VK_KHR_swapchain` (rev 70) in the Khronos ICD v5 wrapper over `/dev/dma_heap/system` -> `VkImportMemoryFdInfoKHR(DMA_BUF_BIT_EXT)` -> linear `VkImage` -> `zwp_linux_dmabuf_v1` (`create_immed`) into `keel`.
- **Live measurements on KingKong 11 panel (`keel` GLES2):**

| Check | Result | Notes |
|---|---|---|
| `vulkaninfo --summary` (live Wayland) | ✅ **11 instance extensions** (`VK_KHR_surface` rev 25, `VK_KHR_wayland_surface` rev 6), `GPU0: PowerVR BXM-8-256` (`Vulkan 1.1.170`) | Device advertises `VK_KHR_swapchain` rev 70 |
| `vkcube --wsi wayland --present_mode 2 --c 300` (FIFO) | ✅ **59.6 FPS** (`300 frames in 5.034 s`), `EXIT=0` | `540×1153` (`scale=2`), 3 zero-copy `XR24` DMA-BUF images, `stride=2160` |
| `vkcube --wsi wayland --present_mode 0 --c 600` (IMMEDIATE) | ✅ **979.8 FPS** (`600 frames in 0.612 s`), `EXIT=0` | Hardware BXM-8-256 Vulkan 1.1.170, `HWR Event Count: 0` |
| Visual proof on live `keel` panel | ✅ [`images/gpu-vkcube-wayland-zerocopy-2026-12-14.png`](images/gpu-vkcube-wayland-zerocopy-2026-12-14.png) | Crisp LunarG cube, exact colors, right-side up |

### 4.6 10-Minute Stability Soak & Cold-Boot Regression (`7.3.8-gb43e534ab6aa`, 2026-12-14)

- **10-minute continuous zero-copy GPU soak (`606 s`, live `keel` `WLR_RENDERER=gles2`):**
  - Workload: 36 consecutive 4-scene `glmark2-es2-wayland` runs (`build`, `shading:phong`, `bump:high-poly`, `terrain` @ `1080×2306` zero-copy `zwp_linux_dmabuf_v1`) interleaved with 11 `vkcube --wsi wayland --present_mode 0 --c 300` runs (`3,300` Vulkan frames), sampled every `30 s`.
  - **Pass rate:** ✅ **`36/36` `glmark2` (`0` fails)** and **`11/11` `vkcube` (`0` fails)**.
  - **Sustained performance (no degradation):** Iteration 1 (`t=17 s`) `score=144`, `phong=186 FPS`, `terrain=29 FPS` → Iteration 36 (`t=606 s`) `score=144`, `phong=184 FPS`, `terrain=29 FPS`.
  - **GPU health, clock & interrupts:** `/proc/pvr/status` remained `Driver Status: OK`, `Firmware Status: OK`, **`HWR Event Count: 0`**, `CRR/SLR/WGP/TRP/FWF/APM = 0`, sustained `GPU Utilisation: 90–92%`; `/proc/pvr/debug_dump` reported **`RGX DVFS: 0 frequency changes`**, **`FW frequency: 480.000 MHz`** (`rgxtimecorr` `502.000 MHz`) throughout; GICv3 IRQ 184 (`pvrsrvkm`) incremented cleanly `33,736 → 506,122+` (`>472,000` GPU IRQs); zero new `dmesg` lines.
  - **Thermal state:** `/sys/class/thermal/` exposes `0` `thermal_zone*` / `cooling_device*` nodes on mainline `7.3.8-gb43e534ab6aa` (MT6855 LVTS thermal driver not yet enabled); zero thermal throttle events observed.
  - **Compositor stability & leak check:** `deck.service` stayed `active (running)` with **`NRestarts=0`**; `keel` RSS `155,548 KB` (`t=0 s`) → `157,472 KB` (under load) → `155,552 KB` (`t=606 s`, `+4 KB`), open FDs `69 → 72–74 → 65` (zero memory or DMA-BUF FD leak).
- **Full cold-boot regression (`up 0 min`, post-reboot):**
  - On-device boot ordering: `/etc/systemd/system/kingkong11-gpu-init.service` (`Before=deck.service`) loads `mt6855-mfg-pwr` + `pvrsrvkm_mt6855.ko` and waits for deferred probe (`t=16.68 s`) until `/dev/dri/card0`, `/dev/dri/renderD128`, `/dev/pvr_sync`, and `/dev/dma_heap/system` exist with `root:render 0660`.
  - Cold-boot verification (`up 0 min`):
    - `kingkong11-gpu-init.service`: ✅ `active (exited)`
    - `deck.service`: ✅ `active (running)`, **`NRestarts=0`**, `keel` initialized `WLR_RENDERER=gles2` on `/dev/dri/renderD128` (`PowerVR B-Series BXM-8-256`) and modeset `DSI-1` `1080×2400 @ 60 Hz`
    - `wayland-info`: ✅ `zwp_linux_dmabuf_v1` v5 (`main device: 0xE280 /dev/dri/renderD128`); `grim` desktop capture `22K`; `wlan0 UP`
    - Post-reboot `glmark2-es2-wayland --swap-mode=fifo` (`shading:phong`, zero-copy `zwp_linux_dmabuf_v1`): ✅ **`61 FPS` (`16.65 ms`)**, `avg=16.69 ms` (`59.9 FPS`), `p50=16.76 ms`, `p95=16.83 ms`, `p99=16.93 ms`, `max=22.06 ms`, **`jank >33.3 ms = 0/241`, `>50 ms = 0/241`**
    - Post-reboot `vkcube --wsi wayland --present_mode 2 --c 120`: ✅ zero-copy `XR24` DMA-BUF swapchain, `EXIT=0`
    - `/proc/pvr/status`: ✅ `Driver Status: OK`, `Firmware Status: OK`, **`HWR Event Count: 0`**; `dmesg --level=err,crit,alert,emerg`: zero runtime GPU/DRM errors (only the two benign `rgx.fw.35.3*.408.101` fallback filename probes before loading `rgx.fw`).

### 4.7 Low-Level `/dev/dri/renderD128` Bridge + META FW KCCB Verification (`7.3.8-gb43e534ab6aa`)

Verified directly from userspace (`python3` `ioctl` client on `/dev/dri/renderD128`):

| Call | Result | Notes |
|---|---|---|
| `DRM_IOCTL_VERSION` | `1.15.6133110` (`name=pvr`, `desc=Imagination Technologies PVR DRM`) | Render node open & DRM core intact |
| `PVRSRV_BRIDGE_SRVCORE_CONNECT` | `eError=0`, `BVNC=35.3.408.101`, `caps=0x400`, `karch=64-bit` | Full DDK `1.15@6133110` ABI handshake |
| `PVRSRV_BRIDGE_SRVCORE_GETDEVCLOCKSPEED` | `eError=0`, `core_clk=480000000 Hz` (`480.0 MHz`) | Matches `MFGPLL` lock |
| `PVRSRV_BRIDGE_SRVCORE_GETDEVICESTATUS` | `eError=0`, `status=1` (`PVRSRV_DEVICE_STATUS_OK`) | Active healthy GPU |
| `PVRSRV_BRIDGE_RGXFWDBG_RGXCURRENTTIME` | `e0=0`, `e1=0`, `dt=100102462 ns` (`100.10 ms` over `100 ms` sleep) | Live monotonic RGX timer |
| `PVRSRV_BRIDGE_RGXFWDBG_RGXFWDEBUGSETFWLOG` | `eError=0`, IRQ 184 `2 -> 4`, `/proc/pvr/firmware_trace`: `T0-MAIN> Host Sync Partition marker: 1` | Real KCCB command submitted to & executed by META FW with hardware IRQ completion, `HWR Event Count: 0` |

---

## 5. Long-Term Open-Source Path — Mesa `pvr` Volcanic (`35.3.408.101`) Scope & Track L1 Live Probe

Checked live against `gitlab.freedesktop.org/mesa/mesa` `main` (commit `dbfb907`, `27.0.0-devel`, built natively on KK11 on 2026-12-14) and Debian `forky` (`mesa-vulkan-drivers 26.2.8-2`):

1. **Debian `26.2.8` baseline probe (already measured):** `libvulkan_powervr_mesa.so` includes `winsys/pvrsrvkm`, but its compiled BVNC table only lists Rogue cores (`AXE-1-16M`, `BXE-2-32`, `BXE-4-32`, `BXM-4-64`, `GX6110`/`GX6250`/`GX6650`), returning `vkEnumeratePhysicalDevices = -3 (VK_ERROR_INITIALIZATION_FAILED), count = 0`.
2. **Upstream Mesa device-info status — MERGED (`MR !46720`, 2026-12-01):** Imagination merged [`src/imagination/common/device_info/bxm-8-256.h`](https://gitlab.freedesktop.org/mesa/mesa/-/raw/main/src/imagination/common/device_info/bxm-8-256.h) into Mesa `main` (`.device_id = 0x35010101`, `.public_name = "BXM-8-256"`, `.arch = PVR_DEVICE_ARCH_VOLCANIC`, BVNC `35.3.408.101`, wired in `pvr_device_info.c:97`).
3. **Track L1 — Live Mesa `main` (`dbfb907`, `27.0.0-devel`) Build & Probe Against Live `pvrsrvkm_mt6855.ko` (2026-12-14):**
   - **Reproducible native arm64 build recipe (on KK11 Debian `forky`, `5m06s`, `690/690` targets, produces `libvulkan_powervr_mesa.so` `59 MiB`):**
     ```sh
     apt-get install -y meson ninja-build pkg-config bison flex g++ cmake \
       python3-mako python3-yaml python3-packaging libdrm-dev libudev-dev \
       libexpat1-dev zlib1g-dev libzstd-dev libelf-dev libvulkan-dev \
       glslang-tools spirv-tools spirv-tools-dev spirv-tools-headers \
       spirv-headers libwayland-dev wayland-protocols libwayland-egl-backend-dev \
       llvm-22-dev libclang-22-dev libclc-22-dev libllvmspirvlib-22-dev clang-22
     git clone --depth 1 https://gitlab.freedesktop.org/mesa/mesa.git /root/mesa-pvr-l1/mesa
     PATH="/usr/lib/llvm-22/bin:$PATH" meson setup /root/mesa-pvr-l1/build /root/mesa-pvr-l1/mesa \
       -Dbuildtype=debugoptimized -Dvulkan-drivers=imagination -Dimagination-srv=true \
       -Dgallium-drivers= -Dplatforms=wayland -Dglx=disabled -Degl=disabled \
       -Dgles1=disabled -Dgles2=disabled -Dllvm=enabled -Dintel-rt=disabled \
       -Dmesa-clc=enabled -Dprecomp-compiler=enabled
     ninja -C /root/mesa-pvr-l1/build -j6
     ```
   - **Live probe results (`VK_ICD_FILENAMES=.../powervr_mesa_devenv_icd.aarch64.json PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1`):**
     - **Device enumeration:** ❌ `vkCreateInstance = 0`, `vkEnumeratePhysicalDevices = -3 (VK_ERROR_INITIALIZATION_FAILED), cnt = 0` (`vulkaninfo --summary` reports `Failed to detect any valid GPUs in the current config`). Shader compilation was not reached.
     - **Measured 4-layer blocker chain (verified live + source audit of `dbfb907`):**
       1. **First concrete blocker (unmodified Mesa `main`):** `src/imagination/vulkan/winsys/pvrsrvkm/pvr_srv.c:695` (`pvr_is_driver_compatible()`) hard-requires downstream DDK **`1.17@6256262`** (`PVR_SRV_VERSION_MAJ=1, PVR_SRV_VERSION_MIN=17`). Live trace on `/dev/dri/renderD128`: `drm version=pvr 1.15 (Mesa expects 1.17.6256262)` → returns `VK_ERROR_INCOMPATIBLE_DRIVER`.
       2. **Second concrete blocker (patching ONLY `pvr_srv_bridge.h` to `1.15@6133110`):** `src/imagination/vulkan/winsys/pvrsrvkm/pvr_srv_bridge.c:79` (`pvr_srv_init_module()`) issues `DRM_IOCTL_SRVKM_INIT` (a DDK `1.17` render-node ioctl absent in DDK `1.15@6133110` `pvrsrvkm_mt6855.ko`), failing immediately with `pvr_srv_init_module -> -3 (VK_ERROR_INITIALIZATION_FAILED)`.
       3. **Third hard blocker (architecture gate):** Even past any DDK `1.15` bridge port, `pvr_srv.c:749` only defines `SRV_WINSYS(rogue)` and explicitly rejects `PVR_DEVICE_ARCH_VOLCANIC` with `VK_ERROR_INCOMPATIBLE_DRIVER: "Unsupported architecture: Volcanic"`. `src/imagination/vulkan/meson.build:147` compiles only `foreach arch : ['rogue']` (`libpowervr_rogue.a`, no `volcanic/` backend, and `pvr_arch_queue.c:175` stubs non-Rogue queues with `pvr_finishme`).
       4. **Fourth hard blocker (compiler & CSB packet completeness):** `src/imagination/pco/` (Mesa PowerVR shader compiler) has **zero** Volcanic ISA support (`Rogue` only); `src/imagination/csbgen/volcanic/` has only 6 partial XMLs (`cdm`, `ipf`, `lls`, `pbestate`, `pds`, `texstate`) and is **missing `cr.xml`, `kmd_stream.xml`, `ppp.xml`, and `vdm.xml`** required for graphics rendering; `pvr_hw_utils.h:50` asserts `arch <= PVR_DEVICE_ARCH_ROGUE`.
   - **Track L1 verdict:** 🔴 **Cannot reach a triangle on our live DDK `1.15` KM (or any KM) with current Mesa `main` (`dbfb907`).** `MR !46720` landed device-info identification for `BXM-8-256` (`35.3.408.101`), but upstream Mesa `pvr` still lacks a Volcanic `pco` compiler backend, complete Volcanic CSB definitions (`vdm`/`ppp`/`cr`/`kmd_stream`), Volcanic Vulkan arch library, and DDK `1.15` `pvrsrvkm` bridge support. Post-probe health verified unchanged (`deck.service` `active`, `NRestarts=0`, `/proc/pvr/status` `OK`, `HWR=0`).
4. **What Mesa `MR !45578` (`bxm-ddk25-offline`, `closed` unmerged) required — and its hard blocker on KK11:**
   - `MR !45578` patched `winsys/pvrsrvkm` for **DDK `25.1` (`m25.1RTM6715691`)** PMR bridge ABI (`PVR_SRV_BRIDGE_MM_PMRUNREFPMR_V25` Func 7; `PHYSMEMNEWRAMBACKEDPMR` Func 8 with 56-byte in / 20-byte out structs).
   - **Hard blocker on KK11:** KingKong 11's own stock `vendor_a` ships **DDK `1.15@6133110` (`m1.15RTM26133109`)** `rgx.fw`, **not** DDK `25.1`. A DDK `25.1` `rgx.fw` for `35.3.408.101` does not exist on KK11's partitions (and cannot be borrowed from another phone such as `beryl` under repo provenance rules).
5. **Summary of tracks going forward:**
   - **Live usable GPU stack (DDK `1.15` + `tools/mt6855-pvr-shim/`):** ✅ **Zero-copy `zwp_linux_dmabuf_v1` + GPU-composited `keel` (`WLR_RENDERER=gles2`) + Vulkan 1.1.170 Wayland WSI live on panel** (`glmark2-es2-wayland` @ `1080×2306` **60 FPS locked vsync** / **166–196 FPS uncapped**, Score **155**; `vkcube --wsi wayland` **59.6 FPS FIFO / 979.8 FPS IMMEDIATE**, see §4.4–§4.5).
   - **Track L1 (Mesa `main` `pvr` + live DDK `1.15` KM):** 🔴 **Measured & blocked upstream** (DDK `1.17` vs `1.15` bridge mismatch + no Volcanic compiler/CSB/Vulkan backend in Mesa `main` `dbfb907`).
   - **Track L2 (pure mainline `drivers/gpu/drm/imagination` + Mesa `winsys/powervr`):** 🔴 **Blocked externally** on (a) Imagination publishing OSDDK v3 firmware `powervr/rogue_35.3.408.101_v1.fw` (owner GitLab issue on `imagination/linux-firmware`), (b) upstream Linux kernel Volcanic support in `drivers/gpu/drm/imagination`, and (c) upstream Mesa Volcanic `pco`/CSB/Vulkan backend completion.

---

## 6. Route C1 & Regression Verification Summary

Full register-level power/clock/AXI sequence and live readbacks are documented in [GPU_MT6855_POWER.md](GPU_MT6855_POWER.md):

1. ✅ **Complete cold-boot MFG power-on (`7.3.8-gb43e534ab6aa`, `drivers/soc/mediatek/mt6855-mfg-pwr.c`):** `SLEEP+0xf30` AOC ISO/LATCH clear via `SPM_SEMA_M4` (`0x00011711 -> 0x00011111`) -> `MT6363 VBUCK5` enable (`0xdf -> 0xff`) -> `MFG1`/`MFG2` + `INFRACFG_AO` `MD0`/`EMISYS0` unprotect -> **`MFG_RPC_SLP_PROT_EN_CLR` (`0x13f91044`: `0x000f000f -> 0x00000000`, `sta: 0xffffffff -> 0xfffafffa`, unblocking GPU AXI master to DRAM)** -> `MFG_RPC_AO_CLK_CFG` (`0x40 -> 0x70`) -> **`MFGPLL` lock (`480 MHz`, `PWR=0x80000001`)** + `BG3D` CG -> `HWAPM` + `HW DCM` + `AXI QoS` -> `SMC 0xc2000530(1) -> a0=0` -> live **`RGX CORE_ID=0x08470000 PBVNC=0x0023000301980065 (35.3.408.101)`** in `1.46 ms`, zero SError.
2. ✅ **Display & connectivity regression verified intact after cold boot and after GPU/KCCB execution:** `deck.service` `active (running)`, `NRestarts=0`, `grim` pre-GPU `22K` and post-GPU `22K`, Wi-Fi `wlan0 UP`.

---

## 7. GPU Clock Scaling (DVFS), Idle Power / Active PM, and System Suspend (`s2idle`) (`7.3.8-gb43e534ab6aa`, 2026-12-14)

### 7.1 DVFS Architecture & Silicon Frequency Sweep (`390–950 MHz`)

Audit of KingKong 11's stock `mtk_gpufreq_mt6855.ko`, `mtk_gpufreq_wrapper.ko`, `gpueb.ko`, `mt6363-regulator.ko`, `mt6369-regulator.ko`, and live hardware registers established the exact MT6855 DVFS path:

- **37-step MT6855 GPU OPP table (`g_default_gpu`):** `OPP[0]` (`950 MHz`, signed `800 mV / 800 mV VSRAM`) down to `OPP[36]` (`390 MHz`, signed `625 mV / 750 mV VSRAM`), with Preloader/LK booting `MFGPLL_CON1 = 0x02134ec5` (`502.000 MHz`, `OPP[31]`).
- **PMIF MPU & GPUEB RV33 hardware ownership:** Live readback of `spmi_pmif_mpu@1c804900` showed Preloader protects `MT6363 VBUCK5_VOSEL` (`SID 4`, `0x0251`, region 26) and `MT6369 VSRAM_CORE_VOSEL` (`SID 5`, `0x1b3e`, region 12) from AP `SWINF2`, delegating voltage + glitchless FHCTL frequency scaling to the already-running **GPUEB RV33** microcontroller (`0x13c40000`, `mbox0` SRAM `0x13c5fd80`, send slot 4 `+0x10`, recv slot 54 `+0xd8`, doorbell `0x13c62004`/`0x13c62078`/`0x13c62074`, `IPI_ID_GPUFREQ` pin 1).
- **Driver implementation:**
  - [`drivers/soc/mediatek/mt6855-mfg-pwr.c`](../../drivers/soc/mediatek/mt6855-mfg-pwr.c) + [`include/linux/soc/mediatek/mt6855-mfg-pwr.h`](../../include/linux/soc/mediatek/mt6855-mfg-pwr.h): probes GPUEB (`CMD_GET_FREQ_BY_IDX`), delegates `POWER_CONTROL` (`cmd 6`) and `COMMIT` (`cmd 7`) to GPUEB (with automatic fallback to direct AP MFGPLL scaling if GPUEB is absent), exports `mt6855_mfg_*` kernel APIs, and exposes `/sys/kernel/mt6855_gpu/` (`opp_table`, `cur_opp`, `cur_freq_khz`, `cur_vgpu_uv`, `cur_vsram_uv`, `target_opp`, `governor`, `power_state`, `force_power`).
  - [`scripts/build-mt6855-gpu.sh`](../../scripts/build-mt6855-gpu.sh): wires `pvrsrvkm_mt6855.ko`'s `MTKDVFSCommit`, `MTKClockFreqGet`, and `MTKSys{Pre,Post}PowerState` to `mt6855-mfg-pwr`, updates `RGXTimingInfo->ui32CoreClockSpeed` inside `PVRSRVDevice{Pre,Post}ClockSpeedChange` so META FW & `GETDEVCLOCKSPEED` stay synchronized, and runs a `system_freezable_wq` 50 ms `ondemand` DVFS governor.

- **Measured 9-step silicon frequency sweep (`1080×2306` zero-copy `glmark2-es2-wayland --swap-mode=immediate` 4 s/scene + `vkcube --wsi wayland --present_mode 0 --c 600`):**

| OPP | HW / FW / `rgxtimecorr` Freq | `VBUCK5` (eFuse AVS) | `VSRAM_CORE` | `build` | `phong` | `bump` | `terrain` | 4-Scene Score | `vkcube` IMM | `HWR` |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 36 | `390 MHz` (`389.999 MHz`) | `575.00 mV` (`0x5c`) | `750.00 mV` (`0x38`) | 148 | 146 | 135 | 23 | **112** | 882.2 FPS | 0 |
| 32 | `480 MHz` (`479.999 MHz`) | `593.75 mV` (`0x5f`) | `750.00 mV` (`0x38`) | 183 | 179 | 169 | 28 | **138** | 925.0 FPS | 0 |
| 31 | `502 MHz` (`502.000 MHz`) | `600.00 mV` (`0x60`) | `750.00 mV` (`0x38`) | 190 | 184 | 179 | 29 | **144** | 987.9 FPS | 0 |
| 24 | `660 MHz` (`659.999 MHz`) | `625.00 mV` (`0x64`) | `750.00 mV` (`0x38`) | 244 | 239 | 220 | 37 | **184** | 1,066.6 FPS | 0 |
| 20 | `720 MHz` (`719.999 MHz`) | `656.25 mV` (`0x69`) | `750.00 mV` (`0x38`) | 247 | 244 | 228 | 40 | **188** | 1,250.7 FPS | 0 |
| 16 | `780 MHz` (`780.000 MHz`) | `681.25 mV` (`0x6d`) | `750.00 mV` (`0x38`) | 257 | 254 | 238 | 43 | **197** | 1,193.5 FPS | 0 |
| 12 | `840 MHz` (`840.000 MHz`) | `712.50 mV` (`0x72`) | `750.00 mV` (`0x38`) | 263 | 262 | 242 | 45 | **202** | 1,229.3 FPS | 0 |
| 8 | `900 MHz` (`900.000 MHz`) | `737.50 mV` (`0x76`) | `750.00 mV` (`0x38`) | 272 | 269 | 250 | 47 | **208** | 1,224.5 FPS | 0 |
| 0 | **`950 MHz`** (`950.000 MHz`) | **`756.25 mV`** (`0x79`) | **`800.00 mV`** (`0x40`) | **276** | **277** | **256** | **49** | **213** | **1,263.5 FPS** | **0** |

- **`ondemand` dynamic scaling verified live:** idle `390 MHz` (`575.00 mV` / `750.00 mV VSRAM`) → automatically ramps to **`950 MHz`** (`756.25 mV` / `800.00 mV VSRAM`) under `glmark2 terrain` (`48 FPS`) → automatically steps back down to `390 MHz` (`575.00 mV`) within `<2 s` of idle (`54` DVFS transitions, `HWR=0`, `NRestarts=0`, zero GPU errors in `dmesg`).

### 7.2 GPU Idle Power & Full-Rail Active Power Management (`APM=1`)

- **Baseline finding (`MTK_PM_POLICY_AO` / `enable_apm=0`):** HWAPM (`MFG_TOP_CONFIG+0xc00 = 0x8004001b`) already automatically power-gated **`MFG2`** (shader cores, `0x00001112`) at idle, while **`MFG1`** (META FW + SLC + bus fabric, `0xc0000112`), **`MFGPLL`**, **`AOC`**, and **`MT6363 VBUCK5`** remained powered on (`RGX FW Power State: RGXFWIF_POW_IDLE`, `APM Event Count: 0`).
- **Fix (`pvrsrvkm_mt6855.ko enable_apm=1 apm_latency_ms=100`, now default):** Enables PowerVR Active Power Management wired through `MTKSys{Pre,Post}PowerState()` → `mt6855_mfg_power_control()` → GPUEB `CMD_POWER_CONTROL(0/1)`. Within `100 ms` of desktop idle, META FW + `pvrsrvkm` transition to **`RGX Power State: OFF` (`RGXFWIF_POW_OFF`)**, cutting **`VBUCK5` (`en=0`)**, **`MFG1` (`0x00001112`)**, **`MFG2` (`0x00001112`)**, **`MFGPLL`**, and setting **`AOC` ISO+LATCH (`SLEEP+0xf30 = 0x00011711`)**. On the next 3D/Vulkan draw, the GPU wakes seamlessly (`HWR=0`, `NRestarts=0`) and re-gates `100 ms` after finishing.
- **Measured electrical system power (`MT6375` PMU ADC on `i2c5` `0x34`, `chg_en=0`, `ibat ≈ 1 mA`, 15–30 samples/state):**

| Condition | Backlight | `VBUCK5` | `MFG1` | `MFG2` | Median `P_bus` | Mean `P_bus` | Median `I_bus` | Delta vs GPU-OFF |
|---|---|---|---|---|---:|---:|---:|---:|
| GPU OFF (`force_power=0`, `deck` stopped) | `0` | OFF | OFF | OFF | `1,379.5 mW` | `1,430.1 mW` | `272.0 mA` | baseline (`0 mW`) |
| **Live `keel` GLES2 idle + `APM=1` (full gate)** | `0` | **OFF** | **OFF** | **OFF** | **`1,369.5 mW`** | **`1,414.8 mW`** | **`270.0 mA`** | **`~0 mW` (`-10 mW`, 100% gated)** |
| GPU ON idle @ `390 MHz` (`APM=0`, HWAPM only) | `0` | ON (`575 mV`) | ON | OFF | `1,469.5 mW` | `1,477.5 mW` | `289.5 mA` | **`+90 mW`** (`+17.5 mA`) |
| GPU ON idle @ `950 MHz` (`APM=0`, HWAPM only) | `0` | ON (`756 mV`) | ON | OFF | `1,500.5 mW` | `1,519.3 mW` | `296.0 mA` | **`+121 mW`** (`+24.0 mA`) |
| Active 3D `glmark2 terrain` @ `390 MHz` (`23 FPS`) | `806` | ON (`575 mV`) | ON | ON | — | `3,181.9 mW` | `643.9 mA` *(mean)* | `+760–970 mW` active |
| Active 3D `glmark2 terrain` @ `480 MHz` (`28 FPS`) | `806` | ON (`594 mV`) | ON | ON | — | `3,245.5 mW` | `655.8 mA` *(mean)* | `+825–1,030 mW` active |
| Active 3D `glmark2 terrain` @ `950 MHz` (`49 FPS`) | `806` | ON (`756 mV`) | ON | ON | — | `4,113.4 mW` | `840.8 mA` *(mean)* | `+1,690–1,900 mW` active (`40 °C` PMU) |

### 7.3 System Suspend (`s2idle`) Matrix with Live GPU

Verified using `echo freeze > /sys/power/state` (`/sys/power/mem_sleep = [s2idle]`) with hardware wakeup via MT6855 `systimer@1c011000` ch1 (GIC SPI 250, 13 MHz, `IRQF_NO_SUSPEND | IRQF_EARLY_RESUME` + `enable_irq_wake`):

| Test Case | Cycles | `suspend_stats` | GPU / `keel` Behavior | Post-Resume Verification |
|---|---:|---|---|---|
| Baseline (GPU off, `deck` stopped) | `1/1` | `success=1, fail=0` | No GPU loaded | Clean `PM: suspend exit`, USB & Wi-Fi intact |
| Live `keel` GLES2 + `APM=1` (idle) | `2/2` | `success=3, fail=0` | `pvr_pm_suspend` / `pvr_pm_resume` clean, `VBUCK5=0` | `glmark2` `phong 258` / `terrain 49 FPS`, `vkcube OK`, `HWR=0`, `NRestarts=0` |
| **Mid-render `s2idle` during live `glmark2 terrain` @ `950 MHz`** | `1/1` | `success=4, fail=0` | `hw_powered=1 (OPP 0, 950 MHz, 756 mV)` → `RGX suspend` → `s2idle` → `RGX resume` | Running `glmark2` **survived suspend/resume (`exit=0`, `46 FPS`)**, `HWR=0`, `NRestarts=0` |
| 3× back-to-back `s2idle` (`musb` wakeup disabled, 3 s HW wake) | `3/3` | **`success=7, fail=0`** | Cycles 2–3 held full `3 s` `s2idle` residency | `glmark2` `phong 263` / `terrain 49 FPS` (Score `155`), `vkcube OK`, `HWR=0`, `APM=17`, `NRestarts=0` |
| **Clean cold-boot regression** (`enable_apm=1` default) | `1/1` | — | Boots directly into `gpueb_alive=1`, `APM=1` (`hw_powered=0`, `VBUCK5=0` at idle) | `deck.service` `active (NRestarts=0)`, `wlan0 UP`, `glmark2` `phong 256` / `terrain 49 FPS`, `vkcube OK`, auto re-gates to `VBUCK5=0`, `HWR=0` |

### 7.4 LVTS Thermal Zones & MFG GPU Thermal Cooling (`7.3.8-gfaefd9f1b96e`, 2026-12-14, #19)

Enabled mainline MediaTek LVTS (`drivers/thermal/mediatek/lvts_thermal.c`, dual-bank AP `0x10315000` + MCU `0x10316000`, `SPARE0=0x555` LK handoff preserving factory calibration and the `113.5 °C` hardware protection trip), `mediatek,devinfo` `/chosen/atag,devinfo` efuse backing (`drivers/nvmem/mtk-efuse.c`, real factory `golden temp=60 °C`), `ifrao_therm` stub clock (`drivers/clk/mediatek/clk-mt6855-peri.c`), and `mt6855-gpu` cooling device registration in `drivers/soc/mediatek/mt6855-mfg-pwr.c` (`cooling_device0`, states `0..3` → `950 / 720 / 480 / 390 MHz`, bound to `gpu1` and `gpu2` `step_wise` trips `65 / 75 / 85 °C` passive + `105 °C` critical):

- **Sensor readback reliability (`21/21` zones):** `thermal_zone0..20` (`gpu1`, `gpu2`, `soc1..4`, `md1..3`, `cpu_big1..4`, `cpu_little1..8`) passed **`210/210` consecutive reads with `0` errors** (`10 ms` valid-bit poll covering LK's `MONCTL1=0x0010000C` 4-sensor filtered scan cycle).
- **MT6375 PMU ADC (`i2c5` `0x34`, `ADC_CH_TEMPJC`) cross-check & closed-loop clamp verification (`7.3.8-gfaefd9f1b96e`, `boot_a sha256=a1c734d0…`):**

| Condition | `gpu1` LVTS | `gpu2` LVTS | `cpu_big1` LVTS | MT6375 PMU ADC | `P_bus` | `cdev` State | GPU Freq / `VGPU` | `glmark2 terrain` / Health |
|---|---:|---:|---:|---:|---:|---:|---|---|
| Idle (`APM=1`, `VBUCK5=0`) | `35.52 °C` | `36.71 °C` | `38.21 °C` | `37 °C` | `2,775 mW` | `0` (`950 MHz` cap) | `390 MHz` (`575.00 mV`) | Delta vs PMU `-1.48..+1.21 °C` (within `±5 °C`) |
| Unclamped 950 MHz (`20 s`, `65/75/85 °C` trips) | `49.2 °C` | `47.3 °C` | `40.6 °C` | `38 °C` | `4,086–4,341 mW` | `0` (`950 MHz` cap) | `950 MHz` (`756.25 mV`) | `49 FPS` (`20.60 ms`), `HWR=0` |
| Live Stage-1 clamp (`43/46 °C` trip test, `24 s`) | `44.8–45.3 °C` | `44.2–44.6 °C` | `39.9 °C` | `39 °C` | `3,312–3,900 mW` | **`1` (`720 MHz` cap)** | **`720 MHz` (`656.25 mV`)** | **`40 FPS` (`25.51 ms`), stabilized below 46 °C, `HWR=0`** |
| Live Stage-2 clamp (`41/43 °C` trip test, `18 s`) | `40.3–42.3 °C` | `40.5–41.5 °C` | `38.0 °C` | `38 °C` | `3,230–3,702 mW` | **`2` (`480 MHz` cap)** | **`480 MHz` (`593.75 mV`)** | **`31 FPS` (`32.47 ms`), `480↔720 MHz` closed-loop, `HWR=0`** |
| Cooldown & default trips restored (`65/75/85 °C`) | `36.17 °C` | `37.37 °C` | `36.86 °C` | `37 °C` | `2,447 mW` | **`0` (`950 MHz` cap)** | `390 MHz` (`575.00 mV`) | Auto-unclamped `state 2→1→0`; post-clamp 4-scene Score **212** (`terrain 49 FPS`), `vkcube` **975.5 FPS IMM**, `grim 21,988 B`, `HWR=0`, `deck NRestarts=0`, `wlan0 UP` |

---

## 8. `rootfs-sync` Regression & `deck.service` GLES2 Reconcile (`#77` CLOSED, 2026-12-16)

- **Observed regression (`7.3.8-g15cebd2feb12`, boot `-1` `429951b0dbc24f629b3c47208ccea68b`):**
  - Live `keel` (PID `911`) booted on pixman (`Creating pixman renderer`, `Renderer did not support importing DMA-BUFs`, `Linux dmabuf support unavailable`, no `zwp_linux_dmabuf_v1` in `wayland-info`, `GPU Utilisation: 0%`) even though `kingkong11-gpu-init.service` (`active (exited)`), `pvrsrvkm_mt6855.ko`, `/dev/dri/renderD128`, and all `13/13` PVR DDK `1.15` blobs (`mt6855-extract-pvr-ddk.sh --check`: `VERIFY OK`) were healthy.
  - **Forensic check of the earlier `2026-12-15 18:31` `rootfs-sync` cause statement:**
    - *Confirmed by surviving evidence:* `/var/backups/kingkong11-rootfs-sync-issue79/` preserves `kingkong-11-rootfs-sync` sibling outputs (`30-upower.conf`, `kingkong-11-early-setup`, `kingkong-11-deck-{prestart,session,poststart}`) with mtime `2026-12-15 18:31:50.856–.890 CET` (just before commit `0eacc15fc` at `18:31:57 CET`), and pre-fix `b0ef6400d^:Documentation/kingkong-11/kingkong-11-rootfs-sync` wrote `WLR_RENDERER=pixman`, `LIBGL_ALWAYS_SOFTWARE=1`, and `GSK_RENDERER=cairo` to `/etc/systemd/system/deck.service.d/10-kingkong11.conf` without `kingkong11-gpu-init.service` ordering.
    - *Unproven / no longer directly observable:* the exact `kingkong-11-rootfs-sync` invocation log itself (the persistent journal begins at boot `-11` `2026-12-15 19:13:59 CET` and no `/var/log/auth.log` exists) and the `18:31:50` copy of `10-kingkong11.conf` itself (already overwritten at `2026-12-16 09:05:58 CET` when `b0ef6400d` was staged, prior to the `#79` backup at `13:17:52 CET`).
- **Rootfs-sync & live drop-in fix (`b0ef6400d`):**
  - Updated `Documentation/kingkong-11/kingkong-11-rootfs-sync`, `/usr/local/sbin/kingkong-11-rootfs-sync`, and `/etc/systemd/system/deck.service.d/10-kingkong11.conf` to order `deck.service` after `kingkong11-gpu-init.service` (`Wants=` + `After=`), set `WLR_RENDERER=gles2`, `WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128`, `WLR_NO_HARDWARE_CURSORS=1`, `PVR_DDK_ROOT=/opt/pvr-ddk-1.15`, `LD_LIBRARY_PATH=/opt/pvr-ddk-1.15/shim/glibc-gl:/opt/pvr-ddk-1.15/shim:/opt/pvr-ddk-1.15/lib64`, and `VK_ICD_FILENAMES=/opt/pvr-ddk-1.15/shim/pvr_ddk115_icd.json`, and drop `LIBGL_ALWAYS_SOFTWARE=1` and `GSK_RENDERER=cairo`.
  - **Pre-apply isolated smoke test (headless `keel -v`, separate `XDG_RUNTIME_DIR`, prior boot):** without `LD_LIBRARY_PATH`, Mesa fails `DRI2: failed to load driver` on `/dev/dri/renderD128`; with the staged env, `keel` logs `GL renderer: PowerVR B-Series BXM-8-256`, while non-GL session binaries load zero libraries from `/opt/pvr-ddk-1.15/`.
- **Post-reboot live verification & closure (`7.3.8-gbaaaa3604772`, `baaaa3604`, `boot_id 96eb18bf-65a2-4955-a20b-0e0e61f896d4`, `uptime -s 2026-12-16 13:13:36`, read-only live diagnostics — no service restart, no reboot, no synthetic input, no screen capture):**
  - **Template & live drop-in equality + ordering:** `Documentation/kingkong-11/kingkong-11-rootfs-sync` == `/usr/local/sbin/kingkong-11-rootfs-sync` (`19,877 B`, SHA-256 `087b48a90de70448963c234e7075892bd53080e098b09f19afe33e1dfe8c4b29`), and the extracted `10-kingkong11.conf` template == `/etc/systemd/system/deck.service.d/10-kingkong11.conf` (`1,045 B`, SHA-256 `d7bd41aeac239c292190561655064a5dabcf434d8c236d58f3f6f5cf364a5137`). `kingkong11-gpu-init.service` (`Before=deck.service`) ran `13:14:00–13:14:01 CET` (`active (exited)`), followed by `deck.service` `13:14:02–13:14:04 CET` (`active (running)`, Main PID `862`, `NRestarts=0`). Live `/proc/862/environ`, `/proc/862/fd` (`/dev/dri/renderD128`, `/dev/pvr_sync`, `/dev/dma_heap/system`, `/dmabuf:`), and `/proc/862/maps` (`/opt/pvr-ddk-1.15/` GL/EGL/PVR libraries) match the drop-in.
  - **Live `keel` journal & `wayland-info`:** `journalctl -b -t keel` (`13:14:02`) reports `Opening DRM render node '/dev/dri/renderD128' from WLR_RENDER_DRM_DEVICE`, `EGL vendor: Imagination Technologies`, `Creating GLES2 renderer`, `Using OpenGL ES 3.2 build 1.15@6133110`, `GL vendor: Imagination Technologies`, `GL renderer: PowerVR B-Series BXM-8-256`, `GL_EXT_unpack_subimage`. Live `wayland-info` exposes `zwp_linux_dmabuf_v1` v5 (`main device: 0xE280 (/dev/dri/card1 or /dev/dri/renderD128)`, all 16 formats `AB30`/`AR24`/`AB24`/`XR24`/`XB24`/`RG16`/`NV12`/`NV21`/`YV12`/`YU12`/`YUYV`/`NV16`/`IMG2`/`YU24`/`IMG3`/`IMG4` with `LINEAR`/`INVALID`).
  - **`/proc/pvr/status` GPU utilisation > 0% on compositor repaint & motion:**
    - Pure-CPU `wl_shm` compositor repaint probe (`wl_shm_repaint`, zero GPU in client, `1080×2000`, `201` frames / `3505.6 ms` = `57.3 FPS` on `wayland-0`): `/proc/pvr/status` `GPU Utilisation` rose `0%` (`APM=145`, `hw_powered=0`) → **`25%–38%`** (`435→390 MHz`, `hw_powered=1`, `power_on_count=148`, `dvfs_count 17→19`), returning to `0%` (`APM=146`, `hw_powered=0`, `HWR=0`).
    - Zero-copy `pvr-wayland-run glmark2-es2-wayland -b build` (`360×360`, `8,258` frames, `825.9 FPS`, `Score 825`): `GPU Utilisation` `1% → 37%` (`31%–37%`, `480→570 MHz`, `dvfs_count 19→27`), returning to `0%` (`APM=148`, `hw_powered=0`, `power_on_count=power_off_count=150`, `HWR=0`, `Driver/Firmware Status: OK`).
  - **Non-regression (read-only):** `card0-DSI-1` `connected`/`enabled`/`dpms=On` (`1080×2400 @ 60 Hz`) and `card2-SPI-1` `connected`/`enabled` (`360×360 @ 0.008 Hz`); `/sys/class/backlight/lcd-backlight` (`device -> ../../card0-DSI-1`, `type=raw`, `max_brightness=1023`, `bl_power=0`, `brightness=actual_brightness=0` while idle-blanked), `disp_pwm0` bound, `org.gnome.Shell.Brightness` `HasBrightnessControl=true`, `tiny-lcd-backlight` `12/16` (no sysfs brightness write performed under read-only rule); `Chipone ICNL9922C Touchscreen` (`/dev/input/event3`, `online=1 fw_id=0x9965 fw_ver=0x010a irq_count=1030 read_ok=1030 read_err=0`) and `Hynitron CST816x Series Touchscreen` (`/dev/input/event4`) present; `kingkong11-screen-idle.service` `active (running)` (PID `1612`, `NRestarts=0`, `0.0%` CPU, FDs `3..9` on `event0..event6`, `0` deleted FDs, live `63→0→63→0` cycles in boot journal).

---

## 9. Bionic Shim Heap-Allocator Interposition Fix (`#93`, `7.3.8-gbaaaa3604772`, 2026-12-17)

- **Root cause (`PVRSRVFreeAppHintState+0x68` invalid `free()`):**
  - Processes that interpose the global C allocator (such as `/usr/lib/chromium/chromium` exporting PartitionAlloc `malloc`/`calloc`/`realloc`/`free`/`aligned_alloc`/`mallinfo`, or `LD_PRELOAD` allocators) split the heap across [`tools/mt6855-pvr-shim/shim_libc.c`](../../tools/mt6855-pvr-shim/shim_libc.c): `init_bionic_libc_shim()` resolved `bionic_libc_fn_table[]` exclusively via `dlsym(h_libc, ...)` (`libc.so.6`), bypassing global symbol interposition for `malloc`/`calloc`/`realloc`/`free`/`aligned_alloc`/`mallinfo`.
  - Meanwhile, `libc.so.6` functions such as `strdup()` (`__strdup` at `libc.so.6+0xa1d64`: `bl malloc@plt`) allocate through `libc.so.6`'s PLT, which resolves to the host process's interposed `malloc`.
  - During `dlopen("/opt/pvr-ddk-1.15/hw/vulkan.mtk.so", RTLD_NOW | RTLD_DEEPBIND)` (triggered in Chromium's browser process by Mesa `zink_dri.so` / `gbm` probing `libvulkan.so.1` -> `libvulkan_pvr_ddk115.so` `ensure_vkdev` / `vk_icdGetInstanceProcAddr`) or `libIMGegl.so` init: `vulkan.mtk.so`'s constructor queries app hints via `PVRSRVCreateAppHintState` (`libsrv_um.so+0xa0abc`), which `dlopen`s `/vendor/lib64/libmpvr.so` (`LoadAppHintMTK`) and parses its built-in INI rules using `calloc@plt` (glibc via `shim/libc.so`) and `strdup@plt` (host interposed `malloc` via `libc.so.6`). At `vulkan.mtk.so+0x66860` (return `0x66864`), `PVRSRVFreeAppHintState` (`libsrv_um.so+0xa175c`, return `+0x68`) passes the `strdup`-allocated key pointer `[x21]` to `free@plt` -> `shim/libc.so` -> glibc `free()`, aborting/segfaulting on non-glibc heap metadata.
  - **Minimal caller bisection (interposed-allocator C reproducer):** crashes (`EXIT=134`, `free(): invalid size` in `PVRSRVFreeAppHintState+0x68`) with `shim` + `lib64` + `VK_ICD_FILENAMES` (`glibc-gl` is not required for the Vulkan path, and `dlopen("libEGL.so.1")` + `eglInitialize` independently hits the same `PVRSRVFreeAppHintState` mismatch); does not occur when `shim`, `lib64`, or `VK_ICD_FILENAMES` is omitted, or in non-interposing callers (`vulkaninfo --summary`, `vkcube --wsi wayland`).
- **Fix ([`tools/mt6855-pvr-shim/shim_libc.c`](../../tools/mt6855-pvr-shim/shim_libc.c)):**
  - Resolve interposable heap functions (`malloc`, `calloc`, `realloc`, `free`, `aligned_alloc`, `mallinfo`) via `dlopen(NULL, RTLD_LAZY | RTLD_NOLOAD)` (with `dladdr()` self-DSO guard and `real_strcmp` resolved from `h_libc` before populating `bionic_libc_fn_table[]`), avoiding `RTLD_DEEPBIND` self-lookup (`dlsym(RTLD_DEFAULT, ...)` from inside `shim/libc.so` resolved back to `shim/libc.so`'s own `free`). Rebuilt and staged atomically to `/opt/pvr-ddk-1.15/shim/libc.so` (SHA-256 `67121c58…`; previous `/opt/pvr-ddk-1.15/shim` backed up in `/opt/pvr-ddk-1.15/shim.bak-pre93`).
- **Verification & open gap (`#93` stays OPEN):**
  - ✅ Custom-allocator Vulkan & `LD_PRELOAD` reproducers pass `vkEnumerateInstanceExtensionProperties`, `vkCreateInstance`, `vkEnumeratePhysicalDevices`, and `eglInitialize` (`0` non-arena frees; `48/48` `unittest` cases in [test_pvr_shim_alloc.py](tests/test_pvr_shim_alloc.py) pass).
  - ✅ Live deck stack: `vulkaninfo --summary` (`EXIT=0`), `vkcube --wsi wayland --present_mode 2 --c 60` (`EXIT=0`), `glmark2-es2-wayland -b build:duration=2.0` (`627 FPS`, `EXIT=0`), `pvr_3d_test` (`1257.8 FPS`, `gles_rc=0`, `vulkan_rc=0`), `deck.service` `active (running)` (`NRestarts=0`), `/proc/pvr/status` `Driver/Firmware Status: OK`, **`HWR Event Count: 0`**.
  - 🟡 Bounded `OMNIPHA_CHROMIUM_ALLOW_VENDOR_GL=1` Wayland check (`omnipha-browser --temp-profile`, `timeout 5`): Chromium's **browser process no longer crashes** in `PVRSRVFreeAppHintState` (`MESA: error: ZINK: failed to choose pdev`, stays up until `timeout` `EXIT=124`), **but** Chromium's GPU child process still exits with `exit_code=11` on a separate null function pointer call (`chromium+0x3ebc238`, `EGL_DEVICE_EXT` / `eglQueryDisplayAttribEXT`, alongside `undefined symbol: eglQueryDeviceAttribEXT` and `buffer_mtk_init: Failed to get gralloc symbol`). `omnipha-browser`'s Mesa workaround (`4f849ab`) must remain enabled until the GPU child EGL failure is resolved.

---

## 10. `EGL_EXT_device_query` (`eglQueryDeviceAttribEXT`) GPU-Child `exit_code=11` Fix (`#93`, `7.3.8-gbaaaa3604772`, 2026-12-17)

- **Diagnosis (`chromium+0x3ebc238` null function-pointer call):**
  - [`tools/mt6855-pvr-shim/pvr_egl_bridge.c`](../../tools/mt6855-pvr-shim/pvr_egl_bridge.c) (`eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS)`) advertised `EGL_EXT_device_base EGL_EXT_device_enumeration EGL_EXT_device_query EGL_EXT_platform_device`, exporting `eglQueryDevicesEXT`, `eglQueryDeviceStringEXT`, and `eglQueryDisplayAttribEXT`, while omitting `eglQueryDeviceAttribEXT`.
  - Vendor `libEGL_mtk.so` exports only the 45 core EGL 1.5 symbols, and `libIMGegl.so` (`IMGeglGetProcAddress`) exports none of `EGL_EXT_device_*`, `EGL_MESA_image_dma_buf_export`, `eglSwapBuffersWithDamage*`, `EGL_KHR_stream*`, or `EGL_KHR_debug`.
  - Disassembly of `/usr/lib/chromium/chromium` (`0x3ebc218..0x3ebc254`) and `eglGetProcAddress` tracing showed ANGLE/EGL extension initialization checks `"EGL_EXT_device_query"` in `EGL_EXTENSIONS` (`0x3ebc218`), then resolves `eglQueryDeviceAttribEXT` before `eglQueryDeviceStringEXT` and `eglQueryDisplayAttribEXT`. Because `eglGetProcAddress("eglQueryDeviceAttribEXT")` and `dlsym(..., "eglQueryDeviceAttribEXT")` returned `NULL`, binding aborted before populating `eglQueryDisplayAttribEXT`, leaving slot `[x9, #0x158]` `NULL` at `0x3ebc238` (`blr x8` with `w1 = 0x322c` `EGL_DEVICE_EXT`) → SIGSEGV (`exit_code=11`).
  - Separately, `[alog/6 IMGDLSYM] phdr_callback: Rejecting - symtab ... in no sections in "/opt/pvr-ddk-1.15/hw/gralloc.rogue.so"` / `buffer_mtk_init: Failed to get gralloc symbol` originates inside closed `gralloc.rogue.so` and is non-fatal (also seen on working `glmark2-es2-wayland` and minimal `egl_probe`).
- **Fix ([`tools/mt6855-pvr-shim/pvr_egl_bridge.c`](../../tools/mt6855-pvr-shim/pvr_egl_bridge.c)):**
  - Exported `eglQueryDeviceAttribEXT()` (returning `EGL_FALSE` safely since the render-node device sentinel has no DRM master FD or integer device attributes) and registered `"eglQueryDeviceAttribEXT"` in `eglGetProcAddress()`. Rebuilt and atomically installed `/opt/pvr-ddk-1.15/shim/glibc-gl/libEGL.so.1` (SHA-256 `7e800803…`; pre-`#93` backup preserved in `/opt/pvr-ddk-1.15/shim.bak-pre93/glibc-gl/libEGL.so.1`, `1518f2da…`).
- **Verification & remaining open gap (`#93` stays OPEN):**
  - ✅ [test_pvr_egl_device_query.py](tests/test_pvr_egl_device_query.py) + full suite `python3 -B -m unittest discover -s Documentation/kingkong-11/tests -p 'test_*.py' -v`: **`50/50` passed** (`14.039 s`), verifying `dlopen("libEGL.so.1")`, `eglGetProcAddress`/`dlsym` for all 4 `EGL_EXT_device_*` entry points, and `eglQueryDeviceAttribEXT` / `eglQueryDisplayAttribEXT(EGL_DEVICE_EXT)` behavior.
  - ✅ Live deck stack: `vulkaninfo --summary` (`EXIT=0`, `PowerVR BXM-8-256`), `vkcube --wsi wayland --present_mode 2 --c 60` (`EXIT=0`), `glmark2-es2-wayland -b build:duration=2.0` (`634 FPS`, Score `633`, `EXIT=0`), `deck.service` `active`/`running` (`NRestarts=0`), `/proc/pvr/status` `Driver/Firmware Status: OK`, **`HWR Event Count: 0`**.
  - 🟡 Bounded `OMNIPHA_CHROMIUM_ALLOW_VENDOR_GL=1` Wayland check (`omnipha-browser --temp-profile`, `timeout 10`): **before**, GPU child died 3× with `exit_code=11` (SIGSEGV at `0x3ebc238`) without calling `eglQueryDisplayAttribEXT`; **after**, `exit_code=11` is **eliminated**, `eglQueryDisplayAttribEXT(0x1, EGL_DEVICE_EXT)` and `eglQueryDeviceStringEXT` execute cleanly, and GPU child reaches Viz `SharedImageFactory` before failing on an independent `libgbm` render-node dumb-buffer limitation (`KMS: DRM_IOCTL_MODE_CREATE_DUMB failed: Permission denied` → `gbm_pixmap_wayland.cc:104 Cannot create bo` → `exit_code=8704`). `omnipha-browser` Mesa workaround (`4f849ab`) stays enabled; `#93` stays OPEN.

---

## 11. Chromium Wayland `libgbm` / Render-Node Audit — Research-Only Negative Result (`#93`, 2026-12-17)

- **Bounded Chromium Wayland reproduction & `libgbm` call trace (`chromium 156.0.8078.129-1`, `OMNIPHA_CHROMIUM_ALLOW_VENDOR_GL=1`, `--temp-profile`, `--remote-debugging-port=0`, `timeout 8`):**
  - Browser & GPU child pick `/dev/dri/renderD128` (`drm_render_node_path_finder.cc:178`: `Preferred drm_render_node not found, picking pvr`).
  - `LD_PRELOAD` `gbm_*` tracing on `libgbm1:arm64 26.2.8-2` shows: `gbm_create_device(fd=16)` succeeds via `dri_gbm.so` (`MESA: error: ZINK: failed to choose pdev` → `kms_swrast` fallback), `gbm_device_is_format_supported(dev, 0x34324241 /* AB24 */, 0x1 /* GBM_BO_USE_SCANOUT */)` returns `1`, and then `gbm_bo_create_with_modifiers(1x1, AB24, {0, DRM_FORMAT_MOD_INVALID})` and `gbm_bo_create(524x360, AB24, flags=0x5 / 0x0)` both fail with `KMS: DRM_IOCTL_MODE_CREATE_DUMB failed: Permission denied` (`errno=13 EACCES`), triggering `gbm_pixmap_wayland.cc:104 Cannot create bo with format=RGBA_8888 and usage=Scanout|Rendering|Texturing` → `SharedImageFactory::CreateSharedImage` failure → GPU child `exit_code=8704` (3×).
- **Upstream Mesa `26.2.8` & Chromium source audit:**
  - **Mesa `libgbm` (`26.2.8`):** `src/gbm/main/backend.c:146-165` (`_gbm_create_device`) calls `drmGetVersion(fd)` (`"pvr"` on `/dev/dri/renderD128`) and tries `load_backend_by_name("pvr", fd, false)` (`src/loader/loader.c:867-922`, `GBM_BACKENDS_PATH` / `/usr/lib/aarch64-linux-gnu/gbm/pvr_gbm.so`, symbol `gbmint_get_backend` per `src/gbm/main/gbm_backend_abi.h:75-306`). With no `pvr_gbm.so` installed (only `dri_gbm.so` exists), `backend.c:164` falls back to `dri_gbm.so`: `src/gbm/backends/dri/gbm_dri.c:284-321,1227-1244` tries `zink` then `kms_swrast`, where `!dri->has_dmabuf_export` routes `gbm_dri_bo_create()` (`gbm_dri.c:902-903`) to `create_dumb()` (`gbm_dri.c:828-883`, `DRM_IOCTL_MODE_CREATE_DUMB` at `:857`). Separately, `src/gbm/main/gbm.c:518-520` (`gbm_bo_create_with_modifiers`) forces `flags |= GBM_BO_USE_SCANOUT` whenever `backend_version >= 1`.
  - **Chromium (`nm -D /usr/lib/chromium/chromium`):** Imports `gbm_create_device`, `gbm_device_destroy`, `gbm_device_get_fd`, `gbm_device_is_format_supported`, `gbm_bo_create`, `gbm_bo_create_with_modifiers`, `gbm_bo_import`, `gbm_bo_destroy`, `gbm_bo_get_device`, `gbm_bo_get_width`, `gbm_bo_get_height`, `gbm_bo_get_handle`, `gbm_bo_get_handle_for_plane`, `gbm_bo_get_fd_for_plane` (weak, falling back to `drmPrimeHandleToFD` in `ui/gfx/linux/gbm_wrapper.cc:81-115`), `gbm_bo_get_plane_count`, `gbm_bo_get_stride_for_plane`, `gbm_bo_get_offset`, `gbm_bo_get_modifier`, `gbm_bo_map`, `gbm_bo_unmap`. Crucially, `gbm_wrapper.cc:537-543` (`GetSupportedGbmFlags()`) queries **only** `GBM_BO_USE_SCANOUT`, and `ui/ozone/platform/wayland/gpu/wayland_surface_factory.cc:150-156,264-278,309-319` requires a non-null `gbm_device` with `CanCreateBufferForFormat()` for hardware `GbmSurfacelessWayland` / `NativePixmap` rendering (`NativePixmapEGLBinding::InitializeFromNativePixmap`, `ui/ozone/common/native_pixmap_egl_binding.cc:108-279`, via `eglCreateImageKHR(EGL_LINUX_DMA_BUF_EXT)`). When `gbm_create_device` returns `NULL`, `wayland_buffer_manager_gpu.cc:456` logs `Failed to initialize drm render node handle` and WebGL loses context (`CONTEXT_LOST_WEBGL`).
- **Missing vendor/kernel interfaces (why a `/dev/dma_heap/system` `pvr_gbm.so` shim is NOT implemented):**
  1. **No vendor GBM/DRI backend:** `/opt/pvr-ddk-1.15` ships no `pvr_gbm.so` or `pvr_dri.so` (and Mesa `pvr` Volcanic lacks DDK `1.15` bridge + Volcanic compiler/CSB/Vulkan support, §5).
  2. **Import-only EGL DMA-BUF API & no layout/size query:** `libIMGegl.so` (`1.15@6133110`) exports `EGL_EXT_image_dma_buf_import` + `EGL_EXT_image_dma_buf_import_modifiers` (`eglQueryDmaBufFormatsEXT` returns 16 formats; `eglQueryDmaBufModifiersEXT` returns `DRM_FORMAT_MOD_LINEAR` `0x0`, `external_only=0` for `AB30`/`AR24`/`AB24`/`XR24`/`XB24`/`RG16`), but **omits** `EGL_MESA_image_dma_buf_export` (`eglExportDMABUFImageQueryMESA == NULL`, `eglExportDMABUFImageMESA == NULL`) and `EGL_KHR_platform_gbm` / `EGL_MESA_platform_gbm`, and provides no query for GPU-required stride alignment, height alignment, plane offsets, or byte sizes.
  3. **No usable headered allocation HAL:** `gralloc.rogue.so` (`HMI`, `tag=0x48574d54`, `api=0x100`) is an opaque Android `gralloc1` HAL with zero headers in `/opt/pvr-ddk-1.15`, stubbed `libgralloc_extra.so` (`ge_alloc() == -1` in `tools/mt6855-pvr-shim/shim_android.c:208-213`), and `IMGDLSYM` symtab rejection (`buffer_mtk_init: Failed to get gralloc symbol`). `libsrv_um.so` (`PVRSRVAllocExportableDeviceMemMIW` / `PVRSRVDMABufExportDevMem`) likewise ships no public DDK `1.15` headers.
  4. **Render-only kernel node without BO creation or KMS scanout:** `pvrsrvkm_mt6855.ko` (`/dev/dri/renderD128`, `scripts/build-mt6855-gpu.sh:231-252`) sets `.driver_features = DRIVER_RENDER | DRIVER_GEM` with `pvr_gem_prime_import_sg_table` (verified live: `/dev/dma_heap/system` `DMA_HEAP_IOCTL_ALLOC` → `DRM_IOCTL_PRIME_FD_TO_HANDLE` `handle=1` → `DRM_IOCTL_PRIME_HANDLE_TO_FD` succeeds), but has **no** GEM BO-create ioctl / `.dumb_create` and **no** `DRIVER_MODESET` (`DRM_IOCTL_MODE_CREATE_DUMB` returns `-EACCES`). Rejecting `GBM_BO_USE_SCANOUT` on a render-only node makes `gbm_wrapper.cc:538` return `0`; fabricating strides/sizes over `/dev/dma_heap/system` and claiming KMS scanout on `renderD128` would violate graphics ABI ownership.
- **Verification & workaround status (`#93` stays OPEN):**
  - ✅ [test_pvr_gbm_audit.py](tests/test_pvr_gbm_audit.py) verifies the live `libIMGegl.so` extension/proc boundary, `/dev/dri/renderD128` PRIME round-trip vs `CREATE_DUMB` `EACCES`, and Mesa `libgbm.so.1` fallback `EACCES`, alongside the full `87/87` host test suite.
  - **Keep the `omnipha-browser` Mesa workaround (`4f849ab`) enabled; `#93` stays OPEN** until either a compliant Volcanic/DDK GBM+BO-allocation interface exists (long-term upstream Mesa `pvr` + mainline `powervr.ko`, §5) or Chromium Wayland supports non-`SCANOUT`/non-GBM EGL presentation.

---

## 12. Minimal `pvr_gbm.so` Backend & Chromium GPU-Sandbox `/dev/pvr_sync` Fix (`#93`, `7.3.8-g7422c739310e`, 2027-01-01)

- **Root owner of `DRM_IOCTL_MODE_CREATE_DUMB` `EACCES` (minimal C reproducer + `strace`):**
  - Minimal C caller opening `/dev/dri/renderD128`, calling `gbm_create_device()` and `gbm_bo_create(64, 64, AR24, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING)` under Debian `libgbm1 26.3.2-2` logs `openat("/usr/lib/aarch64-linux-gnu/gbm/pvr_gbm.so") = -1 ENOENT`, falls back to `dri_gbm.so` (`backend=drm`), and fails at `ioctl(5, DRM_IOCTL_MODE_CREATE_DUMB, ...) = -1 EACCES`.
  - Root owner: Linux DRM core (`drivers/gpu/drm/drm_ioctl.c:628-630,708`) marks `DRM_IOCTL_MODE_CREATE_DUMB` with flags `0` (no `DRM_RENDER_ALLOW`), so render clients always get `-EACCES` before the driver is invoked. On primary node `/dev/dri/card1` (`pvrsrvkm`), the same ioctl reaches the driver and returns `-ENOSYS` (`pvrsrvkm_mt6855.ko` sets `DRIVER_RENDER | DRIVER_GEM` with no `DRIVER_MODESET` or `.dumb_create`). Mesa `libgbm1` lacks `pvr_gbm.so`, and `/opt/pvr-ddk-1.15` ships none.
  - Note on the 2027-01-01 `chromium-cdp.service` repro: `systemctl --user show-environment` exports `LD_LIBRARY_PATH=/opt/pvr-ddk-1.15/shim/...` and `VK_ICD_FILENAMES=...`, so that unit inherited the vendor EGL/Vulkan shim (matching its `[alog/6 IMGSRV]` log lines). Plain `/usr/bin/chromium` launched with `LD_LIBRARY_PATH`/`VK_ICD_FILENAMES` unset runs on Mesa `llvmpipe` (software only, `WebGL: Disabled`, no `CREATE_DUMB` `EACCES`).
- **Evaluation of allocation options (measured, not guessed):**
  1. **Option 3a (`--render-node-override=/dev/dri/card0`):** `card0` (`mediatek-drm`, `root:video 0660`) has `DUMB_BUFFER=1`, `PRIME=3`, and imports cleanly into `renderD128` and `libIMGegl.so` (even odd `13×17` and `1080×2400`). Chromium rendered real hardware WebGL (`ANGLE ... PowerVR B-Series BXM-8-256`) with zero `CREATE_DUMB` errors. **Rejected as primary fix:** `card0` uses `DRM_GEM_DMA_DRIVER_OPS` (physically contiguous CMA); live `CmaFree` is only `14–29 MiB` of `397,312 kB` (3rd `1080×2400` dumb buffer fails `-ENOMEM`; dropped to `9.7 MiB` during Chromium 3-canvas test) and requires group `video`.
  2. **Option 3c (Chromium flags):** `--disable-gpu-memory-buffer-compositor-resources --disable-gpu-memory-buffer-video-frames` and `--use-gl=angle --use-angle=gles` both still hit `CREATE_DUMB` `EACCES` → `gbm_pixmap_wayland.cc:104` → `exit_code=8704`.
  3. **Option 3b (selected) — [`tools/mt6855-pvr-shim/pvr_gbm.c`](../../tools/mt6855-pvr-shim/pvr_gbm.c):** Minimal Mesa `GBM_BACKEND_ABI_VERSION == 1` backend for driver `"pvr"` backed by `/dev/dma_heap/system` (`root:render 0660`, non-CMA system RAM, matching `renderD128` ownership and `pvr_egl_bridge.c` / `pvr_vk_icd.c` 64-byte-aligned linear layout). Exposes only the 6 non-external-only packed RGB formats from `libIMGegl.so` (`AB30`, `AR24`, `AB24`, `XR24`, `XB24`, `RG16`) with `DRM_FORMAT_MOD_LINEAR` (`0x0`), rejects `GBM_BO_USE_PROTECTED` and non-linear modifiers, caches `heap_fd` in `create_device()` so allocations work inside Chromium's GPU sandbox, imports a real `pvr` GEM handle via `PRIME_FD_TO_HANDLE`, and implements `bo_map`/`bo_unmap` (`DMA_BUF_IOCTL_SYNC`), `bo_write`, and `bo_import` (`FD`/`FD_MODIFIER`). Pure `libc.so.6` dependency (zero vendor blobs). Built by `tools/mt6855-pvr-shim/build.sh` and installed to `/opt/pvr-ddk-1.15/shim/gbm/pvr_gbm.so` and `/usr/lib/aarch64-linux-gnu/gbm/pvr_gbm.so` (SHA-256 `11186dba…`). *Caveat:* scatter-gather `/dev/dma_heap/system` BOs are rejected by `card0` (`-EIO` on direct KMS PRIME import), so `keel` composites them via GLES2 on `renderD128` (same as `glmark2-es2-wayland` and `vkcube --wsi wayland`).
- **Second fix uncovered during `example.com` screenshot testing — `/dev/pvr_sync` GPU sandbox (`exit_code=5`):**
  - Inside Chromium's sandboxed `--type=gpu-process`, `eglQueryString(dpy, EGL_EXTENSIONS)` runs before `InitializeSandbox()` (`seccomp=0`, `open("/dev/pvr_sync")` succeeds), whereas `libsrv_um.so` (`0xabd58` `PVRFDSyncOpen`) lazily opens `/dev/pvr_sync` on the first `EGL_ANDROID_native_fence_sync` fence after seccomp activates and fails with `Permission denied` → `eglDupNativeFenceFDANDROID` returns `-1` → GPU child `exit_code=5`. Disappeared with diagnostic `--disable-gpu-sandbox`.
  - `/usr/bin/keel` uses `EGL_ANDROID_native_fence_sync` (`eglDupNativeFenceFDANDROID`), so it must not be stripped globally. [`tools/mt6855-pvr-shim/pvr_egl_bridge.c`](../../tools/mt6855-pvr-shim/pvr_egl_bridge.c) now hides `EGL_ANDROID_native_fence_sync` only for sandboxed Chromium `--type=gpu-process` (or when `PVR_DISABLE_NATIVE_FENCE_SYNC` overrides it), keeping `keel` and all unsandboxed callers unchanged while keeping Chromium's GPU sandbox enabled. Previous `libEGL.so.1` backed up at `/opt/pvr-ddk-1.15/shim.bak-20270101/glibc-gl/libEGL.so.1` (`7e800803…`); installed SHA-256 `96060a56…`.
- **Verified before / after (`7.3.8-g7422c739310e`, `dec2b9ed8`, 2027-01-01, no `GBM_BACKENDS_PATH`, no `LD_PRELOAD`, no `--render-node-override`, no `--disable-gpu-sandbox`):**
  - Minimal C reproducer: `renderD128` `backend=drm CREATE_DUMB EACCES` → `backend=pvr gbm_bo_create OK: stride=256`; `card0` stays `backend=drm`.
  - `omnipha-browser` (`OMNIPHA_CHROMIUM_ALLOW_VENDOR_GL=1`, `--temp-profile`, `https://example.com/`, separate CDP port): before `CREATE_DUMB` `EACCES` + `gbm_pixmap_wayland.cc:104` + `exit_code=8704`; after `gpu_errors=0`, `screenshot=31190B`, `webgl2=true`, `ANGLE (Imagination Technologies, PowerVR B-Series BXM-8-256, OpenGL ES 3.2)`, `px=[51,153,204,255]`, `err=0`, `chrome://gpu` hardware accelerated for Canvas/Compositing/OpenGL/Rasterization/WebGL/WebGPU.
  - Plain `/usr/bin/chromium --ozone-platform=wayland --temp-profile` with deck env: identical pass (`gpu_errors=0`, `webgl2=true`, `PowerVR B-Series BXM-8-256`). Without deck env: pure Mesa `llvmpipe` (`webgl=NO_WEBGL`, `gpu_errors=0`).
  - Live stack non-regression: `vulkaninfo --summary` (`PowerVR BXM-8-256`, `1.1.170`), `vkcube --wsi wayland --present_mode 2 --c 60` OK, `glmark2-es2-wayland -b build:duration=2.0` `627 FPS` (`Score 626`), `/proc/pvr/status` `Driver/Firmware Status: OK`, **`HWR Event Count: 0`**, `deck.service` `active` (`MainPID=1002`, `NRestarts=0`), `chromium-cdp.service` untouched (`active`, `MainPID=1211302`, `NRestarts=0`).
  - Regression tests: [test_pvr_gbm_backend.py](tests/test_pvr_gbm_backend.py) + updated [test_pvr_gbm_audit.py](tests/test_pvr_gbm_audit.py) + `test_pvr_shim_alloc.py` + `test_pvr_egl_device_query.py`: `10/10 OK` (`14.858 s`).
- **Closeout in `omnipha/deck` (`0c0a1b4`, `1e9554d`, 2027-01-01):**
  - Dropped the `4f849ab` Mesa workaround in `omnipha/deck` `contrib/console-ui/chromium/omnipha-browser` (`0c0a1b4`): vendor PowerVR GL/Vulkan stays enabled by default when `/opt/pvr-ddk-*/shim/gbm/pvr_gbm.so` is present; `OMNIPHA_CHROMIUM_FORCE_MESA=1` opts out to Mesa; `OMNIPHA_CHROMIUM_ALLOW_VENDOR_GL` stays accepted as a no-op alias; missing `pvr_gbm.so` falls back to Mesa with 1 stderr line; `test-vendor-gl-env.sh` `10/10 PASS`.
  - Extended `omnipha_reclaim_stale_singleton_lock()` in `omnipha-browser-seat.sh` (`1e9554d`; prior `816c97d` checked `kill -0` only) to also reclaim `SingletonLock`/`SingletonCookie`/`SingletonSocket` when the `<host>-<pid>` hostname differs from `uname -n` (including reused live PIDs after hostname change `#121`); `test-singleton-lock.sh` `27/27 PASS`.
  - Installed `/usr/local/bin/omnipha-browser` (`4c8e76ab…`) and `/usr/local/libexec/omnipha-browser-seat.sh` (`157fd793…`, backups in `/var/backups/omnipha-browser-issue93-20270101/`). Live default `omnipha-browser --temp-profile` (no `ALLOW_VENDOR_GL`, `timeout 15`, deck Wayland env, CDP port `9233`, `https://example.com/`): `gpu_errors=0`, `screenshot=31190B`, `webgl2=true`, `ANGLE (Imagination Technologies, PowerVR B-Series BXM-8-256, OpenGL ES 3.2)`, `px=[51,153,204,255]`, `err=0`, `/proc/pvr/status` `Driver/Firmware Status: OK`, `Server Errors: 0`, **`HWR Event Count: 0`**, `deck.service` (`MainPID=1002` system / `1158` user, `NRestarts=0`) and `chromium-cdp.service` (`MainPID=1211302`, `NRestarts=0`) untouched.
  - `chromium-cdp.service` was not restarted; it picks up installed `pvr_gbm.so` + `libEGL.so.1` on its next natural restart.

---

## 13. `llama.cpp` Vulkan Local Embeddings Probe — Blocked on CDM HWR (`#122`, `7.3.8-g7422c739310e`, 2027-01-01)

- **Root cause of `llama-server --list-devices` returning `(none)`:**
  - `/home/user/.openclaw/tools/llama.cpp/b10809/linux-arm64/llama-server` (`0.4.0-dev`, build `10809`, commit `5266f24da`) ships CPU + RPC backends only (`libggml-cpu-*.so`, `libggml-rpc.so`; no `libggml-vulkan.so`), so `--list-devices` prints `(none)` both raw and with the deck PVR env.
  - `openclaw-gateway.service` (`MainPID=1169180`) and both live `llama-server` children (`1396401`, `1396423`) already inherit `LD_LIBRARY_PATH=/opt/pvr-ddk-1.15/shim/glibc-gl:/opt/pvr-ddk-1.15/shim:/opt/pvr-ddk-1.15/lib64`, `PVR_DDK_ROOT=/opt/pvr-ddk-1.15`, and `VK_ICD_FILENAMES=/opt/pvr-ddk-1.15/shim/pvr_ddk115_icd.json` from `systemctl --user show-environment`.
- **Upstream `b10809` arm64 Vulkan release (`llama-b10809-bin-ubuntu-vulkan-arm64.tar.gz`, SHA-256 `fc6cd3084aea0f63244a8a29231a8499642a0235958619cb80c3eedc0629fbaf`, staged at `/home/user/.local/opt/llama-cpp-vulkan-b10809/`):**
  - `--list-devices` without PVR env: `(none)` (CPU fallback); with PVR env: `Vulkan0: PowerVR BXM-8-256 (15568 MiB, 15568 MiB free)`.
  - Loading `embeddinggemma-300m-qat-Q8_0.gguf` fails with `ggml_vulkan: Error: Shared memory size too small for matrix multiplication.` (`rc=-11`).
- **Two Vulkan 1.1 bugs fixed in `ggml-vulkan.cpp` ([`0001-ggml-vulkan-vk11-khr-features.patch`](../../tools/mt6855-llama-vulkan/0001-ggml-vulkan-vk11-khr-features.patch), built via [`scripts/build-mt6855-llama-vulkan.sh`](../../scripts/build-mt6855-llama-vulkan.sh), `libggml-vulkan.so` SHA-256 `129093a7…`):**
  1. `ggml-vulkan.cpp` chains Vulkan 1.2 structs (`VkPhysicalDeviceVulkan11{Features,Properties}`, `VkPhysicalDeviceVulkan12{Features,Properties}`), ignored by Vulkan `1.1.170` (`vk12: fp16=0 int8=0 s8=0 bda=0 vmm=0` vs `khr: fp16=1 int8=1 s16=1 u16=1 s8=1 u8=1 bda=1 vmm=1 vmm_ds=1`). With `fp16=0`, `load_bufs` doubles to `8,448 B`, so `IQ2_S` (`lut_size=8,192 B`) sums to `16,640 B > 16,384 B` (`maxComputeSharedMemorySize`). Chaining `16bit_storage`/`shader_float16_int8`/`timeline_semaphore` KHR structs + `VkPhysicalDeviceSubgroupProperties` when `apiVersion < VK_API_VERSION_1_2` clears the error and offloads `25/25` layers (`103.13 MiB` model + `55 MiB` compute on `Vulkan0`; `204 MiB` `token_embd.weight` stays on `CPU_REPACK` due to `maxStorageBufferRange=128 MiB`).
  2. `ggml_backend_vk_device_event_synchronize()` calls `vkWaitSemaphores` via `vulkan.hpp`'s dynamic dispatcher; Khronos loader `1.4.363` returns a non-NULL trampoline that jumps to `NULL` on Vulkan 1.1 (`SIG=11 pc=(nil) lr=libggml-vulkan.so+0x2265c4`), while `vkWaitSemaphoresKHR` is valid. Gating on `apiVersion >= VK_API_VERSION_1_2` and dispatching `vkWaitSemaphoresKHR` reaches `model loaded` (`ready in 7.127s`).
- **Hard blocker — CDM `Guilty Lockup` HWR resets on DDK `1.15@6133110`:**
  - Submitting `ggml-vulkan` compute (`CDM`) work triggers a flood of PowerVR `Guilty Lockup` HWR resets (`HWR Event Count: 0 → 46`, `CRR Event Count: 0 → 2`, `Server Errors: 0 → 1`, `CyclesElapsed = 43M–68M`, ~93–150 ms apart; `PVRSRVDebugRequest` warning in `pvr_device_wdg`; `_CleanupThreadPurgeConnectionData` retry limit hit).
  - `Recovery 1` blamed `keel` (`PID 1002`, `Guilty Overrun` + `Innocent Lockup` on `llama-server`); `deck.service` hit `SIGSEGV` twice (`21:39:42`, `21:39:57`) and systemd restarted it (`NRestarts=2`, `MainPID=1414489`; `chromium-cdp.service` restarted to `MainPID=1415012`). Desktop, `vulkaninfo`, and `openclaw-gateway.service` (`{"ok":true,"status":"live"}`) recovered cleanly with `GPU Utilisation: 0%` afterwards.
  - Timing & accuracy (`embeddinggemma-300m-qat-Q8_0.gguf`, CPU `b10809` vs GPU `b10809` patched):
    - CPU `"hello world test"` (5 tok): **`26.5 ms`**; single 39 tok cold **`162.2 ms`**, warm median (5×) **`125.1 ms`** (`94.7–149.7 ms`); batch(4) 120 tok **`428.1 ms`**; ready **`1.77 s`**, `HWR=0`.
    - GPU `"hello world test"` (5 tok, `GGML_VK_DISABLE_ASYNC=1 GGML_VK_SERIALIZE_SUBMISSIONS=1`): **`2,403 ms`** (**91× slower**), corrupted vector (5-elem cosine **`0.777338`**, max abs diff **`0.051234`** vs CPU); ready **`7.13 s`**, `HWR +10` on that single request.
- **Decision (`#122` stays OPEN):** `openclaw.json` left untouched on CPU `llama-server` (`models.providers.llama-cpp.localService.command`). Safe non-CDM test added: [test_llama_vulkan_pvr.py](tests/test_llama_vulkan_pvr.py).

## 14. PowerVR CDM HWR Root Cause, `ggml-vulkan` Fix & Opt-In Result (`#122`, 2027-01-01)

- **Measured on:** `mb017` (`KINGKONG_11`), `7.3.8-g7422c739310e`, start commit `9bddb5a20`, DDK `1.15@6133110` (Vulkan `1.1.170`), `pvr_vk_icd.c` unchanged (direct HAL identical).
- **Standalone CDM bisector ([`pvr_cdm_runner.c`](tests/pvr_cdm_runner.c), [`pvr_cdm_bisect.py`](tests/pvr_cdm_bisect.py)):**
  - `42/42` basic compute variants pass (`dHWR=0`, ~`0.8 ms`): `noop`, `write42` (ICD + direct HAL), `local_size_x=1..512`, `memType 0/1/2`, `fence`/`queue`/`device`/`timeline`, `queue_idx=1`, `gx=16384`, push constants, `16` dispatches ± barrier, `32` submits, `shmem` up to `16,384 B`, subgroup ops, `fp16`, `int8`, `128 MiB` buffer.
  - `spin_16M_iters` runs **`1,180.45 ms`** with `dHWR=0`; overlapping `q0`/`q1` and timeline-chained `32`-submit tests run `dHWR=0` (not a simple watchdog timeout or ICD-shim bug).
  - **Driver bug confirmed:** `subgroupAdd(1u)` with `local_size_x = 16/32/64/96` (`< subgroupSize=128`) returns **`128`** (inactive lanes unmasked).
- **Four root causes isolated in `ggml-vulkan` on PowerVR DDK `1.15@6133110`:**
  1. `support_async=true`: `dHWR=185`, `cos=0.728907` (identical dual-queue and single-queue). `GGML_VK_DISABLE_ASYNC=1` alone yields `dHWR=0`, `cos=0.999924`, `warm=387.6 ms` (`-23%` vs `SERIALIZE_SUBMISSIONS=1`).
  2. `subgroup_*` enabled (`subgroupSize=128`): `sg_sync_mn32` `dHWR=9`, `cos=0.799692`, `warm=1,566.7 ms` vs `nosg_sync_mn100` `dHWR=0`, `cos=0.999924`, `warm=492.8 ms` (`3.2×` faster). Forcing `subgroup_size=64/32` slows `S1` `4.3×`/`25.6×` (`19,069 ms` at `32`); keep `subgroup_size=128` with ops disabled.
  3. `f16acc` accumulator in `matmul_q8_0_f32_f16acc_aligned_{s,m}`: `S1..S19` drop from `cos=0.9999` to `0.970549–0.987210`.
  4. `m`/`l` matmul tiles (`mm_warp_8=128`): `S19` hits `11.6 s` cold lazy compile + `7.3 s` warm runtime on `matmul_q8_0_f32_f16acc_aligned_m` vs `0.36 s` warm on `s`-tile.
- **Fix ([`0001-ggml-vulkan-vk11-khr-features.patch`](../../tools/mt6855-llama-vulkan/0001-ggml-vulkan-vk11-khr-features.patch), `libggml-vulkan.so` SHA-256 `34d4e138f5fd82e7bbc34fe88854e0f76fd8a829c1196bce9938c654973a943a`, `56,392,784 B`):**
  - Gate on `VK_VENDOR_ID_IMAGINATION (0x1010) && apiVersion < VK_API_VERSION_1_2`: `support_async=false`, disable `subgroup_*` (keep `subgroup_size=128`), `force_f32acc=true` (keep `device->fp16=true` for `IQ2_S` shmem), disable `mul_mat_{m,l}` / `mul_mat_id_{m,l}` (`s`-tile only). Optional env overrides: `GGML_VK_DISABLE_SUBGROUPS`, `GGML_VK_FORCE_F32ACC`, `GGML_VK_FORCE_MM_S`.
- **20-string + batch(4) acceptance ([`test_llama_vulkan_embeddings.py`](tests/test_llama_vulkan_embeddings.py), `embeddinggemma-300m-qat-Q8_0.gguf`, `-t 2`, `-c 512`, zero extra env vars):**

| Backend | Ready | Cold (S0) | Warm med (19×) | Range (warm) | Batch(4) | `dHWR/dCRR/dERR` |
|---|---:|---:|---:|---:|---:|---:|
| CPU `b10809` (`fa=auto`) | `1.82 s` | `37.7 ms` | **`53.2 ms`** | `22.6–124.4 ms` | **`275.6 ms`** | `0/0/0` |
| CPU `b10809` (`fa=off`) | `1.77 s` | `36.8 ms` | **`53.1 ms`** | `22.7–124.5 ms` | **`274.8 ms`** | `0/0/0` |
| GPU fixed (`-ngl 99`) | `5.07 s` | `1,028.3 ms` | `289.7 ms` (`5.45×`) | `278.9–809.8 ms` | `1,223.8 ms` (`4.44×`) | **`0/0/0`** |

- **Cosine (768-dim, all finite, norm `1.000000`):** vs CPU `fa=off`: **`0.999841–0.999948`** (med **`0.999912`**, max abs diff **`0.002672`**, **20/20 `> 0.999`**). vs CPU `fa=auto`: `0.998577–0.999947` (med `0.999914`; `S2` `0.998577` matches `cpu_fa_off` vs `cpu_fa_auto` `0.998527`). `S19` (260 chars): `19,642 ms → 583.4 ms` (**`33.7×` speedup**).
- **Note (partial `-ngl`):** `-ngl 1/12/20/24` gives `cos=0.454–0.832` on `S2`; use `-ngl 99` (full offload) for the opt-in GPU path.
- **Decision:** HWR bug fixed and acceptance met; GPU remains `4.44–5.45×` slower than CPU, so OpenClaw keeps CPU `llama-server` as default and patched Vulkan `llama-server` stays opt-in under `/home/user/.local/opt/llama-cpp-vulkan-b10809/`.

## 15. Per-Op Profiling, Anomaly Root Causes & `BK=8` Matmul Optimization (`#122`, 2027-01-02)

- **Measured on:** `mb017` (`KINGKONG_11`), `7.3.8-g7422c739310e`, start commit `f581a8947`, DDK `1.15@6133110` (Vulkan `1.1.170`), `embeddinggemma-300m-qat-Q8_0.gguf` (`-t 4`, `-c 512`, `-ngl 99`, `-fa off`).
- **Why `GGML_VK_PERF_LOGGER=1` segfaulted:** `vulkaninfo` reports `timestampComputeAndGraphics=false`, `timestampPeriod=0`, `timestampValidBits=0`. Guarded `vk_perf_logger_enabled` on compute timestamp support (returns HTTP `200`, `rc=0`, `dHWR/dCRR/dERR=0/0/0`).
- **Per-op profile (CPU wall-clock per-node submit/wait, `~0.4 ms/node` barrier overhead; `compile_profile`):**
  - **Bench warm `287 ms` vs single-request `~600 ms` floor explained:** `n=12..25` fits in 1 `BN=32` tile (`~287 ms` warm); `n=15` on a fresh server paid `245 ms` lazy compile (`matmul_q8_0_f32_aligned_s` `136.3 ms` + `matmul_f32_f16_aligned_s` `108.2 ms`) plus `~317 ms` exec; `n=48..63` uses 2 `BN=32` tiles (`~580–608 ms`), `n=152` uses 5 tiles (`~1,519 ms`), `n=302` uses 10 tiles (`~3,146 ms`).
  - **`S18` (11 chars, `4` tok, `819.9 ms`) & `S0` (5 tok, `1,030.7 ms`) outliers explained:** `mul_mat_vec_max_cols=8` routed `n<=8` to `mul_mat_vec_q8_0_f32_f32`, lazy-compiling a separate pipeline per `n`: `n=4` compiled `495.3–520.1 ms` + `351.3 ms` exec; `n=5` compiled `620.3–632.3 ms` + `481.5 ms` exec; `batch(4)` pooling (`mul_mat_vec_f32_f32_f32`, `n=4`) compiled `527.3 ms`.
  - **Dominant op at `n=302` (`wall=3,146 ms`):** `matmul_q8_0_f32_aligned_s` `2,430.2 ms` (**`77.8%`**, `168` calls, `~23–25 GFLOPs/s`), `matmul_f32_f32_s` `178.3 ms` (`5.7%`), `rms_norm_mul_f32` `149.6 ms` (`4.8%`), `cpy_f32_f16+matmul_f32_f16_aligned_s` `146.5 ms` (`4.7%`), `soft_max_f32` `56.1 ms` (`1.8%`).
- **Root cause in `mul_mm.comp` on PowerVR BXM-8-256:** measured real peak is **`192.9 GFLOPs/s` FP32** / **`203.7 GFLOPs/s` FP16×2** (`Q8_0` `BK=8` beats `F32×F32` and `F16×F16` in `mul_mm`, so dequant is free; `f16acc` was only `6%` faster than `f32acc` at `BK=32` while breaking cosine). `BK=32` with `[[unroll]]` inflates USC register pressure/spills (`matmul_q8_0_f32` `25 GFLOPs/s`). Switching to **`BK=8`** (`64×64` `TM=4,TN=2` for `Q8_0` `m`, `64×32` for `Q8_0` `s`, `32×32` 64t `TM=4,TN=2` for `F32`/`F16`) raised `Q8_0` to **`65.9 GFLOPs/s`** (`2.5–2.9×`) and `F32`/`F16` attention matmuls to **`42–46 GFLOPs/s`** (`2.1–2.6×`). Changing `rms_norm` `BLOCK_SIZE` `512→128` saved only `1.75 ms / 145 calls` (skipped).
- **Fix ([`0002-ggml-vulkan-pvr-bk8-matmul.patch`](../../tools/mt6855-llama-vulkan/0002-ggml-vulkan-pvr-bk8-matmul.patch), `122` lines on top of `0001`, all `f581a8947` constraints preserved; `libggml-vulkan.so` SHA-256 `1ff647a0285047e604f8d1fc583b1240ed00dd571d8d7c6272a3e14adddf2bb6`, prior `.so` backed up as `.bak-f581a8947`):**
  - `Q8_0` `f32acc`: `s={128,64,32,8,32,32,1,2,2,1,64}` (`align=32`), `m={128,64,64,8,32,64,2,4,2,1,64}` (`align=64`), `mul_mat_m[Q8_0]=true`.
  - `F32`/`F16` attention matmuls: generated `pvr_f32_bk8_spv.inc` from upstream `mul_mm.comp` (`BK=8`), `s={64,32,32,8,32,32,1,4,2,1,64}` (`align=32`).
  - Route `ne11 >= 2` away from `mul_mat_vec` on `is_pvr_vk11`.
  - Guard `GGML_VK_PERF_LOGGER` on `timestampComputeAndGraphics && timestampPeriod > 0`.
- **Installed acceptance & CPU/GPU comparison (`embeddinggemma-300m-qat-Q8_0.gguf`, `-c 512`, `-ngl 99`, zero extra env vars):**

| Workload (`-t 4`, `-fa off`) | CPU `b10809` | Prior GPU (`f581a8947`) | New GPU (`0001`+`0002`) | Speedup vs prior | New GPU / CPU |
|---|---:|---:|---:|---:|---:|
| `S0` cold (5 tok) | `32.1 ms` | `1,149.9 ms` | **`200.7 ms`** | **`5.73×`** | `6.25×` |
| `S18` (11 chars, 4 tok) | `19.2 ms` | `843.7 ms` | **`190.2 ms`** | **`4.44×`** | `9.91×` |
| 20-str warm med (`12–25 tok`) | `53.8 ms` | `286.6 ms` | **`177.5 ms`** | **`1.61×`** | `3.30×` |
| `S19` (48 tok, warm) | `133.7 ms` | `587.1 ms` | **`277.0 ms`** | **`2.12×`** | `2.07×` |
| Batch(4) (`95 tok`) | `312.6 ms` | `1,326.4 ms` | **`555.8 ms`** | **`2.39×`** | **`1.78×`** |
| `62 tok` warm | `192.5 ms` | `639.5 ms` | **`320.2 ms`** | **`2.00×`** | `1.66×` |
| `152 tok` warm | `482.7 ms` | `1,496.1 ms` | **`880.8 ms`** | **`1.70×`** | `1.82×` |
| `302 tok` warm / rep | `1,147.8 / 1,025.2 ms` | `3,073.9 / 2,993.0 ms` | **`1,581.7 / 1,509.0 ms`** | **`1.94–1.98×`** | **`1.38–1.47×`** |
| `492 tok` warm | `1,991.1 ms` | `5,270.3 ms` | **`2,803.9 ms`** | **`1.88×`** | **`1.41×`** |

- **Accuracy & stability:** `test_llama_vulkan_embeddings.py --threads 4`: `20/20` cosine vs CPU `fa=off` **`0.999843–0.999948`** (med **`0.999912`**, `mad_max=0.002672`), `dHWR/dCRR/dERR=0/0/0` (also `--threads 2`: warm med `178.2 ms`, batch4 `568.8 ms`, `warm_ratio=3.31×`, `batch4_ratio=1.99×`, `0/0/0`; edge lengths `n=1..64`: `min_cos=0.999441`, `0/0/0`; `test_llama_vulkan_pvr.py`: `7/7 OK`).
- **Decision:** `1.61–5.73×` faster than `f581a8947`, but still `1.38–1.47×` slower than `-t 4` CPU at `302–492` tok (`3.27–3.30×` med on short strings). CPU stays default in OpenClaw; patched Vulkan stays opt-in. Details in [status-details.md](status-details.md).
