#ifndef HALF_LIFE_EFI_COMPAT_H
#define HALF_LIFE_EFI_COMPAT_H

#include <Uefi.h>

#if defined(__cplusplus) && defined(_MSC_VER) && !defined(_NATIVE_WCHAR_T_DEFINED)
typedef unsigned short wchar_t;
#endif

/* EDK2's legacy SysV uint is UINTN. FWGS uses a 32-bit unsigned int. */
#define uint EdkSysVUint
#define ulong EdkSysVULong
#include <sys/types.h>
#undef uint
#undef ulong

#undef ARROW_DOWN
#undef ARROW_LEFT
#undef ARROW_RIGHT
#undef ARROW_UP

/* The firmware annotation is a declaration prefix under MSVC. */
#undef NORETURN

#ifdef __cplusplus
extern "C" {
#endif
#include <time.h>
float fmodf(float a, float b);
float floorf(float value);
double round(double value);

#if defined(_MSC_VER)
void *_alloca(size_t size);
#pragma intrinsic(_alloca)
#define alloca _alloca
#endif
#ifdef __cplusplus
}
#endif

#endif
