# MT6855 GPU Power, Clock, and GPUEB Sequence (`kingkong-11`)

Measured and extracted from Cubot KingKong 11 (`KINGKONG_11`) stock `vendor_boot_a` DTB, `vendor_dlkm_a` modules (`mtk_gpufreq_mt6855.ko`, `gpueb.ko`, `mtk_gpu_power_throttling.ko`), `gpueb_a.bin`, and live read-only `/dev/mem` reads on mainline `7.3.8-g464777ed4dd6` (2026-12-13).

## 1. Stock DTB Hardware Map

| Node | Compatible | Base / Resources | Role |
|---|---|---|---|
| `/soc/rgx@13000000` | `mediatek,rgx` | `0x13000000` (size `0x100000`), GIC SPI 269 (`0x10d`, `IRQ_TYPE_LEVEL_HIGH`), `clock-frequency = <480000000>` (`0x1c9c3800`) | IMG BXM-8-256 (BVNC `35.3.408.101`) core MMIO |
| `/syscon@13fa0000` | `mediatek,mt6855-mfg_pll_ctrl`, `syscon` | `0x13fa0000` (`0x1000`), `#clock-cells = <1>` | `MFGPLL` / `MFGSCPLL` control (`fhctl-gpueb` lists `mfgpll0`, `mfgpll3`) |
| `/power-controller@1C001000` | `mediatek,mt6855-scpsys`, `syscon` | `0x1c001000` (`0x1000`), `#power-domain-cells = <1>` | SCPSYS / SPM MTCMOS (`MFG1 = 16`, `MFG2 = 17`) |
| `/soc/gpufreq` | `mediatek,gpufreq` | 14 MMIO regions (see table below), `_vgpu-supply = <&mt6363_vbuck5>`, `_vsram-supply = <&mt6369_vsram_core>` | GPU power & DVFS controller |
| `/soc/gpufreq_wrapper` | `mediatek,gpufreq_wrapper` | `gpufreq-version = <2>`, `dual-buck = <0>`, `gpueb-support = <1>` | Wrapper selecting GPUEB vs AP power control |
| `/soc/gpueb@13c00000` | `mediatek,gpueb` | `gpueb_base 0x13c40000` (`0x22000`), `mbox0_base 0x13c5fd80` (`0x280`), `mbox0_set 0x13c62004`, `mbox0_clr 0x13c62074`, `mbox0_send 0x13c62000`, `mbox0_recv 0x13c62078`, GIC SPI 277 (`0x115`, `IRQ_TYPE_LEVEL_HIGH`) | RV33 GPU Embedded Microcontroller (`tinysys-gpueb-RV33_A`, FreeRTOS v10.1.0) |
| `/soc/gpu_fdvfs@00112800` | `mediatek,gpu_fdvfs` | `0x00112800` (`0x400`), `fdvfs-policy-support = <0>` | Fast-DVFS SRAM window (**disabled** in stock DTB) |
| `/gpu-power-throttling` | `mediatek,gpu-power-throttling` | `lbat-max-level = <2>` (`0x7fffffff`, `485000` kHz), `oc-max-level = <1>` (`485000` kHz), `soc-max-level = <1>` (`0x7fffffff`) | Software battery/OC ceiling callbacks into `gpufreq_set_limit()` (not needed for bring-up) |

### `/soc/gpufreq` MMIO Regions

| Name | Physical Base | Size | Purpose |
|---|---|---|---|
| `mfg_top_config` | `0x13fbf000` | `0x1000` | G3D/MFG top config: clock gate (`0x0/0x4/0x8`), HW DCM (`0x10/0x20/0xb0`), AXI QoS (`0x700..0x724`, `0x8a0/0x8b0`), HWAPM (`0xc00..0xc34`) |
| `mfg_pll` | `0x13fa0000` | `0x10000` | `MFGPLL` / `MFGSCPLL` |
| `mfg_rpc` | `0x13f90000` | `0x10000` | MFG RPC power/clock handshake (`+0x1034`) |
| `sleep` | `0x1c001000` | `0x1000` | SPM / SCPSYS (`AOC +0x6ac`, `MFG1 +0xebc`, `MFG2 +0xec0`, status `+0xf30/+0xf34/+0xf38/+0xf3c`) |
| `infracfg_ao` | `0x10001000` | `0x1000` | AXI bus protection (`EMISYS0 0x0c64/0x0c68/0x0c6c`, `MD0 0x0ca4/0x0ca8/0x0cac`) |
| `nth_emicfg_reg`, `nth_emicfg_ao_mem_reg`, `nth_emi_mpu_reg`, `fmem_ao_debug_ctrl`, `infra_ao_debug_ctrl`, `infra_ao1_debug_ctrl`, `drm_debug` | `0x1021c000`, `0x10270000`, `0x10351000`, `0x10042000`, `0x10023000`, `0x1002b000`, `0x1000d000` | `0x1000` each | Bus idle / debug dump registers |
| `efuse` | `0x11c10000` | `0x1000` | Speed binning / voltage calibration |
| `mfg_cpe_sensor` | `0x13fcf000` | `0x1000` | Aging/CPE sensor |

## 2. Live Boot-Time Hardware State (Measured 2026-12-13)

Read-only `/dev/mem` inspection on mainline `7.3.8-g464777ed4dd6` (never touching `0x13000000` while MFG is off):

| Register | Physical Address | Measured Value | Interpretation |
|---|---|---|---|
| `SLEEP_AOC_REQ` (`SLEEP+0x6ac`) | `0x1c0016ac` | `0x00000000` | MFG AOC infra request inactive |
| `DISP_PWR_CON` | `0x1c001e64` | `0xc000000d` | `PWR_ACK` & `PWR_ACK_2ND` = `11` (**ON**, display live) |
| `MM_INFRA_PWR_CON` | `0x1c001e6c` | `0xc000000d` | `PWR_ACK` & `PWR_ACK_2ND` = `11` (**ON**) |
| `MFG1_PWR_CON` | `0x1c001ebc` | `0x00001112` | `PWR_ACK[31:30]=00`, `SRAM_PDN_ACK[12]=1`, `SRAM_PDN[8]=1`, `CLK_DIS[4]=1`, `ISO[1]=1`, `RST_B[0]=0` (**OFF**) |
| `MFG2_PWR_CON` | `0x1c001ec0` | `0x00001112` | Same (**OFF**) |
| `SPM_PWR_STATUS` / `2ND` | `0x1c001f34` / `0x1c001f38` | `0xda01103f` / `0xda01103e` | General SPM status |
| `SLEEP+0xf30` / `SLEEP+0xf3c` | `0x1c001f30` / `0x1c001f3c` | `0x00011711` / `0x000ffe03` | MFG power-status check words |
| `INFRACFG_AO EMISYS0_STA` | `0x10001c6c` | `0xff8c1038` | Bits `18:19` (`EMISYS0_MFG1`) = `11` (**bus-protected**) |
| `INFRACFG_AO MD0_STA` | `0x10001cac` | `0xffffffea` | Bits `1, 3` (`MFG1_2ND`/`4RD`) = `11` (**bus-protected**) |

**Verified conclusion:** LK does **not** power on `MFG1` or `MFG2`. Reading `0x13000000` (`ROGUE_CR_CORE_ID__PBVNC`) before running the sequence below will fault/SError on the AXI fabric.

## 3. Exact Power-On Sequence (`mtk_gpufreq_mt6855.ko` & Live Verification)

Disassembled directly from `__gpufreq_power_control()` and its callees in KingKong 11's `mtk_gpufreq_mt6855.ko` (`sha256: 7229a9a2...`), `gpueb.ko` (`sha256: 7b11a12d...`), and `mt6363-regulator.ko`, and **verified live on Cubot KingKong 11 silicon** (`7.3.8-ge3f6dd581a68`, `drivers/soc/mediatek/mt6855-mfg-pwr.c`, 2026-12-13):

0. **PMIC Buck Enable (`MT6363 VBUCK5` = `VGPU`, SPMI PMIF `0x1c804000`, SWINF2 `0x0880..0x08a8`, slave ID `4`):**
   - **Critical hardware finding:** Even though stock DTS marks `mt6363_vbuck5` `regulator-always-on`, preloader/LK leaves **`VBUCK5` OFF at boot** (`MT6363[0x0240] = 0xdf`, bit 5 = `0`, the only disabled buck; `VBUCK5_VOSEL[0x0251] = 0x60` = `600.00 mV`). Without `VBUCK5` enabled, `MFG1_PWR_CON` accepts `PWR_ON|PWR_ON_2ND` (`0x0000111e`) but `PWR_ACK[31:30]` times out at `00`.
   - **Critical register offset finding:** Stock `mt6363-regulator.ko` uses `enable_reg = 0x0240` (`SET = 0x0241`, `CLR = 0x0242`, `mask = 0x20`) and `vsel_reg = 0x0251` — shifted **`+0x30`** relative to mainline `include/linux/regulator/mt6363-regulator.h` (`0x0210`/`0x0221`).
   - Writing `0x20` to `MT6363[0x0241]` transitions `MT6363[0x0240]` from `0xdf` → `0xff` and immediately allows `MFG1` `PWR_ACK[31:30]` to assert `11`.
1. **AOC / SPM Infra Handshake (`__gpufreq_aoc_control(POWER_ON)`):**
   - Set bit 0 (`0x1`) in `SLEEP + 0x6ac` (`0x1c0016ac`) if not already set; poll with `udelay(10)` (up to `50 ms`). Verified: `0x00000000 → 0x00000001` in `< 10 µs`.
2. **MTCMOS `MFG1` Power-On (`__gpufreq_mtcmos_control(POWER_ON)`):**
   - Enable `MT6855_POWER_DOMAIN_MFG1` (ID 16, `0x1c001ebc`, `PWR_ACK = BIT(30)`, `PWR_ACK_2ND = BIT(31)`, `SRAM_PDN = BIT(8)`, `SRAM_PDN_ACK = BIT(12)`) and clear `INFRACFG_AO` (`0x10001000`) bus protection:
     - `MD0` (`SET 0x0ca4`, `CLR 0x0ca8`, `STA 0x0cac`): `BIT(3)`, `BIT(2)`, `BIT(1)`, `BIT(0)`
     - `EMISYS0` (`SET 0x0c64`, `CLR 0x0c68`, `STA 0x0c6c`): `BIT(18) | BIT(19)`
   - Verified live: `MFG1` `0x00001112 → 0xc000000d`, `EMISYS0_STA` `0xff8c1038 → 0xff801038`, `MFG01_STA (0x1c001f3c)` `0x000ffe03 → 0x000ffe07`.
3. **MTCMOS `MFG2` (`0x1c001ec0`):**
   - Verified live: `0x00001112 → 0xc000000d`, `MFG01_STA` `0x000ffe07 → 0x000ffe0f`. Once HWAPM (step 5) is armed, HWAPM takes ownership of `MFG2` auto-sleep when idle (`0x0000100d`).
4. **MFG_RPC Handshake & Clocks (`0x13f90000` + `0x13fbf000`):**
   - Read-modify-write `MFG_RPC + 0x1034` (`0x13f91034`): `|= BIT(5)` (`0x20`), then `|= BIT(4)` (`0x10`). Verified live: `0x00000040 → 0x00000070`.
   - Ungate `MFG_TOP_CONFIG` `BG3D` (`0x13fbf008 = BIT(0)`): `MFG_CG_STA (0x13fbf000) = 0x00000000`.
5. **HWAPM Core-Switch Table (`__gpufreq_hwapm_control()` on `MFG_TOP_CONFIG 0x13fbf000`):**
   - `0x13fbfc10..0x13fbfc34`: `0x01a80000`, `0x00080010`, `0x00100008`, `0x00b800c8`, `0x00b000c0`, `0x00c000c8`, `0x00b000b8`, `0x00d000d0`, `0x00d000d0`, `0x00d00000`.
   - `0x13fbfc00 = 0x9004001b`, then `0x8004001b` (verified readback `0x8004001b`).
6. **HW DCM (`__gpufreq_hw_dcm_control()`):**
   - `0x13fbf010 |= 0x803f`, `0x13fbf020 |= 0x02800000`, `0x13fbf0b0 = (val & 0xffdf9aff) | 0x6000`.
7. **AXI Transaction / QoS (`__gpufreq_transaction_control()` on `0x13fbf000`):**
   - `0x13fbf8a0 = 0x1818f783`, `0x13fbf8b0 = 0x1818f783`, `0x13fbf700 = 0`, `0x13fbf704 = 0xa0000020`, `0x13fbf708 = 0xa0000020`, `0x13fbf70c = 0x00400400`, `0x13fbf710..0x13fbf724 = 0`.
8. **RGX Bus Security SMC (`gpu_set_rgx_bus_secure()` in `gpueb.ko`):**
   - `arm_smccc_smc(0xc2000530, 1, 0, 0, 0, 0, 0, 0, &res)` → verified live: **`a0 = 0x0, a1 = 0x0`**.
9. **Live GPU Core Identification (`0x13000000`):**
   - `ROGUE_CR_CORE_ID (0x13000018)` = **`0x08470000`**
   - `ROGUE_CR_CORE_ID__PBVNC (0x13000020)` = **`0x0023000301980065` (`35.3.408.101`)** — total power-on + readback time **`272 µs`**, zero SError, `deck`/`keel` untouched.

## 4. GPUEB Handoff (`gpueb@13c00000` / `gpueb_a`)

- Stock Android sets `gpueb-support = <1>`: the RV33 microcontroller (`gpueb_a`, `tinysys-gpueb-RV33_A`, FreeRTOS v10.1.0) executes its own `drivers/RV33_A/mt6855/gpufreq/v2/gpufreq_mt6855.c` and `securegpu/m1.15RTM26133109/secgpu_ipi.c`, communicating with Linux via `mbox0` (`0x13c5fd80`, doorbell set `0x13c62004`, clr `0x13c62074`, send `0x13c62000`, recv `0x13c62078`, SPI 277) using 10 IPI channels (`IPI_ID_GPUFREQ` = channel 1, `IPI_ID_SLEEP` = 2, `IPI_ID_FHCTL` = 4, `IPI_ID_CCF` = 5, `IPI_ID_GPUMPU` = 6, `IPI_ID_SECURE_GPU` = 9).
- **Two viable bring-up choices for Route C1:**
  - **C1-AP (direct AP power-on, `gpueb-support = 0`):** implement steps 1–8 above in a minimal `mt6855-mfg` genpd/clock driver + `mt6363_vbuck5` check, completely bypassing GPUEB firmware/IPI. Preferred for mainline `powervr` (Route B1) and minimal DDK bring-up.
  - **C1-GPUEB (mailbox IPI):** send `IPI_ID_GPUFREQ` power-on commands to the already-loaded `gpueb_a` RV33 via `0x13c5fd80` / `0x13c62004`. Requires verifying whether preloader/LK booted `gpueb_a` and whether `gpueb_a` expects `IPI_ID_SECURE_GPU` from DDK `m1.15RTM26133109`.
- `gpu-power-throttling` (`mtk_gpu_power_throttling.ko`) only registers low-battery/OC callbacks into `gpufreq_set_limit()` and is **not** needed for initial GPU power-on.
