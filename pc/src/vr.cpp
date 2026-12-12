// VR mode, game side: comfort rig, culling camera, per-eye replay of the
// recorded frame, HUD and theater layers, fades, Touch input and haptics,
// frame-timing CSV and per-eye captures. Talks to the headset only through
// vr_xr.h (questvr, or the in-process mock). Off unless --vr or
// [vr] enabled = 1; with it off every entry point returns at once.
//
// Settings ([vr] in scooby.ini, all optional):
//   enabled = 0          1: VR without --vr (the menu toggle writes this)
//   backend = questvr    questvr | mock (no runtime: the game plays flat)
//   eye_scale = 1.0      times the runtime's recommended eye size (0.7-1.5)
//   msaa = 0             0 or 4 (eye buffers)
//   world_scale = 1.45   game units per meter (F7: I001 door 3.45 units = 2.4 m)
//   mode = follow        follow | diorama
//   rig_distance = 3.5   rig behind Scooby (game units)
//   rig_height = 1.8     rig eye height above Scooby's feet
//   deadzone = 1.0       Scooby moves this far before the rig follows
//   follow_speed = 7.0   rig speed while following (units/s, constant)
//   max_lag = 8.0        farther than this the rig is cut (fade) to Scooby
//   boom_min = 1.5       the boom never gets shorter than this (it rises instead)
//   snap_degrees = 45
//   move_ref = head      head | rig: what the left stick is relative to
//   cull_margin = 1.25   culling window = widest eye tangent times this
//   hud_distance = 2.0   meters
//   hud_degrees = 40     HUD width (the central 40 degrees)
//   hud_height = -0.1    meters, from the head
//   hud_follow = 1       the HUD lazily follows the head's yaw past 35 degrees
//   theater_distance = 3.5, theater_degrees = 40 (M8: was 50; cutscene text stays in a 40 deg view)
//   fade_time = 0.25     seconds for cuts (mode changes, warps, respawns)
//   pause_dim = 0.5      the world darkens this much under the pause menu
//   inside_fade = 1      black when the head or the rig is inside geometry
//   diorama_radius = 16  diorama re-anchors when Scooby gets this far from the viewpoint
//   diorama_<SCENE> = x,y,z   a fixed diorama point for one scene (e.g. diorama_I001)
//   haptics = 1.0        rumble strength on Touch (0 off)
//   menu_hold, recenter_hold (seconds), bind_<source> = <target> (questvr remap)
//   mirror = 0           1: the left eye in the desktop window
//   replays = 2          display frames per game frame (120 Hz / 60)
// Test switches: PC_VRMOCK* and PC_VRTOUCH (vr_xr_mock.cpp), PC_VRSHOT=<simframe>[,<step>]
// saves both eyes and the HUD buffer (BMP) into PC_SHOT_DIR, PC_VRCSV=<file>
// (default PC_SHOT_DIR/vr_frames.csv), PC_VRSNAP="sec:+1|-1,..." scripted snap turns.
// Logs next to the CSV: vr_input.csv (Touch -> pad), vr_haptics.csv (rumble).
#include "pc_vr.h"
#include "pc_platform.h"
#include "vr_xr.h"
#include "../rw/gpu.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

extern "C" unsigned long long pc_vi_wait_ticks(void);
extern "C" int pc_debug_menu_active();
extern "C" int pc_game_title_screen(void);
extern "C" void pc_debug_menu_toggle();
extern "C" int pc_debug_menu_key(int key);
extern "C" unsigned int pc_debug_scene_id();
extern "C" int pc_debug_area(int i, const char** name, const unsigned int** scenes);

namespace {

const float kPi = 3.14159265f;
const float kDeg = kPi / 180.0f;

struct Cfg
{
    float eyeScale, worldScale, rigDist, rigHeight, deadzone, speed, maxLag, snapDeg, cullMargin, boomMin;
    float hudDist, hudDeg, hudY, theaterDist, theaterDeg, fadeTime, pauseDim, dioramaRadius, haptics;
    int msaa, mirror, replays, diorama, moveHead, hudFollow, insideFade, theaterRoom;
    // M8: right-stick orbit / zoom, stick deadzone, noclip combo window, HUD pitch follow
    float zoomMinM, zoomMaxM, zoomSpeed, stickDead, hudPitchOff, hudFollowDeg;
    int comboMs, hudPitchFollow, gripMenu;
    float gripHoldS;
} C;

int s_request = -1; // from --vr
int s_on = -1;      // resolved
void* s_mainCam;
int s_eyeW, s_eyeH;

VrxFrame s_last;    // latest display frame (poses)
bool s_haveLast;
VrxInput s_in;      // latest Touch / session state
unsigned int s_pendingEvents;

// Rig state (world, game units).
float s_focus[3];
bool s_focusValid;
bool s_following;
float s_rigYaw;     // forward = (sin yaw, 0, cos yaw)
bool s_rigYawValid;
float s_origin[3];  // where the seated XR origin sits in the world
bool s_originValid;
float s_boomLen = -1;
int s_snapsPending;
int s_snapArmed = 1;
int s_snapCount;
float s_player[3];

// Diorama anchors, one per scene (warp area), re-picked per room.
struct Anchor
{
    unsigned int scene;
    float pos[3], focus[3], yaw;
    bool valid;
};
Anchor s_anchor;
float s_anchorBlocked; // seconds Scooby has been out of sight of the anchor

// View mode and fades.
bool s_theater = true;   // the mode being drawn now (gpu live)
bool s_contentLive = true;
int s_flags;
unsigned int s_scene;
float s_black;           // cut: 1 = black, fades in over fade_time
float s_dim;             // pause dim
float s_inside, s_insideTarget;
const char* s_cutReason = "";
int s_cuts;
long long s_lastMovieFrame = -100;
float s_hudYaw;
bool s_hudYawValid;
float s_hudPos[3];
float s_theaterPos[3], s_theaterYaw;
int s_injectStart;
unsigned short s_swallow; // Touch buttons the F1 menu used: kept from the game until released
bool s_pausedByHmd;
bool s_visible = true;

// Cull pose actually used this game frame.
bool s_culledThisFrame;

// Timing and logs.
FILE* s_csv;
FILE* s_inCsv;
FILE* s_hapCsv;
long long s_simFrame;
unsigned long long s_prevStart, s_lastViTicks;
double s_prevReplayMs;
int s_shotAt = -1, s_shotStep = 0;
float s_capPx;
int s_overlayScale;

// M3: comfort settings (vr.ini), questvr 0.2 layers, laser, listener.
VrxComfort s_cf;         // live comfort settings (F1 menu > VR SETTINGS)
std::string s_iniPath;   // vr.ini next to the exe (PC_VRINI for tests)
bool s_layers;           // questvr draws the HUD, theater, laser and fades
int s_finishMode;        // after the eyes: 0 glFlush, 1 glFinish ([vr] finish), 2 nothing
float s_turnPending;     // radians, + = left: questvr comfort turn, gamepad smooth turn
float s_standEye = 1.6f; // standing: the rig origin drops by this (STAGE space has the floor at 0)
float s_moveRefDeg;      // what the left stick is relative to, minus the rig yaw (CSV)
float s_listenerYaw = -999.0f;
long long s_listenerQvr; // listener updates that came from qvr_get_listener
float s_qvrFade, s_vignette;
int s_laserLine = -1;    // menu line under the laser
double s_eyesMs, s_finishMs;
bool s_iniDirty;
unsigned int s_iniSaveAt;
int s_qvrSnaps;
// M8 state.
float s_zoom = -1;          // follow distance (game units): right stick Y; vr.ini [no100f] zoom_distance (m)
bool s_zoomSaved = true;
unsigned int s_zoomMovedAt;
int s_padThumbs;            // gamepad L3 / R3 this tick (pad.cpp)
int s_comboState;           // stick-click combo: 0 idle, 1 first click inside the window, 2 fired / used (until both up)
unsigned int s_comboAt;
int s_noclipToggles;
float s_hudPitch = -1000.0f; // lazy HUD pitch (deg)
bool s_boomBlocked;
float s_boomShortFor, s_boomLongFor;
float s_camPrev[6];
bool s_camPrevValid;
unsigned int s_camJumpAt;
int s_camJumps;
float s_lastRx, s_lastRy;   // shaped right stick (CSV)
FILE* s_rigCsv;

float setting(const char* k, float d) { return pc_setting_float(k, d); }
float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

void load_cfg()
{
    // M11 (Duff: "even clearer"): 1.25x the runtime's recommended eye size and 4x MSAA by default; mock pacing
    // at 120 Hz was the same as 1.0x / no MSAA (missed 0.63 % vs 0.74 %, pose->submit p99 1.23 vs 1.26 ms).
    // [vr] eye_scale / msaa (or the F1 menu) turn it down if the real headset stutters.
    C.eyeScale = clampf(setting("vr.eye_scale", 1.25f), 0.7f, 1.5f);
    // F7: the I001 hall's double door measures 3.45 units high (3.3 wide, ceiling
    // 4.7); 1.45 units per meter makes it a 2.4 m door and the hall 3.2 m high.
    C.worldScale = clampf(setting("vr.world_scale", 1.45f), 0.5f, 3.0f);
    C.rigDist = setting("vr.rig_distance", 3.5f);
    C.rigHeight = setting("vr.rig_height", 1.8f);
    C.deadzone = setting("vr.deadzone", 1.0f);
    C.speed = setting("vr.follow_speed", 7.0f);
    C.maxLag = setting("vr.max_lag", 8.0f);
    C.boomMin = setting("vr.boom_min", 1.5f);
    C.snapDeg = setting("vr.snap_degrees", 45.0f);
    C.cullMargin = setting("vr.cull_margin", 1.25f);
    // M8: a smaller panel, closer to the centre (34 deg wide at 1.8 m; Duff saw the 40 deg one cut off).
    C.hudDist = clampf(setting("vr.hud_distance", 1.8f), 1.0f, 4.0f);
    C.hudDeg = clampf(setting("vr.hud_degrees", 34.0f), 15.0f, 70.0f);
    C.hudY = setting("vr.hud_height", -0.1f);
    C.hudFollow = pc_setting_int("vr.hud_follow", 1);
    C.theaterDist = clampf(setting("vr.theater_distance", 3.5f), 1.5f, 6.0f);
    C.theaterDeg = clampf(setting("vr.theater_degrees", 40.0f), 20.0f, 90.0f);
    // M11: the intro / FMV / title / loading screen straight ahead in the room (play-space forward, at the
    // head's height and place when it appears), not wherever the head pointed then. 0 = questvr's theater.
    C.theaterRoom = pc_setting_int("vr.theater_room", 1);
    C.fadeTime = clampf(setting("vr.fade_time", 0.2f), 0.05f, 0.29f);
    C.zoomMinM = clampf(setting("vr.zoom_min", 1.0f), 0.5f, 4.0f);
    C.zoomMaxM = clampf(setting("vr.zoom_max", 6.0f), 2.0f, 10.0f);
    C.zoomSpeed = clampf(setting("vr.zoom_speed", 2.0f), 0.2f, 8.0f);
    C.stickDead = clampf(setting("vr.stick_deadzone", 0.2f), 0.05f, 0.6f);
    C.comboMs = pc_setting_int("vr.combo_ms", 150);
    C.comboMs = C.comboMs < 50 ? 50 : C.comboMs > 500 ? 500 : C.comboMs;
    C.gripMenu = pc_setting_int("vr.left_grip_menu", 1) != 0; // M9: left grip tap = Start, hold = F1 menu
    C.gripHoldS = clampf(setting("vr.left_grip_hold", 0.6f), 0.3f, 1.5f);
    C.hudPitchFollow = pc_setting_int("vr.hud_pitch_follow", 1);
    C.hudPitchOff = clampf(setting("vr.hud_pitch", -6.0f), -30.0f, 10.0f);
    C.hudFollowDeg = clampf(setting("vr.hud_follow_degrees", 12.0f), 5.0f, 45.0f);
    C.pauseDim = clampf(setting("vr.pause_dim", 0.5f), 0.0f, 0.9f);
    C.insideFade = pc_setting_int("vr.inside_fade", 1);
    C.dioramaRadius = setting("vr.diorama_radius", 16.0f);
    C.haptics = clampf(setting("vr.haptics", 1.0f), 0.0f, 1.0f);
    C.msaa = pc_setting_int("vr.msaa", 4);
    C.mirror = pc_setting_int("vr.mirror", 0);
    C.replays = pc_setting_int("vr.replays", 2);
    C.replays = C.replays < 1 ? 1 : C.replays > 4 ? 4 : C.replays;
    C.diorama = !strcmp(pc_setting_str("vr.mode", "follow"), "diorama");
    C.moveHead = strcmp(pc_setting_str("vr.move_ref", "head"), "rig") != 0;
}

// ---------------------------------------------------------------- vr.ini
// [comfort], [haptics] (questvr's format, read by questvr when it is the
// backend) and [no100f] (ours: camera, hud_distance, hud_degrees, world_scale).
// A key set in scooby.ini [vr] wins (tests); then vr.ini; then the default.
struct IniKV
{
    std::string sec, key, val;
};
std::vector<IniKV> read_ini(const std::string& path)
{
    std::vector<IniKV> out;
    FILE* f = fopen(path.c_str(), "r");
    if (!f)
        return out;
    char line[512];
    std::string sec;
    while (fgets(line, sizeof(line), f))
    {
        std::string l(line);
        size_t c = l.find_first_of(";#");
        if (c != std::string::npos)
            l = l.substr(0, c);
        size_t a = l.find_first_not_of(" \t\r\n"), b = l.find_last_not_of(" \t\r\n");
        if (a == std::string::npos)
            continue;
        l = l.substr(a, b - a + 1);
        if (l[0] == '[')
        {
            sec = l.substr(1, l.find(']') - 1);
            continue;
        }
        size_t e = l.find('=');
        if (e == std::string::npos)
            continue;
        std::string k = l.substr(0, e), v = l.substr(e + 1);
        k = k.substr(0, k.find_last_not_of(" \t") + 1);
        v = v.substr(v.find_first_not_of(" \t") == std::string::npos ? v.size() : v.find_first_not_of(" \t"));
        out.push_back({ sec, k, v });
    }
    fclose(f);
    return out;
}
const char* ini_val(const std::vector<IniKV>& ini, const char* sec, const char* key)
{
    for (const IniKV& kv : ini)
        if (kv.sec == sec && kv.key == key)
            return kv.val.c_str();
    return NULL;
}
bool scooby_has(const char* k)
{
    const char* v = pc_setting_str(k, "");
    return v && *v;
}

void comfort_defaults(VrxComfort* c)
{
    memset(c, 0, sizeof(*c));
    c->turnMode = 2; // M8: smooth orbit (snap 45 stays selectable: [no100f] turn_mode = snap)
    c->snapDeg = 45.0f;
    c->smoothDegPerSec = 90.0f; // orbit speed at full tilt
    // Off by default: questvr 0.2's vignette costs ~0.8 ms a display frame here
    // and missed ~20% of frames while shown (M3 mock runs); VR SETTINGS turns it on.
    c->vignette = 0;
    c->vignetteStrength = 0.6f;
    c->standing = 0; // seated
    c->heightOffsetM = 0.0f;
    c->moveHand = 0; // the head
    c->hand = 0;
    c->haptics = 1.0f;
}

std::string ini_path()
{
    const char* e = getenv("PC_VRINI");
    if (e && *e)
        return e;
    return std::string(pc_base_path()) + "vr.ini";
}

// After the backend is up: comfort from vr.ini (questvr's reader when it has
// one, ours otherwise), then [no100f], then scooby.ini [vr] overrides.
void load_comfort()
{
    comfort_defaults(&s_cf);
    std::vector<IniKV> ini = read_ini(s_iniPath);
    bool fromQvr = vrx_config_load(s_iniPath.c_str(), &s_cf) != 0;
    if (!fromQvr)
    {
        const char* v;
        if ((v = ini_val(ini, "comfort", "turn"))) s_cf.turnMode = !strcmp(v, "smooth") ? 2 : !strcmp(v, "off") ? 0 : 1;
        if ((v = ini_val(ini, "comfort", "snap_degrees"))) s_cf.snapDeg = (float)atof(v);
        if ((v = ini_val(ini, "comfort", "smooth_degrees_per_second"))) s_cf.smoothDegPerSec = (float)atof(v);
        if ((v = ini_val(ini, "comfort", "vignette"))) s_cf.vignette = atoi(v);
        if ((v = ini_val(ini, "comfort", "vignette_strength"))) s_cf.vignetteStrength = (float)atof(v);
        if ((v = ini_val(ini, "comfort", "mode"))) s_cf.standing = !strcmp(v, "standing");
        if ((v = ini_val(ini, "comfort", "height_offset"))) s_cf.heightOffsetM = (float)atof(v);
        if ((v = ini_val(ini, "comfort", "move"))) s_cf.moveHand = !strcmp(v, "hand");
        if ((v = ini_val(ini, "comfort", "move_hand"))) s_cf.hand = !strcmp(v, "right");
        if ((v = ini_val(ini, "haptics", "scale"))) s_cf.haptics = (float)atof(v);
    }
    const char* v;
    if (!scooby_has("vr.mode") && (v = ini_val(ini, "no100f", "camera"))) C.diorama = !strcmp(v, "diorama");
    if (!scooby_has("vr.hud_distance") && (v = ini_val(ini, "no100f", "hud_distance")))
        C.hudDist = clampf((float)atof(v), 1.0f, 4.0f);
    if (!scooby_has("vr.hud_degrees") && (v = ini_val(ini, "no100f", "hud_degrees")))
        C.hudDeg = clampf((float)atof(v), 15.0f, 70.0f);
    if (!scooby_has("vr.world_scale") && (v = ini_val(ini, "no100f", "world_scale"))) C.worldScale = (float)atof(v);
    // M8 keys ([no100f]). A vr.ini without layout = 2 was written by M6 or older: its HUD size / distance and
    // turn were the old defaults, so they move to the new ones once (and the file is rewritten).
    const char* lay = ini_val(ini, "no100f", "layout");
    if (!ini.empty() && (!lay || atoi(lay) < 2))
    {
        if (!scooby_has("vr.hud_degrees")) C.hudDeg = 34.0f;
        if (!scooby_has("vr.hud_distance")) C.hudDist = 1.8f;
        s_cf.turnMode = 2;
        s_cf.smoothDegPerSec = 90.0f;
        s_iniDirty = true;
        s_iniSaveAt = pc_ticks_ms() + 3000;
        pc_log("[vr] vr.ini layout 1 -> 2: HUD 34 deg at 1.8 m, smooth orbit 90 deg/s (snap stays in turn_mode)");
    }
    if ((v = ini_val(ini, "no100f", "turn_mode")))
        s_cf.turnMode = !strcmp(v, "snap") ? 1 : !strcmp(v, "off") ? 0 : 2;
    if ((v = ini_val(ini, "no100f", "orbit_speed"))) s_cf.smoothDegPerSec = (float)atof(v);
    if (!scooby_has("vr.zoom_min") && (v = ini_val(ini, "no100f", "zoom_min"))) C.zoomMinM = clampf((float)atof(v), 0.5f, 4.0f);
    if (!scooby_has("vr.zoom_max") && (v = ini_val(ini, "no100f", "zoom_max"))) C.zoomMaxM = clampf((float)atof(v), 2.0f, 10.0f);
    if (!scooby_has("vr.zoom_speed") && (v = ini_val(ini, "no100f", "zoom_speed"))) C.zoomSpeed = clampf((float)atof(v), 0.2f, 8.0f);
    if (!scooby_has("vr.stick_deadzone") && (v = ini_val(ini, "no100f", "stick_deadzone")))
        C.stickDead = clampf((float)atof(v), 0.05f, 0.6f);
    if (C.zoomMaxM < C.zoomMinM + 0.5f) C.zoomMaxM = C.zoomMinM + 0.5f;
    if (!scooby_has("vr.zoom_distance") && (v = ini_val(ini, "no100f", "zoom_distance")))
        s_zoom = (float)atof(v) * C.worldScale;
    if (scooby_has("vr.zoom_distance")) s_zoom = setting("vr.zoom_distance", 2.4f) * C.worldScale;
    if (scooby_has("vr.turn_mode"))
    {
        const char* t = pc_setting_str("vr.turn_mode", "smooth");
        s_cf.turnMode = !strcmp(t, "snap") ? 1 : !strcmp(t, "off") ? 0 : 2;
    }
    if (scooby_has("vr.orbit_speed")) s_cf.smoothDegPerSec = setting("vr.orbit_speed", 90.0f);
    // scooby.ini [vr] (tests and old setups)
    if (scooby_has("vr.turn"))
    {
        const char* t = pc_setting_str("vr.turn", "snap");
        s_cf.turnMode = !strcmp(t, "smooth") ? 2 : !strcmp(t, "off") ? 0 : 1;
    }
    if (scooby_has("vr.snap_degrees")) s_cf.snapDeg = C.snapDeg;
    if (scooby_has("vr.smooth_speed")) s_cf.smoothDegPerSec = setting("vr.smooth_speed", 120.0f);
    if (scooby_has("vr.vignette")) s_cf.vignette = pc_setting_int("vr.vignette", 1);
    if (scooby_has("vr.vignette_strength")) s_cf.vignetteStrength = setting("vr.vignette_strength", 0.6f);
    if (scooby_has("vr.stance")) s_cf.standing = !strcmp(pc_setting_str("vr.stance", "seated"), "standing");
    if (scooby_has("vr.height_offset")) s_cf.heightOffsetM = setting("vr.height_offset", 0.0f);
    if (scooby_has("vr.move_ref"))
    {
        const char* m = pc_setting_str("vr.move_ref", "head");
        s_cf.moveHand = !strncmp(m, "hand", 4) || !strcmp(m, "left_hand") || !strcmp(m, "right_hand");
        s_cf.hand = !strcmp(m, "right_hand");
    }
    if (scooby_has("vr.haptics")) s_cf.haptics = C.haptics;
    s_cf.snapDeg = clampf(s_cf.snapDeg, 10.0f, 180.0f);
    s_cf.smoothDegPerSec = clampf(s_cf.smoothDegPerSec, 30.0f, 360.0f);
    s_cf.vignetteStrength = clampf(s_cf.vignetteStrength, 0.0f, 1.0f);
    s_cf.heightOffsetM = clampf(s_cf.heightOffsetM, -1.0f, 1.0f);
    s_cf.haptics = clampf(s_cf.haptics, 0.0f, 1.0f);
    C.haptics = s_cf.haptics;
    C.snapDeg = s_cf.snapDeg;
    C.moveHead = !scooby_has("vr.move_ref") || strcmp(pc_setting_str("vr.move_ref", "head"), "rig") != 0;
    pc_log("[vr] vr.ini %s (%s): turn %s %.0f deg / %.0f deg/s, vignette %d %.2f, %s, height %+.2f m, move %s, camera %s, "
           "HUD %.2f m %.0f deg, haptics %.2f",
           s_iniPath.c_str(), ini.empty() ? "missing: defaults" : fromQvr ? "questvr" : "ours",
           s_cf.turnMode == 2 ? "smooth" : s_cf.turnMode == 1 ? "snap" : "off", s_cf.snapDeg, s_cf.smoothDegPerSec,
           s_cf.vignette, s_cf.vignetteStrength, s_cf.standing ? "standing" : "seated", s_cf.heightOffsetM,
           s_cf.moveHand ? (s_cf.hand ? "right hand" : "left hand") : "head", C.diorama ? "diorama" : "follow", C.hudDist,
           C.hudDeg, s_cf.haptics);
    if (s_zoom > 0)
        s_zoom = clampf(s_zoom, C.zoomMinM * C.worldScale, C.zoomMaxM * C.worldScale);
    pc_log("[vr] right stick: %s (%.0f deg/s), zoom %.1f..%.1f m at %.1f m/s, now %.2f m, deadzone %.2f; stick-click combo %d ms",
           s_cf.turnMode == 2 ? "smooth orbit" : s_cf.turnMode == 1 ? "snap orbit" : "no orbit", s_cf.smoothDegPerSec, C.zoomMinM,
           C.zoomMaxM, C.zoomSpeed, (s_zoom > 0 ? s_zoom : C.rigDist) / C.worldScale, C.stickDead, C.comboMs);
}

void save_comfort()
{
    s_iniDirty = false;
    // [no100f] (ours) goes through questvr's game-owned section (0.2.2): merged into
    // the file, other keys and comments kept.
    char v[12][32];
    snprintf(v[0], 32, "%s", C.diorama ? "diorama" : "follow");
    snprintf(v[1], 32, "%g", C.hudDist);
    snprintf(v[2], 32, "%g", C.hudDeg);
    snprintf(v[3], 32, "%g", C.worldScale);
    snprintf(v[4], 32, "%s", s_cf.turnMode == 2 ? "smooth" : s_cf.turnMode == 1 ? "snap" : "off");
    snprintf(v[5], 32, "%g", s_cf.smoothDegPerSec);
    snprintf(v[6], 32, "%g", C.zoomMinM);
    snprintf(v[7], 32, "%g", C.zoomMaxM);
    snprintf(v[8], 32, "%g", C.zoomSpeed);
    snprintf(v[9], 32, "%.2f", (s_zoom > 0 ? s_zoom : C.rigDist) / C.worldScale);
    snprintf(v[10], 32, "%g", C.stickDead);
    snprintf(v[11], 32, "2");
    const char* kv[] = { "camera", v[0], "hud_distance", v[1], "hud_degrees", v[2], "world_scale", v[3], "turn_mode", v[4],
                         "orbit_speed", v[5], "zoom_min", v[6], "zoom_max", v[7], "zoom_speed", v[8], "zoom_distance", v[9],
                         "stick_deadzone", v[10], "layout", v[11], NULL, NULL };
    bool ok = vrx_config_save(s_iniPath.c_str(), &s_cf, kv) != 0;
    if (!ok)
    {
        // No questvr config writer (mock backend): the same format by hand.
        FILE* f = fopen(s_iniPath.c_str(), "w");
        if (!f)
        {
            pc_log("[vr] vr.ini: can't write %s", s_iniPath.c_str());
            return;
        }
        fprintf(f, "[comfort]\nenabled = 1\nturn = %s\nsnap_degrees = %g\nsmooth_degrees_per_second = %g\n"
                   "turn_rotates_view = 0\nvignette = %d\nvignette_strength = %g\nmode = %s\nheight_offset = %g\n"
                   "move = %s\nmove_hand = %s\n[haptics]\nscale = %g\n",
                s_cf.turnMode == 2 ? "smooth" : s_cf.turnMode == 1 ? "snap" : "off", s_cf.snapDeg, s_cf.smoothDegPerSec,
                s_cf.vignette, s_cf.vignetteStrength, s_cf.standing ? "standing" : "seated", s_cf.heightOffsetM,
                s_cf.moveHand ? "hand" : "head", s_cf.hand ? "right" : "left", s_cf.haptics);
        fprintf(f, "[no100f]\ncamera = %s\nhud_distance = %s\nhud_degrees = %s\nworld_scale = %s\n", v[0], v[1], v[2], v[3]);
        fprintf(f, "turn_mode = %s\norbit_speed = %s\nzoom_min = %s\nzoom_max = %s\nzoom_speed = %s\nzoom_distance = %s\n"
                   "stick_deadzone = %s\nlayout = %s\n", v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
        fclose(f);
    }
    pc_log("[vr] vr.ini saved (%s)", ok ? "questvr" : "ours");
}

void apply_comfort()
{
    C.haptics = s_cf.haptics;
    C.snapDeg = s_cf.snapDeg;
    // M8: the rig orbits from the raw right stick (Touch and gamepad, pc_vr_pad); questvr's own turn is off so
    // nothing turns twice.
    VrxComfort q = s_cf;
    q.turnMode = 0;
    vrx_comfort_set(&q);
    // F1 menu open: questvr 0.2.1 drops the vignette, turning and movement (the
    // menu's stick navigation is not motion). M11: noclip drops the vignette (Duff saw it flash there).
    vrx_comfort_suppress(pc_debug_menu_active() ? 1 : (s_flags & PC_VRG_NOCLIP) ? 2 : 0);
}

double now_s() { return pc_ticks_ms() / 1000.0; }

// ---------------------------------------------------------------- maths
// XR space (x right, y up, z back) to world, through the rig: a vector in
// the seated space lands at -x * rwRight + y * up - z * at (RenderWare's
// "right" points left on screen), scaled to game units.
void rig_basis(float* rwRight, float* up, float* at)
{
    float s = sinf(s_rigYaw), c = cosf(s_rigYaw);
    at[0] = s, at[1] = 0, at[2] = c;
    up[0] = 0, up[1] = 1, up[2] = 0;
    rwRight[0] = c, rwRight[1] = 0, rwRight[2] = -s; // (fwd.z, 0, -fwd.x)
}

void xr_to_world_dir(const float* v, float* o)
{
    float r[3], u[3], a[3];
    rig_basis(r, u, a);
    for (int i = 0; i < 3; i++)
        o[i] = -v[0] * r[i] + v[1] * u[i] - v[2] * a[i];
}

void qrot(const float* q, const float* v, float* o)
{
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    o[0] = v[0] + w * tx + (y * tz - z * ty);
    o[1] = v[1] + w * ty + (z * tx - x * tz);
    o[2] = v[2] + w * tz + (x * ty - y * tx);
}

const float kX[3] = { 1, 0, 0 }, kY[3] = { 0, 1, 0 }, kZ[3] = { 0, 0, 1 };

// A pose in the seated space as a world matrix in RenderWare layout.
// A play-space basis (x right, y up, z back) and position to a RenderWare world matrix.
void basis_to_world(const float* rx, const float* ry, const float* rz, const float* pp, float* m)
{
    float wx[3], wy[3], wz[3], wp[3];
    xr_to_world_dir(rx, wx);
    xr_to_world_dir(ry, wy);
    xr_to_world_dir(rz, wz);
    // Seated height offset: questvr lifts the views itself; the game-side
    // backends get it here. Standing (STAGE, floor at 0): the rig origin is
    // at eye height, so drop it by a standing eye height.
    float lift = (s_layers ? 0.0f : s_cf.heightOffsetM) - (s_cf.standing ? s_standEye : 0.0f);
    float sp[3] = { pp[0] * C.worldScale, (pp[1] + lift) * C.worldScale, pp[2] * C.worldScale };
    xr_to_world_dir(sp, wp);
    memset(m, 0, 16 * sizeof(float));
    for (int i = 0; i < 3; i++)
    {
        m[0 + i] = -wx[i]; // RenderWare right = screen left
        m[4 + i] = wy[i];
        m[8 + i] = -wz[i]; // at = forward = -back
        m[12 + i] = s_origin[i] + wp[i];
    }
}

void pose_to_world(const VrxPose& p, float* m)
{
    float rx[3], ry[3], rz[3];
    qrot(p.q, kX, rx);
    qrot(p.q, kY, ry);
    qrot(p.q, kZ, rz);
    basis_to_world(rx, ry, rz, p.p, m);
}

// View matrix (column-major, the renderer's convention) of a RenderWare
// world matrix: inverse, then X flipped (rw_render.cpp pc_render_begin_camera).
void view_of(const float* m, float* v)
{
    const float* r = m + 0; const float* u = m + 4; const float* a = m + 8; const float* p = m + 12;
    float inv[16] = {
        r[0], u[0], a[0], 0,
        r[1], u[1], a[1], 0,
        r[2], u[2], a[2], 0,
        -(r[0] * p[0] + r[1] * p[1] + r[2] * p[2]), -(u[0] * p[0] + u[1] * p[1] + u[2] * p[2]),
        -(a[0] * p[0] + a[1] * p[1] + a[2] * p[2]), 1 };
    memcpy(v, inv, sizeof(inv));
    v[0] = -v[0], v[4] = -v[4], v[8] = -v[8], v[12] = -v[12];
}

// GL view matrix of a pose in the seated space (meters, -Z forward).
void xr_view(const VrxPose& p, float* v)
{
    float x[3], y[3], z[3];
    qrot(p.q, kX, x);
    qrot(p.q, kY, y);
    qrot(p.q, kZ, z);
    v[0] = x[0], v[4] = x[1], v[8] = x[2];
    v[1] = y[0], v[5] = y[1], v[9] = y[2];
    v[2] = z[0], v[6] = z[1], v[10] = z[2];
    v[3] = v[7] = v[11] = 0;
    v[12] = -(x[0] * p.p[0] + x[1] * p.p[1] + x[2] * p.p[2]);
    v[13] = -(y[0] * p.p[0] + y[1] * p.p[1] + y[2] * p.p[2]);
    v[14] = -(z[0] * p.p[0] + z[1] * p.p[1] + z[2] * p.p[2]);
    v[15] = 1;
}

void xr_proj(const VrxFov& f, float n, float fa, float* P)
{
    float l = tanf(f.left), r = tanf(f.right), u = tanf(f.up), d = tanf(f.down);
    memset(P, 0, 16 * sizeof(float));
    P[0] = 2.0f / (r - l);
    P[8] = (r + l) / (r - l);
    P[5] = 2.0f / (u - d);
    P[9] = (u + d) / (u - d);
    P[10] = -(fa + n) / (fa - n);
    P[11] = -1.0f;
    P[14] = -2.0f * fa * n / (fa - n);
}

void mul16(const float* a, const float* b, float* o)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

// Seated-space transform: translate to p, turn by yaw about +Y (left positive).
void place(const float* p, float yaw, float* m)
{
    float c = cosf(yaw), s = sinf(yaw);
    float t[16] = { c, 0, -s, 0, 0, 1, 0, 0, s, 0, c, 0, p[0], p[1], p[2], 1 };
    memcpy(m, t, sizeof(t));
}

float yaw_of_dir(float x, float z) { return atan2f(x, z); }

void head_angles(const VrxPose& h, float* yawDeg, float* pitchDeg)
{
    float b[3];
    qrot(h.q, kZ, b); // back
    *yawDeg = atan2f(b[0], b[2]) * 180.0f / kPi; // left positive
    float fy = -b[1];
    *pitchDeg = asinf(fy < -1 ? -1 : fy > 1 ? 1 : fy) * 180.0f / kPi;
}

float wrap(float a)
{
    while (a > kPi) a -= 2 * kPi;
    while (a < -kPi) a += 2 * kPi;
    return a;
}

// ---------------------------------------------------------------- world queries
float ray(const float* a, const float* b, float* lenOut = NULL)
{
    float d[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (lenOut)
        *lenOut = len;
    if (len < 1e-3f)
        return len;
    for (int i = 0; i < 3; i++)
        d[i] /= len;
    return pc_cam_env_ray(a, d, len);
}

bool line_of_sight(const float* a, const float* b)
{
    float len;
    float hit = ray(a, b, &len);
    return hit >= len - 0.05f;
}

// Not touching geometry: short rays every way find nothing closer than r.
bool clear_around(const float* p, float r)
{
    static const float dirs[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (const float* d : dirs)
        if (pc_cam_env_ray(p, d, r) < r)
            return false;
    return true;
}

void cut(const char* why)
{
    s_black = 1.0f;
    s_cutReason = why;
    s_cuts++;
    if (s_layers)
    {
        vrx_fade_to(1.0f, 0.0f); // black now, then back over fade_time
        vrx_fade_to(0.0f, C.fadeTime);
    }
    pc_log("[vr] cut (%.2fs fade): %s", C.fadeTime, why);
}

// ---------------------------------------------------------------- logs
FILE* open_log(const char* env, const char* name, const char* header)
{
    const char* path = env ? getenv(env) : NULL;
    std::string p;
    if (path && *path)
        p = path;
    else
    {
        const char* d = getenv("PC_SHOT_DIR");
        if (!d || !*d)
            return NULL;
        p = std::string(d) + "\\" + name;
    }
    FILE* f = fopen(p.c_str(), "w");
    if (f)
        fputs(header, f);
    return f;
}

void open_logs()
{
    s_csv = open_log("PC_VRCSV", "vr_frames.csv",
                     "xr_frame,sim_frame,replay,pred_time_s,frame_interval_ms,vi_wait_ms,sim_work_ms,draws,owned_draws,"
                     "copied_kb,capture_ms,replay_ms,eye_w,eye_h,msaa,head_yaw_deg,head_pitch_deg,rig_yaw_deg,"
                     "origin_x,origin_y,origin_z,scooby_x,scooby_y,scooby_z,following,snaps,culled,"
                     "mode,flags,black,dim,inside,game_fade,hud_draws,should_render,visible,pose_to_submit_us,cuts,boom,"
                     "layers,qvr_fade,vignette,turn_mode,listener_yaw_deg,move_ref_deg,laser_line,menu_open,eyes_ms,finish_ms,"
                     "head_y\n");
    s_inCsv = open_log(NULL, "vr_input.csv",
                       "time_s,sim_frame,touch_active,touch_buttons,touch_sx,touch_sy,touch_cx,touch_cy,touch_tl,touch_tr,"
                       "events,pad_buttons,pad_sx,pad_sy,menu_open,snaps,note,raw_ry\n");
    s_hapCsv = open_log(NULL, "vr_haptics.csv", "time_s,sim_frame,chan,command,amplitude,backend\n");
    s_rigCsv = open_log(NULL, "vr_rig.csv",
                        "time_s,sim_frame,rig_yaw_deg,zoom_m,boom,noclip,orbit_x,zoom_y,touch_thumbs,pad_thumbs,scooby_x,"
                        "scooby_y,scooby_z,noclip_toggles,cuts,turn_mode\n");
}

// ---------------------------------------------------------------- diorama
const char* area_of(unsigned int scene)
{
    const char* name;
    const unsigned int* scenes;
    for (int i = 0; pc_debug_area(i, &name, &scenes); i++)
        for (int k = 0; scenes && scenes[k]; k++)
            if (scenes[k] == scene)
                return name;
    return "(not in the warp list)";
}

void scene_text(unsigned int id, char* out)
{
    for (int i = 0; i < 4; i++)
    {
        char c = (char)(id >> (24 - 8 * i));
        out[i] = c >= 32 && c < 127 ? c : '?';
    }
    out[4] = 0;
}

// A viewpoint over the area around focus: in sight of Scooby's head, not in
// or against a wall. Tried from far and high to near and low, all around.
bool pick_anchor(const float* focus, Anchor* a)
{
    char sc[5];
    scene_text(s_scene, sc);
    a->scene = s_scene;
    memcpy(a->focus, focus, sizeof(a->focus));
    float head[3] = { focus[0], focus[1] + 0.9f, focus[2] };
    char key[64];
    snprintf(key, sizeof(key), "vr.diorama_%s", sc);
    const char* fixed = pc_setting_str(key, "");
    float fp[3];
    if (fixed && sscanf(fixed, "%f,%f,%f", &fp[0], &fp[1], &fp[2]) == 3)
    {
        memcpy(a->pos, fp, sizeof(fp));
        a->yaw = yaw_of_dir(focus[0] - fp[0], focus[2] - fp[2]);
        a->valid = true;
        pc_log("[vr] diorama %s (%s): fixed point %.1f %.1f %.1f (%s, line of sight %d)", sc, area_of(s_scene), fp[0], fp[1],
               fp[2], key, line_of_sight(fp, head) ? 1 : 0);
        return true;
    }
    // Seated players look about level, so low and close first: Scooby then
    // sits 20-30 degrees below the horizon instead of under the view.
    static const float dists[] = { 8, 10, 6, 12, 4 };
    static const float heights[] = { 3, 4.5f, 6, 2, 8 };
    int tried = 0;
    for (float d : dists)
        for (float h : heights)
            for (int k = 0; k < 8; k++)
            {
                float yaw = s_rigYaw + (float)((k + 1) / 2) * 45.0f * kDeg * ((k & 1) ? 1.0f : -1.0f);
                float p[3] = { focus[0] - sinf(yaw) * d, focus[1] + h, focus[2] - cosf(yaw) * d };
                tried++;
                if (line_of_sight(head, p) && line_of_sight(p, head) && clear_around(p, 0.6f))
                {
                    memcpy(a->pos, p, sizeof(p));
                    a->yaw = yaw;
                    a->valid = true;
                    pc_log("[vr] diorama %s (%s): anchor %.1f %.1f %.1f, %.0f back %.1f up, yaw %.0f (%d candidates)", sc,
                           area_of(s_scene), p[0], p[1], p[2], d, h, yaw / kDeg, tried);
                    return true;
                }
            }
    a->valid = false;
    pc_log("[vr] diorama %s (%s): no clear viewpoint in %d candidates, following instead", sc, area_of(s_scene), tried);
    return false;
}

// ---------------------------------------------------------------- frame helpers
void eye_fx_common(GpuVrEyeFx* fx, const VrxView& v, const float* eyeXrView, float nM, float fM)
{
    memcpy(fx->xrView, eyeXrView, sizeof(fx->xrView));
    xr_proj(v.fov, nM, fM, fx->xrProj);
    fx->brightness = clampf(pc_setting_float("graphics.brightness", 1.0f), 0.5f, 2.0f);
}

void quad_at(const float* pos, float yaw, float dist, float y, float deg, float aspectHW, GpuVrQuad* q)
{
    float fwd[3] = { -sinf(yaw), 0, -cosf(yaw) };
    float right[3] = { cosf(yaw), 0, -sinf(yaw) };
    float hw = dist * tanf(deg * 0.5f * kDeg);
    float hh = hw * aspectHW;
    for (int i = 0; i < 3; i++)
    {
        q->c[i] = pos[i] + fwd[i] * dist;
        q->r[i] = right[i] * hw;
        q->u[i] = (i == 1) ? hh : 0.0f;
    }
    q->c[1] += y;
    q->alpha = 1.0f;
    q->on = true;
}

void update_hud_anchor(const VrxFrame& f, float dt)
{
    float hy, hp;
    head_angles(f.head, &hy, &hp);
    hy *= kDeg;
    float k = 1.0f - expf(-dt / 0.5f);
    if (!s_hudYawValid)
    {
        s_hudYaw = hy;
        memcpy(s_hudPos, f.head.p, sizeof(s_hudPos));
        s_hudYawValid = true;
    }
    for (int i = 0; i < 3; i++)
        s_hudPos[i] += (f.head.p[i] - s_hudPos[i]) * k;
    if (C.hudFollow)
    {
        // Lazy follow: only once the head is well away, at a constant rate.
        static bool chasing;
        float d = wrap(hy - s_hudYaw);
        if (fabsf(d) > 20.0f * kDeg)
            chasing = true;
        if (chasing)
        {
            float step = 90.0f * kDeg * dt;
            if (fabsf(d) <= 5.0f * kDeg + step)
                chasing = false;
            s_hudYaw += d > 0 ? (step < d ? step : d) : (-step > d ? -step : d);
        }
    }
}

void update_overlay_scale(int hudW, int hudH)
{
    // Eye pixels per tangent unit at the centre, HUD width in tangents.
    const VrxFov& fv = s_last.views[0].fov;
    float span = tanf(fv.right) - tanf(fv.left);
    if (span <= 0 || s_eyeW <= 0 || hudW <= 0)
        return;
    float hudEyePx = 2.0f * tanf(C.hudDeg * 0.5f * kDeg) * (s_eyeW / span);
    float k = hudEyePx / hudW;           // eye pixels per HUD pixel
    int S = (int)ceilf(21.0f / (7.0f * k));
    // The longest page (VR SETTINGS: 2 header lines + 15 rows) must fit the
    // HUD's height too: a 16:9 window (3840x2160) is short for 40 degrees.
    int fit = hudH > 0 ? (hudH - 16) / (9 * 17) : S;
    if (S > fit)
        S = fit;
    S = S < 3 ? 3 : S > 24 ? 24 : S;
    if (S != s_overlayScale)
        pc_log("[vr] F1 menu scale %d: cap height %.1f eye px (HUD %d px = %.0f eye px, %.0f deg)", S, 7.0f * S * k, hudW,
               hudEyePx, C.hudDeg);
    s_overlayScale = S;
    s_capPx = 7.0f * S * k;
}

} // namespace

void vr_atexit()
{
    if (s_on <= 0)
        return;
    if (s_iniDirty)
        save_comfort();
    pc_log("[vr] shutting down the VR session");
    pc_log("[vr] sound listener: %lld updates from questvr's listener", s_listenerQvr);
    vrx_shutdown();
    s_on = 0;
    if (s_csv) fclose(s_csv), s_csv = NULL;
    if (s_inCsv) fclose(s_inCsv), s_inCsv = NULL;
    if (s_hapCsv) fclose(s_hapCsv), s_hapCsv = NULL;
}

extern "C" {

void pc_vr_request(int on) { s_request = on; }

// scooby_vr.exe (PC_VR_DEFAULT) starts VR unless --flat or [vr] enabled = 0; without a runtime it still falls back to flat.
#ifndef PC_VR_DEFAULT
#define PC_VR_DEFAULT 0
#endif
static int vr_wanted_now(void)
{
    if (s_request >= 0)
    {
        return s_request > 0;
    }
    return pc_setting_int("vr.enabled", PC_VR_DEFAULT) != 0;
}

int pc_vr_wanted(void) { return vr_wanted_now(); }

int pc_vr_on(void)
{
    if (s_on < 0)
    {
        int want = vr_wanted_now();
        pc_log("[vr] launch: VR %s (%s)", want ? "requested" : "off: flat", s_request > 0 ? "--vr" : s_request == 0 ? "--flat" : "default / vr.enabled");
        s_on = 0;
        if (want)
        {
            load_cfg();
            VrxInitInfo ii;
            memset(&ii, 0, sizeof(ii));
            ii.backend = pc_setting_str("vr.backend", "questvr");
            ii.eyeScale = C.eyeScale;
            s_iniPath = ini_path();
            ii.iniPath = s_iniPath.c_str();
            std::string qcsv;
            const char* d = getenv("PC_SHOT_DIR");
            if (d && *d)
            {
                qcsv = std::string(d) + "\\qvr_frames.csv";
                ii.csvPath = qcsv.c_str();
            }
            if (vrx_init(&ii))
            {
                s_layers = vrx_has_layers() != 0;
                load_comfort();
                apply_comfort();
                s_finishMode = pc_setting_int("vr.finish", 0);
                gpu_vr_set_finish(s_finishMode);
                open_logs();
                vrx_eye_size(&s_eyeW, &s_eyeH);
                s_on = 1;
                atexit(vr_atexit); // end the session cleanly (the runtime writes its report)
                gpu_vr_set_recording(true, C.mirror != 0);
                gpu_vr_set_live(true); // boot and title: theater
                const char* shot = getenv("PC_VRSHOT");
                if (shot)
                {
                    s_shotAt = atoi(shot);
                    const char* c = strchr(shot, ',');
                    s_shotStep = c ? atoi(c + 1) : 0;
                }
                pc_log("[vr] on: backend %s, eyes %dx%d, msaa %d, %d display frames per game frame, mode %s, mirror %d",
                       vrx_backend_name(), s_eyeW, s_eyeH, C.msaa, C.replays, C.diorama ? "diorama" : "follow", C.mirror);
                pc_log("[vr] HUD %.1f m, %.0f deg; theater %.1f m, %.0f deg; fades %.2f s; boom min %.1f", C.hudDist,
                       C.hudDeg, C.theaterDist, C.theaterDeg, C.fadeTime, C.boomMin);
                pc_log("[vr] layers: %s; after the eyes: %s", s_layers ? "questvr (HUD, theater, laser, fades, comfort)" :
                       "game-side (backend has none)", s_finishMode == 1 ? "glFinish" : s_finishMode == 2 ? "nothing" : "glFlush");
                // First pose, so the first game frame can cull.
                VrxFrame f;
                memset(&f, 0, sizeof(f));
                if (vrx_wait_begin_frame(&f))
                {
                    s_last = f;
                    s_haveLast = true;
                    VrxEndInfo e;
                    memset(&e, 0, sizeof(e));
                    e.skip = 1;
                    vrx_end_frame(&f, &e);
                }
            }
            else
            {
                pc_log("[vr] no VR runtime: playing flat");
            }
        }
    }
    return s_on;
}

void pc_vr_note_main_camera(void* cam)
{
    if (pc_vr_on())
        s_mainCam = cam;
}

int pc_vr_is_main_camera(const void* cam) { return s_on > 0 && cam && cam == s_mainCam; }

// ---------------------------------------------------------------- rig
// Comfort follow rig (Lucky's Tale style): a focus point trails Scooby and
// only moves once he is more than the dead zone away, at a constant speed,
// until it is close again. The rig never turns by itself: its yaw changes
// only on a snap turn. Pitch and roll come from the head alone. Cutscenes and
// path cameras keep the game's camera (they play on the theater screen).
int pc_vr_rig_camera(float* m, const float* player, float dt)
{
    if (!pc_vr_on())
        return 0;
    int g = pc_vr_game_flags();
    if (g & (PC_VRG_CUTSCENE | PC_VRG_PATHCAM))
        return 0;
    memcpy(s_player, player, sizeof(s_player));
    if (!s_rigYawValid)
    {
        // Start facing where the game's camera faced (level).
        float ax = m[8], az = m[10];
        s_rigYaw = (ax * ax + az * az) > 1e-6f ? yaw_of_dir(ax, az) : 0.0f;
        s_rigYawValid = true;
    }
    float target[3] = { player[0], player[1], player[2] };
    if (!s_focusValid)
    {
        memcpy(s_focus, target, sizeof(s_focus));
        s_focusValid = true;
    }
    // M8: VR noclip keeps the rig (no theater, no head pitch from a stick); the focus sticks to Scooby.
    const bool noclip = (g & PC_VRG_NOCLIP) != 0;
    if (noclip)
    {
        memcpy(s_focus, target, sizeof(s_focus));
        s_following = false;
    }
    if (s_zoom <= 0)
        s_zoom = clampf(C.rigDist, C.zoomMinM * C.worldScale, C.zoomMaxM * C.worldScale);
    const float dist = s_zoom;
    float rigH = C.rigHeight * dist / (C.rigDist > 0.1f ? C.rigDist : 3.5f); // same look-down angle at any zoom
    rigH = rigH < 0.9f ? 0.9f : rigH;
    float d[3] = { target[0] - s_focus[0], target[1] - s_focus[1], target[2] - s_focus[2] };
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (noclip)
        ;
    else if (len > C.maxLag)
    {
        // A warp, a door, a respawn: cut there under a fade (never a glide).
        // The game's own respawn decides where; the rig only follows.
        memcpy(s_focus, target, sizeof(s_focus));
        s_following = false;
        s_boomLen = -1;
        char why[96];
        snprintf(why, sizeof(why), "Scooby moved %.1f units at once (warp, door or respawn)", len);
        cut(why);
    }
    else
    {
        if (len > C.deadzone)
            s_following = true;
        if (s_following)
        {
            float step = C.speed * dt;
            float stopAt = C.deadzone * 0.25f;
            if (len - step <= stopAt)
            {
                step = len - stopAt > 0 ? len - stopAt : 0;
                s_following = false;
            }
            if (len > 1e-6f)
                for (int i = 0; i < 3; i++)
                    s_focus[i] += d[i] / len * step;
        }
    }
    // questvr comfort turns (Touch right stick) and gamepad smooth turns.
    if (s_turnPending != 0.0f)
    {
        s_rigYaw += s_turnPending;
        s_turnPending = 0.0f;
    }
    // Snap turns (right stick / C-stick, or PC_VRSNAP) turn the rig around the focus.
    while (s_snapsPending)
    {
        int dir = s_snapsPending > 0 ? 1 : -1;
        s_snapsPending -= dir;
        s_rigYaw -= dir * C.snapDeg * kPi / 180.0f; // right turns clockwise from above
        s_snapCount++;
        pc_log("[vr] snap %s to %.0f deg", dir > 0 ? "right" : "left", s_rigYaw * 180.0f / kPi);
    }
    float r[3], u[3], a[3];
    rig_basis(r, u, a);
    float want[3];
    float head[3] = { s_focus[0], s_focus[1] + 0.9f, s_focus[2] };
    bool dioramaUsed = false;
    if (C.diorama)
    {
        // One anchor per scene (warp area), re-picked when Scooby leaves its
        // room (too far, or out of sight for a second): a cut, never a glide.
        bool need = !s_anchor.valid || s_anchor.scene != s_scene;
        if (s_anchor.valid && !need)
        {
            // Distance from the viewpoint itself: far away, Scooby is too small to play.
            float dx = player[0] - s_anchor.pos[0], dz = player[2] - s_anchor.pos[2];
            float ph[3] = { player[0], player[1] + 0.9f, player[2] };
            s_anchorBlocked = line_of_sight(s_anchor.pos, ph) ? 0.0f : s_anchorBlocked + dt;
            if (sqrtf(dx * dx + dz * dz) > C.dioramaRadius || s_anchorBlocked > 0.3f)
            {
                need = true;
                cut(s_anchorBlocked > 0.3f ? "diorama: Scooby out of sight, new viewpoint" : "diorama: new room");
            }
        }
        static unsigned int failedScene;
        static float failedAt[3];
        if (need)
        {
            float fd = sqrtf((player[0] - failedAt[0]) * (player[0] - failedAt[0]) + (player[2] - failedAt[2]) * (player[2] - failedAt[2]));
            if (failedScene != s_scene || fd > 4.0f)
            {
                s_anchorBlocked = 0;
                if (pick_anchor(player, &s_anchor))
                {
                    s_rigYaw = s_anchor.yaw;
                    failedScene = 0;
                }
                else
                {
                    failedScene = s_scene;
                    memcpy(failedAt, player, sizeof(failedAt));
                }
            }
        }
        if (s_anchor.valid && s_anchor.scene == s_scene)
        {
            memcpy(want, s_anchor.pos, sizeof(want));
            dioramaUsed = true;
            // Seated: the XR origin is the head; put the head at the anchor.
        }
    }
    if (!dioramaUsed)
    {
        for (int i = 0; i < 3; i++)
            want[i] = s_focus[i] - a[i] * dist;
        want[1] = s_focus[1] + rigH;
        // Boom: never behind a wall from Scooby's head, never shorter than
        // boom_min (rise over him instead); if nothing fits, the inside fade
        // covers it.
        float len0;
        float hit = noclip ? 1e9f : ray(head, want, &len0);
        if (noclip)
            len0 = 0;
        const bool blocked = !noclip && hit < len0 - 0.01f;
        if (blocked)
        {
            float k = hit - 0.3f;
            if (k >= C.boomMin)
            {
                for (int i = 0; i < 3; i++)
                    want[i] = head[i] + (want[i] - head[i]) / len0 * k;
            }
            else
            {
                bool found = false;
                static const float rise[] = { 1.5f, 3.0f, 4.5f };
                for (float extra : rise)
                {
                    float c2[3];
                    for (int i = 0; i < 3; i++)
                        c2[i] = s_focus[i] - a[i] * dist * 0.6f;
                    c2[1] = s_focus[1] + rigH + extra;
                    float l2;
                    float h2 = ray(head, c2, &l2);
                    float k2 = h2 < l2 - 0.01f ? h2 - 0.3f : l2;
                    if (k2 >= C.boomMin)
                    {
                        for (int i = 0; i < 3; i++)
                            want[i] = head[i] + (c2[i] - head[i]) / l2 * k2;
                        found = true;
                        break;
                    }
                }
                if (!found)
                    for (int i = 0; i < 3; i++)
                        want[i] = head[i] + (want[i] - head[i]) / len0 * C.boomMin;
            }
        }
        // The boom shortens at once (a cut when it is a big step) and
        // lengthens again only at the follow speed.
        float bl = sqrtf((want[0] - head[0]) * (want[0] - head[0]) + (want[1] - head[1]) * (want[1] - head[1]) +
                         (want[2] - head[2]) * (want[2] - head[2]));
        // M8: the boom never glides by itself (Duff: the swings 'zoomed in', jarring). Free of walls it follows
        // the zoom stick at once; a wall shortens it only after 0.2 s and a clear path lengthens it after 0.6 s,
        // and a change of more than 0.75 units is a cut under a short fade.
        if (s_boomLen < 0 || noclip || (!blocked && !s_boomBlocked))
        {
            s_boomLen = bl;
            s_boomShortFor = s_boomLongFor = 0;
        }
        else if (bl < s_boomLen - 0.05f)
        {
            s_boomLongFor = 0;
            if ((s_boomShortFor += dt) >= 0.2f)
            {
                if (s_boomLen - bl > 0.75f)
                    cut("boom pulled in by a wall");
                s_boomLen = bl;
                s_boomShortFor = 0;
            }
        }
        else if (bl > s_boomLen + 0.05f)
        {
            s_boomShortFor = 0;
            if ((s_boomLongFor += dt) >= 0.6f)
            {
                if (bl - s_boomLen > 0.75f)
                    cut("boom back out (path clear)");
                s_boomLen = bl;
                s_boomLongFor = 0;
            }
        }
        else
        {
            s_boomLen = bl;
            s_boomShortFor = s_boomLongFor = 0;
        }
        s_boomBlocked = blocked || fabsf(s_boomLen - bl) > 0.05f;
        if (bl > 1e-3f && fabsf(s_boomLen - bl) > 1e-4f)
            for (int i = 0; i < 3; i++)
                want[i] = head[i] + (want[i] - head[i]) / bl * s_boomLen;
    }
    memcpy(s_origin, want, sizeof(s_origin));
    s_originValid = true;

    // The game's camera: at the head, level, facing the rig yaw (plus the head
    // yaw when the stick follows the head). The game moves Scooby relative to it,
    // so the left stick is relative to the rig and the head.
    float yaw = s_rigYaw;
    float hp[3] = { s_origin[0], s_origin[1], s_origin[2] };
    if (s_haveLast)
    {
        float hm[16];
        pose_to_world(s_last.head, hm);
        hp[0] = hm[12], hp[1] = hm[13], hp[2] = hm[14];
        if (C.moveHead)
        {
            // The left stick follows the head, or a hand's aim (vr.ini move = hand).
            float fx = hm[8], fz = hm[10];
            VrxHands hands;
            if (s_cf.moveHand && vrx_hands(&hands) && hands.valid[s_cf.hand & 1])
            {
                float am[16];
                pose_to_world(hands.aim[s_cf.hand & 1], am);
                if (am[8] * am[8] + am[10] * am[10] > 1e-4f)
                    fx = am[8], fz = am[10];
            }
            if (fx * fx + fz * fz > 1e-4f)
                yaw = yaw_of_dir(fx, fz);
        }
    }
    s_moveRefDeg = wrap(yaw - s_rigYaw) / kDeg;
    if (s_rigCsv)
        fprintf(s_rigCsv, "%.3f,%lld,%.2f,%.3f,%.3f,%d,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f,%d,%d,%d\n", now_s(), s_simFrame,
                s_rigYaw / kDeg, dist / C.worldScale, s_boomLen, noclip ? 1 : 0, s_lastRx, s_lastRy, s_in.thumbs, s_padThumbs,
                player[0], player[1], player[2], s_noclipToggles, s_cuts, s_cf.turnMode);
    float sy = sinf(yaw), cy = cosf(yaw);
    m[0] = cy, m[1] = 0, m[2] = -sy;
    m[4] = 0, m[5] = 1, m[6] = 0;
    m[8] = sy, m[9] = 0, m[10] = cy;
    m[12] = hp[0], m[13] = hp[1], m[14] = hp[2];
    ((unsigned int*)m)[3] = 0;
    return 1;
}

// ---------------------------------------------------------------- input
void pc_vr_input_tick(void)
{
    if (s_on <= 0)
        return;
    unsigned int ev = s_pendingEvents;
    s_pendingEvents = 0;
    // M8: both stick clicks within combo_ms (default 150 ms) toggle noclip, once per press (Touch L+R thumbstick
    // or gamepad L3+R3; the two sources are separate so one cannot complete the other's press). While a click
    // could still become the combo, or the combo is held, the single click's own action (recenter on hold)
    // does not fire.
    {
        static int prevT, prevP;
        static int src; // 1 Touch, 2 gamepad: the source of the pending / fired combo
        unsigned int nowMs = pc_ticks_ms();
        int t = s_in.thumbs & 3, p = s_padThumbs & 3;
        int riseT = t & ~prevT, riseP = p & ~prevP;
        prevT = t, prevP = p;
        if (s_comboState == 0 && (riseT || riseP))
        {
            src = riseT ? 1 : 2;
            s_comboState = 1;
            s_comboAt = nowMs;
        }
        int held = src == 1 ? t : p;
        if (s_comboState == 1)
        {
            if (held == 3 && nowMs - s_comboAt <= (unsigned)C.comboMs)
            {
                pc_debug_noclip_toggle();
                s_noclipToggles++;
                s_comboState = 2;
                pc_log("[vr] %s both stick clicks (%u ms apart): noclip toggled (%d)", src == 1 ? "Touch" : "gamepad",
                       nowMs - s_comboAt, s_noclipToggles);
                if (s_inCsv)
                    fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,,,,,%d,%d,stick clicks -> noclip toggle (%s),\n", now_s(), s_simFrame,
                            s_in.active, pc_debug_menu_active(), s_snapCount, src == 1 ? "touch" : "gamepad");
            }
            else if (nowMs - s_comboAt > (unsigned)C.comboMs)
                s_comboState = held ? 2 : 0; // a single click: no combo this press (held until released)
            else if (!held)
                s_comboState = 0;
        }
        if (s_comboState == 2 && !held)
            s_comboState = 0;
        static bool comboUsed;
        if (s_comboState == 2 && held == 3)
            comboUsed = true;
        if (!t && !p)
            comboUsed = false;
        // Recenter: the right stick click held alone for a second (Touch or gamepad), never during the combo.
        static unsigned int rStart;
        static bool rDone;
        bool rOnly = (t == 2 || p == 2) && !comboUsed && s_comboState != 1;
        if (rOnly)
        {
            if (!rStart)
                rStart = nowMs ? nowMs : 1;
            if (!rDone && nowMs - rStart >= 1000)
            {
                rDone = true;
                ev |= VRX_EVT_RECENTER;
            }
        }
        else
        {
            rStart = 0;
            rDone = false;
        }
        if ((ev & VRX_EVT_RECENTER) && (s_comboState == 1 || comboUsed || (t == 3)))
        {
            ev &= ~VRX_EVT_RECENTER;
            pc_log("[vr] recenter hold ignored: both stick clicks are the noclip combo");
        }
    }
    // M9: the left Menu button never arrives through Steam Link, so the left grip is a second way in: a tap is
    // Start (pause / resume), a hold of left_grip_hold seconds (0.6) opens or closes the F1 menu. Off in noclip,
    // where the grip is the fast-fly key. Menu keeps working as before.
    {
        static bool gDown, gDone;
        static unsigned int gAt;
        const unsigned int nowG = pc_ticks_ms();
        const bool g = gDown ? s_in.gripL >= 30 : s_in.gripL >= 60;
        const bool usable = C.gripMenu && !(s_flags & PC_VRG_NOCLIP);
        if (g && !gDown)
        {
            gDown = true;
            gDone = false;
            gAt = nowG;
        }
        else if (g && !gDone && usable && nowG - gAt >= (unsigned)(C.gripHoldS * 1000.0f))
        {
            gDone = true;
            ev |= VRX_EVT_MODMENU;
            pc_log("[vr] left grip held: F1 menu");
        }
        else if (!g && gDown)
        {
            gDown = false;
            if (!gDone && usable && !pc_debug_menu_active()) // M10: also on the title / front-end screens (no IN_SCENE test)
            {
                s_injectStart = 3;
                pc_log("[vr] left grip tap: Start");
                if (s_inCsv)
                    fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,,,,,%d,%d,left grip tap -> Start\n", now_s(), s_simFrame, s_in.active,
                            pc_debug_menu_active(), s_snapCount);
            }
        }
    }
    if (ev & VRX_EVT_MODMENU)
    {
        pc_debug_menu_toggle();
        pc_log("[vr] menu held: F1 menu %s", pc_debug_menu_active() ? "open" : "closed");
        if (s_inCsv)
            fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,%u,,,,%d,%d,menu hold -> F1 menu %s\n", now_s(), s_simFrame, s_in.active, ev,
                    pc_debug_menu_active(), s_snapCount, pc_debug_menu_active() ? "open" : "closed");
    }
    if (ev & VRX_EVT_RECENTER)
    {
        vrx_recenter();
        s_hudYawValid = false;
        pc_log("[vr] stick click held: recentered");
        if (s_inCsv)
            fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,%u,,,,%d,%d,stick hold -> recenter\n", now_s(), s_simFrame, s_in.active, ev,
                    pc_debug_menu_active(), s_snapCount);
    }
    if (!pc_debug_menu_active())
        return;
    // F1 menu with Touch: stick up/down/left/right, A ok, B back.
    static int armed = 1;
    static unsigned short prevB;
    int key = -1;
    if (armed)
    {
        if (s_in.sy > 60) key = PC_MENU_UP;
        else if (s_in.sy < -60) key = PC_MENU_DOWN;
        else if (s_in.sx < -60) key = PC_MENU_LEFT;
        else if (s_in.sx > 60) key = PC_MENU_RIGHT;
        if (key >= 0)
            armed = 0;
    }
    if (abs(s_in.sx) < 30 && abs(s_in.sy) < 30)
        armed = 1;
    unsigned short rise = s_in.buttons & ~prevB;
    prevB = s_in.buttons;
    if (rise & 0x0100) key = PC_MENU_OK;   // A
    if (rise & 0x0200) key = PC_MENU_BACK; // B
    if (key >= 0)
    {
        s_swallow |= s_in.buttons;
        pc_debug_menu_key(key);
        static const char* names[] = { "up", "down", "left", "right", "ok", "back" };
        if (s_inCsv)
            fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,,,,,1,%d,F1 menu %s\n", now_s(), s_simFrame, s_in.active, s_snapCount,
                    names[key]);
    }
}

void pc_vr_pad(unsigned short* buttons, int* sx, int* sy, int* cx, int* cy)
{
    if (s_on <= 0)
        return;
    // Touch on top of the gamepad and keyboard: buttons add, the stronger
    // stick wins, so a real pad keeps working at the same time.
    unsigned short padIn = *buttons;
    const float padRx = *cx / 127.0f, padRy = *cy / 127.0f; // gamepad / keyboard C-stick, before Touch is merged
    s_swallow &= s_in.buttons;
    *buttons |= s_in.buttons & ~s_swallow;
    if (abs(s_in.sx) > abs(*sx)) *sx = s_in.sx;
    if (abs(s_in.sy) > abs(*sy)) *sy = s_in.sy;
    if (abs(s_in.cx) > abs(*cx)) *cx = s_in.cx;
    if (abs(s_in.cy) > abs(*cy)) *cy = s_in.cy;
    const bool injected = s_injectStart > 0;
    if (s_injectStart > 0)
    {
        *buttons |= 0x1000; // Start: headset off pauses, on resumes
        s_injectStart--;
    }
    // "Press Start" on the title screen listens for Start only: in VR, Touch A (or a pad's A) counts as Start
    // there too, so the title never waits on the one button the player did not guess.
    if (((s_in.buttons | padIn) & 0x0100) && pc_game_title_screen())
    {
        static bool titleALogged;
        if (!titleALogged)
            pc_log("[vr] title screen: A pressed, sent as Start");
        titleALogged = true;
        *buttons |= 0x1000;
    }
    {
        // M10: every Start the game is given, with its source (the log is how the tests see Start).
        static bool prevStart;
        const bool st = (*buttons & 0x1000) != 0;
        if (st && !prevStart)
        {
            pc_log("[vr] Start -> game from %s%s%s (game flags 0x%x)", (padIn & 0x1000) ? "gamepad/keyboard " : "",
                   (s_in.buttons & 0x1000) ? "Touch menu / XInput " : "", injected ? "left grip / headset " : "", s_flags);
            if (s_inCsv)
                fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,,,,,%d,%d,Start -> game\n", now_s(), s_simFrame, s_in.active,
                        pc_debug_menu_active(), s_snapCount);
        }
        prevStart = st;
    }
    // Right stick (C-stick; with questvr comfort Touch's own stick turns in
    // questvr and arrives here as 0): snap on the edge, re-armed near the
    // centre; or smooth; or off (vr.ini turn).
    static unsigned int lastMs;
    unsigned int nowMs = pc_ticks_ms();
    float dt = lastMs ? (nowMs - lastMs) / 1000.0f : 0.0f;
    dt = dt > 0.1f ? 0.1f : dt;
    lastMs = nowMs;
    // M8: X orbits the rig around Scooby (smooth by default, or snap), Y zooms it toward / away from him. Touch's
    // raw right stick or the gamepad's, whichever is pushed further: never both at once.
    float tx = s_in.active ? s_in.rawRx / 100.0f : 0.0f, ty = s_in.active ? s_in.rawRy / 100.0f : 0.0f;
    float rxIn = fabsf(tx) > fabsf(padRx) ? tx : padRx, ryIn = fabsf(ty) > fabsf(padRy) ? ty : padRy;
    auto shape = [](float v) {
        float a = fabsf(v);
        if (a <= C.stickDead)
            return 0.0f;
        float k = clampf((a - C.stickDead) / (1.0f - C.stickDead), 0.0f, 1.0f);
        k = k * (0.35f + 0.65f * k); // fine control near the centre, full speed at full tilt
        return v < 0 ? -k : k;
    };
    float rx = shape(rxIn), ry = shape(ryIn);
    const bool rigLive = !s_theater && !C.diorama && !pc_debug_menu_active();
    s_lastRx = rigLive ? rx : 0.0f, s_lastRy = rigLive ? ry : 0.0f;
    if (!rigLive)
        s_snapArmed = fabsf(rxIn) < 0.3f;
    else if (s_cf.turnMode == 1)
    {
        if (rxIn > 0.7f && s_snapArmed)
            s_snapsPending++, s_snapArmed = 0;
        else if (rxIn < -0.7f && s_snapArmed)
            s_snapsPending--, s_snapArmed = 0;
        else if (fabsf(rxIn) < 0.3f)
            s_snapArmed = 1;
    }
    else if (s_cf.turnMode == 2 && rx != 0.0f)
    {
        s_turnPending -= rx * s_cf.smoothDegPerSec * kDeg * dt; // right = clockwise from above
        vrx_artificial_motion(fabsf(rx));
    }
    if (rigLive && ry != 0.0f)
    {
        float lo = C.zoomMinM * C.worldScale, hi = C.zoomMaxM * C.worldScale;
        if (s_zoom <= 0)
            s_zoom = clampf(C.rigDist, lo, hi);
        s_zoom = clampf(s_zoom - ry * C.zoomSpeed * C.worldScale * dt, lo, hi); // push = closer
        s_zoomMovedAt = nowMs;
        s_zoomSaved = false;
        if (s_cf.turnMode != 2 || rx == 0.0f)
            vrx_artificial_motion(fabsf(ry) * 0.5f);
    }
    if (!s_zoomSaved && nowMs - s_zoomMovedAt > 1500)
    {
        s_zoomSaved = true;
        s_iniDirty = true;
        s_iniSaveAt = nowMs + 200;
        pc_log("[vr] zoom: %.2f m (saved to vr.ini)", s_zoom / C.worldScale);
    }
    // Scripted: PC_VRSNAP="sec:+1,sec:-1".
    static const char* script = getenv("PC_VRSNAP");
    static int used;
    if (script)
    {
        float now = pc_ticks_ms() / 1000.0f;
        int i = 0;
        for (const char* q = script; q && *q; i++)
        {
            float t = (float)atof(q);
            const char* c = strchr(q, ':');
            int dir = c ? atoi(c + 1) : 1;
            if (i >= used && now >= t)
            {
                s_snapsPending += dir > 0 ? 1 : -1;
                used = i + 1;
            }
            q = strchr(q, ',');
            q = q ? q + 1 : NULL;
        }
    }
    // The game's own camera stick does nothing in VR (the rig has the camera).
    *cx = 0;
    *cy = 0;
    if (s_inCsv)
    {
        static unsigned short lastB = 0xFFFF, lastT = 0xFFFF;
        static int lastS[7];
        int st[7] = { s_in.sx, s_in.sy, s_in.cx, s_in.cy, *sx, *sy, s_in.rawRy };
        if (*buttons != lastB || s_in.buttons != lastT || memcmp(st, lastS, sizeof(st)))
        {
            fprintf(s_inCsv, "%.3f,%lld,%d,0x%04x,%d,%d,%d,%d,%d,%d,0,0x%04x,%d,%d,0,%d,%s,%d\n", now_s(), s_simFrame, s_in.active,
                    s_in.buttons, s_in.sx, s_in.sy, s_in.cx, s_in.cy, s_in.tl, s_in.tr, *buttons, *sx, *sy, s_snapCount,
                    padIn ? "gamepad/keyboard buttons also held" : (abs(*sx) != abs(s_in.sx) || abs(*sy) != abs(s_in.sy)) ? "gamepad stick wins" : "", s_in.rawRy);
            lastB = *buttons, lastT = s_in.buttons;
            memcpy(lastS, st, sizeof(st));
        }
    }
}

void pc_vr_rumble(int chan, unsigned int command)
{
    if (s_on <= 0)
        return;
    float amp = command == 1 ? 0.6f * C.haptics : 0.0f;
    if (chan == 0)
        vrx_rumble(amp, 0.5f);
    if (s_hapCsv)
    {
        fprintf(s_hapCsv, "%.3f,%lld,%d,%u,%.2f,%s\n", now_s(), s_simFrame, chan, command, amp, vrx_backend_name());
        fflush(s_hapCsv);
    }
}

int pc_vr_cull_override(const void* cam, float* m, float* vw)
{
    if (s_theater || !pc_vr_is_main_camera(cam) || !s_haveLast || !s_originValid)
        return 0;
    pose_to_world(s_last.head, m);
    // Widest tangent of either eye, plus a margin for head motion and the eye offsets.
    float tx = 0, ty = 0;
    for (int e = 0; e < 2; e++)
    {
        const VrxFov& f = s_last.views[e].fov;
        float t[2] = { fabsf(tanf(f.left)), fabsf(tanf(f.right)) };
        float u[2] = { fabsf(tanf(f.up)), fabsf(tanf(f.down)) };
        tx = t[0] > tx ? t[0] : tx, tx = t[1] > tx ? t[1] : tx;
        ty = u[0] > ty ? u[0] : ty, ty = u[1] > ty ? u[1] : ty;
    }
    vw[0] = tx * C.cullMargin;
    vw[1] = ty * C.cullMargin;
    s_culledThisFrame = true;
    return 1;
}

void pc_vr_pad_thumbs(int bits) { s_padThumbs = s_on > 0 ? bits : 0; }

// VR noclip: Touch left stick flies (forward / strafe, relative to the head like walking), the right trigger
// rises, the left trigger sinks, right grip (Z) is fast. The gamepad and keyboard come from freecam.cpp.
int pc_vr_noclip_input(float* move)
{
    move[0] = move[1] = move[2] = move[3] = 0.0f;
    if (s_on <= 0)
        return 0;
    if (s_in.active && !pc_debug_menu_active())
    {
        move[0] = clampf(s_in.sy / 127.0f, -1.0f, 1.0f);
        move[1] = clampf(s_in.sx / 127.0f, -1.0f, 1.0f);
        move[2] = clampf((s_in.tr - s_in.tl) / 255.0f, -1.0f, 1.0f);
        move[3] = (s_in.buttons & 0x0010) ? 1.0f : 0.0f;
    }
    return 1;
}

// The game's own camera (xCameraUpdate, before the rig or the free camera replace it). In the theater it is
// what the screen shows: a jump (scripted cut, path camera snapping) gets a short fade instead of a pop.
void pc_vr_observe_camera(const float* m)
{
    if (s_on <= 0)
        return;
    float c[6] = { m[12], m[13], m[14], m[8], m[9], m[10] };
    if (s_camPrevValid && s_theater && (s_flags & PC_VRG_IN_SCENE))
    {
        float dp = sqrtf((c[0] - s_camPrev[0]) * (c[0] - s_camPrev[0]) + (c[1] - s_camPrev[1]) * (c[1] - s_camPrev[1]) +
                         (c[2] - s_camPrev[2]) * (c[2] - s_camPrev[2]));
        float dot = clampf(c[3] * s_camPrev[3] + c[4] * s_camPrev[4] + c[5] * s_camPrev[5], -1.0f, 1.0f);
        float da = acosf(dot) / kDeg;
        unsigned int now = pc_ticks_ms();
        if ((dp > 3.0f || da > 35.0f) && now - s_camJumpAt > 400)
        {
            s_camJumpAt = now;
            s_camJumps++;
            char why[96];
            snprintf(why, sizeof(why), "game camera jump on the theater screen (%.1f units, %.0f deg)", dp, da);
            cut(why);
        }
    }
    memcpy(s_camPrev, c, sizeof(c));
    s_camPrevValid = true;
}

int pc_vr_overlay_scale(int hudW, int hudH)
{
    if (s_on <= 0)
        return 0;
    update_overlay_scale(hudW, hudH);
    return s_overlayScale;
}

} // extern "C"

namespace {

// What to show from now on: the world (rig) or the theater (the game's own
// picture on a screen in a calm room). Changes are cuts under a fade.
void update_mode(bool movie)
{
    int g = movie ? (PC_VRG_MOVIE | s_flags) : pc_vr_game_flags();
    if (g != s_flags)
        pc_log("[vr] game flags 0x%03x -> 0x%03x", s_flags, g);
    s_flags = g;
    bool theater = movie || !(g & PC_VRG_IN_SCENE) ||
                   (g & (PC_VRG_CUTSCENE | PC_VRG_PATHCAM | PC_VRG_LOADING | PC_VRG_MOVIE)) ||
                   ((g & PC_VRG_DEBUGCAM) && !(g & PC_VRG_NOCLIP)) || // M8: VR noclip flies on the rig
                   ((g & PC_VRG_NOTPLAYING) && !(g & PC_VRG_PAUSED));
    if (s_simFrame - s_lastMovieFrame < 3)
        theater = true;
    if (theater != s_theater)
    {
        const char* why = !theater ? "theater -> world" : (g & PC_VRG_CUTSCENE) ? "world -> theater (cutscene)" :
                          (g & PC_VRG_PATHCAM) ? "world -> theater (path camera)" :
                          (g & (PC_VRG_MOVIE)) || movie ? "world -> theater (movie)" :
                          (g & PC_VRG_LOADING) ? "world -> theater (loading)" :
                          (g & PC_VRG_DEBUGCAM) ? "world -> theater (noclip / free camera)" : "world -> theater (menus)";
        cut(why);
        // questvr telemetry markers (check_game_run.py: theater during loads / cutscenes).
        static const char* openKind;
        if (openKind)
        {
            vrx_marker(openKind);
            openKind = NULL;
        }
        if (theater && (g & PC_VRG_LOADING))
            vrx_marker("load_begin"), openKind = "load_end";
        else if (theater && (g & (PC_VRG_CUTSCENE | PC_VRG_MOVIE | PC_VRG_PATHCAM) || movie))
            vrx_marker("cutscene_begin"), openKind = "cutscene_end";
        s_theater = theater;
        if (theater && s_haveLast)
        {
            float hy, hp;
            head_angles(s_last.head, &hy, &hp);
            memcpy(s_theaterPos, s_last.head.p, sizeof(s_theaterPos));
            s_theaterYaw = s_hudYawValid ? s_hudYaw : hy * kDeg;
        }
    }
    gpu_vr_set_live(s_theater);
    unsigned int sc = (g & PC_VRG_IN_SCENE) ? pc_debug_scene_id() : 0;
    if (sc && sc != s_scene)
    {
        char t[5];
        scene_text(sc, t);
        if (s_scene)
        {
            char why[64];
            snprintf(why, sizeof(why), "new scene %s (%s)", t, area_of(sc));
            cut(why);
            vrx_marker("warp");
        }
        s_scene = sc;
        s_anchor.valid = false;
    }
}

// The F1 menu's laser (questvr LASER layer, right hand): ray against the
// visible HUD or theater layer, hit -> HUD pixel row -> menu line. Pointing
// moves the cursor, the right trigger selects.
void laser_tick(int which, int hudH)
{
    static int prevTrig, lastLine = -2;
    bool menu = pc_debug_menu_active() != 0;
    const int hand = 1;
    float len = 2.0f;
    s_laserLine = -1;
    VrxHands h;
    memset(&h, 0, sizeof(h));
    VrxPose lp;
    float sz[2] = { 0, 0 };
    if (menu && vrx_hands(&h) && h.valid[hand] && vrx_layer_pose(which, &lp, sz) && sz[0] > 0 && sz[1] > 0)
    {
        static const float fwd[3] = { 0, 0, -1 };
        float d[3], n[3], xa[3], ya[3];
        qrot(h.aim[hand].q, fwd, d);
        qrot(lp.q, kZ, n);
        qrot(lp.q, kX, xa);
        qrot(lp.q, kY, ya);
        float denom = d[0] * n[0] + d[1] * n[1] + d[2] * n[2];
        if (fabsf(denom) > 1e-4f)
        {
            const float* o = h.aim[hand].p;
            float co[3] = { lp.p[0] - o[0], lp.p[1] - o[1], lp.p[2] - o[2] };
            float t = (co[0] * n[0] + co[1] * n[1] + co[2] * n[2]) / denom;
            if (t > 0.05f && t < 20.0f)
            {
                float rel[3];
                for (int i = 0; i < 3; i++)
                    rel[i] = o[i] + d[i] * t - lp.p[i];
                float u = (rel[0] * xa[0] + rel[1] * xa[1] + rel[2] * xa[2]) / sz[0] + 0.5f;
                float v = 0.5f - (rel[0] * ya[0] + rel[1] * ya[1] + rel[2] * ya[2]) / sz[1];
                if (u >= 0 && u <= 1 && v >= 0 && v <= 1)
                {
                    len = t;
                    int S = s_overlayScale > 0 ? s_overlayScale : 3;
                    float py = v * hudH;
                    if (py >= 8.0f)
                        s_laserLine = (int)floorf((py - 8.0f) / (9.0f * S));
                }
            }
        }
    }
    int trig = menu && s_in.tr > 180;
    bool click = trig && !prevTrig;
    prevTrig = trig;
    // Hover follows the hand, not the panel: a line change only moves the
    // cursor once the aim itself has turned (the stick keeps the cursor while
    // the HUD shifts under a resting laser, e.g. after a height change).
    static float hoverDir[3] = { 0, 0, 0 };
    bool aimMoved = true;
    if (menu && h.valid[hand])
    {
        static const float fwd[3] = { 0, 0, -1 };
        float d[3];
        qrot(h.aim[hand].q, fwd, d);
        aimMoved = d[0] * hoverDir[0] + d[1] * hoverDir[1] + d[2] * hoverDir[2] < cosf(0.75f * kDeg);
        if (aimMoved || click)
            memcpy(hoverDir, d, sizeof(d));
    }
    if (menu && s_laserLine >= 0 && ((s_laserLine != lastLine && aimMoved) || click))
    {
        int row = pc_debug_menu_point(s_laserLine, click ? 1 : 0);
        if (click)
        {
            s_swallow |= s_in.buttons; // the trigger stays away from the game until released
            pc_log("[vr] laser click: menu line %d (%s)", s_laserLine, row ? "row" : "no row");
            if (s_inCsv)
                fprintf(s_inCsv, "%.3f,%lld,%d,,,,,,,,,,,,1,%d,laser click line %d\n", now_s(), s_simFrame, s_in.active,
                        s_snapCount, s_laserLine);
        }
    }
    if (aimMoved || click || s_laserLine < 0)
        lastLine = s_laserLine;
    vrx_laser(menu ? 1 : 0, hand, len);
}

// Test: PC_VRDOOR=<sec>:x,z,yawdeg measures a door (F7 world scale): from
// (x, floor, z) facing yaw, forward rays at every height and side offset
// through the camera collision world.
void door_probe()
{
    static const char* spec = getenv("PC_VRDOOR");
    if (!spec || pc_ticks_ms() < (unsigned int)(atof(spec) * 1000))
        return;
    float x, z, yd;
    const char* c = strchr(spec, ':');
    spec = NULL;
    if (!c || sscanf(c + 1, "%f,%f,%f", &x, &z, &yd) != 3)
        return;
    float yaw = yd * kDeg, fw[3] = { sinf(yaw), 0, cosf(yaw) }, rt[3] = { cosf(yaw), 0, -sinf(yaw) };
    float top[3] = { x, s_player[1] + 1.0f, z }, bot[3] = { x, s_player[1] - 5.0f, z };
    float down = ray(top, bot);
    float floorY = top[1] - down;
    pc_log("[vr] door probe at %.2f,%.2f yaw %.0f: floor %.3f (Scooby y %.3f), rig eye %.2f above Scooby, scale %.3f", x, z,
           yd, floorY, s_player[1], C.rigHeight, C.worldScale);
    std::string prof;
    char b[48];
    for (float hh = 0.1f; hh <= 4.01f; hh += 0.1f)
    {
        float a[3] = { x, floorY + hh, z }, e[3] = { x + fw[0] * 6, floorY + hh, z + fw[2] * 6 };
        snprintf(b, sizeof(b), " %.1f:%.2f", hh, ray(a, e));
        prof += b;
    }
    pc_log("[vr] door probe forward by height (h:dist, 6 = nothing):%s", prof.c_str());
    for (float hh = 1.0f; hh <= 2.6f; hh += 0.8f)
    {
        prof.clear();
        for (float s2 = -4.0f; s2 <= 4.01f; s2 += 0.1f)
        {
            float a[3] = { x + rt[0] * s2, floorY + hh, z + rt[2] * s2 };
            float e[3] = { a[0] + fw[0] * 6, a[1], a[2] + fw[2] * 6 };
            snprintf(b, sizeof(b), " %.1f:%.2f", s2, ray(a, e));
            prof += b;
        }
        pc_log("[vr] door probe forward by side offset at h %.1f (off:dist):%s", hh, prof.c_str());
    }
    // At the door plane (where the lintel was hit): the opening's height and width.
    float dL = -1;
    for (float hh = 0.1f; hh <= 6.01f && dL < 0; hh += 0.05f)
    {
        float a[3] = { x, floorY + hh, z }, e[3] = { x + fw[0] * 6, floorY + hh, z + fw[2] * 6 };
        float d = ray(a, e);
        if (d < 5.9f)
            dL = d;
    }
    if (dL > 0)
    {
        float p1[3] = { x + fw[0] * (dL + 0.03f), floorY + 0.05f, z + fw[2] * (dL + 0.03f) };
        float p1u[3] = { p1[0], p1[1] + 10.0f, p1[2] };
        float hOpen = 0.05f + ray(p1, p1u);
        float c1[3] = { x + fw[0] * (dL - 0.05f), floorY + 1.0f, z + fw[2] * (dL - 0.05f) };
        float l[3] = { c1[0] - rt[0] * 8, c1[1], c1[2] - rt[2] * 8 }, r[3] = { c1[0] + rt[0] * 8, c1[1], c1[2] + rt[2] * 8 };
        float wl = ray(c1, l), wr = ray(c1, r);
        pc_log("[vr] door probe: door plane %.2f ahead; opening %.2f high (floor to lintel); %.2f to the left jamb, "
               "%.2f to the right (8 = nothing), width %.2f", dL, hOpen, wl, wr, wl + wr);
    }
    // Ceiling over the probe point.
    float up[3] = { x, floorY + 0.1f, z }, upe[3] = { x, floorY + 20.0f, z };
    pc_log("[vr] door probe ceiling %.2f above the floor", 0.1f + ray(up, upe));
}

void frame_loop(bool movie)
{
    door_probe();
    unsigned long long now = pc_perf_counter();
    unsigned long long vi = pc_vi_wait_ticks();
    double interval = s_prevStart ? pc_perf_seconds(now - s_prevStart) * 1000.0 : 0.0;
    double viMs = pc_perf_seconds(vi - s_lastViTicks) * 1000.0;
    double simWork = interval - viMs - s_prevReplayMs;
    s_prevStart = now;
    s_lastViTicks = vi;
    double replayTotal = 0.0;
    if (movie)
        s_lastMovieFrame = s_simFrame;
    // Test switch: PC_VRQUIT=<sec> ends the run cleanly (session end, logs, exit).
    static const char* quit = getenv("PC_VRQUIT");
    if (quit && pc_ticks_ms() >= (unsigned int)(atof(quit) * 1000))
    {
        pc_log("[vr] PC_VRQUIT: exiting");
        exit(0);
    }

    // Session and controllers, once per tick.
    vrx_poll(&s_in);
    s_pendingEvents |= s_in.events;
    if (!s_in.visible && s_visible)
    {
        pc_log("[vr] headset off: pausing");
        vrx_marker("pause");
        if ((s_flags & PC_VRG_IN_SCENE) && !(s_flags & PC_VRG_PAUSED))
        {
            s_injectStart = 3;
            s_pausedByHmd = true;
        }
    }
    else if (s_in.visible && !s_visible)
    {
        pc_log("[vr] headset on: resuming");
        vrx_marker("resume");
        if (s_pausedByHmd && (pc_vr_game_flags() & PC_VRG_PAUSED))
            s_injectStart = 3;
        s_pausedByHmd = false;
    }
    s_visible = s_in.visible != 0;

    // questvr comfort: its turn (Touch right stick) turns our rig.
    VrxComfortState cs;
    if (vrx_comfort_state(&cs))
    {
        s_turnPending += cs.turnDelta;
        if (cs.snaps != s_qvrSnaps)
        {
            pc_log("[vr] questvr turn: %d snaps, rig yaw %.0f deg", cs.snaps, (s_rigYaw + s_turnPending) / kDeg);
            s_snapCount += cs.snaps - s_qvrSnaps;
            s_qvrSnaps = cs.snaps;
        }
        s_vignette = cs.vignette;
    }
    if (s_iniDirty && pc_ticks_ms() >= s_iniSaveAt)
        save_comfort();
    static bool menuWas;
    if ((pc_debug_menu_active() != 0) != menuWas)
    {
        menuWas = !menuWas;
        apply_comfort();
    }
    static bool noclipWas;
    if (((s_flags & PC_VRG_NOCLIP) != 0) != noclipWas)
    {
        noclipWas = !noclipWas;
        pc_log("[vr] noclip %s: vignette %s", noclipWas ? "on" : "off",
               noclipWas ? "suppressed" : (s_cf.vignette ? "back on" : "off (setting)"));
        apply_comfort();
    }

    // This frame was drawn in the mode set at the end of the last one.
    bool contentTheater = s_contentLive || movie;
    update_mode(movie);
    s_contentLive = s_theater;

    GpuVrStats st;
    gpu_vr_stats(&st);
    static float nearM = 0.1f, farM = 1000.0f;
    if (st.nearZ > 0 && st.farZ > st.nearZ)
        nearM = st.nearZ / C.worldScale, farM = st.farZ / C.worldScale;
    bool worldOk = !contentTheater && st.segments > 0 && s_originValid;
    bool shoot = s_shotAt >= 0 && s_simFrame >= s_shotAt &&
                 (s_simFrame == s_shotAt || (s_shotStep > 0 && (s_simFrame - s_shotAt) % s_shotStep == 0));

    // Head or rig inside geometry: black (a ray from Scooby's head to them).
    s_insideTarget = 0;
    if (C.insideFade && worldOk && s_haveLast && s_focusValid && !(s_flags & PC_VRG_NOCLIP))
    {
        float ph[3] = { s_player[0], s_player[1] + 0.9f, s_player[2] };
        float hm[16];
        pose_to_world(s_last.head, hm);
        if (!line_of_sight(ph, hm + 12) || !line_of_sight(ph, s_origin))
            s_insideTarget = 1;
    }
    bool paused = (s_flags & PC_VRG_PAUSED) && !s_theater;
    bool theaterNow = contentTheater || !worldOk;
    if (s_layers)
    {
        // questvr layers, once per game frame (outside the eyes): the HUD buffer
        // goes to a lazy-follow quad in the world, or to the exclusive theater.
        int hw, hh;
        gpu_vr_hud_size(&hw, &hh);
        unsigned int tex = gpu_vr_hud_texture();
        // M8: the panel also follows the head's pitch lazily (outside +-12 deg, at 60 deg/s), so it stays near
        // the centre of view when Duff looks down at Scooby; clamped to -35..+10 deg.
        float hudH = C.hudY;
        if (C.hudPitchFollow && s_haveLast)
        {
            float hy, hp;
            head_angles(s_last.head, &hy, &hp);
            float want = clampf(hp + C.hudPitchOff, -35.0f, 10.0f);
            if (s_hudPitch < -900.0f || !s_hudYawValid)
                s_hudPitch = want;
            static bool moving;
            float dp = want - s_hudPitch;
            if (fabsf(dp) > 12.0f)
                moving = true;
            if (moving)
            {
                float step = 60.0f / 60.0f; // per game frame (60 Hz)
                s_hudPitch += fabsf(dp) <= step ? dp : (dp > 0 ? step : -step);
                if (fabsf(want - s_hudPitch) < 2.0f)
                    moving = false;
            }
            hudH = C.hudY + C.hudDist * tanf(s_hudPitch * kDeg);
        }
        VrxQuad hud = { !theaterNow && tex, 2.0f * C.hudDist * tanf(C.hudDeg * 0.5f * kDeg), C.hudDist, hudH,
                        C.hudFollow ? C.hudFollowDeg : 360.0f };
        VrxQuad th = { theaterNow && tex, 2.0f * C.theaterDist * tanf(C.theaterDeg * 0.5f * kDeg), C.theaterDist, 0.0f,
                       0.0f };
        // M11: theater in line with the room. Placed once per showing (and again after a recenter, or when the
        // head has moved over 0.75 m from where it was placed): straight ahead along the play space's forward
        // (-Z), at the head's height and position then, facing back along +Z. questvr's own THEATER is placed
        // along the head's yaw at that moment, which at boot (headset just put on, looking at the desktop) can be
        // well off to the side for the whole intro and title. The content goes on the HUD quad in WORLD space; a
        // tiny black exclusive theater layer keeps questvr hiding the 3D scene as before.
        static bool thPlaced;
        static float thPos[3];
        static int thRecenters = -1;
        const bool roomTheater = C.theaterRoom && theaterNow && tex;
        if (roomTheater && s_haveLast)
        {
            const float* hp = s_last.head.p;
            const float dx = hp[0] - thPos[0], dz = hp[2] - thPos[2];
            const bool moved = thPlaced && dx * dx + dz * dz > 0.75f * 0.75f;
            if (!thPlaced || thRecenters != vrx_recenter_count() || moved)
            {
                thPos[0] = hp[0], thPos[1] = hp[1], thPos[2] = hp[2];
                thRecenters = vrx_recenter_count();
                float hy, hpitch;
                head_angles(s_last.head, &hy, &hpitch);
                pc_log("[vr] theater placed in line with the room: head (%.2f, %.2f, %.2f), head yaw %.0f deg%s", hp[0], hp[1],
                       hp[2], hy, thPlaced ? (moved ? " (head moved)" : " (recentered)") : "");
                thPlaced = true;
            }
        }
        else if (!theaterNow)
            thPlaced = false;
        if (roomTheater)
            th.blank = 1; // from the first frame, so the theater layer is never made with the content
        if (roomTheater && thPlaced)
        {
            hud.visible = 1;
            hud.widthM = th.widthM;
            hud.distanceM = C.theaterDist;
            hud.heightOffsetM = 0.0f;
            hud.world = 1;
            hud.pose.q[0] = hud.pose.q[1] = hud.pose.q[2] = 0.0f, hud.pose.q[3] = 1.0f;
            hud.pose.p[0] = thPos[0], hud.pose.p[1] = thPos[1], hud.pose.p[2] = thPos[2] - C.theaterDist;
        }
        vrx_layer_update(VRX_LAYER_HUD, hud.visible ? tex : 0, hw, hh, &hud);
        vrx_layer_update(VRX_LAYER_THEATER, th.visible && !th.blank ? tex : 0, hw, hh, &th);
        vrx_wall_penetration(s_inside * 0.10f);
        laser_tick(theaterNow && !hud.world ? VRX_LAYER_THEATER : VRX_LAYER_HUD, hh);
        s_qvrFade = vrx_get_fade();
    }

    for (int k = 0; k < C.replays; k++)
    {
        VrxFrame f = s_last;
        if (!vrx_wait_begin_frame(&f))
            break;
        float dt = (float)(f.period > 0 ? f.period : 1.0 / 120.0);
        float dimT = paused ? C.pauseDim : 0.0f;
        s_dim += clampf(dimT - s_dim, -dt / C.fadeTime, dt / C.fadeTime);
        s_inside += clampf(s_insideTarget - s_inside, -dt / 0.12f, dt / 0.12f);
        unsigned long long t0 = pc_perf_counter();
        VrxEndInfo ei;
        memset(&ei, 0, sizeof(ei));
        ei.simTick = (unsigned long long)s_simFrame;
        ei.nearM = nearM, ei.farM = farM;
        bool drawn = false;
        double poseToSubmit = 0;
        // questvr's exclusive theater hides the 3D scene: submit the layers only (no
        // blank eye images; questvr and its checkers count these as layers-only frames).
        const bool layersOnly = s_layers && theaterNow;
        if (f.shouldRender && !layersOnly && gpu_vr_eye_targets(s_eyeW, s_eyeH, C.msaa))
        {
            vrx_locate_views(&f); // late, just before the eye matrices go in
            update_hud_anchor(f, dt);
            int hudW, hudH;
            gpu_vr_hud_size(&hudW, &hudH);
            float aspect = hudW > 0 ? (float)hudH / hudW : 0.75f;
            float gf = worldOk ? st.screenFade[3] : 0.0f;
            float black = s_layers ? 0.0f : 1.0f - (1.0f - s_black) * (1.0f - s_inside); // questvr fades cuts and walls
            float total = 1.0f - (1.0f - gf) * (1.0f - black);
            unsigned long long te = pc_perf_counter();
            for (int e = 0; e < 2; e++)
            {
                VrxEyeImage img;
                if (!vrx_acquire_eye(e, &img))
                    continue;
                float em[16], ev[16], xv[16];
                pose_to_world(f.views[e].pose, em);
                view_of(em, ev);
                xr_view(f.views[e].pose, xv);
                float tans[4] = { tanf(f.views[e].fov.left), tanf(f.views[e].fov.right), tanf(f.views[e].fov.up),
                                  tanf(f.views[e].fov.down) };
                GpuVrEyeFx fx;
                memset(&fx, 0, sizeof(fx));
                eye_fx_common(&fx, f.views[e], xv, nearM, farM);
                fx.extColor = img.color, fx.extDepth = img.depth;
                fx.world = worldOk;
                if (s_layers && theaterNow)
                {
                    // The exclusive theater layer hides the eyes: nothing to draw.
                    fx.world = false;
                }
                else if (contentTheater || !worldOk)
                {
                    // The theater: room and screen placed where the head was
                    // when it began (head-tracked, never moving by itself).
                    float room[16], rv[16];
                    float base[3] = { s_theaterPos[0], s_theaterPos[1], s_theaterPos[2] };
                    place(base, s_theaterYaw, room);
                    mul16(xv, room, rv);
                    memcpy(fx.xrView, rv, sizeof(rv));
                    float zero[3] = { 0, 0, 0 };
                    quad_at(zero, 0.0f, C.theaterDist, 0.1f, C.theaterDeg, aspect, &fx.screen);
                    fx.room = true;
                    fx.world = false;
                }
                else
                {
                    if (!s_layers)
                        quad_at(s_hudPos, s_hudYaw, C.hudDist, C.hudY, C.hudDeg, aspect, &fx.hud);
                    fx.dim = s_dim;
                }
                if (total > 0.001f)
                {
                    // Colour of the game's fade where it dominates, black for cuts.
                    float wg = total > 0 ? gf * (1.0f - black) / total : 0.0f;
                    fx.fade[0] = st.screenFade[0] * wg, fx.fade[1] = st.screenFade[1] * wg;
                    fx.fade[2] = st.screenFade[2] * wg, fx.fade[3] = total;
                }
                gpu_vr_render_eye(e, ev, tans, &fx);
                if (shoot && k == 0)
                {
                    const char* d = getenv("PC_SHOT_DIR");
                    char path[600];
                    snprintf(path, sizeof(path), "%s\\vr_%s_%05lld.bmp", d && *d ? d : ".", e == 0 ? "L" : "R", s_simFrame);
                    gpu_vr_save_eye(e, path);
                    if (e == 0)
                    {
                        snprintf(path, sizeof(path), "%s\\vr_HUD_%05lld.bmp", d && *d ? d : ".", s_simFrame);
                        gpu_vr_save_hud(path);
                    }
                }
                vrx_release_eye(e);
                drawn = true;
            }
            unsigned long long tf = pc_perf_counter();
            s_eyesMs = pc_perf_seconds(tf - te) * 1000.0;
            gpu_vr_finish();
            s_finishMs = pc_perf_seconds(pc_perf_counter() - tf) * 1000.0;
            poseToSubmit = f.poseReadUs > 0 ? pc_perf_seconds(pc_perf_counter()) * 1e6 - f.poseReadUs : 0;
        }
        ei.skip = drawn || (layersOnly && f.shouldRender) ? 0 : 1;
        vrx_end_frame(&f, &ei);
        // Cuts fade in display time, after the frame: the first frame of a cut is black.
        float blackDrawn = s_black;
        s_black = s_black - dt / C.fadeTime;
        s_black = s_black < 0 ? 0 : s_black;
        double replayMs = pc_perf_seconds(pc_perf_counter() - t0) * 1000.0;
        replayTotal += replayMs;
        if (shoot && k == 0 && drawn)
            pc_log("[vr] saved eyes at game frame %lld (mode %s, cap %.1f px)", s_simFrame, contentTheater ? "theater" : "world",
                   s_capPx);
        if (s_csv)
        {
            float hy, hpch;
            head_angles(f.head, &hy, &hpch);
            fprintf(s_csv,
                    "%lld,%lld,%d,%.4f,%.3f,%.3f,%.3f,%d,%d,%.1f,%.3f,%.3f,%d,%d,%d,%.2f,%.2f,%.1f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,"
                    "%d,%d,%d,%d,0x%03x,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%.1f,%d,%.2f,%d,%.3f,%.3f,%d,%.1f,%.1f,%d,%d,%.3f,%.3f,%.3f\n",
                    (long long)f.index, s_simFrame, k, f.predictedTime, k == 0 ? interval : 0.0, k == 0 ? viMs : 0.0,
                    k == 0 ? simWork : 0.0, st.draws, st.owned, st.bytes / 1024.0, st.captureSec * 1000.0, replayMs, s_eyeW,
                    s_eyeH, C.msaa, hy, hpch, s_rigYaw * 180.0f / kPi, s_origin[0], s_origin[1], s_origin[2], s_player[0],
                    s_player[1], s_player[2], s_following ? 1 : 0, s_snapCount, s_culledThisFrame ? 1 : 0,
                    contentTheater ? 1 : 0, s_flags, blackDrawn, s_dim, s_inside, worldOk ? st.screenFade[3] : 0.0f, st.live,
                    f.shouldRender, s_visible ? 1 : 0, poseToSubmit, s_cuts, s_boomLen, s_layers ? 1 : 0, s_qvrFade,
                    s_vignette, s_cf.turnMode, s_listenerYaw, s_moveRefDeg, s_laserLine, pc_debug_menu_active(), s_eyesMs,
                    s_finishMs, f.head.p[1]);
        }
        s_last = f;
        s_haveLast = true;
    }
    if (s_csv && (s_simFrame % 60) == 0)
        fflush(s_csv);
    if (s_inCsv && (s_simFrame % 60) == 0)
        fflush(s_inCsv);
    gpu_vr_frame_reset();
    s_culledThisFrame = false;
    s_simFrame++;
    s_prevReplayMs = replayTotal;
}

} // namespace

extern "C" void pc_vr_frame_end(void)
{
    if (s_on <= 0)
        return;
    frame_loop(false);
}

extern "C" void pc_vr_movie_frame(void)
{
    if (s_on <= 0)
        return;
    frame_loop(true);
}

// ---------------------------------------------------------------- sound listener
extern "C" int pc_vr_listener(float* right, float* up, float* at, float* pos)
{
    if (s_on <= 0 || s_theater || !s_haveLast || !s_originValid)
        return 0;
    float m[16];
    // F23: questvr's listener (the head of the latest latch); the game's own pose when the backend has none.
    float lp[3], lf[3], lu[3], lr[3];
    if (vrx_listener(lp, lf, lu, lr))
    {
        float back[3] = { -lf[0], -lf[1], -lf[2] };
        basis_to_world(lr, lu, back, lp, m);
        s_listenerQvr++;
    }
    else
    {
        pose_to_world(s_last.head, m);
    }
    memcpy(right, m, 3 * sizeof(float));
    memcpy(up, m + 4, 3 * sizeof(float));
    memcpy(at, m + 8, 3 * sizeof(float));
    memcpy(pos, m + 12, 3 * sizeof(float));
    s_listenerYaw = yaw_of_dir(m[8], m[10]) / kDeg;
    return 1;
}

// ---------------------------------------------------------------- F1 menu: VR SETTINGS
namespace {
enum VrRow
{
    R_TURN, R_SMOOTH, R_VIGNETTE, R_VSTRENGTH, R_STANCE, R_HEIGHT, R_MOVE, R_CAMERA, R_HUDDIST, R_HUDSIZE, R_SCALE, R_HAPTICS,
    R_RECENTER, R_COUNT
};
// TURN choices: snap 45, snap 30, snap 90, smooth, off
int turn_choice()
{
    if (s_cf.turnMode == 0) return 4;
    if (s_cf.turnMode == 2) return 3;
    return s_cf.snapDeg < 37 ? 1 : s_cf.snapDeg > 67 ? 2 : 0;
}
float stepf(float v, float d, float lo, float hi) { return clampf(roundf((v + d) * 1000.0f) / 1000.0f, lo, hi); }
} // namespace

extern "C" int pc_vr_menu_rows(void) { return s_on > 0 ? R_COUNT : 0; }

extern "C" void pc_vr_menu_row(int i, char* b, int n)
{
    static const char* turns[] = { "SNAP 45", "SNAP 30", "SNAP 90", "SMOOTH", "OFF" };
    switch (i)
    {
    case R_TURN: snprintf(b, n, "TURN: %s", turns[turn_choice()]); break;
    case R_SMOOTH: snprintf(b, n, "ORBIT SPEED: %.0f DEG/S", s_cf.smoothDegPerSec); break;
    case R_VIGNETTE: snprintf(b, n, "VIGNETTE: %s", s_cf.vignette ? "ON" : "OFF"); break;
    case R_VSTRENGTH: snprintf(b, n, "VIGNETTE STRENGTH: %.0f%%", s_cf.vignetteStrength * 100.0f); break;
    case R_STANCE: snprintf(b, n, "PLAY: %s", s_cf.standing ? "STANDING" : "SEATED"); break;
    case R_HEIGHT: snprintf(b, n, "HEIGHT OFFSET: %+.2f M", s_cf.heightOffsetM); break;
    case R_MOVE:
        snprintf(b, n, "MOVE RELATIVE TO: %s", !s_cf.moveHand ? "HEAD" : s_cf.hand ? "RIGHT HAND" : "LEFT HAND");
        break;
    case R_CAMERA: snprintf(b, n, "CAMERA: %s", C.diorama ? "DIORAMA" : "FOLLOW"); break;
    case R_HUDDIST: snprintf(b, n, "HUD DISTANCE: %.2f M", C.hudDist); break;
    case R_HUDSIZE: snprintf(b, n, "HUD SIZE: %.0f DEG", C.hudDeg); break;
    case R_SCALE: snprintf(b, n, "WORLD SCALE: %.2f (DOOR %.1f M)", C.worldScale, 3.45f / C.worldScale); break;
    case R_HAPTICS: snprintf(b, n, "HAPTICS: %.0f%%", s_cf.haptics * 100.0f); break;
    case R_RECENTER: snprintf(b, n, "RECENTER VIEW"); break;
    default: snprintf(b, n, "-"); break;
    }
}

extern "C" void pc_vr_menu_change(int i, int dir)
{
    int d = dir == 0 ? 1 : dir; // OK steps forward (cycles)
    switch (i)
    {
    case R_TURN:
    {
        int c = (turn_choice() + d + 5) % 5;
        static const float snaps[] = { 45, 30, 90 };
        s_cf.turnMode = c < 3 ? 1 : c == 3 ? 2 : 0;
        if (c < 3) s_cf.snapDeg = snaps[c];
        break;
    }
    case R_SMOOTH:
        s_cf.smoothDegPerSec = s_cf.smoothDegPerSec + d * 30.0f > 180.5f ? 60.0f : s_cf.smoothDegPerSec + d * 30.0f < 59.5f ? 180.0f
                                                                                    : s_cf.smoothDegPerSec + d * 30.0f;
        break;
    case R_VIGNETTE: s_cf.vignette = !s_cf.vignette; break;
    case R_VSTRENGTH: s_cf.vignetteStrength = stepf(s_cf.vignetteStrength, d * 0.1f, 0.2f, 1.0f); break;
    case R_STANCE: s_cf.standing = !s_cf.standing; break;
    case R_HEIGHT: s_cf.heightOffsetM = stepf(s_cf.heightOffsetM, d * 0.05f, -0.5f, 0.5f); break;
    case R_MOVE:
    {
        int c = !s_cf.moveHand ? 0 : s_cf.hand ? 2 : 1;
        c = (c + d + 3) % 3;
        s_cf.moveHand = c != 0;
        s_cf.hand = c == 2;
        break;
    }
    case R_CAMERA:
        C.diorama = !C.diorama;
        s_anchor.valid = false;
        cut(C.diorama ? "camera: diorama" : "camera: follow");
        break;
    case R_HUDDIST: C.hudDist = stepf(C.hudDist, d * 0.25f, 1.5f, 3.0f); break;
    case R_HUDSIZE: C.hudDeg = stepf(C.hudDeg, d * 5.0f, 25.0f, 50.0f); break;
    case R_SCALE: C.worldScale = stepf(C.worldScale, d * 0.05f, 0.8f, 2.0f); break;
    case R_HAPTICS:
        s_cf.haptics = stepf(s_cf.haptics, d * 0.25f, 0.0f, 1.0f);
        if (dir == 0 && s_cf.haptics <= 0.0f && d > 0) s_cf.haptics = 0.0f;
        vrx_rumble(0.6f * s_cf.haptics, 0.15f); // a sample buzz
        break;
    case R_RECENTER:
        vrx_recenter();
        s_hudYawValid = false;
        pc_log("[vr] menu: recentered");
        return;
    default: return;
    }
    apply_comfort();
    char row[96];
    pc_vr_menu_row(i, row, sizeof(row));
    pc_log("[vr] menu: %s", row);
    s_iniDirty = true;
    s_iniSaveAt = pc_ticks_ms() + 1000; // saved a second after the last change
}

extern "C" const char* pc_vr_controls_text(void)
{
    static std::string t;
    static char buf[2048];
    t.clear();
    if (vrx_bindings_text(buf, sizeof(buf)) > 0)
        t = buf;
    else
        t = "A          A\nB          B\nX          X\nY          Y\nL STICK    MAIN STICK\nR STICK    C-STICK (TURN)\n"
            "L TRIGGER  L\nR TRIGGER  R\nR GRIP     Z\nMENU       START\n";
    t += "\nHOLD MENU      THIS MENU\nL GRIP TAP     START, PAUSE\nL GRIP HOLD    THIS MENU\nHOLD R CLICK   RECENTER\nBOTH CLICKS    NOCLIP\nR STICK Y      ZOOM\nR STICK X      ORBIT (";
    static const char* turns[] = { "SNAP 45", "SNAP 30", "SNAP 90", "SMOOTH", "OFF" };
    t += turns[turn_choice()];
    t += ")\nR TRIGGER      SELECT (LASER)\n\nGAMEPAD  AS IN FLAT; BACK THIS MENU\nR STICK ORBIT/ZOOM, L3+R3 NOCLIP\n";
    return t.c_str();
}
