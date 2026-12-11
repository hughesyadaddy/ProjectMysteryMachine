#ifndef ILOWHEAP_H
#define ILOWHEAP_H

// PC-only: the optional placed heap (pc/src/os_heap.cpp). NOT the default any more: 64-bit hosts
// use native 64-bit addresses. PC_HEAP=high reserves this heap above 4 GB (the proof that no
// pointer is truncated); PC_HEAP=low reserves it below 4 GB (a bisecting aid). The text below
// describes the low mode, which was the original 64-bit safety net.
//
// The GameCube game keeps heap pointers in 32-bit places: xMem block headers,
// asset fields relocated in place, packed IDs, ARAM/DVD request words. On a
// 64-bit host (Windows x64, Quest 3 arm64) the C library hands out addresses
// above 4 GB, and those round trips truncate. So on 64-bit hosts the Dolphin
// OS heap (OSAllocFromHeap, and through it the game's xMem arena, which
// iMemInit takes from it) comes from one block reserved below 4 GB with
// iHostReserveLow and managed as a two-level segregated fit (TLSF) heap:
// O(1) allocate and free, immediate coalescing, 16-byte alignment.
// Ported from tssm-ports (https://github.com/aidp2/tssm-ports, CC0):
// src/SB/Core/pc/iHostWin32.cpp/iHostPosix.cpp (iHostReserveLow) and
// iLowHeap.cpp.
//
// On 32-bit hosts every address fits already; the OS heap keeps malloc/free
// there, and these functions still work (the block lands wherever the host
// puts it, which is below 4 GB by definition).
//
// The size is 256 MB unless PC_LOWHEAP_MB (16..3072) says otherwise. It is
// reserved and committed up front; untouched pages cost no physical memory.
// Thread-safe.

#ifdef __cplusplus
extern "C" {
#endif

// Reserves and commits `size` bytes below 4 GB (above 64 MB), or anywhere if
// nothing low is free (check with iLowHeapIsLow). NULL on failure.
void* iHostReserveLow(unsigned int size);
void iHostRelease(void* p, unsigned int size);

// Reserves the heap on first use; nonzero when it is ready and below 4 GB.
int iLowHeapInit(void);
// Nonzero on 64-bit hosts, where OSAllocFromHeap uses this heap.
int iLowHeapWanted(void);

#ifdef __SIZE_TYPE__
void* iLowHeapMalloc(__SIZE_TYPE__ size);
void* iLowHeapCalloc(__SIZE_TYPE__ count, __SIZE_TYPE__ size);
void* iLowHeapRealloc(void* mem, __SIZE_TYPE__ size);
#else
void* iLowHeapMalloc(unsigned long size);
void* iLowHeapCalloc(unsigned long count, unsigned long size);
void* iLowHeapRealloc(void* mem, unsigned long size);
#endif
// Frees a block from this heap; anything else goes to the C library's free.
void iLowHeapFree(void* mem);
// Nonzero when `mem` points into this heap.
int iLowHeapOwns(const void* mem);
// Nonzero when [p, p+size) is below 4 GB.
int iLowHeapIsLow(const void* p, unsigned int size);

// Bytes in live blocks (headers included), now and at the most.
unsigned long long iLowHeapUsed(void);
unsigned long long iLowHeapPeak(void);
// One line to stderr: size, used, peak, base address.
void iLowHeapReport(const char* when);

#ifdef __cplusplus
}
#endif

#endif
