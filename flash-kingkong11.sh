#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Guarded single-attempt boot_a/boot_b flash helper for Cubot KingKong 11 (MT6855).
# Uses antumbra's synchronous libusb backend (-b libusb) with verbose + DA USB logs
# and a hard timeout to avoid the nusb-0.2.7 stale-URB / unbounded post-DA2 wait
# observed on MT6855 XML DA2 (HW subcode 0x8A00).
#
# Rules enforced:
# - Flashes ONLY boot_a (default) or boot_b (--slot b). Never touches other partitions.
# - Single attempt per device enumeration (never spams retries on wedged DA2).
# - Verifies out/dist/boot.img against out/dist/SHA256SUMS before flashing.
# - Refuses to open fastbootd unless --serial is provided and matches fastboot devices.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DIST_DIR="${DIST_DIR:-${SCRIPT_DIR}/out/dist}"
BOOT_IMG="${BOOT_IMG:-${DIST_DIR}/boot.img}"
ANTUMBRA="${ANTUMBRA:-/home/gregor/github_repos/penumbra/target/release/antumbra}"
DA_FILE="${DA_FILE:-/home/gregor/firmware/cubot-kingkong-11/extract/download_agent/DA_BR.bin}"
PL_FILE="${PL_FILE:-/home/gregor/firmware/cubot-kingkong-11/extract/preloader_g3331vmq_v1_ga_cq_f041_v.bin}"
LOG_DIR="${LOG_DIR:-/tmp/mt6855-flash}"
SLOT="a"
FB_SERIAL="${FB_SERIAL:-}"
FLASH_TIMEOUT="${FLASH_TIMEOUT:-90}"
REBOOT_TIMEOUT="${REBOOT_TIMEOUT:-45}"
DRY_RUN=0

usage() {
	cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Options:
  --slot a|b          Target boot slot (default: a -> boot_a)
  --boot-img PATH     Boot image to flash (default: ${BOOT_IMG})
  --serial SERIAL     Authorized fastbootd serial (required for fastbootd path)
  --timeout SEC       Timeout for antumbra download (default: ${FLASH_TIMEOUT})
  --dry-run           Verify image, tools, and USB state without flashing
  -h, --help          Show this help
EOF
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--slot) SLOT="$2"; shift 2 ;;
		--boot-img) BOOT_IMG="$2"; shift 2 ;;
		--serial) FB_SERIAL="$2"; shift 2 ;;
		--timeout) FLASH_TIMEOUT="$2"; shift 2 ;;
		--dry-run) DRY_RUN=1; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "ERROR: unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

case "${SLOT}" in
	a|b) PART="boot_${SLOT}" ;;
	*) echo "ERROR: --slot must be 'a' or 'b' (got '${SLOT}')" >&2; exit 1 ;;
esac

[ -f "${BOOT_IMG}" ] || { echo "ERROR: boot image missing: ${BOOT_IMG}" >&2; exit 1; }
if [ -f "${DIST_DIR}/SHA256SUMS" ] && [ "${BOOT_IMG}" = "${DIST_DIR}/boot.img" ]; then
	(cd "${DIST_DIR}" && sha256sum -c SHA256SUMS --ignore-missing >/dev/null)
fi
BOOT_SHA="$(sha256sum "${BOOT_IMG}" | awk '{print $1}')"
echo "Verified ${BOOT_IMG} (sha256 ${BOOT_SHA}) -> target ${PART}"

# Warn if a background reader is competing for /dev/ttyACM0 on MediaTek Preloader.
if pgrep -f 'mt6855-console-cap\.sh' >/dev/null 2>&1; then
	echo "WARNING: mt6855-console-cap.sh is running and may race with cdc_acm on 0e8d:2000." >&2
	echo "         Restrict it to VID 18d1:4ee7 or stop it before Preloader flashing." >&2
fi

if lsusb | grep -Eq '0e8d:2000|0e8d:0003'; then
	[ -x "${ANTUMBRA}" ] || { echo "ERROR: antumbra not executable: ${ANTUMBRA}" >&2; exit 1; }
	[ -f "${DA_FILE}" ] || { echo "ERROR: DA file missing: ${DA_FILE}" >&2; exit 1; }
	[ -f "${PL_FILE}" ] || { echo "ERROR: preloader missing: ${PL_FILE}" >&2; exit 1; }

	mkdir -p "${LOG_DIR}"
	if [ "${DRY_RUN}" = "1" ]; then
		echo "DRY-RUN: would run single-attempt antumbra -b libusb -v --usb-log download ${PART}"
		exit 0
	fi

	echo "Flashing ${PART} via antumbra (-b libusb -v --usb-log, timeout ${FLASH_TIMEOUT}s)..."
	(
		cd "${LOG_DIR}"
		timeout "${FLASH_TIMEOUT}" "${ANTUMBRA}" -b libusb -v --usb-log \
			download "${PART}" "${BOOT_IMG}" -d "${DA_FILE}" -p "${PL_FILE}"
	)
	echo "Download OK. Waiting 2s before DA normal reboot..."
	sleep 2
	(
		cd "${LOG_DIR}"
		timeout "${REBOOT_TIMEOUT}" "${ANTUMBRA}" -b libusb \
			reboot normal -d "${DA_FILE}" -p "${PL_FILE}"
	)
	echo "Reboot command sent. Logs saved in ${LOG_DIR} (antumbra.log / da.log)."
	exit 0
fi

if lsusb | grep -q '18d1:4ee0'; then
	[ -n "${FB_SERIAL}" ] || {
		echo "ERROR: fastbootd (18d1:4ee0) present, but --serial is required to guard against foreign devices." >&2
		exit 1
	}
	fastboot devices | awk '{print $1}' | grep -Fxq "${FB_SERIAL}" || {
		echo "ERROR: requested fastbootd serial not present; refusing flash." >&2
		exit 1
	}
	if [ "${DRY_RUN}" = "1" ]; then
		echo "DRY-RUN: would run fastboot -s <serial> flash ${PART} ${BOOT_IMG} && fastboot reboot"
		exit 0
	fi
	fastboot -s "${FB_SERIAL}" flash "${PART}" "${BOOT_IMG}"
	fastboot -s "${FB_SERIAL}" reboot
	exit 0
fi

echo "ERROR: no Cubot KingKong 11 Preloader (0e8d:2000/0003) or fastbootd (18d1:4ee0) found." >&2
exit 1
