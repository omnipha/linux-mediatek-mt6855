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
# Produces in OUT_MOD_DIR (default: <out>/gpu-modules):
#   - pvrsrvkm_mt6855.ko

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
enum gpufreq_target { TARGET_DEFAULT = 0, TARGET_GPU = 1 };
enum gpufreq_power_state { POWER_OFF = 0, POWER_ON = 1 };
static inline int gpufreq_power_control(enum gpufreq_power_state power) { return 0; }
static inline int gpufreq_commit(enum gpufreq_target target, int oppidx) { return 0; }
static inline unsigned int gpufreq_get_cur_freq(enum gpufreq_target target) { return 480000; }
static inline int gpufreq_get_cur_oppidx(enum gpufreq_target target) { return 0; }
static inline unsigned int gpufreq_get_cur_volt(enum gpufreq_target target) { return 65000; }
static inline unsigned int gpufreq_get_cur_vsram(enum gpufreq_target target) { return 75000; }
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

# 2. config_kernel_user_mt6855.h: disable Android ION & MTK_DEBUG_PROC_PRINT, always-on PM policy
cfg = BLD / 'include/config_kernel_user_mt6855.h'
ct = cfg.read_text()
for d in ['ANDROID', 'SUPPORT_ION', 'PVRSRV_ENABLE_PVR_ION_STATS', 'PVR_ANDROID_HAS_DMA_HEAP_FIND',
          'PVR_ANDROID_ION_HEADER', 'PVR_ANDROID_ION_PRIV_HEADER', 'PVR_ANDROID_SYNC_HEADER',
          'MTK_DEBUG_PROC_PRINT', 'ENABLE_COMMON_DVFS']:
    ct = re.sub(rf'^#define {d}\b.*$', f'/* #undef {d} */', ct, flags=re.M)
ct += '\n#define MTK_PM_POLICY_AO 1\n'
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

# 10. sysconfig.c: Linux 5.18+ platform_get_irq() instead of IORESOURCE_IRQ
p = BLD / 'services/system/volcanic/rgx_mtk/sysconfig.c'
s = p.read_text()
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

# 12. mtk_mfgsys.c: define stubbed MTK extern function pointers
p = BLD / 'services/system/volcanic/rgx_mtk/mt6855/mtk_mfgsys.c'
s = p.read_text()
s = s.replace('static GED_LOG_BUF_HANDLE ghMTKGEDLog;',
'''unsigned int (*mtk_get_gpu_memory_usage_fp)(void);
bool (*mtk_dump_gpu_memory_usage_fp)(void);
void (*ged_dvfs_cal_gpu_utilization_ex_fp)(unsigned int *, unsigned int *, unsigned int *, void *);
void (*ged_dvfs_gpu_freq_commit_fp)(unsigned long, GED_DVFS_COMMIT_TYPE, int *);
void (*mtk_notify_gpu_freq_change_fp)(u32, u32);
static GED_LOG_BUF_HANDLE ghMTKGEDLog;''')
p.write_text(s)
PY

echo "== Building pvrsrvkm_mt6855.ko against ${OUT_DIR} =="
make -j"${JOBS}" -C "${OUT_DIR}" ARCH=arm64 LLVM=1 \
	M="${BLD}" MTK_PLATFORM=mt6855 modules

cp -f "${BLD}/pvrsrvkm_mt6855.ko" "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko"
llvm-strip --strip-debug "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko" 2>/dev/null || true

echo "== Built MT6855 GPU module in ${OUT_MOD_DIR} =="
ls -lh "${OUT_MOD_DIR}/pvrsrvkm_mt6855.ko"
