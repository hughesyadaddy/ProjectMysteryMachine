// Touch -> GameCube pad for the VR backends (vr_xr_mock.cpp, vr_xr_qvr.cpp).
// With questvr in the build this is questvr's mapper (short press / hold,
// recenter hold, remap by name) and qvr_pad_to_gc; the same code path for the
// mock and the real runtime. Remaps come from [vr] bind_<source> = <target>
// (questvr names, e.g. bind_r_grip = rb).
#ifndef PC_VR_XR_MAP_H
#define PC_VR_XR_MAP_H

#include "vr_xr.h"

struct VrxTouch
{
    int active;
    int a, b, x, y, menu, lthumb, rthumb;
    float lt, rt, lgrip, rgrip;
    float lx, ly, rx, ry; // -1..1, +y up
};

void vrx_touch_set(VrxTouch* t, const char* name, float v);
void vrx_map_init(void);
// Raw Touch to the GameCube pad and mapper events.
void vrx_map_update(const VrxTouch* t, float nowSeconds, VrxInput* out);
#ifdef PC_HAVE_QUESTVR
struct qvr_mapper;
struct qvr_pad_state;
void vrx_map_configure(qvr_mapper* m); // [vr] bind_* remaps, hold times
void vrx_map_pad_to_input(const qvr_pad_state* pad, unsigned int qvrEvents, VrxInput* out);
#endif

#endif
