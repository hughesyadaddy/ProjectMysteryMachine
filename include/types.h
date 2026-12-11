#ifndef BFBB_TYPES_H
#define BFBB_TYPES_H

#include "macros.h"

// Note: only include this header inside BFBB-related headers/source code files.
// Don't include this in any RenderWare, system, bink, etc. files

#ifdef GAMECUBE
typedef signed char S8;
typedef signed short S16;
typedef signed int S32;
typedef signed long long S64;

typedef unsigned char U8;
typedef unsigned short U16;
typedef unsigned int U32;
typedef unsigned long long U64;

typedef float F32;
typedef double F64;
#endif

#ifdef NULL
#undef NULL
#endif
#define NULL 0

#ifdef TRUE
#undef TRUE
#endif
#define TRUE 1

#ifdef FALSE
#undef FALSE
#endif
#define FALSE 0

#ifdef __MWERKS__
#define __declspec(x)
// #define asm
#endif

#define WEAK __declspec(weak)

typedef signed char s8;
typedef signed short s16;
#if defined(PC_PORT) && defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 8
// LP64 (Android arm64): long is 8 bytes; keep s32/u32 at 4.
typedef signed int s32;
#else
typedef signed long s32;
#endif
typedef signed long long s64;
typedef unsigned char u8;
typedef unsigned short u16;
#if defined(PC_PORT) && defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 8
typedef unsigned int u32;
#else
typedef unsigned long u32;
#endif
#if defined(PC_PORT) && defined(__SIZE_TYPE__)
// The host CRT's own size_t (unsigned int on mingw32, unsigned long long on
// Win64, unsigned long on LP64), so <stddef.h>/<stdio.h> never conflict.
typedef __SIZE_TYPE__ size_t;
#else
typedef unsigned long size_t;
#endif
typedef unsigned long long u64;

typedef unsigned short ushort;
typedef unsigned int uint;

typedef volatile u8 vu8;
typedef volatile u16 vu16;
typedef volatile u32 vu32;
typedef volatile u64 vu64;
typedef volatile s8 vs8;
typedef volatile s16 vs16;
typedef volatile s32 vs32;
typedef volatile s64 vs64;

typedef float f32;
typedef double f64;
typedef volatile f32 vf32;
typedef volatile f64 vf64;

typedef int BOOL;

typedef int unknown;

#ifndef __cplusplus
#if defined(PC_PORT) && defined(__WCHAR_TYPE__) && defined(__WINT_TYPE__)
// The host's types (same as below on mingw; 4 bytes on Android).
typedef __WCHAR_TYPE__ wchar_t;
typedef __WINT_TYPE__ wint_t;
#else
typedef unsigned short wchar_t;
typedef wchar_t wint_t;
#endif
#endif

// Basic defines to allow newer-like C++ code to be written
#define TRUE 1
#define FALSE 0

#define null 0

#ifndef NULL
#define NULL 0
#endif

#define UINT32_MAX 0xffffffff

// ---------------------------------------------------------------------------
// 64-bit port contract (Quest 3 arm64 / Windows x64). Wave 0, frozen: change
// only through the orchestrator. Everything here is a no-op on the shipping
// 32-bit x86 build.
// ---------------------------------------------------------------------------
#ifndef PC_PTR64
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
#define PC_PTR64 1
#else
#define PC_PTR64 0
#endif
#endif
#if defined(__SIZEOF_LONG__) && __SIZEOF_LONG__ == 8
#define PC_LONG64 1 // LP64 (Android/Linux arm64): long is 8 bytes
#else
#define PC_LONG64 0
#endif

// Pointer-sized unsigned/signed integers. Use UPtr wherever the game casts a
// pointer to an integer (never u32/S32/int).
#if defined(__UINTPTR_TYPE__)
typedef __UINTPTR_TYPE__ UPtr;
typedef __INTPTR_TYPE__ SPtr;
#else
typedef unsigned long UPtr;
typedef signed long SPtr;
#endif

// A 32-bit pointer/offset field as stored in on-disc asset data. Placeholder:
// on 32-bit hosts it is used as a real pointer; on 64-bit hosts the asset
// widening layer (pc/include/iAssetWiden.h, shard s3) resolves it.
typedef unsigned int iPtr32;

#ifndef PC_STATIC_ASSERT
#if defined(__cplusplus) && __cplusplus >= 201103L
#define PC_STATIC_ASSERT(c, m) static_assert(c, m)
#elif defined(__cplusplus)
// C++98 (the game TUs build with -std=gnu++98): negative-size array trick.
#define PC_SA_CAT2(a, b) a##b
#define PC_SA_CAT(a, b) PC_SA_CAT2(a, b)
#define PC_STATIC_ASSERT(c, m) \
    typedef char PC_SA_CAT(pc_static_assert_, __COUNTER__)[(c) ? 1 : -1] __attribute__((unused))
#else
#define PC_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif
#define PC_IF_PTR64(a, b) PC_IF_PTR64_I(PC_PTR64, a, b)
#define PC_IF_PTR64_I(p, a, b) PC_IF_PTR64_J(p, a, b)
#define PC_IF_PTR64_J(p, a, b) PC_IF_PTR64_##p(a, b)
#define PC_IF_PTR64_1(a, b) a
#define PC_IF_PTR64_0(a, b) b
// Marks code that is only correct with 4-byte pointers; 64-bit builds fail
// here until the owning shard fixes it.
#if PC_PTR64 && defined(PC_64BIT_STRICT)
#define PC_X86_ONLY(why) PC_STATIC_ASSERT(0, "x86-only: " why)
#else
#define PC_X86_ONLY(why)
#endif

PC_STATIC_ASSERT(sizeof(UPtr) == sizeof(void*), "UPtr must be pointer sized");
PC_STATIC_ASSERT(sizeof(iPtr32) == 4, "iPtr32 must be 4 bytes");
PC_STATIC_ASSERT(sizeof(s32) == 4 && sizeof(u32) == 4, "s32/u32 must be 4 bytes");

#endif // !TYPES_H
