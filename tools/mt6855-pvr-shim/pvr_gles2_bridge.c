#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "gen_gles2_tramp.h"

static void gles2_stub_missing(void) {
    fprintf(stderr, "[pvr-gles2-bridge] called unresolved GLES2 function\n");
}

__attribute__((constructor))
static void pvr_gles2_bridge_init(void) {
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    char p_egl[512], p_gles[512];
    snprintf(p_egl, sizeof(p_egl), "%s/egl/libEGL_mtk.so", root);
    snprintf(p_gles, sizeof(p_gles), "%s/egl/libGLESv2_mtk.so", root);

    /* Ensure libEGL_mtk.so is loaded first so PVR TLS/driver init is ready */
    dlopen(p_egl, RTLD_NOW | RTLD_DEEPBIND);
    void *h = dlopen(p_gles, RTLD_NOW | RTLD_DEEPBIND);
    if (!h) {
        fprintf(stderr, "[pvr-gles2-bridge] dlopen(%s) failed: %s\n", p_gles, dlerror());
        for (int i = 0; i < PVR_GLES2_TRAMP_COUNT; i++)
            pvr_gles2_fn_table[i] = (void *)gles2_stub_missing;
        return;
    }
    for (int i = 0; i < PVR_GLES2_TRAMP_COUNT; i++) {
        void *sym = dlsym(h, pvr_gles2_tramp_desc[i].name);
        pvr_gles2_fn_table[i] = sym ? sym : (void *)gles2_stub_missing;
    }
}
