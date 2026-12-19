#!/usr/bin/env bash
# SPDX-License-Identifier: BSD-3-Clause
#
# Build the MT6855 IMG BXM-8-256 (Volcanic, BVNC 35.3.408.101) PowerVR KM
# driver (pvrsrvkm_mt6855.ko, DDK 1.15@6133110 / m1.15RTM26133109, Dual
# MIT/GPLv2) out-of-tree against this repository's built arm64 kernel
# (O=out, LLVM=1).
#
# Matches the stock Cubot KingKong 11 META firmware image (rgx.fw 1.15@6133110,
# RGX_FW_HEAP_SHIFT=26) extracted read-only on the device from /dev/sdc63.
# Does not bundle or commit any proprietary firmware binaries.
#
# Requires mt6855-mfg-pwr.ko (in-tree CONFIG_MTK_MT6855_MFG_PWR=m) to be
# loaded first so MT6363 VBUCK5, AOC ISO/LATCH, MFG1/MFG2, MFG_RPC sleep-
# protect clear, MFGPLL, HWAPM, and TF-A gpu_set_rgx_bus_secure are active.
#
# The mt6855_mfg_* symbol table required by modpost is generated
# automatically from the kernel build tree (O=out/Module.symvers, refreshed by
# `make modules`); an explicit KBUILD_EXTRA_SYMBOLS still takes precedence.
# The built module is verified against the kernel release (vermagic) and a
# mismatch fails the build instead of producing a module that cannot load.
#
# Produces in OUT_MOD_DIR (default: <out>/gpu-modules):
#   - pvrsrvkm_mt6855.ko
#   - mfg-pwr.symvers (generated from out/Module.symvers when absent)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
OUT_DIR="${OUT_DIR:-${REPO_ROOT}/out}"
OUT_MOD_DIR="${OUT_MOD_DIR:-${OUT_DIR}/gpu-modules}"
SCRATCH="${SCRATCH:-/tmp/mt6855-gpu-build}"
GPU_SRC_REPO="${GPU_SRC_REPO:-https://github.com/nomnomshark41/android_kernel_lenovo_TB125FU-modules.git}"
GPU_SRC_SUBDIR="${GPU_SRC_SUBDIR:-gpu/gpu_rgx/m1.15RTM26133109}"
GPU_SRC_DIR="${GPU_SRC_DIR:-}"
JOBS="${JOBS:-$(nproc)}"

[ -f "${OUT_DIR}/Module.symvers" ] || {
	echo "ERROR: ${OUT_DIR}/Module.symvers missing; build the kernel first with CONFIG_MODULES=y" >&2
	exit 1
}

# Stale generated headers in the source tree shadow OUT_DIR/include/generated/
# during out-of-tree M= builds (causing missing CONFIG_MODULE_UNLOAD and wrong
# struct module layout, issue #98). Refuse to build unless headers are clean.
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

# Verify OUT_DIR generated autoconf.h agrees with OUT_DIR/.config for all
# vermagic-affecting options and compute the expected full vermagic string.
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
	local label="$2"
	[ -f "${ko}" ] || {
		echo "ERROR: ${label} missing: ${ko} (issue #98)" >&2
		exit 1
	}
	local actual
	actual="$(python3 - "${ko}" <<'PY'
import re
import sys

data = open(sys.argv[1], "rb").read()
m = re.search(rb"vermagic=([^\x00\n]+)", data)
print(m.group(1).decode(errors="replace").strip() if m else "")
PY
)"
	if [ "${actual}" != "${EXPECTED_VERMAGIC}" ]; then
		echo "ERROR: ${label} (${ko}) vermagic '${actual}' != expected '${EXPECTED_VERMAGIC}' (issue #98)" >&2
		exit 1
	fi
	echo "== Verified ${label} vermagic: ${actual} =="
}

# Verify in-tree mt6855-mfg-pwr.ko was built from clean headers with matching
# full vermagic (including mod_unload when CONFIG_MODULE_UNLOAD=y).
verify_ko_vermagic "${OUT_DIR}/drivers/soc/mediatek/mt6855-mfg-pwr.ko" "mt6855-mfg-pwr.ko"

rm -rf "${SCRATCH}"
mkdir -p "${SCRATCH}" "${OUT_MOD_DIR}"

if [ -n "${GPU_SRC_DIR}" ] && [ -d "${GPU_SRC_DIR}/services" ]; then
	echo "== Staging PowerVR m1.15RTM26133109 sources from ${GPU_SRC_DIR} =="
	cp -a "${GPU_SRC_DIR}" "${SCRATCH}/src"
else
	echo "== Sparse-cloning PowerVR m1.15RTM26133109 (Dual MIT/GPLv2) from ${GPU_SRC_REPO} =="
	git clone --depth 1 --filter=blob:none --sparse "${GPU_SRC_REPO}" "${SCRATCH}/repo"
	git -C "${SCRATCH}/repo" sparse-checkout set "${GPU_SRC_SUBDIR}"
	cp -a "${SCRATCH}/repo/${GPU_SRC_SUBDIR}" "${SCRATCH}/src"
fi
chmod -R u+w "${SCRATCH}/src"

BLD="${SCRATCH}/src"
mkdir -p "${BLD}/mtk_stubs/linux"

# Minimal MTK glue stubs (power/clocks are handled by mt6855-mfg-pwr.ko)
cat > "${BLD}/mtk_stubs/ged_dvfs.h" <<'EOF'
#ifndef _GED_DVFS_STUB_H
#define _GED_DVFS_STUB_H
#endif
EOF

cat > "${BLD}/mtk_stubs/ged_gpu_bm.h" <<'EOF'
#ifndef _GED_GPU_BM_STUB_H
#define _GED_GPU_BM_STUB_H
static inline int mtk_bandwidth_resource_init(void) { return 0; }
static inline void mtk_bandwidth_update_info(int pid, int frame_nr, int job_id) {}
#endif
EOF

cat > "${BLD}/mtk_stubs/ged_log.h" <<'EOF'
#ifndef _GED_LOG_STUB_H
#define _GED_LOG_STUB_H
typedef void *GED_LOG_BUF_HANDLE;
enum { GED_LOG_BUF_TYPE_RINGBUFFER = 0 };
enum { GED_LOG_ATTR_TIME = 1 };
static inline GED_LOG_BUF_HANDLE ged_log_buf_alloc(int a, int b, int c, const char *d, const char *e) { return NULL; }
static inline void ged_log_buf_print2(GED_LOG_BUF_HANDLE h, int attr, const char *fmt, ...) {}
#endif
EOF

cat > "${BLD}/mtk_stubs/ged_type.h" <<'EOF'
#ifndef _GED_TYPE_STUB_H
#define _GED_TYPE_STUB_H
typedef int GED_ERROR;
#define GED_OK 0
#ifndef _GED_DVFS_COMMIT_TYPE_DEFINED
#define _GED_DVFS_COMMIT_TYPE_DEFINED
typedef enum { GED_DVFS_DEFAULT_COMMIT = 0 } GED_DVFS_COMMIT_TYPE;
#endif
#endif
EOF

cat > "${BLD}/mtk_stubs/mtk_gpufreq.h" <<'EOF'
#ifndef _MTK_GPUFREQ_STUB_H
#define _MTK_GPUFREQ_STUB_H
#include <linux/soc/mediatek/mt6855-mfg-pwr.h>
enum gpufreq_target { TARGET_DEFAULT = 0, TARGET_GPU = 1 };
enum gpufreq_power_state { POWER_OFF = 0, POWER_ON = 1 };
static inline int gpufreq_power_control(enum gpufreq_power_state power)
{
	return mt6855_mfg_power_control(power == POWER_ON);
}
static inline int gpufreq_commit(enum gpufreq_target target, int oppidx)
{
	return mt6855_mfg_set_opp(oppidx);
}
static inline unsigned int gpufreq_get_cur_freq(enum gpufreq_target target)
{
	return mt6855_mfg_get_cur_freq_khz();
}
static inline int gpufreq_get_cur_oppidx(enum gpufreq_target target)
{
	return mt6855_mfg_get_cur_opp();
}
static inline unsigned int gpufreq_get_cur_volt(enum gpufreq_target target)
{
	return mt6855_mfg_get_cur_volt_10uv();
}
static inline unsigned int gpufreq_get_cur_vsram(enum gpufreq_target target)
{
	return mt6855_mfg_get_cur_vsram_10uv();
}
#endif
EOF

cat > "${BLD}/mtk_stubs/mtk_gpu_utility.h" <<'EOF'
#ifndef _MTK_GPU_UTILITY_STUB_H
#define _MTK_GPU_UTILITY_STUB_H
#include <ged_type.h>
#endif
EOF

cat > "${BLD}/mtk_stubs/stdarg.h" <<'EOF'
#include <linux/stdarg.h>
EOF

cat > "${BLD}/mtk_stubs/stdbool.h" <<'EOF'
#include <linux/types.h>
EOF

cat > "${BLD}/mtk_stubs/linux/pfn_t.h" <<'EOF'
#ifndef _STUB_PFN_T_H
#define _STUB_PFN_T_H
#include <linux/mm.h>
typedef unsigned long pfn_t;
static inline pfn_t phys_to_pfn_t(phys_addr_t addr, u64 flags) { return addr >> PAGE_SHIFT; }
static inline pfn_t pfn_to_pfn_t(unsigned long pfn) { return pfn; }
static inline pfn_t page_to_pfn_t(struct page *page) { return page_to_pfn(page); }
static inline struct page *pfn_t_to_page(pfn_t pfn) { return pfn_to_page(pfn); }
static inline unsigned long pfn_t_to_pfn(pfn_t pfn) { return pfn; }
static inline unsigned long pfn_t_val(pfn_t pfn) { return pfn; }
static inline bool pfn_t_valid(pfn_t pfn) { return pfn_valid(pfn); }
#endif
EOF

echo "== Applying Linux 7.3.8 compatibility patches =="
python3 - "${BLD}" <<'PY'
import re, sys
from pathlib import Path

BLD = Path(sys.argv[1])

# 1. Makefile: absolute RGX_TOP, stubs include, drop Android ION/proc-print, rename target
mk = BLD / 'Makefile'
t = mk.read_text()
t = t.replace('RGX_TOP := $(if $(filter /%,$(src)),,$(srctree)/)$(src)',
              f'RGX_TOP := {BLD}')
t = t.replace('-Wdeclaration-after-statement', '-Wno-declaration-after-statement')
t = t.replace('-Wno-error', '-Wno-error \\\n\t-I$(RGX_TOP)/mtk_stubs')
for drop in ['ion_support.o', 'mtk_pp.o', 'physmem_dmabuf_ion.o', 'pvr_ion_stats.o']:
    t = re.sub(rf'^[^\n]*{re.escape(drop)}[^\n]*\n', '', t, flags=re.M)
t = t.replace('obj-$(CONFIG_MTK_GPU_SUPPORT)', 'obj-m')
t = t.replace('pvrsrvkm-$(CONFIG_ARM64)', 'pvrsrvkm_mt6855-y')
t = t.replace('pvrsrvkm-y', 'pvrsrvkm_mt6855-y')
t = t.replace('pvrsrvkm_$(MTK_PLATFORM)-y := pvrsrvkm.o',
              'pvrsrvkm_$(MTK_PLATFORM)-y := $(pvrsrvkm_mt6855-y)')
mk.write_text(t)

# 2. config_kernel_user_mt6855.h: disable Android ION & MTK_DEBUG_PROC_PRINT
cfg = BLD / 'include/config_kernel_user_mt6855.h'
ct = cfg.read_text()
for d in ['ANDROID', 'SUPPORT_ION', 'PVRSRV_ENABLE_PVR_ION_STATS', 'PVR_ANDROID_HAS_DMA_HEAP_FIND',
          'PVR_ANDROID_ION_HEADER', 'PVR_ANDROID_ION_PRIV_HEADER', 'PVR_ANDROID_SYNC_HEADER',
          'MTK_DEBUG_PROC_PRINT', 'ENABLE_COMMON_DVFS']:
    ct = re.sub(rf'^#define {d}\b.*$', f'/* #undef {d} */', ct, flags=re.M)
cfg.write_text(ct)

# 3. Tree-wide Linux 6.x/7.x API updates
for p in BLD.rglob('*.[ch]'):
    s = p.read_text(errors='ignore')
    orig = s
    s = s.replace('strlcpy', 'strscpy')
    s = s.replace('PDE_DATA(', 'pde_data(')
    s = s.replace('DRM_UNLOCKED | ', '').replace(' | DRM_UNLOCKED', '').replace('DRM_UNLOCKED', '0')
    s = s.replace('linux/dma-buf-map.h', 'linux/iosys-map.h')
    s = s.replace('struct dma_buf_map', 'struct iosys_map')
    s = s.replace('DMA_BUF_MAP_INIT_VADDR', 'IOSYS_MAP_INIT_VADDR')
    if s != orig:
        p.write_text(s)

# 4. pvr_drm.c: drop removed .date, add FOP_UNSIGNED_OFFSET, render+GEM PRIME import
p = BLD / 'services/server/env/linux/pvr_drm.c'
s = p.read_text()
s = re.sub(r'^\s*\.date\s*=.*,\n', '', s, flags=re.M)
s = s.replace('#include <drm/drm_crtc.h>',
'''#include <drm/drm_crtc.h>
#include <drm/drm_gem.h>
#include <drm/drm_prime.h>
#include <linux/dma-buf.h>''')
s = s.replace('.read\t\t\t= drm_read,',
              '.read\t\t\t= drm_read,\n\t.fop_flags\t\t= FOP_UNSIGNED_OFFSET,')
prime_gem_code = '''
struct pvr_prime_gem_obj {
\tstruct drm_gem_object base;
\tstruct sg_table *sgt;
};

static void pvr_prime_gem_free(struct drm_gem_object *obj)
{
\tstruct pvr_prime_gem_obj *pobj =
\t\tcontainer_of(obj, struct pvr_prime_gem_obj, base);

\tdrm_prime_gem_destroy(obj, pobj->sgt);
\tdrm_gem_object_release(obj);
\tkfree(pobj);
}

static const struct drm_gem_object_funcs pvr_prime_gem_funcs = {
\t.free = pvr_prime_gem_free,
};

static struct drm_gem_object *
pvr_gem_prime_import_sg_table(struct drm_device *dev,
\t\t\t      struct dma_buf_attachment *attach,
\t\t\t      struct sg_table *sgt)
{
\tstruct pvr_prime_gem_obj *pobj;

\tpobj = kzalloc(sizeof(*pobj), GFP_KERNEL);
\tif (!pobj)
\t\treturn ERR_PTR(-ENOMEM);

\tpobj->base.funcs = &pvr_prime_gem_funcs;
\tpobj->sgt = sgt;
\tdrm_gem_private_object_init(dev, &pobj->base, attach->dmabuf->size);

\treturn &pobj->base;
}

const struct drm_driver pvr_drm_generic_driver = {'''
s = s.replace('const struct drm_driver pvr_drm_generic_driver = {', prime_gem_code, 1)
s = s.replace('.driver_features\t= DRIVER_MODESET | DRIVER_RENDER,',
              '.driver_features\t= DRIVER_RENDER | DRIVER_GEM,\n\t.gem_prime_import_sg_table = pvr_gem_prime_import_sg_table,')
p.write_text(s)

# 5. pvr_platform_drv.c: void platform_driver.remove + DMA_BUF ns + MODULE_DESCRIPTION
p = BLD / 'services/server/env/linux/pvr_platform_drv.c'
s = p.read_text()
s = s.replace('static int pvr_remove(struct platform_device *pdev)',
              'static void pvr_remove(struct platform_device *pdev)')
idx = s.find('static void pvr_remove(struct platform_device *pdev)')
end = s.find('\n}', idx)
s = s[:idx] + s[idx:end+2].replace('\treturn 0;\n}', '}') + s[end+2:]
s += '\nMODULE_IMPORT_NS("DMA_BUF");\nMODULE_DESCRIPTION("Imagination PowerVR RGX 1.15@6133110 KM driver for MT6855");\n'
p.write_text(s)

# 6. dma_fence 6.x/7.x compat
for rel in ['services/server/env/linux/pvr_fence.c',
            'services/server/env/linux/pvr_sw_fence.c',
            'services/server/env/linux/pvr_sync_file.c',
            'services/server/env/linux/pvr_counting_timeline.c']:
    p = BLD / rel
    if p.exists():
        s = p.read_text()
        s = s.replace('dma_fence_enable_sw_signaling', 'dma_fence_enable_signaling')
        s = re.sub(r'^\s*\.(fence_value_str|timeline_value_str)\s*=.*,\n', '', s, flags=re.M)
        s = re.sub(r'obj->fence->ops->fence_value_str\([^;]*\);', 'strscpy(value, "?", sizeof(value));', s, flags=re.S)
        s = re.sub(r'fence_ops->timeline_value_str\([^;]*\);', 'strscpy(time, "?", sizeof(time));', s, flags=re.S)
        s = re.sub(r'pvr_fence->base\.ops->fence_value_str\([^;]*\);', 'strscpy(value, "?", sizeof(value));', s, flags=re.S)
        s = re.sub(r'if\s*\(\s*fence->ops->(?:timeline|fence)_value_str\s*\)\s*\{[^}]*\}', 'if (0) {}', s, flags=re.S)
        p.write_text(s)

# 7. vm_flags_set/clear & Linux 6.15+ timer APIs
for rel in ['services/server/env/linux/pmr_os.c', 'services/server/env/linux/osfunc.c']:
    p = BLD / rel
    s = p.read_text()
    s = re.sub(r'(\w+)->vm_flags\s*\|=\s*([^;]+);', r'vm_flags_set(\1, \2);', s)
    s = re.sub(r'(\w+)->vm_flags\s*&=\s*~([^;]+);', r'vm_flags_clear(\1, \2);', s)
    s = s.replace('from_timer(', 'timer_container_of(')
    s = s.replace('del_timer_sync(', 'timer_delete_sync(')
    p.write_text(s)

# 8. Linux 6.7+ dynamic shrinker API
p = BLD / 'services/server/env/linux/physmem_osmem_linux.c'
s = p.read_text()
s = s.replace('static struct shrinker g_sShrinker;', 'static struct shrinker *g_psShrinker;')
s = s.replace('static struct shrinker g_sShrinker =', 'static struct shrinker __maybe_unused g_sShrinker =')
s = s.replace('PVR_ASSERT(psShrinker == &g_sShrinker);', 'PVR_ASSERT(psShrinker == g_psShrinker);')
s = s.replace('unregister_shrinker(&g_sShrinker);',
              'if (g_psShrinker) { shrinker_free(g_psShrinker); g_psShrinker = NULL; }')
s = re.sub(r'\bregister_shrinker\s*\(\s*&g_sShrinker[^)]*\)\s*;',
           '''{
\t\tg_psShrinker = shrinker_alloc(0, "pvr-pagepool");
\t\tif (g_psShrinker) {
\t\t\tg_psShrinker->count_objects = _CountObjectsInPagePool;
\t\t\tg_psShrinker->scan_objects = _ScanObjectsInPagePool;
\t\t\tshrinker_register(g_psShrinker);
\t\t}
\t}''', s)
p.write_text(s)

# 9. pvr_debug.c (<linux/pid.h> for task_tgid_nr) & pvrsrv.c (g_bForce_klog stub)
p = BLD / 'services/server/env/linux/pvr_debug.c'
p.write_text('#include <linux/pid.h>\n#include <linux/sched.h>\n' + p.read_text())

p = BLD / 'services/server/common/pvrsrv.c'
p.write_text('static int __maybe_unused g_bForce_klog;\n' + p.read_text())

# 10. sysconfig.c: Linux 5.18+ platform_get_irq(), dynamic clock freq & runtime APM toggle
p = BLD / 'services/system/volcanic/rgx_mtk/sysconfig.c'
s = p.read_text()
s = s.replace('#include "mtk_mfgsys.h"',
'''#include <linux/module.h>
#include <linux/soc/mediatek/mt6855-mfg-pwr.h>
#include "mtk_mfgsys.h"

static bool enable_apm = true;
module_param(enable_apm, bool, 0444);
MODULE_PARM_DESC(enable_apm, "Enable PowerVR Active Power Management (power-gate MFG when idle, default true)");

static unsigned int apm_latency_ms = 100;
module_param(apm_latency_ms, uint, 0444);
MODULE_PARM_DESC(apm_latency_ms, "Active PM idle latency in milliseconds (default 100)");

static IMG_UINT32 MTKClockFreqGet(IMG_HANDLE hSysData)
{
\tunsigned int khz = mt6855_mfg_get_cur_freq_khz();
\tPVR_UNREFERENCED_PARAMETER(hSysData);
\treturn khz ? khz * 1000U : RGX_HW_CORE_CLOCK_SPEED;
}''')
s = s.replace('\tgsRGXTimingInfo.ui32CoreClockSpeed = RGX_HW_CORE_CLOCK_SPEED;',
              '\tgsRGXTimingInfo.ui32CoreClockSpeed = MTKClockFreqGet(NULL);')
old_apm = '''#if defined(MTK_PM_POLICY_AO)
\tgsRGXTimingInfo.bEnableActivePM = false;
#else
\tgsRGXTimingInfo.bEnableActivePM = true;
\tgsRGXTimingInfo.ui32ActivePMLatencyms = SYS_RGX_ACTIVE_POWER_LATENCY_MS,
#endif /* MTK_PM_POLICY_AO */'''
new_apm = '''\tgsRGXTimingInfo.bEnableActivePM = enable_apm;
\tgsRGXTimingInfo.ui32ActivePMLatencyms = enable_apm ? apm_latency_ms : 0;'''
assert old_apm in s, "old_apm block not found in sysconfig.c"
s = s.replace(old_apm, new_apm)
s = s.replace('\tgsDevices[0].pfnClockFreqGet = NULL;',
              '\tgsDevices[0].pfnClockFreqGet = MTKClockFreqGet;')
old_irq = '''\t/* setup IRQ from dts */
\tirq_res = platform_get_resource(gpsPVRCfgDev, IORESOURCE_IRQ, 0);
\tif (irq_res) {
\t\tgsDevices[0].ui32IRQ = irq_res->start;
\t\tPVR_LOG(("irq_res = 0x%llx", irq_res->start));
\t} else {
\t\tMTK_LOGE("irq_res = NULL");
\t\treturn PVRSRV_ERROR_INIT_FAILURE;
\t}'''
new_irq = '''\t/* setup IRQ from dts (Linux 5.18+: platform_get_irq) */
\t{
\t\tint irq = platform_get_irq(gpsPVRCfgDev, 0);
\t\tif (irq >= 0) {
\t\t\tgsDevices[0].ui32IRQ = (IMG_UINT32)irq;
\t\t\tPVR_LOG(("irq = %d", irq));
\t\t} else {
\t\t\tMTK_LOGE("platform_get_irq failed: %d", irq);
\t\t\treturn PVRSRV_ERROR_INIT_FAILURE;
\t\t}
\t}'''
assert old_irq in s, "old_irq block not found in sysconfig.c"
p.write_text(s.replace(old_irq, new_irq))

# 11. pvr_bridge_k.c: only clear VM_MAYWRITE on read-only VMAs!
# Linux 6.12+/7.x sanitize_fault_flags() returns VM_FAULT_SIGSEGV on write
# faults when VM_WRITE is set but VM_MAYWRITE was cleared (ARM64 PAGE_SHARED
# starts with PTE_RDONLY|PTE_WRITE for dirty tracking).
p = BLD / 'services/server/env/linux/pvr_bridge_k.c'
s = p.read_text()
old_maywrite = '\tpvr_vm_flags_clear(ps_vma, VM_MAYWRITE);'
new_maywrite = '\tif (!(ps_vma->vm_flags & VM_WRITE))\n\t\tvm_flags_clear(ps_vma, VM_MAYWRITE);'
assert old_maywrite in s, "pvr_vm_flags_clear(ps_vma, VM_MAYWRITE) not found in pvr_bridge_k.c"
p.write_text(s.replace(old_maywrite, new_maywrite, 1))

# 12. mtk_mfgsys.c: wire DVFS commit, ondemand governor workqueue, and power-state sync
p = BLD / 'services/system/volcanic/rgx_mtk/mt6855/mtk_mfgsys.c'
s = p.read_text()
s = s.replace('#include <linux/dma-mapping.h>',
'''#include <linux/dma-mapping.h>
#include <linux/workqueue.h>''')
s = s.replace('static GED_LOG_BUF_HANDLE ghMTKGEDLog;',
'''unsigned int (*mtk_get_gpu_memory_usage_fp)(void);
bool (*mtk_dump_gpu_memory_usage_fp)(void);
void (*ged_dvfs_cal_gpu_utilization_ex_fp)(unsigned int *, unsigned int *, unsigned int *, void *);
void (*ged_dvfs_gpu_freq_commit_fp)(unsigned long, GED_DVFS_COMMIT_TYPE, int *);
void (*mtk_notify_gpu_freq_change_fp)(u32, u32);
static GED_LOG_BUF_HANDLE ghMTKGEDLog;
static struct delayed_work g_dvfs_work;
static bool g_dvfs_active;
static unsigned int dvfs_poll_ms = 50;
module_param(dvfs_poll_ms, uint, 0644);
MODULE_PARM_DESC(dvfs_poll_ms, "Ondemand GPU DVFS polling interval in ms (default 50)");''')

# Ensure MTKDVFSCommit writes back the new frequency to RGX BEFORE PostClockSpeedChange!
old_commit_ok = '''\t\telse {
\t\t\t/* update GED log buffer */'''
new_commit_ok = '''\t\telse {
\t\t\tMTKWriteBackFreqToRGX(psDevNode, gpufreq_get_cur_freq(TARGET_DEFAULT));
\t\t\t/* update GED log buffer */'''
assert old_commit_ok in s, "old_commit_ok not found in mtk_mfgsys.c"
s = s.replace(old_commit_ok, new_commit_ok, 1)

# Add DVFS callback + ondemand governor right after MTKGPUFreqChangeNotify
dvfs_gov_code = '''
static int mt6855_pvr_dvfs_commit(int oppidx)
{
\tint committed = 0;

\tMTKDVFSCommit((unsigned long)oppidx, GED_DVFS_DEFAULT_COMMIT, &committed);
\treturn committed ? 0 : -EAGAIN;
}

static void mt6855_dvfs_poll_fn(struct work_struct *work)
{
\tunsigned int util = 0, block = 0, idle = 0;
\tint cur_opp, max_opp, next_opp;

\tif (!READ_ONCE(g_dvfs_active))
\t\treturn;

\tif (mt6855_mfg_get_governor() == MT6855_GPU_GOV_ONDEMAND &&
\t    mt6855_mfg_is_powered()) {
\t\tMTKCalGPULoading(&util, &block, &idle, NULL);
\t\tcur_opp = mt6855_mfg_get_cur_opp();
\t\tmax_opp = mt6855_mfg_get_opp_count() - 1;
\t\tnext_opp = cur_opp;

\t\tif (util >= 85)
\t\t\tnext_opp = max(0, cur_opp - 8);
\t\telse if (util >= 65)
\t\t\tnext_opp = max(0, cur_opp - 4);
\t\telse if (util >= 45)
\t\t\tnext_opp = max(0, cur_opp - 2);
\t\telse if (util <= 20)
\t\t\tnext_opp = min(max_opp, cur_opp + 2);

\t\tnext_opp = max(next_opp, mt6855_mfg_get_thermal_min_opp());

\t\tif (next_opp != cur_opp)
\t\t\tmt6855_pvr_dvfs_commit(next_opp);
\t}

\tif (READ_ONCE(g_dvfs_active))
\t\tqueue_delayed_work(system_freezable_wq, &g_dvfs_work, msecs_to_jiffies(dvfs_poll_ms));
}
'''
s = s.replace('PVRSRV_ERROR MTKSysPrePowerState(', dvfs_gov_code + '\nPVRSRV_ERROR MTKSysPrePowerState(', 1)

# Pause DVFS work before powering off; resume after powering on
s = s.replace('\t\teResult = gpufreq_power_control(POWER_OFF);',
'''\t\tWRITE_ONCE(g_dvfs_active, false);
\t\tcancel_delayed_work(&g_dvfs_work);
\t\teResult = gpufreq_power_control(POWER_OFF);''', 1)
s = s.replace('\t\t\tged_log_buf_print2(ghMTKGEDLog, GED_LOG_ATTR_TIME, "POWER_ON");',
'''\t\t\tged_log_buf_print2(ghMTKGEDLog, GED_LOG_ATTR_TIME, "POWER_ON");
\t\t\tWRITE_ONCE(g_dvfs_active, true);
\t\t\tqueue_delayed_work(system_freezable_wq, &g_dvfs_work, msecs_to_jiffies(dvfs_poll_ms));''', 1)

# Register DVFS callback and init workqueue in MTKRGXDeviceInit / clean up in DeInit
s = s.replace('\t/* init gpu bandwidth monitor */\n\tmtk_bandwidth_resource_init();\n\n\treturn PVRSRV_OK;',
'''\t/* init gpu bandwidth monitor */
\tmtk_bandwidth_resource_init();

\tINIT_DELAYED_WORK(&g_dvfs_work, mt6855_dvfs_poll_fn);
\tmt6855_mfg_register_dvfs_cb(mt6855_pvr_dvfs_commit);
\tWRITE_ONCE(g_dvfs_active, true);
\tqueue_delayed_work(system_freezable_wq, &g_dvfs_work, msecs_to_jiffies(dvfs_poll_ms));

\treturn PVRSRV_OK;''', 1)
s = s.replace('PVRSRV_ERROR MTKRGXDeviceDeInit(PVRSRV_DEVICE_CONFIG *psDevConfig)\n{\n\treturn PVRSRV_OK;\n}',
'''PVRSRV_ERROR MTKRGXDeviceDeInit(PVRSRV_DEVICE_CONFIG *psDevConfig)
{
\tWRITE_ONCE(g_dvfs_active, false);
\tcancel_delayed_work_sync(&g_dvfs_work);
\tmt6855_mfg_register_dvfs_cb(NULL);
\treturn PVRSRV_OK;
}''', 1)
p.write_text(s)
PY

echo "== Building pvrsrvkm_mt6855.ko against ${OUT_DIR} =="

# The PowerVR KM driver links against the mt6855_mfg_* exports of the in-tree
# mt6855-mfg-pwr module. modpost resolves them either from the kernel build's
# own out/Module.symvers (read automatically via -i) or from an extra symbol
# table passed through KBUILD_EXTRA_SYMBOLS. The table is derived from the
# EXPORT_SYMBOL* lines of the in-tree source, so a kernel build whose
# Module.symvers was clobbered by an external M= build still links instead of
# failing at modpost with "mt6855_mfg_* undefined" (issue #98).
MFG_SRC="${REPO_ROOT}/drivers/soc/mediatek/mt6855-mfg-pwr.c"
MFG_SYMVERS="${OUT_MOD_DIR}/mfg-pwr.symvers"
MFG_EXPORTS="$(grep -oE 'EXPORT_SYMBOL(_GPL)?\([A-Za-z0-9_]+' "${MFG_SRC}" \
	| sed -E 's/^EXPORT_SYMBOL(_GPL)?\(/\1 /')"
[ -n "${MFG_EXPORTS}" ] || {
	echo "ERROR: no EXPORT_SYMBOL* lines found in ${MFG_SRC}" >&2
	exit 1
}
MFG_MISSING=""
while read -r gpl sym; do
	grep -qE "^[0-9a-fx]+[[:space:]]+${sym}[[:space:]]" "${OUT_DIR}/Module.symvers" \
		|| MFG_MISSING="${MFG_MISSING} ${sym}"
done <<< "${MFG_EXPORTS}"

if [ -n "${KBUILD_EXTRA_SYMBOLS:-}" ]; then
	EXTRA_SYMVERS=(KBUILD_EXTRA_SYMBOLS="${KBUILD_EXTRA_SYMBOLS}")
	elif [ -z "${MFG_MISSING}" ]; then
		echo "== out/Module.symvers provides all mt6855_mfg_* exports =="
		EXTRA_SYMVERS=()
	else
		echo "== out/Module.symvers missing:${MFG_MISSING} =="
		echo "== generating ${MFG_SYMVERS} from ${MFG_SRC} (CRC 0, CONFIG_MODVERSIONS=n) =="
		: > "${MFG_SYMVERS}"
		while read -r gpl sym; do
			printf '0x00000000\t%s\tmt6855-mfg-pwr\tEXPORT_SYMBOL%s\t\n' \
				"${sym}" "${gpl}" >> "${MFG_SYMVERS}"
		done <<< "${MFG_EXPORTS}"
		EXTRA_SYMVERS=(KBUILD_EXTRA_SYMBOLS="${MFG_SYMVERS}")
	fi
make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 \
	M="${BLD}" MTK_PLATFORM=mt6855 "${EXTRA_SYMVERS[@]}" modules

cp -f "${BLD}/pvrsrvkm_mt6855.ko" "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko"
llvm-strip --strip-debug "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko" 2>/dev/null || true

# Both mt6855-mfg-pwr.ko and pvrsrvkm_mt6855.ko must match the full expected
# vermagic string (including mod_unload when CONFIG_MODULE_UNLOAD=y); a partial
# kernel-release check misses stale autoconf.h builds (issue #98).
verify_ko_vermagic "${OUT_DIR}/drivers/soc/mediatek/mt6855-mfg-pwr.ko" "mt6855-mfg-pwr.ko"
verify_ko_vermagic "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko" "pvrsrvkm_mt6855.ko"
echo "== Built MT6855 GPU module in ${OUT_MOD_DIR} (vermagic ${EXPECTED_VERMAGIC}) =="
ls -lh "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko"
