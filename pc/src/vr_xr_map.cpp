// See vr_xr_map.h.
#include "vr_xr_map.h"
#include "pc_platform.h"

#include <stdio.h>
#include <string.h>
#ifdef PC_HAVE_QUESTVR
#include <questvr/questvr.h>
#endif

void vrx_touch_set(VrxTouch* t, const char* n, float v)
{
    int b = v > 0.5f;
    if (!strcmp(n, "a")) t->a = b;
    else if (!strcmp(n, "b")) t->b = b;
    else if (!strcmp(n, "x")) t->x = b;
    else if (!strcmp(n, "y")) t->y = b;
    else if (!strcmp(n, "menu")) t->menu = b;
    else if (!strcmp(n, "lthumb")) t->lthumb = b;
    else if (!strcmp(n, "rthumb")) t->rthumb = b;
    else if (!strcmp(n, "lt")) t->lt = v;
    else if (!strcmp(n, "rt")) t->rt = v;
    else if (!strcmp(n, "lgrip")) t->lgrip = v;
    else if (!strcmp(n, "rgrip")) t->rgrip = v;
    else if (!strcmp(n, "lx")) t->lx = v;
    else if (!strcmp(n, "ly")) t->ly = v;
    else if (!strcmp(n, "rx")) t->rx = v;
    else if (!strcmp(n, "ry")) t->ry = v;
}

#ifdef PC_HAVE_QUESTVR
static qvr_mapper* s_mapper;

void vrx_map_configure(qvr_mapper* m)
{
    static const char* kSources[] = { "l_stick", "r_stick", "l_trigger", "r_trigger", "l_grip", "r_grip", "x",
                                      "y",       "a",       "b",         "l_thumb",   "r_thumb", "menu" };
    for (const char* s : kSources)
    {
        char key[64];
        snprintf(key, sizeof(key), "vr.bind_%s", s);
        const char* target = pc_setting_str(key, "");
        if (target && *target)
        {
            qvr_result r = qvr_mapper_set_binding_by_name(m, s, target);
            pc_log("[vrx] remap %s -> %s: %s", s, target, r == QVR_OK ? "ok" : qvr_result_string(r));
        }
    }
}

void vrx_map_init(void)
{
    if (s_mapper)
        return;
    qvr_mapper_config cfg;
    qvr_mapper_config_init(&cfg);
    cfg.menu_hold_seconds = pc_setting_float("vr.menu_hold", cfg.menu_hold_seconds);
    cfg.recenter_hold_seconds = pc_setting_float("vr.recenter_hold", cfg.recenter_hold_seconds);
    s_mapper = qvr_mapper_create(&cfg);
    if (s_mapper)
        vrx_map_configure(s_mapper);
}

void vrx_map_pad_to_input(const qvr_pad_state* pad, unsigned int ev, VrxInput* out)
{
    qvr_gc_pad gc;
    memset(&gc, 0, sizeof(gc));
    qvr_pad_to_gc(pad, &gc);
    out->buttons = gc.buttons; // libogc values = PAD_BUTTON_*
    out->sx = gc.stick_x, out->sy = gc.stick_y;
    out->cx = gc.substick_x, out->cy = gc.substick_y;
    out->tl = gc.trigger_l, out->tr = gc.trigger_r;
    out->events |= (ev & QVR_MAPPER_EVT_MODMENU) ? VRX_EVT_MODMENU : 0;
    out->events |= (ev & QVR_MAPPER_EVT_RECENTER) ? VRX_EVT_RECENTER : 0;
}

void vrx_map_update(const VrxTouch* t, float now, VrxInput* out)
{
    out->active = t->active;
    if (!s_mapper)
        return;
    qvr_touch_state ts;
    memset(&ts, 0, sizeof(ts));
    ts.struct_size = sizeof(ts);
    ts.buttons = (t->a ? QVR_TOUCH_A : 0) | (t->b ? QVR_TOUCH_B : 0) | (t->x ? QVR_TOUCH_X : 0) |
                 (t->y ? QVR_TOUCH_Y : 0) | (t->menu ? QVR_TOUCH_MENU : 0) | (t->lthumb ? QVR_TOUCH_LTHUMB : 0) |
                 (t->rthumb ? QVR_TOUCH_RTHUMB : 0);
    ts.trigger[0] = t->lt, ts.trigger[1] = t->rt;
    ts.grip[0] = t->lgrip, ts.grip[1] = t->rgrip;
    ts.stick[0][0] = t->lx, ts.stick[0][1] = t->ly;
    ts.stick[1][0] = t->rx, ts.stick[1][1] = t->ry;
    ts.active = t->active;
    qvr_pad_state pad;
    unsigned int ev = 0;
    memset(&pad, 0, sizeof(pad));
    qvr_mapper_update(s_mapper, &ts, now, &pad, &ev);
    vrx_map_pad_to_input(&pad, ev, out);
}
#else
// Without questvr: the same default layout, no holds or remaps.
void vrx_map_init(void) {}
void vrx_map_update(const VrxTouch* t, float now, VrxInput* out)
{
    (void)now;
    out->active = t->active;
    out->buttons = (t->a ? 0x100 : 0) | (t->b ? 0x200 : 0) | (t->x ? 0x400 : 0) | (t->y ? 0x800 : 0) |
                   (t->menu ? 0x1000 : 0) | (t->rgrip > 0.5f ? 0x10 : 0) | (t->lt > 0.9f ? 0x40 : 0) |
                   (t->rt > 0.9f ? 0x20 : 0);
    out->sx = (int)(t->lx * 127), out->sy = (int)(t->ly * 127);
    out->cx = (int)(t->rx * 127), out->cy = (int)(t->ry * 127);
    out->tl = (int)(t->lt * 255), out->tr = (int)(t->rt * 255);
}
#endif
