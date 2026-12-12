#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Reproducible kernel, DTB, and Android Boot Image packaging for the
# Cubot KingKong 11 (KINGKONG_11, kingkong-11, MT6855 / Dimensity 7025).
#
# Produces in OUT_DIR (default: ./out) and packages into DIST_DIR (default: <out>/dist):
#   - Image            (uncompressed arm64 Linux kernel packed into boot.img)
#   - Image.gz         (gzip-compressed arm64 kernel)
#   - mt6855-cubot-kingkong-11.dtb (packed into boot.img via --dtb, header v4)
#   - modules + modules_install staging
#   - boot.img         (Android Boot Image v4 matching stock layout)
#   - SHA256SUMS
#
# NOTE: until mt6855.dtsi exists and compiles, the DTS build will fail.
# The script is ready and verified for the kernel+packaging path; DTB path
# activates automatically once the dtsi lands. Use --skip-dtb to build
# kernel + boot.img without a DTB (not flashable as-is, tool only).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="${SCRIPT_DIR}"

DEFCONFIG="omnipha_mt6855_defconfig"
DTB_REL="mediatek/mt6855-cubot-kingkong-11.dtb"
DTB_BASENAME="mt6855-cubot-kingkong-11.dtb"

OUT_DIR="${OUT_DIR:-${REPO_ROOT}/out}"
DIST_DIR="${DIST_DIR:-}"
JOBS="${JOBS:-$(nproc)}"
INITRAMFS="${INITRAMFS:-}"
KERNEL_IMAGE="${KERNEL_IMAGE:-Image}"
CLEAN_BUILD=0
SKIP_KERNEL=0
SKIP_DTB=0
WITH_MODULES=1
SYNC_DEFCONFIG=0

# Measured on stock CUBOT boot_a (Blatt 43, unpack_bootimg):
# header v4, kernel 19,607,355 B, ramdisk 1,380,091 B (lz4), pagesize 4096 (stock default),
# no separate recovery partition; A/B slots, current-slot a.
BOOT_HEADER_VERSION="${BOOT_HEADER_VERSION:-4}"
BOOT_PAGE_SIZE=4096

# Stock cmdline reference lives in the device file (mb017). Bring-up default:
DEFAULT_CMDLINE="console=tty0 earlycon=logbuf,0x11002000 console=tty0 loglevel=7 clk_ignore_unused panic=5 oops=panic"
CMDLINE="${CMDLINE:-${DEFAULT_CMDLINE}}"

usage() {
	cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Builds Image, Image.gz, modules, ${DTB_BASENAME} and boot.img
for the Cubot KingKong 11 (MT6855) into DIST_DIR.

Options:
  --clean                    Remove OUT_DIR and DIST_DIR before building
  --skip-kernel              Skip kernel make step (repackage existing OUT_DIR outputs)
  --skip-dtb                 Skip DTB build/packing (kernel + boot.img only)
  --sync-defconfig           Force re-applying DEFCONFIG before building kernel
  --no-modules               Skip building kernel modules
  --header-version 2|3|4     Android boot header version (default: ${BOOT_HEADER_VERSION})
  --initramfs PATH           Use custom LZ4 cpio initramfs for boot.img
  --kernel NAME              Kernel image to pack into boot.img: Image (default) or Image.gz
  --cmdline STR              Override kernel command line
  --out-dir PATH             Kbuild O= directory (default: ${REPO_ROOT}/out)
  --dist-dir PATH            Artifact output directory (default: <out-dir>/dist)
  -j, --jobs N               Parallel make jobs (default: nproc=${JOBS})
  -h, --help                 Show this help and exit
EOF
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--clean) CLEAN_BUILD=1; shift ;;
		--skip-kernel) SKIP_KERNEL=1; shift ;;
		--skip-dtb) SKIP_DTB=1; shift ;;
		--sync-defconfig) SYNC_DEFCONFIG=1; shift ;;
		--no-modules) WITH_MODULES=0; shift ;;
		--header-version) BOOT_HEADER_VERSION="$2"; shift 2 ;;
		--initramfs) INITRAMFS="$2"; shift ;;
		--kernel) KERNEL_IMAGE="$2"; shift ;;
		--cmdline) CMDLINE="$2"; shift ;;
		--out-dir) OUT_DIR="$2"; shift ;;
		--dist-dir) DIST_DIR="$2"; shift ;;
		-j|--jobs) JOBS="$2"; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "ERROR: unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

case "${BOOT_HEADER_VERSION}" in
	2|3|4) ;;
	*) echo "ERROR: --header-version must be 2, 3, or 4 (got '${BOOT_HEADER_VERSION}')" >&2; exit 1 ;;
esac

if [ -z "${DIST_DIR}" ]; then
	DIST_DIR="${OUT_DIR}/dist"
fi

require_tools() {
	local missing=0
	for tool in make clang ld.lld llvm-objcopy mkbootimg dtc cpio gzip lz4 sha256sum find sort; do
		if ! command -v "${tool}" >/dev/null 2>&1; then
			echo "ERROR: required tool not found in PATH: ${tool}" >&2
			missing=1
		fi
	done
	if [ "${missing}" -ne 0 ]; then
		exit 1
	fi
}

setup_reproducibility_env() {
	export LC_ALL=C
	export TZ=UTC0
	if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
		SOURCE_DATE_EPOCH=1797000000
	fi
	export SOURCE_DATE_EPOCH
	export KBUILD_BUILD_TIMESTAMP="${KBUILD_BUILD_TIMESTAMP:-$(date -u -d "@${SOURCE_DATE_EPOCH}" '+%a %b %d %H:%M:%S UTC %Y')}"
	export KBUILD_BUILD_VERSION="${KBUILD_BUILD_VERSION:-1}"
	export KBUILD_BUILD_USER="${KBUILD_BUILD_USER:-omnipha}"
	export KBUILD_BUILD_HOST="${KBUILD_BUILD_HOST:-mt6855}"
}

build_kernel() {
	mkdir -p "${OUT_DIR}"
	if [ ! -f "${OUT_DIR}/.config" ] || [ "${SYNC_DEFCONFIG}" = "1" ]; then
		make O="${OUT_DIR}" ARCH=arm64 LLVM=1 "${DEFCONFIG}"
	fi
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 "${KERNEL_IMAGE}" Image.gz
}

build_dtb() {
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 "${DTB_REL}"
	[ -f "${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}" ] || {
		echo "ERROR: DTB not found after build: ${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}" >&2
		exit 1
	}
}

build_modules() {
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 modules
	make O="${OUT_DIR}" ARCH=arm64 LLVM=1 INSTALL_MOD_PATH="${OUT_DIR}/modules" modules_install
}

pack_boot_img() {
	local kernel="${OUT_DIR}/arch/arm64/boot/${KERNEL_IMAGE}"
	[ -f "${kernel}" ] || { echo "ERROR: kernel image missing: ${kernel}" >&2; exit 1; }
	local ramdisk_args=()
	if [ -n "${INITRAMFS}" ]; then
		[ -f "${INITRAMFS}" ] || { echo "ERROR: initramfs not found: ${INITRAMFS}" >&2; exit 1; }
		ramdisk_args=(--ramdisk "${INITRAMFS}")
	fi
	local dtb_args=()
	if [ "${SKIP_DTB}" != "1" ]; then
		dtb_args=(--dtb "${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}")
	fi
	rm -f "${DIST_DIR}/boot.img"
	mkbootimg \
		--kernel "${kernel}" \
		"${ramdisk_args[@]}" \
		"${dtb_args[@]}" \
		--cmdline "${CMDLINE}" \
		--header_version "${BOOT_HEADER_VERSION}" \
		--pagesize "${BOOT_PAGE_SIZE}" \
		--output "${DIST_DIR}/boot.img"
	unpack_bootimg --boot_img "${DIST_DIR}/boot.img" --out "${OUT_DIR}/boot-verify" >/dev/null
}

main() {
	require_tools
	setup_reproducibility_env
	mkdir -p "${DIST_DIR}"

	if [ "${CLEAN_BUILD}" = "1" ]; then
		rm -rf "${OUT_DIR}"
		mkdir -p "${OUT_DIR}" "${DIST_DIR}"
	fi

	if [ "${SKIP_KERNEL}" != "1" ]; then
		build_kernel
	fi
	if [ "${SKIP_DTB}" != "1" ]; then
		build_dtb
	fi
	if [ "${WITH_MODULES}" = "1" ] && [ "${SKIP_KERNEL}" != "1" ]; then
		build_modules
	fi
	pack_boot_img

	# Dist artifacts
	cp -f "${OUT_DIR}/arch/arm64/boot/Image" "${DIST_DIR}/Image" 2>/dev/null || true
	cp -f "${OUT_DIR}/arch/arm64/boot/Image.gz" "${DIST_DIR}/Image.gz" 2>/dev/null || true
	if [ "${SKIP_DTB}" != "1" ]; then
		cp -f "${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}" "${DIST_DIR}/${DTB_BASENAME}"
	fi

	(
		cd "${DIST_DIR}"
		find . -maxdepth 1 -type f ! -name SHA256SUMS -print0 | LC_ALL=C sort -z | \
			xargs -0 sha256sum > SHA256SUMS
	)
	echo "DONE. Artifacts in ${DIST_DIR}:"
	ls -la "${DIST_DIR}"
}

main "$@"
