#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
OUT="${1:-$DIR/out}"
CC="${CC:-aarch64-linux-gnu-gcc}"

mkdir -p "$OUT"
python3 "$DIR/gen_trampolines.py"

CFLAGS="-O2 -fPIC -Wall -Wextra -Wno-unused-parameter"

# 0. Core MTK/Android runtime glue shared library (built first so libdl.so can link it)
$CC $CFLAGS -shared \
    -Wl,-soname,libandroid_pvr_shim.so \
    "$DIR/shim_android.c" \
    -o "$OUT/libandroid_pvr_shim.so" -ldl

# 1. Bionic-compat libc.so (LIBC, LIBC_N, LIBC_O, LIBC_P, LIBC_R)
$CC $CFLAGS -shared \
    -Wl,-soname,libc.so \
    -Wl,--version-script="$DIR/gen_libc.map" \
    "$DIR/shim_libc.c" "$DIR/gen_libc_tramp.S" "$DIR/setjmp_aarch64.S" \
    -o "$OUT/libc.so" -ldl

# 2. Bionic-compat libm.so (LIBC)
$CC $CFLAGS -shared \
    -Wl,-soname,libm.so \
    -Wl,--version-script="$DIR/gen_libm.map" \
    "$DIR/shim_libm.c" "$DIR/gen_libm_tramp.S" \
    -o "$OUT/libm.so" -ldl

# 3. Bionic-compat libdl.so (LIBC)
cat > "$DIR/gen_libdl.map" << 'EOF'
LIBC {
  global:
    dlopen; dlsym; dlclose; dlerror; dl_iterate_phdr;
  local:
    *;
};
EOF
$CC $CFLAGS -shared \
    -Wl,-soname,libdl.so \
    -Wl,--version-script="$DIR/gen_libdl.map" \
    "$DIR/shim_libdl.c" \
    -L"$OUT" -landroid_pvr_shim -Wl,-rpath,'$ORIGIN' \
    -o "$OUT/libdl.so"

# 4. Bionic-compat libz.so (unversioned)
$CC $CFLAGS -shared \
    -Wl,-soname,libz.so \
    "$DIR/shim_libz.c" "$DIR/gen_libz_tramp.S" \
    -o "$OUT/libz.so" -ldl

# 5. liblog.so (LIBLOG)
cat > "$DIR/gen_liblog.c" << 'EOF'
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
int __android_log_print(int prio, const char *tag, const char *fmt, ...) {
    if (!getenv("PVR_SHIM_LOG") && prio < 6)
        return 0;
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "[alog/%d %s] ", prio, tag ? tag : "");
    vfprintf(stderr, fmt, ap);
    fprintf(stderr, "\n");
    va_end(ap);
    return 0;
}
EOF
cat > "$DIR/gen_liblog.map" << 'EOF'
LIBLOG {
  global:
    __android_log_print;
  local:
    *;
};
EOF
$CC $CFLAGS -shared \
    -Wl,-soname,liblog.so \
    -Wl,--version-script="$DIR/gen_liblog.map" \
    "$DIR/gen_liblog.c" \
    -o "$OUT/liblog.so"

# 6. libnativewindow.so (LIBNATIVEWINDOW)
cat > "$DIR/gen_libnativewindow.c" << 'EOF'
#include <errno.h>
#include <stddef.h>
void AHardwareBuffer_acquire(void *b) { (void)b; }
void AHardwareBuffer_release(void *b) { (void)b; }
int AHardwareBuffer_allocate(const void *d, void **out) { (void)d; (void)out; return -ENOSYS; }
int AHardwareBuffer_createFromHandle(const void *d, const void *h, int m, void **out) {
    (void)d; (void)h; (void)m; (void)out; return -ENOSYS;
}
void AHardwareBuffer_describe(const void *b, void *d) { (void)b; (void)d; }
const void *AHardwareBuffer_getNativeHandle(const void *b) { (void)b; return NULL; }
EOF
cat > "$DIR/gen_libnativewindow.map" << 'EOF'
LIBNATIVEWINDOW {
  global:
    AHardwareBuffer_acquire;
    AHardwareBuffer_release;
    AHardwareBuffer_allocate;
    AHardwareBuffer_createFromHandle;
    AHardwareBuffer_describe;
    AHardwareBuffer_getNativeHandle;
  local:
    *;
};
EOF
$CC $CFLAGS -shared \
    -Wl,-soname,libnativewindow.so \
    -Wl,--version-script="$DIR/gen_libnativewindow.map" \
    "$DIR/gen_libnativewindow.c" \
    -o "$OUT/libnativewindow.so"

# 7. Thin SONAME proxies for MTK/Android libs
cat > "$DIR/gen_empty.c" << 'EOF'
int __pvr_shim_proxy_dummy(void) { return 0; }
EOF

for soname in \
    libsync.so libdmabufheap.so libPVRMtkutils.so libged.so \
    libgralloc_extra.so libgpu_aux.so libgpud.so libhardware.so \
    libcutils.so libion.so libion_mtk.so libdrm.so; do
    $CC $CFLAGS -shared \
        -Wl,-soname,"$soname" \
        -Wl,--no-as-needed \
        -L"$OUT" -landroid_pvr_shim \
        -Wl,-rpath,'$ORIGIN' \
        "$DIR/gen_empty.c" \
        -o "$OUT/$soname"
done

# 8. Build Vulkan ICD bridge (for Debian vulkaninfo / vkcube / libvulkan1)
$CC $CFLAGS -shared \
    -Wl,-soname,libvulkan_pvr_ddk115.so \
    "$DIR/pvr_vk_icd.c" \
    -o "$OUT/libvulkan_pvr_ddk115.so" -ldl -lpthread

cat > "$OUT/pvr_ddk115_icd.json" << EOF
{
    "file_format_version": "1.0.0",
    "ICD": {
        "library_path": "$OUT/libvulkan_pvr_ddk115.so",
        "api_version": "1.1.170"
    }
}
EOF

# 9. Build glibc-side libEGL.so.1 (with Wayland WSI) & libGLESv2.so.2 bridges
mkdir -p "$OUT/glibc-gl"
$CC $CFLAGS -shared \
    -Wl,-soname,libEGL.so.1 \
    "$DIR/pvr_egl_bridge.c" \
    -o "$OUT/glibc-gl/libEGL.so.1" -ldl -lpthread
ln -sf libEGL.so.1 "$OUT/glibc-gl/libEGL.so"

$CC $CFLAGS -shared \
    -Wl,-soname,libGLESv2.so.2 \
    "$DIR/pvr_gles2_bridge.c" "$DIR/gen_gles2_tramp.S" \
    -o "$OUT/glibc-gl/libGLESv2.so.2" -ldl
ln -sf libGLESv2.so.2 "$OUT/glibc-gl/libGLESv2.so"

# 9b. Build Mesa GBM backend (pvr_gbm.so, ABI v1) for /dev/dri/renderD128
# backed by /dev/dma_heap/system (issue #93; zero vendor blob dependency).
mkdir -p "$OUT/gbm"
$CC $CFLAGS -Werror -shared \
    -Wl,-soname,pvr_gbm.so \
    "$DIR/pvr_gbm.c" \
    -o "$OUT/gbm/pvr_gbm.so"

# 10. Helper launcher for Wayland EGL/GLES2 & Vulkan apps on PowerVR DDK 1.15
cat > "$OUT/pvr-wayland-run" << 'EOF'
#!/usr/bin/env bash
set -euo pipefail
ROOT="${PVR_DDK_ROOT:-/opt/pvr-ddk-1.15}"
SHIM="$ROOT/shim"
export PVR_DDK_ROOT="$ROOT"
export LD_LIBRARY_PATH="$SHIM/glibc-gl:$SHIM:$ROOT/lib64${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export VK_ICD_FILENAMES="$SHIM/pvr_ddk115_icd.json"
exec "$@"
EOF
chmod +x "$OUT/pvr-wayland-run"

# 11. Build test harness (EGL/GLES2 triangle + Vulkan physical device probe)
$CC -O2 -Wall -Wextra "$DIR/pvr_3d_test.c" -o "$OUT/pvr_3d_test" -ldl -lm

echo "Built MT6855 PowerVR bionic shim in $OUT:"
ls -lh "$OUT"
