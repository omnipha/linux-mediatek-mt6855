// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal Vulkan compute (CDM) runner for isolating PowerVR BXM-8-256
 * (DDK 1.15@6133110) HWR lockups on MT6855 / Cubot KingKong 11 (#122).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vulkan/vulkan.h>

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
    VkResult (*EnumerateInstanceExtensionProperties)(const char *, uint32_t *, VkExtensionProperties *);
    VkResult (*CreateInstance)(const VkInstanceCreateInfo *, const VkAllocationCallbacks *, VkInstance *);
    PFN_vkVoidFunction (*GetInstanceProcAddr)(VkInstance, const char *);
};

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static uint8_t *read_file(const char *path, size_t *out_sz) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "open(%s) failed\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || (sz % 4) != 0) {
        fclose(f);
        fprintf(stderr, "invalid spirv size: %ld\n", sz);
        return NULL;
    }
    uint8_t *buf = malloc((size_t)sz);
    if (!buf || fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *out_sz = (size_t)sz;
    return buf;
}

struct cfg {
    const char *spv_path;
    uint32_t n;
    uint32_t gx, gy, gz;
    uint32_t mem_type;
    uint32_t nbufs;
    uint32_t push_bytes;
    uint32_t dispatches;
    uint32_t submits;
    uint32_t queue_idx;
    size_t buf_bytes;
    uint32_t api_ver;
    int direct_hal;
    int barrier;
    int no_robust;
    int use_ubo;
    int use_spec;
    uint32_t spec_val;
    int use_staging;
    int use_bda;
    int use_f16;
    int use_i8;
    int use_s16;
    int use_s8;
    int use_tl;
    int use_scalar;
    int use_sg_ext;
    int use_sync2;
    int use_i64;
    int use_i16;
    int use_push_desc;
    int wait_mode; /* 0=fence, 1=queue, 2=device, 3=timeline */
    const char *mode; /* add, write42, copy, raw, u32 */
    const char *exts[32];
    uint32_t nexts;
    int check_bda_addr;
    int no_host_flush;
};

static int has_ext(const char **list, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(list[i], name) == 0) return 1;
    return 0;
}

static void add_ext(struct cfg *c, const char *name) {
    if (!has_ext(c->exts, c->nexts, name) && c->nexts < 32)
        c->exts[c->nexts++] = name;
}

static uint32_t parse_api(const char *s) {
    if (strcmp(s, "1.0") == 0) return VK_API_VERSION_1_0;
    if (strcmp(s, "1.1") == 0) return VK_API_VERSION_1_1;
    if (strcmp(s, "1.2") == 0) return VK_API_VERSION_1_2;
    if (strcmp(s, "1.3") == 0) return VK_API_VERSION_1_3;
    return VK_API_VERSION_1_1;
}

static void parse_feat(struct cfg *c, const char *s) {
    if (strcmp(s, "f16") == 0) { c->use_f16 = 1; add_ext(c, "VK_KHR_shader_float16_int8"); }
    else if (strcmp(s, "i8") == 0) { c->use_i8 = 1; add_ext(c, "VK_KHR_shader_float16_int8"); }
    else if (strcmp(s, "s16") == 0) { c->use_s16 = 1; add_ext(c, "VK_KHR_16bit_storage"); }
    else if (strcmp(s, "s8") == 0) { c->use_s8 = 1; add_ext(c, "VK_KHR_8bit_storage"); }
    else if (strcmp(s, "tl") == 0) { c->use_tl = 1; add_ext(c, "VK_KHR_timeline_semaphore"); }
    else if (strcmp(s, "bda") == 0) { c->use_bda = 1; add_ext(c, "VK_KHR_buffer_device_address"); }
    else if (strcmp(s, "scalar") == 0) { c->use_scalar = 1; add_ext(c, "VK_EXT_scalar_block_layout"); }
    else if (strcmp(s, "sg_ext") == 0) { c->use_sg_ext = 1; add_ext(c, "VK_KHR_shader_subgroup_extended_types"); }
    else if (strcmp(s, "sync2") == 0) { c->use_sync2 = 1; add_ext(c, "VK_KHR_synchronization2"); }
    else if (strcmp(s, "i64") == 0) { c->use_i64 = 1; }
    else if (strcmp(s, "i16") == 0) { c->use_i16 = 1; }
    else if (strcmp(s, "push_desc") == 0) { c->use_push_desc = 1; add_ext(c, "VK_KHR_push_descriptor"); }
    else if (strcmp(s, "all_vk11") == 0) {
        c->use_f16 = c->use_i8 = c->use_s16 = c->use_s8 = 1;
        c->use_tl = c->use_bda = c->use_scalar = c->use_sg_ext = 1;
        c->use_i64 = c->use_i16 = 1;
        add_ext(c, "VK_KHR_16bit_storage");
        add_ext(c, "VK_KHR_8bit_storage");
        add_ext(c, "VK_KHR_shader_float16_int8");
        add_ext(c, "VK_KHR_timeline_semaphore");
        add_ext(c, "VK_KHR_buffer_device_address");
        add_ext(c, "VK_EXT_scalar_block_layout");
        add_ext(c, "VK_KHR_shader_subgroup_extended_types");
    } else {
        fprintf(stderr, "unknown feat: %s\n", s);
        exit(2);
    }
}

#define CHECK_VK(expr, msg) do { \
    VkResult _r = (expr); \
    if (_r != VK_SUCCESS) { \
        fprintf(stderr, "FAIL %s: VkResult=%d\n", (msg), (int)_r); \
        return 10; \
    } \
} while (0)

int main(int argc, char **argv) {
    struct cfg c;
    memset(&c, 0, sizeof(c));
    c.n = 256;
    c.gx = c.gy = c.gz = 1;
    c.mem_type = 1;
    c.nbufs = 3;
    c.dispatches = 1;
    c.submits = 1;
    c.api_ver = VK_API_VERSION_1_1;
    c.mode = "add";

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "--spv") == 0 && i + 1 < argc) c.spv_path = argv[++i];
        else if (strcmp(a, "--n") == 0 && i + 1 < argc) c.n = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--gx") == 0 && i + 1 < argc) c.gx = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--gy") == 0 && i + 1 < argc) c.gy = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--gz") == 0 && i + 1 < argc) c.gz = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--mem-type") == 0 && i + 1 < argc) c.mem_type = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--nbufs") == 0 && i + 1 < argc) c.nbufs = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--push-bytes") == 0 && i + 1 < argc) c.push_bytes = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--dispatches") == 0 && i + 1 < argc) c.dispatches = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--submits") == 0 && i + 1 < argc) c.submits = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--queue-idx") == 0 && i + 1 < argc) c.queue_idx = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (strcmp(a, "--buf-bytes") == 0 && i + 1 < argc) c.buf_bytes = (size_t)strtoull(argv[++i], NULL, 0);
        else if (strcmp(a, "--api-ver") == 0 && i + 1 < argc) c.api_ver = parse_api(argv[++i]);
        else if (strcmp(a, "--ext") == 0 && i + 1 < argc) add_ext(&c, argv[++i]);
        else if (strcmp(a, "--feat") == 0 && i + 1 < argc) parse_feat(&c, argv[++i]);
        else if (strcmp(a, "--mode") == 0 && i + 1 < argc) c.mode = argv[++i];
        else if (strcmp(a, "--spec-u32") == 0 && i + 1 < argc) { c.use_spec = 1; c.spec_val = (uint32_t)strtoul(argv[++i], NULL, 0); }
        else if (strcmp(a, "--direct-hal") == 0) c.direct_hal = 1;
        else if (strcmp(a, "--barrier") == 0) c.barrier = 1;
        else if (strcmp(a, "--no-robust") == 0) c.no_robust = 1;
        else if (strcmp(a, "--ubo") == 0) c.use_ubo = 1;
        else if (strcmp(a, "--staging") == 0) c.use_staging = 1;
        else if (strcmp(a, "--no-host-flush") == 0) c.no_host_flush = 1;
        else if (strcmp(a, "--wait") == 0 && i + 1 < argc) {
            const char *w = argv[++i];
            if (strcmp(w, "fence") == 0) c.wait_mode = 0;
            else if (strcmp(w, "queue") == 0) c.wait_mode = 1;
            else if (strcmp(w, "device") == 0) c.wait_mode = 2;
            else if (strcmp(w, "timeline") == 0) { c.wait_mode = 3; parse_feat(&c, "tl"); }
            else { fprintf(stderr, "bad wait mode: %s\n", w); return 2; }
        } else {
            fprintf(stderr, "unknown arg: %s\n", a);
            return 2;
        }
    }

    if (!c.spv_path) {
        fprintf(stderr, "missing --spv\n");
        return 2;
    }

    size_t spv_sz = 0;
    uint8_t *spv = read_file(c.spv_path, &spv_sz);
    if (!spv) return 3;

    /* Load Vulkan entry points either via Khronos loader or direct vulkan.mtk.so HAL */
    PFN_vkCreateInstance fn_CreateInstance = NULL;
    PFN_vkGetInstanceProcAddr fn_GIPA = NULL;
    struct hwvulkan_device_t *hal = NULL;

    if (c.direct_hal) {
        const char *root = getenv("PVR_DDK_ROOT");
        if (!root) root = "/opt/pvr-ddk-1.15";
        char path[512];
        snprintf(path, sizeof(path), "%s/hw/vulkan.mtk.so", root);
        void *h = dlopen(path, RTLD_NOW | RTLD_DEEPBIND);
        if (!h) {
            fprintf(stderr, "dlopen(%s) failed: %s\n", path, dlerror());
            free(spv);
            return 4;
        }
        struct hw_module_t *mod = dlsym(h, "HMI");
        if (!mod || !mod->methods || !mod->methods->open ||
            mod->methods->open(mod, "vk0", (void **)&hal) != 0 || !hal) {
            fprintf(stderr, "HMI open vk0 failed\n");
            free(spv);
            return 4;
        }
        fn_CreateInstance = hal->CreateInstance;
        fn_GIPA = hal->GetInstanceProcAddr;
    } else {
        void *lv = dlopen("libvulkan.so.1", RTLD_NOW);
        if (!lv) {
            fprintf(stderr, "dlopen(libvulkan.so.1) failed: %s\n", dlerror());
            free(spv);
            return 4;
        }
        fn_GIPA = (PFN_vkGetInstanceProcAddr)dlsym(lv, "vkGetInstanceProcAddr");
        fn_CreateInstance = (PFN_vkCreateInstance)fn_GIPA(VK_NULL_HANDLE, "vkCreateInstance");
    }

    VkApplicationInfo app = {
        .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
        .pApplicationName = "pvr_cdm_runner",
        .applicationVersion = 1,
        .pEngineName = "pvr_cdm_runner",
        .engineVersion = 1,
        .apiVersion = c.api_ver,
    };
    VkInstanceCreateInfo ici = {
        .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
        .pApplicationInfo = &app,
    };
    VkInstance inst = VK_NULL_HANDLE;
    CHECK_VK(fn_CreateInstance(&ici, NULL, &inst), "vkCreateInstance");

#define LOAD_I(name) PFN_##name pfn_##name = (PFN_##name)fn_GIPA(inst, #name)
    LOAD_I(vkDestroyInstance);
    LOAD_I(vkEnumeratePhysicalDevices);
    LOAD_I(vkGetPhysicalDeviceProperties);
    LOAD_I(vkGetPhysicalDeviceMemoryProperties);
    LOAD_I(vkGetPhysicalDeviceQueueFamilyProperties);
    LOAD_I(vkGetPhysicalDeviceFeatures2);
    LOAD_I(vkCreateDevice);
    LOAD_I(vkGetDeviceProcAddr);

    uint32_t ndev = 1;
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkEnumeratePhysicalDevices(inst, &ndev, &pd), "vkEnumeratePhysicalDevices");
    if (ndev < 1) { fprintf(stderr, "no vk devices\n"); return 5; }

    VkPhysicalDeviceProperties props;
    pfn_vkGetPhysicalDeviceProperties(pd, &props);
    VkPhysicalDeviceMemoryProperties mprops;
    pfn_vkGetPhysicalDeviceMemoryProperties(pd, &mprops);

    if (c.mem_type >= mprops.memoryTypeCount) {
        fprintf(stderr, "mem_type %u >= %u\n", c.mem_type, mprops.memoryTypeCount);
        return 5;
    }

    uint32_t qfcnt = 0;
    pfn_vkGetPhysicalDeviceQueueFamilyProperties(pd, &qfcnt, NULL);
    VkQueueFamilyProperties qf[8];
    if (qfcnt > 8) qfcnt = 8;
    pfn_vkGetPhysicalDeviceQueueFamilyProperties(pd, &qfcnt, qf);
    uint32_t qfi = 0;
    int found_q = 0;
    for (uint32_t i = 0; i < qfcnt; i++) {
        if (qf[i].queueFlags & VK_QUEUE_COMPUTE_BIT) {
            qfi = i;
            found_q = 1;
            break;
        }
    }
    if (!found_q) { fprintf(stderr, "no compute queue\n"); return 5; }
    if (c.queue_idx >= qf[qfi].queueCount) {
        fprintf(stderr, "queue_idx %u >= %u\n", c.queue_idx, qf[qfi].queueCount);
        return 5;
    }

    /* Build feature chain strictly matching requested flags */
    VkPhysicalDeviceFeatures2 feat2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkBaseOutStructure *tail = (VkBaseOutStructure *)&feat2;

    VkPhysicalDevice16BitStorageFeaturesKHR s16f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES_KHR };
    VkPhysicalDevice8BitStorageFeaturesKHR s8f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_8BIT_STORAGE_FEATURES_KHR };
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR f16f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR };
    VkPhysicalDeviceTimelineSemaphoreFeaturesKHR tlf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES_KHR };
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR bdaf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR };
    VkPhysicalDeviceScalarBlockLayoutFeaturesEXT scf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SCALAR_BLOCK_LAYOUT_FEATURES_EXT };
    VkPhysicalDeviceShaderSubgroupExtendedTypesFeaturesKHR sgf = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_SUBGROUP_EXTENDED_TYPES_FEATURES_KHR };
    VkPhysicalDeviceSynchronization2FeaturesKHR sy2f = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES_KHR };

    if (c.use_s16) {
        s16f.storageBuffer16BitAccess = VK_TRUE;
        s16f.uniformAndStorageBuffer16BitAccess = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&s16f; tail = (VkBaseOutStructure *)&s16f;
    }
    if (c.use_s8) {
        s8f.storageBuffer8BitAccess = VK_TRUE;
        s8f.uniformAndStorageBuffer8BitAccess = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&s8f; tail = (VkBaseOutStructure *)&s8f;
    }
    if (c.use_f16 || c.use_i8) {
        f16f.shaderFloat16 = c.use_f16 ? VK_TRUE : VK_FALSE;
        f16f.shaderInt8 = c.use_i8 ? VK_TRUE : VK_FALSE;
        tail->pNext = (VkBaseOutStructure *)&f16f; tail = (VkBaseOutStructure *)&f16f;
    }
    if (c.use_tl) {
        tlf.timelineSemaphore = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&tlf; tail = (VkBaseOutStructure *)&tlf;
    }
    if (c.use_bda) {
        bdaf.bufferDeviceAddress = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&bdaf; tail = (VkBaseOutStructure *)&bdaf;
    }
    if (c.use_scalar) {
        scf.scalarBlockLayout = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&scf; tail = (VkBaseOutStructure *)&scf;
    }
    if (c.use_sg_ext) {
        sgf.shaderSubgroupExtendedTypes = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&sgf; tail = (VkBaseOutStructure *)&sgf;
    }
    if (c.use_sync2) {
        sy2f.synchronization2 = VK_TRUE;
        tail->pNext = (VkBaseOutStructure *)&sy2f; tail = (VkBaseOutStructure *)&sy2f;
    }
    if (!c.no_robust) feat2.features.robustBufferAccess = VK_TRUE;
    if (c.use_i64) feat2.features.shaderInt64 = VK_TRUE;
    if (c.use_i16) feat2.features.shaderInt16 = VK_TRUE;

    float qprios[2] = { 1.0f, 1.0f };
    VkDeviceQueueCreateInfo qci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,
        .queueFamilyIndex = qfi,
        .queueCount = c.queue_idx + 1,
        .pQueuePriorities = qprios,
    };
    VkDeviceCreateInfo dci = {
        .sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,
        .pNext = &feat2,
        .queueCreateInfoCount = 1,
        .pQueueCreateInfos = &qci,
        .enabledExtensionCount = c.nexts,
        .ppEnabledExtensionNames = c.exts,
    };
    VkDevice dev = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkCreateDevice(pd, &dci, NULL, &dev), "vkCreateDevice");

#define LOAD_D(name) PFN_##name pfn_##name = (PFN_##name)pfn_vkGetDeviceProcAddr(dev, #name)
    LOAD_D(vkDestroyDevice);
    LOAD_D(vkGetDeviceQueue);
    LOAD_D(vkCreateBuffer);
    LOAD_D(vkDestroyBuffer);
    LOAD_D(vkGetBufferMemoryRequirements);
    LOAD_D(vkAllocateMemory);
    LOAD_D(vkFreeMemory);
    LOAD_D(vkBindBufferMemory);
    LOAD_D(vkMapMemory);
    LOAD_D(vkUnmapMemory);
    LOAD_D(vkFlushMappedMemoryRanges);
    LOAD_D(vkInvalidateMappedMemoryRanges);
    LOAD_D(vkCreateShaderModule);
    LOAD_D(vkDestroyShaderModule);
    LOAD_D(vkCreateDescriptorSetLayout);
    LOAD_D(vkDestroyDescriptorSetLayout);
    LOAD_D(vkCreatePipelineLayout);
    LOAD_D(vkDestroyPipelineLayout);
    LOAD_D(vkCreateComputePipelines);
    LOAD_D(vkDestroyPipeline);
    LOAD_D(vkCreateDescriptorPool);
    LOAD_D(vkDestroyDescriptorPool);
    LOAD_D(vkAllocateDescriptorSets);
    LOAD_D(vkUpdateDescriptorSets);
    LOAD_D(vkCreateCommandPool);
    LOAD_D(vkDestroyCommandPool);
    LOAD_D(vkAllocateCommandBuffers);
    LOAD_D(vkBeginCommandBuffer);
    LOAD_D(vkEndCommandBuffer);
    LOAD_D(vkCmdBindPipeline);
    LOAD_D(vkCmdBindDescriptorSets);
    LOAD_D(vkCmdPushConstants);
    LOAD_D(vkCmdDispatch);
    LOAD_D(vkCmdPipelineBarrier);
    LOAD_D(vkCmdCopyBuffer);
    LOAD_D(vkCreateFence);
    LOAD_D(vkDestroyFence);
    LOAD_D(vkWaitForFences);
    LOAD_D(vkResetFences);
    LOAD_D(vkQueueSubmit);
    LOAD_D(vkQueueWaitIdle);
    LOAD_D(vkDeviceWaitIdle);
    LOAD_D(vkCreateSemaphore);
    LOAD_D(vkDestroySemaphore);
    LOAD_D(vkWaitSemaphoresKHR);
    LOAD_D(vkGetBufferDeviceAddressKHR);

    VkQueue queue = VK_NULL_HANDLE;
    pfn_vkGetDeviceQueue(dev, qfi, c.queue_idx, &queue);

    size_t elem_bytes = c.buf_bytes ? c.buf_bytes : (size_t)c.n * 4;
    if (elem_bytes < 16) elem_bytes = 16;

    VkBuffer bufs[3] = {0}, stag[3] = {0};
    VkDeviceMemory mems[3] = {0}, smems[3] = {0};
    VkDeviceAddress bda_addrs[3] = {0};
    uint32_t mflags = mprops.memoryTypes[c.mem_type].propertyFlags;
    int is_coherent = (mflags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;

    VkBufferUsageFlags busage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT |
                                VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                                VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (c.use_ubo) busage |= VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    if (c.use_bda) busage |= VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT_KHR;

    for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
        VkBufferCreateInfo bci = {
            .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
            .size = elem_bytes,
            .usage = busage,
            .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        };
        CHECK_VK(pfn_vkCreateBuffer(dev, &bci, NULL, &bufs[i]), "vkCreateBuffer");
        VkMemoryRequirements mr;
        pfn_vkGetBufferMemoryRequirements(dev, bufs[i], &mr);
        uint32_t mt = c.mem_type;
        if (!(mr.memoryTypeBits & (1u << mt))) {
            mt = (uint32_t)__builtin_ctz(mr.memoryTypeBits);
            fprintf(stderr, "warn: buf[%u] mem_type %u unsupported (bits=0x%x), using %u\n",
                    i, c.mem_type, mr.memoryTypeBits, mt);
        }
        VkMemoryAllocateFlagsInfo afi = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,
            .flags = c.use_bda ? VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT_KHR : 0,
        };
        VkMemoryAllocateInfo mai = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .pNext = c.use_bda ? &afi : NULL,
            .allocationSize = mr.size,
            .memoryTypeIndex = mt,
        };
        CHECK_VK(pfn_vkAllocateMemory(dev, &mai, NULL, &mems[i]), "vkAllocateMemory");
        CHECK_VK(pfn_vkBindBufferMemory(dev, bufs[i], mems[i], 0), "vkBindBufferMemory");

        if (c.use_bda && pfn_vkGetBufferDeviceAddressKHR) {
            VkBufferDeviceAddressInfo bdai = {
                .sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                .buffer = bufs[i],
            };
            bda_addrs[i] = pfn_vkGetBufferDeviceAddressKHR(dev, &bdai);
        }

        if (c.use_staging) {
            CHECK_VK(pfn_vkCreateBuffer(dev, &bci, NULL, &stag[i]), "vkCreateBuffer(staging)");
            pfn_vkGetBufferMemoryRequirements(dev, stag[i], &mr);
            VkMemoryAllocateInfo smai = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
                .allocationSize = mr.size,
                .memoryTypeIndex = 1, /* HOST_VISIBLE | HOST_COHERENT */
            };
            CHECK_VK(pfn_vkAllocateMemory(dev, &smai, NULL, &smems[i]), "vkAllocateMemory(staging)");
            CHECK_VK(pfn_vkBindBufferMemory(dev, stag[i], smems[i], 0), "vkBindBufferMemory(staging)");
        }
    }

    /* Populate input buffers */
    for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
        VkDeviceMemory m = c.use_staging ? smems[i] : mems[i];
        void *ptr = NULL;
        CHECK_VK(pfn_vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &ptr), "vkMapMemory(init)");
        if (strcmp(c.mode, "add") == 0) {
            float *fp = (float *)ptr;
            for (uint32_t k = 0; k < c.n; k++) {
                if (i == 0) fp[k] = (float)(k + 1) * 0.5f;
                else if (i == 1) fp[k] = (float)(k + 1) * 0.25f;
                else fp[k] = -1.0f;
            }
        } else if (strcmp(c.mode, "u32") == 0 || strcmp(c.mode, "write42") == 0) {
            uint32_t *up = (uint32_t *)ptr;
            for (uint32_t k = 0; k < c.n; k++) {
                if (c.nbufs == 1) up[k] = 0xdeadbeefu;
                else if (i == 0) up[k] = k + 1u;
                else if (i == 1) up[k] = (k + 1u) * 2u;
                else up[k] = 0xdeadbeefu;
            }
        } else {
            memset(ptr, 0, elem_bytes);
            if (i == 0) {
                uint32_t *up = (uint32_t *)ptr;
                for (uint32_t k = 0; k < c.n && k < elem_bytes / 4; k++) up[k] = k + 1u;
            }
        }
        if (!c.use_staging && !is_coherent && !c.no_host_flush) {
            VkMappedMemoryRange mr = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = m,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            pfn_vkFlushMappedMemoryRanges(dev, 1, &mr);
        }
        pfn_vkUnmapMemory(dev, m);
    }

    /* Shader module */
    VkShaderModuleCreateInfo smci = {
        .sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize = spv_sz,
        .pCode = (const uint32_t *)spv,
    };
    VkShaderModule sm = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkCreateShaderModule(dev, &smci, NULL, &sm), "vkCreateShaderModule");

    /* Descriptor set layout */
    VkDescriptorSetLayoutBinding bindings[3];
    memset(bindings, 0, sizeof(bindings));
    for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
        bindings[i].binding = i;
        bindings[i].descriptorType = (c.use_ubo && i == 0) ?
            VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dslci = {
        .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount = c.nbufs,
        .pBindings = bindings,
    };
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkCreateDescriptorSetLayout(dev, &dslci, NULL, &dsl), "vkCreateDescriptorSetLayout");

    VkPushConstantRange pcr = {
        .stageFlags = VK_SHADER_STAGE_COMPUTE_BIT,
        .offset = 0,
        .size = c.push_bytes,
    };
    VkPipelineLayoutCreateInfo plci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount = 1,
        .pSetLayouts = &dsl,
        .pushConstantRangeCount = c.push_bytes ? 1u : 0u,
        .pPushConstantRanges = c.push_bytes ? &pcr : NULL,
    };
    VkPipelineLayout pl = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkCreatePipelineLayout(dev, &plci, NULL, &pl), "vkCreatePipelineLayout");

    VkSpecializationMapEntry sme = { .constantID = 0, .offset = 0, .size = 4 };
    VkSpecializationInfo si = {
        .mapEntryCount = 1,
        .pMapEntries = &sme,
        .dataSize = 4,
        .pData = &c.spec_val,
    };
    VkPipelineShaderStageCreateInfo stci = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage = VK_SHADER_STAGE_COMPUTE_BIT,
        .module = sm,
        .pName = "main",
        .pSpecializationInfo = c.use_spec ? &si : NULL,
    };
    VkComputePipelineCreateInfo cpci = {
        .sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,
        .stage = stci,
        .layout = pl,
    };
    VkPipeline pipe = VK_NULL_HANDLE;
    double t_pipe0 = now_ms();
    CHECK_VK(pfn_vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpci, NULL, &pipe), "vkCreateComputePipelines");
    double t_pipe_ms = now_ms() - t_pipe0;

    VkDescriptorPool dp = VK_NULL_HANDLE;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (c.nbufs > 0) {
        VkDescriptorPoolSize psizes[2];
        uint32_t np = 0;
        if (c.use_ubo) {
            psizes[np++] = (VkDescriptorPoolSize){ VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1 };
            if (c.nbufs > 1)
                psizes[np++] = (VkDescriptorPoolSize){ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, c.nbufs - 1 };
        } else {
            psizes[np++] = (VkDescriptorPoolSize){ VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, c.nbufs };
        }
        VkDescriptorPoolCreateInfo dpci = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
            .maxSets = 1,
            .poolSizeCount = np,
            .pPoolSizes = psizes,
        };
        CHECK_VK(pfn_vkCreateDescriptorPool(dev, &dpci, NULL, &dp), "vkCreateDescriptorPool");
        VkDescriptorSetAllocateInfo dsai = {
            .sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
            .descriptorPool = dp,
            .descriptorSetCount = 1,
            .pSetLayouts = &dsl,
        };
        CHECK_VK(pfn_vkAllocateDescriptorSets(dev, &dsai, &ds), "vkAllocateDescriptorSets");

        VkDescriptorBufferInfo dbis[3];
        VkWriteDescriptorSet writes[3];
        memset(writes, 0, sizeof(writes));
        for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
            dbis[i].buffer = bufs[i];
            dbis[i].offset = 0;
            dbis[i].range = elem_bytes;
            writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[i].dstSet = ds;
            writes[i].dstBinding = i;
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = (c.use_ubo && i == 0) ?
                VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            writes[i].pBufferInfo = &dbis[i];
        }
        pfn_vkUpdateDescriptorSets(dev, c.nbufs, writes, 0, NULL);
    }

    VkCommandPoolCreateInfo cmdpci = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
        .queueFamilyIndex = qfi,
    };
    VkCommandPool cmdp = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkCreateCommandPool(dev, &cmdpci, NULL, &cmdp), "vkCreateCommandPool");
    VkCommandBufferAllocateInfo cbai = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool = cmdp,
        .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkCommandBuffer cb = VK_NULL_HANDLE;
    CHECK_VK(pfn_vkAllocateCommandBuffers(dev, &cbai, &cb), "vkAllocateCommandBuffers");

    VkCommandBufferBeginInfo cbbi = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
    };
    CHECK_VK(pfn_vkBeginCommandBuffer(cb, &cbbi), "vkBeginCommandBuffer");

    if (c.use_staging) {
        for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
            VkBufferCopy cp = { 0, 0, elem_bytes };
            pfn_vkCmdCopyBuffer(cb, stag[i], bufs[i], 1, &cp);
        }
        VkMemoryBarrier mb = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        };
        pfn_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                 1, &mb, 0, NULL, 0, NULL);
    }

    pfn_vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
    if (c.nbufs > 0)
        pfn_vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_COMPUTE, pl, 0, 1, &ds, 0, NULL);

    uint8_t pc[128];
    memset(pc, 0, sizeof(pc));
    if (c.use_bda && c.nbufs >= 1 && c.push_bytes >= 8) {
        memcpy(pc, bda_addrs, c.nbufs * 8 <= c.push_bytes ? c.nbufs * 8 : c.push_bytes);
    } else if (c.push_bytes >= 4) {
        uint32_t *pu = (uint32_t *)pc;
        pu[0] = c.n;
        if (c.push_bytes >= 8) pu[1] = 42u;
        if (c.push_bytes >= 16) {
            float fval = 1.0f;
            memcpy(&pu[2], &fval, 4);
            pu[3] = 7u;
        }
    }
    if (c.push_bytes > 0)
        pfn_vkCmdPushConstants(cb, pl, VK_SHADER_STAGE_COMPUTE_BIT, 0, c.push_bytes, pc);

    for (uint32_t d = 0; d < c.dispatches; d++) {
        pfn_vkCmdDispatch(cb, c.gx, c.gy, c.gz);
        if (c.barrier && d + 1 < c.dispatches) {
            VkMemoryBarrier mb = {
                .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
                .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            };
            pfn_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                     1, &mb, 0, NULL, 0, NULL);
        }
    }

    if (c.use_staging && c.nbufs > 0) {
        uint32_t out_i = c.nbufs - 1;
        VkMemoryBarrier mb = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER,
            .srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT,
            .dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT,
        };
        pfn_vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 1, &mb, 0, NULL, 0, NULL);
        VkBufferCopy cp = { 0, 0, elem_bytes };
        pfn_vkCmdCopyBuffer(cb, bufs[out_i], stag[out_i], 1, &cp);
    }

    CHECK_VK(pfn_vkEndCommandBuffer(cb), "vkEndCommandBuffer");

    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore tl_sem = VK_NULL_HANDLE;
    uint64_t tl_val = 0;
    if (c.wait_mode == 0) {
        VkFenceCreateInfo fci = { .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        CHECK_VK(pfn_vkCreateFence(dev, &fci, NULL, &fence), "vkCreateFence");
    } else if (c.wait_mode == 3) {
        VkSemaphoreTypeCreateInfo stci_sem = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
            .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
            .initialValue = 0,
        };
        VkSemaphoreCreateInfo sci = {
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            .pNext = &stci_sem,
        };
        CHECK_VK(pfn_vkCreateSemaphore(dev, &sci, NULL, &tl_sem), "vkCreateSemaphore(tl)");
    }

    double t_run0 = now_ms();
    for (uint32_t s = 0; s < c.submits; s++) {
        tl_val++;
        VkTimelineSemaphoreSubmitInfo tsi = {
            .sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
            .signalSemaphoreValueCount = 1,
            .pSignalSemaphoreValues = &tl_val,
        };
        VkSubmitInfo subi = {
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO,
            .pNext = (c.wait_mode == 3) ? &tsi : NULL,
            .commandBufferCount = 1,
            .pCommandBuffers = &cb,
            .signalSemaphoreCount = (c.wait_mode == 3) ? 1u : 0u,
            .pSignalSemaphores = (c.wait_mode == 3) ? &tl_sem : NULL,
        };
        CHECK_VK(pfn_vkQueueSubmit(queue, 1, &subi, fence), "vkQueueSubmit");
        if (c.wait_mode == 0) {
            CHECK_VK(pfn_vkWaitForFences(dev, 1, &fence, VK_TRUE, 15000000000ULL), "vkWaitForFences");
            CHECK_VK(pfn_vkResetFences(dev, 1, &fence), "vkResetFences");
        } else if (c.wait_mode == 1) {
            CHECK_VK(pfn_vkQueueWaitIdle(queue), "vkQueueWaitIdle");
        } else if (c.wait_mode == 2) {
            CHECK_VK(pfn_vkDeviceWaitIdle(dev), "vkDeviceWaitIdle");
        } else if (c.wait_mode == 3) {
            VkSemaphoreWaitInfo swi = {
                .sType = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
                .semaphoreCount = 1,
                .pSemaphores = &tl_sem,
                .pValues = &tl_val,
            };
            if (!pfn_vkWaitSemaphoresKHR) {
                fprintf(stderr, "vkWaitSemaphoresKHR NULL\n");
                return 11;
            }
            CHECK_VK(pfn_vkWaitSemaphoresKHR(dev, &swi, 15000000000ULL), "vkWaitSemaphoresKHR");
        }
    }
    double t_run_ms = now_ms() - t_run0;

    int bad = 0;
    float max_err = 0.0f;
    uint32_t first_bad_idx = 0;
    uint32_t sample0 = 0, sample1 = 0;
    if (c.nbufs > 0) {
        uint32_t out_i = c.nbufs - 1;
        VkDeviceMemory m = c.use_staging ? smems[out_i] : mems[out_i];
        void *ptr = NULL;
        CHECK_VK(pfn_vkMapMemory(dev, m, 0, VK_WHOLE_SIZE, 0, &ptr), "vkMapMemory(read)");
        if (!c.use_staging && !is_coherent && !c.no_host_flush) {
            VkMappedMemoryRange mr = {
                .sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,
                .memory = m,
                .offset = 0,
                .size = VK_WHOLE_SIZE,
            };
            pfn_vkInvalidateMappedMemoryRanges(dev, 1, &mr);
        }
        uint32_t *up = (uint32_t *)ptr;
        float *fp = (float *)ptr;
        sample0 = up[0];
        sample1 = up[1];
        if (strcmp(c.mode, "add") == 0) {
            for (uint32_t k = 0; k < c.n; k++) {
                float expv = (float)(k + 1) * 0.75f;
                float err = fabsf(fp[k] - expv);
                if (err > max_err) max_err = err;
                if (!isfinite(fp[k]) || err > 1e-2f) {
                    if (!bad) first_bad_idx = k;
                    bad++;
                }
            }
        } else if (strcmp(c.mode, "write42") == 0) {
            for (uint32_t k = 0; k < c.n; k++) {
                if (up[k] != 42u) {
                    if (!bad) first_bad_idx = k;
                    bad++;
                }
            }
        } else if (strcmp(c.mode, "u32") == 0) {
            for (uint32_t k = 0; k < c.n; k++) {
                uint32_t expv = (k + 1u) * 3u;
                if (up[k] != expv) {
                    if (!bad) first_bad_idx = k;
                    bad++;
                }
            }
        }
        pfn_vkUnmapMemory(dev, m);
    }

    printf("RESULT ok=%d bad=%d max_err=%.6f first_bad=%u s0=0x%08x s1=0x%08x pipe_ms=%.2f run_ms=%.2f dev=%s\n",
           bad == 0 ? 1 : 0, bad, max_err, first_bad_idx, sample0, sample1,
           t_pipe_ms, t_run_ms, props.deviceName);

    if (fence) pfn_vkDestroyFence(dev, fence, NULL);
    if (tl_sem) pfn_vkDestroySemaphore(dev, tl_sem, NULL);
    pfn_vkDestroyCommandPool(dev, cmdp, NULL);
    if (dp) pfn_vkDestroyDescriptorPool(dev, dp, NULL);
    pfn_vkDestroyPipeline(dev, pipe, NULL);
    pfn_vkDestroyPipelineLayout(dev, pl, NULL);
    pfn_vkDestroyDescriptorSetLayout(dev, dsl, NULL);
    pfn_vkDestroyShaderModule(dev, sm, NULL);
    for (uint32_t i = 0; i < c.nbufs && i < 3; i++) {
        pfn_vkDestroyBuffer(dev, bufs[i], NULL);
        pfn_vkFreeMemory(dev, mems[i], NULL);
        if (stag[i]) pfn_vkDestroyBuffer(dev, stag[i], NULL);
        if (smems[i]) pfn_vkFreeMemory(dev, smems[i], NULL);
    }
    pfn_vkDestroyDevice(dev, NULL);
    pfn_vkDestroyInstance(inst, NULL);
    free(spv);
    return bad == 0 ? 0 : 1;
}
