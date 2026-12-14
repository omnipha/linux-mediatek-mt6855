# Cubot KingKong 11 (`kingkong-11`) · GPU Bring-Up Status (#17)

- **Hardware:** MediaTek MT6855 (Dimensity 7025) — **IMG BXM-8-256** (Volcanic architecture, **BVNC `35.3.408.101`**, `0x0023000301980065`)
- **MMIO / IRQ (stock DTB `rgx@13000000`):** `0x13000000` (`0x100000`), GIC SPI 269 (`IRQ_TYPE_LEVEL_HIGH`), default `480 MHz`
- **Measured on:** Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gb43e534ab6aa` (commit `b43e534ab` + `pvrsrvkm_mt6855.ko` `VM_MAYWRITE` fix, `boot_a`), 2026-12-14
- **Current state:** 🟡 **HARDWARE 3D (EGL 1.5 / OpenGL ES 3.2) + ZERO-COPY `zwp_linux_dmabuf_v1` + GPU-COMPOSITED `keel` DESKTOP (`WLR_RENDERER=gles2`) + VULKAN 1.1.170 WAYLAND WSI LIVE ON SILICON, 10-MIN SOAK & COLD-BOOT VERIFIED (`HWR Event Count: 0`)**! Route C1 (`mt6855-mfg-pwr`) + Route B2 (`pvrsrvkm_mt6855.ko`, `1.15@6133110` with DRM GEM PRIME import, auto-loaded before `deck.service` via `kingkong11-gpu-init.service`) + Bionic-to-glibc shim & EGL/Vulkan Wayland WSI bridge ([`tools/mt6855-pvr-shim/`](../../tools/mt6855-pvr-shim/)) bind KK11's own stock DDK `1.15@6133110` userspace blobs (staged out-of-git in `/opt/pvr-ddk-1.15/`) to `/dev/dri/renderD128`. The live `keel` compositor runs **`WLR_RENDERER=gles2`** on PowerVR BXM-8-256, advertises **`zwp_linux_dmabuf_v1` v5** (16 linear formats), composites the entire `deck` desktop on GPU ([desktop capture](images/gpu-keel-gles2-desktop-2026-12-14.png)), and imports zero-copy DMA-BUF client frames directly into `mediatek-drm` scanout buffers: unmodified Debian **`glmark2-es2-wayland`** (`1080×2306`) hits **60.0 FPS locked vsync** (`p50=16.76 ms`, `p95=16.80 ms`, `p99=17.06 ms`, `0` jank frames post-reboot) and **166–196 FPS uncapped** (6-scene Score **155** vs **25** on `wl_shm`/pixman, `terrain` 29 FPS vs 1 FPS `llvmpipe`, [zero-copy `phong` capture](images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png)); unmodified Debian **`vkcube --wsi wayland`** renders live on the panel over zero-copy `zwp_linux_dmabuf_v1` at **59.6 FPS FIFO / 979.8 FPS IMMEDIATE** ([`vkcube` capture](images/gpu-vkcube-wayland-zerocopy-2026-12-14.png)). Passed a **10-minute continuous GPU soak** (`606 s`, `36/36` `glmark2` + `11/11` `vkcube`, `91%` GPU util, `FW frequency: 480.000 MHz`, `0` DVFS changes, `HWR=0`, zero `keel` RSS/FD leak) and **clean cold-boot regression** (`NRestarts=0`, `kingkong11-gpu-init.service` active, `wlan0 UP`, `HWR=0`). Remaining open gap: long-term open-source Mesa `pvr` Volcanic driver / upstream OSDDK v3 firmware (external).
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

Extracted read-only on-device from KK11's own UFS `/dev/sdc63` (`super` LP v10.2: `vendor_a` @ sector `10364928` and `system_a` @ sector `5515264`) into `/opt/pvr-ddk-1.15/`. Per `AGENTS.md`, **no proprietary blobs are committed to git**.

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
