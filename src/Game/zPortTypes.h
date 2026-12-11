#ifndef ZPORTTYPES_H
#define ZPORTTYPES_H

// 64-bit port contract for src/Game TUs: UPtr, SPtr, PC_PTR64 and
// PC_STATIC_ASSERT, with the same definitions as include/types.h.
//
// include/types.h itself cannot be included from the game TUs yet:
//  - its 	ypedef unsigned long size_t conflicts with the CRT's size_t on
//    mingw32 (pc_compat.h pulls in <stdio.h> first), and
//  - PC_STATIC_ASSERT expands to static_assert, which the gnu++98 flags of
//    the scoobygame target do not have.
// Redeclaring the same typedefs/macros is harmless if types.h is also seen.

#ifndef PC_PTR64
#if defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8
#define PC_PTR64 1
#else
#define PC_PTR64 0
#endif
#endif

#if defined(__UINTPTR_TYPE__)
typedef __UINTPTR_TYPE__ UPtr;
typedef __INTPTR_TYPE__ SPtr;
#else
typedef unsigned long UPtr;
typedef signed long SPtr;
#endif

#if defined(__cplusplus) && __cplusplus < 201103L && !defined(static_assert)
#define ZPORT_SA_CAT2(a, b) a##b
#define ZPORT_SA_CAT(a, b) ZPORT_SA_CAT2(a, b)
#define static_assert(c, m) \
    typedef char ZPORT_SA_CAT(zport_static_assert_, __COUNTER__)[(c) ? 1 : -1] __attribute__((unused))
#endif

#ifndef PC_STATIC_ASSERT
#ifdef __cplusplus
#define PC_STATIC_ASSERT(c, m) static_assert(c, m)
#else
#define PC_STATIC_ASSERT(c, m) _Static_assert(c, m)
#endif
#endif

PC_STATIC_ASSERT(sizeof(UPtr) == sizeof(void*), "UPtr must be pointer sized");

#endif // ZPORTTYPES_H
