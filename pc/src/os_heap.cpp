// Dolphin OS heap API on the host, and the heap below 4 GB (iLowHeap.h).
//
// The game asks the OS for one large block at startup (iMemInit) and runs its
// own allocator (xMem) inside it; a few other places allocate directly from
// the OS heap. The game keeps those pointers in 32-bit places, so:
//   32-bit hosts: plain malloc/free, as the port always did (blocks can be
//                 released either way; some game code frees them with free()).
//   64-bit hosts: native 64-bit addressing by default (plain malloc/free; the
//                 game's pointer fields are 8 bytes wide, and the few 32-bit
//                 keys are not addresses). PC_HEAP picks another policy:
//                   PC_HEAP=high  one TLSF block reserved ABOVE 4 GB: the
//                                 deterministic way to prove that nothing
//                                 truncates a pointer to 32 bits.
//                   PC_HEAP=low   one TLSF block reserved below 4 GB (the old
//                                 safety net, for bisecting a truncation bug).
//                 OSFreeToHeap takes any kind.
//
// iHostReserveLow and the TLSF heap are ported from tssm-ports
// (https://github.com/aidp2/tssm-ports, CC0 1.0): src/SB/Core/pc/iHostWin32.cpp,
// iHostPosix.cpp and iLowHeap.cpp.
#include <malloc.h>
#include <mutex>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/mman.h>
#endif

#include "iLowHeap.h"

typedef uintptr_t UPtrH;
typedef unsigned long long U64H;

// ---------------------------------------------------------------------------
// iHostReserveLow

extern "C" void* iHostReserveLow(unsigned int size)
{
    // Ask for specific low base addresses and take the first one that is
    // free. Start above 64 MB to stay clear of where images are normally
    // based, and step by 64 MB.
#ifdef _WIN32
    // Windows has no MAP_32BIT; VirtualAlloc at a given base either lands
    // exactly there or fails.
    for (U64H base = 0x04000000ULL; base < 0x80000000ULL; base += 0x04000000ULL)
    {
        void* p = VirtualAlloc((LPVOID)(UPtrH)base, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p != NULL)
        {
            return p;
        }
    }
    // Nothing low was free. Take whatever the OS offers; iLowHeapInit checks
    // where it landed rather than truncating silently.
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
#else
    const int prot = PROT_READ | PROT_WRITE;
    const int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_32BIT
    // Linux x86-64: map inside the first 2 GB, where a 32-bit address is exact.
    void* low = mmap(NULL, size, prot, flags | MAP_32BIT, -1, 0);
    if (low != MAP_FAILED)
    {
        return low;
    }
#endif
    // No MAP_32BIT (arm64 Android/Linux): hint low addresses. With
    // MAP_FIXED_NOREPLACE (Linux 4.17+, every Quest kernel) the mapping lands
    // exactly at the hint or fails with EEXIST instead of anywhere at all.
    // Older kernels ignore the flag, so the result is checked either way.
    int lowflags = flags;
#ifdef MAP_FIXED_NOREPLACE
    lowflags |= MAP_FIXED_NOREPLACE;
#endif
    for (U64H base = 0x04000000ULL; base < 0x80000000ULL; base += 0x04000000ULL)
    {
        void* p = mmap((void*)(UPtrH)base, size, prot, lowflags, -1, 0);
        if (p == MAP_FAILED)
        {
            continue;
        }
        if ((U64H)(UPtrH)p + (U64H)size <= 0x100000000ULL)
        {
            return p;
        }
        munmap(p, size);
    }
    void* any = mmap(NULL, size, prot, flags, -1, 0);
    return any != MAP_FAILED ? any : NULL;
#endif
}

extern "C" void iHostRelease(void* p, unsigned int size)
{
    if (p == NULL)
    {
        return;
    }
#ifdef _WIN32
    (void)size;
    VirtualFree(p, 0, MEM_RELEASE); // MEM_RELEASE frees the whole reservation
#else
    munmap(p, size);
#endif
}

// PC_HEAP: 0 native (malloc), 1 low (below 4 GB), 2 high (above 4 GB). 32-bit hosts: always 0.
static int HeapPolicy()
{
    static int policy = -1;
    if (policy < 0)
    {
        policy = 0;
        const char* e = getenv("PC_HEAP");
        if (sizeof(void*) > 4 && e != NULL)
        {
            if (strcmp(e, "low") == 0)
                policy = 1;
            else if (strcmp(e, "high") == 0)
                policy = 2;
        }
    }
    return policy;
}

// A block at an address of 4 GB or more (bases 8 GB and up, 2 GB apart), else wherever the OS
// puts it and the caller checks. This is the test arena for PC_HEAP=high.
static void* iHostReserveHigh(unsigned int size)
{
    for (U64H base = 0x200000000ULL; base < 0x7F0000000000ULL; base += 0x80000000ULL)
    {
#ifdef _WIN32
        void* p = VirtualAlloc((LPVOID)(UPtrH)base, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (p != NULL)
        {
            return p;
        }
#else
        int flags = MAP_PRIVATE | MAP_ANONYMOUS;
#ifdef MAP_FIXED_NOREPLACE
        flags |= MAP_FIXED_NOREPLACE;
#endif
        void* p = mmap((void*)(UPtrH)base, size, PROT_READ | PROT_WRITE, flags, -1, 0);
        if (p != MAP_FAILED)
        {
            if ((U64H)(UPtrH)p >= 0x100000000ULL)
            {
                return p;
            }
            munmap(p, size);
        }
#endif
    }
#ifdef _WIN32
    return VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT | MEM_TOP_DOWN, PAGE_READWRITE);
#else
    return NULL;
#endif
}

extern "C" int iLowHeapIsLow(const void* p, unsigned int size)
{
    return (U64H)(UPtrH)p + (U64H)size <= 0x100000000ULL;
}

// ---------------------------------------------------------------------------
// The low heap: two-level segregated fit (TLSF, after Masmano et al.). Blocks
// carry a 16-byte header -- the size of the physically previous block and this
// block's size with a "free" flag -- so payloads are 16-byte aligned and both
// neighbours are reachable in O(1) for coalescing. Free blocks keep their list
// links in the payload. Free lists are indexed by size: the first level is the
// power of two, the second splits each power into 32 ranges, and two bitmaps
// find the smallest non-empty list that is big enough without a search.

namespace
{
struct Block
{
    // Total size of the physically previous block, header included; 0 for the
    // first block.
    U64H prevSize;
    // Total size of this block, header included, a multiple of 16; bit 0 set
    // while the block is free.
    U64H sizeFlags;
    // In the payload, and only while the block is free.
    Block* nextFree;
    Block* prevFree;
};

const size_t kHeader = 16;
const size_t kAlign = 16;
const size_t kMinBlock = 32;
const U64H kFree = 1;

const int kAlignLog2 = 4;
const int kSlLog2 = 5;
const int kSlCount = 1 << kSlLog2;
const int kFlShift = kSlLog2 + kAlignLog2;
const size_t kSmallBlock = (size_t)1 << kFlShift;
// Block sizes stay below 4 GB: first-level indices 0..23.
const int kFlCount = 32 - kFlShift + 1;

const unsigned int kDefaultMB = 256;

std::mutex sLock;

unsigned char* sBase;
unsigned int sReserved;
unsigned char* sHeapStart;
unsigned char* sHeapEnd;
bool sTried;
bool sReady;

unsigned int sFlBitmap;
unsigned int sSlBitmap[kFlCount];
Block* sFree[kFlCount][kSlCount];

size_t sUsed;
size_t sPeak;
bool sReportedFull;

int Fls(unsigned int x) { return x != 0 ? 31 - __builtin_clz(x) : -1; }
int Ffs(unsigned int x) { return x != 0 ? __builtin_ctz(x) : -1; }
size_t SizeOf(const Block* b) { return (size_t)(b->sizeFlags & ~(U64H)15); }
bool IsFree(const Block* b) { return (b->sizeFlags & kFree) != 0; }
Block* Next(Block* b) { return (Block*)((unsigned char*)b + SizeOf(b)); }
Block* Prev(Block* b) { return b->prevSize != 0 ? (Block*)((unsigned char*)b - b->prevSize) : NULL; }
void* Payload(Block* b) { return (unsigned char*)b + kHeader; }
Block* FromPayload(void* p) { return (Block*)((unsigned char*)p - kHeader); }
bool InHeap(const void* p) { return sReady && (const unsigned char*)p >= sHeapStart && (const unsigned char*)p < sHeapEnd; }

void MappingInsert(size_t size, int* fl, int* sl)
{
    if (size < kSmallBlock)
    {
        *fl = 0;
        *sl = (int)(size >> kAlignLog2);
    }
    else
    {
        const int f = Fls((unsigned int)size);
        *sl = (int)(size >> (f - kSlLog2)) ^ kSlCount;
        *fl = f - (kFlShift - 1);
    }
}

// The list to start looking in for `size`: rounded up to the next list
// boundary, so that any block found there is big enough.
void MappingSearch(size_t size, int* fl, int* sl)
{
    if (size >= kSmallBlock)
    {
        size += ((size_t)1 << (Fls((unsigned int)size) - kSlLog2)) - 1;
    }
    MappingInsert(size, fl, sl);
}

void Insert(Block* b)
{
    int fl, sl;
    MappingInsert(SizeOf(b), &fl, &sl);
    Block* head = sFree[fl][sl];
    b->nextFree = head;
    b->prevFree = NULL;
    if (head != NULL)
    {
        head->prevFree = b;
    }
    sFree[fl][sl] = b;
    sFlBitmap |= 1u << fl;
    sSlBitmap[fl] |= 1u << sl;
}

void Remove(Block* b)
{
    int fl, sl;
    MappingInsert(SizeOf(b), &fl, &sl);
    if (b->prevFree != NULL)
    {
        b->prevFree->nextFree = b->nextFree;
    }
    else
    {
        sFree[fl][sl] = b->nextFree;
    }
    if (b->nextFree != NULL)
    {
        b->nextFree->prevFree = b->prevFree;
    }
    if (sFree[fl][sl] == NULL)
    {
        sSlBitmap[fl] &= ~(1u << sl);
        if (sSlBitmap[fl] == 0)
        {
            sFlBitmap &= ~(1u << fl);
        }
    }
}

Block* FindFree(size_t size)
{
    int fl, sl;
    MappingSearch(size, &fl, &sl);
    if (fl >= kFlCount)
    {
        return NULL;
    }
    unsigned int slMap = sSlBitmap[fl] & (~0u << sl);
    if (slMap == 0)
    {
        if (fl + 1 >= kFlCount)
        {
            return NULL;
        }
        const unsigned int flMap = sFlBitmap & (~0u << (fl + 1));
        if (flMap == 0)
        {
            return NULL;
        }
        fl = Ffs(flMap);
        slMap = sSlBitmap[fl];
    }
    sl = Ffs(slMap);
    return sFree[fl][sl];
}

// A free block that is not on a list yet: merged with whichever neighbours are
// free, then listed.
void Release(Block* b)
{
    b->sizeFlags = SizeOf(b) | kFree;
    Block* next = Next(b);
    if (IsFree(next))
    {
        Remove(next);
        b->sizeFlags = (SizeOf(b) + SizeOf(next)) | kFree;
    }
    Block* prev = Prev(b);
    if (prev != NULL && IsFree(prev))
    {
        Remove(prev);
        prev->sizeFlags = (SizeOf(prev) + SizeOf(b)) | kFree;
        b = prev;
    }
    Next(b)->prevSize = SizeOf(b);
    Insert(b);
}

// Cuts a used block down to `size` when the rest is big enough to be a block
// of its own, and releases the rest.
void Trim(Block* b, size_t size)
{
    const size_t have = SizeOf(b);
    if (have < size + kMinBlock)
    {
        return;
    }
    Block* rest = (Block*)((unsigned char*)b + size);
    rest->prevSize = size;
    rest->sizeFlags = have - size;
    b->sizeFlags = size;
    Next(rest)->prevSize = have - size;
    sUsed -= have - size;
    Release(rest);
}

// Block size for a request, header included; 0 when it cannot be met.
size_t BlockSizeFor(size_t request)
{
    if (request > ((size_t)1 << 31))
    {
        return 0;
    }
    size_t size = (request + kAlign - 1) & ~(kAlign - 1);
    size += kHeader;
    return size < kMinBlock ? kMinBlock : size;
}

void* MallocLocked(size_t request)
{
    const size_t size = BlockSizeFor(request == 0 ? 1 : request);
    Block* b = size != 0 ? FindFree(size) : NULL;
    if (b == NULL)
    {
        if (!sReportedFull)
        {
            sReportedFull = true;
            fprintf(stderr,
                    "os_heap: FATAL -- the low heap is full: %llu bytes asked for, %llu of %u MB in "
                    "use. Set PC_LOWHEAP_MB higher.\n",
                    (U64H)request, (U64H)sUsed, sReserved >> 20);
            fflush(stderr);
        }
        return NULL;
    }
    Remove(b);
    b->sizeFlags = SizeOf(b);
    sUsed += SizeOf(b);
    Trim(b, size);
    if (sUsed > sPeak)
    {
        sPeak = sUsed;
    }
    return Payload(b);
}

void FreeLocked(void* mem)
{
    Block* b = FromPayload(mem);
    if (IsFree(b) || ((UPtrH)mem & (kAlign - 1)) != 0)
    {
        fprintf(stderr, "os_heap: low heap: free of %p, which is not a live block; ignored\n", mem);
        fflush(stderr);
        return;
    }
    sUsed -= SizeOf(b);
    Release(b);
}

bool InitLocked()
{
    if (sTried)
    {
        return sReady;
    }
    sTried = true;

    unsigned int mb = kDefaultMB;
    const char* env = getenv("PC_LOWHEAP_MB");
    if (env != NULL && env[0] != '\0')
    {
        const long v = strtol(env, NULL, 10);
        if (v >= 16 && v <= 3072)
        {
            mb = (unsigned int)v;
        }
        else
        {
            fprintf(stderr, "os_heap: PC_LOWHEAP_MB '%s' is not 16 to 3072; using %u\n", env, kDefaultMB);
        }
    }

    sReserved = mb << 20;
    const bool wantHigh = HeapPolicy() == 2;
    sBase = (unsigned char*)(wantHigh ? iHostReserveHigh(sReserved) : iHostReserveLow(sReserved));
    if (sBase == NULL)
    {
        fprintf(stderr, "os_heap: could not reserve %u MB for the %s heap\n", mb, wantHigh ? "high" : "low");
        fflush(stderr);
        return false;
    }
    if (wantHigh && (U64H)(UPtrH)sBase < 0x100000000ULL)
    {
        fprintf(stderr, "os_heap: PC_HEAP=high got %p, below 4 GB; the C library's heap is used instead\n",
                (void*)sBase);
        fflush(stderr);
        iHostRelease(sBase, sReserved);
        sBase = NULL;
        return false;
    }
    if (!wantHigh && !iLowHeapIsLow(sBase, sReserved))
    {
        fprintf(stderr,
                "os_heap: the low heap landed at %p, above 4 GB; game pointers kept in 32 bits "
                "would not survive, so the C library's heap is used instead\n",
                (void*)sBase);
        fflush(stderr);
        iHostRelease(sBase, sReserved);
        sBase = NULL;
        return false;
    }

    sHeapStart = (unsigned char*)(((UPtrH)sBase + kAlign - 1) & ~(UPtrH)(kAlign - 1));
    sHeapEnd = (unsigned char*)(((UPtrH)sBase + sReserved) & ~(UPtrH)(kAlign - 1));

    // One free block over everything but a closing header, marked in use with
    // size 0 so that no block ever merges past the end.
    Block* first = (Block*)sHeapStart;
    Block* end = (Block*)(sHeapEnd - kHeader);
    first->prevSize = 0;
    first->sizeFlags = (U64H)((unsigned char*)end - (unsigned char*)first);
    end->prevSize = SizeOf(first);
    end->sizeFlags = 0;

    sFlBitmap = 0;
    memset(sSlBitmap, 0, sizeof(sSlBitmap));
    memset(sFree, 0, sizeof(sFree));
    sUsed = 0;
    sPeak = 0;
    sReady = true;
    Release(first);

    fprintf(stderr, "os_heap: %s heap: %u MB at %p\n", wantHigh ? "high" : "low", mb, (void*)sHeapStart);
    fflush(stderr);
    return true;
}
} // namespace

extern "C" int iLowHeapWanted(void)
{
    return sizeof(void*) > 4 && HeapPolicy() != 0;
}

extern "C" int iLowHeapInit(void)
{
    std::lock_guard<std::mutex> hold(sLock);
    return InitLocked();
}

extern "C" int iLowHeapOwns(const void* mem)
{
    return InHeap(mem);
}

extern "C" void* iLowHeapMalloc(size_t size)
{
    std::lock_guard<std::mutex> hold(sLock);
    if (!InitLocked())
    {
        return malloc(size ? size : 1);
    }
    return MallocLocked(size);
}

extern "C" void* iLowHeapCalloc(size_t count, size_t size)
{
    if (size != 0 && count > ((size_t)1 << 31) / size)
    {
        return NULL;
    }
    void* mem = iLowHeapMalloc(count * size);
    if (mem != NULL)
    {
        memset(mem, 0, count * size);
    }
    return mem;
}

extern "C" void iLowHeapFree(void* mem)
{
    if (mem == NULL)
    {
        return;
    }
    if (!InHeap(mem))
    {
        free(mem);
        return;
    }
    std::lock_guard<std::mutex> hold(sLock);
    FreeLocked(mem);
}

extern "C" void* iLowHeapRealloc(void* mem, size_t size)
{
    if (mem == NULL)
    {
        return iLowHeapMalloc(size);
    }
    if (size == 0)
    {
        iLowHeapFree(mem);
        return NULL;
    }
    if (!InHeap(mem))
    {
        return realloc(mem, size);
    }

    size_t keep;
    {
        std::lock_guard<std::mutex> hold(sLock);
        Block* b = FromPayload(mem);
        const size_t want = BlockSizeFor(size);
        if (want == 0)
        {
            return NULL;
        }
        // In place: already big enough, or big enough with the free block
        // after it.
        if (want <= SizeOf(b))
        {
            Trim(b, want);
            return mem;
        }
        Block* next = Next(b);
        if (IsFree(next) && SizeOf(b) + SizeOf(next) >= want)
        {
            Remove(next);
            sUsed += SizeOf(next);
            b->sizeFlags = SizeOf(b) + SizeOf(next);
            Next(b)->prevSize = SizeOf(b);
            Trim(b, want);
            if (sUsed > sPeak)
            {
                sPeak = sUsed;
            }
            return mem;
        }
        keep = SizeOf(b) - kHeader;
    }

    void* moved = iLowHeapMalloc(size);
    if (moved == NULL)
    {
        return NULL;
    }
    memcpy(moved, mem, keep < size ? keep : size);
    iLowHeapFree(mem);
    return moved;
}

extern "C" unsigned long long iLowHeapUsed(void)
{
    std::lock_guard<std::mutex> hold(sLock);
    return sUsed;
}

extern "C" unsigned long long iLowHeapPeak(void)
{
    std::lock_guard<std::mutex> hold(sLock);
    return sPeak;
}

extern "C" void iLowHeapReport(const char* when)
{
    std::lock_guard<std::mutex> hold(sLock);
    fprintf(stderr, "os_heap: low heap %s: %u MB at %p, %llu KB used, %llu KB peak\n", when ? when : "",
            sReserved >> 20, (void*)sHeapStart, (U64H)sUsed >> 10, (U64H)sPeak >> 10);
    fflush(stderr);
}

// ---------------------------------------------------------------------------
// Dolphin OS heap

extern "C" {

volatile int __OSCurrHeap = -1;

// A nominal arena; only its bounds are used (iMemInit aligns and passes them
// back to OSInitAlloc/OSCreateHeap, which ignore them).
static unsigned char s_arena[64];

void* OSGetArenaLo() { return s_arena; }
void* OSGetArenaHi() { return s_arena + sizeof(s_arena); }
void* OSInitAlloc(void* arenaStart, void* arenaEnd, int maxHeaps) { return arenaStart; }
int OSCreateHeap(void* start, void* end) { return 0; }

int OSSetCurrentHeap(int heap)
{
    int prev = __OSCurrHeap;
    __OSCurrHeap = heap;
    return prev;
}

void* OSAllocFromHeap(int heap, unsigned int size)
{
    if (iLowHeapWanted())
    {
        // Falls back to malloc (with a message) if no low block exists.
        return iLowHeapMalloc(size ? size : 1);
    }
    return malloc(size ? size : 1);
}

// Takes blocks from either heap (iLowHeapFree passes foreign ones to free()).
void OSFreeToHeap(int heap, void* ptr)
{
    iLowHeapFree(ptr);
}

}
