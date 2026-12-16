/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _MT6375_KUNIT_HOST_BASE_H
#define _MT6375_KUNIT_HOST_BASE_H

#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(arr) (sizeof(arr) / sizeof((arr)[0]))
#endif

#ifndef BIT
#define BIT(nr) (1UL << (nr))
#endif

#ifndef GENMASK
#define GENMASK(h, l) \
	(((~0UL) - (1UL << (l)) + 1) & (~0UL >> (64 - 1 - (h))))
#endif

#ifndef min
#define min(x, y) ({				\
	__typeof__(x) _min1 = (x);		\
	__typeof__(y) _min2 = (y);		\
	_min1 < _min2 ? _min1 : _min2;		\
})
#endif

#ifndef max
#define max(x, y) ({				\
	__typeof__(x) _max1 = (x);		\
	__typeof__(y) _max2 = (y);		\
	_max1 > _max2 ? _max1 : _max2;		\
})
#endif

#ifndef min_t
#define min_t(type, x, y) ({			\
	type _min1 = (x);			\
	type _min2 = (y);			\
	_min1 < _min2 ? _min1 : _min2;		\
})
#endif

#ifndef clamp
#define clamp(val, lo, hi) ({			\
	__typeof__(val) _v = (val);		\
	__typeof__(val) _lo = (lo);		\
	__typeof__(val) _hi = (hi);		\
	_v < _lo ? _lo : (_v > _hi ? _hi : _v);	\
})
#endif

#ifndef container_of
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#endif

#ifndef IS_ENABLED
#define IS_ENABLED(cfg) ((cfg) != 0)
#endif

#ifndef __free
#define __free(x)
#endif

#ifndef GFP_KERNEL
#define GFP_KERNEL 0
#endif

static inline bool IS_ERR(const void *ptr)
{
	return (uintptr_t)ptr >= (uintptr_t)-4095L;
}

static inline long PTR_ERR(const void *ptr)
{
	return (long)(intptr_t)ptr;
}

static inline void *ERR_PTR(long err)
{
	return (void *)(intptr_t)err;
}

#endif /* _MT6375_KUNIT_HOST_BASE_H */
