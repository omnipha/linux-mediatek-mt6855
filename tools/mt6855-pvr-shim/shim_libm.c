#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

#include "gen_libm_tramp.h"

__attribute__((constructor(101)))
static void init_bionic_libm_shim(void) {
    void *h = dlopen("libm.so.6", RTLD_LAZY | RTLD_GLOBAL);
    for (int i = 0; i < BIONIC_LIBM_TRAMP_COUNT; i++)
        bionic_libm_fn_table[i] = dlsym(h, bionic_libm_tramp_desc[i].name);
}
