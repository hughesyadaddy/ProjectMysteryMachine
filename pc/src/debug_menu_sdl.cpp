// PC input for the debug menu (pc/src/debug_menu.cpp): F1 or the controller's
// Back button opens it; arrows/Enter/Esc or the D-pad/A/B drive it. F3 shows
// the coordinates, F4 saves them, F6 returns to the saved spot. The menu is
// opt-in: the launcher's Controls page writes debug.menu = 1 in scooby.ini.
// Noclip is always available: F5, or both controller sticks clicked in; F7
// toggles the free orbit camera.
#include "pc_platform.h"
#include "pc_vr.h"

#include <SDL.h>

static bool debug_input_enabled()
{
    static int enabled = -1;
    if (enabled < 0)
    {
        enabled = pc_setting_int("debug.menu", 0) != 0;
    }
    return enabled != 0;
}

extern "C" int pc_platform_3ds() { return 0; }
extern "C" void pc_texture_patch(const char* name, unsigned char* rgba, int w, int h) {}
extern "C" unsigned char* pc_texture_replace(const char* name, int* w, int* h, int* fullscreen) { return NULL; }
extern "C" int pc_touch_read(int* x, int* y) { return 0; }

extern "C" const char* pc_debug_key_hint(int which)
{
    return which == PC_HINT_MENU ? "F1" : which == PC_HINT_SAVE ? "F4" : "F6";
}

extern "C" void pc_set_clipboard(const char* text)
{
    SDL_SetClipboardText(text);
}

// Handles one SDL event; returns true if it was consumed.
bool pc_debug_menu_event(const SDL_Event& e)
{
    // Noclip toggle: F5, or L3+R3 (the second stick click while the first is held).
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F5)
    {
        pc_debug_noclip_toggle();
        return true;
    }
    if (e.type == SDL_KEYDOWN && !e.key.repeat && e.key.keysym.sym == SDLK_F7)
    {
        pc_debug_orbitcam_toggle();
        return true;
    }
    // In VR the gamepad's L3+R3 goes through vr.cpp's combo (150 ms window, once per press), like Touch.
    if (e.type == SDL_CONTROLLERBUTTONDOWN && !pc_vr_on() &&
        (e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK || e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSTICK))
    {
        SDL_GameController* pad = SDL_GameControllerFromInstanceID(e.cbutton.which);
        SDL_GameControllerButton other = e.cbutton.button == SDL_CONTROLLER_BUTTON_LEFTSTICK
                                             ? SDL_CONTROLLER_BUTTON_RIGHTSTICK
                                             : SDL_CONTROLLER_BUTTON_LEFTSTICK;
        if (pad && SDL_GameControllerGetButton(pad, other))
        {
            pc_debug_noclip_toggle();
            return true;
        }
    }
    if (!debug_input_enabled())
    {
        return false;
    }
    if (e.type == SDL_KEYDOWN)
    {
        SDL_Keycode k = e.key.keysym.sym;
        if (!e.key.repeat)
        {
            switch (k)
            {
            case SDLK_F1: pc_debug_menu_toggle(); return true;
            case SDLK_F3: pc_debug_coords_toggle(); return true;
            case SDLK_F4: pc_debug_coords_save(); return true;
            case SDLK_F6: pc_debug_coords_return(); return true;
            default: break;
            }
        }
        switch (k)
        {
        case SDLK_UP: return pc_debug_menu_key(PC_MENU_UP);
        case SDLK_DOWN: return pc_debug_menu_key(PC_MENU_DOWN);
        case SDLK_LEFT: return pc_debug_menu_key(PC_MENU_LEFT);
        case SDLK_RIGHT: return pc_debug_menu_key(PC_MENU_RIGHT);
        case SDLK_RETURN: case SDLK_SPACE: return pc_debug_menu_key(PC_MENU_OK);
        case SDLK_ESCAPE: case SDLK_BACKSPACE: return pc_debug_menu_key(PC_MENU_BACK);
        default: return pc_debug_menu_active();
        }
    }
    // M8: the gamepad's left stick also moves through the F1 menu (one step per push, like the D-pad).
    if (e.type == SDL_CONTROLLERAXISMOTION && pc_debug_menu_active() &&
        (e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX || e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTY))
    {
        static int held[2];
        const int i = e.caxis.axis == SDL_CONTROLLER_AXIS_LEFTX ? 0 : 1;
        const int v = e.caxis.value;
        const int dir = v > 20000 ? 1 : v < -20000 ? -1 : 0;
        if (v > -10000 && v < 10000)
            held[i] = 0;
        else if (dir && held[i] != dir)
        {
            held[i] = dir;
            return pc_debug_menu_key(i == 0 ? (dir > 0 ? PC_MENU_RIGHT : PC_MENU_LEFT)
                                            : (dir > 0 ? PC_MENU_DOWN : PC_MENU_UP)); // SDL: +Y is down
        }
        return true;
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN)
    {
        switch (e.cbutton.button)
        {
        case SDL_CONTROLLER_BUTTON_BACK: pc_debug_menu_toggle(); return true;
        case SDL_CONTROLLER_BUTTON_DPAD_UP: return pc_debug_menu_key(PC_MENU_UP);
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return pc_debug_menu_key(PC_MENU_DOWN);
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return pc_debug_menu_key(PC_MENU_LEFT);
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return pc_debug_menu_key(PC_MENU_RIGHT);
        case SDL_CONTROLLER_BUTTON_A: return pc_debug_menu_key(PC_MENU_OK);
        case SDL_CONTROLLER_BUTTON_B: return pc_debug_menu_key(PC_MENU_BACK);
        default: return pc_debug_menu_active();
        }
    }
    return false;
}
