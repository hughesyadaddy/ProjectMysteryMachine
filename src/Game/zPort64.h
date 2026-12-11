#ifndef ZPORT64_H
#define ZPORT64_H

// 64-bit port helpers for src/Game (shard s2_x64_game).
//
// Game TUs carry their own partial copies of engine structs. Several of them
// used to reach fields through raw x86 byte offsets or `unsigned char pad[N]`
// blocks that stand in for pointers. The views below spell those prefixes out
// with real pointer members, so the offsets follow the host ABI: the x86
// build keeps the exact original layout (checked by the asserts at the
// bottom), and 64-bit builds get the natural layout pc/rw and Core use.

#include "zPortTypes.h"
#include "zEnt.h"
#include <stddef.h>

// ---------------------------------------------------------------- RenderWare
// Prefixes of the pc/rw/rwcore.h layouts (the game's RenderWare build).

class zRwObjectView
{
public:
    unsigned char type, subType, flags, privateFlags; // 0x0
    void* parent;                                     // 0x4
};

class zRwObjectHasFrameView
{
public:
    zRwObjectView object; // 0x0
    void* lFrame[2];      // 0x8  RwLLLink
    void* sync;           // 0x10
};

// RpAtomic up to (not including) geometry.
class zRpAtomicHead
{
public:
    zRwObjectHasFrameView object; // 0x0
    void* repEntry;               // 0x14
};

// RpAtomic up to renderCallBack.
class zRpAtomicView
{
public:
    zRpAtomicHead head;                 // 0x0
    void* geometry;                     // 0x18
    float boundingSphere[4];            // 0x1C  center xyz, radius
    float worldBoundingSphere[4];       // 0x2C
    void* clump;                        // 0x3C
    void* inClumpLink[2];               // 0x40
    void* (*renderCallBack)(void*);     // 0x48
};

// RpGeometry up to (not including) matList.
class zRpGeometryHead
{
public:
    zRwObjectView object;               // 0x0
    unsigned int flags;                 // 0x8
    unsigned short lockedSinceLastInst; // 0xC
    signed short refCount;              // 0xE
    signed int numTriangles;            // 0x10
    signed int numVertices;             // 0x14
    signed int numMorphTargets;         // 0x18
    signed int numTexCoordSets;         // 0x1C
};

class zRpMorphTargetView
{
public:
    void* parentGeom;        // 0x0
    float boundingSphere[4]; // 0x4  center xyz, radius
};

// RpGeometry up to morphTarget.
class zRpGeometryView
{
public:
    zRpGeometryHead head;            // 0x0
    void* matListMaterials;          // 0x20 RpMaterialList
    signed int matListNum;           // 0x24
    signed int matListSpace;         // 0x28
    void* triangles;                 // 0x2C
    void* preLitLum;                 // 0x30
    void* texCoords[8];              // 0x34
    float ignoredSurfaceProps[3];    // 0x54
    void* mesh;                      // 0x60
    void* repEntry;                  // 0x64
    zRpMorphTargetView* morphTarget; // 0x68
};

// RpWorld up to (not including) matList.
class zRpWorldHead
{
public:
    zRwObjectView object;   // 0x0
    unsigned int flags;     // 0x8
    signed int renderOrder; // 0xC
};

// RpWorld up to (not including) directionalLightList.
class zRpWorldLightsHead
{
public:
    zRpWorldHead head;          // 0x0
    void* matListMaterials;     // 0x10
    signed int matListNum;      // 0x14
    signed int matListSpace;    // 0x18
    void* rootSector;           // 0x1C
    signed int numTexCoordSets; // 0x20
    signed int numClumpsInWorld; // 0x24
    void* currentClumpLink;     // 0x28
    void* clumpList[2];         // 0x2C
    void* lightList[2];         // 0x34
};

// RpWorld up to boundingBox.
class zRpWorldView
{
public:
    zRpWorldLightsHead head;        // 0x0
    void* directionalLightList[2];  // 0x3C
    float worldOrigin[3];           // 0x44
    float boundingBox[6];           // 0x50 sup xyz, inf xyz (_xBox upper/lower)
};

// RpLight up to (not including) inWorld.
class zRpLightHead
{
public:
    zRwObjectHasFrameView object;  // 0x0
    float radius;                  // 0x14
    float color[4];                // 0x18
    float minusCosAngle;           // 0x28
    void* worldSectorsInLight[2];  // 0x2C
};

// ---------------------------------------------------------------- game objects

// _xMovePoint (xMovePoint.h) up to pos.
class zMovePointView : public xBase
{
public:
    void* asset;  // 0x10
    _xVec3* pos;  // 0x14
};

// zSFX (zSFX.cpp).
class zSFXView : public xBase
{
public:
    void* asset;         // 0x10 zSFXAsset*
    unsigned int sndID;  // 0x14
};

// zParSys (zParSys.cpp).
class zParSysView : public xBase
{
public:
    void* tasset;          // 0x10
    unsigned int cmdCount; // 0x14
    void* cmd;             // 0x18
    void* parent;          // 0x1C
    void* group;           // 0x20
    unsigned char visible; // 0x24
};

// _zEntPickup (zEntPickup.cpp) up to state.
class zEntPickupHead : public _zEnt
{
public:
    unsigned int state; // 0xEC
};

// st_zEntVillain (zEntVillain.cpp) up to (not including) tag_vert. Enum
// members are spelled as signed int (same size).
class zEntVillainHead : public _zEnt
{
public:
    void* vhf;                 // 0xEC
    signed int ability;        // 0xF0
    signed int abl_atak;       // 0xF4
    signed int abl_dtct;       // 0xF8
    signed int abl_move;       // 0xFC
    signed int abl_spyk;       // 0x100
    signed int abl_vuln;       // 0x104
    signed int typ_person;     // 0x108
    signed int flg_misc;       // 0x10C
    signed int mode;           // 0x110
    signed int goal;           // 0x114
    signed int goaldflt;       // 0x118
    signed int standby;        // 0x11C
    signed int anim_playing;   // 0x120
    signed int anim_playsync;  // 0x124
    signed int anim_playnext;  // 0x128
    float anim_loopmult;       // 0x12C
    _xVec3 sanim_idle;         // 0x130
    _xVec3 sanim_move;         // 0x13C
    _xVec3 sanim_chase;        // 0x148
    float spd_move;            // 0x154
    float spd_chase;           // 0x158
    float spd_turn;            // 0x15C
    float ds2_detect;          // 0x160
    float fov_detect;          // 0x164
    float hyt_detect;          // 0x168
    float hyt_dtctoff;         // 0x16C
    float ds2_pursue;          // 0x170
    float spd_lob;             // 0x174
    float dst_lob;             // 0x178
    signed int cnt_lobSalvo;   // 0x17C
    unsigned int prjTypeID;    // 0x180
    _xVec3 vec_lobSpin;        // 0x184
    float dst_extend;          // 0x190
    float wid_extend;          // 0x194
    float spd_extend;          // 0x198
    _xVec3 pos_exttgt;         // 0x19C
    float ang_wander;          // 0x1A8
    float fac_lobarc;          // 0x1AC
    float fac_lobheavy;        // 0x1B0
};

// xAnimPlay -> xAnimSingle -> xAnimState prefixes (xAnim.cpp layouts).
class zAnimStateView
{
public:
    void* Next;             // 0x0
    char* Name;             // 0x4
    unsigned int ID;        // 0x8
    unsigned int Flags;     // 0xC
    unsigned int UserFlags; // 0x10
};

class zAnimSingleView
{
public:
    unsigned int SingleFlags; // 0x0
    zAnimStateView* State;    // 0x4
};

class zAnimPlayView
{
public:
    void* Next;               // 0x0
    unsigned short NumSingle; // 0x4
    unsigned short BoneCount; // 0x6
    zAnimSingleView* Single;  // 0x8
};

// Sound owners: the sound layer keys voices by a 32-bit owner id derived from
// an object pointer (plus a small channel in the low bits). Use the same
// truncation everywhere so ids still match on 64-bit hosts.
#define ZSND_OWNER(p) ((unsigned int)(UPtr)(p))

// ---------------------------------------------------------------- x86 checks
#if !PC_PTR64
#define ZPORT64_OFF(T, f, off) PC_STATIC_ASSERT(offsetof(T, f) == (off), #T "." #f " x86 offset")
ZPORT64_OFF(zRpAtomicView, geometry, 0x18);
ZPORT64_OFF(zRpAtomicView, worldBoundingSphere, 0x2C);
ZPORT64_OFF(zRpAtomicView, renderCallBack, 0x48);
ZPORT64_OFF(zRpGeometryView, matListMaterials, 0x20);
ZPORT64_OFF(zRpGeometryView, texCoords, 0x34);
ZPORT64_OFF(zRpGeometryView, morphTarget, 0x68);
ZPORT64_OFF(zRpMorphTargetView, boundingSphere, 0x4);
ZPORT64_OFF(zRpWorldLightsHead, matListMaterials, 0x10);
PC_STATIC_ASSERT(sizeof(zRpWorldLightsHead) == 0x3C, "zRpWorldLightsHead x86 size");
ZPORT64_OFF(zRpWorldView, worldOrigin, 0x44);
ZPORT64_OFF(zRpWorldView, boundingBox, 0x50);
PC_STATIC_ASSERT(sizeof(zRpLightHead) == 0x34, "zRpLightHead x86 size");
PC_STATIC_ASSERT(sizeof(zMovePointView) == 0x18, "zMovePointView x86 size");
PC_STATIC_ASSERT(sizeof(zSFXView) == 0x18, "zSFXView x86 size");
PC_STATIC_ASSERT(sizeof(zParSysView) == 0x28, "zParSysView x86 size");
PC_STATIC_ASSERT(sizeof(_zEnt) == 0xEC, "_zEnt x86 size");
PC_STATIC_ASSERT(sizeof(zEntVillainHead) == 0x1B4, "zEntVillainHead x86 size");
ZPORT64_OFF(zEntVillainHead, goal, 0x114);
ZPORT64_OFF(zEntVillainHead, spd_move, 0x154);
ZPORT64_OFF(zMovePointView, pos, 0x14);
ZPORT64_OFF(zSFXView, asset, 0x10);
ZPORT64_OFF(zEntPickupHead, state, 0xEC);
ZPORT64_OFF(zAnimStateView, UserFlags, 0x10);
ZPORT64_OFF(zAnimSingleView, State, 0x4);
ZPORT64_OFF(zAnimPlayView, Single, 0x8);
#undef ZPORT64_OFF
#else
// 64-bit: must match the natural layouts pc/rw/rwcore.h asserts (S4).
#define ZPORT64_OFF(T, f, off) PC_STATIC_ASSERT(offsetof(T, f) == (off), #T "." #f " 64-bit offset")
ZPORT64_OFF(zRpAtomicView, geometry, 0x30);
ZPORT64_OFF(zRpAtomicView, renderCallBack, 0x70);
ZPORT64_OFF(zRpGeometryView, matListMaterials, 0x28);
ZPORT64_OFF(zRpGeometryView, texCoords, 0x48);
ZPORT64_OFF(zRpGeometryView, morphTarget, 0xA8);
ZPORT64_OFF(zRpWorldView, worldOrigin, 0x70);
PC_STATIC_ASSERT(sizeof(zRpLightHead) == 0x50, "zRpLightHead 64-bit size");
#undef ZPORT64_OFF
#endif
#endif // ZPORT64_H
