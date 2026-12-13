#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "gen_libz_tramp.h"

__attribute__((constructor(101)))
static void init_bionic_libz_shim(void) {
    void *h = dlopen("libz.so.1", RTLD_LAZY | RTLD_GLOBAL);
    for (int i = 0; i < BIONIC_LIBZ_TRAMP_COUNT; i++)
        bionic_libz_fn_table[i] = dlsym(h, bionic_libz_tramp_desc[i].name);
}
