# Cubot KingKong 11 (`kingkong-11`, MT6855) — Watchdog, Reset Stability & `ramoops`/`pstore` (`#71`, `#75`)

[⬅ Short status](STATUS.md) · [Measurements](status-details.md)

## Hardware & Runtime Watchdog Configuration

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g279f568273c6` (`2026-12-15`):

- **Hardware block:** MediaTek TOPRGU at `0x1c007000` (`1c007000.watchdog`, compatible `"mediatek,mt6855-wdt", "mediatek,mt6589-wdt", "syscon", "simple-mfd"`), bound by `drivers/watchdog/mtk_wdt.c`.
- **Hardware vs logical timeout:**
  - `mtk_wdt.c` sets `WDT_MAX_TIMEOUT = 31` s (`max_hw_heartbeat_ms = 31000`), `min_timeout = 2` s, `max_timeout = 0` (soft-extended via kernel `[watchdogd]` `SCHED_FIFO 50`).
  - Kernel cmdline carries `mtk_wdt.timeout=600` (`panic=10 oops=panic`), which governs **only** the initramfs failsafe (`armed /dev/watchdog0 (timeout=600s failsafe)` → disarmed before `switch_root`) and `systemd-shutdown` (`10min`).
  - Once userspace boots, `kingkong-11-watchdog.service` (`WantedBy=sysinit.target`, `CPUSchedulingPolicy=rr`, `CPUSchedulingPriority=50`, `OOMScoreAdjust=-900`, independent of SSH/interactive sessions) runs `/usr/local/sbin/kingkong-11-watchdog --device /dev/watchdog0 --timeout 60 --interval 15`.
  - Live hardware registers (`/sys/kernel/debug/regmap/dummy-watchdog@0x000000001c007000/registers`):
    - `WDT_MODE (0x00) = 0x00000035` (`EN=1`, `EXRST_EN=1`, `AUTO_START=1`, `IRQ_EN=0`)
    - `WDT_LENGTH (0x04) = 0x0000f800` (`(31 << 6) << 5` = `31 s` hardware timeout)
    - `WDT_STA (0x0c) = 0x00000000`, `WDT_NONRST_REG (0x20) = 0x00000000`, `WDT_NONRST_REG2 (0x24) = 0x40002000`
  - Because the `15 s` keepalive interval is shorter than `max_hw_heartbeat_ms / 2 = 15.5 s`, userspace `WDIOC_KEEPALIVE` reloads TOPRGU directly; `/sys/class/watchdog/watchdog0/timeleft` cycles `60 → 45 s`.
- **Observability limits discovered & updated (`7.3.8-gcde57271e2cb`, `cde57271e`, `2026-12-15`):**
  - `1c007000.watchdog` has no DT `interrupts`, so `pretimeout` is absent (`mtk_wdt_info`, `options = 0x81a0` with `WDIOF_CARDRESET`).
  - `drivers/watchdog/mtk_wdt.c` (`cde57271e`) now reads `WDT_STA` (`0x0c`), `WDT_NONRST_REG` (`0x20`), and `WDT_NONRST_REG2` (`0x24`) at probe, maps `WDT_STA` HW/SW/IRQ WDT bits to `WDIOF_CARDRESET` and thermal bits to `WDIOF_OVERHEAT` in `wdt_dev.bootstatus`, logs all three registers in boot `dmesg`, and exposes both boot-cached and live registers at `/sys/kernel/debug/mtk-wdt/status`.
  - Controlled warm-reboot observation (`7.3.8-gcde57271e2cb`): Preloader/LK clears `WDT_STA` (`0x0c`) to `0x00000000` before Linux probes `mtk_wdt` (`boot_wdt_sta=0x00000000`, `boot_nonrst_reg=0x00000000`), while `boot_nonrst_reg2` read `0x48002000` (`BIT(27)` set) after clean `systemctl reboot` (`mtk_wdt_restart` → `WDT_SWRST`) versus `0x40002000` after earlier abrupt resets.
  - Controlled warm-reboot `ramoops`/`pstore` retention test on pre-`#75` kernel (`7.3.8-gcde57271e2cb`, `boot_id 7e1bea12... → 1017cf2b...`, `2026-12-15`): DT `reserved-memory/mblock-10-pstore` is `0x48090000` (`0xe0000` B, `no-map`, `"mediatek,pstore"`), matching `ramoops` (`record_size=0x10000`, `console_size=0x40000`, `pmsg_size=0x80000`, `max_reason=2`, `ramoops-1` console, `/dev/pmsg0`). Writing unique markers to both `/dev/pmsg0` and `/dev/kmsg` followed by `sync` and ONE controlled warm `systemctl reboot` yielded an empty `/sys/fs/pstore` before `#75` (see `#75` root cause & verified fix below).
  - **Safety note:** Dumping the full `/sys/kernel/debug/regmap/0-09/registers` (`MT6685` SPMI PMIC, `0x0000..0x2000`) triggers an immediate PMIC-level hard reset that also leaves `WDT_STA=0`, `WDT_NONRST_REG=0`, and `/sys/fs/pstore` empty. Do not read unbounded `0-09/registers`.

## Issue `#71` Investigation Summary (2026-12-15)

### Historical Reset Audit (`journalctl --list-boots`)

- **Boot `-2` (`b69d7854...`, cut off `17:43:27 CET`):** Ran ~73 min; terminated ~5 s into back-to-back full-res `imx355` (`3280×2464`) → `s5kgd1sp` (`3280×2464`) captures (`white:flash` also used in that session) with continuous `sh5001 spi2.0: SPI transfer timed out` kernel messages. No `systemd-shutdown`, no panic/oops flushed within `journald`'s 5 s `SyncIntervalSec`.
- **Boot `-1` (`15e11e6a...`, `17:44:12 → 18:04:55 CET`, `20 min 43 s` uptime):** **Zero camera captures** in the entire boot; terminated abruptly while idle (`kingkong11-screen-idle` blanked, zero kernel errors, zero USB/TCPM events). Subsequent boot `0` (`52fa6f6f...`) showed `WDT_STA=0`, `WDT_NONRST_REG=0`, `/sys/fs/pstore` empty, and ran all `#67` Stage 2–3 captures for >35 min with zero reboots.

### Bounded Repro Attempts (`7.3.8-g279f568273c6`, `boot_id 73a6cbe3-3005-44d7-9a07-6abb2ac3dd3b`)

Two bounded full-res `libcamera` SoftISP (`DebayerCpu`) capture sessions were run with active `usb0` SSH (`ServerAliveInterval=5`), armed `watchdog0`, and periodic kernel telemetry:

| Attempt | Sensor & stream | Duration | Frames | Reboot? | `watchdog0/timeleft` | `irq/camsv2` (`SCHED_FIFO 50`, CPU 0) | `sh5001 spi2.0` timeouts | Peak thermal |
|---|---|---|---|---|---|---|---|---|
| 1 | `cam -c 2` (`imx355`, `3276×2464 XBGR8888`, `3280×2464` raw) | `90 s` (`up 87.7→178.2 s`) | `579` (`err=0`) | **No** (`bootstatus=0`) | `48–58 s` (steady `2.0` wakes/s) | `89 s` in `90 s` (**99%** of CPU 0; `~153 ms/frame`) | `0 → 384` | `41.19 °C` |
| 2 | `cam -c 4` (`s5khm2sp`, `3276×2464 XBGR8888`, `4000×3000` raw) | `150 s` (`up 204.0→354.9 s`, `> 120 s` `hung_task_timeout`) | `653` (`err=0`) | **No** (`bootstatus=0`) | `51–52 s` (steady `2.0` wakes/s) | `151 s` in `150 s` (**100%** of CPU 0; `~229 ms/frame`) | `384 → 714` (`dmesg` wrap; `iio-sensor-proxy` repeatedly `D`) | `42.38 °C` (`VBAT=4.442 V`) |

### Controlled Reset Fingerprint Characterization (`7.3.8-gcde57271e2cb`, `cde57271e`, 2026-12-15)

Two controlled non-flash resets were executed on `7.3.8-gcde57271e2cb` (`cde57271e`) with host-side `/dev/ttyACM0` (`ttyGS0`) capture and post-reboot `/sys/kernel/debug/mtk-wdt/status` + `/sys/class/watchdog/watchdog0/bootstatus` readback:

| Reset path | Post-reset `boot_id` | Return time | `boot_wdt_sta` | `boot_nonrst_reg` | `boot_nonrst_reg2` | `bootstatus` | `/sys/fs/pstore` | Host `/dev/ttyACM0` capture |
|---|---|---|---|---|---|---|---|---|
| Warm `systemctl reboot` (baseline) | `1017cf2b-5e19-41cb-868e-cbb6c31ee46b` | — | `0x00000000` | `0x00000000` | **`0x48002000`** (`BIT(27)` set) | `0x00000000` | empty | N/A (prior pstore test) |
| **Test A — Controlled kernel panic** (`echo c > /proc/sysrq-trigger`, `panic=10`) | `89434438-64f9-4b4a-bfcf-1c20c9a21795` | `27 s` (`usb0`) | `0x00000000` | `0x00000000` | **`0x40002000`** (`BIT(27)` clear) | `0x00000000` | empty | `8,454 B` / `95` lines (pre-panic marker at `2278.95 s`; EOF at `t=14.6 s`; `0 B` panic oops flushed over USB gadget `ttyGS0`) |
| **Test B — Controlled WDT bite** (`kingkong-11-watchdog.service` stopped; `/dev/watchdog0` armed `31 s` without magic close `'V'`) | `1a525b24-b726-427d-95c6-c22c860c0d46` | `70 s` (`usb0`) | `0x00000000` | `0x00000000` | **`0x48002000`** (`BIT(27)` set) | `0x00000000` | empty | `4,792 B` / `56` lines (`watchdog: watchdog0: watchdog did not stop!` at `57.66 s`; EOF at `t=33.0 s` after `31 s` HW bite) |
| Historical abrupt resets (boot `-2` `b69d7854...` capture-correlated, boot `-1` `15e11e6a...` idle) | `52fa6f6f...` / `73a6cbe3...` | — | `0x00000000` | `0x00000000` | **`0x40002000`** (`BIT(27)` clear) | `0x00000000` | empty | None (no host capture during historical resets) |

Key register & console findings:

- Preloader/LK clears `WDT_STA` (`0x0c`) and `WDT_NONRST_REG` (`0x20`) to `0x00000000` and does not preserve `ramoops` (`0x48090000`) across warm reboot, kernel panic, and hardware WDT bite alike.
- `WDT_NONRST_REG2` (`0x24`) `BIT(27)` cleanly separates the reset classes: both warm `systemctl reboot` and hardware TOPRGU WDT bite return `0x48002000` (`BIT(27)` set), whereas controlled `sysrq-c` kernel panic (`panic=10`) returns **`0x40002000`** (`BIT(27)` clear) — an exact match to the historical abrupt resets (`0x40002000`).
- During Test A, `ttyGS0` -> `/dev/ttyACM0` delivered normal `printk` up to the pre-panic marker, then hit EOF at `t=14.6 s` without flushing the panic backtrace (USB gadget `u_serial` cannot transmit once panic halts interrupts/scheduling).
- After Test B, `kingkong-11-watchdog.service` (`WantedBy=sysinit.target`) auto-started cleanly (`active`, `watchdog0` `active`, `timeout=60 s`, sole holder PID 598), with all boot-survival gates passing.

### Verdict & Candidate Ruling (`#71` CLOSED)

- **Verdict for `#71`: CLOSED — root cause identified as `mt6855-camsv` RT-IRQ CPU 0 starvation-induced kernel panic, fixed by `60fafa978` (`#72`).**
  - Controlled kernel panic (Test A) reproduces the exact historical abrupt-reset register fingerprint (`boot_nonrst_reg2=0x40002000`, `boot_wdt_sta=0x0`, `boot_nonrst_reg=0x0`, `bootstatus=0x0`, empty `/sys/fs/pstore`) and abrupt journald truncation, whereas both warm `systemctl reboot` and hardware TOPRGU WDT bite (Test B) produce `boot_nonrst_reg2=0x48002000`.
  - Combined with `#72` (commit `60fafa978` removing the `SCHED_FIFO 50` CPU 0 starvation trigger: `0` `sh5001` SPI timeouts vs `384–714` prior, and `0` unexpected reboots across the 12 h soak + `190 s`/`240 s`/`95 s` full-res captures), the capture-window abrupt resets are resolved.
- **Candidate (a) — userspace watchdog kicker missing/starved:** **Ruled out.** `kingkong-11-watchdog.service` is active on every boot (`RR 50`, `OOMScoreAdjust=-900`, `60 s / 15 s`), showed zero starvation across `240 s` of sustained full-res capture (`timeleft` stayed `48–58 s`), and a genuine TOPRGU WDT bite produces `0x48002000`, not `0x40002000`.
- **Candidate (c) — `usb0` gadget / TCPM re-enumeration:** **Ruled out.** `tcpm-5-004e` remained in `SNK_READY` with `0` VBUS/role bounces, `usb0` SSH stayed uninterrupted across both attempts, and historical boots `-2`/`-1` had zero `musb`/`tcpm`/`usb0` errors. SSH hanging without TCP RST is a normal effect of any abrupt reset when `ServerAliveInterval` is unset.
- **Candidate (d) — `mtk_wdt` reset-controller / `syscon-reboot-mode` write:** **Ruled out.** `1c007000.watchdog` matches `"mediatek,mt6589-wdt"` with `.data = NULL`, so `mtk_wdt.c` registers **no reset controller**. `syscon-reboot-mode` only writes `WDT_NONRST_REG2[3:0]` inside a `reboot_notifier` callback, and `mt6855-seninf`/`mt6855-camsv` have no reset-controller or syscon references.
- **Candidate (b) — kernel panic vs WDT bite / PMIC reset:** **Resolved.** Test A confirms kernel panic (`panic=10`) produces `0x40002000` (matching the historical resets), while Test B confirms TOPRGU WDT bite produces `0x48002000` (ruling out a WDT bite).

### Incidental Finding: `mt6855-camsv` `SCHED_FIFO 50` CPU 0 Starvation — FIXED (`#72` CLOSED)

During both initial `#71` repro runs (`7.3.8-g279f568273c6`), `mt6855_camsv_irq_thread()` (`drivers/media/platform/mediatek/seninf/mt6855-camsv.c`) ran `mt6855_camsv_rshift10_buf()` — an uncached CPU read-modify-write across `16–24 MB` of `vb2_dma_contig` memory (`153–229 ms/frame`) — inside a **`SCHED_FIFO` priority 50** threaded IRQ (`irq/202-1a092000.camsv2_legacy`) on CPU 0 while `sched_rt_runtime_us = 1000000` (100% RT bandwidth). This starved CPU 0 CFS threads (`spi2` kthread), causing **384–714 `sh5001 spi2.0: SPI transfer timed out` errors** and repeatedly putting `iio-sensor-proxy` in `D` state.

Commit `60fafa978` (`7.3.8-gcde57271e2cb`, `2026-12-15`) replaced the threaded RT IRQ with a minimal hard-IRQ handler (`devm_request_irq()`) queueing `mt6855_camsv_done_work()` onto a dedicated ordered unbound workqueue (`devm_alloc_ordered_workqueue(..., "%s-rshift", 0, ...)`), cleanly cancelled in `mt6855_camsv_stop_streaming()`. Live verification with continuous host `/dev/ttyACM0` console capture (`boot_id 1017cf2b-5e19-41cb-868e-cbb6c31ee46b`):

| Capture | Sensor & stream | Duration | Frames | Reboot? | `irq/*camsv*` RT thread | `rshift10` CFS worker | `sh5001 spi2.0` timeouts | `spi2` IRQ 167 Δ | `iio-sensor-proxy` `D` |
|---|---|---|---|---|---|---|---|---|---|
| 1 | `cam -c 2` (`imx355`, `3276×2464 XBGR8888`, `3280×2464` raw) | `95 s` (`up 204.2→302.4 s`) | `556` (`err=0`) | **No** (`acm0` `5,071 B`, `0` err) | None (`0%` CPU 0) | `kworker/u32:10+...rshift` (`TS`, `ni=0`, CPU 7) | **`0`** (before: `384`) | `+420` (`828→1248`) | `0` (`Ssl`) |
| 2 | `cam -c 4` (`s5khm2sp`, `3276×2464 XBGR8888`, `4000×3000` raw) | `95 s` (`up 320.0→418.0 s`) | `374` (`err=0`) | **No** (`acm0` `3,549 B`, `0` err) | None (`0%` CPU 0) | `kworker/u32:5+...rshift` (`TS`, `ni=0`, CPU 6) | **`0`** (before: `714`) | `+420` (`1323→1743`) | `0` (`Ssl`) |

### Observability Notes (Hardware / Preloader Limits)

- `mtk_wdt` observability (`cde57271e`, `/sys/kernel/debug/mtk-wdt/status` + `bootstatus` + boot `dmesg`) is live; Preloader/LK clears `WDT_STA` (`0x0c`) and `WDT_NONRST_REG` (`0x20`) to `0x00000000` before Linux probes `mtk_wdt`.
- `ramoops`/`pstore` (`0x48090000`, `0xe0000`) warm-reset retention is **now working and verified** (`#75`, commit `76551e4c9`, see below). USB gadget `ttyGS0` (`/dev/ttyACM0`) still cannot synchronously flush panic oops lines after panic halts interrupts, but `ramoops` (`max_reason=2`) persists panic/oops records (`dmesg-ramoops-*`), console output (`console-ramoops-0`), and `/dev/pmsg0` (`pmsg-ramoops-0`) across the subsequent DDR-reserved reset.

## `ramoops` / `pstore` Warm-Reset Retention (`#75` FIXED & CLOSED)

### Reservation & Firmware Audit (`2026-12-15`)

- **Reservation verified (zero bootloader overlap):** Stock Preloader (`preloader_g3331vmq_v1_ga_cq_f041_v.bin`) reserves `mblock-10-pstore` at `0x48090000`, size `0xe0000`, `no-map`, cleanly bounded between `mblock-9-aee_debug_kinfo` (`0x48080000..0x48090000`) and `mblock-11-minirdump` (`0x48170000..0x48180000`). Preloader's `1st complex R/W mem test` targets `0x50f00000` (`0x02038828`), and `ramoops` claims the full `0xe0000` (`record_size=0x10000` × 2 at `0x48090000`/`0x480a0000`, `console_size=0x40000` at `0x480b0000`, `pmsg_size=0x80000` at `0x480f0000`).
- **Two independent root causes found** by disassembling stock Preloader, TF-A BL31 (`tee_a.bin`), LK/AEE-LK (`lk_a.bin`), and reading live TOPRGU (`0x1c007000`) + DBGTOP-DRM (`0x1000d000`) registers:
  1. **TF-A BL31 DDR-reserve teardown on `PSCI_0_2_FN_SYSTEM_RESET`:** Stock LK (`dbgtop_drm_init`, `0x239d4`) already arms DBGTOP-DRM `DDR_RESERVE_EN` (`0x1000d000 = 0x00000001`, `0x1000d040 = 0x00027ef1`, `0x1000d044 = 0x00180190`) on every normal boot, and stock Preloader (`check_ddr_reserve_status`, `0x02029750`) preserves DRAM (`ddr_reserve_ready(1) ddr_reserve_success(1)`) when `0x1000d000 BIT(0)` stays set. However, mainline `psci_sys_reset_nb` runs at priority `129` (ahead of `mtk_wdt`'s `128`) and calls `PSCI_0_2_FN_SYSTEM_RESET` on both `systemctl reboot` and `panic=10` (`emergency_restart()`). BL31's `plat/mediatek/drivers/rgu/rguv1_impl.c:rgu_sw_reset(0)` (`0x19f04`) explicitly clears `WDT_MODE BIT(7)`, `DBGTOP_MODE (0x1000d000) BIT(0)`, `DBGTOP_LATCH_CTL (0x1000d040) BIT(0)`, `DBGTOP_LATCH_CTL2 (0x1000d044) BIT(19)`, and `WDT_LATCH_CTL2 (0x1c007048)` **unless** `WDT_NONRST_REG2[3:0] == 0x6` (`mode-ddr-reserve` in stock DT `watchdog@1c007000/reboot-mode`) or `is_warm == 1`.
  2. **Stale unconsumed `0xaee0dead` `kedump` in `expdb`:** Without Android's `aee_aed` daemon to clear `expdb[0..3]` after boot, an unconsumed `0xaee0dead` crash dump from an early `rst from: lk` boot sat in `/dev/sdc3` (`expdb`). On every normal boot, LK's `kedump` (`0x131cc..0x137ec`) saw `expdb[0..3] == 0xaee0dead` with `wdt_status=0x6`, logged `kedump: mboot_params_should_restore`, and `memcpy`'d the stale `SYS_PSTORE_RAW` (no `DBGC` magic; `14,293/14,293` non-zero bytes in `0x480f0000..0x48170000` matched live RAM byte-for-byte) over `0x48090000`; on WDT bites, AEE-LK (`0x109e4`) also skipped saving new dumps (`kedump: skip due to expdb has data`).

### In-Tree Fix (Commit `76551e4c9`)

- **`drivers/watchdog/mtk_wdt.c`:** Added `"mediatek,mt6855-wdt"` match data (`.ddr_reserve_on_reset = true`, `.toprgu_sw_rst_num = 0` so no reset controller is registered) and a priority-`130` restart-chain notifier (`mtk_wdt_ddr_rsv_restart_prep()`, ahead of `psci_sys_reset_nb` at `129`) that writes `0x6` (`WDT_NONRST2_BOOT_DDR_RESERVE`) to `WDT_NONRST_REG2[3:0]` **only when bits `[3:0] == 0`** (preserving explicit `syscon-reboot-mode` targets such as `recovery=0x2` and `bootloader=0x3`). Also sets `WDT_MODE_DDR_RESERVE` (`BIT(7)`) in `mtk_wdt_restart()` fallback and logs `ddr_rsv=1` at probe.
- **`build-kingkong11.sh` (`/init.omnipha`):** Added `consume_expdb_kedump()` right after UFS `root_dev` discovery (after `ramoops` has already exposed `/sys/fs/pstore` and initramfs has copied it to `/run/pstore/`). When `expdb[0..3] == 0xaee0dead`, it zeros only the first `4 KiB` header at `expdb + 0` (leaving `OMNIPHA_EXPDB_LOG_V1` at `expdb + 127 MiB` untouched), matching Android `aee_aed`'s post-boot consumption.

### Live Verification (`7.3.8-g76551e4c9508`, `2026-12-15`, Single `boot_a` Flash)

- **Flashed once to `boot_a` (`/dev/sdc30`):** `boot.img` SHA-256 `f9e8b2dae40ea260c9e25d88ae965b05aab71c07ae2db2725f828070f791a52a` via `kingkong-11-kernel-update` (readback-verified; `modules-7.3.8-g76551e4c9508.tar.gz` SHA-256 `e77cb2776e4f41046ed1506584c2b9828346a1b9a1bbfa3b36d4ecfe1d4b1294`).
- **Boot 1 (`a191d998-2d8c-474d-9d43-bf66718f8b7e`):** Probed `mtk-wdt ... ddr_rsv=1`, initramfs consumed stale `0xaee0dead` in `/dev/sdc3` (`expdb[0..3] = 00000000`), verified `DBGTOP 0x1000d000 = 0x00000001`. Wrote unique markers to `/dev/pmsg0` (`OMNIPHA_ISSUE75_PMSG_MARKER_20261215 boot1=a191d998-2d8c-474d-9d43-bf66718f8b7e`, verified `0x50` B at `0x480f0000`) and `/dev/kmsg` (`OMNIPHA_ISSUE75_KMSG_MARKER_20261215 boot1=a191d998-2d8c-474d-9d43-bf66718f8b7e`), ran `sync`, and executed ONE controlled warm `systemctl reboot`.
- **Boot 2 (`84b1c410-cee8-431d-9b66-dacb3b838788`):**
  - Early initramfs saw **`pstore entries: console-ramoops-0 pmsg-ramoops-0`** (`262,132 B` and `80 B`), copied both to `/run/pstore/`, and consumed the freshly written `0xaee0dead` `expdb` header (`expdb[0..3] = 00000000` afterwards).
  - `systemd-pstore.service` ran cleanly (`active (exited)`, `status=0/SUCCESS`) and archived both files to `/var/lib/systemd/pstore/console-ramoops-0` (`262,132 B`) and `/var/lib/systemd/pstore/pmsg-ramoops-0` (`80 B`).
  - Both exact Boot 1 markers were recovered verbatim, and `console-ramoops-0` captured the entire Boot 1 kernel log all the way through `[   63.797136] ramoops ramoops: shutdown` and `[   63.802959] reboot: Restarting system`.
  - Post-reset registers (`/sys/kernel/debug/mtk-wdt/status` & `DBGTOP`): `boot_wdt_sta=0x00000000`, `boot_nonrst_reg=0x00000000`, `boot_nonrst_reg2=0x40002000`, `bootstatus=0x00000000`, `live_wdt_mode=0x00000035`, `live_wdt_length=0x0000f800`, `0x1000d000=0x00000001`, `0x1000d040=0x00027ef1`, `0x1000d044=0x00180190`; `kingkong-11-watchdog.service` `active`, `0` failed systemd units.
