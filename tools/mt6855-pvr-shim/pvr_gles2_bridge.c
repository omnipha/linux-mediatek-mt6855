#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen_gles2_tramp.h"

#define GL_EXTENSIONS 0x1F03

static const unsigned char *(*g_real_glGetString)(unsigned int name) = NULL;
static char *g_ext_buf = NULL;

static const unsigned char *pvr_wrap_glGetString(unsigned int name) {
    if (!g_real_glGetString) return NULL;
    const unsigned char *base = g_real_glGetString(name);
    if (name == GL_EXTENSIONS && base) {
        /*
         * PowerVR DDK 1.15 exposes OpenGL ES 3.2 even on ES 2.0 contexts and
         * natively supports GL_UNPACK_ROW_LENGTH / SKIP_ROWS / SKIP_PIXELS
         * (core in ES 3.0+), without listing the legacy ES 2.0 extension name
         * GL_EXT_unpack_subimage that wlroots's GLES2 renderer checks.
         */
        if (!strstr((const char *)base, "GL_EXT_unpack_subimage")) {
            if (!g_ext_buf) {
                size_t len = strlen((const char *)base);
                const char *extra = " GL_EXT_unpack_subimage";
                char *buf = malloc(len + strlen(extra) + 1);
                if (buf) {
                    memcpy(buf, base, len);
                    memcpy(buf + len, extra, strlen(extra) + 1);
                    g_ext_buf = buf;
                }
            }
            if (g_ext_buf)
                return (const unsigned char *)g_ext_buf;
        }
    }
    return base;
}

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
        if (sym && strcmp(pvr_gles2_tramp_desc[i].name, "glGetString") == 0) {
            g_real_glGetString = (const unsigned char *(*)(unsigned int))sym;
            pvr_gles2_fn_table[i] = (void *)pvr_wrap_glGetString;
        } else {
            pvr_gles2_fn_table[i] = sym ? sym : (void *)gles2_stub_missing;
        }
    }
}
