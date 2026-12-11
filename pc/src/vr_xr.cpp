// Picks the VR backend behind vr_xr.h ([vr] backend = questvr | mock).
#include "vr_xr.h"
#include "pc_platform.h"

#include <string.h>

static const VrxBackend* s_b;

int vrx_init(const VrxInitInfo* info)
{
    const char* name = info && info->backend && *info->backend ? info->backend : "questvr";
    const VrxBackend* want = NULL;
    if (!strcmp(name, "mock"))
        want = &g_vrxMock;
#ifdef PC_HAVE_QUESTVR
    else if (!strcmp(name, "questvr"))
        want = &g_vrxQuestvr;
#endif
    if (!want)
    {
        pc_log("[vrx] backend '%s' is not in this build", name);
        return 0;
    }
    if (!want->init(info))
        return 0;
    s_b = want;
    return 1;
}

void vrx_shutdown(void)
{
    if (s_b)
        s_b->shutdown();
    s_b = NULL;
}
const char* vrx_backend_name(void) { return s_b ? s_b->name : "none"; }
void vrx_eye_size(int* w, int* h)
{
    *w = *h = 0;
    if (s_b)
        s_b->eye_size(w, h);
}
int vrx_poll(VrxInput* in)
{
    memset(in, 0, sizeof(*in));
    in->visible = 1;
    return s_b ? s_b->poll(in) : 0;
}
int vrx_wait_begin_frame(VrxFrame* f) { return s_b ? s_b->wait_begin_frame(f) : 0; }
int vrx_locate_views(VrxFrame* f) { return s_b ? s_b->locate_views(f) : 0; }
int vrx_acquire_eye(int eye, VrxEyeImage* out)
{
    memset(out, 0, sizeof(*out));
    return s_b ? s_b->acquire_eye(eye, out) : 0;
}
void vrx_release_eye(int eye)
{
    if (s_b)
        s_b->release_eye(eye);
}
void vrx_end_frame(const VrxFrame* f, const VrxEndInfo* e)
{
    if (s_b)
        s_b->end_frame(f, e);
}
void vrx_rumble(float a, float s)
{
    if (s_b)
        s_b->rumble(a, s);
}
static int s_recenters;
void vrx_recenter(void)
{
    if (s_b)
        s_b->recenter();
    s_recenters++;
}
int vrx_recenter_count(void) { return s_recenters; }
int vrx_has_layers(void) { return s_b && s_b->extras ? 1 : 0; }

#define X(f) (s_b && s_b->extras && s_b->extras->f)
void vrx_layer_update(int w, unsigned int t, int tw, int th, const VrxQuad* q)
{
    if (X(layer_update)) s_b->extras->layer_update(w, t, tw, th, q);
}
int vrx_layer_pose(int w, VrxPose* p, float* sz) { return X(layer_pose) ? s_b->extras->layer_pose(w, p, sz) : 0; }
void vrx_laser(int v, int h, float l)
{
    if (X(laser)) s_b->extras->laser(v, h, l);
}
void vrx_fade_to(float a, float s)
{
    if (X(fade_to)) s_b->extras->fade_to(a, s);
}
void vrx_wall_penetration(float m)
{
    if (X(wall)) s_b->extras->wall(m);
}
float vrx_get_fade(void) { return X(get_fade) ? s_b->extras->get_fade() : 0.0f; }
void vrx_comfort_suppress(int mode)
{
    if (X(comfort_suppress))
        s_b->extras->comfort_suppress(mode == 1 ? 1u : mode == 2 ? 2u : 0u);
}
int vrx_comfort_set(const VrxComfort* c) { return X(comfort_set) ? s_b->extras->comfort_set(c) : 0; }
int vrx_comfort_state(VrxComfortState* st)
{
    memset(st, 0, sizeof(*st));
    return X(comfort_state) ? s_b->extras->comfort_state(st) : 0;
}
int vrx_hands(VrxHands* h)
{
    memset(h, 0, sizeof(*h));
    return X(hands) ? s_b->extras->hands(h) : 0;
}
int vrx_config_load(const char* p, VrxComfort* c) { return X(config_load) ? s_b->extras->config_load(p, c) : 0; }
int vrx_config_save(const char* p, const VrxComfort* c, const char* const* kv)
{
    return X(config_save) ? s_b->extras->config_save(p, c, kv) : 0;
}
void vrx_marker(const char* e)
{
    if (X(marker)) s_b->extras->marker(e);
}
int vrx_listener(float* pos, float* fwd, float* up, float* right)
{
    return X(listener) ? s_b->extras->listener(pos, fwd, up, right) : 0;
}
int vrx_bindings_text(char* b, int n)
{
    if (n > 0) b[0] = 0;
    return X(bindings_text) ? s_b->extras->bindings_text(b, n) : 0;
}
void vrx_artificial_motion(float a)
{
    if (X(artificial)) s_b->extras->artificial(a);
}
#undef X
