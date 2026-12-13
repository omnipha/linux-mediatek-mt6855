#define _GNU_SOURCE
#include <dlfcn.h>
#include <link.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern void *pvr_shim_host_dlopen(const char *, int);
extern void *pvr_shim_host_dlsym(void *, const char *);
extern int pvr_shim_host_dlclose(void *);
extern char *pvr_shim_host_dlerror(void);
extern int pvr_shim_host_dl_iterate_phdr(int (*)(struct dl_phdr_info *, size_t, void *), void *);

void *dlopen(const char *filename, int flags) {
    char buf[512];
    const char *path = filename;
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";

    if (filename) {
        if (strncmp(filename, "/system/vendor/lib64/egl/", 25) == 0) {
            snprintf(buf, sizeof(buf), "%s/egl/%s", root, filename + 25);
            path = buf;
        } else if (strncmp(filename, "/vendor/lib64/egl/", 18) == 0) {
            snprintf(buf, sizeof(buf), "%s/egl/%s", root, filename + 18);
            path = buf;
        } else if (strncmp(filename, "/vendor/lib64/hw/", 17) == 0) {
            snprintf(buf, sizeof(buf), "%s/hw/%s", root, filename + 17);
            path = buf;
        } else if (strncmp(filename, "/vendor/lib64/", 14) == 0) {
            snprintf(buf, sizeof(buf), "%s/lib64/%s", root, filename + 14);
            path = buf;
        }
    }
    if (getenv("PVR_SHIM_DEBUG"))
        fprintf(stderr, "[pvr-shim] dlopen(%s -> %s, 0x%x)\n",
                filename ? filename : "NULL", path ? path : "NULL", flags);
    if (path && !(flags & RTLD_NOLOAD))
        flags |= RTLD_DEEPBIND;
    return pvr_shim_host_dlopen(path, flags);
}

void *dlsym(void *handle, const char *symbol) {
    return pvr_shim_host_dlsym(handle, symbol);
}

int dlclose(void *handle) {
    return pvr_shim_host_dlclose(handle);
}

char *dlerror(void) {
    return pvr_shim_host_dlerror();
}

int dl_iterate_phdr(int (*cb)(struct dl_phdr_info *, size_t, void *), void *data) {
    return pvr_shim_host_dl_iterate_phdr(cb, data);
}
