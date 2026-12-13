#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Android hwvulkan.h minimal ABI matching vendor_a vulkan.mtk.so */
struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char *id;
    const char *name;
    const char *author;
    struct { int (*open)(const struct hw_module_t *, const char *, void **); } *methods;
    void *dso;
    uint64_t reserved[4];
};

struct hwvulkan_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t *module;
    uint64_t reserved[12];
    int (*close)(void *);
    int (*EnumerateInstanceExtensionProperties)(const char *, uint32_t *, void *);
    int (*CreateInstance)(const void *, const void *, void **);
    void *(*GetInstanceProcAddr)(void *, const char *);
};

static struct hwvulkan_device_t *g_vkdev = NULL;

static int ensure_vkdev(void) {
    if (g_vkdev) return 0;
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    char path[512];
    snprintf(path, sizeof(path), "%s/hw/vulkan.mtk.so", root);
    void *h = dlopen(path, RTLD_NOW | RTLD_DEEPBIND);
    if (!h) {
        fprintf(stderr, "[pvr-vk-icd] dlopen(%s) failed: %s\n", path, dlerror());
        return -1;
    }
    struct hw_module_t *mod = dlsym(h, "HMI");
    if (!mod || !mod->methods || !mod->methods->open) return -1;
    if (mod->methods->open(mod, "vk0", (void **)&g_vkdev) != 0 || !g_vkdev)
        return -1;
    return 0;
}

static int icd_EnumerateInstanceExtensionProperties(const char *layer, uint32_t *cnt, void *props) {
    if (ensure_vkdev() != 0) return -3;
    return g_vkdev->EnumerateInstanceExtensionProperties(layer, cnt, props);
}

static int icd_CreateInstance(const void *ici, const void *alloc, void **inst) {
    if (ensure_vkdev() != 0) return -3;
    /* Note: Android hwvulkan fills the loader dispatch magic in *inst */
    return g_vkdev->CreateInstance(ici, alloc, inst);
}

static int icd_EnumerateInstanceVersion(uint32_t *ver) {
    if (ver) *ver = (1U << 22) | (1U << 12) | 170U;
    return 0;
}

/* Standard Khronos Vulkan Loader <-> ICD interface */
int vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t *pSupportedVersion) {
    if (!pSupportedVersion) return -3;
    if (*pSupportedVersion > 5) *pSupportedVersion = 5;
    return 0;
}

void *vk_icdGetInstanceProcAddr(void *instance, const char *pName) {
    if (!pName) return NULL;
    if (ensure_vkdev() != 0) return NULL;
    if (!instance) {
        if (strcmp(pName, "vkCreateInstance") == 0)
            return (void *)icd_CreateInstance;
        if (strcmp(pName, "vkEnumerateInstanceExtensionProperties") == 0)
            return (void *)icd_EnumerateInstanceExtensionProperties;
        if (strcmp(pName, "vkEnumerateInstanceVersion") == 0)
            return (void *)icd_EnumerateInstanceVersion;
    }
    return g_vkdev->GetInstanceProcAddr(instance, pName);
}

void *vk_icdGetPhysicalDeviceProcAddr(void *instance, const char *pName) {
    if (!instance || !pName || ensure_vkdev() != 0) return NULL;
    return g_vkdev->GetInstanceProcAddr(instance, pName);
}
