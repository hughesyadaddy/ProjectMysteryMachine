// OpenGL (fixed-function, 2.1) graphics backend for the PC port (see gpu.h).
#include "gpu.h"
#include "pc_platform.h"
#include "pc_vr.h"

#include <SDL.h>
#include <GL/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#ifndef GL_MIRRORED_REPEAT
#define GL_MIRRORED_REPEAT 0x8370
#endif
#ifndef GL_GENERATE_MIPMAP
#define GL_GENERATE_MIPMAP 0x8191
#endif

static SDL_Window* s_window;
static SDL_GLContext s_gl;
static int s_winW = 1280, s_winH = 960;

// Framebuffer objects (GL 3.0 / ARB_framebuffer_object), loaded at startup.
typedef void(APIENTRY* PFNGenFB)(GLsizei, GLuint*);
typedef void(APIENTRY* PFNBindFB)(GLenum, GLuint);
typedef void(APIENTRY* PFNFBTex2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void(APIENTRY* PFNRBStorage)(GLenum, GLenum, GLsizei, GLsizei);
typedef void(APIENTRY* PFNFBRB)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum(APIENTRY* PFNCheckFB)(GLenum);
static PFNGenFB p_glGenFramebuffers, p_glGenRenderbuffers, p_glDeleteFramebuffers, p_glDeleteRenderbuffers;
static PFNBindFB p_glBindFramebuffer, p_glBindRenderbuffer;
static PFNFBTex2D p_glFramebufferTexture2D;
static PFNRBStorage p_glRenderbufferStorage;
static PFNFBRB p_glFramebufferRenderbuffer;
static PFNCheckFB p_glCheckFramebufferStatus;
typedef void(APIENTRY* PFNRBStorageMS)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void(APIENTRY* PFNBlitFB)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
typedef void(APIENTRY* PFNBlendSep)(GLenum, GLenum, GLenum, GLenum);
static PFNBlendSep p_glBlendFuncSeparate;
static PFNRBStorageMS p_glRenderbufferStorageMultisample;
static PFNBlitFB p_glBlitFramebuffer;
enum { PC_GL_FRAMEBUFFER = 0x8D40, PC_GL_RENDERBUFFER = 0x8D41, PC_GL_COLOR_ATTACHMENT0 = 0x8CE0,
       PC_GL_DEPTH_ATTACHMENT = 0x8D00, PC_GL_DEPTH_COMPONENT24 = 0x81A6, PC_GL_FRAMEBUFFER_COMPLETE = 0x8CD5 };

static void load_fbo_functions()
{
    p_glGenFramebuffers = (PFNGenFB)SDL_GL_GetProcAddress("glGenFramebuffers");
    p_glGenRenderbuffers = (PFNGenFB)SDL_GL_GetProcAddress("glGenRenderbuffers");
    p_glDeleteFramebuffers = (PFNGenFB)SDL_GL_GetProcAddress("glDeleteFramebuffers");
    p_glDeleteRenderbuffers = (PFNGenFB)SDL_GL_GetProcAddress("glDeleteRenderbuffers");
    p_glBindFramebuffer = (PFNBindFB)SDL_GL_GetProcAddress("glBindFramebuffer");
    p_glBindRenderbuffer = (PFNBindFB)SDL_GL_GetProcAddress("glBindRenderbuffer");
    p_glFramebufferTexture2D = (PFNFBTex2D)SDL_GL_GetProcAddress("glFramebufferTexture2D");
    p_glRenderbufferStorage = (PFNRBStorage)SDL_GL_GetProcAddress("glRenderbufferStorage");
    p_glFramebufferRenderbuffer = (PFNFBRB)SDL_GL_GetProcAddress("glFramebufferRenderbuffer");
    p_glCheckFramebufferStatus = (PFNCheckFB)SDL_GL_GetProcAddress("glCheckFramebufferStatus");
    p_glRenderbufferStorageMultisample = (PFNRBStorageMS)SDL_GL_GetProcAddress("glRenderbufferStorageMultisample");
    p_glBlitFramebuffer = (PFNBlitFB)SDL_GL_GetProcAddress("glBlitFramebuffer");
    p_glBlendFuncSeparate = (PFNBlendSep)SDL_GL_GetProcAddress("glBlendFuncSeparate");
}

// GL objects behind a raster.
struct GlRaster
{
    GLuint tex, fbo, depthRb;
    GLint pMag, pMin, pS, pT; // last sampler parameters set by bind_texture (0: unknown)
};

static GlRaster* gl_raster(PcRaster* p)
{
    if (!p->gpu)
    {
        p->gpu = calloc(1, sizeof(GlRaster));
    }
    return (GlRaster*)p->gpu;
}

// The render target being drawn to (NULL: the window).
static PcRaster* s_target;
static float s_proj[16];

SDL_Window* pc_window() { return s_window; }

// Player settings (scooby.ini, see pc/launcher): the game area's shape in
// play (0: the window's), trilinear filtering and its anisotropy.
static float s_aspect;
static bool s_wide;
static bool s_trilinear;
static float s_anisotropy;

// display.aspect: "auto" (the window's shape), "4:3", "16:9", "W:H".
static float parse_aspect(const char* a)
{
    float w = 0, h = 0;
    if (getenv("PC_ASPECT43") && atoi(getenv("PC_ASPECT43")))
    {
        return 4.0f / 3.0f;
    }
    if (a && sscanf(a, "%f:%f", &w, &h) == 2 && w > 0 && h > 0)
    {
        return w / h;
    }
    return 0.0f;
}

bool gpu_open()
{
    // Draw in the screen's real pixels. Without this Windows treats the game as DPI-unaware: at 200%
    // scaling a 7680x2160 screen is reported as 3840x1080 and the picture is stretched up (half the
    // sharpness). SDL_WINDOWS_DPI_AWARENESS in the environment still overrides this.
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    s_winW = pc_setting_int("display.width", 1280);
    s_winH = pc_setting_int("display.height", 960);
    // VR: the desktop window only feeds the HUD / theater layers, so it is a
    // 1440x1080 window ([vr] window_width/height), not a 4K borderless one (a
    // 3840x2160 HUD layer halved the frame rate in the M3 mock runs). Without
    // a runtime the configured window comes back below.
    const int cfgW = s_winW, cfgH = s_winH;
    const bool vrWant = pc_vr_wanted() != 0;
    if (vrWant)
    {
        s_winW = pc_setting_int("vr.window_width", 1440);
        s_winH = pc_setting_int("vr.window_height", 1080);
        s_winW = s_winW < 640 ? 640 : s_winW > 3840 ? 3840 : s_winW;
        s_winH = s_winH < 480 ? 480 : s_winH > 2160 ? 2160 : s_winH;
    }
    s_aspect = parse_aspect(pc_setting_str("display.aspect", "auto"));
    s_trilinear = pc_setting_int("graphics.trilinear", 0) != 0;
    s_anisotropy = (float)pc_setting_int("graphics.anisotropy", 1);
    // display.mode: windowed, borderless (fullscreen at the desktop's
    // resolution) or fullscreen (exclusive, at width x height).
    const char* mode = pc_setting_str("display.mode", "windowed");
    const char* cfgMode = mode;
    if (vrWant)
        mode = "windowed";
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
    if (!strcmp(mode, "borderless"))
    {
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    else if (!strcmp(mode, "fullscreen"))
    {
        flags |= SDL_WINDOW_FULLSCREEN;
    }
    if (getenv("PC_HIDDEN"))
    {
        flags |= SDL_WINDOW_HIDDEN; // testing: never shows a window
    }
    int msaa = pc_setting_int("display.msaa", 0);
    if (msaa > 1)
    {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, msaa);
    }
    s_window = SDL_CreateWindow("Project: Mystery Machine - Scooby-Doo! Night of 100 Frights", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                s_winW, s_winH, flags);
    if (!s_window && msaa > 1)
    {
        pc_log("[gl] no %dx antialiasing (%s); trying without", msaa, SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
        msaa = 0;
        s_window = SDL_CreateWindow("Project: Mystery Machine - Scooby-Doo! Night of 100 Frights", SDL_WINDOWPOS_CENTERED,
                                    SDL_WINDOWPOS_CENTERED, s_winW, s_winH, flags);
    }
    if (!s_window)
    {
        pc_log("[gl] window creation failed: %s", SDL_GetError());
        return false;
    }
    s_gl = SDL_GL_CreateContext(s_window);
    SDL_GL_SetSwapInterval(pc_setting_int("display.vsync", 1) ? 1 : 0);
    if (pc_vr_on())
    {
        SDL_GL_SetSwapInterval(0); // VR: the headset paces frames, not the desktop
    }
    else if (vrWant)
    {
        // No VR runtime: flat, in the window the settings ask for.
        SDL_SetWindowSize(s_window, cfgW, cfgH);
        SDL_SetWindowPosition(s_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        if (!strcmp(cfgMode, "borderless"))
            SDL_SetWindowFullscreen(s_window, SDL_WINDOW_FULLSCREEN_DESKTOP);
        else if (!strcmp(cfgMode, "fullscreen"))
            SDL_SetWindowFullscreen(s_window, SDL_WINDOW_FULLSCREEN);
        s_winW = cfgW, s_winH = cfgH;
        pc_log("[gl] no VR: back to the %s %dx%d window", cfgMode, cfgW, cfgH);
    }
    pc_log("[gl] %s / %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
    {
        int dw = 0, dh = 0, ww = 0, wh = 0;
        SDL_GL_GetDrawableSize(s_window, &dw, &dh);
        SDL_GetWindowSize(s_window, &ww, &wh);
        GLint maxVp[2] = { 0, 0 };
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, maxVp);
        pc_log("[gl] window %dx%d, drawable %dx%d, max viewport %dx%d, aspect %.3f", ww, wh, dw, dh, maxVp[0], maxVp[1], dh > 0 ? (double)dw / dh : 0.0);
    }
    load_fbo_functions();
    if (msaa > 1)
    {
        glEnable(0x809D); // GL_MULTISAMPLE
    }
    if (s_anisotropy > 1.0f)
    {
        const char* ext = (const char*)glGetString(GL_EXTENSIONS);
        GLfloat most = 1.0f;
        if (ext && strstr(ext, "GL_EXT_texture_filter_anisotropic"))
        {
            glGetFloatv(0x84FF, &most); // GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT
        }
        s_anisotropy = s_anisotropy < most ? s_anisotropy : most;
    }
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_LIGHTING);
    return true;
}

void gpu_close()
{
    if (s_gl)
    {
        SDL_GL_DeleteContext(s_gl);
    }
    if (s_window)
    {
        SDL_DestroyWindow(s_window);
    }
    s_gl = NULL;
    s_window = NULL;
}

bool gpu_ready() { return s_window != NULL; }

bool gpu_second_screen() { return false; }
void gpu_dynamic_changed() {}
bool gpu_skinning() { return false; }
// The game area's shape on the window: 4:3 for the title and menus (made
// for it), in play the display.aspect setting or the window's shape.
static float game_aspect()
{
    if (!s_wide)
    {
        return 4.0f / 3.0f;
    }
    float a = s_aspect;
    if (a <= 0.0f)
    {
        int w = s_winW, h = s_winH;
        if (s_window)
        {
            SDL_GL_GetDrawableSize(s_window, &w, &h);
        }
        a = h > 0 ? (float)w / h : 4.0f / 3.0f;
    }
    return a > 4.0f / 3.0f ? a : 4.0f / 3.0f; // taller windows letterbox
}

float gpu_widen(bool toScreen) { return toScreen && !s_target ? game_aspect() / (4.0f / 3.0f) : 1.0f; }
static void set_viewport();
extern "C" int pc_game_title_screen(void);

void gpu_set_wide(bool on)
{
    // The title's backdrop is 4:3 geometry (the PC has no full-screen picture
    // for it, unlike the New 3DS): its sides would show the scenery behind.
    on = on && !pc_game_title_screen();
    if (s_wide != on)
    {
        s_wide = on;
        set_viewport();
    }
}
void gpu_draw_skinned(const GpuState& s, const GpuVerts& v, const GpuSkin& skin, GpuPrim prim, const RwUInt16* idx,
                      int nidx)
{
}
void gpu_select_screen(int screen) {}

// ---------------------------------------------------------------- textures
void gpu_raster_free(PcRaster* r)
{
    GlRaster* g = (GlRaster*)r->gpu;
    if (g && s_gl)
    {
        if (g->tex)
        {
            glDeleteTextures(1, &g->tex);
        }
        if (g->fbo)
        {
            p_glDeleteFramebuffers(1, &g->fbo);
            p_glDeleteRenderbuffers(1, &g->depthRb);
        }
    }
    free(g);
    r->gpu = NULL;
    r->isTarget = 0;
}

void gpu_prepare_texture(PcRaster* p)
{
    if (p->isTarget || !p->rgba)
    {
        return;
    }
    GlRaster* g = gl_raster(p);
    if (g->tex && !p->dirty)
    {
        return;
    }
    if (!g->tex)
    {
        glGenTextures(1, &g->tex);
    }
    glBindTexture(GL_TEXTURE_2D, g->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_TRUE);
    if (s_trilinear && s_anisotropy > 1.0f)
    {
        glTexParameterf(GL_TEXTURE_2D, 0x84FE, s_anisotropy); // GL_TEXTURE_MAX_ANISOTROPY_EXT
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, p->r.width, p->r.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, p->rgba);
    p->dirty = 0;
    pc_raster_scan_alpha(p);
}

static GLint gl_addr(int a)
{
    switch (a)
    {
    case 2: return GL_MIRRORED_REPEAT;
    case 3: case 4: return GL_CLAMP_TO_EDGE;
    default: return GL_REPEAT;
    }
}

static void bind_texture(PcRaster* p, int filter, int addrU, int addrV)
{
    GlRaster* g = p ? (GlRaster*)p->gpu : NULL;
    if (!g || !g->tex)
    {
        glDisable(GL_TEXTURE_2D);
        return;
    }
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, g->tex);
    GLint mag = filter == 1 || filter == 3 || filter == 4 ? GL_NEAREST : GL_LINEAR;
    GLint min;
    switch (filter)
    {
    case 1: min = GL_NEAREST; break;
    case 3: min = GL_NEAREST_MIPMAP_NEAREST; break;
    case 4: min = GL_NEAREST_MIPMAP_LINEAR; break;
    case 5: min = GL_LINEAR_MIPMAP_NEAREST; break;
    case 6: min = GL_LINEAR_MIPMAP_LINEAR; break;
    default: min = GL_LINEAR; break;
    }
    if (s_trilinear && min == GL_LINEAR)
    {
        min = GL_LINEAR_MIPMAP_LINEAR; // graphics.trilinear: smoother distant textures
    }
    if (g->fbo)
    {
        min = mag; // render targets have no mipmaps
    }
    // Sampler parameters live in the texture object: set only what changed.
    GLint ws = gl_addr(addrU), wt = gl_addr(addrV);
    if (g->pMag != mag)
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, mag);
        g->pMag = mag;
    }
    if (g->pMin != min)
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, min);
        g->pMin = min;
    }
    if (g->pS != ws)
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, ws);
        g->pS = ws;
    }
    if (g->pT != wt)
    {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wt);
        g->pT = wt;
    }
}

// ---------------------------------------------------------------- targets
// The game renders a 640x480 area (wider in play: game_aspect); fit it into
// the window keeping its shape.
static void set_viewport()
{
    if (s_target)
    {
        glViewport(0, 0, s_target->r.width, s_target->r.height);
        return;
    }
    if (!s_window)
    {
        return;
    }
    SDL_GL_GetDrawableSize(s_window, &s_winW, &s_winH);
    int w = s_winW, h = s_winH;
    float a = game_aspect();
    if (w > h * a)
    {
        w = (int)(h * a + 0.5f);
    }
    else
    {
        h = (int)(w / a + 0.5f);
    }
    glViewport((s_winW - w) / 2, (s_winH - h) / 2, w, h);
}

static void load_projection()
{
    float p[16];
    memcpy(p, s_proj, sizeof(p));
    if (s_target)
    {
        // Texture row 0 is the image's top row: render targets are drawn upside down.
        p[1] = -p[1], p[5] = -p[5], p[9] = -p[9], p[13] = -p[13];
    }
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(p);
}

// VR: the "window" is the HUD buffer (everything not recorded for the eyes:
// 2D, the HUD's 3D models, the F1 menu, movies; in theater mode the whole
// flat picture). It is window-sized, starts each frame transparent and goes
// to the eyes as a quad layer (or the theater screen).
struct HudFb
{
    GLuint tex, depth, fbo;
    int w, h;
};
static HudFb s_hud;
static bool s_vrHudOn;  // VR on: the window draws go to s_hud
static bool s_vrLive;   // theater: draw the 3D live into the HUD, record nothing

static void create_hud()
{
    if (!p_glGenFramebuffers)
    {
        return;
    }
    if (s_hud.fbo)
    {
        p_glDeleteFramebuffers(1, &s_hud.fbo);
        p_glDeleteRenderbuffers(1, &s_hud.depth);
        glDeleteTextures(1, &s_hud.tex);
    }
    s_hud.w = s_winW, s_hud.h = s_winH;
    glGenTextures(1, &s_hud.tex);
    glBindTexture(GL_TEXTURE_2D, s_hud.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, s_hud.w, s_hud.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
    p_glGenFramebuffers(1, &s_hud.fbo);
    p_glGenRenderbuffers(1, &s_hud.depth);
    p_glBindRenderbuffer(PC_GL_RENDERBUFFER, s_hud.depth);
    p_glRenderbufferStorage(PC_GL_RENDERBUFFER, PC_GL_DEPTH_COMPONENT24, s_hud.w, s_hud.h);
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, s_hud.fbo);
    p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_hud.tex, 0);
    p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, s_hud.depth);
    if (p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) != PC_GL_FRAMEBUFFER_COMPLETE)
    {
        pc_log("[vr] HUD buffer %dx%d incomplete", s_hud.w, s_hud.h);
    }
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    pc_log("[vr] HUD buffer %dx%d", s_hud.w, s_hud.h);
}

static GLuint window_fbo()
{
    if (!s_vrHudOn || !p_glGenFramebuffers)
    {
        return 0;
    }
    if (!s_hud.fbo || s_hud.w != s_winW || s_hud.h != s_winH)
    {
        create_hud();
    }
    return s_hud.fbo;
}

static GLuint cur_fbo() { return s_target ? ((GlRaster*)s_target->gpu)->fbo : window_fbo(); }

// Creates the FBO around a camera texture raster's GL texture.
static void create_target(PcRaster* p)
{
    GlRaster* g = gl_raster(p);
    if (g->fbo || !p_glGenFramebuffers)
    {
        return;
    }
    RwRaster* fb = &p->r;
    if (!g->tex)
    {
        glGenTextures(1, &g->tex);
    }
    glBindTexture(GL_TEXTURE_2D, g->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, fb->width, fb->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glGenFramebuffers(1, &g->fbo);
    p_glGenRenderbuffers(1, &g->depthRb);
    p_glBindRenderbuffer(PC_GL_RENDERBUFFER, g->depthRb);
    p_glRenderbufferStorage(PC_GL_RENDERBUFFER, PC_GL_DEPTH_COMPONENT24, fb->width, fb->height);
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, g->fbo);
    p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex, 0);
    p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, g->depthRb);
    if (p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) != PC_GL_FRAMEBUFFER_COMPLETE)
    {
        pc_log("[gl] render target %dx%d incomplete", fb->width, fb->height);
    }
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    p->dirty = 0;
    p->isTarget = 1;
}

static void bind_target(PcRaster* p)
{
    if (p)
    {
        create_target(p);
        if (!p->isTarget)
        {
            p = NULL;
        }
    }
    if (p == s_target)
    {
        return;
    }
    s_target = p;
    if (p_glBindFramebuffer)
    {
        p_glBindFramebuffer(PC_GL_FRAMEBUFFER, p ? ((GlRaster*)p->gpu)->fbo : window_fbo());
    }
    set_viewport();
    load_projection();
}

void gpu_set_target(PcRaster* target)
{
    bind_target(target);
    set_viewport();
}

PcRaster* gpu_target() { return s_target; }

void gpu_set_projection(const float* m)
{
    memcpy(s_proj, m, sizeof(s_proj));
    load_projection();
}

static float s_mv[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

void gpu_set_modelview(const float* m)
{
    memcpy(s_mv, m, sizeof(s_mv));
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(m);
}

static RwRGBA s_vrClear = { 0, 0, 0, 255 };

void gpu_clear(PcRaster* target, const RwRGBA* col, bool depth)
{
    RwRGBA hudClear = { 0, 0, 0, 0 };
    if (!target && col)
    {
        s_vrClear = *col; // the eyes clear to the screen's colour
        if (s_vrHudOn && !s_vrLive)
        {
            col = &hudClear; // VR play: the HUD buffer stays see-through
        }
    }
    PcRaster* prev = s_target;
    bind_target(target);
    GLbitfield bits = 0;
    if (col)
    {
        glClearColor(col->red / 255.0f, col->green / 255.0f, col->blue / 255.0f, col->alpha / 255.0f);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if (depth)
    {
        glDepthMask(GL_TRUE);
        bits |= GL_DEPTH_BUFFER_BIT;
    }
    // The GameCube clears with an EFB copy, which ignores the write masks.
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if ((bits & GL_COLOR_BUFFER_BIT) && !s_target)
    {
        // Image clears on the window: the bars beside or above the game area
        // black, the game area in the camera's colour.
        GLint vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        glViewport(0, 0, s_winW, s_winH);
        glClearColor(0, 0, 0, s_vrHudOn && !s_vrLive ? 0.0f : 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        glEnable(GL_SCISSOR_TEST);
        glScissor(vp[0], vp[1], vp[2], vp[3]);
        glClearColor(col->red / 255.0f, col->green / 255.0f, col->blue / 255.0f, col->alpha / 255.0f);
        glClear(bits);
        glDisable(GL_SCISSOR_TEST);
    }
    else
    {
        glClear(bits);
    }
    set_viewport();
    bind_target(prev);
}

// ---------------------------------------------------------------- drawing
static GLenum gl_blend(int b)
{
    switch (b)
    {
    case 1: return GL_ZERO;
    case 2: return GL_ONE;
    case 3: return GL_SRC_COLOR;
    case 4: return GL_ONE_MINUS_SRC_COLOR;
    case 5: return GL_SRC_ALPHA;
    case 6: return GL_ONE_MINUS_SRC_ALPHA;
    case 7: return GL_DST_ALPHA;
    case 8: return GL_ONE_MINUS_DST_ALPHA;
    case 9: return GL_DST_COLOR;
    case 10: return GL_ONE_MINUS_DST_COLOR;
    case 11: return GL_SRC_ALPHA_SATURATE;
    default: return GL_ONE;
    }
}

static GLenum gl_alpha_func(int f)
{
    switch (f)
    {
    case 1: return GL_NEVER;
    case 2: return GL_LESS;
    case 3: return GL_EQUAL;
    case 4: return GL_LEQUAL;
    case 5: return GL_GREATER;
    case 6: return GL_NOTEQUAL;
    case 7: return GL_GEQUAL;
    default: return GL_ALWAYS;
    }
}

static GLenum gl_prim(GpuPrim p)
{
    switch (p)
    {
    case PRIM_TRISTRIP: return GL_TRIANGLE_STRIP;
    case PRIM_TRIFAN: return GL_TRIANGLE_FAN;
    case PRIM_LINES: return GL_LINES;
    case PRIM_LINESTRIP: return GL_LINE_STRIP;
    case PRIM_POINTS: return GL_POINTS;
    default: return GL_TRIANGLES;
    }
}

// Eye replay: a mirror of what GL holds, so a draw only sends what differs from
// the one before it (s_apOn; flat mode and live draws always send everything).
struct ApState
{
    PcRaster* tex;
    int filter, addrU, addrV, zTest, zWrite, blend, bs, bd, cm, am, af, ar, cullEn, cullFront, fog;
    RwRGBA fc;
    float fs, fe;
};
static ApState s_ap;
static bool s_apOn;
struct ClientState
{
    int vtx, col, uv;
    bool curValid, uvSet;
    RwRGBA cur;
};
static ClientState s_cs;
static unsigned s_dn;                 // bits for the next draw: 1 pos, 2 col, 4 uv, 8 idx are offsets in the arena buffer
static unsigned s_vboBuf, s_boundArray = ~0u, s_boundElem = ~0u;
static size_t s_vboCap;
static bool s_vrVboUp, s_vrUseVbo = true, s_prof;
static unsigned long long s_profState, s_profMat, s_profLoop, s_profDraws, s_profEyes;
typedef void(APIENTRY* PFNGenBuf)(GLsizei, GLuint*);
typedef void(APIENTRY* PFNBindBuf)(GLenum, GLuint);
typedef void(APIENTRY* PFNBufData)(GLenum, ptrdiff_t, const void*, GLenum);
typedef void(APIENTRY* PFNBufSub)(GLenum, ptrdiff_t, ptrdiff_t, const void*);
static PFNGenBuf p_glGenBuffers;
static PFNBindBuf p_glBindBuffer;
static PFNBufData p_glBufferData;
static PFNBufSub p_glBufferSubData;

static void vr_bind_array(unsigned b)
{
    if (p_glBindBuffer && s_boundArray != b)
    {
        p_glBindBuffer(0x8892 /* GL_ARRAY_BUFFER */, b);
        s_boundArray = b;
    }
}
static void vr_bind_elem(unsigned b)
{
    if (p_glBindBuffer && s_boundElem != b)
    {
        p_glBindBuffer(0x8893 /* GL_ELEMENT_ARRAY_BUFFER */, b);
        s_boundElem = b;
    }
}

static void apply_state(const GpuState& s)
{
    ApState& a = s_ap;
    const bool on = s_apOn;
#define CH(x, y) (!on || (x) != (y))
    if (CH(s.tex, a.tex) || CH(s.filter, a.filter) || CH(s.addrU, a.addrU) || CH(s.addrV, a.addrV))
    {
        bind_texture(s.tex, s.filter, s.addrU, s.addrV);
        a.tex = s.tex, a.filter = s.filter, a.addrU = s.addrU, a.addrV = s.addrV;
    }
    if (CH((int)s.zTest, a.zTest))
    {
        if (s.zTest) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        a.zTest = s.zTest;
    }
    if (CH((int)s.zWrite, a.zWrite))
    {
        glDepthMask(s.zWrite ? GL_TRUE : GL_FALSE);
        a.zWrite = s.zWrite;
    }
    if (CH((int)s.blend, a.blend))
    {
        if (s.blend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        a.blend = s.blend;
    }
    if (s.blend && CH(s.srcBlend, a.bs) || s.blend && CH(s.dstBlend, a.bd))
    {
        if (s.srcBlend == 4 && s.dstBlend == 9)
        {
            // INVSRCCOLOR/DESTCOLOR (the drop shadows): GX has no source-colour
            // source factor or dest-colour dest factor, and on GameCube this
            // darkens the frame by the source alpha.
            glBlendFunc(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        }
        else if (s_vrHudOn && !s_target && p_glBlendFuncSeparate)
        {
            // HUD buffer: alpha keeps the coverage, so the colour is
            // premultiplied and the quad layer blends it (ONE, 1-SRC_ALPHA).
            p_glBlendFuncSeparate(gl_blend(s.srcBlend), gl_blend(s.dstBlend), GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }
        else
        {
            glBlendFunc(gl_blend(s.srcBlend), gl_blend(s.dstBlend));
        }
        a.bs = s.srcBlend, a.bd = s.dstBlend;
    }
    if (CH((int)s.colorWrite, a.cm) || CH((int)s.alphaWrite, a.am))
    {
        if (s_vrHudOn && !s_target)
        {
            glColorMask(s.colorWrite, s.colorWrite, s.colorWrite, s.colorWrite);
        }
        else
        {
            glColorMask(s.colorWrite, s.colorWrite, s.colorWrite, s.alphaWrite);
        }
        a.cm = s.colorWrite, a.am = s.alphaWrite;
    }
    if (!on)
    {
        glEnable(GL_ALPHA_TEST);
    }
    else if (a.af == -1)
    {
        glEnable(GL_ALPHA_TEST);
    }
    if (CH(s.alphaFunc, a.af) || CH(s.alphaRef, a.ar))
    {
        glAlphaFunc(gl_alpha_func(s.alphaFunc), s.alphaRef / 255.0f);
        a.af = s.alphaFunc, a.ar = s.alphaRef;
    }
    if (s.cull == PC_CULL_BACK || s.cull == PC_CULL_FRONT)
    {
        // RW back faces (cull mode 2) are GL back faces here; render targets are
        // drawn flipped vertically, which swaps them.
        bool front = (s.cull == PC_CULL_FRONT) != (s_target != NULL);
        if (CH(1, a.cullEn))
        {
            glEnable(GL_CULL_FACE);
            a.cullEn = 1;
        }
        if (CH((int)front, a.cullFront))
        {
            glCullFace(front ? GL_FRONT : GL_BACK);
            a.cullFront = front;
        }
    }
    else if (CH(0, a.cullEn))
    {
        glDisable(GL_CULL_FACE);
        a.cullEn = 0;
    }
    if (s.fog)
    {
        if (CH(1, a.fog))
        {
            glEnable(GL_FOG);
            a.fog = 1;
        }
        if (!on || memcmp(&s.fogColor, &a.fc, sizeof(a.fc)) != 0 || s.fogStart != a.fs || s.fogEnd != a.fe)
        {
            GLfloat c[4] = { s.fogColor.red / 255.0f, s.fogColor.green / 255.0f, s.fogColor.blue / 255.0f,
                             s.fogColor.alpha / 255.0f };
            glFogfv(GL_FOG_COLOR, c);
            glFogi(GL_FOG_MODE, GL_LINEAR);
            glFogf(GL_FOG_START, s.fogStart);
            glFogf(GL_FOG_END, s.fogEnd);
            a.fc = s.fogColor, a.fs = s.fogStart, a.fe = s.fogEnd;
        }
    }
    else if (CH(0, a.fog))
    {
        glDisable(GL_FOG);
        a.fog = 0;
    }
#undef CH
}

void gpu_forget(const void* key) {}

// clamp(c + add) * m, as gpu.h defines the vertex colour.
static RwRGBA modulate(const RwRGBA& c, const RwRGBA& add, const RwRGBA& m)
{
    int r = c.red + add.red, g = c.green + add.green, b = c.blue + add.blue;
    RwRGBA o;
    o.red = (RwUInt8)((r > 255 ? 255 : r) * m.red / 255.0f);
    o.green = (RwUInt8)((g > 255 ? 255 : g) * m.green / 255.0f);
    o.blue = (RwUInt8)((b > 255 ? 255 : b) * m.blue / 255.0f);
    o.alpha = (RwUInt8)(c.alpha * m.alpha / 255);
    return o;
}

static bool vr_record(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx);
static bool vr_screen_fade(const GpuState& s, const GpuVerts& v);
static void vr_note_live();

static void draw_now(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx, bool premod = false);

void gpu_draw(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx)
{
    if (!s_window)
    {
        return;
    }
    if (vr_screen_fade(s, v))
    {
        return; // VR: a full-screen fade goes over the whole eye instead
    }
    if (vr_record(s, v, prim, idx, nidx))
    {
        return; // VR without the mirror: the eyes draw it
    }
    vr_note_live();
    draw_now(s, v, prim, idx, nidx);
}

static void draw_now(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx, bool premod)
{
    unsigned long long t0 = s_prof ? SDL_GetPerformanceCounter() : 0;
    apply_state(s);
    if (s_prof)
    {
        s_profState += SDL_GetPerformanceCounter() - t0;
    }
    if (s_apOn)
    {
        // Eye replay: arrays may be offsets in the arena buffer; only changes are sent.
        ClientState& c = s_cs;
        if (c.vtx != 1)
        {
            glEnableClientState(GL_VERTEX_ARRAY);
            c.vtx = 1;
        }
        vr_bind_array((s_dn & 1) ? s_vboBuf : 0);
        glVertexPointer(v.posSize, GL_FLOAT, v.posStride, v.pos);
        if (v.col)
        {
            if (c.col != 1)
            {
                glEnableClientState(GL_COLOR_ARRAY);
                c.col = 1;
            }
            vr_bind_array((s_dn & 2) ? s_vboBuf : 0);
            glColorPointer(4, GL_UNSIGNED_BYTE, v.colStride, v.col);
            c.curValid = false;
        }
        else
        {
            if (c.col != 0)
            {
                glDisableClientState(GL_COLOR_ARRAY);
                c.col = 0;
            }
            bool white = premod || (s.matColor.red == 255 && s.matColor.green == 255 && s.matColor.blue == 255 &&
                                    s.matColor.alpha == 255 && !s.addColor.red && !s.addColor.green && !s.addColor.blue);
            RwRGBA k = white ? v.constCol : modulate(v.constCol, s.addColor, s.matColor);
            if (!c.curValid || memcmp(&k, &c.cur, sizeof(k)) != 0)
            {
                glColor4ub(k.red, k.green, k.blue, k.alpha);
                c.cur = k;
                c.curValid = true;
            }
        }
        if (v.uv)
        {
            if (c.uv != 1)
            {
                glEnableClientState(GL_TEXTURE_COORD_ARRAY);
                c.uv = 1;
            }
            vr_bind_array((s_dn & 4) ? s_vboBuf : 0);
            glTexCoordPointer(2, GL_FLOAT, v.uvStride, v.uv);
            c.uvSet = false;
        }
        else
        {
            if (c.uv != 0)
            {
                glDisableClientState(GL_TEXTURE_COORD_ARRAY);
                c.uv = 0;
            }
            if (!c.uvSet)
            {
                glTexCoord2f(0, 0);
                c.uvSet = true;
            }
        }
        vr_bind_elem((s_dn & 8) ? s_vboBuf : 0);
        if (idx)
        {
            glDrawElements(gl_prim(prim), nidx, GL_UNSIGNED_SHORT, idx);
        }
        else
        {
            glDrawArrays(gl_prim(prim), 0, v.count);
        }
        return;
    }
    glEnableClientState(GL_VERTEX_ARRAY);
    glVertexPointer(v.posSize, GL_FLOAT, v.posStride, v.pos);
    // The material colour multiplies the vertex colours (fixed-function GL has
    // no constant colour for that with a colour array, so do it here).
    bool white = premod || (s.matColor.red == 255 && s.matColor.green == 255 && s.matColor.blue == 255 &&
                            s.matColor.alpha == 255 && !s.addColor.red && !s.addColor.green && !s.addColor.blue);
    static std::vector<RwRGBA> modulated;
    if (v.col && !white)
    {
        modulated.resize(v.count);
        for (int i = 0; i < v.count; i++)
        {
            modulated[i] = modulate(*(const RwRGBA*)((const RwUInt8*)v.col + (size_t)i * v.colStride), s.addColor,
                                    s.matColor);
        }
        glEnableClientState(GL_COLOR_ARRAY);
        glColorPointer(4, GL_UNSIGNED_BYTE, 0, modulated.data());
    }
    else if (v.col)
    {
        glEnableClientState(GL_COLOR_ARRAY);
        glColorPointer(4, GL_UNSIGNED_BYTE, v.colStride, v.col);
    }
    else
    {
        RwRGBA c = white ? v.constCol : modulate(v.constCol, s.addColor, s.matColor);
        glDisableClientState(GL_COLOR_ARRAY);
        glColor4ub(c.red, c.green, c.blue, c.alpha);
    }
    if (v.uv)
    {
        glEnableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoordPointer(2, GL_FLOAT, v.uvStride, v.uv);
    }
    else
    {
        glDisableClientState(GL_TEXTURE_COORD_ARRAY);
        glTexCoord2f(0, 0);
    }
    glDisableClientState(GL_NORMAL_ARRAY);
    if (idx)
    {
        glDrawElements(gl_prim(prim), nidx, GL_UNSIGNED_SHORT, idx);
    }
    else
    {
        glDrawArrays(gl_prim(prim), 0, v.count);
    }
    glDisableClientState(GL_COLOR_ARRAY);
}

int gpu_overlay_begin(int* width, int* height)
{
    glViewport(0, 0, s_winW, s_winH);
    *width = s_winW;
    *height = s_winH;
    int k = s_vrHudOn ? pc_vr_overlay_scale(s_winW, s_winH) : 0;
    return k > 0 ? k : 3;
}

// ---------------------------------------------------------------- present
// Debug: PC_SHOT=<frame> saves <PC_SHOT_DIR>/shot.bmp of that frame (and every
// 600 frames after). PC_SHOT=<frame>,<step> saves shot_<frame>.bmp every <step>
// frames instead. PC_SHOT_DIR is the folder they go in (default build/pc): one
// folder per run keeps two runs from overwriting each other's frames.
static void maybe_screenshot()
{
    static int frame;
    static int at = -2, step = 600;
    static bool numbered;
    if (at == -2)
    {
        const char* e = getenv("PC_SHOT");
        at = e ? atoi(e) : -1;
        const char* c = e ? strchr(e, ',') : NULL;
        if (c && atoi(c + 1) > 0)
        {
            step = atoi(c + 1);
            numbered = true;
        }
    }
    frame++;
    if (at < 0 || frame < at || (frame - at) % step != 0)
    {
        return;
    }
    std::vector<unsigned char> px((size_t)s_winW * s_winH * 4);
    glReadPixels(0, 0, s_winW, s_winH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, s_winW, s_winH, 32, SDL_PIXELFORMAT_ABGR8888);
    for (int y = 0; y < s_winH; y++)
    {
        memcpy((unsigned char*)surf->pixels + y * surf->pitch, &px[(size_t)(s_winH - 1 - y) * s_winW * 4], (size_t)s_winW * 4);
    }
    static const char* dir;
    if (!dir)
    {
        const char* d = getenv("PC_SHOT_DIR");
        dir = d && *d ? d : "build/pc";
    }
    char name[512];
    if (numbered)
    {
        snprintf(name, sizeof(name), "%s/shot_%d.bmp", dir, frame);
    }
    else
    {
        snprintf(name, sizeof(name), "%s/shot.bmp", dir);
    }
    SDL_SaveBMP(surf, name);
    SDL_FreeSurface(surf);
    pc_log("[gl] screenshot at frame %d", frame);
}

// The player's graphics.brightness (0.5-2): the finished frame is scaled by
// it (a blend pass: 1 + (b - 1) of what is there, or b of it).
static float brightness()
{
    static float b = -1.0f;
    if (b < 0.0f)
    {
        b = pc_setting_float("graphics.brightness", 1.0f);
        b = b < 0.5f ? 0.5f : b > 2.0f ? 2.0f : b;
    }
    return b;
}

// Scales what is in the bound framebuffer (viewport w x h) by b.
static void brightness_pass(float b, int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
    glEnable(GL_BLEND);
    if (b > 1.0f)
    {
        glBlendFunc(GL_DST_COLOR, GL_ONE);
        glColor4f(b - 1.0f, b - 1.0f, b - 1.0f, 1.0f);
    }
    else
    {
        glBlendFunc(GL_ZERO, GL_SRC_COLOR);
        glColor4f(b, b, b, 1.0f);
    }
    glBegin(GL_QUADS);
    glVertex2f(-1, -1);
    glVertex2f(1, -1);
    glVertex2f(1, 1);
    glVertex2f(-1, 1);
    glEnd();
    glColor4f(1, 1, 1, 1);
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
}

static void apply_brightness()
{
    float b = brightness();
    if ((b > 0.99f && b < 1.01f) || s_vrHudOn)
    {
        return; // VR: the eyes get it (gpu_vr_render_eye)
    }
    bind_target(NULL);
    brightness_pass(b, s_winW, s_winH);
}

static void vr_present_window();

void gpu_present()
{
    if (s_vrHudOn)
    {
        vr_present_window();
        return;
    }
    apply_brightness();
    maybe_screenshot();
    SDL_GL_SwapWindow(s_window);
    set_viewport();
}

void gpu_fmv_frame(const unsigned char* rgba, int w, int h)
{
    static GLuint tex;
    static int texW, texH;
    if (!tex)
    {
        glGenTextures(1, &tex);
    }
    bind_target(NULL);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (w != texW || h != texH)
    {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        texW = w;
        texH = h;
    }
    else
    {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    }
    // Whole window black, then the movie in the 4:3 area keeping its aspect ratio.
    glViewport(0, 0, s_winW, s_winH);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(0, 0, 0, 1);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    bool wide = s_wide; // movies are 4:3, also in play
    s_wide = false;
    set_viewport();
    s_wide = wide;
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_FOG);
    glDisable(GL_CULL_FACE);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
    float aspect = (float)w / h, area = 4.0f / 3.0f;
    float sx = 1.0f, sy = 1.0f;
    if (aspect > area)
    {
        sy = area / aspect;
    }
    else
    {
        sx = aspect / area;
    }
    glEnable(GL_TEXTURE_2D);
    glColor4ub(255, 255, 255, 255);
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 1); glVertex2f(-sx, -sy);
    glTexCoord2f(1, 1); glVertex2f(sx, -sy);
    glTexCoord2f(1, 0); glVertex2f(sx, sy);
    glTexCoord2f(0, 0); glVertex2f(-sx, sy);
    glEnd();
    glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
    glBindTexture(GL_TEXTURE_2D, 0);
    load_projection();
    if (s_vrHudOn)
    {
        pc_vr_movie_frame(); // VR: the movie (now in the HUD buffer) on the theater screen
        vr_present_window();
        return;
    }
    maybe_screenshot();
    SDL_GL_SwapWindow(s_window);
}

// ---------------------------------------------------------------- VR
// See gpu.h. Recorded draws keep their arrays by offset into one arena (it
// grows while recording), so the pointers are made at replay time.
namespace {

struct VrSeg
{
    float view[16];
    float proj[16];
};

struct VrRec
{
    GpuState s;
    float mv[16];
    GpuPrim prim;
    int seg;
    int posSize, posStride, colStride, uvStride, count, nidx;
    RwRGBA constCol;
    const float* pos;      // borrowed (cacheKey) or NULL: posOff
    const RwRGBA* col;
    const float* uv;
    const RwUInt16* idx;
    long posOff, colOff, uvOff, idxOff; // -1: none
    bool hasCol, hasUv, hasIdx;
    bool premod; // colours already multiplied by the material (done once at record, not per eye)
};

bool s_vrOn, s_vrMirror;
int s_vrSeg = -1;
bool s_vrPaused;
std::vector<VrSeg> s_vrSegs;
std::vector<VrRec> s_vrRecs;
std::vector<unsigned char> s_vrArena;
int s_vrOwned;
unsigned long long s_vrCaptureTicks;
int s_vrLiveDraws;   // draws that went to the HUD buffer this frame
float s_vrFade[4];   // the game's full-screen fade this frame (rgb, alpha)

long arena_put(const void* src, int stride, int elemSize, int count)
{
    size_t off = (s_vrArena.size() + 3) & ~(size_t)3;
    s_vrArena.resize(off + (size_t)elemSize * count);
    unsigned char* o = s_vrArena.data() + off;
    const unsigned char* p = (const unsigned char*)src;
    if (stride == elemSize || stride == 0)
    {
        memcpy(o, p, (size_t)elemSize * count);
    }
    else
    {
        for (int i = 0; i < count; i++)
        {
            memcpy(o + (size_t)i * elemSize, p + (size_t)i * stride, elemSize);
        }
    }
    return (long)off;
}

// Eye targets.
struct EyeFb
{
    GLuint tex, fbo, depth;        // resolved colour (what a swapchain image would be)
    GLuint msFbo, msColor, msDepth; // MSAA, when on
};
EyeFb s_eye[2];
GLint s_msDepthFmt = PC_GL_DEPTH_COMPONENT24; // M11: format of the MSAA depth renderbuffers
int s_eyeW, s_eyeH, s_eyeMsaa = -1;

void inverse_affine(const float* m, float* o)
{
    // General 3x3 inverse (the view may hold the X flip) plus translation.
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float A = e * i - f * h, B = -(d * i - f * g), Cc = d * h - e * g;
    float det = a * A + b * B + c * Cc;
    float k = det != 0 ? 1.0f / det : 0.0f;
    float r[9] = { A * k, -(b * i - c * h) * k, (b * f - c * e) * k,
                   B * k, (a * i - c * g) * k, -(a * f - c * d) * k,
                   Cc * k, -(a * h - b * g) * k, (a * e - b * d) * k };
    // r is row-major; o column-major
    o[0] = r[0], o[4] = r[1], o[8] = r[2];
    o[1] = r[3], o[5] = r[4], o[9] = r[5];
    o[2] = r[6], o[6] = r[7], o[10] = r[8];
    o[3] = o[7] = o[11] = 0;
    float tx = m[12], ty = m[13], tz = m[14];
    o[12] = -(o[0] * tx + o[4] * ty + o[8] * tz);
    o[13] = -(o[1] * tx + o[5] * ty + o[9] * tz);
    o[14] = -(o[2] * tx + o[6] * ty + o[10] * tz);
    o[15] = 1;
}

void mul16(const float* a, const float* b, float* o)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

void free_eyes()
{
    for (int e = 0; e < 2; e++)
    {
        EyeFb& f = s_eye[e];
        if (f.fbo) p_glDeleteFramebuffers(1, &f.fbo);
        if (f.depth) p_glDeleteRenderbuffers(1, &f.depth);
        if (f.tex) glDeleteTextures(1, &f.tex);
        if (f.msFbo) p_glDeleteFramebuffers(1, &f.msFbo);
        if (f.msColor) p_glDeleteRenderbuffers(1, &f.msColor);
        if (f.msDepth) p_glDeleteRenderbuffers(1, &f.msDepth);
        memset(&f, 0, sizeof(f));
    }
}

} // namespace

static bool vr_record(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx)
{
    if (!s_vrOn || s_vrLive || s_vrSeg < 0 || s_vrPaused || s_target)
    {
        return false;
    }
    // Only draws in the segment's own 3D projection (not a full-screen picture).
    if (memcmp(s_proj, s_vrSegs[s_vrSeg].proj, sizeof(s_proj)) != 0)
    {
        return false;
    }
    unsigned long long t0 = SDL_GetPerformanceCounter();
    VrRec r;
    memset(&r, 0, sizeof(r));
    r.s = s;
    memcpy(r.mv, s_mv, sizeof(r.mv));
    r.prim = prim;
    r.seg = s_vrSeg;
    r.posSize = v.posSize;
    r.count = v.count;
    r.nidx = nidx;
    r.constCol = v.constCol;
    r.hasCol = v.col != NULL;
    r.hasUv = v.uv != NULL;
    r.hasIdx = idx != NULL;
    r.posOff = r.colOff = r.uvOff = r.idxOff = -1;
    bool white = s.matColor.red == 255 && s.matColor.green == 255 && s.matColor.blue == 255 && s.matColor.alpha == 255 &&
                 !s.addColor.red && !s.addColor.green && !s.addColor.blue;
    if (v.cacheKey)
    {
        // Static arrays (a world sector, an unskinned model): valid until gpu_forget.
        r.pos = v.pos, r.posStride = v.posStride;
        r.col = v.col, r.colStride = v.colStride;
        r.uv = v.uv, r.uvStride = v.uvStride;
        r.idx = idx;
    }
    else
    {
        r.posOff = arena_put(v.pos, v.posStride, v.posSize * (int)sizeof(float), v.count);
        r.posStride = v.posSize * (int)sizeof(float);
        if (v.col)
        {
            r.colOff = arena_put(v.col, v.colStride, (int)sizeof(RwRGBA), v.count);
            r.colStride = sizeof(RwRGBA);
        }
        if (v.uv)
        {
            r.uvOff = arena_put(v.uv, v.uvStride, 2 * (int)sizeof(float), v.count);
            r.uvStride = 2 * sizeof(float);
        }
        if (idx)
        {
            r.idxOff = arena_put(idx, 0, (int)sizeof(RwUInt16), nidx);
        }
        s_vrOwned++;
    }
    if (v.col && !white)
    {
        // Modulate the colours once here instead of in every eye's replay.
        size_t off = (s_vrArena.size() + 3) & ~(size_t)3;
        s_vrArena.resize(off + sizeof(RwRGBA) * (size_t)v.count);
        RwRGBA* o = (RwRGBA*)(s_vrArena.data() + off);
        for (int i = 0; i < v.count; i++)
            o[i] = modulate(*(const RwRGBA*)((const RwUInt8*)v.col + (size_t)i * v.colStride), s.addColor, s.matColor);
        r.colOff = (long)off;
        r.colStride = sizeof(RwRGBA);
        r.premod = true;
    }
    s_vrRecs.push_back(r);
    s_vrCaptureTicks += SDL_GetPerformanceCounter() - t0;
    return true;
}

void gpu_vr_set_recording(bool on, bool mirror)
{
    s_vrOn = on;
    s_vrHudOn = on;
    s_vrMirror = mirror; // a copy of the left eye in the desktop window
    if (on && s_window)
    {
        SDL_GL_SetSwapInterval(0); // no desktop vsync in VR: the headset paces
    }
}

void gpu_vr_segment_begin(const float* view, const float* proj)
{
    if (!s_vrOn)
    {
        return;
    }
    VrSeg g;
    memcpy(g.view, view, sizeof(g.view));
    memcpy(g.proj, proj, sizeof(g.proj));
    s_vrSegs.push_back(g);
    s_vrSeg = (int)s_vrSegs.size() - 1;
    s_vrPaused = false;
}

void gpu_vr_segment_end() { s_vrSeg = -1; }
void gpu_vr_pause(bool on) { s_vrPaused = on; }

void gpu_vr_stats(GpuVrStats* st)
{
    st->segments = (int)s_vrSegs.size();
    st->draws = (int)s_vrRecs.size();
    st->owned = s_vrOwned;
    st->bytes = s_vrArena.size();
    st->captureSec = (double)s_vrCaptureTicks / SDL_GetPerformanceFrequency();
    st->live = s_vrLiveDraws;
    st->nearZ = st->farZ = 0;
    if (!s_vrSegs.empty())
    {
        const float* p = s_vrSegs[0].proj;
        if (p[10] > -0.999f && p[10] < 0.999f)
        {
            st->nearZ = p[14] / (-1.0f - p[10]);
            st->farZ = p[14] / (1.0f - p[10]);
        }
    }
    memcpy(st->screenFade, s_vrFade, sizeof(st->screenFade));
}

void gpu_vr_frame_reset()
{
    s_vrSegs.clear();
    s_vrRecs.clear();
    s_vrArena.clear();
    s_vrOwned = 0;
    s_vrVboUp = false;
    s_vrCaptureTicks = 0;
    s_vrSeg = -1;
    s_vrLiveDraws = 0;
    memset(s_vrFade, 0, sizeof(s_vrFade));
}

bool gpu_vr_eye_targets(int w, int h, int msaa)
{
    if (!p_glGenFramebuffers)
    {
        return false;
    }
    if (msaa > 1 && (!p_glRenderbufferStorageMultisample || !p_glBlitFramebuffer))
    {
        msaa = 0;
    }
    if (w == s_eyeW && h == s_eyeH && msaa == s_eyeMsaa && s_eye[0].fbo)
    {
        return true;
    }
    free_eyes();
    for (int e = 0; e < 2; e++)
    {
        EyeFb& f = s_eye[e];
        glGenTextures(1, &f.tex);
        glBindTexture(GL_TEXTURE_2D, f.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, GL_FALSE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        p_glGenFramebuffers(1, &f.fbo);
        p_glGenRenderbuffers(1, &f.depth);
        p_glBindRenderbuffer(PC_GL_RENDERBUFFER, f.depth);
        p_glRenderbufferStorage(PC_GL_RENDERBUFFER, PC_GL_DEPTH_COMPONENT24, w, h);
        p_glBindFramebuffer(PC_GL_FRAMEBUFFER, f.fbo);
        p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f.tex, 0);
        p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, f.depth);
        bool ok = p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) == PC_GL_FRAMEBUFFER_COMPLETE;
        if (ok && msaa > 1)
        {
            p_glGenFramebuffers(1, &f.msFbo);
            p_glGenRenderbuffers(1, &f.msColor);
            p_glGenRenderbuffers(1, &f.msDepth);
            p_glBindRenderbuffer(PC_GL_RENDERBUFFER, f.msColor);
            p_glRenderbufferStorageMultisample(PC_GL_RENDERBUFFER, msaa, 0x8058 /* GL_RGBA8 */, w, h);
            p_glBindRenderbuffer(PC_GL_RENDERBUFFER, f.msDepth);
            p_glRenderbufferStorageMultisample(PC_GL_RENDERBUFFER, msaa, PC_GL_DEPTH_COMPONENT24, w, h);
            p_glBindFramebuffer(PC_GL_FRAMEBUFFER, f.msFbo);
            p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_COLOR_ATTACHMENT0, PC_GL_RENDERBUFFER, f.msColor);
            p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, f.msDepth);
            ok = p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) == PC_GL_FRAMEBUFFER_COMPLETE;
        }
        if (!ok)
        {
            pc_log("[vr] eye target %dx%d (msaa %d) incomplete", w, h, msaa);
            p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
            free_eyes();
            return false;
        }
    }
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    s_eyeW = w, s_eyeH = h, s_eyeMsaa = msaa;
    s_msDepthFmt = PC_GL_DEPTH_COMPONENT24; // M11: re-matched to the runtime's depth format at the first blit
    pc_log("[vr] eye targets %dx%d, msaa %d", w, h, msaa);
    return true;
}

// The HUD buffer counts the draws that land in it; a full-screen untextured
// 2D draw in VR play is the game's own screen fade: it becomes a fade over
// the whole eye (vr.cpp) instead of a dark rectangle on the HUD quad.
static void vr_note_live()
{
    if (s_vrHudOn && !s_target)
    {
        s_vrLiveDraws++;
    }
}

static bool vr_screen_fade(const GpuState& s, const GpuVerts& v)
{
    if (!s_vrHudOn || s_vrLive || s_target || !s_vrPaused || s.tex || !s.blend || !v.pos || v.count < 3)
    {
        return false;
    }
    float mn[2] = { 1e9f, 1e9f }, mx[2] = { -1e9f, -1e9f };
    int stride = v.posStride ? v.posStride : v.posSize * (int)sizeof(float);
    for (int i = 0; i < v.count; i++)
    {
        const float* q = (const float*)((const unsigned char*)v.pos + (size_t)i * stride);
        float x = q[0], y = q[1], z = v.posSize > 2 ? q[2] : 0.0f;
        float ex = s_mv[0] * x + s_mv[4] * y + s_mv[8] * z + s_mv[12];
        float ey = s_mv[1] * x + s_mv[5] * y + s_mv[9] * z + s_mv[13];
        float ez = s_mv[2] * x + s_mv[6] * y + s_mv[10] * z + s_mv[14];
        float cx = s_proj[0] * ex + s_proj[4] * ey + s_proj[8] * ez + s_proj[12];
        float cy = s_proj[1] * ex + s_proj[5] * ey + s_proj[9] * ez + s_proj[13];
        float cw = s_proj[3] * ex + s_proj[7] * ey + s_proj[11] * ez + s_proj[15];
        if (cw <= 1e-6f)
        {
            return false;
        }
        cx /= cw, cy /= cw;
        mn[0] = cx < mn[0] ? cx : mn[0], mx[0] = cx > mx[0] ? cx : mx[0];
        mn[1] = cy < mn[1] ? cy : mn[1], mx[1] = cy > mx[1] ? cy : mx[1];
    }
    if (!(mn[0] <= -0.98f && mx[0] >= 0.98f && mn[1] <= -0.98f && mx[1] >= 0.98f))
    {
        return false;
    }
    RwRGBA c = v.col ? *v.col : v.constCol;
    c = modulate(c, s.addColor, s.matColor);
    float a = c.alpha / 255.0f;
    if (a >= s_vrFade[3])
    {
        s_vrFade[0] = c.red / 255.0f, s_vrFade[1] = c.green / 255.0f, s_vrFade[2] = c.blue / 255.0f, s_vrFade[3] = a;
    }
    return true;
}

void gpu_vr_set_live(bool on) { s_vrLive = on; }

void gpu_vr_hud_size(int* w, int* h)
{
    *w = s_hud.fbo ? s_hud.w : s_winW;
    *h = s_hud.fbo ? s_hud.h : s_winH;
}

namespace {

struct EyeExt
{
    GLuint fbo;
    GLuint lastFinal; // the framebuffer holding the finished eye image
    bool ext;
};
EyeExt s_eyeExt[2];
bool s_depthBlitFailed;

// M11: a depth blit needs the same format on both sides. The MSAA depth renderbuffers start as DEPTH24; the
// runtime's depth image may be D24S8 or D32F (questvr picks it), which made "MSAA depth can't be copied" and left
// the submitted depth layer at its clear value whenever [vr] msaa > 1. Re-make them in the runtime's format once
// (both eyes). 1 = formats match (blit now), 0 = just re-made (skip this frame) or not possible.
bool ms_depth_match(GLuint extDepth)
{
    static GLuint checked;
    static GLint extFmt;
    if (checked != extDepth)
    {
        GLint old = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old);
        glBindTexture(GL_TEXTURE_2D, extDepth);
        extFmt = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, 0x1003 /* GL_TEXTURE_INTERNAL_FORMAT */, &extFmt);
        glBindTexture(GL_TEXTURE_2D, (GLuint)old);
        checked = extDepth;
    }
    if (!extFmt || extFmt == s_msDepthFmt)
        return true;
    const bool stencil = extFmt == 0x88F0 /* DEPTH24_STENCIL8 */ || extFmt == 0x8CAD /* DEPTH32F_STENCIL8 */ ||
                         extFmt == 0x84F9 /* DEPTH_STENCIL */;
    GLint rf = 0, df = 0;
    glGetIntegerv(0x8CAA /* READ_FRAMEBUFFER_BINDING */, &rf);
    glGetIntegerv(0x8CA6 /* DRAW_FRAMEBUFFER_BINDING */, &df);
    bool ok = true;
    for (int e = 0; e < 2 && ok; e++)
    {
        EyeFb& f = s_eye[e];
        if (!f.msFbo)
            continue;
        p_glBindRenderbuffer(PC_GL_RENDERBUFFER, f.msDepth);
        p_glRenderbufferStorageMultisample(PC_GL_RENDERBUFFER, s_eyeMsaa, (GLenum)extFmt, s_eyeW, s_eyeH);
        p_glBindFramebuffer(PC_GL_FRAMEBUFFER, f.msFbo);
        p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, 0);
        p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, stencil ? 0x821A /* DEPTH_STENCIL_ATTACHMENT */ : PC_GL_DEPTH_ATTACHMENT,
                                    PC_GL_RENDERBUFFER, f.msDepth);
        ok = p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) == PC_GL_FRAMEBUFFER_COMPLETE;
    }
    if (!ok)
    {
        // Back to DEPTH24 (the eyes keep working; the depth layer stays clear as before).
        for (int e = 0; e < 2; e++)
        {
            EyeFb& f = s_eye[e];
            if (!f.msFbo)
                continue;
            p_glBindRenderbuffer(PC_GL_RENDERBUFFER, f.msDepth);
            p_glRenderbufferStorageMultisample(PC_GL_RENDERBUFFER, s_eyeMsaa, PC_GL_DEPTH_COMPONENT24, s_eyeW, s_eyeH);
            p_glBindFramebuffer(PC_GL_FRAMEBUFFER, f.msFbo);
            p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, 0x821A, PC_GL_RENDERBUFFER, 0);
            p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, f.msDepth);
        }
        s_depthBlitFailed = true;
    }
    pc_log("[vr] MSAA depth: runtime depth format 0x%x, MSAA depth %s", extFmt,
           ok ? "re-made in that format (depth layer copied)" : "can't use it (depth layer stays clear)");
    s_msDepthFmt = ok ? extFmt : PC_GL_DEPTH_COMPONENT24;
    p_glBindFramebuffer(0x8CA8, (GLuint)rf);
    p_glBindFramebuffer(0x8CA9, (GLuint)df);
    return false;
}

// The framebuffer the finished eye goes into: the runtime's image (questvr),
// or our own eye buffer (mock).
GLuint eye_final_fb(int eye, const GpuVrEyeFx* fx)
{
    EyeExt& x = s_eyeExt[eye];
    x.ext = fx && fx->extColor;
    if (!x.ext)
    {
        return s_eye[eye].fbo;
    }
    if (!x.fbo)
    {
        p_glGenFramebuffers(1, &x.fbo);
    }
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, x.fbo);
    p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fx->extColor, 0);
    if (fx->extDepth)
    {
        p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, fx->extDepth, 0);
        if (p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER) != PC_GL_FRAMEBUFFER_COMPLETE)
        {
            // A depth-stencil image.
            p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, 0, 0);
            p_glFramebufferTexture2D(PC_GL_FRAMEBUFFER, 0x821A /* DEPTH_STENCIL_ATTACHMENT */, GL_TEXTURE_2D,
                                     fx->extDepth, 0);
        }
    }
    else
    {
        p_glFramebufferRenderbuffer(PC_GL_FRAMEBUFFER, PC_GL_DEPTH_ATTACHMENT, PC_GL_RENDERBUFFER, s_eye[eye].depth);
    }
    GLenum st = p_glCheckFramebufferStatus(PC_GL_FRAMEBUFFER);
    if (st != PC_GL_FRAMEBUFFER_COMPLETE)
    {
        static int warned;
        if (warned++ < 3)
        {
            pc_log("[vr] runtime eye image %u/%u: framebuffer incomplete (0x%x)", fx->extColor, fx->extDepth, st);
        }
        x.ext = false;
        return s_eye[eye].fbo;
    }
    return x.fbo;
}

void layer_matrices(const float* proj, const float* view)
{
    glMatrixMode(GL_PROJECTION);
    glLoadMatrixf(proj);
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(view);
    glDisable(GL_FOG);
    glDisable(GL_ALPHA_TEST);
    glDisable(GL_CULL_FACE);
    glDisableClientState(GL_VERTEX_ARRAY);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_NORMAL_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

void quad_vertex(const GpuVrQuad& q, float sx, float sy)
{
    glVertex3f(q.c[0] + q.r[0] * sx + q.u[0] * sy, q.c[1] + q.r[1] * sx + q.u[1] * sy, q.c[2] + q.r[2] * sx + q.u[2] * sy);
}

void draw_tex_quad(const GpuVrQuad& q, GLuint tex)
{
    glEnable(GL_TEXTURE_2D);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); quad_vertex(q, -1, -1);
    glTexCoord2f(1, 0); quad_vertex(q, 1, -1);
    glTexCoord2f(1, 1); quad_vertex(q, 1, 1);
    glTexCoord2f(0, 1); quad_vertex(q, -1, 1);
    glEnd();
    glBindTexture(GL_TEXTURE_2D, 0);
    glDisable(GL_TEXTURE_2D);
}

void box_face(float x0, float y0, float z0, float x1, float y1, float z1, int axis)
{
    // An axis-aligned rectangle: axis 0 = x is constant (x0), 1 = y, 2 = z.
    glBegin(GL_QUADS);
    if (axis == 1)
    {
        glVertex3f(x0, y0, z0); glVertex3f(x1, y0, z0); glVertex3f(x1, y0, z1); glVertex3f(x0, y0, z1);
    }
    else if (axis == 2)
    {
        glVertex3f(x0, y0, z0); glVertex3f(x1, y0, z0); glVertex3f(x1, y1, z0); glVertex3f(x0, y1, z0);
    }
    else
    {
        glVertex3f(x0, y0, z0); glVertex3f(x0, y1, z0); glVertex3f(x0, y1, z1); glVertex3f(x0, y0, z1);
    }
    glEnd();
}

// The theater: a dim, still room around the seated player with the screen
// on the far wall. Head-tracked like the world, so it never moves by itself.
void draw_room(const GpuVrEyeFx* fx)
{
    layer_matrices(fx->xrProj, fx->xrView);
    glDisable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    const float fl = -1.15f, ce = 2.4f, back = -7.0f, front = 3.0f, side = 4.5f;
    glColor3f(0.075f, 0.07f, 0.085f);
    box_face(-side, fl, front, side, fl, back, 1); // floor
    glColor3f(0.04f, 0.04f, 0.05f);
    box_face(-side, ce, front, side, ce, back, 1); // ceiling
    glColor3f(0.055f, 0.05f, 0.065f);
    box_face(-side, fl, back, side, ce, back, 2);  // far wall
    box_face(-side, fl, front, side, ce, front, 2);
    glColor3f(0.06f, 0.055f, 0.07f);
    box_face(-side, fl, front, -side, ce, back, 0);
    box_face(side, fl, front, side, ce, back, 0);
    // A darker frame just behind the screen.
    GpuVrQuad frame = fx->screen;
    for (int i = 0; i < 3; i++)
    {
        frame.r[i] *= 1.04f, frame.u[i] *= 1.06f;
    }
    float n[3] = { frame.r[1] * frame.u[2] - frame.r[2] * frame.u[1], frame.r[2] * frame.u[0] - frame.r[0] * frame.u[2],
                   frame.r[0] * frame.u[1] - frame.r[1] * frame.u[0] };
    float nl = sqrtf(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    for (int i = 0; i < 3 && nl > 0; i++)
    {
        frame.c[i] -= n[i] / nl * 0.01f;
    }
    glColor3f(0.01f, 0.01f, 0.012f);
    glBegin(GL_QUADS);
    quad_vertex(frame, -1, -1); quad_vertex(frame, 1, -1); quad_vertex(frame, 1, 1); quad_vertex(frame, -1, 1);
    glEnd();
    glColor3f(1, 1, 1);
    draw_tex_quad(fx->screen, s_hud.tex);
}

void draw_fade(const float* c)
{
    static const float kId[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    layer_matrices(kId, kId);
    glDisable(GL_TEXTURE_2D);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(c[0], c[1], c[2], c[3] > 1 ? 1 : c[3]);
    glBegin(GL_QUADS);
    glVertex2f(-1, -1); glVertex2f(1, -1); glVertex2f(1, 1); glVertex2f(-1, 1);
    glEnd();
    glColor4f(1, 1, 1, 1);
}

} // namespace

static void vr_load_buffers()
{
    static bool done;
    if (done)
    {
        return;
    }
    done = true;
    p_glGenBuffers = (PFNGenBuf)SDL_GL_GetProcAddress("glGenBuffers");
    p_glBindBuffer = (PFNBindBuf)SDL_GL_GetProcAddress("glBindBuffer");
    p_glBufferData = (PFNBufData)SDL_GL_GetProcAddress("glBufferData");
    p_glBufferSubData = (PFNBufSub)SDL_GL_GetProcAddress("glBufferSubData");
    const char* e = getenv("PC_VRVBO");
    s_vrUseVbo = !(e && e[0] == '0');
    s_prof = getenv("PC_VRPROF") != NULL;
    pc_log("[vr] replay: arena buffer %s, profile %s", (s_vrUseVbo && p_glBufferData) ? "on" : "off", s_prof ? "on" : "off");
}

// The frame's captured arrays go to one GPU buffer once (both replays and both eyes read it).
static bool vr_upload_arena()
{
    vr_load_buffers();
    if (!p_glGenBuffers || !p_glBindBuffer || !p_glBufferData || !p_glBufferSubData || s_vrArena.empty())
    {
        return false;
    }
    if (!s_vrVboUp)
    {
        if (!s_vboBuf)
        {
            p_glGenBuffers(1, &s_vboBuf);
        }
        size_t size = s_vrArena.size();
        p_glBindBuffer(0x8892, s_vboBuf);
        if (size > s_vboCap)
        {
            s_vboCap = size * 3 / 2 + 4096;
        }
        p_glBufferData(0x8892, (ptrdiff_t)s_vboCap, NULL, 0x88E8 /* GL_DYNAMIC_DRAW: orphan, no stall */);
        p_glBufferSubData(0x8892, 0, (ptrdiff_t)size, s_vrArena.data());
        p_glBindBuffer(0x8892, 0);
        s_vrVboUp = true;
    }
    return true;
}

static void vr_replay_begin()
{
    memset(&s_ap, 0xFF, sizeof(s_ap)); // nothing known: the first draw sends everything
    s_cs.vtx = s_cs.col = s_cs.uv = -1;
    s_cs.curValid = s_cs.uvSet = false;
    s_boundArray = s_boundElem = ~0u;
    s_apOn = true;
    glDisableClientState(GL_NORMAL_ARRAY);
}

static void vr_replay_end()
{
    s_apOn = false;
    vr_bind_array(0);
    vr_bind_elem(0);
    glDisableClientState(GL_COLOR_ARRAY);
    glDisableClientState(GL_TEXTURE_COORD_ARRAY);
}

void gpu_vr_render_eye(int eye, const float* eyeView, const float* t, const GpuVrEyeFx* fx)
{
    if (eye < 0 || eye > 1 || !s_eye[eye].fbo)
    {
        return;
    }
    EyeFb& f = s_eye[eye];
    PcRaster* prevTarget = s_target;
    s_target = NULL; // eyes are upright like the window: no flip, normal culling
    GLuint finalFb = eye_final_fb(eye, fx);
    GLuint drawFb = f.msFbo ? f.msFbo : finalFb;
    s_eyeExt[eye].lastFinal = finalFb;
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, drawFb);
    glViewport(0, 0, s_eyeW, s_eyeH);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    bool world = !fx || fx->world;
    if (world)
    {
        glClearColor(s_vrClear.red / 255.0f, s_vrClear.green / 255.0f, s_vrClear.blue / 255.0f, 1.0f);
    }
    else
    {
        glClearColor(0.02f, 0.02f, 0.025f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (world)
    {
        // Per segment: correction from the game's (culling) view to this eye.
        std::vector<float> corr(s_vrSegs.size() * 16), proj(s_vrSegs.size() * 16);
        for (size_t i = 0; i < s_vrSegs.size(); i++)
        {
            float inv[16];
            inverse_affine(s_vrSegs[i].view, inv);
            mul16(eyeView, inv, &corr[i * 16]);
            const float* sp = s_vrSegs[i].proj;
            float* p = &proj[i * 16];
            memset(p, 0, 16 * sizeof(float));
            float l = t[0], r = t[1], u = t[2], d = t[3];
            p[0] = 2.0f / (r - l);
            p[8] = -(r + l) / (r - l);
            p[5] = 2.0f / (u - d);
            p[9] = -(u + d) / (u - d);
            p[10] = sp[10];
            p[11] = 1.0f;
            p[14] = sp[14];
        }
        unsigned long long tLoop = s_prof ? SDL_GetPerformanceCounter() : 0;
        bool useVbo = s_vrUseVbo && vr_upload_arena();
        vr_replay_begin();
        glMatrixMode(GL_MODELVIEW);
        int lastSeg = -1;
        bool haveMv = false;
        float prevMv[16];
        for (const VrRec& r : s_vrRecs)
        {
            unsigned long long tm = s_prof ? SDL_GetPerformanceCounter() : 0;
            if (r.seg != lastSeg)
            {
                glMatrixMode(GL_PROJECTION);
                glLoadMatrixf(&proj[r.seg * 16]);
                glMatrixMode(GL_MODELVIEW);
                lastSeg = r.seg;
                haveMv = false;
            }
            if (!haveMv || memcmp(prevMv, r.mv, sizeof(prevMv)) != 0)
            {
                float mv[16];
                mul16(&corr[r.seg * 16], r.mv, mv);
                glLoadMatrixf(mv);
                memcpy(prevMv, r.mv, sizeof(prevMv));
                haveMv = true;
            }
            if (s_prof)
            {
                s_profMat += SDL_GetPerformanceCounter() - tm;
            }
            const unsigned char* a = s_vrArena.data();
            GpuVerts v;
            memset(&v, 0, sizeof(v));
            v.posSize = r.posSize;
            v.count = r.count;
            v.constCol = r.constCol;
            unsigned dn = 0;
#define VR_PTR(off, borrowed, bit) ((off) >= 0 ? (useVbo ? (dn |= (bit), (const void*)(size_t)(off)) : (const void*)(a + (off))) : (const void*)(borrowed))
            v.pos = (const float*)VR_PTR(r.posOff, r.pos, 1);
            v.posStride = r.posStride;
            v.col = !r.hasCol ? NULL : (const RwRGBA*)VR_PTR(r.colOff, r.col, 2);
            v.colStride = r.colStride;
            v.uv = !r.hasUv ? NULL : (const float*)VR_PTR(r.uvOff, r.uv, 4);
            v.uvStride = r.uvStride;
            const RwUInt16* idx = !r.hasIdx ? NULL : (const RwUInt16*)VR_PTR(r.idxOff, r.idx, 8);
#undef VR_PTR
            s_dn = dn;
            draw_now(r.s, v, r.prim, idx, r.nidx, r.premod);
        }
        vr_replay_end();
        if (s_prof)
        {
            s_profLoop += SDL_GetPerformanceCounter() - tLoop;
            s_profDraws += s_vrRecs.size();
            if (++s_profEyes % 1200 == 0)
            {
                double f = 1e6 / (double)SDL_GetPerformanceFrequency() / 1200.0;
                pc_log("[vrprof] per eye: loop %.0f us (state %.0f, matrix %.0f, rest %.0f), %.0f draws, vbo %d",
                       s_profLoop * f, s_profState * f, s_profMat * f, (s_profLoop - s_profState - s_profMat) * f,
                       (double)s_profDraws / 1200.0, (int)s_vrUseVbo);
                s_profLoop = s_profState = s_profMat = s_profDraws = 0;
            }
        }
    }
    if (fx && fx->room && s_hud.fbo)
    {
        draw_room(fx);
    }
    if (fx && fx->dim > 0.001f)
    {
        float d[4] = { 0, 0, 0, fx->dim };
        draw_fade(d);
    }
    if (fx && fx->hud.on && s_hud.fbo)
    {
        // HUD quad layer: premultiplied, over the world, no depth.
        layer_matrices(fx->xrProj, fx->xrView);
        glDisable(GL_DEPTH_TEST);
        glDepthMask(GL_FALSE);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        float a = fx->hud.alpha;
        glColor4f(a, a, a, a);
        glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
        draw_tex_quad(fx->hud, s_hud.tex);
        glColor4f(1, 1, 1, 1);
        glDepthMask(GL_TRUE);
    }
    if (fx && fx->fade[3] > 0.001f)
    {
        draw_fade(fx->fade);
    }
    if (fx && (fx->brightness < 0.99f || fx->brightness > 1.01f))
    {
        glMatrixMode(GL_PROJECTION);
        glPushMatrix();
        glMatrixMode(GL_MODELVIEW);
        glPushMatrix();
        brightness_pass(fx->brightness, s_eyeW, s_eyeH);
        glMatrixMode(GL_PROJECTION);
        glPopMatrix();
        glMatrixMode(GL_MODELVIEW);
        glPopMatrix();
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    if (f.msFbo)
    {
        p_glBindFramebuffer(0x8CA8 /* GL_READ_FRAMEBUFFER */, f.msFbo);
        p_glBindFramebuffer(0x8CA9 /* GL_DRAW_FRAMEBUFFER */, finalFb);
        p_glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, 0, 0, s_eyeW, s_eyeH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (s_eyeExt[eye].ext && fx->extDepth && !s_depthBlitFailed && !ms_depth_match(fx->extDepth))
        {
            // M11: MSAA depth was just re-made in the runtime's depth format; from the next frame on it copies.
        }
        else if (s_eyeExt[eye].ext && fx->extDepth && !s_depthBlitFailed)
        {
            while (glGetError() != GL_NO_ERROR)
            {
            }
            p_glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, 0, 0, s_eyeW, s_eyeH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            if (glGetError() != GL_NO_ERROR)
            {
                s_depthBlitFailed = true;
                pc_log("[vr] MSAA depth can't be copied to the runtime's depth image (format differs); depth layer stays clear");
            }
        }
    }
    // Back to where the game was.
    s_target = prevTarget;
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    set_viewport();
    load_projection();
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixf(s_mv);
}

// After both eyes: 0 glFlush (default; the runtime's release/end synchronises),
// 1 glFinish (M1 behaviour, [vr] finish = 1), 2 nothing.
static int s_vrFinish;
void gpu_vr_set_finish(int mode) { s_vrFinish = mode; }
void gpu_vr_finish()
{
    if (s_vrFinish == 1)
        glFinish();
    else if (s_vrFinish == 0)
        glFlush();
}
unsigned int gpu_vr_hud_texture() { return s_hud.fbo ? s_hud.tex : 0; }

bool gpu_vr_save_eye(int eye, const char* path)
{
    if (eye < 0 || eye > 1 || !s_eye[eye].fbo)
    {
        return false;
    }
    GLuint fb = s_eyeExt[eye].lastFinal ? s_eyeExt[eye].lastFinal : s_eye[eye].fbo;
    std::vector<unsigned char> px((size_t)s_eyeW * s_eyeH * 4);
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, fb);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, s_eyeW, s_eyeH, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, s_eyeW, s_eyeH, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!surf)
    {
        return false;
    }
    for (int y = 0; y < s_eyeH; y++)
    {
        unsigned char* row = (unsigned char*)surf->pixels + y * surf->pitch;
        memcpy(row, &px[(size_t)(s_eyeH - 1 - y) * s_eyeW * 4], (size_t)s_eyeW * 4);
        for (int x = 0; x < s_eyeW; x++)
        {
            row[x * 4 + 3] = 255;
        }
    }
    bool ok = SDL_SaveBMP(surf, path) == 0;
    SDL_FreeSurface(surf);
    return ok;
}

// Saves the HUD buffer (debug: PC_VRHUDSHOT).
bool gpu_vr_save_hud(const char* path)
{
    if (!s_hud.fbo)
    {
        return false;
    }
    std::vector<unsigned char> px((size_t)s_hud.w * s_hud.h * 4);
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, s_hud.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, s_hud.w, s_hud.h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, s_hud.w, s_hud.h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!surf)
    {
        return false;
    }
    for (int y = 0; y < s_hud.h; y++)
    {
        memcpy((unsigned char*)surf->pixels + y * surf->pitch, &px[(size_t)(s_hud.h - 1 - y) * s_hud.w * 4], (size_t)s_hud.w * 4);
    }
    bool ok = SDL_SaveBMP(surf, path) == 0;
    SDL_FreeSurface(surf);
    return ok;
}

// VR present: the desktop window shows black (or the left eye with
// vr.mirror = 1, own eye buffers only), and the next frame's HUD starts clear.
static void vr_present_window()
{
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, window_fbo());
    maybe_screenshot(); // PC_SHOT in VR: the HUD buffer
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, 0);
    glViewport(0, 0, s_winW, s_winH);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (s_vrMirror && s_eye[0].fbo && !s_eyeExt[0].ext && p_glBlitFramebuffer)
    {
        int w = s_winW, h = s_winW * s_eyeH / (s_eyeW ? s_eyeW : 1);
        if (h > s_winH)
        {
            h = s_winH, w = s_winH * s_eyeW / (s_eyeH ? s_eyeH : 1);
        }
        p_glBindFramebuffer(0x8CA8, s_eye[0].fbo);
        p_glBindFramebuffer(0x8CA9, 0);
        p_glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, (s_winW - w) / 2, (s_winH - h) / 2, (s_winW + w) / 2, (s_winH + h) / 2,
                            GL_COLOR_BUFFER_BIT, GL_LINEAR);
        p_glBindFramebuffer(PC_GL_FRAMEBUFFER, 0);
    }
    SDL_GL_SwapWindow(s_window);
    GLuint hud = window_fbo();
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, hud);
    glViewport(0, 0, s_hud.w, s_hud.h);
    glClearColor(0, 0, 0, 0);
    glDepthMask(GL_TRUE);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    p_glBindFramebuffer(PC_GL_FRAMEBUFFER, cur_fbo());
    set_viewport();
}
