#include "xMemMgr.h"
#include "xUPtr.h"

extern "C" {
void* OSGetArenaHi();
void* OSGetArenaLo();
void* OSInitAlloc(void* arenaStart, void* arenaEnd, int maxHeaps);
int OSCreateHeap(void* start, void* end);
int OSSetCurrentHeap(int heap);
#ifdef PC_PORT
void OSFreeToHeap(int heap, void* ptr);
#endif
void* OSAllocFromHeap(int heap, unsigned int size);
extern volatile int __OSCurrHeap;
void exit(int status);
void free(void* ptr);
}

extern unsigned char _stack_addr[];
extern unsigned char _stack_end[];

UPtr mem_top_alloc;
UPtr mem_base_alloc;
int the_heap;
UPtr hs;
UPtr he;

// Functions are in reverse DOL order (-inline deferred emits last to first).

void iMemInit()
{
    UPtr hi = (UPtr)OSGetArenaHi() & ~(UPtr)0x1F;
    he = hi;
    hs = ((UPtr)OSGetArenaLo() + 0x1F) & ~(UPtr)0x1F;
    the_heap = OSCreateHeap(OSInitAlloc((void*)hs, (void*)hi, 1), (void*)he);
    if (the_heap >= 0)
    {
        OSSetCurrentHeap(the_heap);
    }
    else
    {
        exit(-5);
    }

    // 64-bit hosts: the arena is a normal 64-bit allocation (pc/src/os_heap.cpp; PC_HEAP=high
    // puts it above 4 GB on purpose, to find any pointer still squeezed through 32 bits).
    UPtr addr = (UPtr)OSAllocFromHeap(__OSCurrHeap, 0x641000);
    mem_base_alloc = addr;
    mem_top_alloc = addr + 0x641000;
    gMemInfo.system.addr = 0;
    gMemInfo.system.size = 0x100000;
    gMemInfo.system.flags = 0x20;
    gMemInfo.stack.addr = (UPtr)_stack_addr;
    gMemInfo.stack.size = _stack_end - _stack_addr;
    gMemInfo.stack.flags = 0x820;
    gMemInfo.DRAM.addr = addr;
    gMemInfo.DRAM.size = 0x641000;
    gMemInfo.DRAM.flags = 0x820;
    gMemInfo.SRAM.addr = 0;
    gMemInfo.SRAM.size = 0x200000;
    gMemInfo.SRAM.flags = 0x660;
}

void iMemExit()
{
#ifdef PC_PORT
    // The arena came from OSAllocFromHeap, which may be the TLSF heap (PC_HEAP=low/high) that
    // free() must not see. OSFreeToHeap takes either kind.
    OSFreeToHeap(__OSCurrHeap, (void*)gMemInfo.DRAM.addr);
#else
    free((void*)gMemInfo.DRAM.addr);
#endif
    gMemInfo.DRAM.addr = 0;
}
