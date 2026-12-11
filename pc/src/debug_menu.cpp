// Debug menu and position readout (keyboard F1/F3/F4/F5, controller Back).
//
// F1 (or the controller's Back/Select button) opens a menu: warp to any level,
// all upgrades, unlock warp gates, refill, snacks, infinite health, unlock
// extras, coordinate readout. Up/Down choose, Left/Right pick a level's scene,
// Enter/Space (A) selects, Esc/Backspace (B) goes back. Game input is ignored
// while the menu is open.
// F3 toggles the scene/position readout, F4 saves the position to coords.txt
// next to the exe (and the clipboard), F6 teleports back to it. F5 (or both
// controller sticks clicked in) toggles noclip, F7 the free orbit camera.
#include "pc_platform.h"
#include "pc_vr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

extern "C" {
// Game side (src/Game/zPCDebug.cpp, zScene.cpp).
int pc_dbg_warp(unsigned int sceneID);
void pc_dbg_all_upgrades();
void pc_dbg_all_warps();
void pc_dbg_unlock_extras();
void pc_dbg_refill();
void pc_dbg_add_snacks(unsigned int n);
int pc_dbg_toggle_infinite_health();
int pc_dbg_toggle_noclip();
int pc_dbg_toggle_orbitcam();
void pc_dbg_frame();
void pc_dbg_event(const char* name, unsigned int event);
const char* pc_dbg_force_boss_damage();
void pc_dbg_ent_info(const char* name);
void pc_dbg_hurt();
int pc_debug_area(int i, const char** name, const unsigned int** scenes);
unsigned int pc_debug_scene_id();
void pc_debug_player_pos(float* out);
void pc_debug_teleport(float x, float y, float z);
void pc_render_set_overlay(const char* text);
}

namespace {

enum Page { MAIN, LEVELS, VRSET, CONTROLS };
enum Item { WARP, UPGRADES, GATES, REFILL, SNACKS, INFHEALTH, NOCLIP, ORBITCAM, BOSSDMG, EXTRAS, COORDS, CLOSE, ITEM_COUNT };

bool s_open;
Page s_page = MAIN;
int s_cursor;          // main menu row
int s_levelCursor = 1; // area row (area 0 is empty)
int s_sceneSel[32];    // chosen scene per area
bool s_infHealth;
bool s_noclip;
bool s_orbitCam;
bool s_showCoords; // PC_COORDS=1 starts with the readout on (read on the first frame:
                   // the 3DS sets its environment in main)
std::string s_status;
unsigned int s_statusUntil;

float s_savedPos[3];
bool s_hasSaved;

// VR (pc_vr_on): the main page gets VR SETTINGS before CLOSE; flat it is unchanged.
int s_vrCursor;
int s_lineRow[64]; // overlay line -> row on the current page (-1: none), for the VR laser
bool vr_menu() { return pc_vr_on() > 0; }
int main_count() { return ITEM_COUNT + (vr_menu() ? 1 : 0); }
const int VRSETTINGS = 100;
int main_item(int row)
{
    if (vr_menu() && row == ITEM_COUNT - 1) return VRSETTINGS;
    if (vr_menu() && row == ITEM_COUNT) return CLOSE;
    return row;
}
// In VR the F1 menu is also where comfort lives, so opening it is not a cheat:
// using a cheat item is (pc/docs/achievements.md).
void vr_cheat_used()
{
    if (vr_menu()) pc_achievements_casual("debug");
}

void scene_text(unsigned int id, char* out)
{
    for (int i = 0; i < 4; i++)
    {
        char c = (char)(id >> (24 - i * 8));
        out[i] = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ? c : '-';
    }
    out[4] = 0;
}

void status(const char* msg)
{
    s_status = msg;
    s_statusUntil = pc_ticks_ms() + 2500;
    pc_log("[debug] %s", msg);
}

int area_count()
{
    const char* n;
    const unsigned int* s;
    int i = 0;
    while (pc_debug_area(i, &n, &s))
    {
        i++;
    }
    return i;
}

int area_scene_count(int area)
{
    const char* n;
    const unsigned int* s;
    if (!pc_debug_area(area, &n, &s))
    {
        return 0;
    }
    int c = 0;
    while (c < 4 && s[c])
    {
        c++;
    }
    return c;
}

void save_coords()
{
    char scene[5], line[128];
    float p[3];
    scene_text(pc_debug_scene_id(), scene);
    pc_debug_player_pos(p);
    memcpy(s_savedPos, p, sizeof(p));
    s_hasSaved = true;
    snprintf(line, sizeof(line), "%s %.2f,%.2f,%.2f", scene, p[0], p[1], p[2]);
    std::string path = std::string(pc_base_path()) + "coords.txt";
    if (FILE* f = fopen(path.c_str(), "a"))
    {
        fprintf(f, "%s\n", line);
        fclose(f);
    }
    pc_set_clipboard(line);
    pc_log("[coords] %s (saved to coords.txt)", line);
    status("POSITION SAVED TO COORDS.TXT");
}

void activate()
{
    int item = main_item(s_cursor);
    if (item == VRSETTINGS)
    {
        s_page = VRSET;
        s_vrCursor = 0;
        return;
    }
    if (item != COORDS && item != CLOSE && item != WARP && item != ORBITCAM)
        vr_cheat_used();
    switch (item)
    {
    case WARP:
        s_page = LEVELS;
        break;
    case UPGRADES:
        pc_dbg_all_upgrades();
        status("ALL UPGRADES GIVEN");
        break;
    case GATES:
        pc_dbg_all_warps();
        status("ALL WARP GATES UNLOCKED");
        break;
    case REFILL:
        pc_dbg_refill();
        status("HEALTH, CHANCES AND AMMO REFILLED");
        break;
    case SNACKS:
        pc_dbg_add_snacks(100);
        status("100 SCOOBY SNACKS ADDED");
        break;
    case INFHEALTH:
        s_infHealth = pc_dbg_toggle_infinite_health() != 0;
        status(s_infHealth ? "INFINITE HEALTH ON" : "INFINITE HEALTH OFF");
        break;
    case NOCLIP:
        pc_debug_noclip_toggle();
        break;
    case ORBITCAM:
        pc_debug_orbitcam_toggle();
        break;
    case BOSSDMG:
        status(pc_dbg_force_boss_damage());
        break;
    case EXTRAS:
        pc_dbg_unlock_extras();
        status("MOVIES AND CREDITS UNLOCKED");
        break;
    case COORDS:
        s_showCoords = !s_showCoords;
        break;
    case CLOSE:
        s_open = false;
        break;
    }
}

void warp_selected()
{
    const char* name;
    const unsigned int* scenes;
    if (!pc_debug_area(s_levelCursor, &name, &scenes))
    {
        return;
    }
    unsigned int id = scenes[s_sceneSel[s_levelCursor]];
    char sc[5];
    scene_text(id, sc);
    if (id && pc_dbg_warp(id))
    {
        vr_cheat_used();
        std::string msg = std::string("WARPING TO ") + sc;
        status(msg.c_str());
        s_open = false;
        s_page = MAIN;
    }
    else
    {
        status("CAN ONLY WARP DURING GAMEPLAY");
    }
}

enum Key { K_UP, K_DOWN, K_LEFT, K_RIGHT, K_OK, K_BACK };

void navigate(Key k)
{
    if (s_page == VRSET)
    {
        // Settings rows, then CONTROLS, then BACK.
        int n = pc_vr_menu_rows() + 2;
        if (k == K_UP) s_vrCursor = (s_vrCursor + n - 1) % n;
        if (k == K_DOWN) s_vrCursor = (s_vrCursor + 1) % n;
        bool setting = s_vrCursor < n - 2;
        if (setting && (k == K_LEFT || k == K_RIGHT)) pc_vr_menu_change(s_vrCursor, k == K_LEFT ? -1 : 1);
        if (k == K_OK)
        {
            if (setting) pc_vr_menu_change(s_vrCursor, 0);
            else if (s_vrCursor == n - 2) s_page = CONTROLS;
            else s_page = MAIN;
        }
        if (k == K_BACK) s_page = MAIN;
        return;
    }
    if (s_page == CONTROLS)
    {
        if (k == K_OK || k == K_BACK) s_page = VRSET;
        return;
    }
    if (s_page == MAIN)
    {
        int count = main_count();
        if (k == K_UP) s_cursor = (s_cursor + count - 1) % count;
        if (k == K_DOWN) s_cursor = (s_cursor + 1) % count;
        if (k == K_OK) activate();
        if (k == K_BACK) s_open = false;
        return;
    }
    int n = area_count();
    if (k == K_UP) s_levelCursor = s_levelCursor > 1 ? s_levelCursor - 1 : n - 1;
    if (k == K_DOWN) s_levelCursor = s_levelCursor < n - 1 ? s_levelCursor + 1 : 1;
    int sc = area_scene_count(s_levelCursor);
    if (sc > 0 && k == K_LEFT) s_sceneSel[s_levelCursor] = (s_sceneSel[s_levelCursor] + sc - 1) % sc;
    if (sc > 0 && k == K_RIGHT) s_sceneSel[s_levelCursor] = (s_sceneSel[s_levelCursor] + 1) % sc;
    if (k == K_OK) warp_selected();
    if (k == K_BACK) s_page = MAIN;
}

void build_overlay()
{
    std::string t;
    char buf[160];
    for (int i = 0; i < 64; i++) s_lineRow[i] = -1;
    if (s_open && s_page == VRSET)
    {
        t = std::string("VR SETTINGS  (LEFT/RIGHT CHANGES)\n\n");
        int n = pc_vr_menu_rows();
        for (int i = 0; i < n + 2; i++)
        {
            char row[96];
            if (i < n) pc_vr_menu_row(i, row, sizeof(row));
            else snprintf(row, sizeof(row), "%s", i == n ? "CONTROLS" : "BACK");
            snprintf(buf, sizeof(buf), "%s %s\n", i == s_vrCursor ? ">" : " ", row);
            t += buf;
            if (i + 2 < 64) s_lineRow[i + 2] = i;
        }
    }
    else if (s_open && s_page == CONTROLS)
    {
        t = std::string("CONTROLS  (TOUCH -> GAMECUBE PAD)\n\n");
        t += pc_vr_controls_text();
        t += "\n> BACK\n";
        int lines = 0;
        for (char c : t) lines += c == '\n';
        if (lines - 1 < 64) s_lineRow[lines - 1] = 0;
    }
    else if (s_open && s_page == MAIN)
    {
        t = std::string("DEBUG MENU  (") + pc_debug_key_hint(PC_HINT_MENU) + " CLOSE)\n\n";
        const char* labels[ITEM_COUNT] = {
            "WARP TO LEVEL",          "ALL UPGRADES",           "UNLOCK ALL WARP GATES",
            "REFILL HEALTH AND AMMO", "ADD 100 SCOOBY SNACKS",  s_infHealth ? "INFINITE HEALTH: ON" : "INFINITE HEALTH: OFF",
            s_noclip ? "NOCLIP: ON" : "NOCLIP: OFF",
            s_orbitCam ? "FREE CAMERA: ON" : "FREE CAMERA: OFF",
            "FORCE BOSS DAMAGE",
            "UNLOCK MOVIES, CREDITS", s_showCoords ? "COORDINATES: ON" : "COORDINATES: OFF", "CLOSE",
        };
        for (int i = 0; i < main_count(); i++)
        {
            int item = main_item(i);
            snprintf(buf, sizeof(buf), "%s %s\n", i == s_cursor ? ">" : " ", item == VRSETTINGS ? "VR SETTINGS" : labels[item]);
            t += buf;
            if (i + 2 < 64) s_lineRow[i + 2] = i;
        }
    }
    else if (s_open && s_page == LEVELS)
    {
        t = "WARP TO LEVEL  (LEFT/RIGHT: SCENE)\n\n";
        int n = area_count();
        const int rows = 14;
        int first = s_levelCursor - rows / 2;
        if (first < 1) first = 1;
        if (first > n - rows) first = n - rows > 1 ? n - rows : 1;
        for (int i = first; i < n && i < first + rows; i++)
        {
            const char* name;
            const unsigned int* scenes;
            pc_debug_area(i, &name, &scenes);
            char sc[5];
            scene_text(scenes[s_sceneSel[i]], sc);
            snprintf(buf, sizeof(buf), "%s %-32.32s %s\n", i == s_levelCursor ? ">" : " ", name, sc);
            t += buf;
            if (i - first + 2 < 64) s_lineRow[i - first + 2] = i;
        }
    }
    if (s_showCoords)
    {
        char scene[5];
        float p[3];
        scene_text(pc_debug_scene_id(), scene);
        pc_debug_player_pos(p);
        snprintf(buf, sizeof(buf), "%sSCENE %s  X %.2f  Y %.2f  Z %.2f\n%s SAVE  %s RETURN\n", t.empty() ? "" : "\n",
                 scene, p[0], p[1], p[2], pc_debug_key_hint(PC_HINT_SAVE), pc_debug_key_hint(PC_HINT_RETURN));
        t += buf;
    }
    if (!s_status.empty() && pc_ticks_ms() < s_statusUntil)
    {
        t += (t.empty() ? "" : "\n") + s_status;
    }
    while (!t.empty() && t.back() == '\n')
    {
        t.pop_back();
    }
    pc_render_set_overlay(t.c_str());
}

} // namespace

extern "C" int pc_debug_menu_active() { return s_open; }

// Platform input (pc/src/debug_menu_sdl.cpp on PC, n3ds/src/main.cpp on 3DS).
extern "C" void pc_debug_menu_toggle()
{
    s_open = !s_open;
    s_page = MAIN;
    if (getenv("PC_VPAD")) // menu test log (virtual-pad runs only)
        pc_log("[debug] menu %s", s_open ? "open" : "closed");
    if (s_open && !vr_menu())
    {
        // Opening the menu is using a cheat: unlocks from here on stay off the
        // leaderboards (pc/docs/achievements.md).
        pc_achievements_casual("debug");
    }
}

// Noclip (F5 or both sticks clicked in, or the menu): fly through walls.
extern "C" void pc_debug_noclip_toggle()
{
    s_noclip = pc_dbg_toggle_noclip() != 0;
    if (s_noclip)
    {
        pc_achievements_casual("noclip");
    }
    status(s_noclip ? "NOCLIP ON  (MOUSE/R-STICK LOOK, RT/SPACE UP, LT/CTRL DOWN, SHIFT/L3 FAST)" : "NOCLIP OFF");
}

// Free orbit camera in normal play (F7 or the menu); noclip always uses it.
extern "C" void pc_debug_orbitcam_toggle()
{
    s_orbitCam = pc_dbg_toggle_orbitcam() != 0;
    status(s_orbitCam ? "FREE CAMERA ON  (MOUSE / RIGHT STICK)" : "FREE CAMERA OFF");
}

extern "C" void pc_debug_coords_toggle()
{
    s_showCoords = !s_showCoords;
}

extern "C" void pc_debug_coords_save()
{
    save_coords();
}

extern "C" void pc_debug_coords_return()
{
    if (s_hasSaved)
    {
        pc_debug_teleport(s_savedPos[0], s_savedPos[1], s_savedPos[2]);
        status("RETURNED TO SAVED POSITION");
    }
}

// The VR laser points at an overlay line: that row gets the cursor; a click
// selects it (OK). Returns 1 on a row.
extern "C" int pc_debug_menu_point(int line, int click)
{
    if (!s_open || line < 0 || line >= 64 || s_lineRow[line] < 0)
        return 0;
    int row = s_lineRow[line];
    if (s_page == MAIN) s_cursor = row;
    else if (s_page == LEVELS) s_levelCursor = row;
    else if (s_page == VRSET) s_vrCursor = row;
    if (click)
    {
        navigate(K_OK);
        build_overlay();
    }
    else
        build_overlay();
    return 1;
}

// A menu key; returns nonzero if the open menu took it.
extern "C" int pc_debug_menu_key(int key)
{
    if (!s_open)
    {
        return 0;
    }
    navigate((Key)key);
    if (getenv("PC_VPAD"))
        pc_log("[debug] menu key %d: page %d cursor %d/%d/%d%s", key, (int)s_page, s_cursor, s_levelCursor, s_vrCursor,
               s_open ? "" : " (closed)");
    return 1;
}

// Once per presented frame.
extern "C" void pc_debug_menu_frame()
{
    static bool started;
    if (!started)
    {
        started = true;
        s_showCoords = getenv("PC_COORDS") != NULL;
    }
    // Testing: PC_MENU=main|levels opens the menu; PC_WARP=<sec>:<scene> warps.
    static const char* menu = getenv("PC_MENU");
    if (menu)
    {
        s_open = true;
        s_page = strcmp(menu, "levels") ? MAIN : LEVELS;
        menu = NULL;
    }
    // Testing: PC_EVENT=<sec>:NAME:event[;NAME:event...] sends events to objects.
    static const char* ev = getenv("PC_EVENT");
    if (ev && pc_ticks_ms() >= (unsigned int)(atof(ev) * 1000))
    {
        std::string list = strchr(ev, ':') ? strchr(ev, ':') + 1 : "";
        ev = NULL;
        size_t start = 0;
        while (start < list.size())
        {
            size_t end = list.find(';', start);
            std::string item = list.substr(start, end == std::string::npos ? std::string::npos : end - start);
            size_t colon = item.rfind(':');
            if (colon != std::string::npos)
            {
                std::string name = item.substr(0, colon);
                unsigned int id = (unsigned int)atoi(item.c_str() + colon + 1);
                pc_log("[debug] event %u -> %s", id, name.c_str());
                pc_dbg_event(name.c_str(), id);
            }
            if (end == std::string::npos) break;
            start = end + 1;
        }
    }
    // Testing: PC_BOSSDMG=<sec>[,<sec>...] forces boss damage at those times.
    static const char* bossdmg = getenv("PC_BOSSDMG");
    if (bossdmg && pc_ticks_ms() >= (unsigned int)(atof(bossdmg) * 1000))
    {
        status(pc_dbg_force_boss_damage());
        bossdmg = strchr(bossdmg, ',');
        if (bossdmg) bossdmg++;
    }
    // Testing: PC_HURT=<sec>[,<sec>...] damages Scooby at those times.
    static const char* hurt = getenv("PC_HURT");
    if (hurt && pc_ticks_ms() >= (unsigned int)(atof(hurt) * 1000))
    {
        pc_dbg_hurt();
        hurt = strchr(hurt, ',');
        if (hurt) hurt++;
    }
    // Testing: PC_ENTINFO=<sec>:NAME[,<sec>:NAME] logs an entity's state.
    static const char* entinfo = getenv("PC_ENTINFO");
    if (entinfo && pc_ticks_ms() >= (unsigned int)(atof(entinfo) * 1000))
    {
        const char* c = strchr(entinfo, ':');
        const char* next = strchr(entinfo, ',');
        std::string name = c ? std::string(c + 1, next ? next : c + 1 + strlen(c + 1)) : "";
        pc_dbg_ent_info(name.c_str());
        entinfo = next ? next + 1 : NULL;
    }
    // Testing: PC_NOCLIP=<sec> turns noclip on at that time.
    static const char* noclip = getenv("PC_NOCLIP");
    if (noclip && pc_ticks_ms() >= (unsigned int)(atof(noclip) * 1000))
    {
        noclip = NULL;
        if (!s_noclip)
        {
            pc_debug_noclip_toggle();
        }
    }
    // Testing: PC_FREECAM=<sec> turns the free orbit camera on at that time.
    static const char* freecam = getenv("PC_FREECAM");
    if (freecam && pc_ticks_ms() >= (unsigned int)(atof(freecam) * 1000))
    {
        freecam = NULL;
        if (!s_orbitCam)
        {
            pc_debug_orbitcam_toggle();
        }
    }
    static const char* warp = getenv("PC_WARP");
    if (warp && pc_ticks_ms() >= (unsigned int)(atof(warp) * 1000))
    {
        const char* c = strchr(warp, ':');
        if (c && strlen(c + 1) == 4 &&
            pc_dbg_warp((unsigned int)c[1] << 24 | (unsigned int)c[2] << 16 | (unsigned int)c[3] << 8 | (unsigned char)c[4]))
        {
            warp = NULL;
        }
    }
    pc_dbg_frame();
    build_overlay();
}
