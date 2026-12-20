# MT6855 post-reboot handoff #4 (#107 Phase C cold boot)

## Why
Worker `42e5f10f` finished the #107 DPMAIF pit_seq-wrap fix and passed live Phase A
(sustained >1000 RX packets on wwan0, 0 pit_seq mismatch, ksoftirqd idle). It ended
PACKAGE_BLOCKED only because the Phase C cold-boot reboot cannot be executed from inside
the on-device agy session. Supervisor performs the reboot.

## Verified before reboot (2026-12-20 ~16:55Z, boot a3c55e85)
- HEAD `70a0e9485` == origin/main, worktree clean, 5 stashes intact.
- All 5 installed `.ko` (`mtk-dpmaif-{desc,plat,net,data}.ko`, `mtk-md1-boot.ko`) carry the
  full vermagic `7.3.8-00056-g845a69a53e29 SMP preempt mod_unload aarch64`.
- Prior modules backed up at `/var/backups/kingkong11-dpmaif-107-20261220T162301Z`.
- Dry run of the Phase C script on the current boot: `pass:true`, 24/24 HTTP 206,
  rx_packets_delta 3701, idle_softirq_delta 1, 0 mismatch, 0 panics.
- `/usr/local/sbin/kingkong-11-reboot-verify` patched to accept `registered|connected`
  (backup: `/var/backups/kingkong-11-reboot-verify.bak-20261220T1740Z`).

## Armed for the cold boot
- `kingkong-11-phase-c-107.service` (enabled, oneshot, TimeoutStartSec=1800) runs
  `/usr/local/sbin/kingkong-11-phase-c-107` after `kingkong-11-modem.service` and writes
  numbers-only evidence to `/var/lib/kingkong-11/phase-c-107.json` (mode 600).
- `kingkong-11-reboot-verify.service` (enabled) writes `/var/lib/kingkong-11/reboot-verify.json`.

## What the next supervisor run must check
1. New `boot_id` != a3c55e85 and `uname -r` == 7.3.8-00056-g845a69a53e29.
2. `/var/lib/kingkong-11/phase-c-107.json`: `pass:true`, `pit_seq_end_ok:true`
   (`pit_seq_end=(0x000000ff->0x000000fb)` in the probe log), `mm_ok:true`,
   `rx_packets_delta` > 1000 with NO mtk_md1_boot reload, `pit_seq_mismatch` 0,
   `panics` 0.
3. `/var/lib/kingkong-11/reboot-verify.json`: `pass:true`.
4. Deck indicator up, all services active, 18/18 host tests, worktree clean.
5. If green: close #107 with the evidence comment, re-test and close #103 (inbound +
   outbound Telegram round-trip over wwan0), then disable
   `kingkong-11-phase-c-107.service` and stop the worker (rule 7 end condition).
6. If not green: do NOT reboot again blindly; record evidence on #107 and write the next
   measurable assignment.

## Constraints carried forward
No boot_a/boot_b flash, no nvdata/protect_f/protect_s/md1img_a/nvcfg writes, no force-push,
keep `/root/boot_a-rollback-7.3.8-g76551e4c9508.img` and all 5 stashes. No identifiers,
APN, PLMN, addresses or checksums into chat, issues, logs or git.
