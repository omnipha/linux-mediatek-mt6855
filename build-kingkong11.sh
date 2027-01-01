#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Reproducible kernel, DTB, minimal serial-console initramfs, and Android Boot
# Image packaging for the Cubot KingKong 11 (KINGKONG_11, kingkong-11, MT6855).
#
# Produces in OUT_DIR (default: ./out) and packages into DIST_DIR (default: <out>/dist):
#   - Image                        (uncompressed arm64 Linux kernel packed into boot.img)
#   - Image.gz                     (gzip-compressed arm64 kernel)
#   - mt6855-cubot-kingkong-11.dtb (compiled MT6855 board DTB)
#   - initramfs.cpio.lz4           (minimal BusyBox serial/fbcon bring-up initramfs)
#   - modules + modules_install staging
#   - boot.img                     (Android Boot Image v4 matching stock layout)
#   - SHA256SUMS

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="${SCRIPT_DIR}"

DEFCONFIG="omnipha_mt6855_defconfig"
DTB_REL="mediatek/mt6855-cubot-kingkong-11.dtb"
DTB_BASENAME="mt6855-cubot-kingkong-11.dtb"
KK11_HOSTNAME="${KK11_HOSTNAME:-mb017}"

OUT_DIR="${OUT_DIR:-${REPO_ROOT}/out}"
DIST_DIR="${DIST_DIR:-}"
JOBS="${JOBS:-$(nproc)}"
INITRAMFS="${INITRAMFS:-}"
BUSYBOX="${BUSYBOX:-}"
DROPBEAR_DIR="${DROPBEAR_DIR:-}"
SSH_AUTHORIZED_KEYS="${SSH_AUTHORIZED_KEYS:-}"
WITH_DROPBEAR=1
KERNEL_IMAGE="${KERNEL_IMAGE:-Image.gz}"
CLEAN_BUILD=0
SKIP_KERNEL=0
SKIP_DTB=0
NO_INITRAMFS=0
WITH_MODULES=1
WITH_GPU_MODULES=1
WITH_WIFI_MODULES=0
SYNC_DEFCONFIG=0
ROOT_SPEC=""
ROOT_FLAG_SEEN=0
ROOT_FSTYPE="${ROOT_FSTYPE:-ext4}"

# Measured on stock CUBOT boot_a (unpack_bootimg):
# header v4, pagesize 4096, A/B slots (current-slot a), no separate recovery partition.
BOOT_HEADER_VERSION="${BOOT_HEADER_VERSION:-4}"
BOOT_PAGE_SIZE=4096
BOOT_PARTITION_SIZE="${BOOT_PARTITION_SIZE:-67108864}"
AVB_FOOTER="${AVB_FOOTER:-1}"
AVB_KEY="${AVB_KEY:-}"

# Do not pass earlycon=uart8250,mmio32,0x11001000: MT6855 LK gates UART0 clocks
# and early MMIO access triggers a synchronous SError before console/USB init.
# mtk_wdt.timeout=600 arms the 10-minute watchdog safety net when /dev/watchdog is opened.
# ramoops at 0x48090000 (0xe0000) matches Preloader's warm-reset-preserved pstore mblock.
# Stock vendor_boot_a always prepends ramoops.mem_address=0x48090000, ramoops.mem_size=0xe0000,
# ramoops.console_size=0x40000, and ramoops.pmsg_size=0x10000. Do not duplicate mem_address/
# mem_size here; console_size=0x80000 and pmsg_size=0x20000 intentionally override stale
# vendor_boot_a values (last-wins in kernel/params.c) while leaving vendor_boot_a untouched.
# Partition 0xe0000 = 4x64KiB compressed dmesg records + 512KiB console + 128KiB pmsg;
# ftrace_size=0 while CONFIG_PSTORE_FTRACE is disabled; max_reason=4 (KMSG_DUMP_SHUTDOWN)
# records panic, oops, emerg, and shutdown/restart. ecc=1 (16 B RS8 per 128 B block) protects
# marginal warm-reset DRAM retention dips (~11.1% overhead); it cannot survive full power loss.
# On the first boot after changing ecc 0->1, ramoops cleanly zaps the prior ecc=0 buffer.
DEFAULT_CMDLINE="rdinit=/init.omnipha console=ttyS0,921600n8 console=ttyGS0,115200n8 console=tty0 fbcon=font:TER16x32 loglevel=7 ignore_loglevel printk.time=1 clk_ignore_unused pd_ignore_unused panic=10 oops=panic mtk_wdt.timeout=600 ramoops.record_size=0x10000 ramoops.console_size=0x80000 ramoops.pmsg_size=0x20000 ramoops.ftrace_size=0 ramoops.max_reason=4 ramoops.ecc=1"
CMDLINE="${CMDLINE:-${DEFAULT_CMDLINE}}"

TMP_DIR=""
cleanup() {
	if [ -n "${TMP_DIR}" ] && [ -d "${TMP_DIR}" ]; then
		rm -rf "${TMP_DIR}"
	fi
}
trap cleanup EXIT

usage() {
	cat <<EOF
Usage: $(basename "$0") [OPTIONS]

Builds Image, Image.gz, modules, ${DTB_BASENAME}, initramfs.cpio.lz4 and boot.img
for the Cubot KingKong 11 (MT6855) into DIST_DIR.

Options:
  --clean                    Remove OUT_DIR and DIST_DIR before building
  --skip-kernel              Skip kernel make step (repackage existing OUT_DIR outputs)
  --skip-dtb                 Skip DTB build/packing
  --sync-defconfig           Force re-applying DEFCONFIG before building kernel
  --no-modules               Skip building kernel modules
  --no-gpu-modules           Skip building the out-of-tree PowerVR GPU module
  --with-wifi-modules        Build and stage the out-of-tree MT6631 Wi-Fi/BT modules
  --no-wifi-modules          Skip building the out-of-tree MT6631 Wi-Fi/BT modules
  --no-initramfs             Do not bundle an initramfs in boot.img
  --busybox PATH             Use an explicit aarch64 static busybox binary
  --dropbear-dir PATH        Use an explicit aarch64 Dropbear sysroot overlay
  --no-dropbear              Skip bundling Dropbear SSH in the initramfs
  --authorized-keys PATH     Install SSH public key into /root/.ssh/authorized_keys
  --header-version 2|3|4     Android boot header version (default: ${BOOT_HEADER_VERSION})
  --avb-key PATH             RSA-2048 PEM key for AVB hash footer (default: generated in OUT_DIR/tools)
  --no-avb-footer            Skip appending the 64 MiB AVB 1.0 hash footer (not bootable on stock vbmeta_a)
  --initramfs PATH           Use custom LZ4 cpio initramfs for boot.img
  --kernel NAME              Kernel image to pack into boot.img: Image.gz (default) or Image
  --cmdline STR              Override kernel command line
  --root SPEC                REQUIRED: append persistent root (e.g. PARTLABEL=linux) + rw rootwait
  --rootfstype TYPE          Filesystem type for --root (default: ${ROOT_FSTYPE})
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
		--no-gpu-modules) WITH_GPU_MODULES=0; shift ;;
		--with-wifi-modules) WITH_WIFI_MODULES=1; shift ;;
		--no-wifi-modules) WITH_WIFI_MODULES=0; shift ;;
		--no-initramfs) NO_INITRAMFS=1; shift ;;
		--busybox) BUSYBOX="$2"; shift 2 ;;
		--dropbear-dir) DROPBEAR_DIR="$2"; shift 2 ;;
		--no-dropbear) WITH_DROPBEAR=0; shift ;;
		--authorized-keys) SSH_AUTHORIZED_KEYS="$2"; shift 2 ;;
		--header-version) BOOT_HEADER_VERSION="$2"; shift 2 ;;
		--avb-key) AVB_KEY="$2"; shift 2 ;;
		--no-avb-footer) AVB_FOOTER=0; shift ;;
		--initramfs) INITRAMFS="$2"; shift 2 ;;
		--kernel) KERNEL_IMAGE="$2"; shift 2 ;;
		--cmdline) CMDLINE="$2"; shift 2 ;;
		--root) [ "$#" -ge 2 ] || { echo "ERROR: --root requires a value (e.g. PARTLABEL=linux)" >&2; exit 1; }; ROOT_SPEC="$2"; ROOT_FLAG_SEEN=1; shift 2 ;;
		--rootfstype) ROOT_FSTYPE="$2"; shift 2 ;;
		--out-dir) OUT_DIR="$2"; shift 2 ;;
		--dist-dir) DIST_DIR="$2"; shift 2 ;;
		-j|--jobs) JOBS="$2"; shift 2 ;;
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

validate_root_spec() {
	local spec="$1"
	if [ -z "${spec}" ]; then
		echo "ERROR: --root is required (e.g. --root PARTLABEL=linux); refusing to build boot.img without a real rootfs" >&2
		exit 1
	fi
	case "${spec}" in
		*[[:space:]]*)
			echo "ERROR: --root must not contain whitespace (got '${spec}')" >&2
			exit 1
			;;
		/dev/ram|/dev/ram[0-9]*|/dev/initrd|/dev/null|/dev/zero)
			echo "ERROR: --root='${spec}' is forbidden; refusing to build boot.img without a real rootfs" >&2
			exit 1
			;;
		PARTLABEL=?*|PARTUUID=?*|/dev/?*)
			;;
		*)
			echo "ERROR: --root='${spec}' is not a supported real rootfs (use PARTLABEL=linux, PARTUUID=..., or /dev/<blkdev>)" >&2
			exit 1
			;;
	esac
}

validate_cmdline_root() {
	local cmdline="$1"
	local tok val found_root=0
	for tok in ${cmdline}; do
		case "${tok}" in
			root=*)
				val="${tok#root=}"
				if [ -z "${val}" ]; then
					echo "ERROR: boot.img cmdline contains empty root= parameter" >&2
					exit 1
				fi
				case "${val}" in
					/dev/ram|/dev/ram[0-9]*|/dev/initrd|/dev/null|/dev/zero)
						echo "ERROR: boot.img cmdline contains forbidden ${tok}; never inherit root= from /proc/cmdline" >&2
						exit 1
						;;
					PARTLABEL=?*|PARTUUID=?*|/dev/?*)
						found_root=1
						;;
					*)
						echo "ERROR: boot.img cmdline contains unsupported ${tok} (use PARTLABEL=linux, PARTUUID=..., or /dev/<blkdev>)" >&2
						exit 1
						;;
				esac
				;;
		esac
	done
	if [ "${found_root}" -ne 1 ]; then
		echo "ERROR: boot.img cmdline has no valid root= parameter (e.g. root=PARTLABEL=linux)" >&2
		exit 1
	fi
}

validate_cmdline_ramoops() {
	local cmdline="$1"
	local cfg_path="${2:-}"
	python3 - "${cmdline}" "${cfg_path}" <<'PY'
import sys

cmdline = sys.argv[1]
cfg_path = sys.argv[2]

STOCK_MEM_SIZE = 0xE0000
HDR_SIZE = 12  # sizeof(struct persistent_ram_buffer) = sig + start + size
ECC_BLOCK_SIZE = 128

REQUIRED_KEYS = (
    "ramoops.record_size",
    "ramoops.console_size",
    "ramoops.pmsg_size",
    "ramoops.ftrace_size",
    "ramoops.max_reason",
    "ramoops.ecc",
)
# Supplied by untouched stock vendor_boot_a; never duplicate in boot.img cmdline.
FORBIDDEN_KEYS = (
    "ramoops.mem_address",
    "ramoops.mem_size",
)

vals = {}
counts = {}
malformed = []
for tok in cmdline.split():
    if not tok.startswith("ramoops."):
        continue
    if "=" not in tok:
        malformed.append(tok)
        continue
    key, val = tok.split("=", 1)
    counts[key] = counts.get(key, 0) + 1
    vals[key] = val

if malformed:
    sys.exit(
        "ERROR: malformed ramoops.* token(s) without '=' in boot.img cmdline: "
        + ", ".join(malformed)
    )

dups = sorted(k for k, c in counts.items() if c > 1)
if dups:
    sys.exit(f"ERROR: duplicate ramoops.* keys in boot.img cmdline: {', '.join(dups)}")

redundant = [k for k in FORBIDDEN_KEYS if k in counts]
if redundant:
    sys.exit(
        "ERROR: redundant vendor_boot_a key(s) in boot.img cmdline: "
        + ", ".join(redundant)
    )

def parse_int(key, default=None):
    if key not in vals:
        return default
    try:
        return int(vals[key], 0)
    except ValueError:
        sys.exit(f"ERROR: invalid integer for {key}={vals[key]!r}")

def is_pow2_or_zero(n):
    return n == 0 or (n > 0 and (n & (n - 1)) == 0)

mem_size = STOCK_MEM_SIZE
rec_sz = parse_int("ramoops.record_size", 0)
con_sz = parse_int("ramoops.console_size", 0)
pmsg_sz = parse_int("ramoops.pmsg_size", 0)
ft_sz = parse_int("ramoops.ftrace_size", 0)
max_reason = parse_int("ramoops.max_reason")
ecc_raw = parse_int("ramoops.ecc", 0)

for name, sz in (
    ("ramoops.record_size", rec_sz),
    ("ramoops.console_size", con_sz),
    ("ramoops.pmsg_size", pmsg_sz),
    ("ramoops.ftrace_size", ft_sz),
):
    if not is_pow2_or_zero(sz):
        sys.exit(f"ERROR: {name}=0x{sz:x} must be 0 or a power of two")

if max_reason is not None and not (1 <= max_reason <= 5):
    sys.exit(f"ERROR: ramoops.max_reason={max_reason} out of range 1..5")

if ecc_raw < 0 or (ecc_raw not in (0, 1) and not (8 <= ecc_raw < ECC_BLOCK_SIZE)):
    sys.exit(f"ERROR: ramoops.ecc={ecc_raw} must be 0, 1 (16B), or 8..{ECC_BLOCK_SIZE - 1}")
ecc_size = 16 if ecc_raw == 1 else ecc_raw

cfg_on = set()
if cfg_path:
    try:
        with open(cfg_path, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                s = line.strip()
                if s.endswith("=y") or s.endswith("=m"):
                    cfg_on.add(s.split("=", 1)[0])
    except OSError:
        pass
    if ft_sz > 0 and "CONFIG_PSTORE_FTRACE" not in cfg_on:
        sys.exit(f"ERROR: ramoops.ftrace_size=0x{ft_sz:x} requires CONFIG_PSTORE_FTRACE in {cfg_path}")
    if ecc_size > 0 and cfg_on and "CONFIG_PSTORE_RAM" not in cfg_on:
        sys.exit(f"ERROR: ramoops.ecc={ecc_raw} requires CONFIG_PSTORE_RAM in {cfg_path}")

fixed = con_sz + pmsg_sz + ft_sz
if fixed >= mem_size:
    sys.exit(f"ERROR: ramoops console+pmsg+ftrace (0x{fixed:x}) >= mem_size (0x{mem_size:x})")
dump_mem = mem_size - fixed
if rec_sz > 0:
    zones = dump_mem // rec_sz
    if zones < 2:
        sys.exit(f"ERROR: ramoops yields only {zones} dmesg zone(s) (need >= 2)")
if ecc_size > 0:
    for name, sz in (("record", rec_sz), ("console", con_sz), ("pmsg", pmsg_sz), ("ftrace", ft_sz)):
        if sz == 0:
            continue
        buf_sz = sz - HDR_SIZE
        if buf_sz <= ecc_size:
            sys.exit(f"ERROR: ramoops {name} zone 0x{sz:x} too small for ecc={ecc_size}")
        ecc_blocks = (buf_sz - ecc_size + (ECC_BLOCK_SIZE + ecc_size) - 1) // (ECC_BLOCK_SIZE + ecc_size)
        ecc_total = (ecc_blocks + 1) * ecc_size
        if ecc_total >= buf_sz:
            sys.exit(f"ERROR: ramoops {name} ECC overhead {ecc_total} >= buffer {buf_sz}")

missing = [k for k in REQUIRED_KEYS if k not in counts]
if missing:
    sys.exit(
        "ERROR: missing required ramoops.* key(s) in boot.img cmdline: "
        + ", ".join(missing)
    )
if ecc_size <= 0:
    sys.exit(f"ERROR: ramoops.ecc={ecc_raw} disables ECC in boot.img cmdline (expected ecc=1)")
PY
}

if [ "${ROOT_FLAG_SEEN}" -ne 1 ]; then
	echo "ERROR: --root is required (e.g. --root PARTLABEL=linux); refusing to build boot.img without a real rootfs" >&2
	exit 1
fi
validate_root_spec "${ROOT_SPEC}"
CMDLINE="${CMDLINE} root=${ROOT_SPEC} rootfstype=${ROOT_FSTYPE} rw rootwait"
validate_cmdline_root "${CMDLINE}"
RAMOOPS_CFG_CHECK=""
if [ -f "${OUT_DIR}/.config" ]; then
	RAMOOPS_CFG_CHECK="${OUT_DIR}/.config"
elif [ -f "${REPO_ROOT}/arch/arm64/configs/${DEFCONFIG}" ]; then
	RAMOOPS_CFG_CHECK="${REPO_ROOT}/arch/arm64/configs/${DEFCONFIG}"
fi
validate_cmdline_ramoops "${CMDLINE}" "${RAMOOPS_CFG_CHECK}"

require_tools() {
	local missing=0
	for tool in make clang ld.lld llvm-objcopy mkbootimg unpack_bootimg dtc cpio gzip lz4 sha256sum find sort python3 openssl; do
		if ! command -v "${tool}" >/dev/null 2>&1; then
			echo "ERROR: required tool not found in PATH: ${tool}" >&2
			missing=1
		fi
	done
	if [ "${missing}" -ne 0 ]; then
		exit 1
	fi
}

TARGET_KERNEL_RELEASE=""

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

# Compute a tag-independent KERNELRELEASE ("<kernelversion>-g<12hex>[-dirty]")
# so host and device clones produce the exact same release string for a commit
# even when a local-only annotated tag (e.g. v7.3.8) exists in only one clone
# (issue #112). Pass it on the make command line for both Image and modules.
determine_kernel_release() {
	if [ -n "${KERNELRELEASE:-}" ]; then
		printf '%s\n' "${KERNELRELEASE}"
		return 0
	fi
	if [ "${SKIP_KERNEL}" = "1" ] && [ -f "${OUT_DIR}/include/config/kernel.release" ]; then
		cat "${OUT_DIR}/include/config/kernel.release"
		return 0
	fi
	local kver head dirty=""
	kver="$(make -s --no-print-directory -C "${REPO_ROOT}" kernelversion)"
	[ -n "${kver}" ] || { echo "ERROR: cannot determine kernelversion from Makefile" >&2; exit 1; }
	head="$(git -C "${REPO_ROOT}" rev-parse --verify HEAD 2>/dev/null || true)"
	[ -n "${head}" ] || { echo "ERROR: cannot determine git HEAD for KERNELRELEASE" >&2; exit 1; }
	if git -C "${REPO_ROOT}" --no-optional-locks status -uno --porcelain 2>/dev/null | grep -q .; then
		dirty="-dirty"
	fi
	printf '%s-g%.12s%s\n' "${kver}" "${head}" "${dirty}"
}

verify_busybox_aarch64() {
	local bb="$1"
	[ -x "${bb}" ] || { echo "ERROR: busybox not executable: ${bb}" >&2; exit 1; }
	if command -v file >/dev/null 2>&1; then
		local desc
		desc="$(file -b "${bb}")"
		case "${desc}" in
			*aarch64*|*ARM\ aarch64*) ;;
			*) echo "ERROR: busybox is not aarch64: ${desc}" >&2; exit 1 ;;
		esac
		case "${desc}" in
			*statically\ linked*) ;;
			*) echo "ERROR: busybox must be statically linked: ${desc}" >&2; exit 1 ;;
		esac
	fi
}

resolve_busybox_aarch64() {
	if [ -n "${BUSYBOX}" ]; then
		verify_busybox_aarch64 "${BUSYBOX}"
		printf '%s\n' "${BUSYBOX}"
		return 0
	fi

	local cached_bb="${OUT_DIR}/tools/busybox-aarch64"
	if [ -x "${cached_bb}" ]; then
		verify_busybox_aarch64 "${cached_bb}"
		printf '%s\n' "${cached_bb}"
		return 0
	fi

	for tool in apt-get ar tar; do
		if ! command -v "${tool}" >/dev/null 2>&1; then
			echo "ERROR: ${tool} required to fetch busybox-static:arm64 (or pass --busybox PATH)" >&2
			exit 1
		fi
	done

	local fetch_dir="${TMP_DIR}/busybox-fetch"
	mkdir -p "${fetch_dir}" "${OUT_DIR}/tools"
	echo "Fetching busybox-static:arm64 via apt-get download..." >&2
	(
		cd "${fetch_dir}"
		apt-get download busybox-static:arm64 >/dev/null
		local deb_file
		deb_file="$(find . -maxdepth 1 -name 'busybox-static_*_arm64.deb' | head -n 1)"
		[ -n "${deb_file}" ] || { echo "ERROR: busybox-static arm64 .deb not downloaded" >&2; exit 1; }
		ar x "${deb_file}"
		local data_tar
		data_tar="$(find . -maxdepth 1 -name 'data.tar.*' | head -n 1)"
		[ -n "${data_tar}" ] || { echo "ERROR: data.tar.* missing" >&2; exit 1; }
		tar -xf "${data_tar}" ./usr/bin/busybox
	)
	verify_busybox_aarch64 "${fetch_dir}/usr/bin/busybox"
	install -m 0755 "${fetch_dir}/usr/bin/busybox" "${cached_bb}"
	printf '%s\n' "${cached_bb}"
}

verify_dropbear_overlay() {
	local dir="$1"
	local db="${dir}/usr/sbin/dropbear"
	[ -x "${db}" ] || { echo "ERROR: dropbear binary missing in overlay: ${db}" >&2; exit 1; }
	[ -x "${dir}/lib/ld-linux-aarch64.so.1" ] || {
		echo "ERROR: /lib/ld-linux-aarch64.so.1 missing in overlay: ${dir}" >&2
		exit 1
	}
	if command -v readelf >/dev/null 2>&1; then
		local bin lib
		for bin in "${db}" "${dir}"/usr/lib/aarch64-linux-gnu/*.so.*; do
			[ -e "${bin}" ] || continue
			[ -L "${bin}" ] && continue
			while IFS= read -r lib; do
				[ -n "${lib}" ] || continue
				if [ ! -e "${dir}/usr/lib/aarch64-linux-gnu/${lib}" ] && \
				   [ ! -e "${dir}/lib/${lib}" ]; then
					echo "ERROR: dropbear overlay missing NEEDED lib ${lib} (for $(basename "${bin}"))" >&2
					exit 1
				fi
			done < <(LC_ALL=C readelf -d "${bin}" 2>/dev/null | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p')
		done
	fi
}

resolve_dropbear_aarch64() {
	if [ -n "${DROPBEAR_DIR}" ]; then
		verify_dropbear_overlay "${DROPBEAR_DIR}"
		printf '%s\n' "${DROPBEAR_DIR}"
		return 0
	fi

	local cached_db="${OUT_DIR}/tools/dropbear-overlay"
	if [ -x "${cached_db}/usr/sbin/dropbear" ] && [ -x "${cached_db}/lib/ld-linux-aarch64.so.1" ]; then
		verify_dropbear_overlay "${cached_db}"
		printf '%s\n' "${cached_db}"
		return 0
	fi

	for tool in apt-get ar tar; do
		if ! command -v "${tool}" >/dev/null 2>&1; then
			echo "ERROR: ${tool} required to fetch dropbear-bin:arm64 (or pass --dropbear-dir PATH / --no-dropbear)" >&2
			exit 1
		fi
	done

	local fetch_dir="${TMP_DIR}/dropbear-fetch"
	local unpack_dir="${TMP_DIR}/dropbear-unpack"
	local overlay="${TMP_DIR}/dropbear-overlay"
	mkdir -p "${fetch_dir}" "${unpack_dir}" "${overlay}/usr/sbin" \
		"${overlay}/usr/lib/aarch64-linux-gnu" "${overlay}/lib" "${OUT_DIR}/tools"

	echo "Fetching dropbear-bin:arm64 and runtime libraries via apt-get download..." >&2
	(
		cd "${fetch_dir}"
		apt-get download \
			dropbear-bin:arm64 \
			libc6:arm64 \
			libcrypt1:arm64 \
			libtomcrypt1:arm64 \
			libtommath1:arm64 \
			libgmp10:arm64 \
			zlib1g:arm64 >/dev/null
		for deb in ./*.deb; do
			[ -f "${deb}" ] || continue
			rm -f control.tar.* data.tar.* debian-binary
			ar x "${deb}"
			local data_tar
			data_tar="$(find . -maxdepth 1 -name 'data.tar.*' | head -n 1)"
			[ -n "${data_tar}" ] || { echo "ERROR: data.tar.* missing from ${deb}" >&2; exit 1; }
			tar -xf "${data_tar}" -C "${unpack_dir}"
		done
	)

	install -m 0755 "${unpack_dir}/usr/sbin/dropbear" "${overlay}/usr/sbin/dropbear"
	if [ -f "${unpack_dir}/usr/sbin/dropbearkey" ]; then
		install -m 0755 "${unpack_dir}/usr/sbin/dropbearkey" "${overlay}/usr/sbin/dropbearkey"
	fi

	local libdir="${unpack_dir}/usr/lib/aarch64-linux-gnu"
	if [ ! -d "${libdir}" ]; then
		libdir="${unpack_dir}/lib/aarch64-linux-gnu"
	fi
	for pat in \
		'ld-linux-aarch64.so.1' \
		'libc.so.6' \
		'libm.so.6' \
		'libutil.so.1' \
		'libnss_files.so.2' \
		'libcrypt.so.1*' \
		'libtomcrypt.so.1*' \
		'libtommath.so.1*' \
		'libgmp.so.10*' \
		'libz.so.1*'; do
		for f in "${libdir}"/${pat}; do
			[ -e "${f}" ] || [ -L "${f}" ] || continue
			cp -a "${f}" "${overlay}/usr/lib/aarch64-linux-gnu/"
		done
	done

	chmod 0755 "${overlay}" "${overlay}/usr" "${overlay}/usr/sbin" \
		"${overlay}/usr/lib" "${overlay}/usr/lib/aarch64-linux-gnu" "${overlay}/lib"
	chmod 0755 "${overlay}/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1"
	ln -sf ../usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1 "${overlay}/lib/ld-linux-aarch64.so.1"
	ln -sf ../usr/lib/aarch64-linux-gnu "${overlay}/lib/aarch64-linux-gnu"

	verify_dropbear_overlay "${overlay}"
	rm -rf "${cached_db}"
	cp -a "${overlay}" "${cached_db}"
	printf '%s\n' "${cached_db}"
}

prepare_initramfs() {
	local out_cpio_lz4="$1"
	if [ -n "${INITRAMFS}" ]; then
		[ -f "${INITRAMFS}" ] || { echo "ERROR: initramfs not found: ${INITRAMFS}" >&2; exit 1; }
		cp "${INITRAMFS}" "${out_cpio_lz4}"
		return 0
	fi

	local busybox_bin
	busybox_bin="$(resolve_busybox_aarch64)"

	local stage="${TMP_DIR}/initramfs_root"
	mkdir -p "${stage}/bin" "${stage}/sbin" "${stage}/usr/bin" "${stage}/usr/sbin" \
		"${stage}/dev" "${stage}/dev/pts" "${stage}/proc" "${stage}/sys" \
		"${stage}/run" "${stage}/tmp" "${stage}/mnt" "${stage}/etc" \
		"${stage}/etc/dropbear" "${stage}/root"
	chmod 0755 "${stage}" "${stage}/bin" "${stage}/sbin" "${stage}/usr" \
		"${stage}/usr/bin" "${stage}/usr/sbin" "${stage}/dev" "${stage}/dev/pts" \
		"${stage}/proc" "${stage}/sys" "${stage}/run" "${stage}/mnt" \
		"${stage}/etc" "${stage}/etc/dropbear" "${stage}/root"
	chmod 1777 "${stage}/tmp"

	install -m 0755 "${busybox_bin}" "${stage}/bin/busybox"
	for applet in \
		sh ash mount umount switch_root chroot mkdir rmdir mdev setsid stty tty hostname \
		cat ls cp mv rm ln chmod chown touch head tail grep sed awk cut tr wc \
		dmesg uname id ps kill killall pidof sleep usleep timeout sync reboot poweroff \
		lsmod modprobe insmod rmmod find sort xargs hexdump od xxd dd devmem \
		ip ifconfig route ping udhcpd netstat tee stat readlink realpath basename dirname vi less \
		strings free df top sha256sum printf seq env which base64 mktemp \
		tar gzip zcat xz xzcat losetup blockdev partprobe mke2fs findfs; do
		ln -sf busybox "${stage}/bin/${applet}"
	done

	local gadget_src="${REPO_ROOT}/Documentation/kingkong-11/gadget-setup.sh"
	[ -f "${gadget_src}" ] || { echo "ERROR: missing ${gadget_src}" >&2; exit 1; }
	install -m 0755 "${gadget_src}" "${stage}/sbin/gadget-setup.sh"

	cat > "${stage}/etc/passwd" <<'EOF'
root::0:0:root:/root:/bin/sh
EOF
	cat > "${stage}/etc/group" <<'EOF'
root:x:0:
EOF
	cat > "${stage}/etc/shells" <<'EOF'
/bin/sh
EOF
	cat > "${stage}/etc/nsswitch.conf" <<'EOF'
passwd: files
group: files
EOF
	if [[ ! "${KK11_HOSTNAME}" =~ ^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$ ]]; then
		echo "ERROR: invalid KK11_HOSTNAME: ${KK11_HOSTNAME}" >&2
		exit 1
	fi
	printf '%s\n' "${KK11_HOSTNAME}" > "${stage}/etc/hostname"

	if [ "${WITH_DROPBEAR}" = "1" ]; then
		local dropbear_overlay
		dropbear_overlay="$(resolve_dropbear_aarch64)"
		cp -a "${dropbear_overlay}/." "${stage}/"
	fi

	if [ -n "${SSH_AUTHORIZED_KEYS}" ]; then
		[ -f "${SSH_AUTHORIZED_KEYS}" ] || {
			echo "ERROR: SSH authorized_keys not found: ${SSH_AUTHORIZED_KEYS}" >&2
			exit 1
		}
		mkdir -p "${stage}/root/.ssh"
		chmod 0700 "${stage}/root/.ssh"
		install -m 0600 "${SSH_AUTHORIZED_KEYS}" "${stage}/root/.ssh/authorized_keys"
	fi

	cat > "${stage}/init.omnipha" <<EOF
#!/bin/sh
export PATH=/sbin:/bin:/usr/sbin:/usr/bin
export HOME=/root
export TERM=vt100

mount -t proc proc /proc 2>/dev/null || true
mount -t sysfs sysfs /sys 2>/dev/null || true
mount -t devtmpfs devtmpfs /dev 2>/dev/null || true
mount -t tmpfs -o mode=0755,nosuid,nodev tmpfs /run 2>/dev/null || true
mkdir -p /dev/pts /run/pstore /tmp /mnt /sys/kernel/config /sys/fs/pstore /etc/dropbear
mount -t devpts devpts /dev/pts 2>/dev/null || true
mount -t configfs none /sys/kernel/config 2>/dev/null || true
mount -t pstore pstore /sys/fs/pstore 2>/dev/null || true
hostname "${KK11_HOSTNAME}" 2>/dev/null || true
EOF
	cat >> "${stage}/init.omnipha" <<'EOF'

log_msg() {
	echo "$1" > /dev/kmsg 2>/dev/null || true
	[ -c /dev/ttyS0 ] && echo "$1" > /dev/ttyS0 2>/dev/null || true
	[ -c /dev/tty0 ] && echo "$1" > /dev/tty0 2>/dev/null || true
}

dump_pstore_content() {
	out="${1:-}"
	_emit_pstore() {
		echo "--- pstore (/sys/fs/pstore) ---"
		ls -la /sys/fs/pstore 2>/dev/null || true
		found=0
		for f in /sys/fs/pstore/*; do
			[ -f "$f" ] || continue
			found=1
			echo ">>> BEGIN $f <<<"
			if [ "$out" = "/dev/kmsg" ]; then
				# /dev/kmsg drops single writes >1024 B; emit bounded tail lines.
				tail -n 120 "$f" 2>/dev/null | cut -c1-800 | while IFS= read -r ln; do
					printf 'pstore: %s\n' "$ln"
				done || true
			else
				cat "$f" 2>/dev/null || true
			fi
			echo ""
			echo ">>> END $f <<<"
		done
		[ "$found" -eq 0 ] && echo "(no pstore files present)"
	}
	if [ -z "$out" ] || [ "$out" = "-" ]; then
		_emit_pstore
	elif [ "$out" = "/dev/kmsg" ]; then
		_emit_pstore | while IFS= read -r ln; do
			printf '%s\n' "$ln" > /dev/kmsg 2>/dev/null || true
		done
	else
		_emit_pstore > "$out" 2>/dev/null || true
	fi
}

dump_boot_snapshot() {
	out="${1:-}"
	_emit_snap() {
		echo "=== Omnipha MT6855 mainline boot snapshot ==="
		echo "Kernel: $(uname -a)"
		echo "Cmdline: $(cat /proc/cmdline 2>/dev/null)"
		echo "UDC: $(ls /sys/class/udc 2>/dev/null)"
		echo "Net: $(ip -o addr 2>/dev/null | tr '\n' '; ')"
		echo "Watchdog: $(ls /dev/watchdog* 2>/dev/null)"
		echo "Serial: $(ls /dev/ttyS* /dev/ttyGS* 2>/dev/null)"
		dump_pstore_content -
		echo "--- dmesg (tail 120) ---"
		dmesg 2>/dev/null | tail -n 120 || true
		echo "=== end boot snapshot ==="
	}
	if [ -z "$out" ] || [ "$out" = "-" ]; then
		_emit_snap
	else
		_emit_snap > "$out" 2>/dev/null || true
	fi
}

dump_to_expdb() {
	# Channel 2 (UFS storage feedback): if UFS is active and expdb is visible,
	# write a bounded snapshot at offset 127 MiB (0x7f00000) of the 128 MiB
	# expdb partition so LK AEE kedump at offset 0 is never clobbered.
	# Host readback: antumbra -b libusb read-offset 0x8008000 0x100000 /tmp/expdb-omnipha.log
	expdb_dev=""
	wait_ufs=0
	while [ "${wait_ufs}" -lt 6 ]; do
		for ue in /sys/class/block/*/uevent; do
			[ -r "$ue" ] || continue
			if grep -qx 'PARTNAME=expdb' "$ue" 2>/dev/null; then
				devname="$(sed -n 's/^DEVNAME=//p' "$ue" | head -n 1)"
				if [ -n "$devname" ] && [ -b "/dev/${devname}" ]; then
					expdb_dev="/dev/${devname}"
					break 2
				fi
			fi
		done
		[ -d /sys/bus/platform/drivers/ufshcd-mtk/112b0000.ufshci ] || break
		sleep 1
		wait_ufs=$((wait_ufs + 1))
	done
	[ -n "${expdb_dev}" ] || return 0
	snap="/tmp/omnipha-expdb-snap.txt"
	{
		echo "=== OMNIPHA_EXPDB_LOG_V1 ==="
		dump_boot_snapshot -
		echo "=== OMNIPHA_EXPDB_LOG_END ==="
	} > "${snap}" 2>/dev/null || return 0
	dd if=/dev/zero of="${expdb_dev}" bs=4096 seek=32512 count=64 conv=notrunc 2>/dev/null || true
	dd if="${snap}" of="${expdb_dev}" bs=4096 seek=32512 count=256 conv=notrunc 2>/dev/null || true
	sync
	EXPDB_LOG_STATUS="written (${expdb_dev} @ 127MiB)"
	log_msg "initramfs: wrote boot snapshot to ${expdb_dev} @ 127MiB"
}

consume_expdb_kedump() {
	# Stock LK kedump checks expdb[0..3] == 0xaee0dead on every normal boot;
	# while that header stays unconsumed (no Android aee_aed daemon on
	# Debian), LK overwrites 0x48090000 (ramoops) with the stale
	# SYS_PSTORE_RAW from expdb and AEE-LK skips saving new WDT-bite dumps.
	# Linux ramoops has already populated /sys/fs/pstore and initramfs has
	# copied it to /run/pstore, so clearing only the 4 KiB header at
	# expdb + 0 (leaving our snapshot at expdb + 127 MiB untouched) matches
	# Android aee_aed's post-boot consumption.
	expdb_dev=""
	for ue in /sys/class/block/*/uevent; do
		[ -r "$ue" ] || continue
		if grep -qx 'PARTNAME=expdb' "$ue" 2>/dev/null; then
			devname="$(sed -n 's/^DEVNAME=//p' "$ue" | head -n 1)"
			if [ -n "$devname" ] && [ -b "/dev/${devname}" ]; then
				expdb_dev="/dev/${devname}"
				break
			fi
		fi
	done
	[ -n "${expdb_dev}" ] || return 0
	magic="$(hexdump -n 4 -e '1/4 "%08x"' "${expdb_dev}" 2>/dev/null || true)"
	if [ "${magic}" = "aee0dead" ]; then
		dd if=/dev/zero of="${expdb_dev}" bs=4096 count=1 conv=notrunc 2>/dev/null || true
		sync
		log_msg "initramfs: consumed AEE kedump header (0xaee0dead) in ${expdb_dev}"
	fi
}

paint_rgbw_fb0() {
	# Display milestone (issue #6): paint 4 solid full-screen quadrants
	# (top-left Red, top-right Green, bottom-left Blue, bottom-right White)
	# onto /dev/fb0 (1080x2400x32 a8r8g8b8, stride 4352 = 1088*4).
	[ -c /dev/fb0 ] || return 0
	for vc in /sys/class/vtconsole/vtcon*; do
		if grep -qi 'frame buffer' "$vc/name" 2>/dev/null; then
			echo 0 > "$vc/bind" 2>/dev/null || true
		fi
	done
	mk540() {
		printf "$1$1$1$1$1$1$1$1$1$1" > /tmp/fb_p10
		cat /tmp/fb_p10 /tmp/fb_p10 /tmp/fb_p10 /tmp/fb_p10 /tmp/fb_p10 /tmp/fb_p10 > /tmp/fb_p60
		cat /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 /tmp/fb_p60 > "$2"
	}
	mk540 '\000\000\377\377' /tmp/fb_red
	mk540 '\000\377\000\377' /tmp/fb_grn
	mk540 '\377\000\000\377' /tmp/fb_blu
	mk540 '\377\377\377\377' /tmp/fb_wht
	stride="$(cat /sys/class/graphics/fb0/stride 2>/dev/null || echo 4352)"
	pad=$((stride - 4320))
	[ "${pad}" -gt 0 ] || pad=0
	if [ "${pad}" -gt 0 ]; then
		dd if=/dev/zero of=/tmp/fb_pad bs="${pad}" count=1 2>/dev/null
		cat /tmp/fb_red /tmp/fb_grn /tmp/fb_pad > /tmp/fb_row_rg
		cat /tmp/fb_blu /tmp/fb_wht /tmp/fb_pad > /tmp/fb_row_bw
	else
		cat /tmp/fb_red /tmp/fb_grn > /tmp/fb_row_rg
		cat /tmp/fb_blu /tmp/fb_wht > /tmp/fb_row_bw
	fi
	rep1200() {
		cat "$1" "$1" "$1" "$1" "$1" "$1" "$1" "$1" "$1" "$1" > /tmp/fb_r10
		cat /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 /tmp/fb_r10 > /tmp/fb_r100
		cat /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 /tmp/fb_r100 > "$2"
	}
	rep1200 /tmp/fb_row_rg /tmp/fb_top
	rep1200 /tmp/fb_row_bw /tmp/fb_bot
	cat /tmp/fb_top /tmp/fb_bot | dd of=/dev/fb0 bs=65536 2>/dev/null || true
	rm -f /tmp/fb_p10 /tmp/fb_p60 /tmp/fb_red /tmp/fb_grn /tmp/fb_blu /tmp/fb_wht /tmp/fb_pad /tmp/fb_row_rg /tmp/fb_row_bw /tmp/fb_r10 /tmp/fb_r100 /tmp/fb_top /tmp/fb_bot
	log_msg "initramfs: painted 4 RGBW quadrants onto /dev/fb0 (stride=${stride})"
}

log_msg "=== Omnipha MT6855 mainline bring-up initramfs ==="
log_msg "Kernel: $(uname -a)"
log_msg "Cmdline: $(cat /proc/cmdline 2>/dev/null)"
if [ -d /sys/fs/pstore ]; then
	log_msg "pstore entries: $(ls /sys/fs/pstore 2>/dev/null | tr '\n' ' ')"
	for f in /sys/fs/pstore/*; do
		[ -f "$f" ] || continue
		cp "$f" /run/pstore/ 2>/dev/null || true
	done
	dump_pstore_content /dev/kmsg
	[ -c /dev/ttyS0 ] && dump_pstore_content /dev/ttyS0
	[ -c /dev/tty0 ] && dump_pstore_content /dev/tty0
fi

WDT_DEV=""
WDT_ARMED=0
arm_watchdog() {
	[ "${WDT_ARMED}" -eq 1 ] && return 0
	WDT_DEV=""
	for w in /dev/watchdog0 /dev/watchdog; do
		if [ -c "$w" ]; then
			WDT_DEV="$w"
			break
		fi
	done
	if [ -n "${WDT_DEV}" ]; then
		exec 9>"${WDT_DEV}"
		WDT_ARMED=1
		WDT_TO="$(cat /sys/class/watchdog/watchdog0/timeout 2>/dev/null || echo 600)"
		log_msg "initramfs: armed ${WDT_DEV} (timeout=${WDT_TO}s failsafe)"
	else
		log_msg "initramfs: WARNING /dev/watchdog not found"
	fi
}

disarm_watchdog() {
	[ "${WDT_ARMED}" -eq 1 ] || return 0
	printf 'V' >&9 2>/dev/null || true
	exec 9>&- 2>/dev/null || true
	WDT_ARMED=0
	WDT_ST="$(cat /sys/class/watchdog/watchdog0/state 2>/dev/null || echo unknown)"
	log_msg "initramfs: disarmed ${WDT_DEV} via magic close (state=${WDT_ST})"
}

EXPDB_LOG_STATUS="not present"
RGBW_TEST=0
ROOT_SPEC=""
OMNIPHA_ROOT=""
ROOT_FSTYPE="ext4"
ROOT_WAIT=0
ROOT_FALLBACK_REASON=""
for arg in $(cat /proc/cmdline 2>/dev/null || true); do
	case "$arg" in
		omnipha_rgbw_test=1) RGBW_TEST=1 ;;
		root=*) ROOT_SPEC="${arg#root=}" ;;
		omnipha_root=*) OMNIPHA_ROOT="${arg#omnipha_root=}" ;;
		rootfstype=*) ROOT_FSTYPE="${arg#rootfstype=}" ;;
		rootwait) ROOT_WAIT=1 ;;
	esac
done
# Stock LK injects root=/dev/ram before boot.img cmdline; ignore it so bring-up
# boots stay in initramfs unless a real persistent root (e.g. PARTLABEL=linux)
# is explicitly requested.
if [ "${ROOT_SPEC}" = "/dev/ram" ] || [ "${ROOT_SPEC}" = "/dev/ram0" ]; then
	ROOT_SPEC=""
fi
if [ -z "${ROOT_SPEC}" ] && [ -n "${OMNIPHA_ROOT}" ]; then
	ROOT_SPEC="${OMNIPHA_ROOT}"
fi

if [ "${RGBW_TEST}" -eq 1 ]; then
	paint_rgbw_fb0
elif [ -c /dev/tty0 ]; then
	# Keep fbcon (vtcon1) bound on /dev/fb0 and disable VT blanking/powerdown
	printf '\033[9;0]\033[14;0]' > /dev/tty0 2>/dev/null || true
fi

# Bring up composite USB-C gadget (CDC-ECM usb0 + CDC-ACM ttyGS0) before
# switch_root so usb0 (172.16.42.1/24) stays up seamlessly into userspace.
if /sbin/gadget-setup.sh >/run/gadget-setup.log 2>&1; then
	log_msg "initramfs: $(tail -n 1 /run/gadget-setup.log 2>/dev/null)"
else
	log_msg "initramfs: USB gadget setup failed: $(cat /run/gadget-setup.log 2>/dev/null)"
fi

USB_NET_UP=0
if [ -d /sys/class/net/usb0 ]; then
	USB_NET_UP=1
fi

switch_to_mnt() {
	target_init=""
	if [ -x /mnt/sbin/init ]; then
		target_init="/sbin/init"
	elif [ -x /mnt/init ]; then
		target_init="/init"
	fi
	if [ -z "${target_init}" ]; then
		ROOT_FALLBACK_REASON="/mnt mounted but neither /sbin/init nor /init is executable"
		log_msg "initramfs: ${ROOT_FALLBACK_REASON}"
		return 1
	fi
	disarm_watchdog
	log_msg "initramfs: switching root to /mnt ${target_init} (usb0 kept up)"
	dmesg > /run/pstore/live-dmesg.txt 2>/dev/null || true
	mkdir -p /mnt/proc /mnt/sys /mnt/dev /mnt/run
	mount --move /run /mnt/run 2>/dev/null || true
	mount --move /proc /mnt/proc 2>/dev/null || true
	mount --move /sys /mnt/sys 2>/dev/null || true
	mount --move /dev /mnt/dev 2>/dev/null || true
	exec switch_root /mnt "${target_init}" || true
	mount --move /mnt/run /run 2>/dev/null || true
	mount --move /mnt/proc /proc 2>/dev/null || true
	mount --move /mnt/sys /sys 2>/dev/null || true
	mount --move /mnt/dev /dev 2>/dev/null || true
	ROOT_FALLBACK_REASON="exec switch_root /mnt ${target_init} failed"
	return 1
}

if [ -n "${ROOT_SPEC}" ]; then
	arm_watchdog
	log_msg "initramfs: looking for persistent root ${ROOT_SPEC} (${ROOT_FSTYPE}, rootwait=${ROOT_WAIT})"
	root_tries=10
	[ "${ROOT_WAIT}" -eq 1 ] && root_tries=30
	r_i=0
	root_dev=""
	while [ "${r_i}" -lt "${root_tries}" ]; do
		case "${ROOT_SPEC}" in
			PARTLABEL=*)
				lbl="${ROOT_SPEC#PARTLABEL=}"
				for uev in /sys/class/block/*/uevent; do
					[ -r "${uev}" ] || continue
					if grep -qx "PARTNAME=${lbl}" "${uev}" 2>/dev/null; then
						devname="$(sed -n 's/^DEVNAME=//p' "${uev}" | head -n 1)"
						if [ -n "${devname}" ] && [ -b "/dev/${devname}" ]; then
							root_dev="/dev/${devname}"
							break
						fi
					fi
				done
				;;
			PARTUUID=*)
				puuid="${ROOT_SPEC#PARTUUID=}"
				for uev in /sys/class/block/*/uevent; do
					[ -r "${uev}" ] || continue
					if grep -qix "PARTUUID=${puuid}" "${uev}" 2>/dev/null; then
						devname="$(sed -n 's/^DEVNAME=//p' "${uev}" | head -n 1)"
						if [ -n "${devname}" ] && [ -b "/dev/${devname}" ]; then
							root_dev="/dev/${devname}"
							break
						fi
					fi
				done
				;;
			/dev/*)
				[ -b "${ROOT_SPEC}" ] && root_dev="${ROOT_SPEC}"
				;;
		esac
		[ -n "${root_dev}" ] && break
		usleep 500000 2>/dev/null || sleep 1
		r_i=$((r_i + 1))
	done
	if [ -n "${root_dev}" ]; then
		consume_expdb_kedump
		if mount -t "${ROOT_FSTYPE}" -o rw "${root_dev}" /mnt 2>/run/pstore/root-mount.log; then
			log_msg "initramfs: mounted ${root_dev} (${ROOT_FSTYPE}, rw)"
			switch_to_mnt || log_msg "initramfs: switch_to_mnt failed on ${root_dev}: ${ROOT_FALLBACK_REASON}"
			umount /mnt 2>/dev/null || true
		else
			ROOT_FALLBACK_REASON="mount ${root_dev} (${ROOT_FSTYPE}) failed: $(cat /run/pstore/root-mount.log 2>/dev/null | tr '\n' ' ')"
			log_msg "initramfs: ${ROOT_FALLBACK_REASON}"
		fi
	else
		ROOT_FALLBACK_REASON="root ${ROOT_SPEC} not found after ${root_tries} checks"
		log_msg "initramfs: ${ROOT_FALLBACK_REASON}; falling back to rescue shell"
	fi
fi

# Rescue / bring-up path: disarm the failsafe watchdog BEFORE spawning
# background daemons (udhcpd/dropbear) so child processes never inherit fd 9
# and pin /dev/watchdog0 active.
if [ "${USB_NET_UP}" -eq 1 ] || [ -c /dev/ttyGS0 ]; then
	disarm_watchdog
fi

# Start DHCP server and Dropbear SSH on usb0
if [ "${USB_NET_UP}" -eq 1 ]; then
	cat > /tmp/udhcpd.conf <<'UDEOF'
start 172.16.42.2
end 172.16.42.20
interface usb0
lease_file /tmp/udhcpd.leases
opt subnet 255.255.255.0
opt lease 86400
UDEOF
	touch /tmp/udhcpd.leases
	udhcpd /tmp/udhcpd.conf 9>&- 2>/tmp/udhcpd.log || true
	log_msg "initramfs: udhcpd started on usb0 (172.16.42.1/24 -> .2..20)"
fi

if [ "${USB_NET_UP}" -eq 1 ] && [ -x /usr/sbin/dropbear ]; then
	if [ -s /root/.ssh/authorized_keys ]; then
		/usr/sbin/dropbear -F -R -s -E -p 172.16.42.1:22 9>&- >/tmp/dropbear.log 2>&1 &
		log_msg "initramfs: dropbear SSH started on 172.16.42.1:22 (key-only)"
	else
		/usr/sbin/dropbear -F -R -B -E -p 172.16.42.1:22 9>&- >/tmp/dropbear.log 2>&1 &
		log_msg "initramfs: dropbear SSH started on 172.16.42.1:22 (empty-password USB bring-up)"
	fi
fi

waited=0
while [ ! -c /dev/ttyGS0 ] && [ "${waited}" -lt 5 ]; do
	sleep 1
	waited=$((waited + 1))
done

if [ -c /dev/ttyGS0 ]; then
	disarm_watchdog
fi

dump_to_expdb
dump_boot_snapshot /tmp/boot-snapshot.txt

if [ "${RGBW_TEST}" -eq 0 ] && [ -c /dev/tty0 ]; then
	{
		echo ""
		echo "====================================================="
		echo "  Omnipha Linux on Cubot KingKong 11 (MT6855)"
		echo "====================================================="
		echo "  Kernel : $(uname -r) ($(uname -m))"
		echo "  CPUs   : $(cat /sys/devices/system/cpu/online 2>/dev/null)"
		echo "  Memory : $(sed -n 's/^MemTotal:[[:space:]]*//p' /proc/meminfo 2>/dev/null)"
		echo "  Display: /dev/fb0 $(cat /sys/class/graphics/fb0/virtual_size 2>/dev/null) fbcon=TER16x32"
		echo "  Storage: expdb ${EXPDB_LOG_STATUS}"
		echo "  USB Net: usb0 172.16.42.1/24 (DHCP .2..20)"
		echo "  SSH    : dropbear root@172.16.42.1:22"
		echo "  Serial : /dev/ttyGS0 + /dev/ttyS0"
		if [ -n "${ROOT_FALLBACK_REASON}" ]; then
			echo "  Mode   : RESCUE FALLBACK (${ROOT_FALLBACK_REASON})"
		else
			echo "  Status : READY (fbcon persistent on /dev/tty0)"
		fi
		echo "====================================================="
	} > /dev/tty0 2>/dev/null || true
fi

if [ -c /dev/ttyGS0 ]; then
	log_msg "initramfs: starting interactive shell on /dev/ttyGS0"
	while :; do
		setsid /bin/sh -c 'exec /bin/sh </dev/ttyGS0 >/dev/ttyGS0 2>&1' || sleep 1
	done
elif [ "${USB_NET_UP}" -eq 1 ]; then
	log_msg "initramfs: usb0 SSH active (no ttyGS0); staying up"
	while :; do
		sleep 60
	done
fi

log_msg "initramfs: no USB console or usb0 net; arming 600s hardware watchdog safety net"
arm_watchdog

log_msg "initramfs: keeping /dev/tty0 log visible for 60s before fast reboot -f"
if [ -c /dev/tty0 ]; then
	dump_pstore_content /dev/tty0
	dmesg | tail -n 40 > /dev/tty0 2>/dev/null || true
elif [ -c /dev/fb0 ]; then
	dump_pstore_content /dev/fb0
fi
[ -c /dev/ttyS0 ] && dump_pstore_content /dev/ttyS0
sleep 60
log_msg "initramfs: no USB gadget; attempting fast reboot -f (watchdog fd 9 remains armed as 600s safety net)"
sync
reboot -f
while :; do
	sleep 60
done
EOF
	chmod 0755 "${stage}/init.omnipha"
	ln -sf init.omnipha "${stage}/init"

	find "${stage}" -exec touch -h -d "@${SOURCE_DATE_EPOCH}" {} + 2>/dev/null || true
	(
		cd "${stage}"
		find . -print0 | LC_ALL=C sort -z | \
			cpio --null -o -H newc --reproducible -R 0:0 2>/dev/null | \
			lz4 -l -9 -f > "${out_cpio_lz4}"
	)
}

# Refuse stale source-tree generated headers that shadow O=OUT_DIR builds
# (issue #98: stale include/generated/autoconf.h without CONFIG_MODULE_UNLOAD
# produced modules missing mod_unload and broke Deck on reboot).
check_clean_generated_headers() {
	local repo_real out_real stale
	repo_real="$(realpath "${REPO_ROOT}")"
	out_real="$(realpath "${OUT_DIR}")"
	if [ "${out_real}" != "${repo_real}" ]; then
		for stale in "${REPO_ROOT}/include/generated" "${REPO_ROOT}/include/config"; do
			if [ -e "${stale}" ]; then
				echo "ERROR: stale source-tree generated headers at ${stale}; remove them before building with O=${OUT_DIR} (issue #98)" >&2
				exit 1
			fi
		done
	fi
}

# Verify OUT_DIR/include/generated/autoconf.h agrees with OUT_DIR/.config for
# vermagic-affecting symbols and print the expected full vermagic string.
expected_vermagic() {
	python3 - "${OUT_DIR}" <<'PY'
import re
import sys
from pathlib import Path

out = Path(sys.argv[1])
cfg_path = out / ".config"
hdr_path = out / "include" / "generated" / "autoconf.h"
rel_path = out / "include" / "config" / "kernel.release"
for p in (cfg_path, hdr_path, rel_path):
    if not p.is_file():
        sys.exit(f"ERROR: missing {p}; build the kernel / run modules_prepare first")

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
}

build_kernel() {
	check_clean_generated_headers
	mkdir -p "${OUT_DIR}"
	if [ ! -f "${OUT_DIR}/.config" ] || [ "${SYNC_DEFCONFIG}" = "1" ]; then
		make O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" "${DEFCONFIG}"
	fi
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" Image Image.gz
	local built_krel
	built_krel="$(kernel_release)"
	if [ "${built_krel}" != "${TARGET_KERNEL_RELEASE}" ]; then
		echo "ERROR: built kernel.release '${built_krel}' != TARGET_KERNEL_RELEASE '${TARGET_KERNEL_RELEASE}' (issue #112)" >&2
		exit 1
	fi
	echo "== Kernel release: ${built_krel} =="
}

build_dtb() {
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" "${DTB_REL}"
	[ -f "${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}" ] || {
		echo "ERROR: DTB not found after build: ${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}" >&2
		exit 1
	}
}

build_modules() {
	check_clean_generated_headers
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" modules_prepare
	local mod_krel
	mod_krel="$(kernel_release)"
	if [ "${mod_krel}" != "${TARGET_KERNEL_RELEASE}" ]; then
		echo "ERROR: modules_prepare kernel.release '${mod_krel}' != TARGET_KERNEL_RELEASE '${TARGET_KERNEL_RELEASE}' (issue #112)" >&2
		exit 1
	fi
	expected_vermagic >/dev/null
	rm -rf "${OUT_DIR}/modules"
	make -j"${JOBS}" O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" modules
	make O="${OUT_DIR}" ARCH=arm64 LLVM=1 KERNELRELEASE="${TARGET_KERNEL_RELEASE}" INSTALL_MOD_PATH="${OUT_DIR}/modules" modules_install
}

# Read the kernel release this build tree produces (utsrelease).
kernel_release() {
	local rel
	rel="$(cat "${OUT_DIR}/include/config/kernel.release" 2>/dev/null || true)"
	if [ -z "${rel}" ] && [ -x "${OUT_DIR}/scripts/mod/modpost" ]; then
		rel="$(make -s -C "${OUT_DIR}" ARCH=arm64 LLVM=1 kernelrelease 2>/dev/null || true)"
	fi
	[ -n "${rel}" ] || {
		echo "ERROR: cannot determine kernel release from ${OUT_DIR}/include/config/kernel.release" >&2
		exit 1
	}
	printf '%s\n' "${rel}"
}

# First vermagic token ("7.3.8-gXXXX") of a .ko or Image, empty if absent.
module_vermagic() {
	python3 - "$1" <<'PY'
import re
import sys

data = open(sys.argv[1], "rb").read()
m = re.search(rb"vermagic=([^\x00 ]+)", data)
print(m.group(1).decode() if m else "")
PY
}

# Full vermagic string ("7.3.8-gXXXX SMP preempt mod_unload aarch64") of a .ko.
module_vermagic_full() {
	python3 - "$1" <<'PY'
import re
import sys

data = open(sys.argv[1], "rb").read()
m = re.search(rb"vermagic=([^\x00\n]+)", data)
print(m.group(1).decode(errors="replace").strip() if m else "")
PY
}

# Verify a staged .ko matches the full expected vermagic (incl. mod_unload).
verify_module_vermagic() {
	local ko="$1"
	local expected="$2"
	local actual
	[ -f "${ko}" ] || {
		echo "ERROR: required module missing: ${ko} (issue #98)" >&2
		exit 1
	}
	actual="$(module_vermagic_full "${ko}")"
	if [ "${actual}" != "${expected}" ]; then
		echo "ERROR: ${ko} vermagic '${actual}' != expected '${expected}' (issue #98)" >&2
		exit 1
	fi
}

# Build the out-of-tree PowerVR KM module and stage it into the modules tree
# (issue #98). The GPU module lives in one directory per kernel version, so it
# must be rebuilt and staged with every kernel install; a missing or
# vermagic-mismatched module (incl. missing mod_unload) leaves Deck down.
stage_gpu_modules() {
	check_clean_generated_headers
	local krel="$1"
	local expected
	expected="$(expected_vermagic)"
	OUT_DIR="${OUT_DIR}" "${REPO_ROOT}/scripts/build-mt6855-gpu.sh"
	local ko="${OUT_DIR}/gpu-modules/pvrsrvkm_mt6855.ko"
	local dest="${OUT_DIR}/modules/lib/modules/${krel}/extra/pvrsrvkm_mt6855.ko"
	local mfg_dest="${OUT_DIR}/modules/lib/modules/${krel}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko"
	verify_module_vermagic "${mfg_dest}" "${expected}"
	[ -f "${ko}" ] || {
		echo "ERROR: GPU module build produced no ${ko}" >&2
		exit 1
	}
	mkdir -p "$(dirname "${dest}")"
	install -m 0644 "${ko}" "${dest}"
	verify_module_vermagic "${dest}" "${expected}"
	echo "== Staged pvrsrvkm_mt6855.ko into lib/modules/${krel}/extra (vermagic ${expected}) =="
}

# Build the out-of-tree MT6631 Wi-Fi/BT modules and stage them into extra/,
# verifying full vermagic (incl. mod_unload) for every staged .ko (issue #98).
stage_wifi_modules() {
	check_clean_generated_headers
	local krel="$1"
	local expected
	expected="$(expected_vermagic)"
	OUT_DIR="${OUT_DIR}" "${REPO_ROOT}/scripts/build-mt6855-wifi.sh"
	local mod_dir="${OUT_DIR}/wifi-modules"
	local dest_dir="${OUT_DIR}/modules/lib/modules/${krel}/extra"
	mkdir -p "${dest_dir}"
	local count=0
	for ko in "${mod_dir}"/*.ko; do
		[ -f "${ko}" ] || {
			echo "ERROR: Wi-Fi module build produced no .ko files in ${mod_dir}" >&2
			exit 1
		}
		local base
		base="$(basename "${ko}")"
		install -m 0644 "${ko}" "${dest_dir}/${base}"
		verify_module_vermagic "${dest_dir}/${base}" "${expected}"
		count=$((count + 1))
	done
	echo "== Staged ${count} Wi-Fi/BT modules into lib/modules/${krel}/extra (vermagic ${expected}) =="
}

# Stage the modules tree into DIST_DIR/modules.tar.gz (the tarball the on-device
# kingkong-11-kernel-update installs) and record the kernel release next to it.
pack_modules_tar() {
	local krel="$1"
	local tree="${OUT_DIR}/modules"
	local modroot="${tree}/lib/modules/${krel}"
	[ -d "${modroot}" ] || {
		echo "ERROR: modules tree missing: ${modroot}" >&2
		exit 1
	}
	local expected
	expected="$(expected_vermagic)"
	# Fail loudly if ANY staged module (incl. mt6855-mfg-pwr.ko,
	# pvrsrvkm_mt6855.ko, or modem modules) has a stale vermagic or lacks
	# mod_unload (issue #98).
	verify_module_vermagic "${modroot}/kernel/drivers/soc/mediatek/mt6855-mfg-pwr.ko" "${expected}"
	if [ "${WITH_GPU_MODULES}" = "1" ]; then
		verify_module_vermagic "${modroot}/extra/pvrsrvkm_mt6855.ko" "${expected}"
	fi
	python3 - "${modroot}" "${expected}" <<'PY'
import re
import sys
from pathlib import Path

modroot = Path(sys.argv[1])
expected = sys.argv[2]
bad = []
for ko in sorted(modroot.rglob("*.ko")):
    data = ko.read_bytes()
    m = re.search(rb"vermagic=([^\x00\n]+)", data)
    actual = m.group(1).decode(errors="replace").strip() if m else ""
    if actual != expected:
        bad.append(f"{ko.relative_to(modroot)}: '{actual}' != '{expected}'")
if bad:
    sys.exit("ERROR: module vermagic check failed (issue #98):\n  " + "\n  ".join(bad))
print(f"== Verified all .ko modules in {modroot} match vermagic '{expected}' ==")
PY
	# make modules_install already ran depmod over this tree; re-run it after
	# staging the out-of-tree GPU module so its modules.dep entry is current.
	INSTALL_MOD_PATH="${tree}" objtree="${OUT_DIR}" \
		"${REPO_ROOT}/scripts/depmod.sh" "${krel}"
	tar -C "${tree}" -czf "${DIST_DIR}/modules.tar.gz" "lib/modules/${krel}"
	printf '%s\n' "${krel}" > "${DIST_DIR}/kernel-release"
	echo "== Staged ${DIST_DIR}/modules.tar.gz for kernel ${krel} =="
}

pack_boot_img() {
	local kernel="${OUT_DIR}/arch/arm64/boot/${KERNEL_IMAGE}"
	[ -f "${kernel}" ] || { echo "ERROR: kernel image missing: ${kernel}" >&2; exit 1; }
	local ramdisk_args=()
	if [ "${NO_INITRAMFS}" != "1" ]; then
		local ramdisk_path="${DIST_DIR}/initramfs.cpio.lz4"
		prepare_initramfs "${ramdisk_path}"
		ramdisk_args=(--ramdisk "${ramdisk_path}")
	fi
	local dtb_args=()
	if [ "${SKIP_DTB}" != "1" ] && [ "${BOOT_HEADER_VERSION}" = "2" ]; then
		dtb_args=(--dtb "${OUT_DIR}/arch/arm64/boot/dts/${DTB_REL}")
	fi
	validate_cmdline_root "${CMDLINE}"
	validate_cmdline_ramoops "${CMDLINE}" "${RAMOOPS_CFG_CHECK}"
	rm -f "${DIST_DIR}/boot.img"
	mkbootimg \
		--kernel "${kernel}" \
		"${ramdisk_args[@]}" \
		"${dtb_args[@]}" \
		--cmdline "${CMDLINE}" \
		--os_version 12.0.0 \
		--os_patch_level 2099-12 \
		--header_version "${BOOT_HEADER_VERSION}" \
		--pagesize "${BOOT_PAGE_SIZE}" \
		--output "${DIST_DIR}/boot.img"
	unpack_bootimg --boot_img "${DIST_DIR}/boot.img" --out "${OUT_DIR}/boot-verify" >/dev/null
	local boot_cmdline
	boot_cmdline="$(python3 - "${DIST_DIR}/boot.img" <<'PY'
import struct, sys
with open(sys.argv[1], "rb") as f:
    hdr = f.read(4096)
if hdr[:8] != b"ANDROID!":
    sys.exit("ERROR: packed boot.img missing ANDROID! magic")
hdr_ver, = struct.unpack_from("<I", hdr, 40)
if hdr_ver in (3, 4):
    raw = hdr[44:44 + 1536]
    print(raw.split(b"\x00", 1)[0].decode("utf-8", "replace"))
elif hdr_ver == 2:
    base = hdr[64:64 + 512].split(b"\x00", 1)[0].decode("utf-8", "replace")
    extra = hdr[608:608 + 1024].split(b"\x00", 1)[0].decode("utf-8", "replace")
    print(" ".join(p for p in (base, extra) if p))
else:
    sys.exit(f"ERROR: unsupported Android boot header version {hdr_ver}")
PY
)"
	validate_cmdline_root "${boot_cmdline}"
	validate_cmdline_ramoops "${boot_cmdline}" "${RAMOOPS_CFG_CHECK}"
	echo "== Verified boot.img cmdline: single stage-7 ramoops.* key set =="
	if [ -f "${OUT_DIR}/include/config/kernel.release" ]; then
		local expected_krel boot_krel
		expected_krel="$(kernel_release)"
		boot_krel="$(python3 - "${DIST_DIR}/boot.img" <<'PY'
import gzip, re, struct, sys
with open(sys.argv[1], "rb") as f:
    hdr = f.read(4096)
    ksize, = struct.unpack_from("<I", hdr, 8)
    kdata = f.read(ksize)
if kdata[:2] == b"\x1f\x8b":
    kdata = gzip.decompress(kdata)
m = re.search(rb"Linux version ([^\s\x00]+)", kdata)
print(m.group(1).decode("ascii", "replace") if m else "")
PY
)"
		if [ "${boot_krel}" != "${expected_krel}" ]; then
			echo "ERROR: packed boot.img kernel release '${boot_krel}' != expected '${expected_krel}' (issue #98)" >&2
			exit 1
		fi
		echo "== Verified boot.img kernel release: ${boot_krel} =="
	fi

	if [ "${AVB_FOOTER}" = "1" ]; then
		local key_path="${AVB_KEY}"
		if [ -z "${key_path}" ]; then
			mkdir -p "${OUT_DIR}/tools"
			key_path="${OUT_DIR}/tools/avb-dev-key.pem"
			if [ ! -f "${key_path}" ]; then
				openssl genrsa -out "${key_path}" 2048 2>/dev/null
				chmod 0600 "${key_path}"
			fi
		fi
		python3 "${REPO_ROOT}/scripts/add-avb-hash-footer.py" \
			--image "${DIST_DIR}/boot.img" \
			--partition-name boot \
			--partition-size "${BOOT_PARTITION_SIZE}" \
			--key "${key_path}" \
			--rollback-index 0 \
			--prop com.android.build.boot.os_version:12 \
			--prop com.android.build.boot.security_patch:2024-04-05 \
			--prop com.android.build.boot.fingerprint:CUBOT/KINGKONG_11_EEA/KINGKONG_11:15/AP3A.240905.015.A2/2025294:user/release-keys
	fi
}

main() {
	require_tools
	setup_reproducibility_env
	TMP_DIR="$(mktemp -d)"
	mkdir -p "${DIST_DIR}"

	if [ "${CLEAN_BUILD}" = "1" ]; then
		rm -rf "${OUT_DIR}"
		mkdir -p "${OUT_DIR}" "${DIST_DIR}"
	fi

	TARGET_KERNEL_RELEASE="$(determine_kernel_release)"
	echo "== Target KERNELRELEASE: ${TARGET_KERNEL_RELEASE} =="

	if [ "${SKIP_KERNEL}" != "1" ]; then
		build_kernel
	fi
	if [ "${SKIP_DTB}" != "1" ]; then
		build_dtb
	fi
	if [ "${WITH_MODULES}" = "1" ] && [ "${SKIP_KERNEL}" != "1" ]; then
		build_modules
		local krel
		krel="$(kernel_release)"
		if [ "${WITH_GPU_MODULES}" = "1" ]; then
			stage_gpu_modules "${krel}"
		fi
		if [ "${WITH_WIFI_MODULES}" = "1" ]; then
			stage_wifi_modules "${krel}"
		fi
		pack_modules_tar "${krel}"
	fi
	pack_boot_img

	if [ "${WITH_MODULES}" = "1" ] && [ "${AVB_FOOTER}" = "1" ]; then
		[ -f "${DIST_DIR}/modules.tar.gz" ] || {
			echo "ERROR: ${DIST_DIR}/modules.tar.gz missing; cannot verify boot.img release against modules (issue #112)" >&2
			exit 1
		}
		local gate_args=(
			--verify-only
			--boot "${DIST_DIR}/boot.img"
			--modules "${DIST_DIR}/modules.tar.gz"
			--expected-release "${TARGET_KERNEL_RELEASE}"
		)
		case " ${CMDLINE} " in
			*" panic="*) ;;
			*) gate_args+=(--allow-no-panic) ;;
		esac
		python3 "${REPO_ROOT}/Documentation/kingkong-11/kingkong-11-kernel-update" "${gate_args[@]}"
	fi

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
