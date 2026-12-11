// Graphics backend for the shared RenderWare renderer (rw_render.cpp).
// gpu_gl.cpp implements it with OpenGL (PC); n3ds/src/gpu_c3d.cpp with citro3d.
//
// Conventions: matrices are column-major (OpenGL style) and describe an upright
// image (row 0 at the top for 2D, +Y up in clip space). A backend whose render
// targets are stored upside down flips them itself, cull mode included.
//
// CONTRACT FROZEN (Wave 0, Quest port): the 36 gpu_* functions below are the
// interface every backend implements (gpu_gl.cpp on PC, gpu_gles3.cpp on
// Quest, shard s5). Do not add, remove or change their signatures outside the
// orchestrator; new capabilities go in the optional hooks at the end.
#ifndef PC_GPU_H
#define PC_GPU_H

#include "rw_internal.h"

// RenderWare state values used by the renderer.
enum
{
    PC_BLEND_SRCALPHA = 5,
    PC_BLEND_INVSRCALPHA = 6,
    PC_ALPHA_GREATER = 5,
    PC_ALPHA_ALWAYS = 8,
    PC_CULL_NONE = 1,
    PC_CULL_BACK = 2,
    PC_CULL_FRONT = 3,
};

enum GpuPrim
{
    PRIM_TRIANGLES,
    PRIM_TRISTRIP,
    PRIM_TRIFAN,
    PRIM_LINES,
    PRIM_LINESTRIP,
    PRIM_POINTS,
};

// Fixed-function state of one draw, already resolved from RenderWare's rules.
struct GpuState
{
    bool zTest, zWrite;
    bool blend;
    int srcBlend, dstBlend;   // RenderWare blend values (1 zero ... 11 src alpha sat)
    int alphaFunc, alphaRef;  // RenderWare alpha test (1 never ... 8 always), ref 0-255
    int cull;                 // PC_CULL_*
    bool colorWrite, alphaWrite;
    bool fog;
    RwRGBA fogColor;
    float fogStart, fogEnd;   // camera-space depth
    PcRaster* tex;            // NULL: untextured
    int filter, addrU, addrV; // rwFILTER*, rwTEXTUREADDRESS* values
    // Vertex colours become clamp(colour + addColor) * matColor (alpha: times
    // matColor's only); addColor black and matColor white leave them as they are.
    RwRGBA addColor, matColor;
};

// Vertex arrays of one draw. Strides are in bytes.
struct GpuVerts
{
    const float* pos;
    int posStride;
    int posSize;           // 2 (screen pixels) or 3
    const RwRGBA* col;     // NULL: constCol for every vertex
    int colStride;
    RwRGBA constCol;
    const float* uv;       // NULL: no texture coordinates
    int uvStride;
    int count;
    // Non-NULL: these arrays never change for this key (a world sector or an
    // unskinned geometry), so the backend may keep a converted copy until
    // gpu_forget(key).
    const void* cacheKey;
    // Non-NULL: the arrays keep their contents for every draw with this key
    // until gpu_dynamic_changed() (the meshes of one model), so a draw with the
    // same key and arrays may reuse the previous draw's converted vertices.
    const void* reuseKey;
};

bool gpu_open();
void gpu_close();
bool gpu_ready();

// Where draws go: a camera texture raster, or NULL for the screen (the game's
// 640x480 area). Creating a raster's render target sets its isTarget flag.
void gpu_set_target(PcRaster* target);
PcRaster* gpu_target();

// A second screen (the 3DS bottom screen) for the HUD: while it is selected,
// screen draws (no target) go to it, with the same 640x480 space. Each frame
// starts on the main screen.
bool gpu_second_screen();
void gpu_select_screen(int screen); // 0 main, 1 second

// How much wider than 4:3 draws are on the screen now selected (1: 4:3),
// toScreen false meaning a render target: the 3D view widens by it; 2D, made
// for 4:3, stays 4:3 in the middle.
float gpu_widen(bool toScreen);
// Whether the screen's game area may be wider than 4:3 now (in play; the
// title and menus are made for 4:3).
void gpu_set_wide(bool on);

void gpu_set_projection(const float* m);
void gpu_set_modelview(const float* m);

// Clears a target (NULL: the whole screen) without changing the current one.
// colour NULL: depth only.
void gpu_clear(PcRaster* target, const RwRGBA* colour, bool depth);

// Uploads a texture raster if its pixels changed (sets hasAlpha).
void gpu_prepare_texture(PcRaster* r);
void gpu_raster_free(PcRaster* r);

// Drops anything cached for a cacheKey (its geometry is being destroyed).
void gpu_forget(const void* key);

// Arrays passed with a reuseKey were rewritten: no reuse past this point.
void gpu_dynamic_changed();

// Skinning on the GPU (gpu_skinning() says whether the backend has it): the
// bind-pose arrays stay cached under v.cacheKey like static geometry, with each
// vertex's four bone indices and weights; bones are the pose's skin matrices
// (bind pose to object space), one per bone. v.col NULL means white.
struct GpuSkin
{
    const RwUInt8* indices; // 4 per vertex
    const float* weights;   // 4 per vertex
    const RwMatrix* bones;
    int numBones;
};
bool gpu_skinning();
void gpu_draw_skinned(const GpuState& s, const GpuVerts& v, const GpuSkin& skin, GpuPrim prim, const RwUInt16* idx,
                      int nidx);

// idx NULL: v.count vertices in order.
void gpu_draw(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx);

// Debug overlay: switches to a pixel space over the whole screen and returns
// the size of one font pixel. Draws after it use that space until the next
// gpu_set_target.
int gpu_overlay_begin(int* width, int* height);

void gpu_present();

// Shows one movie frame (RGBA) in the 4:3 game area and presents it.
void gpu_fmv_frame(const unsigned char* rgba, int w, int h);

// ---------------------------------------------------------------- VR (pc/src/vr.cpp)
// Recording: while on, the 3D draws of the main camera to the screen (between
// gpu_vr_segment_begin and _end, outside gpu_vr_pause) are kept for the frame:
// state, modelview, and their vertex arrays (copied, except cacheKey arrays,
// which stay valid until gpu_forget). mirror false: they are not drawn to the
// window as well.
void gpu_vr_set_recording(bool on, bool mirror);
void gpu_vr_segment_begin(const float* view, const float* proj);
void gpu_vr_segment_end();
void gpu_vr_pause(bool on);
struct GpuVrStats
{
    int segments, draws, owned; // owned: draws whose arrays were copied
    size_t bytes;
    double captureSec;          // time spent recording this frame
    int live;                   // draws that went to the HUD buffer
    float screenFade[4];        // the game's full-screen fade (rgb, alpha) caught this frame
    float nearZ, farZ;          // depth range of the first recorded view (game units), 0 when none
};
void gpu_vr_stats(GpuVrStats* st);
// Forgets the recorded frame (after its last replay).
void gpu_vr_frame_reset();
// Eye render targets (colour texture + depth, optional MSAA); false without FBOs.
bool gpu_vr_eye_targets(int w, int h, int msaa);
// Replays the recorded frame into one eye: each draw's modelview becomes
// eyeView * inverse(segment view) * modelview, the projection the eye's
// asymmetric frustum (tangents left, right, up, down) with the segment's depth range.
// fx: what else goes into the eye (layers composited by the game until the
// runtime library has its own quad layers); NULL: the world only.
struct GpuVrQuad
{
    bool on;
    float c[3], r[3], u[3]; // centre, half width and half height vectors (seated space, meters)
    float alpha;
};
struct GpuVrEyeFx
{
    bool world;                  // replay the recorded frame
    bool room;                   // theater: the calm room with the HUD buffer as its screen
    float xrView[16];            // seated space -> this eye (GL, -Z forward, meters)
    float xrProj[16];            // this eye's GL projection (meters)
    GpuVrQuad hud;               // the HUD buffer as a quad layer (premultiplied)
    GpuVrQuad screen;            // the theater screen
    float dim;                   // black over the world, under the HUD (pause)
    float fade[4];               // colour over everything; fade[3] = amount
    float brightness;            // graphics.brightness
    unsigned int extColor, extDepth; // the runtime's eye images (GL names); 0: own buffers
};
void gpu_vr_render_eye(int eye, const float* eyeView, const float* tans, const GpuVrEyeFx* fx);
void gpu_vr_finish();
void gpu_vr_set_finish(int mode); // 0 glFlush, 1 glFinish, 2 none
unsigned int gpu_vr_hud_texture(); // GL name of the HUD buffer (0: none)
bool gpu_vr_save_eye(int eye, const char* bmpPath);
bool gpu_vr_save_hud(const char* bmpPath);
// Theater mode: the game's 3D is drawn live into the HUD buffer (the flat
// picture for the screen) instead of being recorded.
void gpu_vr_set_live(bool on);
void gpu_vr_hud_size(int* w, int* h);

// Shared helper for backends: scans a raster's pixels for alpha < 255.
void pc_raster_scan_alpha(PcRaster* r);

// ---- Optional stereo / multiview hooks (Wave 0 contract) ----------------
// Weak declarations: a backend may implement them (gpu_gles3.cpp with
// GL_OVR_multiview2); gpu_gl.cpp does not. Callers must test the symbol first,
// e.g. `if (gpu_mv_supported && gpu_mv_supported()) ...`.
#if defined(__GNUC__) || defined(__clang__)
#define PC_GPU_OPTIONAL __attribute__((weak))
#else
#define PC_GPU_OPTIONAL
#endif
// True when the backend can render both eyes in one pass (multiview).
bool gpu_mv_supported() PC_GPU_OPTIONAL;
// Bind a 2-layer colour/depth array (runtime swapchain images, GL names) as the
// target for the following draws; 0 names: backend-owned arrays of w x h.
bool gpu_mv_begin(unsigned int colorArray, unsigned int depthArray, int w, int h, int msaa) PC_GPU_OPTIONAL;
// Per-eye view and projection (column-major, 2 x 16 floats each) for the pass.
void gpu_mv_set_views(const float* views2, const float* projs2) PC_GPU_OPTIONAL;
void gpu_mv_end() PC_GPU_OPTIONAL;

#endif
