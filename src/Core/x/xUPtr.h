#ifndef XUPTR_H
#define XUPTR_H

// Pointer-sized integers for the game code (64-bit port: Windows x64, Quest 3
// arm64). These are the same typedefs as the Wave 0 contract in
// include/types.h; game sources can't include that header (on mingw32 its
// size_t clashes with the host's, and its static_asserts need C++11 while the
// game builds as gnu++98), and identical typedefs may be repeated, so a source
// that sees both is fine. No-op on the 32-bit builds: UPtr is 4 bytes there.
#if defined(__UINTPTR_TYPE__)
typedef __UINTPTR_TYPE__ UPtr;
typedef __INTPTR_TYPE__ SPtr;
#else
typedef unsigned long UPtr;
typedef signed long SPtr;
#endif

// A pointer kept in, or read back from, a 32-bit field the game cannot widen
// (GameCube asset data, packed IDs). Lossless on 32-bit hosts. On 64-bit hosts
// it is lossless only for memory below 4 GB, which is what the OS heap and the
// xMem arena hand out there (pc/src/os_heap.cpp, iLowHeap.h).
#define PTR_TO_U32(p) ((unsigned int)(UPtr)(p))
#define U32_TO_PTR(T, v) ((T)(UPtr)(unsigned int)(v))

// Rounds a pointer up/down to a power-of-two boundary without truncating it.
#define PTR_ALIGN_UP(T, p, a) ((T)(((UPtr)(p) + ((a) - 1)) & ~(UPtr)((a) - 1)))
#define PTR_ALIGN_DOWN(T, p, a) ((T)((UPtr)(p) & ~(UPtr)((a) - 1)))

#endif
