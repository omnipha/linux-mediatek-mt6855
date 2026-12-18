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
WMT_GPS_SUPPORT="${WMT_GPS_SUPPORT:-0}"
WMT_FM_SUPPORT="${WMT_FM_SUPPORT:-0}"
BUILD_WLAN="${BUILD_WLAN:-1}"

[ -d "${BERYL_DIR}/drivers/wmt_drv" ] || {
	echo "ERROR: beryl WiFi sources not found under ${BERYL_DIR}/drivers" >&2
	exit 1
}
[ -f "${OUT_DIR}/Module.symvers" ] || {
	echo "ERROR: ${OUT_DIR}/Module.symvers missing; build the kernel first with CONFIG_MODULES=y" >&2
	exit 1
}

echo "== Staging beryl MT6855 WiFi sources into ${SCRATCH} =="
rm -rf "${SCRATCH}"
mkdir -p "${SCRATCH}/wifi_port" "${SCRATCH}/out" "${OUT_MOD_DIR}"
for d in btif_drv compat_inc mtk_wifi_shim wmt_drv wmt_chrdev_wifi wlan_gen4m; do
	cp -R "${BERYL_DIR}/drivers/${d}" "${SCRATCH}/wifi_port/${d}"
done
chmod -R u+w "${SCRATCH}"

# Rewrite beryl's container-only /work/wifi_port include paths to our local scratch path.
sed -i "s|/work/wifi_port|${SCRATCH}/wifi_port|g" \
	"${SCRATCH}/wifi_port/wmt_drv/Kbuild" \
	"${SCRATCH}/wifi_port/wmt_chrdev_wifi/Kbuild" \
	"${SCRATCH}/wifi_port/wlan_gen4m/Makefile"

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

echo "== Built MT6855 WiFi modules in ${OUT_MOD_DIR} =="
ls -lh "${OUT_MOD_DIR}"/*.ko
