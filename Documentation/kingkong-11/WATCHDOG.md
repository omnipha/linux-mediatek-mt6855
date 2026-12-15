# Cubot KingKong 11 (`kingkong-11`, MT6855) — Watchdog & Reset Stability (`#71`)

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
  - Controlled warm-reboot `ramoops`/`pstore` retention test (`boot_id 7e1bea12... → 1017cf2b...`, `2026-12-15`): DT `reserved-memory/mblock-10-pstore` is `0x48090000` (`0xe0000` B, `no-map`, `"mediatek,pstore"`), matching `ramoops` (`record_size=0x10000`, `console_size=0x40000`, `pmsg_size=0x80000`, `max_reason=2`, `ramoops-1` console, `/dev/pmsg0`). Writing unique markers to both `/dev/pmsg0` and `/dev/kmsg` followed by `sync` and ONE controlled warm `systemctl reboot` still yielded an **empty** `/sys/fs/pstore` (`(no pstore files present)` in early initramfs at `t = 2.55 s`, `/run/pstore` and `/var/lib/systemd/pstore` empty). MT6855 Preloader does not preserve `0x48090000` across warm resets under mainline `mtk_wdt` (no TOPRGU DDR-reserve self-refresh handoff); empty `/sys/fs/pstore` therefore cannot rule out a panic/WDT reset, making continuous host-side `/dev/ttyACM0` (`ttyGS0`) console logging required.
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

### Verdict & Candidate Ruling

- **Verdict for `#71` historical resets: UNDETERMINED** (no kernel flash performed; `#71` remains **OPEN**).
- **Candidate (a) — userspace watchdog kicker missing/starved:** **Ruled out.** `kingkong-11-watchdog.service` is active on every boot (`RR 50`, `OOMScoreAdjust=-900`, `60 s / 15 s`), showed zero starvation across `240 s` of sustained full-res capture (`timeleft` stayed `48–58 s`), and boot `-1` reset after `20 min 43 s` while completely idle.
- **Candidate (c) — `usb0` gadget / TCPM re-enumeration:** **Ruled out.** `tcpm-5-004e` remained in `SNK_READY` with `0` VBUS/role bounces, `usb0` SSH stayed uninterrupted across both attempts, and historical boots `-2`/`-1` had zero `musb`/`tcpm`/`usb0` errors. SSH hanging without TCP RST is a normal effect of any abrupt reset when `ServerAliveInterval` is unset.
- **Candidate (d) — `mtk_wdt` reset-controller / `syscon-reboot-mode` write:** **Ruled out.** `1c007000.watchdog` matches `"mediatek,mt6589-wdt"` with `.data = NULL`, so `mtk_wdt.c` registers **no reset controller**. `syscon-reboot-mode` only writes `WDT_NONRST_REG2[3:0]` inside a `reboot_notifier` callback, and `mt6855-seninf`/`mt6855-camsv` have no reset-controller or syscon references.
- **Candidate (b) — genuine kernel hang / WDT bite / PMIC reset:** **Not confirmed and not fully ruled out.** `WDT_STA=0` and `WDT_NONRST_REG=0` after `18:04:55` (plus empty `/sys/fs/pstore`) match a PMIC-level reset rather than a TOPRGU WDT bite (`0x80000000`) or `panic=10` SW WDT reset (`0x40000000`), but `mtk_wdt.c` does not expose `bootstatus` and no live serial console capture existed during the two historical resets.

### Incidental Finding: `mt6855-camsv` `SCHED_FIFO 50` CPU 0 Starvation — FIXED (`#72` CLOSED)

During both initial `#71` repro runs (`7.3.8-g279f568273c6`), `mt6855_camsv_irq_thread()` (`drivers/media/platform/mediatek/seninf/mt6855-camsv.c`) ran `mt6855_camsv_rshift10_buf()` — an uncached CPU read-modify-write across `16–24 MB` of `vb2_dma_contig` memory (`153–229 ms/frame`) — inside a **`SCHED_FIFO` priority 50** threaded IRQ (`irq/202-1a092000.camsv2_legacy`) on CPU 0 while `sched_rt_runtime_us = 1000000` (100% RT bandwidth). This starved CPU 0 CFS threads (`spi2` kthread), causing **384–714 `sh5001 spi2.0: SPI transfer timed out` errors** and repeatedly putting `iio-sensor-proxy` in `D` state.

Commit `60fafa978` (`7.3.8-gcde57271e2cb`, `2026-12-15`) replaced the threaded RT IRQ with a minimal hard-IRQ handler (`devm_request_irq()`) queueing `mt6855_camsv_done_work()` onto a dedicated ordered unbound workqueue (`devm_alloc_ordered_workqueue(..., "%s-rshift", 0, ...)`), cleanly cancelled in `mt6855_camsv_stop_streaming()`. Live verification with continuous host `/dev/ttyACM0` console capture (`boot_id 1017cf2b-5e19-41cb-868e-cbb6c31ee46b`):

| Capture | Sensor & stream | Duration | Frames | Reboot? | `irq/*camsv*` RT thread | `rshift10` CFS worker | `sh5001 spi2.0` timeouts | `spi2` IRQ 167 Δ | `iio-sensor-proxy` `D` |
|---|---|---|---|---|---|---|---|---|---|
| 1 | `cam -c 2` (`imx355`, `3276×2464 XBGR8888`, `3280×2464` raw) | `95 s` (`up 204.2→302.4 s`) | `556` (`err=0`) | **No** (`acm0` `5,071 B`, `0` err) | None (`0%` CPU 0) | `kworker/u32:10+...rshift` (`TS`, `ni=0`, CPU 7) | **`0`** (before: `384`) | `+420` (`828→1248`) | `0` (`Ssl`) |
| 2 | `cam -c 4` (`s5khm2sp`, `3276×2464 XBGR8888`, `4000×3000` raw) | `95 s` (`up 320.0→418.0 s`) | `374` (`err=0`) | **No** (`acm0` `3,549 B`, `0` err) | None (`0%` CPU 0) | `kworker/u32:5+...rshift` (`TS`, `ni=0`, CPU 6) | **`0`** (before: `714`) | `+420` (`1323→1743`) | `0` (`Ssl`) |

### Remaining Gap to Close `#71`

1. `mtk_wdt` observability (`cde57271e`, `/sys/kernel/debug/mtk-wdt/status` + `bootstatus` + boot `dmesg`) is now live, and `ramoops` non-retention across warm reset is confirmed.
2. No unexpected reset occurred across the `190 s` full-res captures (with continuous host `/dev/ttyACM0` capture) or the `468 s` boot. `#71` remains **OPEN** (verdict on historical resets undetermined) until an unexpected reset is captured live on host `/dev/ttyACM0` with `mtk-wdt/status` readback on the subsequent boot.
