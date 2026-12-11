// Mock VR backend for hidden tests: no OpenXR, no runtime, no device. Display
// frames advance a virtual clock by the display period (120 Hz by default);
// the head follows a script (PC_VRMOCK) and the eyes sit IPD apart with a
// Quest 3-like asymmetric field of view.
//
//   PC_VRMOCK=sweep (default)   yaw +-40 deg over 6 s, pitch -10 +-8 deg, sway
//   PC_VRMOCK=still             head held still at the origin (camera tests)
//   PC_VRMOCK=yaw:<deg>         held still, turned by <deg> (left positive)
//   PC_VRMOCK_HZ=<hz>           display rate (default 120)
//   PC_VRMOCK_IPD=<m>           (default 0.064)
//   PC_VRMOCK_OFF=<s0>-<s1>[,..] headset off (session not visible) in that time
//   PC_VRTOUCH="sec:ctl=val,..." scripted Touch state, held until changed;
//       ctl: a b x y menu lthumb rthumb (0/1), lt rt lgrip rgrip lx ly rx ry
//       (-1..1). Mapped to the pad by questvr's own mapper (vr_xr_map.cpp),
//       so the mock and the real backend map Touch the same way.
#include "vr_xr.h"
#include "vr_xr_map.h"
#include "pc_platform.h"
#include <stdio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

namespace {

const float kDeg = 3.14159265f / 180.0f;
int s_mode;        // 0 sweep, 1 still, 2 fixed yaw
float s_fixedYaw;
double s_period = 1.0 / 120.0;
float s_ipd = 0.064f;
long long s_index;
bool s_open;
float s_yawOffset;         // recenter
float s_eyeW = 2064, s_eyeH = 2208;
bool s_lastVisible = true;

void quat_yaw_pitch_roll(float yaw, float pitch, float roll, float* q)
{
    // q = yaw (about +Y) * pitch (about +X) * roll (about -Z)
    float cy = cosf(yaw * 0.5f), sy = sinf(yaw * 0.5f);
    float cp = cosf(pitch * 0.5f), sp = sinf(pitch * 0.5f);
    float cr = cosf(roll * 0.5f), sr = sinf(roll * 0.5f);
    // yaw * pitch
    float a[4] = { cy * sp, sy * cp, -sy * sp, cy * cp };
    // * roll about Z
    q[0] = a[0] * cr + a[1] * sr;
    q[1] = a[1] * cr - a[0] * sr;
    q[2] = a[2] * cr + a[3] * sr;
    q[3] = a[3] * cr - a[2] * sr;
}

void rotate(const float* q, const float* v, float* o)
{
    // o = q v q*
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float tx = 2 * (y * v[2] - z * v[1]), ty = 2 * (z * v[0] - x * v[2]), tz = 2 * (x * v[1] - y * v[0]);
    o[0] = v[0] + w * tx + (y * tz - z * ty);
    o[1] = v[1] + w * ty + (z * tx - x * tz);
    o[2] = v[2] + w * tz + (x * ty - y * tx);
}

void head_at(double t, VrxPose* h)
{
    float yaw = 0, pitch = 0, sway = 0;
    if (s_mode == 0)
    {
        const double pi2 = 6.283185307179586;
        yaw = 40.0f * kDeg * (float)sin(pi2 * t / 6.0);
        pitch = (-10.0f + 8.0f * (float)sin(pi2 * t / 4.0)) * kDeg;
        sway = 0.03f * (float)sin(pi2 * t / 5.0);
    }
    else if (s_mode == 2)
    {
        yaw = s_fixedYaw;
    }
    quat_yaw_pitch_roll(yaw - s_yawOffset, pitch, 0.0f, h->q);
    h->p[0] = sway;
    h->p[1] = 0.0f;
    h->p[2] = 0.0f;
}

void fill(VrxFrame* f)
{
    head_at(f->predictedTime, &f->head);
    for (int e = 0; e < 2; e++)
    {
        VrxView& v = f->views[e];
        memcpy(v.pose.q, f->head.q, sizeof(v.pose.q));
        float off[3] = { (e == 0 ? -0.5f : 0.5f) * s_ipd, 0, 0 }, w[3];
        rotate(f->head.q, off, w);
        for (int i = 0; i < 3; i++)
            v.pose.p[i] = f->head.p[i] + w[i];
        // Quest 3-like: wider towards the outside of each eye.
        float inner = 43.0f * kDeg, outer = 52.0f * kDeg;
        v.fov.left = e == 0 ? -outer : -inner;
        v.fov.right = e == 0 ? inner : outer;
        v.fov.up = 48.0f * kDeg;
        v.fov.down = -52.0f * kDeg;
    }
    f->shouldRender = 1;
}

float s_lastYaw; // head yaw of the latest frame (for recenter)

bool headset_off(float now)
{
    static const char* off = getenv("PC_VRMOCK_OFF");
    for (const char* q = off; q && *q;)
    {
        float a = 0, b = 0;
        if (sscanf(q, "%f-%f", &a, &b) == 2 && now >= a && now < b)
            return true;
        q = strchr(q, ',');
        q = q ? q + 1 : NULL;
    }
    return false;
}

int mock_init(const VrxInitInfo* info)
{
    const char* m = getenv("PC_VRMOCK");
    s_mode = 0;
    if (m && !strcmp(m, "still"))
        s_mode = 1;
    else if (m && !strncmp(m, "yaw:", 4))
    {
        s_mode = 2;
        s_fixedYaw = (float)atof(m + 4) * kDeg;
    }
    const char* hz = getenv("PC_VRMOCK_HZ");
    s_period = 1.0 / (hz && atof(hz) > 10 ? atof(hz) : 120.0);
    const char* ipd = getenv("PC_VRMOCK_IPD");
    if (ipd && atof(ipd) > 0)
        s_ipd = (float)atof(ipd);
    float k = info && info->eyeScale > 0 ? info->eyeScale : 1.0f;
    // Quest 3 at SteamVR's 100% for 120 Hz is about 2064x2208 per eye.
    s_eyeW = (float)(((int)(2064 * k + 0.5f)) & ~1);
    s_eyeH = (float)(((int)(2208 * k + 0.5f)) & ~1);
    s_index = 0;
    s_open = true;
    vrx_map_init();
    pc_log("[vrx] mock backend: head %s, %.0f Hz, IPD %.1f mm, touch %s", s_mode == 0 ? "sweep" : s_mode == 1 ? "still" : "fixed yaw",
           1.0 / s_period, s_ipd * 1000.0f, getenv("PC_VRTOUCH") ? "scripted" : "idle");
    return 1;
}

void mock_shutdown(void) { s_open = false; }

void mock_eye_size(int* w, int* h)
{
    *w = (int)s_eyeW;
    *h = (int)s_eyeH;
}

// Scripted Touch state at time now (seconds since start).
void touch_at(float now, VrxTouch* t)
{
    memset(t, 0, sizeof(*t));
    static const char* script = getenv("PC_VRTOUCH");
    for (const char* q = script; q && *q;)
    {
        float at = 0, v = 0;
        char name[16] = { 0 };
        if (sscanf(q, "%f:%15[a-z]=%f", &at, name, &v) == 3 && at <= now)
            vrx_touch_set(t, name, v);
        q = strchr(q, ',');
        q = q ? q + 1 : NULL;
    }
    t->active = script != NULL;
}

int mock_poll(VrxInput* in)
{
    float now = pc_ticks_ms() / 1000.0f;
    VrxTouch t;
    touch_at(now, &t);
    vrx_map_update(&t, now, in);
    in->rawRx = (int)(t.rx * 100.0f), in->rawRy = (int)(t.ry * 100.0f);
    in->thumbs = (t.lthumb ? 1 : 0) | (t.rthumb ? 2 : 0);
    in->visible = !headset_off(now);
    if (in->visible != (int)s_lastVisible)
    {
        in->stateChanges++;
        pc_log("[vrx] mock session %s at %.2fs", in->visible ? "visible/focused (headset on)" : "synchronized (headset off)", now);
        s_lastVisible = in->visible != 0;
    }
    return 1;
}

int mock_wait_begin_frame(VrxFrame* f)
{
    if (!s_open)
        return 0;
    f->index = s_index++;
    f->period = s_period;
    f->predictedTime = (double)f->index * s_period;
    fill(f);
    f->shouldRender = s_lastVisible ? 1 : 0;
    f->poseReadUs = pc_perf_seconds(pc_perf_counter()) * 1e6;
    return 1;
}

int mock_locate_views(VrxFrame* f)
{
    int sr = f->shouldRender;
    fill(f);
    f->shouldRender = sr;
    f->poseReadUs = pc_perf_seconds(pc_perf_counter()) * 1e6;
    return 1;
}

int mock_acquire_eye(int eye, VrxEyeImage* out)
{
    (void)eye;
    out->color = out->depth = 0; // the game's own eye buffers
    out->width = (int)s_eyeW;
    out->height = (int)s_eyeH;
    return 1;
}

void mock_release_eye(int eye) { (void)eye; }
void mock_end_frame(const VrxFrame* f, const VrxEndInfo* e) { (void)f, (void)e; }
void mock_rumble(float a, float s) { (void)a, (void)s; }

void mock_recenter(void)
{
    // The head's current yaw becomes straight ahead.
    VrxFrame f;
    memset(&f, 0, sizeof(f));
    f.predictedTime = (double)s_index * s_period;
    head_at(f.predictedTime, &f.head);
    float b[3], z[3] = { 0, 0, 1 };
    rotate(f.head.q, z, b);
    s_yawOffset += atan2f(b[0], b[2]);
    pc_log("[vrx] mock recenter: yaw offset %.1f deg", s_yawOffset / kDeg);
}

} // namespace

const VrxBackend g_vrxMock = { "mock", mock_init, mock_shutdown, mock_eye_size, mock_poll, mock_wait_begin_frame,
                               mock_locate_views, mock_acquire_eye, mock_release_eye, mock_end_frame, mock_rumble,
                               mock_recenter };
