#ifdef PC_PORT
// PC debug menu actions (pc/src/debug_menu.cpp): level warps and cheats.
// Not part of the GameCube build.
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "xBase.h"
#include "zGlobals.h"
#include "zScene.h"
#include "xEnt.h"
#include "xString.h"
#include "pc_vr.h"

xBase* zSceneFindObject(unsigned int gameID);
void* xSTFindAsset(unsigned int aid, unsigned int* size);
extern "C" void pc_log(const char* fmt, ...);
extern "C" void pc_rw_atomic_spheres(void* atomic, float* out8);
extern "C" const char* pc_dbg_ent_anim(_xEnt* ent);

class zPortalAsset : public p2BaseAsset
{
public:
    unsigned int assetCameraID;
    unsigned int assetMarkerID;
    float ang;
    unsigned int sceneID;
};

class _zPortal : public xBase
{
public:
    zPortalAsset* passet;
};

void zEntPickupCheat_allWarps();
unsigned int zEntPickup_WarpIsOpen(unsigned int idx);
signed int zMenuRunning();
void zEntEvent(char* to, unsigned int toEvent);
signed int zEntPlayer_Damage(xBase* src, unsigned int damage);
void zVarUnlockEndGame();
void zVarUnlockAllMovies();
signed int zGameStateGet();
signed int zGameIsPaused();
void zEntPlayer_GiveScoobySnack(unsigned int quantity);
void zEntPlayer_GiveClue(unsigned int quantity);
unsigned int zVarEntryCB_eVareVarDefeatedMM();
extern "C" int pc_dbg_area_perfect(unsigned int area);
unsigned int zCutSceneNamesTable_getStatus(unsigned int number);
void zSceneGameStatsTally_token();
void zSceneGameStatsTally_clue();
void zSceneGameStatsTally_death();
void zSceneGameStatsTally_scare();
void zVarDefeatMasterMind();

static zPortalAsset sWarpAsset;
static _zPortal sWarpPortal;
static int sInfiniteHealth;

extern "C" {

// Leaves through a portal to the given scene (e.g. 'F010'), landing at the
// scene's normal start. The scene ID's bytes are stored big-endian, as the
// game reads them (see zSceneSwitch).
int pc_dbg_warp(unsigned int sceneID)
{
    if (!globals.sceneCur || globals.sceneCur->pendingPortal || zGameStateGet() != 1)
    {
        return 0;
    }
    memset(&sWarpAsset, 0, sizeof(sWarpAsset));
    unsigned char* id = (unsigned char*)&sWarpAsset.sceneID;
    id[0] = (unsigned char)(sceneID >> 24);
    id[1] = (unsigned char)(sceneID >> 16);
    id[2] = (unsigned char)(sceneID >> 8);
    id[3] = (unsigned char)sceneID;
    memset(&sWarpPortal, 0, sizeof(sWarpPortal));
    sWarpPortal.passet = &sWarpAsset;
    globals.sceneCur->pendingPortal = &sWarpPortal;
    return 1;
}

// The game's own "all powerups" cheat.
void pc_dbg_all_upgrades()
{
    globals.player.Inv_Specials |= 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x20 | 0x40 | 0x80 | 0x100 | 0x200 | 0x400 | 0x800 |
                                   0x1000 | 0x2000 | 0x4000;
}

void pc_dbg_all_warps() { zEntPickupCheat_allWarps(); }

void pc_dbg_unlock_extras()
{
    zVarUnlockEndGame();
    zVarUnlockAllMovies();
}

void pc_dbg_refill()
{
    globals.player.Health = 5;
    if (globals.player.Inv_Chances < 9)
    {
        globals.player.Inv_Chances = 9;
    }
    for (int i = 0; i < 2; i++)
    {
        if (globals.player.Inv_AmmoMax[i] > 0)
        {
            globals.player.Inv_Ammo[i] = globals.player.Inv_AmmoMax[i];
        }
    }
}

void pc_dbg_add_snacks(unsigned int n) { globals.player.Inv_ScoobySnacks += n; }

// Collects snacks through the game's own pickup path, so the collection tally
// the progress screen and the area stats use moves as it does in play
// (PC_SNACKS in the achievements harness). Returns 0 until a level is running.
int pc_dbg_give_snacks(unsigned int n)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    zEntPlayer_GiveScoobySnack(n);
    return 1;
}

// The same for monster tokens: the two calls a token pickup makes (zEntPickup),
// so the tally and the inventory agree with the tokens the player is given.
// Tokens already held are skipped, so n is the count held afterwards, not an
// amount added.
int pc_dbg_give_tokens(unsigned int n)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    for (unsigned int i = 0; i < 21 && i < n; i++)
    {
        if (!(globals.player.Inv_Mtokens[0] & (1 << i)))
        {
            globals.player.Inv_Mtokens[0] |= 1 << i;
            zSceneGameStatsTally_token();
        }
    }
    return 1;
}

// The two calls a clue pickup makes (zEntPickup_GiveClue plus its tally), so the
// player's clues and the per-level count the progress screen shows agree. Both
// need the level that is running: the tally reads its scene, and a new game
// clears Inv_Clue.
int pc_dbg_give_clues(unsigned int n)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    zEntPlayer_GiveClue(n);
    for (unsigned int i = 0; i < n; i++)
    {
        zSceneGameStatsTally_clue();
    }
    return 1;
}

// Counts deaths the way losing a life does: the area tally the player's death
// makes (PC_DEATHS in the achievements harness). Returns 0 until a level runs.
int pc_dbg_give_deaths(unsigned int n)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    for (unsigned int i = 0; i < n; i++)
    {
        zSceneGameStatsTally_death();
    }
    return 1;
}

// The same for a scare, the tally zEntPlayer_Damage makes when something jumps
// out (PC_SCARES in the achievements harness). Returns 0 until a level runs.
int pc_dbg_give_scares(unsigned int n)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    for (unsigned int i = 0; i < n; i++)
    {
        zSceneGameStatsTally_scare();
    }
    return 1;
}

// Beats the Mastermind through the game's own call (the 0x127 dispatcher event),
// which sets the defeated flag and the endgame one (PC_MASTERMIND in the
// achievements harness). Returns 0 until a level runs, so the endgame flag is
// not set on the title screen.
int pc_dbg_defeat_mastermind(unsigned int)
{
    if (globals.sceneCur == NULL)
    {
        return 0;
    }
    zVarDefeatMasterMind();
    return 1;
}

int pc_dbg_toggle_infinite_health() { return sInfiniteHealth = !sInfiniteHealth; }

// Sends an event to the named object (debugging scripted sequences).
void pc_dbg_event(const char* name, unsigned int event) { zEntEvent((char*)name, event); }

// Hurts Scooby by one, as an enemy hit does (testing damage effects).
void pc_dbg_hurt() { zEntPlayer_Damage(&globals.player.ent, 1); }

// Moves an entity (e.g. a boss) to a position, keeping its bound in step.
static void move_ent(_xEnt* e, const _xVec3* pos)
{
    if (!e || !e->frame)
    {
        return;
    }
    e->frame->mat.pos = *pos;
    e->frame->oldpos = *pos;
    if (e->model && e->model->Mat)
    {
        *(_xVec3*)&e->model->Mat->pos = *pos;
    }
    if (e->bupdate)
    {
        e->bupdate(e, (_xVec3*)pos);
    }
}

// Damages the current boss the way the level does it. Returns a status message.
// A Dark and Stormy Knight (O008): when the Black Knight walks into the
// detection trigger at lightning rod n it enables BUTTONn_CNTR; pressing
// button n raises the rod (LR_MECHn) and decrements the counter, whose
// expiry strikes LRn_STRIKE with lightning, hits the knight (event 174) and
// lowers his health. Do the same, with the knight placed at the strike point.
const char* pc_dbg_force_boss_damage()
{
    static int sNextButton = 1;
    static unsigned int sScene;
    static char msg[64];
    unsigned int scene = globals.sceneCur ? globals.sceneCur->sceneID : 0;
    if (scene != sScene)
    {
        sScene = scene;
        sNextButton = 1;
    }
    if (scene == 'O008')
    {
        if (sNextButton > 4)
        {
            return "BLACK KNIGHT ALREADY HIT 4 TIMES";
        }
        char name[32];
        unsigned int size;
        sprintf(name, "LR%d_STRIKE", sNextButton);
        unsigned char* marker = (unsigned char*)xSTFindAsset(xStrHash(name), &size);
        _xEnt* knight = (_xEnt*)zSceneFindObject(xStrHash("BLACK_KNIGHT"));
        if (marker && knight)
        {
            move_ent(knight, (_xVec3*)(marker + 8));
        }
        sprintf(name, "BUTTON%02d_CNTR", sNextButton);
        zEntEvent(name, 1); // enable, as the detection trigger does
        sprintf(name, "LR_MECH%02d", sNextButton);
        zEntEvent(name, 18); // the rod rises, as the button does
        sprintf(name, "BUTTON%02d_CNTR", sNextButton);
        zEntEvent(name, 12); // decrement: strike, hit, health
        sprintf(msg, "BLACK KNIGHT HIT %d OF 4", sNextButton);
        sNextButton++;
        return msg;
    }
    return "NO FORCED DAMAGE FOR THIS BOSS YET";
}

// Logs an entity's visibility and model state (debugging invisible objects).
void pc_dbg_ent_info(const char* name)
{
    _xEnt* e = (_xEnt*)zSceneFindObject(xStrHash((char*)name));
    if (!e)
    {
        pc_log("[ent] %s not found", name);
        return;
    }
    xModelInstance* m = e->model;
    pc_log("[ent] %s anim %s pos %.2f %.2f %.2f", name, pc_dbg_ent_anim(e), e->frame ? e->frame->mat.pos.x : 0,
           e->frame ? e->frame->mat.pos.y : 0, e->frame ? e->frame->mat.pos.z : 0);
    pc_log("[ent] %s type %d baseFlags %x flags %x pflags %x moreFlags %x collType %x alpha %.2f model %p render %p", name,
           e->baseType, e->baseFlags, e->flags, e->pflags, e->moreFlags, e->collType, e->material_alpha, m, e->render);
    for (int i = 0; m && i < 4; i++, m = m->Next)
    {
        float* mat = (float*)m->Mat;
        pc_log("[ent]   model %d atomic %p flags %x anim %p pos %.2f %.2f %.2f scale %.2f %.2f %.2f", i, m->Data, m->Flags,
               m->Anim, mat ? mat[12] : 0, mat ? mat[13] : 0, mat ? mat[14] : 0, m->Scale.x, m->Scale.y, m->Scale.z);
        float sp[8];
        pc_rw_atomic_spheres(m->Data, sp);
        pc_log("[ent]     atomic sphere (%.2f %.2f %.2f) r %.2f, geometry sphere (%.2f %.2f %.2f) r %.2f", sp[0], sp[1], sp[2],
               sp[3], sp[4], sp[5], sp[6], sp[7]);
    }
}

// A game from the title's Load Game option has started (zMain.cpp): what the
// save carried was read back by zSceneLoad, so this is the loaded progress.
extern "C" void pc_dbg_loaded_game(const char* scene)
{
    pc_log("[debug] loaded %s: %u snacks", scene, globals.stats.snacks_tot);
}

// Called once per frame.
// Noclip: the game's leftover globals.player.cheat_mode (see PCNoclipHover in
// zEntPlayer.cpp). Player init clears it on every scene load, so it is set
// again each frame while the toggle is on.
static int sNoclip;

int pc_dbg_toggle_noclip()
{
    sNoclip = !sNoclip;
    if (!sNoclip)
    {
        globals.player.cheat_mode = 0;
    }
    return sNoclip;
}

extern "C" int pc_dbg_noclip_on()
{
    return sNoclip && globals.sceneCur;
}

// Free orbit camera (pc/src/freecam.cpp reads the input). Always used while
// noclip is on; F7 / the debug menu turns it on for normal play too, where the
// game's camera-relative movement then follows it. xCameraUpdate calls
// pc_dbg_camera after the game's camera has run, and this replaces the result
// with a camera orbiting Scooby: mouse / right stick turn it all the way round.
static int sOrbitCam;
static int sCamActive;
static float sCamYaw;
static float sCamPitch;
static _xVec3 sNoclipVel;
static float sNoclipFacing;
static int sNoclipFacingValid;

int pc_dbg_toggle_orbitcam()
{
    sOrbitCam = !sOrbitCam;
    return sOrbitCam;
}

extern "C" void pc_freecam_input(float dt, float* look, float* move);
extern "C" void pc_freecam_mouse(int capture);

// VR (pc/src/vr.cpp): what the game is doing, for the view mode (world,
// theater, fades). Bits are PC_VRG_* in pc_vr.h.
// (this file is inside an extern "C" block; the game's functions are C++)
extern "C++" {
signed int zGameModeGet();
enum _GameOstrich
{
    eGameOstrich_Loading,
    eGameOstrich_PlayingMovie,
    eGameOstrich_InScene,
    eGameOstrich_Total
};
_GameOstrich zGameGetOstrich();
}

extern "C" int pc_vr_game_flags(void)
{
    int f = 0;
    _GameOstrich o = zGameGetOstrich();
    int mode = zGameModeGet();
    // In a level: playing (Game = 11) or its pause menu (Pause = 7, the world stays drawn).
    if (globals.sceneCur && globals.player.ent.frame && o == eGameOstrich_InScene && (mode == 11 || mode == 7))
    {
        f |= PC_VRG_IN_SCENE;
    }
    if (mode != 11 && mode != 7)
    {
        f |= PC_VRG_FRONTEND;
    }
    if (zGameIsPaused())
    {
        f |= PC_VRG_PAUSED;
    }
    if (globals.cmgr)
    {
        f |= PC_VRG_CUTSCENE;
    }
    if (globals.camera.hi_cam.cam_type == eCamType_Path)
    {
        f |= PC_VRG_PATHCAM;
    }
    if (o == eGameOstrich_Loading)
    {
        f |= PC_VRG_LOADING;
    }
    if (o == eGameOstrich_PlayingMovie)
    {
        f |= PC_VRG_MOVIE;
    }
    if (!globals.player.ControlOn)
    {
        f |= PC_VRG_NOCONTROL;
    }
    if (sNoclip || sOrbitCam)
    {
        f |= PC_VRG_DEBUGCAM;
    }
    if (sNoclip)
    {
        f |= PC_VRG_NOCLIP;
    }
    if (zGameStateGet() != 1)
    {
        f |= PC_VRG_NOTPLAYING;
    }
    return f;
}

extern "C" void pc_dbg_camera(_xMat4x3* m, float dt)
{
    // VR (opt-in): the comfort rig owns the camera in play, noclip included (M8: it flies on the rig, the
    // head looks, nothing pitches the view); the F7 free camera keeps its own (flat) behaviour.
    if (pc_vr_on())
    {
        pc_vr_observe_camera((const float*)m);
    }
    if (pc_vr_on() && !sOrbitCam && globals.sceneCur && globals.player.ent.frame && zGameStateGet() == 1 &&
        !zGameIsPaused())
    {
        sCamActive = 0;
        sNoclipVel.x = sNoclipVel.y = sNoclipVel.z = 0.0f;
        sNoclipFacingValid = 0;
        if (pc_vr_rig_camera((float*)m, (const float*)&globals.player.ent.frame->mat.pos, dt))
        {
            if (sNoclip)
            {
                // Gamepad / keyboard (freecam.cpp; its look is ignored) and Touch, the stronger wins; forward and
                // strafe follow the rig camera's yaw (the head's, like walking); up / down from the triggers.
                float look[2], move[4], tm[4];
                pc_freecam_input(dt, look, move);
                pc_vr_noclip_input(tm);
                for (int i = 0; i < 3; i++)
                {
                    if (fabsf(tm[i]) > fabsf(move[i])) move[i] = tm[i];
                }
                if (tm[3] != 0.0f) move[3] = 1.0f;
                float fx = m->at.x, fz = m->at.z;
                float fl = sqrtf(fx * fx + fz * fz);
                if (fl > 1e-4f)
                {
                    fx /= fl, fz /= fl;
                }
                float speed = move[3] != 0.0f ? 30.0f : 10.0f;
                // screen right is (-fz, 0, fx) here, as in the free camera below
                sNoclipVel.x = (fx * move[0] - fz * move[1]) * speed;
                sNoclipVel.y = move[2] * speed;
                sNoclipVel.z = (fz * move[0] + fx * move[1]) * speed;
                float hx = sNoclipVel.x, hz = sNoclipVel.z;
                if (hx * hx + hz * hz > 0.01f)
                {
                    sNoclipFacing = atan2f(hx, hz);
                    sNoclipFacingValid = 1;
                }
            }
            return;
        }
    }
    int want = (sNoclip || sOrbitCam) && globals.sceneCur && globals.player.ent.frame && zGameStateGet() == 1 &&
               !zGameIsPaused() && (sNoclip || globals.player.ControlOn);
    sNoclipVel.x = sNoclipVel.y = sNoclipVel.z = 0.0f;
    sNoclipFacingValid = 0;
    if (!want)
    {
        sCamActive = 0;
        return;
    }
    if (!sCamActive)
    {
        // Start from wherever the game's camera was looking.
        float ay = m->at.y < -1.0f ? -1.0f : (m->at.y > 1.0f ? 1.0f : m->at.y);
        sCamYaw = atan2f(m->at.x, m->at.z);
        sCamPitch = -asinf(ay);
        sCamActive = 1;
    }
    float look[2], move[4];
    pc_freecam_input(dt, look, move);
    sCamYaw += look[0];
    sCamPitch += look[1];
    const float pi = 3.14159265f;
    if (sCamYaw > pi) sCamYaw -= 2.0f * pi;
    if (sCamYaw < -pi) sCamYaw += 2.0f * pi;
    if (sCamPitch > 1.45f) sCamPitch = 1.45f;
    // Noclip looks anywhere (the camera goes through floors like everything
    // else); in normal play it stays above Scooby's feet.
    float minPitch = sNoclip ? -1.45f : -0.15f;
    if (sCamPitch < minPitch) sCamPitch = minPitch;

    float sy = sinf(sCamYaw), cy = cosf(sCamYaw), sp = sinf(sCamPitch), cp = cosf(sCamPitch);
    _xVec3 fwd = {sy * cp, -sp, cy * cp};
    _xVec3 right = {-cy, 0.0f, sy}; // screen right (RenderWare's camera "right" points the other way)

    if (sNoclip)
    {
        float speed = move[3] != 0.0f ? 30.0f : 10.0f;
        sNoclipVel.x = (fwd.x * move[0] + right.x * move[1]) * speed;
        sNoclipVel.y = (fwd.y * move[0] + move[2]) * speed;
        sNoclipVel.z = (fwd.z * move[0] + right.z * move[1]) * speed;
        float hx = sNoclipVel.x, hz = sNoclipVel.z;
        if (hx * hx + hz * hz > 0.01f)
        {
            sNoclipFacing = atan2f(hx, hz);
            sNoclipFacingValid = 1;
        }
    }

    // Testing: PC_CAMLOG=1 logs the free camera four times a second.
    static int camLog = getenv("PC_CAMLOG") ? 1 : 0;
    static float camLogT;
    if (camLog && (camLogT += dt) >= 0.25f)
    {
        camLogT = 0.0f;
        _xVec3* p = &globals.player.ent.frame->mat.pos;
        pc_log("[cam] yaw %.2f pitch %.2f vel %.2f %.2f %.2f pos %.2f %.2f %.2f\n", sCamYaw, sCamPitch, sNoclipVel.x,
               sNoclipVel.y, sNoclipVel.z, p->x, p->y, p->z);
    }

    const float dist = 4.5f;
    const float height = 0.9f;
    _xVec3 target = globals.player.ent.frame->mat.pos;
    target.y += height;
    m->at = fwd;
    m->right.x = fwd.z; // the same frame xMat3x3LookVec builds
    m->right.y = 0.0f;
    m->right.z = -fwd.x;
    float rl = sqrtf(m->right.x * m->right.x + m->right.z * m->right.z);
    m->right.x /= rl;
    m->right.z /= rl;
    m->up.x = fwd.y * m->right.z - fwd.z * m->right.y;
    m->up.y = fwd.z * m->right.x - fwd.x * m->right.z;
    m->up.z = fwd.x * m->right.y - fwd.y * m->right.x;
    m->right.x = m->up.y * fwd.z - m->up.z * fwd.y;
    m->right.y = m->up.z * fwd.x - m->up.x * fwd.z;
    m->right.z = m->up.x * fwd.y - m->up.y * fwd.x;
    m->flags = 0;
    m->pos.x = target.x - fwd.x * dist;
    m->pos.y = target.y - fwd.y * dist;
    m->pos.z = target.z - fwd.z * dist;
}

// Noclip flight velocity (world units/s) from the camera, for PCNoclipHover in
// zEntPlayer.cpp; *facing is the heading to turn Scooby to when it returns 2.
extern "C" int pc_dbg_noclip_velocity(float* v, float* facing)
{
    v[0] = sNoclipVel.x;
    v[1] = sNoclipVel.y;
    v[2] = sNoclipVel.z;
    *facing = sNoclipFacing;
    return sNoclipFacingValid ? 2 : 1;
}

void pc_dbg_frame()
{
    if (sNoclip && globals.sceneCur)
    {
        globals.player.cheat_mode = 1;
    }
    pc_freecam_mouse(sCamActive);
    if (sInfiniteHealth && globals.sceneCur && globals.player.Health > 0 && globals.player.Health < 5)
    {
        globals.player.Health = 5;
    }
}

// Recomp Achievements (pc/src/achievements.cpp): the counters its watchers read
// each frame. The limits are the game's own tables: 29 real areas (sAreaTable's
// entry 0 is a sentinel), 21 monster tokens, 26 warp gates, 15 upgrade bits and
// 14 cutscene names.
enum
{
    eAchAreas = 29,
    eAchTokens = 21,
    eAchWarps = 26,
    eAchUpgrades = 15,
    eAchCutscenes = 14,
};

// Only snacks the player collected are counted: areaStats[].snacks_tot is the
// tally the pickup path adds to, never the authored area totals. Area 0 is the
// table's sentinel (999), so the sum starts at the first real area; including
// it would hand out snacks_1000 after a single snack.
unsigned int pc_ach_snacks()
{
    unsigned int total = 0;
    for (unsigned int i = 1; i <= eAchAreas; i++)
    {
        total += globals.areaStats[i].snacks_tot;
    }
    return total;
}

unsigned int pc_ach_tokens()
{
    unsigned int count = 0;
    for (int i = 0; i < eAchTokens; i++)
    {
        count += (globals.player.Inv_Mtokens[0] >> i) & 1;
    }
    return count;
}

// The save's own scare and death tallies (globals.stats), the ones the HUD and
// the save file count.
unsigned int pc_ach_deaths()
{
    return globals.stats.deaths_sum;
}

unsigned int pc_ach_scares()
{
    return globals.stats.scares_sum;
}

// Areas whose snacks are all found. Only the 29 real areas count; area 0 is a
// sentinel, and a scene the area table does not name must not turn into one.
unsigned int pc_ach_areas()
{
    unsigned int count = 0;
    for (unsigned int i = 1; i <= eAchAreas; i++)
    {
        count += pc_dbg_area_perfect(i) ? 1 : 0;
    }
    return count;
}

unsigned int pc_ach_warps()
{
    unsigned int count = 0;
    for (unsigned int i = 0; i < eAchWarps; i++)
    {
        count += zEntPickup_WarpIsOpen(i) ? 1 : 0;
    }
    return count;
}

// Upgrades are the 15 bits of Inv_Specials, of which SD2.INI starts five set,
// so the count is what a player has, not what the mask says.
unsigned int pc_ach_upgrades()
{
    unsigned int count = 0;
    for (int i = 0; i < eAchUpgrades; i++)
    {
        count += (globals.player.Inv_Specials >> i) & 1;
    }
    return count;
}

// The movies screen's table: 14 cutscenes, 1-based in the getter.
unsigned int pc_ach_cutscenes()
{
    unsigned int count = 0;
    for (unsigned int i = 1; i <= eAchCutscenes; i++)
    {
        count += zCutSceneNamesTable_getStatus(i) ? 1 : 0;
    }
    return count;
}

unsigned int pc_ach_mastermind()
{
    return zVarEntryCB_eVareVarDefeatedMM();
}

// 1 once a level is running: the title screen and its menus are not play.
int pc_ach_playing()
{
    return !zMenuRunning() && globals.sceneCur != NULL;
}

}
#endif
