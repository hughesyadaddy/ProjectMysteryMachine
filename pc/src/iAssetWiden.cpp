// Asset widening (shard s3_asset_widen): copy-at-load transforms that turn the
// 32-bit on-disc layout of an asset into the host's layout on a 64-bit host.
// Contract: pc/include/iAssetWiden.h. Packer hooks: pc/src/iAssetHooks.cpp.
//
// Approach after aidp2/tssm-ports (iAssetWiden.cpp) and joeyballentine/bfbb
// treedome (zAssetTypes.cpp, CTOC/VOLU/morph readers), both CC0, rewritten
// for Night of 100 Frights' structs.
//
// Why: the game reads several asset types in place through structs that hold
// pointers (or 32-bit slots it later overwrites with pointers). On a 32-bit
// host those slots are 4 bytes, as on disc. On a 64-bit host the struct is
// wider than the record, so every field after the first pointer is read from
// the wrong place. Each such asset is copied, as it is loaded (after
// pc_swap_asset put it in host byte order), into the host layout: the same
// fields in the same order, every pointer slot 8 bytes holding the disc value
// zero-extended, and offsets that point inside the asset moved with the data.
//
// What is widened (audit of every HIP of the GameCube disc, 91 files):
//
//   ATBL  340  xAnimAssetTable: raw ids -> void*[], xAnimAssetFile::RawData
//              (offset 0x10) -> 8-byte slot holding the moved index array's
//              offset, index arrays -> void*[], EffectOffset re-based.
//   CTOC    7  cutscene TOC: xCutsceneData's FileOffset/DataPtr union grows
//              to 8 bytes; HeaderSize grows with it (records padded to 8).
//   VOLU  164  zVolumeAsset: _xBound::mat (NULL on disc, 164/164) forces the
//              bound to 8-byte alignment, so the struct is 0x60 vs 0x50 and the
//              links behind it move.
//   ANIM   34  of 3,767: 'QSPM' morph sequences only (xMorphFrame::Model,
//              Targets[4] and the asset-id list become pointer slots). The
//              3,733 'SKB1' skeletal animations hold no pointers: read as-is.
//
// Audited clean (no pointers, no 32-bit offsets the game turns into pointers):
//   MPHT 12   xMorphTargetFile header + s16 vertex data.
//   MINF 428  xModelAssetInfo + xModelAssetInst[] + zAssetModelParam bytes.
//   SNDI 91   iSndInfoAsset + sDSPADPCM[] (0x64, all integer fields).
//   PARS 318  zParSysAsset + xParCmd* records (all integer/float fields).
//
// Each transform runs twice: once to measure (no buffer) and once to write.

#include "iAssetWiden.h"
#include "iAssetHooks.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <mutex>
#include <unordered_map>

extern "C" void pc_log(const char* fmt, ...);

#define WIDE_64 (sizeof(void*) == 8)

// A field's disc offset / a struct's disc size, checked where the host struct
// is the disc layout (a 32-bit host).
#define DISK_AT(T, field, off)                                                                     \
    static_assert(WIDE_64 || offsetof(T, field) == (off), #T "::" #field " is not at " #off)
#define DISK_SIZE(T, size) static_assert(WIDE_64 || sizeof(T) == (size), #T " is not " #size)

#define FOURCC(a, b, c, d) ((uint32_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

// ---------------------------------------------------------------------------
// Host layouts. The game declares these classes inside its .cpp files, so they
// are mirrored here member for member (same types, same order); the host
// compiler then lays them out exactly as it lays out the game's.

namespace wl
{
    // src/Game/zAssetTypes.cpp
    struct AnimAssetTable
    {
        uint32_t Magic, NumRaw, NumFiles, NumStates, ConstructFunc;
    };
    struct AnimAssetFile
    {
        uint32_t FileFlags;
        float Duration;
        float TimeOffset;
        uint16_t NumAnims[2];
        void** RawData;
        int32_t Physics;
        int32_t StartPose;
        int32_t EndPose;
    };
    struct AnimAssetState
    {
        uint32_t StateID, FileIndex, EffectCount, EffectOffset;
        float Speed;
    };

    // Cutscene TOC (BfBB xCutscene.h; Scooby's xCutscene.cpp is a stub today).
    struct CutsceneInfo
    {
        uint32_t Magic, AssetID, NumData, NumTime, MaxModel, MaxBufEven, MaxBufOdd, HeaderSize,
            VisCount, VisSize, BreakCount, pad;
        char SoundLeft[16];
        char SoundRight[16];
    };
    struct CutsceneData
    {
        uint32_t DataType, AssetID, ChunkSize;
        union
        {
            uint32_t FileOffset;
            void* DataPtr;
        };
    };

    // src/Core/x/xBase.h, xMath3.h, xQuickCull.h, xBound.h, src/Game/zVolume.cpp
    struct BaseAsset
    {
        uint32_t id;
        uint8_t baseType, linkCount;
        uint16_t baseFlags;
    };
    struct Vec3
    {
        float x, y, z;
    };
    struct Sphere
    {
        Vec3 center;
        float r;
    };
    struct Box
    {
        Vec3 upper, lower;
    };
    struct BBox
    {
        Vec3 center;
        Box box;
    };
    struct Cylinder
    {
        Vec3 center;
        float r, h;
    };
    struct QCData
    {
        uint32_t xmask, ymask, zmask;
    };
    struct Bound
    {
        uint8_t type;
        uint8_t pad[3];
        union
        {
            Sphere sph;
            BBox box;
            Cylinder cyl;
        };
        void* mat; // _xMat4x3*
        QCData qcd;
    };
    struct VolumeAsset
    {
        BaseAsset base; // the game derives from p2BaseAsset: same layout
        uint32_t flags;
        Bound bound;
        float rot, xpivot, zpivot;
    };

    // src/Core/x/xMorph.cpp
    struct MorphSeqFile
    {
        uint32_t Magic, Flags, TimeCount, ModelCount;
    };
    struct MorphFrame
    {
        void* Model; // RpAtomic*
        float RecipTime;
        float Scale;
        uint16_t Flags;
        uint16_t NumVerts;
        int16_t* Targets[4];
        int16_t WeightStart[4];
        int16_t WeightEnd[4];
    };
} // namespace wl

DISK_SIZE(wl::AnimAssetTable, 20);
DISK_SIZE(wl::AnimAssetFile, 32);
DISK_AT(wl::AnimAssetFile, RawData, 0x10);
DISK_AT(wl::AnimAssetFile, Physics, 0x14);
DISK_SIZE(wl::AnimAssetState, 20);
DISK_AT(wl::AnimAssetState, EffectOffset, 0xC);
DISK_SIZE(wl::CutsceneInfo, 0x50);
DISK_AT(wl::CutsceneInfo, NumData, 0x8);
DISK_AT(wl::CutsceneInfo, HeaderSize, 0x1C);
DISK_SIZE(wl::CutsceneData, 16);
DISK_AT(wl::CutsceneData, FileOffset, 12);
DISK_SIZE(wl::Bound, 0x38);
DISK_AT(wl::Bound, mat, 0x28);
DISK_AT(wl::Bound, qcd, 0x2C);
DISK_SIZE(wl::VolumeAsset, 0x50);
DISK_AT(wl::VolumeAsset, bound, 0xC);
DISK_AT(wl::VolumeAsset, rot, 0x44);
DISK_SIZE(wl::MorphSeqFile, 16);
DISK_SIZE(wl::MorphFrame, 48);
DISK_AT(wl::MorphFrame, RecipTime, 4);
DISK_AT(wl::MorphFrame, Targets, 16);
DISK_AT(wl::MorphFrame, WeightStart, 32);
static_assert(sizeof(wl::CutsceneData::FileOffset) == 4, "FileOffset is a word");
static_assert(sizeof(void*) == 4 || offsetof(wl::VolumeAsset, bound) == 0x10,
              "64-bit zVolumeAsset bound is expected at 0x10");
static_assert(sizeof(void*) == 4 || sizeof(wl::VolumeAsset) == 0x60,
              "64-bit zVolumeAsset is expected to be 0x60");

// ---------------------------------------------------------------------------
// The copies

static void* DefaultAlloc(unsigned long long n)
{
    return malloc((size_t)n);
}

static void DefaultFree(void* p)
{
    free(p);
}

static void* (*sAlloc)(unsigned long long) = DefaultAlloc;
static void (*sFree)(void*) = DefaultFree;

namespace
{
    struct CopyInfo
    {
        void* raw;
        uint32_t size;
    };
} // namespace

static std::mutex sLock;
static std::unordered_map<const void*, CopyInfo> sLive;
static uint32_t sLiveBytes;
static uint32_t sPeakBytes;
static bool sInit;
static bool sEnabled = true;
static bool sLog;

// A zeroed buffer whose address is `phase` bytes past a multiple of 16, so a
// struct the game finds at phase + 8n bytes in is 8-aligned.
static uint8_t* CopyAlloc(uint32_t size, uint32_t phase)
{
    uint8_t* raw = (uint8_t*)sAlloc((unsigned long long)size + 32);
    if (raw == NULL)
    {
        return NULL;
    }
    uint8_t* p = (uint8_t*)(((uintptr_t)raw + 15) & ~(uintptr_t)15) + phase;
    memset(p, 0, size);

    std::lock_guard<std::mutex> g(sLock);
    CopyInfo info = { raw, size };
    sLive[p] = info;
    sLiveBytes += size;
    if (sLiveBytes > sPeakBytes)
    {
        sPeakBytes = sLiveBytes;
    }
    return p;
}

extern "C" void iAssetWidenFree(void* copy)
{
    if (copy == NULL)
    {
        return;
    }
    void* raw;
    {
        std::lock_guard<std::mutex> g(sLock);
        std::unordered_map<const void*, CopyInfo>::iterator it = sLive.find(copy);
        if (it == sLive.end())
        {
            return;
        }
        raw = it->second.raw;
        sLiveBytes -= it->second.size;
        sLive.erase(it);
    }
    sFree(raw);
}

extern "C" int iAssetWidenIsCopy(const void* p)
{
    if (p == NULL)
    {
        return 0;
    }
    std::lock_guard<std::mutex> g(sLock);
    return sLive.count(p) != 0;
}

extern "C" void iAssetWidenStats(unsigned int* live, unsigned int* bytes, unsigned int* peakBytes)
{
    std::lock_guard<std::mutex> g(sLock);
    if (live)
        *live = (unsigned int)sLive.size();
    if (bytes)
        *bytes = sLiveBytes;
    if (peakBytes)
        *peakBytes = sPeakBytes;
}

extern "C" void iAssetWidenSetAllocator(void* (*allocFn)(unsigned long long), void (*freeFn)(void*))
{
    std::lock_guard<std::mutex> g(sLock);
    if (!sLive.empty())
    {
        pc_log("[widen] allocator changed with %u copies alive; ignored", (unsigned)sLive.size());
        return;
    }
    sAlloc = allocFn ? allocFn : DefaultAlloc;
    sFree = freeFn ? freeFn : DefaultFree;
}

// ---------------------------------------------------------------------------
// Reading the disc layout and writing the host's

namespace
{
    struct In
    {
        const uint8_t* p;
        uint32_t size;

        bool has(uint64_t off, uint64_t n) const
        {
            return off <= size && n <= size - off;
        }
        uint32_t u32(uint32_t off) const
        {
            uint32_t v;
            memcpy(&v, p + off, 4);
            return v;
        }
        uint16_t u16(uint32_t off) const
        {
            uint16_t v;
            memcpy(&v, p + off, 2);
            return v;
        }
    };

    // Writes at `pos` bytes from the copy's start; only measures when `base`
    // is NULL. `phase` is the copy's address modulo 16 (a transform picks it in
    // the measuring pass, before its first write).
    struct Out
    {
        uint8_t* base;
        uint32_t pos;
        uint32_t phase;

        uint32_t put(const void* src, uint32_t n)
        {
            uint32_t at = pos;
            if (base != NULL && n != 0)
            {
                memcpy(base + pos, src, n);
            }
            pos += n;
            return at;
        }
        uint32_t skip(uint32_t n)
        {
            uint32_t at = pos;
            pos += n; // the copy is zeroed
            return at;
        }
        void align(uint32_t a)
        {
            while ((phase + pos) % a)
            {
                pos++;
            }
        }
        void ptr(uint32_t off, uintptr_t value)
        {
            if (base != NULL)
            {
                memcpy(base + off, &value, sizeof(value));
            }
        }
        void word(uint32_t off, uint32_t value)
        {
            if (base != NULL)
            {
                memcpy(base + off, &value, 4);
            }
        }
    };

    // One piece of a record: `len` bytes at disc offset `disk` go to host
    // offset `host`; a pointer slot (len 4, isPtr) becomes a pointer-sized
    // slot holding the disc word zero-extended.
    struct Move
    {
        uint32_t disk;
        uint32_t host;
        uint32_t len;
        bool isPtr;
    };

#define MV_BYTES(diskOff, T, field, n) { (diskOff), (uint32_t)offsetof(T, field), (n), false }
#define MV_PTR(diskOff, T, field) { (diskOff), (uint32_t)offsetof(T, field), 4, true }

    // One record of host size `hostSize` built from the disc bytes at `at`.
    uint32_t Record(Out& o, const In& in, uint32_t at, uint32_t hostSize, const Move* moves, size_t n)
    {
        uint32_t start = o.skip(hostSize);
        if (o.base == NULL)
        {
            return start;
        }
        uint8_t* dst = o.base + start;
        for (size_t i = 0; i < n; i++)
        {
            const Move& m = moves[i];
            if (m.isPtr)
            {
                uintptr_t v = in.u32(at + m.disk);
                memcpy(dst + m.host, &v, sizeof(v));
            }
            else
            {
                memcpy(dst + m.host, in.p + at + m.disk, m.len);
            }
        }
        return start;
    }
} // namespace

#define FAIL(why)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        *reason = why;                                                                             \
        return false;                                                                              \
    } while (0)

// ---------------------------------------------------------------------------
// ATBL: an animation table, resolved in place by ATBL_Read (zAssetTypes.cpp):
// the raw ids into pointers, each file's RawData byte offset into a pointer to
// an index array, the indices into pointers. Effects are found by byte offsets
// from the table's start.
//
//     disc                               host
//     xAnimAssetTable (20)               the same (copy at phase 4, so the
//                                        void* array behind it is 8-aligned)
//     U32 raw id x NumRaw                void* x NumRaw (id zero-extended)
//     xAnimAssetFile x NumFiles (32)     xAnimAssetFile (40); RawData = the
//                                        offset of its index array below
//     xAnimAssetState x NumStates (20)   the same; EffectOffset re-based
//     tail (index arrays, effects)       the same bytes
//                                        void* index array per file (8-aligned)
//
// ATBL_Read builds an xAnimTable and keeps nothing of the asset
// (xAnimFileNewBilinear copies the raw pointers), so the copy is temporary.

static const Move kATBLFile[] = {
    MV_BYTES(0, wl::AnimAssetFile, FileFlags, 16),
    MV_PTR(16, wl::AnimAssetFile, RawData),
    MV_BYTES(20, wl::AnimAssetFile, Physics, 12),
};

static bool WidenATBL(Out& o, const In& in, const char** reason)
{
    o.phase = 4;
    if (!in.has(0, 20))
    {
        FAIL("shorter than its table header");
    }

    uint32_t numRaw = in.u32(4);
    uint32_t numFiles = in.u32(8);
    uint32_t numStates = in.u32(12);
    if (numRaw > 0x10000 || numFiles > 0x10000 || numStates > 0x10000)
    {
        FAIL("implausible counts");
    }
    uint32_t diskRaw = 20;
    uint32_t diskFiles = diskRaw + 4 * numRaw;
    uint32_t diskStates = diskFiles + 32 * numFiles;
    uint32_t diskTail = diskStates + 20 * numStates;
    if (!in.has(0, diskTail))
    {
        FAIL("counts larger than the asset");
    }

    o.put(in.p, 20);
    for (uint32_t i = 0; i < numRaw; i++)
    {
        uintptr_t id = in.u32(diskRaw + 4 * i);
        o.put(&id, sizeof(id));
    }

    uint32_t hostFiles = o.pos;
    for (uint32_t i = 0; i < numFiles; i++)
    {
        Record(o, in, diskFiles + 32 * i, sizeof(wl::AnimAssetFile), kATBLFile,
               sizeof(kATBLFile) / sizeof(kATBLFile[0]));
    }

    uint32_t hostStates = o.put(in.p + diskStates, 20 * numStates);
    uint32_t hostTail = o.put(in.p + diskTail, in.size - diskTail);

    for (uint32_t i = 0; i < numStates; i++)
    {
        uint32_t rec = diskStates + 20 * i;
        uint32_t effectCount = in.u32(rec + 8);
        uint32_t effectOffset = in.u32(rec + 12);
        if (effectCount != 0)
        {
            if (effectOffset < diskTail || effectOffset >= in.size)
            {
                FAIL("an effect outside the asset's tail");
            }
            o.word(hostStates + 20 * i + 12, effectOffset - diskTail + hostTail);
        }
    }

    for (uint32_t i = 0; i < numFiles; i++)
    {
        uint32_t rec = diskFiles + 32 * i;
        uint32_t count = (uint32_t)in.u16(rec + 12) * in.u16(rec + 14);
        uint32_t indexOffset = in.u32(rec + 16);
        if (!in.has(indexOffset, 4ull * count))
        {
            FAIL("a file's raw index array outside the asset");
        }
        o.align(8);
        uint32_t hostIndex = o.pos;
        for (uint32_t k = 0; k < count; k++)
        {
            uintptr_t index = in.u32(indexOffset + 4 * k);
            o.put(&index, sizeof(index));
        }
        o.ptr(hostFiles + (uint32_t)sizeof(wl::AnimAssetFile) * i +
                  (uint32_t)offsetof(wl::AnimAssetFile, RawData),
              hostIndex);
    }
    return true;
}

// ---------------------------------------------------------------------------
// CTOC: the cutscene table of contents. A count, then one record per cutscene:
// an xCutsceneInfo (0x50), NumData xCutsceneData (16 on disc), and a tail of
// words and characters (chunk times, visibility, breaks) that ends at
// HeaderSize. Only xCutsceneData changes width: its last member is a union of
// the file offset on disc and the pointer the cutscene player writes over it.
// HeaderSize grows with it so a walk over the copy still steps one record at
// a time; each record is padded to 8 so every data array stays 8-aligned.
//
// CTOC is not byte-swapped by pc_swap_asset: on the disc it is already
// little-endian (all 7 Scooby CTOCs walk exactly to their size that way).

static const Move kCTOCData[] = {
    MV_BYTES(0, wl::CutsceneData, DataType, 12),
    MV_PTR(12, wl::CutsceneData, FileOffset),
};

static bool WidenCTOC(Out& o, const In& in, const char** reason)
{
    // The first data array is at 4 + 0x50: 8-aligned at phase 4.
    o.phase = 4;
    if (!in.has(0, 4))
    {
        FAIL("shorter than its count");
    }

    uint32_t count = in.u32(0);
    if (count > 0x1000)
    {
        FAIL("implausible cutscene count");
    }
    o.put(in.p, 4);

    uint32_t at = 4;
    for (uint32_t i = 0; i < count; i++)
    {
        if (!in.has(at, sizeof(wl::CutsceneInfo)))
        {
            FAIL("a cutscene record past the end");
        }
        if (memcmp(in.p + at, "CTSN", 4) != 0)
        {
            FAIL("a cutscene record without its CTSN magic");
        }
        uint32_t numData = in.u32(at + 0x8);
        uint32_t headerSize = in.u32(at + 0x1C);
        if (numData > 0x10000 || headerSize < 0x50 + 16ull * numData || !in.has(at, headerSize))
        {
            FAIL("a cutscene record's HeaderSize does not fit its data");
        }

        uint32_t hostRec = o.put(in.p + at, 0x50);
        for (uint32_t j = 0; j < numData; j++)
        {
            Record(o, in, at + 0x50 + 16 * j, sizeof(wl::CutsceneData), kCTOCData,
                   sizeof(kCTOCData) / sizeof(kCTOCData[0]));
        }
        uint32_t tail = headerSize - 0x50 - 16 * numData;
        o.put(in.p + at + 0x50 + 16 * numData, tail);
        o.align(8);
        o.word(hostRec + 0x1C, o.pos - hostRec);
        at += headerSize;
    }

    if (at < in.size)
    {
        o.put(in.p + at, in.size - at);
    }
    return true;
}

// ---------------------------------------------------------------------------
// VOLU: one zVolumeAsset and its links. _xBound::mat is NULL on disc (the game
// never sets it for volumes), but it pushes qcd and the bound itself to 8-byte
// alignment, so the struct is 0x60 bytes here against the disc's 0x50 and the
// links (vol->asset + 1) move with it. zVolumeSetup writes the quick-cull
// masks back into the asset through this struct.

static const Move kVOLU[] = {
    MV_BYTES(0x00, wl::VolumeAsset, base, 0xC),             // base + flags
    MV_BYTES(0x0C, wl::VolumeAsset, bound, 0x28),           // type, pad, shape
    MV_PTR(0x34, wl::VolumeAsset, bound.mat),               // mat
    MV_BYTES(0x38, wl::VolumeAsset, bound.qcd, 0xC),        // quick cull
    MV_BYTES(0x44, wl::VolumeAsset, rot, 0xC),              // rot, xpivot, zpivot
};

static bool WidenVOLU(Out& o, const In& in, const char** reason)
{
    o.phase = 0;
    if (!in.has(0, 0x50))
    {
        FAIL("shorter than a zVolumeAsset");
    }
    uint32_t links = in.p[5];
    if (in.size != 0x50 + 32 * links)
    {
        FAIL("size is not a zVolumeAsset and its links");
    }
    Record(o, in, 0, sizeof(wl::VolumeAsset), kVOLU, sizeof(kVOLU) / sizeof(kVOLU[0]));
    o.put(in.p + 0x50, 32 * links);
    return true;
}

// ---------------------------------------------------------------------------
// ANIM: an 'SKB1' skeletal animation holds no pointers and is read as it is. A
// 'QSPM' morph sequence is
//
//     xMorphSeqFile (16), F32 time x TimeCount,
//     xMorphFrame x TimeCount (48 on disc), U32 asset id x ModelCount * 2,
//     then the model names (bytes)
//
// and xMorphSeqSetup (xMorph.cpp) replaces Model, Targets[4] and the asset
// ids in place with the pointers they resolve to, so all three are pointer
// slots here. The frame array follows the times with no padding, so the copy's
// phase is picked to put it on an 8-byte boundary.

static const Move kMorphFrame[] = {
    MV_PTR(0, wl::MorphFrame, Model),
    MV_BYTES(4, wl::MorphFrame, RecipTime, 12), // RecipTime, Scale, Flags, NumVerts
    MV_PTR(16, wl::MorphFrame, Targets[0]),
    MV_PTR(20, wl::MorphFrame, Targets[1]),
    MV_PTR(24, wl::MorphFrame, Targets[2]),
    MV_PTR(28, wl::MorphFrame, Targets[3]),
    MV_BYTES(32, wl::MorphFrame, WeightStart, 16), // WeightStart[4], WeightEnd[4]
};
DISK_AT(wl::MorphFrame, WeightEnd, 40);
static_assert(offsetof(wl::MorphFrame, WeightEnd) == offsetof(wl::MorphFrame, WeightStart) + 8,
              "WeightStart and WeightEnd are one run");
static_assert(offsetof(wl::MorphFrame, NumVerts) + 2 - offsetof(wl::MorphFrame, RecipTime) == 12,
              "RecipTime..NumVerts are one run");

#define MPSQ_MAGIC 0x5153504Du // 'QSPM' in host order after pc_swap_asset

static bool WidenANIM(Out& o, const In& in, const char** reason)
{
    if (!in.has(0, 16) || in.u32(0) != MPSQ_MAGIC)
    {
        *reason = ""; // skeletal (SKB1) or other: no pointers, read as is
        return false;
    }
    uint32_t timeCount = in.u32(8);
    uint32_t modelCount = in.u32(12);
    if (timeCount > 0x100000 || modelCount > 0x100000)
    {
        FAIL("implausible morph counts");
    }
    uint32_t fixed = 16 + 4 * timeCount;
    uint32_t diskFrames = fixed;
    uint32_t diskSlots = diskFrames + 48 * timeCount;
    uint64_t diskNames = (uint64_t)diskSlots + 8ull * modelCount;
    if (!in.has(0, diskNames))
    {
        FAIL("counts larger than the asset");
    }

    o.phase = fixed % 8; // phase + fixed is a multiple of 8
    o.put(in.p, fixed);
    for (uint32_t i = 0; i < timeCount; i++)
    {
        Record(o, in, diskFrames + 48 * i, sizeof(wl::MorphFrame), kMorphFrame,
               sizeof(kMorphFrame) / sizeof(kMorphFrame[0]));
    }
    for (uint32_t i = 0; i < modelCount * 2; i++)
    {
        uintptr_t id = in.u32(diskSlots + 4 * i);
        o.put(&id, sizeof(id));
    }
    o.put(in.p + diskNames, in.size - (uint32_t)diskNames);
    return true;
}

// ---------------------------------------------------------------------------
// The table

namespace
{
    struct TypeEntry
    {
        uint32_t type;
        bool (*widen)(Out&, const In&, const char**);
    };
} // namespace

static const TypeEntry kTypes[] = {
    { FOURCC('A', 'T', 'B', 'L'), WidenATBL },
    { FOURCC('C', 'T', 'O', 'C'), WidenCTOC },
    { FOURCC('V', 'O', 'L', 'U'), WidenVOLU },
    { FOURCC('A', 'N', 'I', 'M'), WidenANIM },
};

static const TypeEntry* FindType(uint32_t type)
{
    for (size_t i = 0; i < sizeof(kTypes) / sizeof(kTypes[0]); i++)
    {
        if (kTypes[i].type == type)
        {
            return &kTypes[i];
        }
    }
    return NULL;
}

static const char* TypeName(uint32_t type, char* buf)
{
    buf[0] = (char)(type >> 24);
    buf[1] = (char)(type >> 16);
    buf[2] = (char)(type >> 8);
    buf[3] = (char)type;
    buf[4] = '\0';
    return buf;
}

extern "C" void iAssetWidenInit(void)
{
    if (sInit)
    {
        return;
    }
    sInit = true;
    const char* env = getenv("NO100F_WIDEN");
    sEnabled = !(env != NULL && strcmp(env, "0") == 0);
    sLog = env != NULL && strcmp(env, "log") == 0;
    if (WIDE_64)
    {
        if (sEnabled)
            pc_log("[widen] copy-at-load for %u asset types (64-bit host)",
                   (unsigned)(sizeof(kTypes) / sizeof(kTypes[0])));
        else
            pc_log("[widen] off (NO100F_WIDEN=0); 64-bit asset reads will be wrong");
    }
}

extern "C" int iAssetWidenType(unsigned int assetType)
{
    if (!WIDE_64)
    {
        return 0;
    }
    iAssetWidenInit();
    return sEnabled && FindType(assetType) != NULL;
}

extern "C" void* iAssetWidenCopy(unsigned int assetType, const void* data, unsigned int size,
                                 unsigned int* outSize, const char** reason)
{
    const char* dummy;
    if (reason == NULL)
        reason = &dummy;
    *reason = "";
    if (outSize)
        *outSize = 0;

    if (!iAssetWidenType(assetType) || data == NULL || size == 0)
    {
        return NULL;
    }
    const TypeEntry* entry = FindType(assetType);

    In in = { (const uint8_t*)data, size };
    Out measure = { NULL, 0, 0 };
    if (!entry->widen(measure, in, reason))
    {
        return NULL;
    }

    uint8_t* copy = CopyAlloc(measure.pos, measure.phase);
    if (copy == NULL)
    {
        *reason = "out of memory";
        return NULL;
    }

    Out write = { copy, 0, measure.phase };
    if (!entry->widen(write, in, reason) || write.pos != measure.pos || write.phase != measure.phase)
    {
        if (**reason == '\0')
        {
            *reason = "the two passes disagree";
        }
        iAssetWidenFree(copy);
        return NULL;
    }

    if (outSize)
        *outSize = write.pos;
    return copy;
}

extern "C" void* iAssetWidenAsset(unsigned int assetType, void* data, unsigned int size, unsigned int* outSize)
{
    const char* why = "";
    unsigned int hostSize = 0;
    void* copy = iAssetWidenCopy(assetType, data, size, &hostSize, &why);
    char name[5];
    if (copy == NULL)
    {
        if (*why != '\0')
        {
            pc_log("[widen] %s (%u bytes): %s; read as it is", TypeName(assetType, name), size, why);
        }
        if (outSize)
            *outSize = size;
        return data;
    }
    if (sLog)
    {
        pc_log("[widen] %s %u -> %u bytes", TypeName(assetType, name), size, hostSize);
    }
    if (outSize)
        *outSize = hostSize;
    return copy;
}
