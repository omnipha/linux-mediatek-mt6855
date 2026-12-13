#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Minimal EGL / GLES2 / Android Vulkan HAL definitions (zero external header deps) */
typedef int32_t EGLint;
typedef unsigned int EGLBoolean;
typedef unsigned int EGLenum;
typedef void *EGLConfig;
typedef void *EGLContext;
typedef void *EGLDisplay;
typedef void *EGLSurface;
typedef void *EGLNativeDisplayType;

#define EGL_DEFAULT_DISPLAY     ((EGLNativeDisplayType)0)
#define EGL_NO_DISPLAY          ((EGLDisplay)0)
#define EGL_NO_CONTEXT          ((EGLContext)0)
#define EGL_NO_SURFACE          ((EGLSurface)0)
#define EGL_FALSE               0
#define EGL_TRUE                1
#define EGL_VENDOR              0x3053
#define EGL_VERSION             0x3054
#define EGL_EXTENSIONS          0x3055
#define EGL_CLIENT_APIS         0x308D
#define EGL_SURFACE_TYPE        0x3033
#define EGL_PBUFFER_BIT         0x0001
#define EGL_RED_SIZE            0x3024
#define EGL_GREEN_SIZE          0x3023
#define EGL_BLUE_SIZE           0x3022
#define EGL_ALPHA_SIZE          0x3021
#define EGL_DEPTH_SIZE          0x3025
#define EGL_RENDERABLE_TYPE     0x3040
#define EGL_OPENGL_ES2_BIT      0x0004
#define EGL_OPENGL_ES3_BIT      0x0040
#define EGL_NONE                0x3038
#define EGL_WIDTH               0x3057
#define EGL_HEIGHT              0x3056
#define EGL_CONTEXT_CLIENT_VERSION 0x3098
#define EGL_OPENGL_ES_API       0x30A0

typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef unsigned char GLubyte;
typedef unsigned int GLbitfield;

#define GL_VENDOR                   0x1F00
#define GL_RENDERER                 0x1F01
#define GL_VERSION                  0x1F02
#define GL_EXTENSIONS               0x1F03
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_COLOR_BUFFER_BIT         0x00004000
#define GL_TRIANGLES                0x0004
#define GL_FLOAT                    0x1406
#define GL_UNSIGNED_BYTE            0x1401
#define GL_RGBA                     0x1908
#define GL_VERTEX_SHADER            0x8B31
#define GL_FRAGMENT_SHADER          0x8B30
#define GL_COMPILE_STATUS           0x8B81
#define GL_LINK_STATUS              0x8B82

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static int run_gles_test(const char *root, const char *out_ppm, int bench_frames) {
    char p_egl[512], p_gles[512];
    snprintf(p_egl, sizeof(p_egl), "%s/egl/libEGL_mtk.so", root);
    snprintf(p_gles, sizeof(p_gles), "%s/egl/libGLESv2_mtk.so", root);

    fprintf(stderr, "[1] dlopen %s ...\n", p_egl);
    void *h_egl = dlopen(p_egl, RTLD_NOW | RTLD_DEEPBIND);
    if (!h_egl) {
        fprintf(stderr, "FAIL dlopen libEGL_mtk.so: %s\n", dlerror());
        return 1;
    }
    fprintf(stderr, "[2] dlopen %s ...\n", p_gles);
    void *h_gl = dlopen(p_gles, RTLD_NOW | RTLD_DEEPBIND);
    if (!h_gl) {
        fprintf(stderr, "FAIL dlopen libGLESv2_mtk.so: %s\n", dlerror());
        return 1;
    }

    EGLDisplay (*p_eglGetDisplay)(EGLNativeDisplayType) = dlsym(h_egl, "eglGetDisplay");
    EGLBoolean (*p_eglInitialize)(EGLDisplay, EGLint *, EGLint *) = dlsym(h_egl, "eglInitialize");
    const char *(*p_eglQueryString)(EGLDisplay, EGLint) = dlsym(h_egl, "eglQueryString");
    EGLBoolean (*p_eglBindAPI)(EGLenum) = dlsym(h_egl, "eglBindAPI");
    EGLBoolean (*p_eglChooseConfig)(EGLDisplay, const EGLint *, EGLConfig *, EGLint, EGLint *) = dlsym(h_egl, "eglChooseConfig");
    EGLSurface (*p_eglCreatePbufferSurface)(EGLDisplay, EGLConfig, const EGLint *) = dlsym(h_egl, "eglCreatePbufferSurface");
    EGLContext (*p_eglCreateContext)(EGLDisplay, EGLConfig, EGLContext, const EGLint *) = dlsym(h_egl, "eglCreateContext");
    EGLBoolean (*p_eglMakeCurrent)(EGLDisplay, EGLSurface, EGLSurface, EGLContext) = dlsym(h_egl, "eglMakeCurrent");
    EGLint (*p_eglGetError)(void) = dlsym(h_egl, "eglGetError");
    EGLBoolean (*p_eglDestroyContext)(EGLDisplay, EGLContext) = dlsym(h_egl, "eglDestroyContext");
    EGLBoolean (*p_eglDestroySurface)(EGLDisplay, EGLSurface) = dlsym(h_egl, "eglDestroySurface");
    EGLBoolean (*p_eglTerminate)(EGLDisplay) = dlsym(h_egl, "eglTerminate");

    const GLubyte *(*p_glGetString)(GLenum) = dlsym(h_gl, "glGetString");
    void (*p_glViewport)(GLint, GLint, GLsizei, GLsizei) = dlsym(h_gl, "glViewport");
    void (*p_glClearColor)(GLfloat, GLfloat, GLfloat, GLfloat) = dlsym(h_gl, "glClearColor");
    void (*p_glClear)(GLbitfield) = dlsym(h_gl, "glClear");
    GLuint (*p_glCreateShader)(GLenum) = dlsym(h_gl, "glCreateShader");
    void (*p_glShaderSource)(GLuint, GLsizei, const char *const *, const GLint *) = dlsym(h_gl, "glShaderSource");
    void (*p_glCompileShader)(GLuint) = dlsym(h_gl, "glCompileShader");
    void (*p_glGetShaderiv)(GLuint, GLenum, GLint *) = dlsym(h_gl, "glGetShaderiv");
    void (*p_glGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *) = dlsym(h_gl, "glGetShaderInfoLog");
    GLuint (*p_glCreateProgram)(void) = dlsym(h_gl, "glCreateProgram");
    void (*p_glAttachShader)(GLuint, GLuint) = dlsym(h_gl, "glAttachShader");
    void (*p_glBindAttribLocation)(GLuint, GLuint, const char *) = dlsym(h_gl, "glBindAttribLocation");
    void (*p_glLinkProgram)(GLuint) = dlsym(h_gl, "glLinkProgram");
    void (*p_glGetProgramiv)(GLuint, GLenum, GLint *) = dlsym(h_gl, "glGetProgramiv");
    void (*p_glUseProgram)(GLuint) = dlsym(h_gl, "glUseProgram");
    GLint (*p_glGetUniformLocation)(GLuint, const char *) = dlsym(h_gl, "glGetUniformLocation");
    void (*p_glUniform1f)(GLint, GLfloat) = dlsym(h_gl, "glUniform1f");
    void (*p_glVertexAttribPointer)(GLuint, GLint, GLenum, unsigned char, GLsizei, const void *) = dlsym(h_gl, "glVertexAttribPointer");
    void (*p_glEnableVertexAttribArray)(GLuint) = dlsym(h_gl, "glEnableVertexAttribArray");
    void (*p_glDrawArrays)(GLenum, GLint, GLsizei) = dlsym(h_gl, "glDrawArrays");
    void (*p_glFinish)(void) = dlsym(h_gl, "glFinish");
    void (*p_glReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = dlsym(h_gl, "glReadPixels");
    GLenum (*p_glGetError)(void) = dlsym(h_gl, "glGetError");

    EGLDisplay dpy = p_eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (dpy == EGL_NO_DISPLAY) {
        fprintf(stderr, "FAIL eglGetDisplay: 0x%x\n", p_eglGetError());
        return 2;
    }
    EGLint maj = 0, min = 0;
    if (!p_eglInitialize(dpy, &maj, &min)) {
        fprintf(stderr, "FAIL eglInitialize: 0x%x\n", p_eglGetError());
        return 3;
    }

    printf("=== EGL INFO (PowerVR DDK 1.15@6133110 on MT6855) ===\n");
    printf("EGL_VERSION:     %d.%d (%s)\n", maj, min, p_eglQueryString(dpy, EGL_VERSION));
    printf("EGL_VENDOR:      %s\n", p_eglQueryString(dpy, EGL_VENDOR));
    printf("EGL_CLIENT_APIS: %s\n", p_eglQueryString(dpy, EGL_CLIENT_APIS));
    printf("EGL_EXTENSIONS:  %s\n", p_eglQueryString(dpy, EGL_EXTENSIONS));

    p_eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint cfg_attr[] = {
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 24,
        EGL_NONE
    };
    EGLConfig cfg = NULL;
    EGLint ncfg = 0;
    if (!p_eglChooseConfig(dpy, cfg_attr, &cfg, 1, &ncfg) || ncfg < 1) {
        fprintf(stderr, "FAIL eglChooseConfig: ncfg=%d err=0x%x\n", ncfg, p_eglGetError());
        return 4;
    }
    printf("Matched EGL configs: %d\n", ncfg);

    const int W = 800, H = 800;
    const EGLint pb_attr[] = { EGL_WIDTH, W, EGL_HEIGHT, H, EGL_NONE };
    EGLSurface surf = p_eglCreatePbufferSurface(dpy, cfg, pb_attr);
    if (surf == EGL_NO_SURFACE) {
        fprintf(stderr, "FAIL eglCreatePbufferSurface: 0x%x\n", p_eglGetError());
        return 5;
    }

    const EGLint ctx_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext ctx = p_eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx_attr);
    if (ctx == EGL_NO_CONTEXT) {
        const EGLint ctx2_attr[] = { EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE };
        ctx = p_eglCreateContext(dpy, cfg, EGL_NO_CONTEXT, ctx2_attr);
    }
    if (ctx == EGL_NO_CONTEXT) {
        fprintf(stderr, "FAIL eglCreateContext: 0x%x\n", p_eglGetError());
        return 6;
    }
    if (!p_eglMakeCurrent(dpy, surf, surf, ctx)) {
        fprintf(stderr, "FAIL eglMakeCurrent: 0x%x\n", p_eglGetError());
        return 7;
    }

    printf("\n=== GLES INFO ===\n");
    printf("GL_VENDOR:                   %s\n", p_glGetString(GL_VENDOR));
    printf("GL_RENDERER:                 %s\n", p_glGetString(GL_RENDERER));
    printf("GL_VERSION:                  %s\n", p_glGetString(GL_VERSION));
    printf("GL_SHADING_LANGUAGE_VERSION: %s\n", p_glGetString(GL_SHADING_LANGUAGE_VERSION));

    const char *vs_src =
        "attribute vec2 aPos;\n"
        "attribute vec3 aCol;\n"
        "uniform float uAngle;\n"
        "varying vec3 vCol;\n"
        "void main() {\n"
        "  float c = cos(uAngle), s = sin(uAngle);\n"
        "  vec2 p = vec2(aPos.x * c - aPos.y * s, aPos.x * s + aPos.y * c);\n"
        "  gl_Position = vec4(p, 0.0, 1.0);\n"
        "  vCol = aCol;\n"
        "}\n";
    const char *fs_src =
        "precision mediump float;\n"
        "varying vec3 vCol;\n"
        "void main() {\n"
        "  gl_FragColor = vec4(vCol, 1.0);\n"
        "}\n";

    GLuint vs = p_glCreateShader(GL_VERTEX_SHADER);
    p_glShaderSource(vs, 1, &vs_src, NULL);
    p_glCompileShader(vs);
    GLint ok = 0;
    p_glGetShaderiv(vs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]; p_glGetShaderInfoLog(vs, sizeof(log), NULL, log);
        fprintf(stderr, "FAIL VS compile: %s\n", log);
        return 8;
    }
    GLuint fs = p_glCreateShader(GL_FRAGMENT_SHADER);
    p_glShaderSource(fs, 1, &fs_src, NULL);
    p_glCompileShader(fs);
    p_glGetShaderiv(fs, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512]; p_glGetShaderInfoLog(fs, sizeof(log), NULL, log);
        fprintf(stderr, "FAIL FS compile: %s\n", log);
        return 9;
    }
    GLuint prog = p_glCreateProgram();
    p_glAttachShader(prog, vs);
    p_glAttachShader(prog, fs);
    p_glBindAttribLocation(prog, 0, "aPos");
    p_glBindAttribLocation(prog, 1, "aCol");
    p_glLinkProgram(prog);
    p_glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        fprintf(stderr, "FAIL program link\n");
        return 10;
    }
    p_glUseProgram(prog);
    GLint u_angle = p_glGetUniformLocation(prog, "uAngle");

    static const GLfloat verts[] = {
         0.0f,  0.78f,   1.0f, 0.15f, 0.15f,
        -0.75f, -0.58f,  0.15f, 1.0f, 0.25f,
         0.75f, -0.58f,  0.15f, 0.35f, 1.0f,
    };
    p_glViewport(0, 0, W, H);
    p_glEnableVertexAttribArray(0);
    p_glEnableVertexAttribArray(1);
    p_glVertexAttribPointer(0, 2, GL_FLOAT, 0, 5 * sizeof(GLfloat), verts);
    p_glVertexAttribPointer(1, 3, GL_FLOAT, 0, 5 * sizeof(GLfloat), verts + 2);

    /* Warmup + single verified frame */
    p_glClearColor(0.08f, 0.12f, 0.24f, 1.0f);
    p_glClear(GL_COLOR_BUFFER_BIT);
    p_glUniform1f(u_angle, 0.0f);
    p_glDrawArrays(GL_TRIANGLES, 0, 3);
    p_glFinish();

    GLenum err = p_glGetError();
    printf("First frame glFinish() complete, glGetError=0x%x\n", err);

    uint8_t *px = calloc(W * H, 4);
    p_glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px);

    /* Sample corner (background), center (triangle interior), top vertex, bottom-left, bottom-right */
    int pts[5][2] = { {10, 10}, {W/2, H/2}, {W/2, (int)(H*0.85)}, {(int)(W*0.18), (int)(H*0.24)}, {(int)(W*0.82), (int)(H*0.24)} };
    const char *names[5] = { "bg(10,10)", "center", "top(red)", "bot-left(green)", "bot-right(blue)" };
    for (int i = 0; i < 5; i++) {
        uint8_t *q = px + (pts[i][1] * W + pts[i][0]) * 4;
        printf("  pixel %-16s = RGBA(%3u, %3u, %3u, %3u)\n", names[i], q[0], q[1], q[2], q[3]);
    }

    if (out_ppm) {
        FILE *fp = fopen(out_ppm, "wb");
        if (fp) {
            fprintf(fp, "P6\n%d %d\n255\n", W, H);
            for (int y = H - 1; y >= 0; y--) {
                for (int x = 0; x < W; x++) {
                    uint8_t *q = px + (y * W + x) * 4;
                    fwrite(q, 1, 3, fp);
                }
            }
            fclose(fp);
            printf("Wrote rendered GPU frame to %s (%dx%d)\n", out_ppm, W, H);
        }
    }
    free(px);

    if (bench_frames > 0) {
        double t0 = now_sec();
        for (int f = 0; f < bench_frames; f++) {
            p_glClear(GL_COLOR_BUFFER_BIT);
            p_glUniform1f(u_angle, f * 0.03f);
            p_glDrawArrays(GL_TRIANGLES, 0, 3);
            p_glFinish();
        }
        double dt = now_sec() - t0;
        printf("GPU Benchmark: %d frames (%dx%d, glFinish each) in %.3f s = %.1f FPS\n",
               bench_frames, W, H, dt, bench_frames / dt);
    }

    p_eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (p_eglDestroyContext) p_eglDestroyContext(dpy, ctx);
    if (p_eglDestroySurface) p_eglDestroySurface(dpy, surf);
    p_eglTerminate(dpy);
    return 0;
}

/* Android Vulkan HAL structures */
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

static int run_vulkan_test(const char *root) {
    char p_vk[512];
    snprintf(p_vk, sizeof(p_vk), "%s/hw/vulkan.mtk.so", root);
    fprintf(stderr, "\n[VK] dlopen %s ...\n", p_vk);
    void *h = dlopen(p_vk, RTLD_NOW | RTLD_DEEPBIND);
    if (!h) {
        fprintf(stderr, "[VK] FAIL dlopen: %s\n", dlerror());
        return 1;
    }
    struct hw_module_t *mod = dlsym(h, "HMI");
    if (!mod) {
        fprintf(stderr, "[VK] FAIL dlsym(HMI)\n");
        return 2;
    }
    printf("\n=== VULKAN HAL INFO (%s) ===\n", p_vk);
    printf("HMI id=%s name=%s author=%s\n",
           mod->id ? mod->id : "?", mod->name ? mod->name : "?", mod->author ? mod->author : "?");

    struct hwvulkan_device_t *dev = NULL;
    int rc = mod->methods->open(mod, "vk0", (void **)&dev);
    if (rc != 0 || !dev) {
        fprintf(stderr, "[VK] FAIL open(vk0): rc=%d\n", rc);
        return 3;
    }

    /* VkInstanceCreateInfo */
    struct {
        uint32_t sType; uint32_t pad; const void *pNext; uint32_t flags; uint32_t pad2;
        const void *pAppInfo; uint32_t enabledLayerCount; uint32_t pad3; const char *const *ppLayers;
        uint32_t enabledExtCount; uint32_t pad4; const char *const *ppExts;
    } ici;
    memset(&ici, 0, sizeof(ici));
    ici.sType = 1; /* VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO */

    void *inst = NULL;
    int vkr = dev->CreateInstance(&ici, NULL, &inst);
    printf("vkCreateInstance: result=%d inst=%p\n", vkr, inst);
    if (vkr != 0 || !inst) return 4;

    int (*p_enum)(void *, uint32_t *, void **) = dev->GetInstanceProcAddr(inst, "vkEnumeratePhysicalDevices");
    void (*p_props)(void *, void *) = dev->GetInstanceProcAddr(inst, "vkGetPhysicalDeviceProperties");
    void (*p_destroy)(void *, const void *) = dev->GetInstanceProcAddr(inst, "vkDestroyInstance");

    uint32_t n = 0;
    vkr = p_enum(inst, &n, NULL);
    printf("vkEnumeratePhysicalDevices: result=%d count=%u\n", vkr, n);
    if (vkr == 0 && n > 0) {
        void *phys[4] = {0};
        if (n > 4) n = 4;
        p_enum(inst, &n, phys);
        for (uint32_t i = 0; i < n; i++) {
            struct {
                uint32_t apiVersion;
                uint32_t driverVersion;
                uint32_t vendorID;
                uint32_t deviceID;
                uint32_t deviceType;
                char deviceName[256];
                uint8_t pipelineCacheUUID[16];
                uint8_t rest[1024];
            } props;
            memset(&props, 0, sizeof(props));
            p_props(phys[i], &props);
            printf("  GPU[%u]: %s (vendor=0x%04x device=0x%08x type=%u api=%u.%u.%u drv=0x%x)\n",
                   i, props.deviceName, props.vendorID, props.deviceID, props.deviceType,
                   (props.apiVersion >> 22) & 0x3ff, (props.apiVersion >> 12) & 0x3ff,
                   props.apiVersion & 0xfff, props.driverVersion);
        }
    }
    if (p_destroy) p_destroy(inst, NULL);
    return 0;
}

int main(int argc, char **argv) {
    const char *root = getenv("PVR_DDK_ROOT");
    if (!root) root = "/opt/pvr-ddk-1.15";
    const char *out_ppm = (argc > 1) ? argv[1] : "/tmp/pvr_triangle.ppm";
    int bench = (argc > 2) ? atoi(argv[2]) : 120;

    int rc1 = run_gles_test(root, out_ppm, bench);
    int rc2 = run_vulkan_test(root);
    printf("\nSUMMARY: gles_rc=%d vulkan_rc=%d\n", rc1, rc2);
    return (rc1 != 0) ? rc1 : rc2;
}
