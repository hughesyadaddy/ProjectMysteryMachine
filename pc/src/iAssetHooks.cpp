// Asset load hooks (shard s3_asset_widen): the packer side of copy-at-load
// widening (pc/include/iAssetWiden.h, pc/include/iAssetHooks.h). Approach after
// aidp2/tssm-ports iAssetHooks.cpp (CC0), rewritten for this packer.
//
// iAssetHooksInstall wraps the widened types in the game's handler table:
//
//   * kWrapTemp  (ATBL): the game's readXForm runs on the widened copy, which
//     is freed when it returns. ATBL_Read builds an xAnimTable and keeps
//     nothing of the asset.
//   * kReplace   (CTOC, VOLU, ANIM): no readXForm of the game's; the copy
//     becomes the asset's memory (xSTFindAsset returns it) and is freed after
//     the game's own assetUnloaded ran. ANIM is copied only for 'QSPM' morph
//     sequences; every other ANIM is handed back as it is.
//
// If a kReplace type ever gains a readXForm, it is run on the copy and the copy
// is kept until that asset unloads.
//
// The hooks run inside PKR_xform_asset, after pc_swap_asset: the data is in
// host byte order.
#include "iAssetHooks.h"
#include "iAssetWiden.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mutex>
#include <unordered_map>

extern "C" void pc_log(const char* fmt, ...);

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

extern "C" void* iAssetHookLoaded(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize)
{
    return iAssetWidenAsset(assetType, data, size, outSize);
}

extern "C" void iAssetHookUnloaded(void* data)
{
    iAssetWidenFree(data);
}

// st_PACKER_ASSETTYPE (src/Core/x/xpkrsvc.cpp, src/Game/zAssetTypes.cpp),
// mirrored member for member.
namespace
{
    typedef void* (*ReadFn)(void*, unsigned int, void*, unsigned int, unsigned int*);
    typedef void (*UnloadFn)(void*, unsigned int);

    struct PackerAssetType
    {
        unsigned int typetag;
        unsigned int tflags;
        signed int typalign;
        ReadFn readXForm;
        void* (*writeXForm)(void*, unsigned int, void*, void*, unsigned int, unsigned int*);
        signed int (*assetLoaded)(void*, unsigned int, void*, signed int);
        void* (*makeData)(void*, unsigned int, void*, signed int*, signed int*);
        void (*cleanup)(void*, unsigned int, void*);
        UnloadFn assetUnloaded;
        void (*writePeek)(void*, unsigned int, void*, char*);
    };

    enum HookKind
    {
        kReplace,
        kWrapTemp,
    };

    struct Hook
    {
        unsigned int type;
        HookKind kind;
        ReadFn read;
        UnloadFn unload;
        unsigned int widened;
        unsigned int asIs;
        unsigned long long diskBytes;
        unsigned long long hostBytes;
    };
} // namespace

static_assert(sizeof(void*) == 8 || sizeof(PackerAssetType) == 0x28, "st_PACKER_ASSETTYPE is 0x28");
static_assert(sizeof(void*) == 8 || offsetof(PackerAssetType, readXForm) == 0xC, "readXForm at 0xC");
static_assert(sizeof(void*) == 8 || offsetof(PackerAssetType, assetUnloaded) == 0x20,
              "assetUnloaded at 0x20");

static Hook sHooks[] = {
    { FOURCC('A', 'T', 'B', 'L'), kWrapTemp, NULL, NULL, 0, 0, 0, 0 },
    { FOURCC('C', 'T', 'O', 'C'), kReplace, NULL, NULL, 0, 0, 0, 0 },
    { FOURCC('V', 'O', 'L', 'U'), kReplace, NULL, NULL, 0, 0, 0, 0 },
    { FOURCC('A', 'N', 'I', 'M'), kReplace, NULL, NULL, 0, 0, 0, 0 },
};

#define NUM_HOOKS ((int)(sizeof(sHooks) / sizeof(sHooks[0])))

// What a wrapped readXForm returned, to the copy it may keep pointers into.
static std::unordered_map<void*, void*> sKept;
static std::mutex sKeptLock;

static const char* TypeName(unsigned int type, char* buf)
{
    buf[0] = (char)(type >> 24);
    buf[1] = (char)(type >> 16);
    buf[2] = (char)(type >> 8);
    buf[3] = (char)type;
    buf[4] = '\0';
    return buf;
}

static void* HookRead(int k, void* userdata, unsigned int aid, void* indata, unsigned int insize,
                      unsigned int* outsize)
{
    Hook& h = sHooks[k];
    char name[5];

    if (indata == NULL || insize == 0)
    {
        if (h.read != NULL)
        {
            return h.read(userdata, aid, indata, insize, outsize);
        }
        *outsize = insize;
        return indata;
    }

    unsigned int hostsize = 0;
    const char* why = "";
    void* copy = iAssetWidenCopy(h.type, indata, insize, &hostsize, &why);
    if (copy == NULL)
    {
        h.asIs++;
        if (*why != '\0')
        {
            pc_log("[widen] %s %08x (%u bytes): %s; read as it is", TypeName(h.type, name), aid, insize, why);
        }
    }
    else
    {
        h.widened++;
        h.diskBytes += insize;
        h.hostBytes += hostsize;
    }

    void* data = copy != NULL ? copy : indata;
    unsigned int size = copy != NULL ? hostsize : insize;

    if (h.read == NULL)
    {
        *outsize = size;
        return data;
    }

    void* result = h.read(userdata, aid, data, size, outsize);
    if (copy == NULL)
    {
        return result;
    }
    if (h.kind == kWrapTemp || result == NULL)
    {
        if (result != copy)
        {
            iAssetWidenFree(copy);
        }
        return result;
    }
    if (result != copy)
    {
        std::lock_guard<std::mutex> g(sKeptLock);
        void*& kept = sKept[result];
        if (kept != NULL)
        {
            pc_log("[widen] %s %08x: its result already keeps a copy", TypeName(h.type, name), aid);
            iAssetWidenFree(kept);
        }
        kept = copy;
    }
    return result;
}

static void HookUnload(int k, void* userdata, unsigned int aid)
{
    Hook& h = sHooks[k];
    if (h.unload != NULL)
    {
        h.unload(userdata, aid);
    }
    if (iAssetWidenIsCopy(userdata))
    {
        iAssetWidenFree(userdata);
        return;
    }
    void* kept = NULL;
    {
        std::lock_guard<std::mutex> g(sKeptLock);
        std::unordered_map<void*, void*>::iterator it = sKept.find(userdata);
        if (it != sKept.end())
        {
            kept = it->second;
            sKept.erase(it);
        }
    }
    iAssetWidenFree(kept);
}

template <int K>
static void* ReadHook(void* userdata, unsigned int aid, void* indata, unsigned int insize, unsigned int* outsize)
{
    return HookRead(K, userdata, aid, indata, insize, outsize);
}

template <int K>
static void UnloadHook(void* userdata, unsigned int aid)
{
    HookUnload(K, userdata, aid);
}

static const ReadFn sReadHooks[] = { ReadHook<0>, ReadHook<1>, ReadHook<2>, ReadHook<3> };
static const UnloadFn sUnloadHooks[] = { UnloadHook<0>, UnloadHook<1>, UnloadHook<2>, UnloadHook<3> };

static_assert(sizeof(sReadHooks) / sizeof(sReadHooks[0]) == sizeof(sHooks) / sizeof(sHooks[0]),
              "one read hook per type");
static_assert(sizeof(sUnloadHooks) / sizeof(sUnloadHooks[0]) == sizeof(sHooks) / sizeof(sHooks[0]),
              "one unload hook per type");

// One line at exit: what was widened, what was read as it is, copies alive.
static void ReportAtExit()
{
    char line[512];
    size_t n = 0;
    char name[5];
    unsigned long long disk = 0, host = 0;

    n += snprintf(line + n, sizeof(line) - n, "[widen] at exit:");
    for (int k = 0; k < NUM_HOOKS && n < sizeof(line); k++)
    {
        const Hook& h = sHooks[k];
        disk += h.diskBytes;
        host += h.hostBytes;
        if (h.widened == 0 && h.asIs == 0)
        {
            continue;
        }
        n += snprintf(line + n, sizeof(line) - n, " %s %u(+%u as is)", TypeName(h.type, name), h.widened, h.asIs);
    }
    unsigned int live, bytes, peak;
    iAssetWidenStats(&live, &bytes, &peak);
    if (n < sizeof(line))
    {
        snprintf(line + n, sizeof(line) - n, "; %llu KB -> %llu KB; %u copies alive, %u KB (peak %u KB)",
                 disk / 1024, host / 1024, live, bytes / 1024, peak / 1024);
    }
    pc_log("%s", line);
}

extern "C" void iAssetHooksInstall(void* handlers)
{
    if (sizeof(void*) != 8 || handlers == NULL)
    {
        return; // 32-bit: every slot is pointer-sized already
    }
    if (!iAssetWidenType(FOURCC('A', 'T', 'B', 'L')))
    {
        return; // widening switched off (NO100F_WIDEN=0); iAssetWidenInit said so
    }

    static bool sAtExit;
    int installed = 0;
    for (int k = 0; k < NUM_HOOKS; k++)
    {
        PackerAssetType* t = (PackerAssetType*)handlers;
        while (t->typetag != 0 && t->typetag != sHooks[k].type)
        {
            t++;
        }
        char name[5];
        if (t->typetag == 0)
        {
            pc_log("[widen] no %s handler in the game's table", TypeName(sHooks[k].type, name));
            continue;
        }
        if (t->readXForm == sReadHooks[k])
        {
            installed++; // already installed
            continue;
        }
        if (sHooks[k].kind == kWrapTemp && t->readXForm == NULL)
        {
            pc_log("[widen] %s has no readXForm to wrap", TypeName(sHooks[k].type, name));
            continue;
        }
        sHooks[k].read = t->readXForm;
        sHooks[k].unload = t->assetUnloaded;
        t->readXForm = sReadHooks[k];
        t->assetUnloaded = sUnloadHooks[k];
        installed++;
    }

    pc_log("[widen] hooks on %d of %d asset types", installed, NUM_HOOKS);
    if (!sAtExit)
    {
        sAtExit = true;
        atexit(ReportAtExit);
    }
}
