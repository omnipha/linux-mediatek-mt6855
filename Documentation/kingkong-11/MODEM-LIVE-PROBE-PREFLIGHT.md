# Cubot KingKong 11 · MT6855 Modem & DPMAIF v3 Live-Probe Pre-Flight Checklist (`#96` / `#97`)

> **Scope & Status:** Host-side pre-flight checklist (synced at `b90cb79a80fb7c12048bfdaf15dc0361559b501e`).
> Live execution is **BLOCKED** until all owner decisions and kernel prerequisites below are satisfied.
> Do **not** run `--execute-live`, `insmod` with `allow_md1_release=1` / `allow_dpmaif_probe=1`, PDP attach, or RF TX without completing every check below.

- Harness script: [`kingkong-11-modem-probe`](kingkong-11-modem-probe)
- Host test suite: [`tests/test_modem_live_probe.py`](tests/test_modem_live_probe.py)
- Consolidated status table, go-live runbook & unknowns: [`MODEM-GPS-NFC.md`](MODEM-GPS-NFC.md#consolidated-cellular-modem-bring-up-status--go-live-runbook-90-94-96-97) · [`STATUS.md`](STATUS.md)

Every statement below separates **`[Measured]`**, **`[Inferred]`**, and **`[Unknown]`** facts with exact `file:line` citations.

---

## 1. Required Owner Decisions (Hard Stoppers)

None of the live modem/DPMAIF steps may run until these owner decisions are explicitly recorded in [`STATUS.md`](STATUS.md) and the corresponding GitHub issue (`#96` / `#97`):

| # | Decision | Current State | Exact Reference |
|---|---|---|---|
| 1 | **`#96` Sensitive-root serving policy (`Z:` / `X:`)** | **BLOCKED (awaiting owner `YES/NO`)** — live MD1 (`MOLY.NR15.R3.MP.V207`) asserts at `nvram_drval_fat.c:1104` (`code=-16`, `hs_rc=-71`) when `Z:` (`sensitive:nvdata`) returns `FS_ACCESS_DENIED (-16)`. **Option (a)** (implemented & inert behind `fs_scratch_roots=0`: fresh, empty volatile kernfs-style RAM slab tree in `mtk-ccci-hs.[ch]`, `OP_RESTORE`/`OTP_*` denied, zero real partition access, offline/no RF TX — needed first for `#96` HS3 + `#97` Step 1 probe; unrun pending `YES`); **Option (b)** (confined on-device access to real `nvdata`/`protect_f`/`protect_s` with verified backups and zero logging/export — needed if Option (a) fails HS3 and later for SIM1 PDP attach / RF calibration / mobile data); **Option (c)** (permanently halt modem bring-up). | [`MODEM-GPS-NFC.md:659-742`](MODEM-GPS-NFC.md#L659-L742), issue `#96` |
| 2 | **Kernel build & reboot with `infracfg_ao` gates (`4f25cc23d`)** | **PENDING OWNER GO (owner-level updater only)** — running kernel `7.3.8-gbaaaa3604772` (`baaaa3604772`) is **44 commits behind** `4f25cc23d` (`git merge-base --is-ancestor 4f25cc23d baaaa3604772` = false) and lacks the `infracfg_ao` DPMAIF/CCIF clock gates. Only the **owner** flashes/reboots via [`kingkong-11-kernel-update`](kingkong-11-kernel-update) (`worker` and `supervisor` never flash/reboot), after verifying A/B Preloader (`0e8d:2000`) fallback (`AGENTS.md`). | [`MODEM-GPS-NFC.md:904-908`](MODEM-GPS-NFC.md#L904-L908), [`ROOTFS.md:236-270`](ROOTFS.md#L236-L270), `AGENTS.md` |
| 3 | **Single-cycle `#97` live-probe authorization** | **PENDING OWNER GO** — explicit approval for one reversible `allow_md1_release=1 allow_dpmaif_probe=1` cycle with `--observe-seconds <= 60` (still **no** PDP attach, **no** carrier config, **no** packet TX) passing the selected `#96` sensitive-root mode token (`scratch` → `fs_scratch_roots=1`) through to the driver. | [`drivers/soc/mediatek/mtk-md1-boot.c:61-81`](../../drivers/soc/mediatek/mtk-md1-boot.c#L61-L81), issue `#97` |

---

## 2. Kernel-Clock Prerequisite (`infracfg_ao` Gates at `0x10001000`)

- **`[Measured]` Live DT consumer bindings (`KINGKONG_11` `/sys/firmware/devicetree/base/soc/dpmaif@10014000`):**
  - `clocks` / `clock-names` require `<&infracfg_ao 22>` (`"infra-dpmaif-clk"`), `<&infracfg_ao 12>` (`"infra-dpmaif-blk-clk"`), and `<&infracfg_ao 25>` (`"infra-dpmaif-rg-mmw-clk"`), with `hw_reset_ver = 1` ([`MODEM-GPS-NFC.md:916-924`](MODEM-GPS-NFC.md#L916-L924)).
- **`[Measured]` Driver clock resolution (`drivers/soc/mediatek/mtk-dpmaif-plat.c:23-27,812,839`, `drivers/soc/mediatek/mtk-md1-boot.c:4430-4453,5117-5181`):**
  - `mtk_dpmaif_plat_probe_setup()` calls `ops->get_clks()` (`of_clk_get_by_name(dpmaif_np, ...)` for those 3 names) and `ops->enable_clks()` before `INFRA_DPMAIF_CTRL_REG` (`0x10001c00`) and `DPMAIF_PD_AP_CODA_VER` reads. If any of the 3 clocks is absent from `infracfg_ao`'s `of_clk_hw_onecell_get` provider, `mtk_md1_setup_dpmaif()` fails cleanly before probing hardware.
- **`[Measured]` Kernel source registration (`drivers/clk/mediatek/clk-mt6855-peri.c:504-603`, commit `4f25cc23d`):**
  - `clk_mt6855_infracfg_ao_probe()` registers index `0` (`ifrao_therm`, fixed `26 MHz` stub) plus `9` `mtk_clk_gate_ops_setclr` gates over `0x10001000`:
    - **DPMAIF gates (mandatory for `#97`):**
      - `12`: `ifrao_cldmabclk` (`IFRAO2` `0xa4/0xa8/0xac` `BIT(3)`)
      - `22`: `ifrao_dpmaif_main` (`IFRAO3` `0xc0/0xc4/0xc8` `BIT(26)`)
      - `25`: `ifrao_dpmaif_26m_set` (`IFRAO4` `0xe0/0xe4/0xe8` `BIT(17)`)
    - **CCIF gates:** `4` (`ifrao_ccif1_ap`), `5` (`ifrao_ccif1_md`), `6` (`ifrao_ccif_ap`), `8` (`ifrao_ccif_md`), `15` (`ifrao_ccif5_md`), `24` (`ifrao_ccif4_md`).
- **`[Measured]` Pre-flight verification check:**
  - `/sys/kernel/debug/clk/clk_summary` **must** list `ifrao_cldmabclk`, `ifrao_dpmaif_main`, and `ifrao_dpmaif_26m_set` (plus the 6 `ifrao_ccif*` gates). On the pre-`4f25cc23d` running kernel (`7.3.8-gbaaaa3604772`), these gates are absent and `kingkong-11-modem-probe --dry-run` marks `infracfg_ao_clock_gates` as **`[FAIL]`**.

---

## 3. Pre-Flight Technical Checklist (Verify Before Any `--execute-live`)

### 3.1 Build & `vermagic` Alignment
- [ ] Kernel image built with `4f25cc23d` (`clk-mt6855-peri.c`) is booted and running (`uname -r` recorded).
- [ ] `#96` owner-selected sensitive-root support (`--fs-mode-param`, default `fs_scratch_roots`, `0` by default) is authorized (Option (a) `fs_scratch_roots=1` / `scratch` is implemented & inert in `mtk-md1-boot.ko`, unrun awaiting owner decision; zero NVRAM/NVDATA/calibration data or paths ever logged or exported).
- [ ] All required modules are built against the **exact** running kernel config and `LOCALVERSION` (`vermagic` from `modinfo -F vermagic <ko>` matches `uname -r`):
  1. `wwan.ko` (`CONFIG_WWAN`, `drivers/net/wwan/Makefile:6`) — or `CONFIG_WWAN=y` (`--allow-builtin-wwan` with `/sys/module/wwan` present)
  2. `mtk-ccci-hs.ko` (`CONFIG_MTK_CCCI_HS`, `drivers/soc/mediatek/Makefile:20`)
  3. `mtk-dpmaif-desc.ko` (`CONFIG_MTK_DPMAIF_DESC`, `depends on MTK_CCCI_HS`, `drivers/soc/mediatek/Kconfig:174-182`)
  4. `mtk-dpmaif-plat.ko` (`CONFIG_MTK_DPMAIF_PLAT`, `depends on MTK_DPMAIF_DESC`, `drivers/soc/mediatek/Kconfig:183-190`)
  5. `mtk-dpmaif-net.ko` (`CONFIG_MTK_DPMAIF_NET`, `depends on MTK_DPMAIF_PLAT && NETDEVICES && WWAN`, `drivers/soc/mediatek/Kconfig:192-200`)
  6. `mtk-dpmaif-data.ko` (`CONFIG_MTK_DPMAIF_DATA`, `depends on MTK_DPMAIF_NET`, `drivers/soc/mediatek/Kconfig:202-210`)
  7. `mtk-md1-boot.ko` (`CONFIG_MTK_MD1_BOOT`, `drivers/soc/mediatek/Kconfig:143-162`)
- [ ] `modinfo -p mtk-md1-boot.ko` confirms `allow_md1_release`, `allow_dpmaif_probe`, and `fs_scratch_roots` (or selected sensitive-root mode parameter).

### 3.2 Clean Device State & Safety Guards
- [ ] `/proc/modules` contains **none** of `mtk_md1_boot`, `mtk_ccci_hs`, `mtk_ccci_probe`, `mtk_dpmaif_desc`, `mtk_dpmaif_plat`, `mtk_dpmaif_net`, `mtk_dpmaif_data`, or `wwan` (as module).
- [ ] `/sys/class/net/wwan0` does not already exist.
- [ ] `/sys/firmware/devicetree/base/soc/dpmaif@10014000` and `/sys/firmware/devicetree/base/soc/mddriver` exist.
- [ ] If `#96` Option (b) was authorized: on-device backups + SHA-256 sums of `persist`, `nvcfg`, `nvdata`, `protect1/2`, `seccfg`, `otp`, `frp`, and the boot chain are verified intact on the build host (`AGENTS.md`).
- [ ] `md1img_a/b`, EMI-MPU, `/dev/mem`, and carrier/PDP settings remain completely untouched.
- [ ] Pre-flight `--dry-run` exits `0` with every precondition `[PASS]`:
  ```sh
  sudo ./Documentation/kingkong-11/kingkong-11-modem-probe \
    --dry-run \
    --sensitive-root-mode scratch \
    --module-dir <path-to-vermagic-matched-ko-dir> \
    --observe-seconds 15 </dev/null
  ```

### 3.3 Single Reversible Execution Order & Post-Cycle Wipe (Reference Only — Blocked Here)
When authorized, `--execute-live` requires **all** explicit guards (`--confirm-live-probe CONFIRM`, `--owner-decision <ref>`, `--sensitive-root-mode <mode>`, `--allow-md1-release`, `--allow-dpmaif-probe`, `--module-dir <dir>`, `--observe-seconds <= 60`, running as root):
```sh
sudo ./Documentation/kingkong-11/kingkong-11-modem-probe \
  --execute-live \
  --confirm-live-probe CONFIRM \
  --owner-decision <issue-96-decision-token> \
  --sensitive-root-mode scratch \
  --allow-md1-release \
  --allow-dpmaif-probe \
  --module-dir <path-to-vermagic-matched-ko-dir> \
  --observe-seconds 15 \
  --evidence-dir ./modem-probe-evidence </dev/null
```
Execution order:
1. **Baseline capture:** `boot_id`, `uptime`, `/proc/modules`, `/proc/interrupts` (`ccif`/`dpmaif`/`md-wdt`), `ip -o link show`, `dmesg` baseline.
2. **Ordered `insmod`:** `wwan.ko` (if modular) → `mtk-ccci-hs.ko` → `mtk-dpmaif-desc.ko` → `mtk-dpmaif-plat.ko` → `mtk-dpmaif-net.ko` → `mtk-dpmaif-data.ko` → `mtk-md1-boot.ko allow_md1_release=1 allow_dpmaif_probe=1 <fs_mode_param>=<mode>` (`fs_scratch_roots=1` for `scratch`).
3. **Bounded observation (`<= 60 s`):** Read-only polling of `wwan0` link state; zero TX, zero PDP attach, zero AT/SIM queries.
4. **Reverse `rmmod` (always runs, even on load/observation failure):** `mtk_md1_boot` (`mtk-md1-boot.c:5421-5429` calls `md1_power_off_hw` + `unmap_all_resources` → `mtk_md1_teardown_dpmaif` at `:4988-5007` and `mtk_md1_scratch_teardown` at `:5204`) → `mtk_dpmaif_data` → `mtk_dpmaif_net` → `mtk_dpmaif_plat` → `mtk_dpmaif_desc` → `mtk_ccci_hs` → `wwan`.
5. **Post-cycle verification:** Confirm `boot_id` unchanged, `0` modem modules in `/proc/modules`, `0` leftover `ccif`/`dpmaif`/`md-wdt` IRQs in `/proc/interrupts`, `wwan0` absent.
6. **Log parsing, sanitized evidence output & wipe:** Extract handshake state, ordered FS op/status sequence, exception status, DPMAIF probe result, and teardown status with **zero** paths, contents, identifiers, or calibration data (`assert_sanitized_text()`). Confirm `0` scratch files/mounts on disk (`alloc_balance == 0` in `mtk_md1_boot_exit()` `:5469-5475`), discard any temporary raw `dmesg` captures, and leave `main`/stashes clean.

---

## 4. Exact Pass / Fail Criteria & Abort Rules

| Stage | **PASS** Criteria (All Required) | **FAIL** Criteria (Any Triggers Failure & Immediate Teardown) |
|---|---|---|
| **Pre-flight** | All preconditions `[PASS]`; `vermagic == uname -r`; all 3 DPMAIF + 6 CCIF `infracfg_ao` gates present; `0` modem modules preloaded; `--sensitive-root-mode` and `--owner-decision` provided. | Any missing guard argument, `vermagic` mismatch, missing clock gate, already-loaded modem module, or missing `.ko`. Refuses before touching hardware. |
| **HS1–HS3 (`#96`)** | `HS1 match=1 parsed=1`, `hs2_sent=1`, `hs3=1` (`HS3 verified:`, `hs_rc=0`, `fsm=4` `READY`, `fail=0`, `mtk-md1-boot.c:4294-4333`); `rpc_unhandled=0`; `fs_unhandled=0`; `fs_pol_stop=0`; `ex=0`, `wdt_irq=0`. | `hs_rc != 0`, `hs3=0`, `ex=1`, `wdt_irq > 0`, `CCIF exception channel raised` (`:4168`), `MDSS EX_OVERVIEW v5` (`:3276`), `MD1 release/handshake failed` (`:4362`), or any `Q4 FS` unsupported/ring error (`:3927`). |
| **DPMAIF v3 & `wwan0` (`#97` Step 1)** | `DPMAIF v3 probe setup OK:` logged (`mtk-md1-boot.c:5183-5192`) with non-zero `coda=`, `bat=8192`, `pit=16384`, `BAT_INIT`/`PIT_INIT` clear `BIT(31)` (no `-ETIMEDOUT`); `DPMAIF WWAN netdev & data path registered:` (`mtk-md1-boot.c:5109-5113`) and `wwan0` observed via `ip link`; `0` `DPMAIF L2 err` (`:4391`) and `0` `DPMAIF TXQ* done err` (`:4951`). | `insmod` fails (`-EPERM`, `-ENODEV`, `-ETIMEDOUT`, `-ENOMEM`, `-EPROTO`), `DPMAIF probe disabled` (`:5405`), `DPMAIF L2 err` (`:4391`), `DPMAIF TXQ* done err` (`:4951`), or any kernel `Oops` / `BUG` / `kernel BUG at` / `SError` / `EMI-MPU` fault. |
| **Teardown & Stability** | `MD1 MTCMOS powered OFF` (or `already OFF`) + `SMC flight_mode(1)` logged (`mtk-md1-boot.c:2695,2766-2770`); every `rmmod` exits `0`; zero `scratch FS teardown incomplete` (`:5471`); post-cycle `/proc/modules` has `0` modem modules; `wwan0` absent; `boot_id` identical to baseline. | Any `rmmod` non-zero exit, `MD1 MTCMOS disable timeout` (`:2758`), scratch leak warning (`:5471`), leftover modem module or `wwan0`, or unexpected reboot (`boot_id` changed — **abort and capture `/sys/fs/pstore/dmesg-ramoops-0` on the very first boot before another crash overwrites `ramoops`**). |

---

## 5. Known Hardware Unknowns (Remain `[Unknown]` Until Measured Live)

- Live `DPMAIF_PD_AP_CODA_VER` value and `BAT_INIT`/`PIT_INIT` hardware clear timing on `KINGKONG_11` (`mtk-dpmaif-plat.c`, [`MODEM-GPS-NFC.md:937,974`](MODEM-GPS-NFC.md#L937)).
- Role of secondary DT IRQ `SPI 259` (`interrupts` cell 2) vs `SPI 238` ([`MODEM-GPS-NFC.md:920`](MODEM-GPS-NFC.md#L920)).
- Whether `MOLY.NR15.R3.MP.V207` passes `HS3` under `#96` Option (a) (`tmpfs`) vs requiring `#96` Option (b) (`nvdata`/`protect_f`), and whether `DPMAIF_AO_DL_PIT_SEQ_END` (`0x0c40 = 251`) or `AT+CGACT=1,1` vs vendor MIPC binding is needed in the subsequent PDP-attach step ([`MODEM-GPS-NFC.md:974`](MODEM-GPS-NFC.md#L974)).
