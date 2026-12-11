// questvr backend (Quest VR Core's OpenXR library, plain C ABI). Runs on the
// game's own GL context (SDL's HDC/HGLRC on Windows; on Android the EGL ES 3.2
// context, handed over with qvr_create_gles and qvr_android.h). Tests select questvr's mock
// runtime for their process only with XR_RUNTIME_JSON; the game itself never
// sets it and never touches the registry. No runtime: vrx_init fails and the
// game plays flat.
#ifdef PC_HAVE_QUESTVR
#include "vr_xr.h"
#include "vr_xr_map.h"
#include "pc_platform.h"

#include <questvr/questvr.h>
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef __ANDROID__
#include "platform_android.h"
#include <unistd.h>
#ifndef PC_HAVE_QVR_ANDROID
#error "Android questvr build needs qvr_android.h (PC_HAVE_QVR_ANDROID)"
#endif
#include <questvr/qvr_android.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

namespace {

qvr_context* s_ctx;
qvr_system_info s_si;
qvr_frame s_fr;
bool s_inFrame;
qvr_session_state s_state = QVR_STATE_UNKNOWN;
qvr_touch_state s_touch;
qvr_config s_cfg;          // vr.ini as loaded (bindings, input, haptics, comfort)
qvr_layer* s_layer[2];     // HUD quad, theater
int s_layerW[2], s_layerH[2];
bool s_layerBlank[2];      // M11: the theater as a tiny black exclusive layer
qvr_layer* s_laser;

const char* state_name(qvr_session_state s)
{
    static const char* n[] = { "unknown", "idle", "ready", "synchronized", "visible", "focused", "stopping",
                               "loss_pending", "exiting" };
    return (unsigned)s < sizeof(n) / sizeof(n[0]) ? n[s] : "?";
}

void to_pose(const qvr_pose& a, VrxPose& b)
{
    memcpy(b.q, a.orientation, sizeof(b.q));
    memcpy(b.p, a.position, sizeof(b.p));
}

int q_init(const VrxInitInfo* info)
{
#ifdef _WIN32
    HDC dc = wglGetCurrentDC();
    HGLRC rc = wglGetCurrentContext();
    if (!dc || !rc)
    {
        pc_log("[vrx] questvr: no current GL context");
        return 0;
    }
#elif defined(__ANDROID__)
    // qvr_android_init_ex ran in pc_android_init (JavaVM + Activity from SDL).
    if (!pc_android_qvr_ready())
    {
        pc_log("[vrx] questvr: Android backend not initialised (qvr_android_init_ex)");
        return 0;
    }
    // The renderer's context is SDL's EGL ES 3.2 one, current on this thread.
    if (!pc_android_egl_make_current() && !pc_android_egl_adopt_current())
    {
        pc_log("[vrx] questvr: no current EGL context");
        return 0;
    }
    qvr_gles_binding gb;
    qvr_gles_binding_init(&gb);
    // Two GL_TEXTURE_2D swapchains (PER_EYE): the renderer draws each eye like on PC
    // through qvr_acquire_eye/qvr_release_eye, so no multiview array swapchain.
    gb.flags = 0;
    if (!pc_android_fill_gles_binding(&gb))
    {
        pc_log("[vrx] questvr: no EGL display/config/context for qvr_gles_binding");
        return 0;
    }
#endif
    qvr_create_info ci;
    qvr_create_info_init(&ci);
    ci.app_name = "scooby-no100f";
    ci.app_version = 1;
#ifdef _WIN32
    ci.graphics = QVR_GFX_OPENGL;
    ci.gl_hdc = dc;
    ci.gl_hglrc = rc;
#elif defined(__ANDROID__)
    ci.graphics = QVR_GFX_OPENGLES;
#endif
    ci.resolution_scale = info && info->eyeScale > 0 ? info->eyeScale : 1.0f;
    ci.telemetry_csv_path = info ? info->csvPath : NULL;
    qvr_config_init(&s_cfg);
    if (info && info->iniPath)
    {
        qvr_result lr = qvr_config_load(info->iniPath, &s_cfg);
        pc_log("[vrx] vr.ini %s: %s", info->iniPath, lr == QVR_OK ? "loaded" : "missing (defaults)");
        float keepScale = ci.resolution_scale;
        qvr_config_apply_to_create_info(&s_cfg, &ci);
        if (s_cfg.eye_scale == 1.0f)
            ci.resolution_scale = keepScale; // [video] eye_scale unset: the game's [vr] eye_scale
    }
    // The game renders its own MSAA eye buffers and resolves into plain swapchain images:
    // no multisampled eye targets whatever vr.ini [video] msaa says (questvr 0.2.2).
    ci.flags |= QVR_FLAG_NO_MSAA;
#ifdef __ANDROID__
    qvr_result r = qvr_create_gles(&ci, &gb, &s_ctx);
#else
    qvr_result r = qvr_create(&ci, &s_ctx);
#endif
    if (r != QVR_OK)
    {
        pc_log("[vrx] questvr %s: no VR (%s: %s)", qvr_get_version_string(), qvr_result_string(r), qvr_last_error(NULL));
        s_ctx = NULL;
        return 0;
    }
    memset(&s_si, 0, sizeof(s_si));
    s_si.struct_size = sizeof(s_si);
    qvr_get_system_info(s_ctx, &s_si);
    s_cfg.zero_turn_stick_y = 1; // also what vr.ini says after a save
    qvr_apply_config(s_ctx, &s_cfg); // [bindings], [input], [haptics]; comfort comes from vr.cpp
    // Pitch is the head's only: the right stick's Y never reaches the game (0.2.2 passes it through by default).
    qvr_set_turn_stick_zero_y(s_ctx, 1);
    qvr_mapper* m = qvr_get_mapper(s_ctx);
    if (m)
        vrx_map_configure(m); // test overrides: [vr] bind_* in scooby.ini
    pc_log("[vrx] questvr %s: runtime '%s', system '%s', eyes %ux%u (recommended %ux%u), depth %u, colour 0x%x",
           qvr_get_version_string(), s_si.runtime_name, s_si.system_name, s_si.eye_width, s_si.eye_height,
           s_si.recommended_width, s_si.recommended_height, s_si.depth_enabled, s_si.color_format);
    return 1;
}

void q_shutdown(void)
{
    if (!s_ctx)
        return;
    for (int i = 0; i < 2; i++)
        if (s_layer[i])
            qvr_layer_destroy(s_layer[i]), s_layer[i] = NULL;
    if (s_laser)
        qvr_layer_destroy(s_laser), s_laser = NULL;
    qvr_request_exit(s_ctx);
    qvr_event ev;
    for (int i = 0; i < 200 && qvr_get_session_state(s_ctx) != QVR_STATE_EXITING; i++)
    {
        while (qvr_poll_event(s_ctx, &ev))
        {
        }
#ifdef _WIN32
        Sleep(1);
#else
        usleep(1000);
#endif
    }
    qvr_flush_telemetry(s_ctx);
    qvr_destroy(s_ctx);
    s_ctx = NULL;
}

void q_eye_size(int* w, int* h)
{
    *w = (int)s_si.eye_width;
    *h = (int)s_si.eye_height;
}

int q_poll(VrxInput* in)
{
    qvr_event ev;
    while (qvr_poll_event(s_ctx, &ev))
    {
        if (ev.type == QVR_EVENT_SESSION_STATE)
        {
            in->stateChanges++;
            pc_log("[vrx] session %s -> %s", state_name(s_state), state_name(ev.state));
            s_state = ev.state;
        }
        else if (ev.type == QVR_EVENT_RECENTERED)
            pc_log("[vrx] recentered");
        else if (ev.type == QVR_EVENT_INSTANCE_LOSS)
            pc_log("[vrx] instance lost");
    }
    s_state = qvr_get_session_state(s_ctx);
    in->visible = s_state == QVR_STATE_VISIBLE || s_state == QVR_STATE_FOCUSED;
    if (!qvr_is_session_running(s_ctx))
    {
        in->visible = 0;
        return 1;
    }
    static bool holdOff;
    if (!holdOff)
    {
        qvr_set_recenter_hold_enabled(s_ctx, 0);
        holdOff = true;
    }
    qvr_pad_state pad;
    uint32_t pev = 0;
    memset(&pad, 0, sizeof(pad));
    if (qvr_poll_input(s_ctx, &pad, &pev) == QVR_OK)
    {
        memset(&s_touch, 0, sizeof(s_touch));
        s_touch.struct_size = sizeof(s_touch);
        in->active = qvr_get_touch(s_ctx, &s_touch) == QVR_OK && s_touch.active;
        in->rawRy = (int)lroundf(s_touch.stick[1][1] * 100.0f);
        in->rawRx = (int)lroundf(s_touch.stick[1][0] * 100.0f);
        in->thumbs = ((s_touch.buttons & QVR_TOUCH_LTHUMB) ? 1 : 0) | ((s_touch.buttons & QVR_TOUCH_RTHUMB) ? 2 : 0);
        in->gripL = (int)lroundf(s_touch.grip[0] * 100.0f);
        vrx_map_pad_to_input(&pad, pev, in);
        // M10: a desk Xbox pad's Start through questvr's XInput helper (qvr_merge_xinput, 0.2.7+). XInput needs no
        // window focus, so this works while SDL's own gamepad reading doesn't (window behind the headset view). Start
        // only: everything else on the pad comes from SDL (pad.cpp), so nothing is applied twice. Tests never read a
        // real pad (PC_HIDDEN / PC_VPAD); PC_XINPUT_FAKE="sec:hex,..." feeds raw XInput button bits to the same path.
        {
            static int real = -1;
            static const char* fake = getenv("PC_XINPUT_FAKE");
            if (real < 0)
                real = (getenv("PC_HIDDEN") || getenv("PC_VPAD")) ? 0 : 1;
            uint32_t xb = 0;
            if (fake)
            {
                qvr_xinput_raw raw;
                memset(&raw, 0, sizeof(raw));
                const float now = pc_ticks_ms() / 1000.0f;
                for (const char* p = fake; p && *p;)
                {
                    float at = 0;
                    unsigned int hex = 0;
                    if (sscanf(p, "%f:%x", &at, &hex) == 2 && at <= now)
                        raw.buttons = (uint16_t)hex;
                    p = strchr(p, ',');
                    p = p ? p + 1 : NULL;
                }
                qvr_pad_state xp;
                memset(&xp, 0, sizeof(xp));
                if (qvr_pad_from_xinput(&raw, NULL, &xp) == QVR_OK)
                    xb = xp.buttons;
            }
            else if (real)
            {
                qvr_pad_state xp;
                uint32_t idx = 0;
                memset(&xp, 0, sizeof(xp));
                if (qvr_merge_xinput(&xp, NULL, &idx) == QVR_OK)
                {
                    xb = xp.buttons;
                    static int told;
                    if (!told++)
                        pc_log("[vrx] XInput pad %u found (Start is read from it too)", idx);
                }
            }
            if (xb & QVR_PAD_START)
                in->buttons |= 0x1000;
        }
    }
    return 1;
}

void fill_views(const qvr_views& v, VrxFrame* f)
{
    to_pose(v.head, f->head);
    for (int e = 0; e < 2; e++)
    {
        to_pose(v.eye[e].pose, f->views[e].pose);
        f->views[e].fov.left = v.eye[e].fov.left;
        f->views[e].fov.right = v.eye[e].fov.right;
        f->views[e].fov.up = v.eye[e].fov.up;
        f->views[e].fov.down = v.eye[e].fov.down;
    }
    f->poseReadUs = v.read_time_us;
}

int q_locate_views(VrxFrame* f)
{
    if (!s_inFrame)
        return 0;
    qvr_views v;
    memset(&v, 0, sizeof(v));
    v.struct_size = sizeof(v);
    if (qvr_latch_views(s_ctx, &v) != QVR_OK || !(v.flags & QVR_VIEWS_VALID))
        return 0;
    fill_views(v, f);
    return 1;
}

int q_wait_begin_frame(VrxFrame* f)
{
    if (!s_ctx || !qvr_is_session_running(s_ctx))
        return 0;
    memset(&s_fr, 0, sizeof(s_fr));
    s_fr.struct_size = sizeof(s_fr);
    qvr_result r = qvr_begin_frame(s_ctx, &s_fr);
    if (r != QVR_OK)
    {
        static int warned;
        if (warned++ < 5)
            pc_log("[vrx] begin_frame: %s %s", qvr_result_string(r), qvr_last_error(s_ctx));
        return 0;
    }
    s_inFrame = true;
    f->index = (long long)s_fr.frame_index;
    f->predictedTime = s_fr.predicted_display_time_ns * 1e-9;
    f->period = s_fr.predicted_period_ns * 1e-9;
    f->shouldRender = s_fr.should_render;
    if (f->shouldRender && !q_locate_views(f))
    {
        // Untracked: keep the previous views.
    }
    return 1;
}

int q_acquire_eye(int eye, VrxEyeImage* out)
{
    qvr_eye_target t;
    memset(&t, 0, sizeof(t));
    t.struct_size = sizeof(t);
    qvr_result r = qvr_acquire_eye(s_ctx, (uint32_t)eye, &t);
    if (r != QVR_OK)
    {
        pc_log("[vrx] acquire_eye %d: %s %s", eye, qvr_result_string(r), qvr_last_error(s_ctx));
        return 0;
    }
    out->color = (unsigned int)t.color;
    out->depth = (unsigned int)t.depth;
    out->width = (int)t.width;
    out->height = (int)t.height;
    return 1;
}

void q_release_eye(int eye) { qvr_release_eye(s_ctx, (uint32_t)eye); }

void q_end_frame(const VrxFrame* f, const VrxEndInfo* e)
{
    (void)f;
    if (!s_inFrame)
        return;
    qvr_end_info ei;
    qvr_end_info_init(&ei);
    ei.sim_tick = e ? e->simTick : 0;
    ei.near_z = e ? e->nearM : 0;
    ei.far_z = e ? e->farM : 0;
    ei.flags = e && e->skip ? QVR_END_SKIP_LAYERS : 0;
    qvr_result r = qvr_end_frame(s_ctx, &ei);
    s_inFrame = false;
    if (r != QVR_OK)
    {
        static int warned;
        if (warned++ < 5)
            pc_log("[vrx] end_frame: %s %s", qvr_result_string(r), qvr_last_error(s_ctx));
    }
}

void q_rumble(float a, float s)
{
    if (a <= 0.0f)
    {
        qvr_haptic_stop(s_ctx, 0);
        qvr_haptic_stop(s_ctx, 1);
        return;
    }
    qvr_rumble(s_ctx, a, a, s);
}

void q_recenter(void) { qvr_recenter(s_ctx); }

// ---- 0.2: layers, fades, comfort, vr.ini
void q_layer_update(int which, unsigned int tex, int tw, int th, const VrxQuad* q)
{
    if (which < 0 || which > 1 || !s_ctx)
        return;
    qvr_layer_kind kind = which == VRX_LAYER_HUD ? QVR_LAYER_QUAD : QVR_LAYER_THEATER;
    const bool blank = which == VRX_LAYER_THEATER && q && q->blank;
    if (!s_layer[which] && q && q->visible && (blank || (tex && tw > 0 && th > 0)))
    {
        qvr_layer_create_info li;
        qvr_layer_create_info_init(&li, kind);
        li.width = blank ? 16u : (uint32_t)tw;
        li.height = blank ? 16u : (uint32_t)th;
        li.flags = which == VRX_LAYER_HUD ? QVR_LAYER_FLAG_PREMULTIPLIED : (QVR_LAYER_FLAG_OPAQUE | QVR_LAYER_FLAG_EXCLUSIVE);
        qvr_result r = qvr_layer_create(s_ctx, &li, &s_layer[which]);
        pc_log("[vrx] layer %s %dx%d: %s %s", which ? "theater" : "hud", tw, th, qvr_result_string(r),
               r == QVR_OK ? "" : qvr_last_error(s_ctx));
        if (r != QVR_OK)
        {
            s_layer[which] = NULL;
            return;
        }
        s_layerW[which] = blank ? 16 : tw, s_layerH[which] = blank ? 16 : th;
        if (blank)
            qvr_layer_fill(s_layer[which], 0.0f, 0.0f, 0.0f, 1.0f); // M11: black, 2 cm: only makes the scene hidden
        s_layerBlank[which] = blank;
    }
    qvr_layer* l = s_layer[which];
    if (!l)
        return;
    qvr_layer_params p;
    qvr_layer_params_init(&p, kind);
    p.visible = q && q->visible;
    if (q)
    {
        if (which == VRX_LAYER_HUD && q->world)
        {
            // M11: the intro / FMV / title screen, in line with the room (placed by vr.cpp).
            p.space = QVR_SPACE_WORLD;
            for (int i = 0; i < 3; i++)
                p.pose.position[i] = q->pose.p[i];
            for (int i = 0; i < 4; i++)
                p.pose.orientation[i] = q->pose.q[i];
        }
        else if (which == VRX_LAYER_HUD)
        {
            p.space = QVR_SPACE_FOLLOW;
            p.follow_angle_deg = q->followDeg;
        }
        p.size[0] = q->widthM;
        p.size[1] = q->widthM * (float)s_layerH[which] / (float)(s_layerW[which] ? s_layerW[which] : 1);
        p.distance = q->distanceM;
        p.height_offset = q->heightOffsetM;
    }
    if (s_layerBlank[which])
    {
        p.size[0] = p.size[1] = 0.02f;
        qvr_layer_set_params(l, &p);
        return; // never takes a texture (its size is 16x16)
    }
    qvr_layer_set_params(l, &p);
    if (p.visible && tex)
        qvr_layer_set_texture(l, (uintptr_t)tex);
}

int q_layer_pose(int which, VrxPose* pose, float* size)
{
    if (which < 0 || which > 1 || !s_layer[which])
        return 0;
    qvr_pose qp;
    if (!qvr_layer_get_world_pose(s_layer[which], &qp, size))
        return 0;
    to_pose(qp, *pose);
    return 1;
}

void q_laser(int visible, int hand, float len)
{
    if (!s_ctx)
        return;
    if (!s_laser && visible)
    {
        qvr_layer_create_info li;
        qvr_layer_create_info_init(&li, QVR_LAYER_LASER);
        if (qvr_layer_create(s_ctx, &li, &s_laser) != QVR_OK)
        {
            s_laser = NULL;
            return;
        }
        qvr_layer_fill(s_laser, 1.0f, 1.0f, 0.3f, 0.85f); // the menu's yellow
        pc_log("[vrx] laser layer created");
    }
    if (!s_laser)
        return;
    qvr_layer_params p;
    qvr_layer_params_init(&p, QVR_LAYER_LASER);
    p.visible = visible;
    p.source = hand ? QVR_RAY_RIGHT_HAND : QVR_RAY_LEFT_HAND;
    p.distance = len;
    qvr_layer_set_params(s_laser, &p);
}

void q_fade_to(float a, float sec) { qvr_fade_to(s_ctx, a, sec); }
void q_wall(float m) { qvr_set_wall_penetration(s_ctx, m); }
float q_get_fade(void) { return s_ctx ? qvr_get_fade(s_ctx) : 0.0f; }

void to_qvr_comfort(const VrxComfort* c, qvr_comfort* q)
{
    qvr_comfort_init(q);
    q->enabled = 1;
    q->turn_mode = c->turnMode == 2 ? QVR_TURN_SMOOTH : c->turnMode == 1 ? QVR_TURN_SNAP : QVR_TURN_OFF;
    q->snap_degrees = c->snapDeg;
    q->smooth_degrees_per_s = c->smoothDegPerSec;
    q->apply_turn_to_view = 0; // the game turns its follow rig (vr.cpp) by turn_delta_rad
    q->consume_turn_stick = 1;
    q->vignette = c->vignette;
    q->vignette_strength = c->vignetteStrength;
    q->move_mode = c->moveHand ? QVR_MOVE_HAND : QVR_MOVE_HEAD;
    q->move_hand = c->hand;
    q->standing = c->standing;
    q->height_offset = c->heightOffsetM;
}

void from_qvr_comfort(const qvr_comfort* q, VrxComfort* c)
{
    c->turnMode = q->turn_mode == QVR_TURN_SMOOTH ? 2 : q->turn_mode == QVR_TURN_SNAP ? 1 : 0;
    c->snapDeg = q->snap_degrees;
    c->smoothDegPerSec = q->smooth_degrees_per_s;
    c->vignette = q->vignette;
    c->vignetteStrength = q->vignette_strength;
    c->standing = q->standing;
    c->heightOffsetM = q->height_offset;
    c->moveHand = q->move_mode == QVR_MOVE_HAND;
    c->hand = q->move_hand;
}

int q_comfort_set(const VrxComfort* c)
{
    qvr_comfort q;
    to_qvr_comfort(c, &q);
    qvr_result r = qvr_set_comfort(s_ctx, &q);
    qvr_set_haptics_scale(s_ctx, c->haptics);
    s_cfg.comfort = q;
    s_cfg.haptics_scale = c->haptics;
    if (r != QVR_OK)
        pc_log("[vrx] set_comfort: %s %s", qvr_result_string(r), qvr_last_error(s_ctx));
    return r == QVR_OK;
}

int q_comfort_state(VrxComfortState* st)
{
    qvr_comfort_state q;
    memset(&q, 0, sizeof(q));
    q.struct_size = sizeof(q);
    if (qvr_get_comfort_state(s_ctx, &q) != QVR_OK)
        return 0;
    st->valid = 1;
    // From the running total: delta is per questvr update, and we read once per game frame.
    static float lastTotal;
    static bool have;
    st->turnDelta = have ? q.total_turn_rad - lastTotal : q.turn_delta_rad;
    lastTotal = q.total_turn_rad;
    have = true;
    memcpy(st->moveVel, q.move_velocity, sizeof(st->moveVel));
    st->vignette = q.vignette;
    st->snaps = (int)q.snap_count;
    return 1;
}

int q_hands(VrxHands* h)
{
    for (int i = 0; i < 2; i++)
    {
        h->valid[i] = (s_touch.pose_valid & (i ? QVR_POSE_RIGHT_VALID : QVR_POSE_LEFT_VALID)) != 0;
        to_pose(s_touch.aim_pose[i], h->aim[i]);
    }
    return h->valid[0] || h->valid[1];
}

int q_config_load(const char* path, VrxComfort* c)
{
    qvr_config cfg;
    qvr_config_init(&cfg);
    qvr_result r = qvr_config_load(path, &cfg);
    if (r == QVR_OK)
    {
        s_cfg = cfg;
        s_cfg.zero_turn_stick_y = 1;
        qvr_apply_config(s_ctx, &s_cfg);
        qvr_set_turn_stick_zero_y(s_ctx, 1);
        // M8: questvr's own hold-R3-to-recenter is off: both stick clicks are the noclip combo, and vr.cpp
        // recenters on a right stick click held alone (so the combo never recenters).
        qvr_set_recenter_hold_enabled(s_ctx, 0);
        from_qvr_comfort(&cfg.comfort, c);
        c->haptics = cfg.haptics_scale;
        return 1;
    }
    return 0;
}

int q_config_save(const char* path, const VrxComfort* c, const char* const* kv)
{
    for (; kv && kv[0] && kv[1]; kv += 2)
        if (qvr_config_set_extra(&s_cfg, "no100f", kv[0], kv[1]) != QVR_OK)
            pc_log("[vrx] vr.ini [no100f] %s: %s", kv[0], qvr_last_error(NULL));
    to_qvr_comfort(c, &s_cfg.comfort);
    s_cfg.haptics_scale = c->haptics;
    qvr_result r = qvr_config_save(path, &s_cfg);
    if (r != QVR_OK)
        pc_log("[vrx] vr.ini save %s: %s %s", path, qvr_result_string(r), qvr_last_error(NULL));
    return r == QVR_OK;
}

int q_bindings_text(char* buf, int n)
{
    // Each Touch source and what it reaches on the GameCube pad (qvr_pad_to_gc:
    // A B X Y as is, RB -> Z, LT/RT -> L/R, START -> START).
    static const char* src[] = { "L STICK", "R STICK", "L TRIGGER", "R TRIGGER", "L GRIP", "R GRIP", "X",
                                 "Y",       "A",       "B",         "L CLICK",   "R CLICK",   "MENU" };
    qvr_mapper* m = s_ctx ? qvr_get_mapper(s_ctx) : NULL;
    if (!m || n <= 0)
        return 0;
    int k = 0, lines = 0;
    buf[0] = 0;
    for (int i = 0; i < QVR_SRC_COUNT && k < n - 80; i++)
    {
        uint32_t t = qvr_mapper_get_binding(m, (qvr_source)i);
        std::string d;
        auto add = [&](const char* x) { d += d.empty() ? x : std::string("+") + x; };
        if (t & QVR_TARGET_STICK_L) add("MAIN STICK");
        if (t & QVR_TARGET_STICK_R) add("C-STICK (TURN)");
        if (t & QVR_TARGET_DPAD) add("D-PAD");
        if (t & QVR_TARGET_AXIS_LT) add("L");
        if (t & QVR_TARGET_AXIS_RT) add("R");
        if (t & QVR_PAD_A) add("A");
        if (t & QVR_PAD_B) add("B");
        if (t & QVR_PAD_X) add("X");
        if (t & QVR_PAD_Y) add("Y");
        if (t & QVR_PAD_RB) add("Z");
        if (t & QVR_PAD_LB) add("(LB: NONE)");
        if (t & QVR_PAD_START) add("START");
        if (t & QVR_PAD_BACK) add("(BACK)");
        if (t & QVR_PAD_LTHUMB) add("(L3)");
        if (t & QVR_PAD_RTHUMB) add("(R3)");
        if (t & (QVR_PAD_DPAD_UP | QVR_PAD_DPAD_DOWN | QVR_PAD_DPAD_LEFT | QVR_PAD_DPAD_RIGHT)) add("D-PAD");
        if (d.empty()) d = "-";
        k += snprintf(buf + k, n - k, "%-10s %s\n", src[i], d.c_str());
        lines++;
    }
    return lines;
}

void q_artificial(float a) { qvr_set_artificial_motion(s_ctx, a); }
// F23: the sound listener comes from questvr's listener (the head of the latest latch).
int q_listener(float* pos, float* fwd, float* up, float* right)
{
    qvr_listener l;
    memset(&l, 0, sizeof(l));
    l.struct_size = sizeof(l);
    if (!s_ctx || qvr_get_listener(s_ctx, &l) != QVR_OK || !l.valid)
        return 0;
    memcpy(pos, l.position, sizeof(l.position));
    memcpy(fwd, l.forward, sizeof(l.forward));
    memcpy(up, l.up, sizeof(l.up));
    memcpy(right, l.right, sizeof(l.right));
    return 1;
}

void q_marker(const char* e) { qvr_telemetry_marker(s_ctx, e); }

void q_suppress(unsigned int mode)
{
    // 1: F1 menu open (vignette, turning, movement); 2 (M11): noclip, the vignette only.
    qvr_comfort_suppress(s_ctx, mode == 1 ? QVR_COMFORT_SUPPRESS_MENU : mode == 2 ? QVR_COMFORT_SUPPRESS_VIGNETTE : 0u);
}

const VrxExtras s_extras = { q_layer_update, q_layer_pose, q_laser, q_fade_to, q_wall, q_get_fade, q_comfort_set,
                             q_comfort_state, q_hands, q_config_load, q_config_save, q_bindings_text, q_artificial, q_suppress, q_marker,
                             q_listener };

} // namespace

const VrxBackend g_vrxQuestvr = { "questvr", q_init, q_shutdown, q_eye_size, q_poll, q_wait_begin_frame,
                                  q_locate_views, q_acquire_eye, q_release_eye, q_end_frame, q_rumble, q_recenter,
                                  &s_extras };
#endif
