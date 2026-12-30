#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Build the MT6855 / MT6631 CONNAC 1.x out-of-tree WiFi module stack natively
# against this repository's built arm64 kernel (O=out, LLVM=1).
#
# Sources are staged read-only from the beryl MT6855 reference port
# (~/github_repos/beryl-mainline-linux/drivers/) into a scratch workspace,
# rewriting beryl's /work/wifi_port include paths to the local scratch path.
#
# Produces in OUT_MOD_DIR (default: <out>/wifi-modules):
#   - btif_drv.ko
#   - mtk_wifi_shim.ko
#   - wmt_drv.ko
#   - wmt_chrdev_wifi.ko
#   - wlan_drv_gen4m_6855.ko
#   - hci_mtk_stp.ko
#   - mtk_gnss_stp_probe.ko (when WMT_GPS_SUPPORT=1)
#   - mtk_fm_stp_probe.ko (when WMT_FM_SUPPORT=1)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
BERYL_DIR="${BERYL_DIR:-${HOME}/github_repos/beryl-mainline-linux}"
OUT_DIR="${OUT_DIR:-${REPO_ROOT}/out}"
OUT_MOD_DIR="${OUT_MOD_DIR:-${OUT_DIR}/wifi-modules}"
SCRATCH="${SCRATCH:-/tmp/mt6855-wifi-build}"
JOBS="${JOBS:-$(nproc)}"
WLAN_DBG_LEVEL="${WLAN_DBG_LEVEL:-0x03}"
# Source-only / gated next-cycle patch (Documentation/kingkong-11/wlan-quiet-rx-replay.diff).
# Activating it on the device requires rebuilding wlan_drv_gen4m_6855.ko and an
# owner-approved flash/reload window; WITH_WIFI_MODULES=0 by default in build-kingkong11.sh.
WLAN_QUIET_RX_REPLAY="${WLAN_QUIET_RX_REPLAY:-1}"
WMT_GPS_SUPPORT="${WMT_GPS_SUPPORT:-0}"
WMT_FM_SUPPORT="${WMT_FM_SUPPORT:-0}"
BUILD_WLAN="${BUILD_WLAN:-1}"

case "${WLAN_QUIET_RX_REPLAY}" in
	0|1) ;;
	*)
		echo "ERROR: WLAN_QUIET_RX_REPLAY must be 0 or 1 (got '${WLAN_QUIET_RX_REPLAY}')" >&2
		exit 1
		;;
esac

[ -d "${BERYL_DIR}/drivers/wmt_drv" ] || {
	echo "ERROR: beryl WiFi sources not found under ${BERYL_DIR}/drivers" >&2
	exit 1
}
[ -f "${OUT_DIR}/Module.symvers" ] || {
	echo "ERROR: ${OUT_DIR}/Module.symvers missing; build the kernel first with CONFIG_MODULES=y" >&2
	exit 1
}

# Stale generated headers in the source tree shadow OUT_DIR/include/generated/
# during out-of-tree M= builds (issue #98). Refuse to build unless clean.
REPO_REAL="$(realpath "${REPO_ROOT}")"
OUT_REAL="$(realpath "${OUT_DIR}")"
if [ "${OUT_REAL}" != "${REPO_REAL}" ]; then
	for stale in "${REPO_ROOT}/include/generated" "${REPO_ROOT}/include/config"; do
		if [ -e "${stale}" ]; then
			echo "ERROR: stale source-tree generated headers at ${stale}; remove them so OUT_DIR=${OUT_DIR} headers are not shadowed (issue #98)" >&2
			exit 1
		fi
	done
fi

EXPECTED_VERMAGIC="$(python3 - "${OUT_DIR}" <<'PY'
import re
import sys
from pathlib import Path

out = Path(sys.argv[1])
cfg_path = out / ".config"
hdr_path = out / "include" / "generated" / "autoconf.h"
rel_path = out / "include" / "config" / "kernel.release"
for p in (cfg_path, hdr_path, rel_path):
    if not p.is_file():
        sys.exit(f"ERROR: missing {p}; run kernel build / modules_prepare first")

cfg = {}
for line in cfg_path.read_text(encoding="utf-8", errors="replace").splitlines():
    m = re.match(r"^(CONFIG_[A-Z0-9_]+)=(y|m)$", line)
    if m:
        cfg[m.group(1)] = m.group(2)

hdr_txt = hdr_path.read_text(encoding="utf-8", errors="replace")
hdr_on = set(re.findall(r"^#define (CONFIG_[A-Z0-9_]+)(?:_MODULE)? 1$", hdr_txt, re.M))

for sym in ("CONFIG_SMP", "CONFIG_PREEMPT_RT", "CONFIG_PREEMPT_BUILD", "CONFIG_MODULE_UNLOAD", "CONFIG_MODVERSIONS"):
    cfg_y = cfg.get(sym) == "y"
    hdr_y = sym in hdr_on
    if cfg_y != hdr_y:
        sys.exit(f"ERROR: stale {hdr_path}: {sym} is {cfg_y} in .config but {hdr_y} in autoconf.h (issue #98)")

krel = rel_path.read_text(encoding="utf-8").strip()
if not krel:
    sys.exit(f"ERROR: empty {rel_path}")

tokens = [krel]
if cfg.get("CONFIG_SMP") == "y":
    tokens.append("SMP")
if cfg.get("CONFIG_PREEMPT_RT") == "y":
    tokens.append("preempt_rt")
elif cfg.get("CONFIG_PREEMPT_BUILD") == "y":
    tokens.append("preempt")
if cfg.get("CONFIG_MODULE_UNLOAD") == "y":
    tokens.append("mod_unload")
if cfg.get("CONFIG_MODVERSIONS") == "y":
    tokens.append("modversions")
tokens.append("aarch64")
print(" ".join(tokens))
PY
)"
[ -n "${EXPECTED_VERMAGIC}" ] || {
	echo "ERROR: could not compute expected vermagic from ${OUT_DIR}" >&2
	exit 1
}

verify_ko_vermagic() {
	local ko="$1"
	local actual
	[ -f "${ko}" ] || {
		echo "ERROR: module missing: ${ko} (issue #98)" >&2
		exit 1
	}
	actual="$(python3 - "${ko}" <<'PY'
import re
import sys

data = open(sys.argv[1], "rb").read()
m = re.search(rb"vermagic=([^\x00\n]+)", data)
print(m.group(1).decode(errors="replace").strip() if m else "")
PY
)"
	if [ "${actual}" != "${EXPECTED_VERMAGIC}" ]; then
		echo "ERROR: ${ko} vermagic '${actual}' != expected '${EXPECTED_VERMAGIC}' (issue #98)" >&2
		exit 1
	fi
}

echo "== Staging beryl MT6855 WiFi sources into ${SCRATCH} =="
rm -rf "${SCRATCH}"
mkdir -p "${SCRATCH}/wifi_port" "${SCRATCH}/out" "${OUT_MOD_DIR}"
rm -f "${OUT_MOD_DIR}"/*.ko
for d in btif_drv compat_inc mtk_wifi_shim wmt_drv wmt_chrdev_wifi wlan_gen4m; do
	cp -R "${BERYL_DIR}/drivers/${d}" "${SCRATCH}/wifi_port/${d}"
done
chmod -R u+w "${SCRATCH}"

# Rewrite beryl's container-only /work/wifi_port include paths to our local scratch path.
sed -i "s|/work/wifi_port|${SCRATCH}/wifi_port|g" \
	"${SCRATCH}/wifi_port/wmt_drv/Kbuild" \
	"${SCRATCH}/wifi_port/wmt_chrdev_wifi/Kbuild" \
	"${SCRATCH}/wifi_port/wlan_gen4m/Makefile"

patch_wlan_quiet_rx_replay() {
	local que_mgt="$1"
	local old='DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\n");'
	local new='DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\n");'
	[ -f "${que_mgt}" ] || {
		echo "ERROR: missing ${que_mgt} for WLAN_QUIET_RX_REPLAY patch" >&2
		exit 1
	}
	grep -qF "${old}" "${que_mgt}" || {
		echo "ERROR: expected qmHandleRxReplay WARN log line not found in ${que_mgt}" >&2
		exit 1
	}
	python3 - "${que_mgt}" <<'PY'
import sys
from pathlib import Path

path = Path(sys.argv[1])
old = r'DBGLOG_LIMITED(QM, WARN, "Drop BC replay packet!\n");'
new = r'DBGLOG_LIMITED(QM, TRACE, "Drop BC replay packet!\n");'
text = path.read_text(encoding="utf-8", errors="replace")
count = text.count(old)
if count != 1:
    sys.exit(f"ERROR: expected exactly 1 qmHandleRxReplay WARN line in {path}, found {count}")
path.write_text(text.replace(old, new, 1), encoding="utf-8")
PY
	grep -qF "${new}" "${que_mgt}" || {
		echo "ERROR: failed to verify WLAN_QUIET_RX_REPLAY patch in ${que_mgt}" >&2
		exit 1
	}
}

if [ "${WLAN_QUIET_RX_REPLAY}" = "1" ]; then
	echo "== Demoting qmHandleRxReplay drop log WARN->TRACE in staged wlan_gen4m (#119) =="
	patch_wlan_quiet_rx_replay "${SCRATCH}/wifi_port/wlan_gen4m/nic/que_mgt.c"
fi

if [ "${WMT_GPS_SUPPORT}" = "1" ]; then
	echo "== Enabling CFG_FUNC_GPS_SUPPORT=1 (CFG_FUNC_GPSL5_SUPPORT=0) in wmt_drv =="
	WMT_FUNC_H="${SCRATCH}/wifi_port/wmt_drv/common_main/core/include/wmt_func.h"
	sed -i 's/^#define CFG_FUNC_GPS_SUPPORT 0$/#define CFG_FUNC_GPS_SUPPORT 1/' "${WMT_FUNC_H}"
	grep -q '^#define CFG_FUNC_GPS_SUPPORT 1$' "${WMT_FUNC_H}" || {
		echo "ERROR: failed to enable CFG_FUNC_GPS_SUPPORT=1 in ${WMT_FUNC_H}" >&2
		exit 1
	}
	grep -q '^#define CFG_FUNC_GPSL5_SUPPORT 0$' "${WMT_FUNC_H}" || {
		echo "ERROR: expected CFG_FUNC_GPSL5_SUPPORT=0 in ${WMT_FUNC_H}" >&2
		exit 1
	}
fi

if [ "${WMT_FM_SUPPORT}" = "1" ]; then
	echo "== Enabling CFG_FUNC_FM_SUPPORT=1 in wmt_drv =="
	WMT_FUNC_H="${SCRATCH}/wifi_port/wmt_drv/common_main/core/include/wmt_func.h"
	sed -i 's/^#define CFG_FUNC_FM_SUPPORT 0$/#define CFG_FUNC_FM_SUPPORT 1/' "${WMT_FUNC_H}"
	if grep -q '^#define CFG_FUNC_FM_SUPPORT 0$' "${WMT_FUNC_H}" || \
	   ! grep -q '^#define CFG_FUNC_FM_SUPPORT 1$' "${WMT_FUNC_H}"; then
		echo "ERROR: failed to enable CFG_FUNC_FM_SUPPORT=1 in ${WMT_FUNC_H}" >&2
		exit 1
	fi
fi

# Strip any gcc-only -mstack-protector-guard flags incompatible with clang/per-task
# and silence clang-specific non-fatal warnings in vendor code.
CLANG_QUIET="-Wno-strict-prototypes -Wno-old-style-definition -Wno-unused-variable -Wno-unused-function -Wno-unused-but-set-variable -Wno-missing-prototypes -Wno-enum-conversion -Wno-format -Wno-incompatible-pointer-types -Wno-int-conversion -Wno-sometimes-uninitialized -Wno-uninitialized -Wno-tautological-compare -Wno-shift-overflow -Wno-logical-not-parentheses -Wno-parentheses-equality -Wno-switch -Wno-address-of-packed-member -Wno-implicit-fallthrough -Wno-pointer-sign -Wno-empty-body -Wno-missing-declarations -Wno-gnu-variable-sized-type-not-at-end -Wno-fortify-source -Wno-error=strict-prototypes"

build_one() {
	local dir="$1"
	local extra_cfg="${2:-}"
	local extra_kcflags="${3:-}"
	local symvers="${4:-}"
	local log="${SCRATCH}/out/build-${dir}.log"

	echo "--- Building ${dir} ---"
	# shellcheck disable=SC2086
	if ! make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 \
		M="${SCRATCH}/wifi_port/${dir}" \
		KCFLAGS="${CLANG_QUIET} ${extra_kcflags}" \
		${symvers:+KBUILD_EXTRA_SYMBOLS="${symvers}"} \
		${extra_cfg} \
		modules </dev/null >"${log}" 2>&1; then
		echo "BUILD FAILED: ${dir} (log: ${log})" >&2
		tail -n 40 "${log}" >&2
		exit 1
	fi

	local found=0
	while IFS= read -r ko; do
		cp -f "${ko}" "${SCRATCH}/out/"
		found=1
	done < <(find "${SCRATCH}/wifi_port/${dir}" -name '*.ko')
	if [ -f "${SCRATCH}/wifi_port/${dir}/Module.symvers" ]; then
		cp -f "${SCRATCH}/wifi_port/${dir}/Module.symvers" "${SCRATCH}/out/${dir}.symvers"
	fi
	[ "${found}" -eq 1 ] || { echo "ERROR: no .ko produced for ${dir}" >&2; tail -n 20 "${log}" >&2; exit 1; }
}

build_one btif_drv "CONFIG_MTK_BTIF=m"
build_one mtk_wifi_shim
build_one wmt_drv "" "" "${SCRATCH}/out/btif_drv.symvers ${SCRATCH}/out/mtk_wifi_shim.symvers"
build_one wmt_chrdev_wifi "" "" "${SCRATCH}/out/wmt_drv.symvers ${SCRATCH}/out/mtk_wifi_shim.symvers"

if [ "${BUILD_WLAN}" = "1" ]; then
	WLAN_GEN4M_CFG="WLAN_CHIP_ID=6855 MTK_COMBO_CHIP=SOC2_1X1 CONFIG_MTK_COMBO_WIFI_HIF=axi WM_RAM=mobile MTK_ANDROID_WMT=y"
	WLAN_GEN4M_KCFLAGS="-fno-stack-protector -DCFG_DEFAULT_DBG_LEVEL=${WLAN_DBG_LEVEL}"
	WLAN_GEN4M_SYMVERS="${SCRATCH}/out/wmt_drv.symvers ${SCRATCH}/out/wmt_chrdev_wifi.symvers ${SCRATCH}/out/mtk_wifi_shim.symvers"

	build_one wlan_gen4m "${WLAN_GEN4M_CFG}" "${WLAN_GEN4M_KCFLAGS}" "${WLAN_GEN4M_SYMVERS}"
fi

# Build our in-repo GPL Bluetooth HCI-over-STP driver strictly with W=1 (0 warnings).
HCI_STP_SRC="${REPO_ROOT}/drivers/bluetooth/hci_mtk_stp"
if [ -f "${HCI_STP_SRC}/Kbuild" ]; then
	echo "--- Building hci_mtk_stp (W=1) ---"
	cp -R "${HCI_STP_SRC}" "${SCRATCH}/wifi_port/hci_mtk_stp"
	if ! make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 W=1 \
		M="${SCRATCH}/wifi_port/hci_mtk_stp" \
		KBUILD_EXTRA_SYMBOLS="${SCRATCH}/out/wmt_drv.symvers" \
		modules >"${SCRATCH}/out/build-hci_mtk_stp.log" 2>&1; then
		echo "BUILD FAILED: hci_mtk_stp (log: ${SCRATCH}/out/build-hci_mtk_stp.log)" >&2
		cat "${SCRATCH}/out/build-hci_mtk_stp.log" >&2
		exit 1
	fi
	cp -f "${SCRATCH}/wifi_port/hci_mtk_stp/hci_mtk_stp.ko" "${OUT_MOD_DIR}/"
fi

# Build our in-repo GPL GNSS STP diagnostic probe strictly with W=1 (0 warnings)
# when WMT_GPS_SUPPORT=1.
GNSS_PROBE_SRC="${REPO_ROOT}/drivers/soc/mediatek/mtk_gnss_stp_probe.c"
GNSS_PROBE_HDR="${REPO_ROOT}/drivers/soc/mediatek/mtk_gnss_stp_probe.h"
if [ "${WMT_GPS_SUPPORT}" = "1" ] && [ -f "${GNSS_PROBE_SRC}" ] && [ -f "${GNSS_PROBE_HDR}" ]; then
	echo "--- Building mtk_gnss_stp_probe (W=1) ---"
	mkdir -p "${SCRATCH}/wifi_port/mtk_gnss_stp_probe"
	cp -f "${GNSS_PROBE_SRC}" "${GNSS_PROBE_HDR}" "${SCRATCH}/wifi_port/mtk_gnss_stp_probe/"
	printf '%s\n' '# SPDX-License-Identifier: GPL-2.0' 'obj-m += mtk_gnss_stp_probe.o' \
		>"${SCRATCH}/wifi_port/mtk_gnss_stp_probe/Kbuild"
	if ! make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 W=1 \
		M="${SCRATCH}/wifi_port/mtk_gnss_stp_probe" \
		KBUILD_EXTRA_SYMBOLS="${SCRATCH}/out/wmt_drv.symvers" \
		modules </dev/null >"${SCRATCH}/out/build-mtk_gnss_stp_probe.log" 2>&1; then
		echo "BUILD FAILED: mtk_gnss_stp_probe (log: ${SCRATCH}/out/build-mtk_gnss_stp_probe.log)" >&2
		cat "${SCRATCH}/out/build-mtk_gnss_stp_probe.log" >&2
		exit 1
	fi
	cp -f "${SCRATCH}/wifi_port/mtk_gnss_stp_probe/mtk_gnss_stp_probe.ko" "${OUT_MOD_DIR}/"
fi

# Build our in-repo GPL FM STP diagnostic probe strictly with W=1 (0 warnings)
# when WMT_FM_SUPPORT=1.
FM_PROBE_SRC="${REPO_ROOT}/drivers/soc/mediatek/mtk_fm_stp_probe.c"
FM_PROBE_HDR="${REPO_ROOT}/drivers/soc/mediatek/mtk_fm_stp_probe.h"
if [ "${WMT_FM_SUPPORT}" = "1" ] && [ -f "${FM_PROBE_SRC}" ] && [ -f "${FM_PROBE_HDR}" ]; then
	echo "--- Building mtk_fm_stp_probe (W=1) ---"
	mkdir -p "${SCRATCH}/wifi_port/mtk_fm_stp_probe"
	cp -f "${FM_PROBE_SRC}" "${FM_PROBE_HDR}" "${SCRATCH}/wifi_port/mtk_fm_stp_probe/"
	printf '%s\n' '# SPDX-License-Identifier: GPL-2.0' 'obj-m += mtk_fm_stp_probe.o' \
		>"${SCRATCH}/wifi_port/mtk_fm_stp_probe/Kbuild"
	if ! make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 W=1 \
		M="${SCRATCH}/wifi_port/mtk_fm_stp_probe" \
		KBUILD_EXTRA_SYMBOLS="${SCRATCH}/out/wmt_drv.symvers" \
		modules </dev/null >"${SCRATCH}/out/build-mtk_fm_stp_probe.log" 2>&1; then
		echo "BUILD FAILED: mtk_fm_stp_probe (log: ${SCRATCH}/out/build-mtk_fm_stp_probe.log)" >&2
		cat "${SCRATCH}/out/build-mtk_fm_stp_probe.log" >&2
		exit 1
	fi
	cp -f "${SCRATCH}/wifi_port/mtk_fm_stp_probe/mtk_fm_stp_probe.ko" "${OUT_MOD_DIR}/"
fi

cp -f "${SCRATCH}/out/btif_drv.ko" \
      "${SCRATCH}/out/mtk_wifi_shim.ko" \
      "${SCRATCH}/out/wmt_drv.ko" \
      "${SCRATCH}/out/wmt_chrdev_wifi.ko" \
      "${OUT_MOD_DIR}/"
if [ "${BUILD_WLAN}" = "1" ]; then
	cp -f "${SCRATCH}/out/wlan_6855_axi.ko" "${OUT_MOD_DIR}/wlan_drv_gen4m_6855.ko"
fi
llvm-strip --strip-debug "${OUT_MOD_DIR}"/*.ko 2>/dev/null || true

for ko in "${OUT_MOD_DIR}"/*.ko; do
	verify_ko_vermagic "${ko}"
done
echo "== Built MT6855 WiFi modules in ${OUT_MOD_DIR} (vermagic ${EXPECTED_VERMAGIC}) =="
ls -lh "${OUT_MOD_DIR}"/*.ko
