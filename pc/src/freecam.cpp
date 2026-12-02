// Free orbit camera and CoD-style noclip input (src/Game/zPCDebug.cpp does the
// camera maths and the flying). Read straight from SDL, not through the
// GameCube pad, so it gets the mouse, both sticks at full range and L3.
//
//   look:   mouse / right stick (and IJKL, the keyboard C-stick)
//   move:   WASD / left stick (forward and back follow where the camera looks,
//           including pitch: look up and push forward to climb)
//   up:     Space / Right Trigger (analog)     down: Ctrl or C / Left Trigger
//   A and B do nothing here (in Black Ops Theater they are Play and HUD,
//   not vertical). Fast: Shift / L3 held
//
// Testing: PC_FREECAMPAD="sec:fwd:strafe:up:yaw:pitch[:fast],..." scripts the
// input from that time on (each value -1..1; yaw/pitch in look-stick units;
// up is also how RT/LT are scripted: +1 full RT, -1 full LT, 0.5 half RT).
#include "pc_platform.h"

#include <SDL.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

SDL_GameController* s_pad;
bool s_captured;

SDL_GameController* pad()
{
    if (s_pad && SDL_GameControllerGetAttached(s_pad))
    {
        return s_pad;
    }
    if (s_pad)
    {
        SDL_GameControllerClose(s_pad);
        s_pad = NULL;
    }
    for (int i = 0; i < SDL_NumJoysticks(); i++)
    {
        if (SDL_IsGameController(i))
        {
            s_pad = SDL_GameControllerOpen(i);
            break;
        }
    }
    return s_pad;
}

float axis(SDL_GameController* c, SDL_GameControllerAxis a)
{
    float v = SDL_GameControllerGetAxis(c, a) / 32767.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    const float dead = 0.18f;
    if (fabsf(v) < dead) return 0.0f;
    return (v > 0 ? v - dead : v + dead) / (1.0f - dead);
}

// Triggers are 0..1. A small dead zone, remapped so a half pull is about half speed.
float trigger(SDL_GameController* c, SDL_GameControllerAxis a)
{
    float v = SDL_GameControllerGetAxis(c, a) / 32767.0f;
    if (v > 1.0f) v = 1.0f;
    if (v < 0.0f) v = 0.0f;
    const float dead = 0.05f;
    if (v < dead) return 0.0f;
    return (v - dead) / (1.0f - dead);
}

struct Step
{
    float t, fwd, strafe, up, yaw, pitch, fast;
};
Step s_script[64];
int s_scriptLen = -1;

const Step* scripted()
{
    if (s_scriptLen < 0)
    {
        s_scriptLen = 0;
        const char* env = getenv("PC_FREECAMPAD");
        while (env && *env && s_scriptLen < 64)
        {
            Step s = {};
            float* f[] = {&s.t, &s.fwd, &s.strafe, &s.up, &s.yaw, &s.pitch, &s.fast};
            for (int i = 0; i < 7 && *env && *env != ','; i++)
            {
                *f[i] = (float)strtod(env, (char**)&env);
                if (*env == ':') env++;
            }
            s_script[s_scriptLen++] = s;
            while (*env && *env != ',') env++;
            if (*env == ',') env++;
        }
    }
    const Step* cur = NULL;
    float now = pc_ticks_ms() / 1000.0f;
    for (int i = 0; i < s_scriptLen; i++)
    {
        if (now >= s_script[i].t) cur = &s_script[i];
    }
    return cur;
}

} // namespace

// look[0..1] = yaw and pitch change in radians this frame (+yaw turns left,
// +pitch looks down); move[0..3] = forward, strafe right, up (-1..1), fast (0/1).
extern "C" void pc_freecam_input(float dt, float* look, float* move)
{
    const float stickRate = 2.6f;    // rad/s at full tilt
    const float mouseRate = 0.0035f; // rad per pixel
    const Uint8* k = SDL_GetKeyboardState(NULL);
    int mx = 0, my = 0;
    SDL_GetRelativeMouseState(&mx, &my);
    if (!s_captured)
    {
        mx = my = 0;
    }
    float lx = 0, ly = 0, rx = 0, ry = 0, up = 0, fast = 0;
    lx += (k[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_A] ? 1.0f : 0.0f);
    ly += (k[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_S] ? 1.0f : 0.0f);
    rx += (k[SDL_SCANCODE_L] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_J] ? 1.0f : 0.0f);
    ry += (k[SDL_SCANCODE_K] ? 1.0f : 0.0f) - (k[SDL_SCANCODE_I] ? 1.0f : 0.0f);
    up += k[SDL_SCANCODE_SPACE] ? 1.0f : 0.0f;
    up -= (k[SDL_SCANCODE_LCTRL] || k[SDL_SCANCODE_RCTRL] || k[SDL_SCANCODE_C]) ? 1.0f : 0.0f;
    fast = (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT]) ? 1.0f : 0.0f;
    if (SDL_GameController* c = pad())
    {
        lx += axis(c, SDL_CONTROLLER_AXIS_LEFTX);
        ly -= axis(c, SDL_CONTROLLER_AXIS_LEFTY);
        rx += axis(c, SDL_CONTROLLER_AXIS_RIGHTX);
        ry += axis(c, SDL_CONTROLLER_AXIS_RIGHTY);
        // Black Ops Theater-style: RT up, LT down, analog. A/B are unused.
        up += trigger(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
        up -= trigger(c, SDL_CONTROLLER_AXIS_TRIGGERLEFT);
        if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSTICK)) fast = 1.0f;
    }
    if (const Step* s = scripted())
    {
        ly = s->fwd;
        lx = s->strafe;
        up = s->up;
        rx = -s->yaw;
        ry = s->pitch;
        fast = s->fast;
    }
    // Keep diagonal moves at full speed, not faster.
    float len = sqrtf(lx * lx + ly * ly);
    if (len > 1.0f)
    {
        lx /= len;
        ly /= len;
    }
    if (up > 1.0f) up = 1.0f;
    if (up < -1.0f) up = -1.0f;
    if (rx > 1.0f) rx = 1.0f;
    if (rx < -1.0f) rx = -1.0f;
    if (ry > 1.0f) ry = 1.0f;
    if (ry < -1.0f) ry = -1.0f;
    look[0] = -(rx * stickRate * dt + mx * mouseRate);
    look[1] = ry * stickRate * dt + my * mouseRate;
    move[0] = ly;
    move[1] = lx;
    move[2] = up;
    move[3] = fast;
}

// Mouse look: hide and capture the pointer while the free camera is on.
extern "C" void pc_freecam_mouse(int capture)
{
    bool want = capture != 0;
    if (want != s_captured)
    {
        s_captured = want;
        SDL_SetRelativeMouseMode(want ? SDL_TRUE : SDL_FALSE);
        int x, y;
        SDL_GetRelativeMouseState(&x, &y); // drop the jump from capturing
    }
}
