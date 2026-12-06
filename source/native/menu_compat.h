#ifndef HALF_LIFE_EFI_MENU_COMPAT_H
#define HALF_LIFE_EFI_MENU_COMPAT_H

#include "efi_compat.h"
#include <math.h>
#include <inttypes.h>

/* EDK2's NetBSD-format header assumes LP64; MSVC uses LLP64. */
#undef PRIi64
#undef PRIu64
#undef PRIx64
#define PRIi64 "lli"
#define PRIu64 "llu"
#define PRIx64 "llx"

static inline float ceilf(float value) { return (float)ceil(value); }
static inline float fabsf(float value) { return (float)fabs(value); }
static inline float sqrtf(float value) { return (float)sqrt(value); }

#endif
