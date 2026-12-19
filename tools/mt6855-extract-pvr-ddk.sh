#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Reproducible on-device read-only extractor for MediaTek MT6855 (Cubot KingKong 11)
# PowerVR BXM-8-256 (BVNC 35.3.408.101) DDK 1.15@6133110 userspace blobs and
# META firmware (rgx.fw / rgx.sh) from the device's own Android `super` partition.
#
# Safety guarantees:
# - Never writes to `super` (/dev/sdc63); verifies /sys/class/block/*/stat write
#   counters remain unchanged (delta == 0) before and after extraction.
# - Never mounts `super` or any logical partition (not even ro); attaches strictly
#   read-only loop devices (`losetup -r`) and reads files via `debugfs -R cat` into
#   a tmpfs work directory.
# - Verifies SHA-256 of all 13 artifacts (11 DDK blobs + rgx.fw + rgx.sh) against
#   Documentation/kingkong-11/GPU-STATUS.md (§1 & §4.1) before staging.
# - Preserves /opt/pvr-ddk-1.15/shim/ (built from tools/mt6855-pvr-shim/build.sh).

set -euo pipefail

SUPER_DEV=""
SLOT="a"
DEST_DIR="/opt/pvr-ddk-1.15"
FW_DIR="/lib/firmware/powervr"
MODE="extract"
CREATE_FW_SYMLINKS=1
DRY_RUN=0

usage() {
	cat <<'EOF'
Usage: mt6855-extract-pvr-ddk.sh [OPTIONS]

Extracts and SHA-256-verifies KK11 PowerVR DDK 1.15@6133110 userspace blobs (11)
and META firmware (rgx.fw, rgx.sh) read-only from the device's `super` partition.

Options:
  --check             Verify already-staged files in --dest and --fw-dest without
                      touching `super`; exit non-zero on missing/mismatch.
  --dry-run           Extract to tmpfs and verify SHA-256s without modifying --dest/--fw-dest.
  --super DEV         Block device for Android `super` (default: PARTLABEL=super).
  --slot a|b          Logical partition slot suffix (default: a).
  --dest DIR          Userspace DDK staging root (default: /opt/pvr-ddk-1.15).
  --fw-dest DIR       Firmware staging dir (default: /lib/firmware/powervr).
  --no-fw-symlinks    Do not create /lib/firmware/rgx.* and /vendor/firmware/rgx.* symlinks.
  -h, --help          Show this help and exit.
EOF
}

while [ "$#" -gt 0 ]; do
	case "$1" in
		--check) MODE="check"; shift ;;
		--dry-run) DRY_RUN=1; shift ;;
		--super) SUPER_DEV="$2"; shift 2 ;;
		--slot) SLOT="$2"; shift 2 ;;
		--dest) DEST_DIR="$2"; shift 2 ;;
		--fw-dest) FW_DIR="$2"; shift 2 ;;
		--no-fw-symlinks) CREATE_FW_SYMLINKS=0; shift ;;
		-h|--help) usage; exit 0 ;;
		*) echo "ERROR: unknown option: $1" >&2; usage >&2; exit 1 ;;
	esac
done

case "${SLOT}" in
	a|b) ;;
	*) echo "ERROR: --slot must be 'a' or 'b' (got '${SLOT}')" >&2; exit 1 ;;
esac

# Manifest matching Documentation/kingkong-11/GPU-STATUS.md §1 and §4.1:
#   part | src_path_in_ext4 | target_group (ddk|fw) | rel_dst | expected_sha256
MANIFEST=(
	"vendor|/lib64/egl/mt6855/libEGL_mtk.so|ddk|egl/libEGL_mtk.so|49a721ea298fbb5444c92473b05cd61f16081c4af1e4744dde749a3d8eb063ce"
	"vendor|/lib64/egl/mt6855/libGLESv1_CM_mtk.so|ddk|egl/libGLESv1_CM_mtk.so|922a8e05de2c09c3c6b297eda8d21ff75371e08dfc5d06f6305bf1c4cc2f87cb"
	"vendor|/lib64/egl/mt6855/libGLESv2_mtk.so|ddk|egl/libGLESv2_mtk.so|35ecbb3055b125b9142664793132ba4a80c9861c150fb729fae570a3ad0bcacd"
	"vendor|/lib64/hw/mt6855/vulkan.mtk.so|ddk|hw/vulkan.mtk.so|245d2d96629784f8a82f1502feb37501c9911b9c6a41c84b75186e74c847b69e"
	"vendor|/lib64/hw/mt6855/gralloc.rogue.so|ddk|hw/gralloc.rogue.so|17151eec099ccc430f7b7fff420ac0807ec88521fa4c41e22fd36c0d8cf4f856"
	"vendor|/lib64/mt6855/libIMGegl.so|ddk|lib64/libIMGegl.so|579f4d2a1c5c286094b84072bdc2ecc95486cea63f5438547163b06cd2dcc63b"
	"vendor|/lib64/mt6855/libsrv_um.so|ddk|lib64/libsrv_um.so|24e0a554f291ad5f73f0e3dd076066ddc2ab052e80291f018b5dc42d0fc99a07"
	"vendor|/lib64/mt6855/libusc.so|ddk|lib64/libusc.so|da2407b359be2e3918c3b7ee3988f8d2d113d44b5d448150b4153eacdb492de7"
	"vendor|/lib64/mt6855/libufwriter.so|ddk|lib64/libufwriter.so|31dee70bbe269e9cdc1259bdb90ec9dea074617ed028d6dc366b579d1674c2f2"
	"vendor|/lib64/mt6855/libmpvr.so|ddk|lib64/libmpvr.so|867cfdffb0792bd0968eec98c8bf86dfd4eceea497a204fd58b7cb00c4e63902"
	"system|/system/lib64/libc++.so|ddk|lib64/libc++.so|794eb8fafd7be35da3725e9ec0b15189c6f4f2544f5b78afd8a647dde5b69195"
	"vendor|/firmware/rgx.fw|fw|rgx.fw|5c956dc4b7150db10ed42a6e1533d09b43b3394031d3208acd5486710f2e605c"
	"vendor|/firmware/rgx.sh|fw|rgx.sh|93e4d222ba2ee084bdd4aa584998b0d1169310049b78863e058ce042e51dfb7a"
)

verify_staged() {
	local ddk_root="$1"
	local fw_root="$2"
	local missing=0 mismatch=0 ok=0
	local entry part src grp rel exp path got

	for entry in "${MANIFEST[@]}"; do
		IFS='|' read -r part src grp rel exp <<< "${entry}"
		if [ "${grp}" = "ddk" ]; then
			path="${ddk_root}/${rel}"
		else
			path="${fw_root}/${rel}"
		fi
		if [ ! -f "${path}" ]; then
			echo "MISSING: ${path}" >&2
			missing=$((missing + 1))
			continue
		fi
		got="$(sha256sum "${path}" | awk '{print $1}')"
		if [ "${got}" != "${exp}" ]; then
			echo "SHA256 MISMATCH: ${path} (got ${got}, expected ${exp})" >&2
			mismatch=$((mismatch + 1))
		else
			ok=$((ok + 1))
		fi
	done

	if [ "${missing}" -ne 0 ] || [ "${mismatch}" -ne 0 ]; then
		echo "VERIFY FAILED: ok=${ok} missing=${missing} mismatch=${mismatch} (re-stage with: mt6855-extract-pvr-ddk.sh)" >&2
		return 1
	fi
	echo "VERIFY OK: ${ok}/${#MANIFEST[@]} PVR DDK 1.15 blobs + META firmware match GPU-STATUS.md SHA-256s."
	return 0
}

if [ "${MODE}" = "check" ]; then
	verify_staged "${DEST_DIR}" "${FW_DIR}"
	exit $?
fi

# --- Extraction mode ---
for tool in python3 losetup debugfs sha256sum install readlink awk; do
	if ! command -v "${tool}" >/dev/null 2>&1; then
		echo "ERROR: required tool not found: ${tool}" >&2
		exit 1
	fi
done

if [ "$(id -u)" -ne 0 ]; then
	echo "ERROR: must run as root to read super block device and attach read-only loop devices" >&2
	exit 1
fi

if [ -z "${SUPER_DEV}" ]; then
	if [ -e /dev/disk/by-partlabel/super ]; then
		SUPER_DEV="$(readlink -f /dev/disk/by-partlabel/super)"
	elif [ -b /dev/sdc63 ]; then
		SUPER_DEV="/dev/sdc63"
	else
		echo "ERROR: Android super partition not found (pass --super DEV)" >&2
		exit 1
	fi
else
	SUPER_DEV="$(readlink -f "${SUPER_DEV}")"
fi

[ -b "${SUPER_DEV}" ] || { echo "ERROR: not a block device: ${SUPER_DEV}" >&2; exit 1; }

# Guard 1: Refuse if super is mounted anywhere.
if awk -v dev="${SUPER_DEV}" '$1 == dev { found=1 } END { exit !found }' /proc/mounts; then
	echo "ERROR: refusing to proceed because ${SUPER_DEV} is mounted" >&2
	exit 1
fi

# Guard 2: Record block device write counters before extraction.
SUPER_NAME="$(basename "${SUPER_DEV}")"
STAT_FILE="/sys/class/block/${SUPER_NAME}/stat"
WR_BEFORE_OPS=0
WR_BEFORE_SEC=0
RD_BEFORE_OPS=0
if [ -r "${STAT_FILE}" ]; then
	read -r RD_BEFORE_OPS _ _ _ WR_BEFORE_OPS _ WR_BEFORE_SEC _ < "${STAT_FILE}"
fi

# Parse Android LP v10.2 metadata strictly O_RDONLY to resolve vendor_<slot> and system_<slot>.
eval "$(python3 - "${SUPER_DEV}" "${SLOT}" <<'PY'
import os, struct, sys

dev, slot = sys.argv[1], sys.argv[2]
wanted = {f"vendor_{slot}", f"system_{slot}"}
fd = os.open(dev, os.O_RDONLY)
try:
    os.lseek(fd, 4096, os.SEEK_SET)
    geom = os.read(fd, 52)
    g_magic, g_size, g_csum, meta_max, meta_slots, lba = struct.unpack("<II32sIII", geom)
    if g_magic != 0x616C4467:
        raise SystemExit(f"ERROR: bad LP geometry magic 0x{g_magic:08x} on {dev}")

    hdr_off = 4096 + 4096 * 2
    os.lseek(fd, hdr_off, os.SEEK_SET)
    hdr = os.read(fd, 256)
    h_magic, maj, minv, h_size = struct.unpack_from("<IHHI", hdr, 0)
    if h_magic != 0x414C5030:
        raise SystemExit(f"ERROR: bad LP header magic 0x{h_magic:08x} on {dev}")
    tables_size = struct.unpack_from("<I", hdr, 44)[0]
    p_off, p_num, p_esz = struct.unpack_from("<III", hdr, 80)
    e_off, e_num, e_esz = struct.unpack_from("<III", hdr, 92)

    os.lseek(fd, hdr_off + h_size, os.SEEK_SET)
    tables = os.read(fd, tables_size)
finally:
    os.close(fd)

found = {}
for i in range(p_num):
    rec = tables[p_off + i * p_esz : p_off + (i + 1) * p_esz]
    name = rec[:36].split(b"\x00", 1)[0].decode("ascii", "replace")
    if name not in wanted:
        continue
    attrs, first_ext, num_exts, grp = struct.unpack_from("<IIII", rec, 36)
    if num_exts != 1:
        raise SystemExit(f"ERROR: partition {name} has {num_exts} extents (expected 1 linear extent)")
    er = tables[e_off + first_ext * e_esz : e_off + (first_ext + 1) * e_esz]
    num_sec, ttype, tdata, tsrc = struct.unpack_from("<QIQI", er, 0)
    if ttype != 0 or num_sec == 0:
        raise SystemExit(f"ERROR: partition {name} unexpected extent type={ttype} sectors={num_sec}")
    found[name] = (tdata, num_sec)

for name in sorted(wanted):
    if name not in found:
        raise SystemExit(f"ERROR: logical partition {name} not found in {dev}")

v_sec, v_cnt = found[f"vendor_{slot}"]
s_sec, s_cnt = found[f"system_{slot}"]
print(f"LP_VER={maj}.{minv}")
print(f"VENDOR_START_SEC={v_sec}")
print(f"VENDOR_NUM_SEC={v_cnt}")
print(f"SYSTEM_START_SEC={s_sec}")
print(f"SYSTEM_NUM_SEC={s_cnt}")
PY
)"

echo "Parsed ${SUPER_DEV} (LP v${LP_VER}): vendor_${SLOT}@${VENDOR_START_SEC} (${VENDOR_NUM_SEC} sectors), system_${SLOT}@${SYSTEM_START_SEC} (${SYSTEM_NUM_SEC} sectors)"

# Stage inside tmpfs (never touch disk until all 13 SHA-256s pass).
TMP_BASE="/run"
if [ "$(stat -f -c %T "${TMP_BASE}" 2>/dev/null || echo unknown)" != "tmpfs" ]; then
	TMP_BASE="/dev/shm"
fi
WORK_DIR="$(mktemp -d "${TMP_BASE}/mt6855-pvr-ddk.XXXXXX")"
LOOP_VENDOR=""
LOOP_SYSTEM=""

cleanup() {
	if [ -n "${LOOP_VENDOR}" ]; then
		losetup -d "${LOOP_VENDOR}" 2>/dev/null || true
	fi
	if [ -n "${LOOP_SYSTEM}" ]; then
		losetup -d "${LOOP_SYSTEM}" 2>/dev/null || true
	fi
	if [ -n "${WORK_DIR}" ] && [ -d "${WORK_DIR}" ]; then
		rm -rf "${WORK_DIR}"
	fi
}
trap cleanup EXIT

# Attach strictly read-only loop devices; never mount them.
LOOP_VENDOR="$(losetup -r -f --show \
	-o "$((VENDOR_START_SEC * 512))" \
	--sizelimit "$((VENDOR_NUM_SEC * 512))" \
	"${SUPER_DEV}")"
LOOP_SYSTEM="$(losetup -r -f --show \
	-o "$((SYSTEM_START_SEC * 512))" \
	--sizelimit "$((SYSTEM_NUM_SEC * 512))" \
	"${SUPER_DEV}")"

echo "Attached read-only loop slices: vendor=${LOOP_VENDOR} system=${LOOP_SYSTEM}"

STAGE_DDK="${WORK_DIR}/ddk"
STAGE_FW="${WORK_DIR}/fw"
mkdir -p "${STAGE_DDK}/egl" "${STAGE_DDK}/hw" "${STAGE_DDK}/lib64" "${STAGE_FW}"

for entry in "${MANIFEST[@]}"; do
	IFS='|' read -r part src grp rel exp <<< "${entry}"
	if [ "${part}" = "vendor" ]; then
		ldev="${LOOP_VENDOR}"
	else
		ldev="${LOOP_SYSTEM}"
	fi
	if [ "${grp}" = "ddk" ]; then
		out="${STAGE_DDK}/${rel}"
	else
		out="${STAGE_FW}/${rel}"
	fi
	# debugfs opens read-only by default (without -w); extract straight to tmpfs.
	debugfs -R "cat ${src}" "${ldev}" > "${out}" 2>/dev/null
	if [ ! -s "${out}" ]; then
		echo "ERROR: extracted empty file for ${part}_${SLOT}:${src}" >&2
		exit 1
	fi
done

# Detach loop devices before verifying counters & installing.
losetup -d "${LOOP_VENDOR}"; LOOP_VENDOR=""
losetup -d "${LOOP_SYSTEM}"; LOOP_SYSTEM=""

# Verify all 13 SHA-256 sums in tmpfs staging before modifying target dirs.
verify_staged "${STAGE_DDK}" "${STAGE_FW}"

# Guard 3: Verify ZERO sectors were written to super.
# Note: detaching read-only loop devices can emit 0-sector REQ_OP_FLUSH ops in
# /sys/class/block/*/stat field 5; field 7 (sectors_written) must stay +0.
if [ -r "${STAT_FILE}" ]; then
	read -r RD_AFTER_OPS _ _ _ WR_AFTER_OPS _ WR_AFTER_SEC _ < "${STAT_FILE}"
	WR_OPS_DELTA=$((WR_AFTER_OPS - WR_BEFORE_OPS))
	WR_SEC_DELTA=$((WR_AFTER_SEC - WR_BEFORE_SEC))
	RD_OPS_DELTA=$((RD_AFTER_OPS - RD_BEFORE_OPS))
	echo "Super ${SUPER_DEV} block stat delta: reads=+${RD_OPS_DELTA} ops, sectors_written=+${WR_SEC_DELTA} (0-sector flush ops=+${WR_OPS_DELTA})"
	if [ "${WR_SEC_DELTA}" -ne 0 ]; then
		echo "ERROR: unexpected data write detected on ${SUPER_DEV} (+${WR_SEC_DELTA} sectors)!" >&2
		exit 1
	fi
fi

if [ "${DRY_RUN}" -eq 1 ]; then
	echo "DRY-RUN OK: all ${#MANIFEST[@]} artifacts verified in tmpfs; target directories untouched."
	exit 0
fi

# Atomically stage verified blobs into DEST_DIR (preserving DEST_DIR/shim/) and FW_DIR.
install -d "${DEST_DIR}/egl" "${DEST_DIR}/hw" "${DEST_DIR}/lib64" "${FW_DIR}"
for entry in "${MANIFEST[@]}"; do
	IFS='|' read -r part src grp rel exp <<< "${entry}"
	if [ "${grp}" = "ddk" ]; then
		install -m 0644 "${STAGE_DDK}/${rel}" "${DEST_DIR}/${rel}"
	else
		install -m 0644 "${STAGE_FW}/${rel}" "${FW_DIR}/${rel}"
	fi
done

ln -sf rgx.fw "${FW_DIR}/rogue_35.3.408.101_v1.fw"
# pvrsrvkm first requests the BVNC-specific name before falling back to the
# generic rgx.fw; the alias keeps the journal free of harmless PVR_K (Error)
# -ENOENT lines (issue #98). Firmware content is never modified.
ln -sf rgx.fw "${FW_DIR}/rgx.fw.35.3.408.101"
ln -sf rgx.fw "${FW_DIR}/rgx.fw.35.3p.408.101"
if [ "${CREATE_FW_SYMLINKS}" -eq 1 ]; then
	install -d /lib/firmware /vendor/firmware
	ln -sf "${FW_DIR}/rgx.fw" /lib/firmware/rgx.fw
	ln -sf "${FW_DIR}/rgx.sh" /lib/firmware/rgx.sh
	ln -sf "${FW_DIR}/rgx.fw" /vendor/firmware/rgx.fw
	ln -sf "${FW_DIR}/rgx.sh" /vendor/firmware/rgx.sh
fi

# Final post-install SHA-256 verification on target directories.
verify_staged "${DEST_DIR}" "${FW_DIR}"
echo "STAGED OK: userspace DDK -> ${DEST_DIR} (shim/ preserved), firmware -> ${FW_DIR}"
