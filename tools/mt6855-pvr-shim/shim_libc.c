#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "gen_libc_tramp.h"

/* Real glibc function pointers for custom wrappers */
static int *(*real_errno_location)(void);
static char *(*real_strerror_r)(int, char *, size_t);
static int (*real_open)(const char *, int, ...);
static ssize_t (*real_read)(int, void *, size_t);
static ssize_t (*real_write)(int, const void *, size_t);
static off_t (*real_lseek)(int, off_t, int);
static long (*real_sysconf)(int);
static void *(*real_calloc)(size_t, size_t);
static void (*real_free)(void *);
static int (*real_pthread_mutex_init)(pthread_mutex_t *, const pthread_mutexattr_t *);
static int (*real_pthread_mutex_destroy)(pthread_mutex_t *);
static int (*real_pthread_mutex_lock)(pthread_mutex_t *);
static int (*real_pthread_mutex_trylock)(pthread_mutex_t *);
static int (*real_pthread_mutex_unlock)(pthread_mutex_t *);
static int (*real_pthread_mutexattr_init)(pthread_mutexattr_t *);
static int (*real_pthread_mutexattr_destroy)(pthread_mutexattr_t *);
static int (*real_pthread_mutexattr_settype)(pthread_mutexattr_t *, int);
static int (*real_pthread_cond_init)(pthread_cond_t *, const pthread_condattr_t *);
static int (*real_pthread_cond_destroy)(pthread_cond_t *);
static int (*real_pthread_cond_wait)(pthread_cond_t *, pthread_mutex_t *);
static int (*real_pthread_cond_timedwait)(pthread_cond_t *, pthread_mutex_t *, const struct timespec *);
static int (*real_pthread_cond_signal)(pthread_cond_t *);
static int (*real_pthread_cond_broadcast)(pthread_cond_t *);
static int (*real_pthread_rwlock_init)(pthread_rwlock_t *, const pthread_rwlockattr_t *);
static int (*real_pthread_rwlock_destroy)(pthread_rwlock_t *);
static int (*real_pthread_rwlock_rdlock)(pthread_rwlock_t *);
static int (*real_pthread_rwlock_wrlock)(pthread_rwlock_t *);
static int (*real_pthread_rwlock_unlock)(pthread_rwlock_t *);
static int (*real_pthread_create)(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
static int (*real_sigaction)(int, const struct sigaction *, struct sigaction *);
static int (*real_pthread_sigmask)(int, const sigset_t *, sigset_t *);
static locale_t (*real_newlocale)(int, const char *, locale_t);
static int (*real_vsnprintf)(char *, size_t, const char *, va_list);
static int (*real_vsprintf)(char *, const char *, va_list);
static int (*real_fprintf)(FILE *, const char *, ...);
static void (*real_abort)(void);

/* Exported globals matching Bionic libc.so */
FILE *stdin;
FILE *stdout;
FILE *stderr;
char **environ;

static pthread_mutex_t g_shim_init_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_shim_debug = 0;

static void missing_sym_trap(void) {
    if (real_fprintf && stderr)
        real_fprintf(stderr, "[pvr-shim] FATAL: called unresolved libc trampoline!\n");
    if (real_abort) real_abort();
    _exit(127);
}

static int is_interposable_alloc(int (*cmp_fn)(const char *, const char *), const char *name) {
    return cmp_fn(name, "malloc") == 0 ||
           cmp_fn(name, "calloc") == 0 ||
           cmp_fn(name, "realloc") == 0 ||
           cmp_fn(name, "free") == 0 ||
           cmp_fn(name, "aligned_alloc") == 0 ||
           cmp_fn(name, "mallinfo") == 0;
}

__attribute__((constructor(101)))
static void init_bionic_libc_shim(void) {
    void *h_main = dlopen(NULL, RTLD_LAZY | RTLD_NOLOAD);
    if (!h_main) h_main = dlopen(NULL, RTLD_LAZY);
    void *h_libc = dlopen("libc.so.6", RTLD_LAZY | RTLD_NOLOAD);
    if (!h_libc) h_libc = dlopen("libc.so.6", RTLD_LAZY | RTLD_GLOBAL);
    void *h_libm = dlopen("libm.so.6", RTLD_LAZY | RTLD_GLOBAL);
    void *h_libgcc = dlopen("libgcc_s.so.1", RTLD_LAZY | RTLD_GLOBAL);
    void *libs[3] = { h_libc, h_libm, h_libgcc };
    int (*real_strcmp)(const char *, const char *) = dlsym(h_libc, "strcmp");
    Dl_info self_info;
    int have_self = dladdr((void *)init_bionic_libc_shim, &self_info);

    FILE **p_stdin = (FILE **)dlsym(h_libc, "stdin");
    FILE **p_stdout = (FILE **)dlsym(h_libc, "stdout");
    FILE **p_stderr = (FILE **)dlsym(h_libc, "stderr");
    char ***p_environ = (char ***)dlsym(h_libc, "environ");
    if (p_stdin) stdin = *p_stdin;
    if (p_stdout) stdout = *p_stdout;
    if (p_stderr) stderr = *p_stderr;
    if (p_environ) environ = *p_environ;

    char *(*real_getenv)(const char *) = dlsym(h_libc, "getenv");
    if (real_getenv && real_getenv("PVR_SHIM_DEBUG"))
        g_shim_debug = 1;

    real_errno_location = dlsym(h_libc, "__errno_location");
    real_strerror_r = dlsym(h_libc, "strerror_r");
    real_open = dlsym(h_libc, "open");
    real_read = dlsym(h_libc, "read");
    real_write = dlsym(h_libc, "write");
    real_lseek = dlsym(h_libc, "lseek");
    real_sysconf = dlsym(h_libc, "sysconf");
    real_calloc = dlsym(h_libc, "calloc");
    real_free = dlsym(h_libc, "free");
    real_pthread_mutex_init = dlsym(h_libc, "pthread_mutex_init");
    real_pthread_mutex_destroy = dlsym(h_libc, "pthread_mutex_destroy");
    real_pthread_mutex_lock = dlsym(h_libc, "pthread_mutex_lock");
    real_pthread_mutex_trylock = dlsym(h_libc, "pthread_mutex_trylock");
    real_pthread_mutex_unlock = dlsym(h_libc, "pthread_mutex_unlock");
    real_pthread_mutexattr_init = dlsym(h_libc, "pthread_mutexattr_init");
    real_pthread_mutexattr_destroy = dlsym(h_libc, "pthread_mutexattr_destroy");
    real_pthread_mutexattr_settype = dlsym(h_libc, "pthread_mutexattr_settype");
    real_pthread_cond_init = dlsym(h_libc, "pthread_cond_init");
    real_pthread_cond_destroy = dlsym(h_libc, "pthread_cond_destroy");
    real_pthread_cond_wait = dlsym(h_libc, "pthread_cond_wait");
    real_pthread_cond_timedwait = dlsym(h_libc, "pthread_cond_timedwait");
    real_pthread_cond_signal = dlsym(h_libc, "pthread_cond_signal");
    real_pthread_cond_broadcast = dlsym(h_libc, "pthread_cond_broadcast");
    real_pthread_rwlock_init = dlsym(h_libc, "pthread_rwlock_init");
    real_pthread_rwlock_destroy = dlsym(h_libc, "pthread_rwlock_destroy");
    real_pthread_rwlock_rdlock = dlsym(h_libc, "pthread_rwlock_rdlock");
    real_pthread_rwlock_wrlock = dlsym(h_libc, "pthread_rwlock_wrlock");
    real_pthread_rwlock_unlock = dlsym(h_libc, "pthread_rwlock_unlock");
    real_pthread_create = dlsym(h_libc, "pthread_create");
    real_sigaction = dlsym(h_libc, "sigaction");
    real_pthread_sigmask = dlsym(h_libc, "pthread_sigmask");
    real_newlocale = dlsym(h_libc, "newlocale");
    real_vsnprintf = dlsym(h_libc, "vsnprintf");
    real_vsprintf = dlsym(h_libc, "vsprintf");
    real_fprintf = dlsym(h_libc, "fprintf");
    real_abort = dlsym(h_libc, "abort");

    for (int i = 0; i < BIONIC_LIBC_TRAMP_COUNT; i++) {
        void *p = NULL;
        /*
         * Honor process-wide allocator interposition (e.g. Chromium
         * PartitionAlloc, jemalloc, ASan) so allocations made by glibc
         * internals (strdup/vasprintf/realpath) and Bionic blobs share one heap.
         */
        if (bionic_libc_tramp_desc[i].lib == 0 && real_strcmp && h_main &&
            is_interposable_alloc(real_strcmp, bionic_libc_tramp_desc[i].name)) {
            void *gp = dlsym(h_main, bionic_libc_tramp_desc[i].name);
            if (gp) {
                Dl_info sym_info;
                if (have_self && dladdr(gp, &sym_info) &&
                    sym_info.dli_fbase != self_info.dli_fbase) {
                    p = gp;
                }
            }
        }
        if (!p)
            p = dlsym(libs[bionic_libc_tramp_desc[i].lib], bionic_libc_tramp_desc[i].name);
        if (!p && bionic_libc_tramp_desc[i].lib == 0)
            p = dlsym(h_libm, bionic_libc_tramp_desc[i].name);
        if (!p) {
            if (g_shim_debug && real_fprintf && stderr)
                real_fprintf(stderr, "[pvr-shim] WARN: unresolved %s\n", bionic_libc_tramp_desc[i].name);
            p = (void *)missing_sym_trap;
        }
        bionic_libc_fn_table[i] = p;
    }
}

/* ---- Bionic errno / fortify / helpers ---- */
int *__errno(void) { return real_errno_location(); }
char *__gnu_strerror_r(int errnum, char *buf, size_t n) { return real_strerror_r(errnum, buf, n); }
int __open_2(const char *path, int flags) { return real_open(path, flags, 0); }
void *__memcpy_chk(void *d, const void *s, size_t n, size_t dn) { (void)dn; return memcpy(d, s, n); }
void *__memset_chk(void *d, int c, size_t n, size_t dn) { (void)dn; return memset(d, c, n); }
char *__strcpy_chk(char *d, const char *s, size_t dn) { (void)dn; return strcpy(d, s); }
char *__strncpy_chk(char *d, const char *s, size_t n, size_t dn) { (void)dn; return strncpy(d, s, n); }
char *__strncpy_chk2(char *d, const char *s, size_t n, size_t dn, size_t sn) { (void)dn; (void)sn; return strncpy(d, s, n); }
size_t __strlcpy_chk(char *d, const char *s, size_t n, size_t dn) {
    (void)dn;
    size_t len = strlen(s);
    if (n > 0) {
        size_t cp = len < n - 1 ? len : n - 1;
        memcpy(d, s, cp);
        d[cp] = '\0';
    }
    return len;
}
size_t __strlen_chk(const char *s, size_t sn) { (void)sn; return strlen(s); }
char *__strchr_chk(const char *s, int c, size_t sn) { (void)sn; return (char *)strchr(s, c); }
char *__strrchr_chk(const char *s, int c, size_t sn) { (void)sn; return (char *)strrchr(s, c); }
ssize_t __read_chk(int fd, void *buf, size_t cnt, size_t bn) { (void)bn; return real_read(fd, buf, cnt); }
ssize_t __write_chk(int fd, const void *buf, size_t cnt, size_t bn) { (void)bn; return real_write(fd, buf, cnt); }
int __vsnprintf_chk(char *s, size_t maxlen, int flag, size_t slen, const char *fmt, va_list ap) {
    (void)flag; (void)slen; return real_vsnprintf(s, maxlen, fmt, ap);
}
int __vsprintf_chk(char *s, int flag, size_t slen, const char *fmt, va_list ap) {
    (void)flag; (void)slen; return real_vsprintf(s, fmt, ap);
}
void __assert2(const char *file, int line, const char *func, const char *expr) {
    if (real_fprintf && stderr)
        real_fprintf(stderr, "[pvr-shim] ASSERT FAILED %s:%d %s: %s\n", file, line, func, expr);
    real_abort();
}
void android_set_abort_message(const char *msg) {
    if (real_fprintf && stderr && msg)
        real_fprintf(stderr, "[pvr-shim] abort msg: %s\n", msg);
}
int __system_property_get(const char *name, char *value) {
    if (value) value[0] = '\0';
    if (g_shim_debug && real_fprintf && stderr)
        real_fprintf(stderr, "[pvr-shim] prop_get(%s)\n", name ? name : "NULL");
    return 0;
}
off_t lseek64(int fd, off_t off, int whence) { return real_lseek(fd, off, whence); }

/* ---- Bionic sysconf mapping (CRITICAL: Bionic _SC_* != glibc _SC_*) ---- */
long sysconf(int name) {
    int mapped = name;
    switch (name) {
        case 6:  mapped = _SC_CLK_TCK; break;
        case 11: mapped = _SC_OPEN_MAX; break;
        case 39: /* Bionic _SC_PAGESIZE */
        case 40: /* Bionic _SC_PAGE_SIZE */
            mapped = _SC_PAGESIZE; break;
        case 96: mapped = _SC_NPROCESSORS_CONF; break;
        case 97: mapped = _SC_NPROCESSORS_ONLN; break;
        case 98: mapped = _SC_PHYS_PAGES; break;
        case 99: mapped = _SC_AVPHYS_PAGES; break;
        default: break;
    }
    return real_sysconf(mapped);
}

/* ---- Bionic pthread wrappers (4-byte aligned! 40B mutex, 48B cond, 56B rwlock) ---- */
#define SHIM_MUTEX_MAGIC  0x5056524dU
#define SHIM_COND_MAGIC   0x50565243U
#define SHIM_RWLOCK_MAGIC 0x50565252U

struct bionic_sync_box {
    uint32_t init_word;   /* Bionic static initializer at offset 0: 0, 0x4000, 0x8000 */
    uint32_t magic;       /* 4-byte aligned -> safe for AArch64 ldar/stlr (32-bit)! */
    uint32_t ptr_lo;
    uint32_t ptr_hi;
};

static inline void box_set_ptr(struct bionic_sync_box *b, void *p) {
    uintptr_t v = (uintptr_t)p;
    b->ptr_lo = (uint32_t)(v & 0xffffffffU);
    b->ptr_hi = (uint32_t)(v >> 32);
}

static inline void *box_get_ptr(const struct bionic_sync_box *b) {
    uintptr_t v = ((uintptr_t)b->ptr_hi << 32) | (uintptr_t)b->ptr_lo;
    return (void *)v;
}

static pthread_mutex_t *get_real_mutex(void *bm) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)bm;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_MUTEX_MAGIC)
        return (pthread_mutex_t *)box_get_ptr(b);
    real_pthread_mutex_lock(&g_shim_init_lock);
    if (b->magic != SHIM_MUTEX_MAGIC) {
        pthread_mutex_t *m = real_calloc(1, sizeof(*m));
        pthread_mutexattr_t a;
        real_pthread_mutexattr_init(&a);
        uint32_t st = b->init_word & 0xc000;
        if (st == 0x4000) real_pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
        else if (st == 0x8000) real_pthread_mutexattr_settype(&a, PTHREAD_MUTEX_ERRORCHECK);
        real_pthread_mutex_init(m, &a);
        real_pthread_mutexattr_destroy(&a);
        box_set_ptr(b, m);
        __atomic_store_n(&b->magic, SHIM_MUTEX_MAGIC, __ATOMIC_RELEASE);
    }
    real_pthread_mutex_unlock(&g_shim_init_lock);
    return (pthread_mutex_t *)box_get_ptr(b);
}

int pthread_mutexattr_init(pthread_mutexattr_t *attr) {
    *(long *)attr = PTHREAD_MUTEX_NORMAL;
    return 0;
}
int pthread_mutexattr_destroy(pthread_mutexattr_t *attr) { (void)attr; return 0; }
int pthread_mutexattr_settype(pthread_mutexattr_t *attr, int type) {
    *(long *)attr = type;
    return 0;
}
int pthread_mutex_init(pthread_mutex_t *bm, const pthread_mutexattr_t *attr) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)bm;
    pthread_mutex_t *m = real_calloc(1, sizeof(*m));
    pthread_mutexattr_t ga;
    real_pthread_mutexattr_init(&ga);
    if (attr) {
        int t = (int)(*(const long *)attr);
        if (t == 1) real_pthread_mutexattr_settype(&ga, PTHREAD_MUTEX_RECURSIVE);
        else if (t == 2) real_pthread_mutexattr_settype(&ga, PTHREAD_MUTEX_ERRORCHECK);
    }
    int r = real_pthread_mutex_init(m, &ga);
    real_pthread_mutexattr_destroy(&ga);
    b->init_word = 0;
    box_set_ptr(b, m);
    __atomic_store_n(&b->magic, SHIM_MUTEX_MAGIC, __ATOMIC_RELEASE);
    return r;
}
int pthread_mutex_destroy(pthread_mutex_t *bm) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)bm;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_MUTEX_MAGIC) {
        pthread_mutex_t *m = (pthread_mutex_t *)box_get_ptr(b);
        if (m) {
            int r = real_pthread_mutex_destroy(m);
            real_free(m);
            box_set_ptr(b, NULL);
            b->magic = 0;
            return r;
        }
    }
    return 0;
}
int pthread_mutex_lock(pthread_mutex_t *bm) { return real_pthread_mutex_lock(get_real_mutex(bm)); }
int pthread_mutex_trylock(pthread_mutex_t *bm) { return real_pthread_mutex_trylock(get_real_mutex(bm)); }
int pthread_mutex_unlock(pthread_mutex_t *bm) { return real_pthread_mutex_unlock(get_real_mutex(bm)); }

static pthread_cond_t *get_real_cond(void *bc) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)bc;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_COND_MAGIC)
        return (pthread_cond_t *)box_get_ptr(b);
    real_pthread_mutex_lock(&g_shim_init_lock);
    if (b->magic != SHIM_COND_MAGIC) {
        pthread_cond_t *c = real_calloc(1, sizeof(*c));
        real_pthread_cond_init(c, NULL);
        box_set_ptr(b, c);
        __atomic_store_n(&b->magic, SHIM_COND_MAGIC, __ATOMIC_RELEASE);
    }
    real_pthread_mutex_unlock(&g_shim_init_lock);
    return (pthread_cond_t *)box_get_ptr(b);
}
int pthread_cond_init(pthread_cond_t *bc, const pthread_condattr_t *attr) {
    (void)attr;
    struct bionic_sync_box *b = (struct bionic_sync_box *)bc;
    pthread_cond_t *c = real_calloc(1, sizeof(*c));
    int r = real_pthread_cond_init(c, NULL);
    b->init_word = 0;
    box_set_ptr(b, c);
    __atomic_store_n(&b->magic, SHIM_COND_MAGIC, __ATOMIC_RELEASE);
    return r;
}
int pthread_cond_destroy(pthread_cond_t *bc) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)bc;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_COND_MAGIC) {
        pthread_cond_t *c = (pthread_cond_t *)box_get_ptr(b);
        if (c) {
            int r = real_pthread_cond_destroy(c);
            real_free(c);
            box_set_ptr(b, NULL);
            b->magic = 0;
            return r;
        }
    }
    return 0;
}
int pthread_cond_wait(pthread_cond_t *bc, pthread_mutex_t *bm) {
    return real_pthread_cond_wait(get_real_cond(bc), get_real_mutex(bm));
}
int pthread_cond_timedwait(pthread_cond_t *bc, pthread_mutex_t *bm, const struct timespec *ts) {
    return real_pthread_cond_timedwait(get_real_cond(bc), get_real_mutex(bm), ts);
}
int pthread_cond_signal(pthread_cond_t *bc) { return real_pthread_cond_signal(get_real_cond(bc)); }
int pthread_cond_broadcast(pthread_cond_t *bc) { return real_pthread_cond_broadcast(get_real_cond(bc)); }

static pthread_rwlock_t *get_real_rwlock(void *br) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)br;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_RWLOCK_MAGIC)
        return (pthread_rwlock_t *)box_get_ptr(b);
    real_pthread_mutex_lock(&g_shim_init_lock);
    if (b->magic != SHIM_RWLOCK_MAGIC) {
        pthread_rwlock_t *r = real_calloc(1, sizeof(*r));
        real_pthread_rwlock_init(r, NULL);
        box_set_ptr(b, r);
        __atomic_store_n(&b->magic, SHIM_RWLOCK_MAGIC, __ATOMIC_RELEASE);
    }
    real_pthread_mutex_unlock(&g_shim_init_lock);
    return (pthread_rwlock_t *)box_get_ptr(b);
}
int pthread_rwlock_init(pthread_rwlock_t *br, const pthread_rwlockattr_t *attr) {
    (void)attr;
    struct bionic_sync_box *b = (struct bionic_sync_box *)br;
    pthread_rwlock_t *r = real_calloc(1, sizeof(*r));
    int rc = real_pthread_rwlock_init(r, NULL);
    b->init_word = 0;
    box_set_ptr(b, r);
    __atomic_store_n(&b->magic, SHIM_RWLOCK_MAGIC, __ATOMIC_RELEASE);
    return rc;
}
int pthread_rwlock_destroy(pthread_rwlock_t *br) {
    struct bionic_sync_box *b = (struct bionic_sync_box *)br;
    if (__atomic_load_n(&b->magic, __ATOMIC_ACQUIRE) == SHIM_RWLOCK_MAGIC) {
        pthread_rwlock_t *r = (pthread_rwlock_t *)box_get_ptr(b);
        if (r) {
            int rc = real_pthread_rwlock_destroy(r);
            real_free(r);
            box_set_ptr(b, NULL);
            b->magic = 0;
            return rc;
        }
    }
    return 0;
}
int pthread_rwlock_rdlock(pthread_rwlock_t *br) { return real_pthread_rwlock_rdlock(get_real_rwlock(br)); }
int pthread_rwlock_wrlock(pthread_rwlock_t *br) { return real_pthread_rwlock_wrlock(get_real_rwlock(br)); }
int pthread_rwlock_unlock(pthread_rwlock_t *br) { return real_pthread_rwlock_unlock(get_real_rwlock(br)); }

int pthread_create(pthread_t *thread, const pthread_attr_t *attr, void *(*fn)(void *), void *arg) {
    (void)attr; /* Bionic pthread_attr_t layout differs; default glibc attrs are safe */
    return real_pthread_create(thread, NULL, fn, arg);
}

/* ---- Bionic sigset_t (8 bytes) <-> glibc sigset_t (128 bytes) ---- */
typedef uint64_t bionic_sigset_t;
struct bionic_sigaction {
    void *handler;
    unsigned long sa_flags;
    void (*sa_restorer)(void);
    bionic_sigset_t sa_mask;
};

int sigemptyset(sigset_t *set) { *(bionic_sigset_t *)set = 0; return 0; }
int sigfillset(sigset_t *set) { *(bionic_sigset_t *)set = ~0ULL; return 0; }
int pthread_sigmask(int how, const sigset_t *bset, sigset_t *bold) {
    sigset_t gset, gold;
    memset(&gset, 0, sizeof(gset));
    memset(&gold, 0, sizeof(gold));
    if (bset) memcpy(&gset, bset, sizeof(bionic_sigset_t));
    int r = real_pthread_sigmask(how, bset ? &gset : NULL, bold ? &gold : NULL);
    if (bold && r == 0) memcpy(bold, &gold, sizeof(bionic_sigset_t));
    return r;
}
int sigaction(int sig, const struct sigaction *bact, struct sigaction *bold) {
    struct sigaction gact, gold;
    memset(&gact, 0, sizeof(gact));
    memset(&gold, 0, sizeof(gold));
    if (bact) {
        const struct bionic_sigaction *ba = (const struct bionic_sigaction *)bact;
        gact.sa_handler = (void (*)(int))ba->handler;
        gact.sa_flags = ba->sa_flags;
        memcpy(&gact.sa_mask, &ba->sa_mask, sizeof(bionic_sigset_t));
    }
    int r = real_sigaction(sig, bact ? &gact : NULL, bold ? &gold : NULL);
    if (bold && r == 0) {
        struct bionic_sigaction *bo = (struct bionic_sigaction *)bold;
        bo->handler = (void *)gold.sa_handler;
        bo->sa_flags = gold.sa_flags;
        bo->sa_restorer = NULL;
        memcpy(&bo->sa_mask, &gold.sa_mask, sizeof(bionic_sigset_t));
    }
    return r;
}

/* ---- Locale + posix_spawn ---- */
locale_t newlocale(int mask, const char *locale, locale_t base) {
    /* Bionic LC_ALL_MASK = 0x7f; map non-zero mask safely to glibc LC_ALL_MASK */
    int gmask = mask ? LC_ALL_MASK : 0;
    return real_newlocale(gmask, locale ? locale : "C", base);
}
int posix_spawn(void) { return ENOSYS; }
int posix_spawn_file_actions_init(void *a) { (void)a; return 0; }
int posix_spawn_file_actions_destroy(void *a) { (void)a; return 0; }
int posix_spawn_file_actions_adddup2(void *a, int b, int c) { (void)a; (void)b; (void)c; return 0; }
int posix_spawn_file_actions_addopen(void *a, int b, const char *c, int d, int e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; return 0;
}
