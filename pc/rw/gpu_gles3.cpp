// OpenGL ES 3.2 graphics backend for the Quest port (shard s5_gles3_renderer), see gpu.h.
//
// The same renderer as gpu_gl.cpp (fixed-function OpenGL 2.1 on PC) for OpenGL ES
// 3.2 (3.0 is enough): an "uber" shader (pc/rw/shaders/gles3_shaders.inc) does
// what the fixed-function pipeline did (MODULATE texturing, the material colour,
// linear fog, the alpha test), vertex arrays go through buffer objects (a
// streaming ring, buffers cached per gpu.h cacheKey, the VR frame's arena),
// and every GL state change goes through a mirror of the context so only real
// changes reach the driver. Built only with PC_GPU_GLES3 (pc/CMakeLists.txt:
// default on Android); the PC build keeps gpu_gl.cpp.
//
// Quest 3 (Adreno 740, tile-based): eye MSAA uses GL_EXT_multisampled_render_to_texture
// (resolve on tile store, no blit; GL_EXT_multisampled_render_to_texture2 for the
// runtime's depth image), with renderbuffers + glBlitFramebuffer as the fallback;
// transient attachments are glInvalidateFramebuffer'd; one FBO per runtime
// swapchain image. The optional gpu_mv_* hooks render both eyes in one pass with
// GL_OVR_multiview2 (+ glFramebufferTextureMultisampleMultiviewOVR for MSAA), on
// questvr's ARRAY eye layout (qvr_android.h: qvr_acquire_views gives a 2-layer
// GL_TEXTURE_2D_ARRAY colour + depth, layer 0 left, 1 right, msaa_render_samples).
//
// Every GL entry point is loaded at run time (SDL_GL_GetProcAddress, which is
// eglGetProcAddress on Android), so the file needs no GL headers and builds the
// same with the NDK and with MinGW (PC_GPU_GLES3=ON on x86/x64 for testing).
#if defined(PC_GPU_GLES3)
#include "gpu.h"
#include "pc_platform.h"
#include "pc_vr.h"

#include <SDL.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unordered_map>
#include <vector>

#include "shaders/gles3_shaders.inc"

// ---------------------------------------------------------------- GL ES loader
#if defined(_WIN32)
#define PCGL_APIENTRY __stdcall
#else
#define PCGL_APIENTRY
#endif

namespace pcgl
{
typedef unsigned int GLenum;
typedef unsigned int GLbitfield;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef float GLfloat;
typedef char GLchar;
typedef ptrdiff_t GLintptr;
typedef ptrdiff_t GLsizeiptr;

enum : GLenum
{
    GL_NO_ERROR = 0,
    GL_FALSE = 0,
    GL_TRUE = 1,
    GL_POINTS = 0x0000,
    GL_LINES = 0x0001,
    GL_LINE_STRIP = 0x0003,
    GL_TRIANGLES = 0x0004,
    GL_TRIANGLE_STRIP = 0x0005,
    GL_TRIANGLE_FAN = 0x0006,
    GL_DEPTH_BUFFER_BIT = 0x00000100,
    GL_STENCIL_BUFFER_BIT = 0x00000400,
    GL_COLOR_BUFFER_BIT = 0x00004000,
    GL_ZERO = 0,
    GL_ONE = 1,
    GL_SRC_COLOR = 0x0300,
    GL_ONE_MINUS_SRC_COLOR = 0x0301,
    GL_SRC_ALPHA = 0x0302,
    GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    GL_DST_ALPHA = 0x0304,
    GL_ONE_MINUS_DST_ALPHA = 0x0305,
    GL_DST_COLOR = 0x0306,
    GL_ONE_MINUS_DST_COLOR = 0x0307,
    GL_SRC_ALPHA_SATURATE = 0x0308,
    GL_LEQUAL = 0x0203,
    GL_FRONT = 0x0404,
    GL_BACK = 0x0405,
    GL_CULL_FACE = 0x0B44,
    GL_DEPTH_TEST = 0x0B71,
    GL_BLEND = 0x0BE2,
    GL_SCISSOR_TEST = 0x0C11,
    GL_UNPACK_ALIGNMENT = 0x0CF5,
    GL_PACK_ALIGNMENT = 0x0D05,
    GL_MAX_TEXTURE_SIZE = 0x0D33,
    GL_MAX_VIEWPORT_DIMS = 0x0D3A,
    GL_TEXTURE_2D = 0x0DE1,
    GL_TEXTURE_INTERNAL_FORMAT = 0x1003,
    GL_UNSIGNED_BYTE = 0x1401,
    GL_UNSIGNED_SHORT = 0x1403,
    GL_UNSIGNED_INT = 0x1405,
    GL_FLOAT = 0x1406,
    GL_COLOR = 0x1800,
    GL_DEPTH = 0x1801,
    GL_STENCIL = 0x1802,
    GL_DEPTH_COMPONENT = 0x1902,
    GL_RGBA = 0x1908,
    GL_VENDOR = 0x1F00,
    GL_RENDERER = 0x1F01,
    GL_VERSION = 0x1F02,
    GL_EXTENSIONS = 0x1F03,
    GL_NEAREST = 0x2600,
    GL_LINEAR = 0x2601,
    GL_NEAREST_MIPMAP_NEAREST = 0x2700,
    GL_LINEAR_MIPMAP_NEAREST = 0x2701,
    GL_NEAREST_MIPMAP_LINEAR = 0x2702,
    GL_LINEAR_MIPMAP_LINEAR = 0x2703,
    GL_TEXTURE_MAG_FILTER = 0x2800,
    GL_TEXTURE_MIN_FILTER = 0x2801,
    GL_TEXTURE_WRAP_S = 0x2802,
    GL_TEXTURE_WRAP_T = 0x2803,
    GL_REPEAT = 0x2901,
    GL_RGBA8 = 0x8058,
    GL_TEXTURE_BINDING_2D = 0x8069,
    GL_CLAMP_TO_EDGE = 0x812F,
    GL_DEPTH_COMPONENT16 = 0x81A5,
    GL_DEPTH_COMPONENT24 = 0x81A6,
    GL_DEPTH_STENCIL_ATTACHMENT = 0x821A,
    GL_MAJOR_VERSION = 0x821B,
    GL_MINOR_VERSION = 0x821C,
    GL_NUM_EXTENSIONS = 0x821D,
    GL_MIRRORED_REPEAT = 0x8370,
    GL_TEXTURE0 = 0x84C0,
    GL_DEPTH_STENCIL = 0x84F9,
    GL_UNSIGNED_INT_24_8 = 0x84FA,
    GL_TEXTURE_MAX_ANISOTROPY_EXT = 0x84FE,
    GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT = 0x84FF,
    GL_DEPTH24_STENCIL8 = 0x88F0,
    GL_ARRAY_BUFFER = 0x8892,
    GL_ELEMENT_ARRAY_BUFFER = 0x8893,
    GL_STREAM_DRAW = 0x88E0,
    GL_STATIC_DRAW = 0x88E4,
    GL_DYNAMIC_DRAW = 0x88E8,
    GL_UNIFORM_BUFFER = 0x8A11,
    GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT = 0x8A34,
    GL_FRAGMENT_SHADER = 0x8B30,
    GL_VERTEX_SHADER = 0x8B31,
    GL_COMPILE_STATUS = 0x8B81,
    GL_LINK_STATUS = 0x8B82,
    GL_INFO_LOG_LENGTH = 0x8B84,
    GL_TEXTURE_2D_ARRAY = 0x8C1A,
    GL_READ_FRAMEBUFFER = 0x8CA8,
    GL_DRAW_FRAMEBUFFER = 0x8CA9,
    GL_DEPTH_COMPONENT32F = 0x8CAC,
    GL_DEPTH32F_STENCIL8 = 0x8CAD,
    GL_FRAMEBUFFER_COMPLETE = 0x8CD5,
    GL_COLOR_ATTACHMENT0 = 0x8CE0,
    GL_DEPTH_ATTACHMENT = 0x8D00,
    GL_STENCIL_ATTACHMENT = 0x8D20,
    GL_FRAMEBUFFER = 0x8D40,
    GL_RENDERBUFFER = 0x8D41,
    GL_MAX_SAMPLES = 0x8D57,
    GL_MAX_VIEWS_OVR = 0x9631,
};
enum : GLbitfield
{
    GL_MAP_WRITE_BIT = 0x0002,
    GL_MAP_INVALIDATE_RANGE_BIT = 0x0004,
    GL_MAP_UNSYNCHRONIZED_BIT = 0x0020,
};
static const GLuint GL_INVALID_INDEX = 0xFFFFFFFFu;

// Core OpenGL ES 3.0 entry points (all required).
#define PCGL_CORE(X)                                                                                                   \
    X(void, glActiveTexture, (GLenum))                                                                                 \
    X(void, glAttachShader, (GLuint, GLuint))                                                                          \
    X(void, glBindBuffer, (GLenum, GLuint))                                                                            \
    X(void, glBindBufferRange, (GLenum, GLuint, GLuint, GLintptr, GLsizeiptr))                                         \
    X(void, glBindFramebuffer, (GLenum, GLuint))                                                                       \
    X(void, glBindRenderbuffer, (GLenum, GLuint))                                                                      \
    X(void, glBindTexture, (GLenum, GLuint))                                                                           \
    X(void, glBindVertexArray, (GLuint))                                                                               \
    X(void, glBlendFuncSeparate, (GLenum, GLenum, GLenum, GLenum))                                                     \
    X(void, glBlitFramebuffer, (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))           \
    X(void, glBufferData, (GLenum, GLsizeiptr, const void*, GLenum))                                                   \
    X(void, glBufferSubData, (GLenum, GLintptr, GLsizeiptr, const void*))                                              \
    X(GLenum, glCheckFramebufferStatus, (GLenum))                                                                      \
    X(void, glClear, (GLbitfield))                                                                                     \
    X(void, glClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                                                        \
    X(void, glColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                                                 \
    X(void, glCompileShader, (GLuint))                                                                                 \
    X(GLuint, glCreateProgram, (void))                                                                                 \
    X(GLuint, glCreateShader, (GLenum))                                                                                \
    X(void, glCullFace, (GLenum))                                                                                      \
    X(void, glDeleteBuffers, (GLsizei, const GLuint*))                                                                 \
    X(void, glDeleteFramebuffers, (GLsizei, const GLuint*))                                                            \
    X(void, glDeleteProgram, (GLuint))                                                                                 \
    X(void, glDeleteRenderbuffers, (GLsizei, const GLuint*))                                                           \
    X(void, glDeleteShader, (GLuint))                                                                                  \
    X(void, glDeleteTextures, (GLsizei, const GLuint*))                                                                \
    X(void, glDeleteVertexArrays, (GLsizei, const GLuint*))                                                            \
    X(void, glDepthFunc, (GLenum))                                                                                     \
    X(void, glDepthMask, (GLboolean))                                                                                  \
    X(void, glDisable, (GLenum))                                                                                       \
    X(void, glDisableVertexAttribArray, (GLuint))                                                                      \
    X(void, glDrawArrays, (GLenum, GLint, GLsizei))                                                                    \
    X(void, glDrawElements, (GLenum, GLsizei, GLenum, const void*))                                                    \
    X(void, glEnable, (GLenum))                                                                                        \
    X(void, glEnableVertexAttribArray, (GLuint))                                                                       \
    X(void, glFinish, (void))                                                                                          \
    X(void, glFlush, (void))                                                                                           \
    X(void, glFramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                                               \
    X(void, glFramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                                           \
    X(void, glFramebufferTextureLayer, (GLenum, GLenum, GLuint, GLint, GLint))                                         \
    X(void, glGenBuffers, (GLsizei, GLuint*))                                                                          \
    X(void, glGenFramebuffers, (GLsizei, GLuint*))                                                                     \
    X(void, glGenRenderbuffers, (GLsizei, GLuint*))                                                                    \
    X(void, glGenTextures, (GLsizei, GLuint*))                                                                         \
    X(void, glGenVertexArrays, (GLsizei, GLuint*))                                                                     \
    X(void, glGenerateMipmap, (GLenum))                                                                                \
    X(GLenum, glGetError, (void))                                                                                      \
    X(void, glGetFloatv, (GLenum, GLfloat*))                                                                           \
    X(void, glGetIntegerv, (GLenum, GLint*))                                                                           \
    X(void, glGetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                                 \
    X(void, glGetProgramiv, (GLuint, GLenum, GLint*))                                                                  \
    X(void, glGetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                                                  \
    X(void, glGetShaderiv, (GLuint, GLenum, GLint*))                                                                   \
    X(const GLubyte*, glGetString, (GLenum))                                                                           \
    X(GLuint, glGetUniformBlockIndex, (GLuint, const GLchar*))                                                         \
    X(GLint, glGetUniformLocation, (GLuint, const GLchar*))                                                            \
    X(void, glInvalidateFramebuffer, (GLenum, GLsizei, const GLenum*))                                                 \
    X(void, glLinkProgram, (GLuint))                                                                                   \
    X(void*, glMapBufferRange, (GLenum, GLintptr, GLsizeiptr, GLbitfield))                                             \
    X(void, glPixelStorei, (GLenum, GLint))                                                                            \
    X(void, glReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))                                     \
    X(void, glRenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                                                 \
    X(void, glRenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))                             \
    X(void, glScissor, (GLint, GLint, GLsizei, GLsizei))                                                               \
    X(void, glShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))                                     \
    X(void, glTexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))                \
    X(void, glTexParameterf, (GLenum, GLenum, GLfloat))                                                                \
    X(void, glTexParameteri, (GLenum, GLenum, GLint))                                                                  \
    X(void, glTexStorage3D, (GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei))                                      \
    X(void, glTexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*))             \
    X(void, glUniform1f, (GLint, GLfloat))                                                                             \
    X(void, glUniform1i, (GLint, GLint))                                                                               \
    X(void, glUniform2f, (GLint, GLfloat, GLfloat))                                                                    \
    X(void, glUniform3f, (GLint, GLfloat, GLfloat, GLfloat))                                                           \
    X(void, glUniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat))                                                  \
    X(void, glUniformBlockBinding, (GLuint, GLuint, GLuint))                                                           \
    X(void, glUniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*))                                           \
    X(GLboolean, glUnmapBuffer, (GLenum))                                                                              \
    X(void, glUseProgram, (GLuint))                                                                                    \
    X(void, glVertexAttrib4f, (GLuint, GLfloat, GLfloat, GLfloat, GLfloat))                                            \
    X(void, glVertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*))                           \
    X(void, glViewport, (GLint, GLint, GLsizei, GLsizei))

// Optional: ES 3.1 core and extensions (NULL when absent).
#define PCGL_OPTIONAL(X)                                                                                               \
    X(void, glGetTexLevelParameteriv, (GLenum, GLint, GLenum, GLint*))                                                 \
    X(void, glFramebufferTexture2DMultisampleEXT, (GLenum, GLenum, GLenum, GLuint, GLint, GLsizei))                    \
    X(void, glRenderbufferStorageMultisampleEXT, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))                          \
    X(void, glFramebufferTextureMultiviewOVR, (GLenum, GLenum, GLuint, GLint, GLint, GLsizei))                         \
    X(void, glFramebufferTextureMultisampleMultiviewOVR, (GLenum, GLenum, GLuint, GLint, GLsizei, GLint, GLsizei))

#define PCGL_DECLARE(ret, name, args)                                                                                  \
    typedef ret(PCGL_APIENTRY* PFN_##name) args;                                                                       \
    static PFN_##name name;
PCGL_CORE(PCGL_DECLARE)
PCGL_OPTIONAL(PCGL_DECLARE)
#undef PCGL_DECLARE

static bool load()
{
    bool ok = true;
#define PCGL_LOAD_CORE(ret, name, args)                                                                                \
    name = (PFN_##name)SDL_GL_GetProcAddress(#name);                                                                   \
    if (!name)                                                                                                         \
    {                                                                                                                  \
        pc_log("[gles3] missing %s", #name);                                                                           \
        ok = false;                                                                                                    \
    }
#define PCGL_LOAD_OPT(ret, name, args) name = (PFN_##name)SDL_GL_GetProcAddress(#name);
    PCGL_CORE(PCGL_LOAD_CORE)
    PCGL_OPTIONAL(PCGL_LOAD_OPT)
#undef PCGL_LOAD_CORE
#undef PCGL_LOAD_OPT
    return ok;
}
} // namespace pcgl
using namespace pcgl;

#ifndef PC_GLES3_MAX_BONES
#define PC_GLES3_MAX_BONES 128 // bones per skinned draw on the GPU (more: skinned on the CPU here)
#endif

// ---------------------------------------------------------------- globals
static SDL_Window* s_window;
static SDL_GLContext s_gl;
static int s_winW = 1280, s_winH = 960;
static int s_glMajor = 3, s_glMinor = 0;

// Extensions found at gpu_open.
static bool s_extAniso, s_extMsrtt, s_extMsrtt2, s_extMultiview, s_extMultiviewMs;
static GLint s_maxSamples = 1, s_uboAlign = 256;
static float s_maxAniso = 1.0f;

// GL objects behind a raster.
struct GlRaster
{
    GLuint tex, fbo, depthRb;
    GLint pMag, pMin, pS, pT; // last sampler parameters set (0: unknown)
    int w, h;                 // size of level 0 as allocated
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
static float s_mv[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
static const float kIdentity[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };

SDL_Window* pc_window() { return s_window; }

// Player settings (scooby.ini): the game area's shape in play (0: the
// window's), trilinear filtering and its anisotropy, GPU skinning.
static float s_aspect;
static bool s_wide;
static bool s_trilinear;
static float s_anisotropy;
static bool s_gpuSkin;

// VR state used before its section.
struct HudFb
{
    GLuint tex, depth, fbo;
    int w, h;
};
static HudFb s_hud;
static bool s_vrHudOn; // VR on: the window draws go to s_hud
static bool s_vrLive;  // theater: draw the 3D live into the HUD, record nothing
static RwRGBA s_vrClear = { 0, 0, 0, 255 };

// Multiview pass (gpu_mv_begin .. gpu_mv_end).
static bool s_mvActive;
static GLuint s_mvFbo;
static int s_mvW, s_mvH;
static bool s_mvDraw; // draws use the multiview programs (the pass's own draws, not a texture target)

// ---------------------------------------------------------------- GL state mirror
// Everything the renderer sets goes through these, so a draw sends only what
// differs from the GL state (the per-eye replay sends thousands of draws).
struct AttribPtr
{
    GLuint buf;
    GLint size;
    GLenum type;
    GLint norm;
    GLsizei stride;
    GLintptr off;
};
struct GlCache
{
    GLuint program, arrayBuf, elemBuf, uboBuf, tex, fbo;
    int blend, depthTest, depthMask, cull, scissor, cmask;
    GLenum cullFace, bs, bd, bsa, bda;
    GLint vp[4];
    int attrOn[5];
    AttribPtr attr[5];
    float cur[5][4];
    int curValid[5];
};
static GlCache C;
static GLuint s_vao;

// Forget what GL holds (after code we do not control, e.g. the VR runtime, may have changed it).
static void cache_reset()
{
    memset(&C, 0xFF, sizeof(C));
    for (int i = 0; i < 5; i++)
    {
        C.curValid[i] = 0;
    }
    if (s_vao)
    {
        glBindVertexArray(s_vao);
    }
}

static void st_cap(GLenum cap, int& cached, bool on)
{
    if (cached != (int)on)
    {
        if (on)
            glEnable(cap);
        else
            glDisable(cap);
        cached = on;
    }
}
static void st_blend(bool on) { st_cap(GL_BLEND, C.blend, on); }
static void st_depth_test(bool on) { st_cap(GL_DEPTH_TEST, C.depthTest, on); }
static void st_scissor(bool on) { st_cap(GL_SCISSOR_TEST, C.scissor, on); }
static void st_cull(bool on) { st_cap(GL_CULL_FACE, C.cull, on); }
static void st_cull_face(GLenum f)
{
    if (C.cullFace != f)
    {
        glCullFace(f);
        C.cullFace = f;
    }
}
static void st_depth_mask(bool on)
{
    if (C.depthMask != (int)on)
    {
        glDepthMask(on ? GL_TRUE : GL_FALSE);
        C.depthMask = on;
    }
}
static void st_color_mask(bool r, bool g, bool b, bool a)
{
    int m = (r ? 1 : 0) | (g ? 2 : 0) | (b ? 4 : 0) | (a ? 8 : 0);
    if (C.cmask != m)
    {
        glColorMask(r, g, b, a);
        C.cmask = m;
    }
}
static void st_blend_func(GLenum s, GLenum d, GLenum sa, GLenum da)
{
    if (C.bs != s || C.bd != d || C.bsa != sa || C.bda != da)
    {
        glBlendFuncSeparate(s, d, sa, da);
        C.bs = s, C.bd = d, C.bsa = sa, C.bda = da;
    }
}
static void st_viewport(GLint x, GLint y, GLsizei w, GLsizei h)
{
    if (C.vp[0] != x || C.vp[1] != y || C.vp[2] != w || C.vp[3] != h)
    {
        glViewport(x, y, w, h);
        C.vp[0] = x, C.vp[1] = y, C.vp[2] = w, C.vp[3] = h;
    }
}
static void st_program(GLuint p)
{
    if (C.program != p)
    {
        glUseProgram(p);
        C.program = p;
    }
}
static void st_buffer(GLenum target, GLuint b)
{
    GLuint* c = target == GL_ARRAY_BUFFER ? &C.arrayBuf : target == GL_ELEMENT_ARRAY_BUFFER ? &C.elemBuf : &C.uboBuf;
    if (*c != b)
    {
        glBindBuffer(target, b);
        *c = b;
    }
}
static void st_texture(GLuint t)
{
    if (C.tex != t)
    {
        glBindTexture(GL_TEXTURE_2D, t);
        C.tex = t;
    }
}
static void st_fbo(GLuint f)
{
    if (C.fbo != f)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, f);
        C.fbo = f;
    }
}
static void st_attrib(int i, GLuint buf, GLint size, GLenum type, bool norm, GLsizei stride, GLintptr off)
{
    if (C.attrOn[i] != 1)
    {
        glEnableVertexAttribArray((GLuint)i);
        C.attrOn[i] = 1;
    }
    AttribPtr& a = C.attr[i];
    if (a.buf != buf || a.size != size || a.type != type || a.norm != (GLint)norm || a.stride != stride || a.off != off)
    {
        st_buffer(GL_ARRAY_BUFFER, buf);
        glVertexAttribPointer((GLuint)i, size, type, norm ? GL_TRUE : GL_FALSE, stride, (const void*)off);
        a.buf = buf, a.size = size, a.type = type, a.norm = norm, a.stride = stride, a.off = off;
    }
}
static void st_attrib_off(int i)
{
    if (C.attrOn[i] != 0)
    {
        glDisableVertexAttribArray((GLuint)i);
        C.attrOn[i] = 0;
    }
}
static void st_attrib_const(int i, float x, float y, float z, float w)
{
    st_attrib_off(i);
    float* c = C.cur[i];
    if (!C.curValid[i] || c[0] != x || c[1] != y || c[2] != z || c[3] != w)
    {
        glVertexAttrib4f((GLuint)i, x, y, z, w);
        c[0] = x, c[1] = y, c[2] = z, c[3] = w;
        C.curValid[i] = 1;
    }
}
// A buffer is being deleted: GL unbinds it everywhere, so must the mirror.
static void forget_buffer(GLuint b)
{
    if (C.arrayBuf == b)
        C.arrayBuf = ~0u;
    if (C.elemBuf == b)
        C.elemBuf = ~0u;
    if (C.uboBuf == b)
        C.uboBuf = ~0u;
    for (int i = 0; i < 5; i++)
    {
        if (C.attr[i].buf == b)
            C.attr[i].buf = ~0u;
    }
}
static void delete_buffer(GLuint& b)
{
    if (b)
    {
        forget_buffer(b);
        glDeleteBuffers(1, &b);
        b = 0;
    }
}
static void delete_texture(GLuint& t)
{
    if (t)
    {
        if (C.tex == t)
            C.tex = ~0u;
        glDeleteTextures(1, &t);
        t = 0;
    }
}
static void delete_fbo(GLuint& f)
{
    if (f)
    {
        if (C.fbo == f)
            C.fbo = ~0u;
        glDeleteFramebuffers(1, &f);
        f = 0;
    }
}
static void delete_rb(GLuint& r)
{
    if (r)
    {
        glDeleteRenderbuffers(1, &r);
        r = 0;
    }
}
// Tells a tiler it need not write these attachments of the bound framebuffer back to memory.
static void invalidate(bool color, bool depth)
{
    GLenum att[3];
    int n = 0;
    bool def = C.fbo == 0;
    if (color)
        att[n++] = def ? GL_COLOR : GL_COLOR_ATTACHMENT0;
    if (depth)
    {
        att[n++] = def ? GL_DEPTH : GL_DEPTH_ATTACHMENT;
        att[n++] = def ? GL_STENCIL : GL_STENCIL_ATTACHMENT;
    }
    if (n)
        glInvalidateFramebuffer(GL_FRAMEBUFFER, n, att);
}

// ---------------------------------------------------------------- matrices
// What the shaders get ("pipeline" matrices): the game's projection (flipped
// for render targets) and modelview, or the VR replay's per eye/view ones.
static float s_pProj[16], s_pMv[16], s_pProjs[32], s_pViews[32];
static unsigned s_projSer = 1, s_mvSer = 1, s_viewSer = 1;

static void pipe_proj(const float* m)
{
    if (memcmp(s_pProj, m, sizeof(s_pProj)) != 0)
    {
        memcpy(s_pProj, m, sizeof(s_pProj));
        s_projSer++;
    }
}
static void pipe_mv(const float* m)
{
    if (memcmp(s_pMv, m, sizeof(s_pMv)) != 0)
    {
        memcpy(s_pMv, m, sizeof(s_pMv));
        s_mvSer++;
    }
}
static void pipe_views(const float* projs2, const float* views2)
{
    if (memcmp(s_pProjs, projs2, sizeof(s_pProjs)) != 0 || memcmp(s_pViews, views2, sizeof(s_pViews)) != 0)
    {
        memcpy(s_pProjs, projs2, sizeof(s_pProjs));
        memcpy(s_pViews, views2, sizeof(s_pViews));
        s_viewSer++;
    }
}

static void mul16(const float* a, const float* b, float* o)
{
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            o[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
}

static void inverse_affine(const float* m, float* o)
{
    // General 3x3 inverse (the view may hold the X flip) plus translation.
    float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    float A = e * i - f * h, B = -(d * i - f * g), Cc = d * h - e * g;
    float det = a * A + b * B + c * Cc;
    float k = det != 0 ? 1.0f / det : 0.0f;
    float r[9] = { A * k,  -(b * i - c * h) * k, (b * f - c * e) * k,  B * k, (a * i - c * g) * k,
                   -(a * f - c * d) * k, Cc * k, -(a * h - b * g) * k, (a * e - b * d) * k };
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

// ---------------------------------------------------------------- shader programs
enum
{
    PB_TEX = 1,
    PB_FOG = 2,
    PB_ATEST = 4,
    PB_SKIN = 8,
    PB_MV = 16,
    PB_COUNT = 32
};
struct Program
{
    GLuint prog;
    bool tried;
    GLint uProj, uProjs, uViews, uMv, uAdd, uMat, uFog, uFogColor, uAlphaFunc, uAlphaRef;
    unsigned projSer, mvSer, viewSer;
    uint32_t add, mat, fogColor;
    float fog[2];
    int af;
    float ar;
};
static Program s_progs[PB_COUNT];

static GLuint compile_shader(GLenum type, const char* head, const char* body, unsigned bits)
{
    GLuint sh = glCreateShader(type);
    const GLchar* src[2] = { head, body };
    glShaderSource(sh, 2, src, NULL);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok)
    {
        char log[2048];
        GLsizei n = 0;
        glGetShaderInfoLog(sh, sizeof(log), &n, log);
        pc_log("[gles3] %s shader (variant %u) failed: %.*s", type == GL_VERTEX_SHADER ? "vertex" : "fragment", bits, (int)n,
               log);
        glDeleteShader(sh);
        return 0;
    }
    return sh;
}

static Program* program(unsigned bits)
{
    Program& p = s_progs[bits];
    if (p.tried)
    {
        return p.prog ? &p : NULL;
    }
    p.tried = true;
    char head[512];
    snprintf(head, sizeof(head), "#version %s\n%s%s%s%s%s#define PC_MAX_BONES %d\n",
             (s_glMajor > 3 || s_glMinor >= 2) ? "320 es" : "300 es", (bits & PB_TEX) ? "#define PC_TEX 1\n" : "",
             (bits & PB_FOG) ? "#define PC_FOG 1\n" : "", (bits & PB_ATEST) ? "#define PC_ATEST 1\n" : "",
             (bits & PB_SKIN) ? "#define PC_SKIN 1\n" : "", (bits & PB_MV) ? "#define PC_MULTIVIEW 1\n" : "",
             PC_GLES3_MAX_BONES);
    GLuint vs = compile_shader(GL_VERTEX_SHADER, head, kPcGles3VS, bits);
    GLuint fs = vs ? compile_shader(GL_FRAGMENT_SHADER, head, kPcGles3FS, bits) : 0;
    if (!vs || !fs)
    {
        if (vs)
            glDeleteShader(vs);
        return NULL;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok)
    {
        char log[2048];
        GLsizei n = 0;
        glGetProgramInfoLog(prog, sizeof(log), &n, log);
        pc_log("[gles3] program (variant %u) failed to link: %.*s", bits, (int)n, log);
        glDeleteProgram(prog);
        return NULL;
    }
    memset(&p, 0, sizeof(p));
    p.tried = true;
    p.prog = prog;
    p.uProj = glGetUniformLocation(prog, "u_proj");
    p.uProjs = glGetUniformLocation(prog, "u_projs");
    p.uViews = glGetUniformLocation(prog, "u_views");
    p.uMv = glGetUniformLocation(prog, "u_mv");
    p.uAdd = glGetUniformLocation(prog, "u_add");
    p.uMat = glGetUniformLocation(prog, "u_mat");
    p.uFog = glGetUniformLocation(prog, "u_fog");
    p.uFogColor = glGetUniformLocation(prog, "u_fogColor");
    p.uAlphaFunc = glGetUniformLocation(prog, "u_alphaFunc");
    p.uAlphaRef = glGetUniformLocation(prog, "u_alphaRef");
    p.add = p.mat = p.fogColor = 0xFFFFFFFFu;
    p.add ^= 1; // impossible values: the first draw sets everything
    p.fog[0] = p.fog[1] = -1.0f;
    p.af = -1;
    p.ar = -1.0f;
    st_program(prog);
    GLint tex = glGetUniformLocation(prog, "u_tex");
    if (tex >= 0)
        glUniform1i(tex, 0);
    if (bits & PB_SKIN)
    {
        GLuint blk = glGetUniformBlockIndex(prog, "PcBones");
        if (blk != GL_INVALID_INDEX)
            glUniformBlockBinding(prog, blk, 0);
    }
    return &p;
}

static uint32_t pack_rgba(const RwRGBA& c) { return (uint32_t)c.red | (uint32_t)c.green << 8 | (uint32_t)c.blue << 16 | (uint32_t)c.alpha << 24; }

// Matrices, material colour, fog and alpha test of the draw (only what changed for this program).
static void set_uniforms(Program* p, const RwRGBA& add, const RwRGBA& mat, bool fog, const RwRGBA& fogColor, float fogStart,
                         float fogEnd, int alphaFunc, int alphaRef)
{
    if (p->uMv >= 0 && p->mvSer != s_mvSer)
    {
        glUniformMatrix4fv(p->uMv, 1, GL_FALSE, s_pMv);
        p->mvSer = s_mvSer;
    }
    if (p->uProj >= 0 && p->projSer != s_projSer)
    {
        glUniformMatrix4fv(p->uProj, 1, GL_FALSE, s_pProj);
        p->projSer = s_projSer;
    }
    if (p->uProjs >= 0 && p->viewSer != s_viewSer)
    {
        glUniformMatrix4fv(p->uProjs, 2, GL_FALSE, s_pProjs);
        glUniformMatrix4fv(p->uViews, 2, GL_FALSE, s_pViews);
        p->viewSer = s_viewSer;
    }
    uint32_t a = pack_rgba(add);
    if (p->add != a)
    {
        glUniform4f(p->uAdd, add.red / 255.0f, add.green / 255.0f, add.blue / 255.0f, 0.0f);
        p->add = a;
    }
    uint32_t m = pack_rgba(mat);
    if (p->mat != m)
    {
        glUniform4f(p->uMat, mat.red / 255.0f, mat.green / 255.0f, mat.blue / 255.0f, mat.alpha / 255.0f);
        p->mat = m;
    }
    if (fog && p->uFog >= 0)
    {
        float range = fogEnd - fogStart;
        float inv = fabsf(range) > 1e-6f ? 1.0f / range : 1e6f;
        if (p->fog[0] != fogEnd || p->fog[1] != inv)
        {
            glUniform2f(p->uFog, fogEnd, inv);
            p->fog[0] = fogEnd, p->fog[1] = inv;
        }
        uint32_t fc = pack_rgba(fogColor);
        if (p->fogColor != fc)
        {
            glUniform3f(p->uFogColor, fogColor.red / 255.0f, fogColor.green / 255.0f, fogColor.blue / 255.0f);
            p->fogColor = fc;
        }
    }
    if (p->uAlphaFunc >= 0)
    {
        float ref = (alphaRef < 0 ? 0 : alphaRef > 255 ? 255 : alphaRef) / 255.0f;
        if (p->af != alphaFunc)
        {
            glUniform1i(p->uAlphaFunc, alphaFunc);
            p->af = alphaFunc;
        }
        if (p->ar != ref)
        {
            glUniform1f(p->uAlphaRef, ref);
            p->ar = ref;
        }
    }
}

// ---------------------------------------------------------------- streaming rings
// Per-draw data goes into big buffers written front to back; when one is full
// it is orphaned (glBufferData NULL), so a write never waits for the GPU.
struct Ring
{
    GLenum target;
    GLuint buf;
    size_t cap, off;
    unsigned gen; // bumps on every orphan: offsets from before are gone
    bool alloc;
};
static Ring s_vring = { GL_ARRAY_BUFFER, 0, 8u << 20, 0, 1, false };
static Ring s_iring = { GL_ELEMENT_ARRAY_BUFFER, 0, 2u << 20, 0, 1, false };
static Ring s_uring = { GL_UNIFORM_BUFFER, 0, 1u << 20, 0, 1, false };
static std::vector<unsigned char> s_staging; // when glMapBufferRange fails
static bool s_mapFailed;

static void* ring_begin(Ring& r, size_t size, size_t align, GLintptr* off)
{
    if (!r.buf)
    {
        glGenBuffers(1, &r.buf);
    }
    st_buffer(r.target, r.buf);
    size_t o = (r.off + align - 1) / align * align;
    if (!r.alloc || o + size > r.cap)
    {
        while (size > r.cap)
        {
            r.cap *= 2;
        }
        glBufferData(r.target, (GLsizeiptr)r.cap, NULL, GL_STREAM_DRAW);
        r.alloc = true;
        r.gen++;
        o = 0;
    }
    r.off = o + size;
    *off = (GLintptr)o;
    void* p = NULL;
    if (!s_mapFailed && size)
    {
        p = glMapBufferRange(r.target, (GLintptr)o, (GLsizeiptr)size,
                             GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_UNSYNCHRONIZED_BIT);
        if (!p)
        {
            s_mapFailed = true;
            pc_log("[gles3] glMapBufferRange failed (0x%x); streaming with glBufferSubData", glGetError());
        }
    }
    if (!p)
    {
        if (s_staging.size() < size + 16)
            s_staging.resize(size + 16);
        p = s_staging.data();
    }
    return p;
}
static void ring_end(Ring& r, GLintptr off, size_t size)
{
    st_buffer(r.target, r.buf);
    if (s_mapFailed)
    {
        glBufferSubData(r.target, off, (GLsizeiptr)size, s_staging.data());
    }
    else if (size)
    {
        glUnmapBuffer(r.target);
    }
}

// ---------------------------------------------------------------- vertex sources
// Where a draw's arrays are in GL: one buffer, every array tightly packed or with its stride.
struct Bound
{
    GLuint vbo;
    GLintptr oPos, oCol, oUv, oBidx, oBw;
    GLsizei sPos, sCol, sUv;
    int posSize;
    bool col, uv, skin;
    GLuint ebo;
    GLintptr oIdx;
};

static size_t packed_size(const GpuVerts& v, const GpuSkin* sk)
{
    size_t n = (size_t)v.count;
    size_t s = n * v.posSize * sizeof(float);
    if (v.col)
        s += n * 4;
    if (v.uv)
        s += n * 8;
    if (sk)
        s += n * 4 + n * 16;
    return s;
}

// Packs the arrays at dst (offset base in its buffer), filling b's offsets.
static void pack_verts(unsigned char* dst, GLintptr base, const GpuVerts& v, const GpuSkin* sk, Bound& b)
{
    size_t n = (size_t)v.count, o = 0;
    const int ps = v.posSize * (int)sizeof(float);
    const int pstr = v.posStride ? v.posStride : ps;
    b.posSize = v.posSize;
    b.oPos = base, b.sPos = 0;
    if (pstr == ps)
    {
        memcpy(dst, v.pos, n * ps);
    }
    else
    {
        for (size_t i = 0; i < n; i++)
            memcpy(dst + i * ps, (const unsigned char*)v.pos + i * pstr, ps);
    }
    o += n * ps;
    b.col = v.col != NULL;
    if (v.col)
    {
        const int cstr = v.colStride ? v.colStride : 4;
        b.oCol = base + (GLintptr)o, b.sCol = 0;
        if (cstr == 4)
        {
            memcpy(dst + o, v.col, n * 4);
        }
        else
        {
            for (size_t i = 0; i < n; i++)
                memcpy(dst + o + i * 4, (const unsigned char*)v.col + i * cstr, 4);
        }
        o += n * 4;
    }
    b.uv = v.uv != NULL;
    if (v.uv)
    {
        const int ustr = v.uvStride ? v.uvStride : 8;
        b.oUv = base + (GLintptr)o, b.sUv = 0;
        if (ustr == 8)
        {
            memcpy(dst + o, v.uv, n * 8);
        }
        else
        {
            for (size_t i = 0; i < n; i++)
                memcpy(dst + o + i * 8, (const unsigned char*)v.uv + i * ustr, 8);
        }
        o += n * 8;
    }
    b.skin = sk != NULL;
    if (sk)
    {
        // Indices past the skeleton (the CPU path skips them) get weight 0.
        unsigned char* bi = dst + o;
        float* bw = (float*)(dst + o + n * 4);
        b.oBidx = base + (GLintptr)o;
        b.oBw = base + (GLintptr)(o + n * 4);
        for (size_t i = 0; i < n * 4; i++)
        {
            int idx = sk->indices[i];
            float w = sk->weights[i];
            bool ok = idx < sk->numBones && idx < PC_GLES3_MAX_BONES && w != 0.0f;
            bi[i] = (unsigned char)(ok ? idx : 0);
            bw[i] = ok ? w : 0.0f;
        }
        o += n * 20;
    }
}

// Static arrays (gpu.h cacheKey): one buffer per array set, kept until gpu_forget.
struct VEntry
{
    const void *pos, *col, *uv, *bidx, *bw;
    int posStride, colStride, uvStride, posSize, count, numBones;
    GLuint vbo;
    Bound b;
};
struct IEntry
{
    const void* idx;
    int n;
    GLuint ebo;
};
struct KeyCache
{
    std::vector<VEntry> v;
    std::vector<IEntry> i;
};
static std::unordered_map<const void*, KeyCache> s_cache;

static const Bound* static_verts(const GpuVerts& v, const GpuSkin* sk)
{
    KeyCache& kc = s_cache[v.cacheKey];
    const void* bidx = sk ? (const void*)sk->indices : NULL;
    const void* bw = sk ? (const void*)sk->weights : NULL;
    int nb = sk ? sk->numBones : 0;
    for (VEntry& e : kc.v)
    {
        if (e.pos == v.pos && e.col == v.col && e.uv == v.uv && e.bidx == bidx && e.bw == bw && e.posStride == v.posStride &&
            e.colStride == v.colStride && e.uvStride == v.uvStride && e.posSize == v.posSize && e.count == v.count &&
            e.numBones == nb)
        {
            return &e.b;
        }
    }
    VEntry e;
    memset(&e, 0, sizeof(e));
    e.pos = v.pos, e.col = v.col, e.uv = v.uv, e.bidx = bidx, e.bw = bw;
    e.posStride = v.posStride, e.colStride = v.colStride, e.uvStride = v.uvStride, e.posSize = v.posSize;
    e.count = v.count, e.numBones = nb;
    std::vector<unsigned char> tmp(packed_size(v, sk) + 4);
    pack_verts(tmp.data(), 0, v, sk, e.b);
    glGenBuffers(1, &e.vbo);
    st_buffer(GL_ARRAY_BUFFER, e.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)tmp.size(), tmp.data(), GL_STATIC_DRAW);
    e.b.vbo = e.vbo;
    kc.v.push_back(e);
    return &kc.v.back().b;
}

static GLuint static_indices(const void* key, const RwUInt16* idx, int n)
{
    KeyCache& kc = s_cache[key];
    for (const IEntry& e : kc.i)
    {
        if (e.idx == idx && e.n == n)
            return e.ebo;
    }
    IEntry e = { idx, n, 0 };
    glGenBuffers(1, &e.ebo);
    st_buffer(GL_ELEMENT_ARRAY_BUFFER, e.ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)n * 2, idx, GL_STATIC_DRAW);
    kc.i.push_back(e);
    return e.ebo;
}

void gpu_forget(const void* key)
{
    auto it = s_cache.find(key);
    if (it == s_cache.end())
        return;
    if (s_gl)
    {
        for (VEntry& e : it->second.v)
            delete_buffer(e.vbo);
        for (IEntry& e : it->second.i)
            delete_buffer(e.ebo);
    }
    s_cache.erase(it);
}

static void forget_all_cached()
{
    for (auto& kv : s_cache)
    {
        for (VEntry& e : kv.second.v)
            delete_buffer(e.vbo);
        for (IEntry& e : kv.second.i)
            delete_buffer(e.ebo);
    }
    s_cache.clear();
}

// gpu.h reuseKey: the previous upload of the same arrays (the meshes of one model).
struct ReuseRec
{
    const void *key, *pos, *col, *uv;
    int posStride, colStride, uvStride, posSize, count;
    unsigned gen;
    Bound b;
};
static ReuseRec s_reuse;

void gpu_dynamic_changed() { s_reuse.key = NULL; }

// Resolves a draw's arrays (and indices) to buffers.
static void resolve(const GpuVerts& v, const GpuSkin* sk, const RwUInt16* idx, int nidx, Bound& b)
{
    if (v.cacheKey)
    {
        b = *static_verts(v, sk);
        if (idx)
        {
            b.ebo = static_indices(v.cacheKey, idx, nidx);
            b.oIdx = 0;
        }
        return;
    }
    const ReuseRec& r = s_reuse;
    if (v.reuseKey && !sk && r.key == v.reuseKey && r.gen == s_vring.gen && r.pos == v.pos && r.col == v.col && r.uv == v.uv &&
        r.posStride == v.posStride && r.colStride == v.colStride && r.uvStride == v.uvStride && r.posSize == v.posSize &&
        r.count == v.count)
    {
        b = r.b;
    }
    else
    {
        size_t size = packed_size(v, sk);
        GLintptr off;
        unsigned char* p = (unsigned char*)ring_begin(s_vring, size, 16, &off);
        pack_verts(p, off, v, sk, b);
        ring_end(s_vring, off, size);
        b.vbo = s_vring.buf;
        if (v.reuseKey && !sk)
        {
            s_reuse.key = v.reuseKey, s_reuse.pos = v.pos, s_reuse.col = v.col, s_reuse.uv = v.uv;
            s_reuse.posStride = v.posStride, s_reuse.colStride = v.colStride, s_reuse.uvStride = v.uvStride;
            s_reuse.posSize = v.posSize, s_reuse.count = v.count, s_reuse.gen = s_vring.gen, s_reuse.b = b;
        }
    }
    if (idx)
    {
        GLintptr off;
        size_t size = (size_t)nidx * 2;
        void* p = ring_begin(s_iring, size, 4, &off);
        memcpy(p, idx, size);
        ring_end(s_iring, off, size);
        b.ebo = s_iring.buf;
        b.oIdx = off;
    }
}

static void bind_vertices(const Bound& b, const RwRGBA& constCol)
{
    st_attrib(0, b.vbo, b.posSize, GL_FLOAT, false, b.sPos, b.oPos);
    if (b.col)
        st_attrib(1, b.vbo, 4, GL_UNSIGNED_BYTE, true, b.sCol, b.oCol);
    else
        st_attrib_const(1, constCol.red / 255.0f, constCol.green / 255.0f, constCol.blue / 255.0f, constCol.alpha / 255.0f);
    if (b.uv)
        st_attrib(2, b.vbo, 2, GL_FLOAT, false, b.sUv, b.oUv);
    else
        st_attrib_const(2, 0.0f, 0.0f, 0.0f, 1.0f); // glTexCoord2f(0, 0)
    if (b.skin)
    {
        st_attrib(3, b.vbo, 4, GL_UNSIGNED_BYTE, false, 0, b.oBidx);
        st_attrib(4, b.vbo, 4, GL_FLOAT, false, 0, b.oBw);
    }
    else
    {
        st_attrib_off(3);
        st_attrib_off(4);
    }
}

// Bone matrices for a skinned draw: 3 rows per bone into the uniform ring
// (the meshes of one model share them: the same pose is sent once).
static std::vector<float> s_lastBones;
static GLintptr s_lastBonesOff = -1, s_boundBonesOff = -1;
static unsigned s_lastBonesGen;

static void bind_bones(const RwMatrix* bones, int n)
{
    if (n > PC_GLES3_MAX_BONES)
        n = PC_GLES3_MAX_BONES;
    const size_t size = (size_t)n * 12 * sizeof(float);
    const size_t full = (size_t)PC_GLES3_MAX_BONES * 12 * sizeof(float); // the block's declared size
    static std::vector<float> rows;
    rows.resize((size_t)n * 12);
    for (int i = 0; i < n; i++)
    {
        const RwMatrix& M = bones[i];
        float* r = &rows[(size_t)i * 12];
        r[0] = M.right.x, r[1] = M.up.x, r[2] = M.at.x, r[3] = M.pos.x;
        r[4] = M.right.y, r[5] = M.up.y, r[6] = M.at.y, r[7] = M.pos.y;
        r[8] = M.right.z, r[9] = M.up.z, r[10] = M.at.z, r[11] = M.pos.z;
    }
    if (s_lastBonesGen != s_uring.gen || s_lastBones.size() != rows.size() ||
        memcmp(s_lastBones.data(), rows.data(), size) != 0)
    {
        GLintptr off;
        void* p = ring_begin(s_uring, full, (size_t)s_uboAlign, &off);
        memcpy(p, rows.data(), size);
        ring_end(s_uring, off, full);
        s_lastBones = rows;
        s_lastBonesOff = off;
        s_lastBonesGen = s_uring.gen;
        s_boundBonesOff = -1;
    }
    if (s_boundBonesOff != s_lastBonesOff || C.uboBuf != s_uring.buf)
    {
        glBindBufferRange(GL_UNIFORM_BUFFER, 0, s_uring.buf, s_lastBonesOff, (GLsizeiptr)full);
        C.uboBuf = s_uring.buf; // glBindBufferRange binds the generic point too
        s_boundBonesOff = s_lastBonesOff;
    }
}

// ---------------------------------------------------------------- open / close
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

static bool has_ext(const char* name) { return SDL_GL_ExtensionSupported(name) == SDL_TRUE; }

static void reset_objects()
{
    memset(s_progs, 0, sizeof(s_progs));
    s_vring.buf = s_iring.buf = s_uring.buf = 0;
    s_vring.alloc = s_iring.alloc = s_uring.alloc = false;
    s_reuse.key = NULL;
    s_lastBones.clear();
    s_lastBonesOff = s_boundBonesOff = -1;
    s_vao = 0;
}

bool gpu_open()
{
#ifdef SDL_HINT_WINDOWS_DPI_AWARENESS
    // Draw in the screen's real pixels (see gpu_gl.cpp).
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
#endif
    SDL_InitSubSystem(SDL_INIT_VIDEO);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    s_winW = pc_setting_int("display.width", 1280);
    s_winH = pc_setting_int("display.height", 960);
    // VR: the window only feeds the HUD / theater layers (see gpu_gl.cpp).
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
    // GPU skinning (gpu.h): off by default like gpu_gl.cpp, so the CPU path stays the reference.
    s_gpuSkin = pc_setting_int("graphics.gpu_skinning", 0) != 0 || (getenv("PC_GPUSKIN") && atoi(getenv("PC_GPUSKIN")));
    const char* mode = pc_setting_str("display.mode", "windowed");
    const char* cfgMode = mode;
    if (vrWant)
        mode = "windowed";
    Uint32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;
#if defined(__ANDROID__)
    flags |= SDL_WINDOW_FULLSCREEN; // the app's surface
#else
    if (!strcmp(mode, "borderless"))
    {
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    }
    else if (!strcmp(mode, "fullscreen"))
    {
        flags |= SDL_WINDOW_FULLSCREEN;
    }
#endif
    if (getenv("PC_HIDDEN"))
    {
        flags |= SDL_WINDOW_HIDDEN;
    }
    int msaa = pc_setting_int("display.msaa", 0);
    if (msaa > 1)
    {
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 1);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, msaa);
    }
    const char* title = "Project: Mystery Machine - Scooby-Doo! Night of 100 Frights";
    s_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, s_winW, s_winH, flags);
    if (!s_window && msaa > 1)
    {
        pc_log("[gles3] no %dx antialiasing (%s); trying without", msaa, SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
        SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
        msaa = 0;
        s_window = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, s_winW, s_winH, flags);
    }
    if (!s_window)
    {
        pc_log("[gles3] window creation failed: %s", SDL_GetError());
        return false;
    }
    // ES 3.2 (Quest), else the newest 3.x there is: the shaders need 3.0.
    static const int kMinor[3] = { 2, 1, 0 };
    for (int i = 0; i < 3 && !s_gl; i++)
    {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, kMinor[i]);
        s_gl = SDL_GL_CreateContext(s_window);
    }
    if (!s_gl)
    {
        pc_log("[gles3] no OpenGL ES 3 context: %s", SDL_GetError());
        SDL_DestroyWindow(s_window);
        s_window = NULL;
        return false;
    }
    SDL_GL_MakeCurrent(s_window, s_gl);
    if (!pcgl::load())
    {
        pc_log("[gles3] OpenGL ES 3.0 entry points missing");
        gpu_close();
        return false;
    }
    reset_objects();
    glGetIntegerv(GL_MAJOR_VERSION, &s_glMajor);
    glGetIntegerv(GL_MINOR_VERSION, &s_glMinor);
    if (s_glMajor < 3)
    {
        pc_log("[gles3] OpenGL ES %d.%d: 3.0 needed", s_glMajor, s_glMinor);
        gpu_close();
        return false;
    }
    SDL_GL_SetSwapInterval(pc_setting_int("display.vsync", 1) ? 1 : 0);
    if (pc_vr_on())
    {
        SDL_GL_SetSwapInterval(0); // VR: the headset paces frames
    }
    else if (vrWant)
    {
        SDL_SetWindowSize(s_window, cfgW, cfgH);
        SDL_SetWindowPosition(s_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
        if (!strcmp(cfgMode, "borderless"))
            SDL_SetWindowFullscreen(s_window, SDL_WINDOW_FULLSCREEN_DESKTOP);
        else if (!strcmp(cfgMode, "fullscreen"))
            SDL_SetWindowFullscreen(s_window, SDL_WINDOW_FULLSCREEN);
        s_winW = cfgW, s_winH = cfgH;
        pc_log("[gles3] no VR: back to the %s %dx%d window", cfgMode, cfgW, cfgH);
    }
    SDL_GL_GetDrawableSize(s_window, &s_winW, &s_winH);
    s_extAniso = has_ext("GL_EXT_texture_filter_anisotropic");
    s_extMsrtt = has_ext("GL_EXT_multisampled_render_to_texture") && glFramebufferTexture2DMultisampleEXT &&
                 glRenderbufferStorageMultisampleEXT;
    s_extMsrtt2 = s_extMsrtt && has_ext("GL_EXT_multisampled_render_to_texture2");
    s_extMultiview = (has_ext("GL_OVR_multiview2") || has_ext("GL_OVR_multiview")) && glFramebufferTextureMultiviewOVR;
    s_extMultiviewMs = s_extMultiview && has_ext("GL_OVR_multiview_multisampled_render_to_texture") &&
                       glFramebufferTextureMultisampleMultiviewOVR;
    if (s_extMultiview && !has_ext("GL_OVR_multiview2"))
    {
        s_extMultiview = s_extMultiviewMs = false; // the shaders use gl_ViewID_OVR in the vertex shader (multiview2)
    }
    if (s_extMultiview)
    {
        GLint views = 0;
        glGetIntegerv(GL_MAX_VIEWS_OVR, &views);
        if (views < 2)
            s_extMultiview = s_extMultiviewMs = false;
    }
    glGetIntegerv(GL_MAX_SAMPLES, &s_maxSamples);
    glGetIntegerv(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &s_uboAlign);
    if (s_uboAlign < 16)
        s_uboAlign = 16;
    if (s_extAniso)
    {
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &s_maxAniso);
    }
    if (s_anisotropy > 1.0f)
    {
        s_anisotropy = s_anisotropy < s_maxAniso ? s_anisotropy : s_maxAniso;
    }
    pc_log("[gles3] %s / %s (ES %d.%d)", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION),
           s_glMajor, s_glMinor);
    pc_log("[gles3] drawable %dx%d, max samples %d, msrtt %d/%d, multiview %d (ms %d), aniso %.0f, gpu skinning %d", s_winW,
           s_winH, s_maxSamples, (int)s_extMsrtt, (int)s_extMsrtt2, (int)s_extMultiview, (int)s_extMultiviewMs,
           (double)s_maxAniso, (int)s_gpuSkin);
    glGenVertexArrays(1, &s_vao);
    cache_reset();
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glDepthFunc(GL_LEQUAL);
    st_depth_test(true);
    st_fbo(0);
    return true;
}

static void free_eyes();
static void free_mv();

void gpu_close()
{
    if (s_gl)
    {
        forget_all_cached();
        free_eyes();
        free_mv();
        SDL_GL_DeleteContext(s_gl);
    }
    if (s_window)
    {
        SDL_DestroyWindow(s_window);
    }
    s_gl = NULL;
    s_window = NULL;
    memset(&s_hud, 0, sizeof(s_hud));
    s_cache.clear();
    reset_objects();
}

bool gpu_ready() { return s_window != NULL; }

bool gpu_second_screen() { return false; }
void gpu_select_screen(int screen) { (void)screen; }

// The game area's shape on the window: 4:3 for the title and menus, in play
// the display.aspect setting or the window's shape.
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
    on = on && !pc_game_title_screen();
    if (s_wide != on)
    {
        s_wide = on;
        set_viewport();
    }
}

// ---------------------------------------------------------------- textures
void gpu_raster_free(PcRaster* r)
{
    GlRaster* g = (GlRaster*)r->gpu;
    if (g && s_gl)
    {
        delete_texture(g->tex);
        delete_fbo(g->fbo);
        delete_rb(g->depthRb);
    }
    free(g);
    r->gpu = NULL;
    r->isTarget = 0;
}

void gpu_prepare_texture(PcRaster* p)
{
    if (p->isTarget || !p->rgba || !s_gl || p->r.width <= 0 || p->r.height <= 0)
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
    st_texture(g->tex);
    if (g->w != p->r.width || g->h != p->r.height)
    {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, p->r.width, p->r.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, p->rgba);
        g->w = p->r.width, g->h = p->r.height;
    }
    else
    {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, p->r.width, p->r.height, GL_RGBA, GL_UNSIGNED_BYTE, p->rgba);
    }
    glGenerateMipmap(GL_TEXTURE_2D); // ES 3: any size (GL_GENERATE_MIPMAP in gpu_gl.cpp)
    if (s_trilinear && s_anisotropy > 1.0f && s_extAniso)
    {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, s_anisotropy);
    }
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

// Binds a raster's texture with RenderWare's filter and addressing; false: untextured.
static bool bind_texture(PcRaster* p, int filter, int addrU, int addrV)
{
    GlRaster* g = p ? (GlRaster*)p->gpu : NULL;
    if (!g || !g->tex)
    {
        return false;
    }
    st_texture(g->tex);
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
        min = GL_LINEAR_MIPMAP_LINEAR; // graphics.trilinear
    }
    if (g->fbo)
    {
        min = mag; // render targets have no mipmaps
    }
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
    return true;
}

// ---------------------------------------------------------------- targets
// The game renders a 640x480 area (wider in play: game_aspect); fit it into
// the window keeping its shape.
static void set_viewport()
{
    if (!s_gl)
    {
        return;
    }
    if (s_target)
    {
        st_viewport(0, 0, s_target->r.width, s_target->r.height);
        return;
    }
    if (s_mvActive)
    {
        st_viewport(0, 0, s_mvW, s_mvH);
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
    st_viewport((s_winW - w) / 2, (s_winH - h) / 2, w, h);
}

static void update_mv_draw() { s_mvDraw = s_mvActive && !s_target; }

static void load_projection()
{
    float p[16];
    memcpy(p, s_proj, sizeof(p));
    if (s_target)
    {
        // Texture row 0 is the image's top row: render targets are drawn upside down.
        p[1] = -p[1], p[5] = -p[5], p[9] = -p[9], p[13] = -p[13];
    }
    pipe_proj(p);
}

static void create_hud()
{
    if (s_hud.fbo)
    {
        delete_fbo(s_hud.fbo);
        delete_rb(s_hud.depth);
        delete_texture(s_hud.tex);
    }
    s_hud.w = s_winW, s_hud.h = s_winH;
    glGenTextures(1, &s_hud.tex);
    st_texture(s_hud.tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s_hud.w, s_hud.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glGenFramebuffers(1, &s_hud.fbo);
    glGenRenderbuffers(1, &s_hud.depth);
    glBindRenderbuffer(GL_RENDERBUFFER, s_hud.depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, s_hud.w, s_hud.h);
    st_fbo(s_hud.fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s_hud.tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, s_hud.depth);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        pc_log("[vr] HUD buffer %dx%d incomplete", s_hud.w, s_hud.h);
    }
    st_scissor(false);
    st_color_mask(true, true, true, true);
    st_depth_mask(true);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    pc_log("[vr] HUD buffer %dx%d", s_hud.w, s_hud.h);
}

static GLuint window_fbo()
{
    if (!s_vrHudOn)
    {
        return 0;
    }
    if (!s_hud.fbo || s_hud.w != s_winW || s_hud.h != s_winH)
    {
        create_hud();
    }
    return s_hud.fbo;
}

static GLuint cur_fbo()
{
    if (s_target)
        return ((GlRaster*)s_target->gpu)->fbo;
    if (s_mvActive)
        return s_mvFbo;
    return window_fbo();
}

// Creates the FBO around a camera texture raster's texture.
static void create_target(PcRaster* p)
{
    GlRaster* g = gl_raster(p);
    if (g->fbo || !s_gl)
    {
        return;
    }
    RwRaster* fb = &p->r;
    if (!g->tex)
    {
        glGenTextures(1, &g->tex);
    }
    st_texture(g->tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, fb->width, fb->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    g->w = fb->width, g->h = fb->height;
    g->pMag = g->pMin = g->pS = g->pT = 0;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); // complete without mipmaps
    glGenFramebuffers(1, &g->fbo);
    glGenRenderbuffers(1, &g->depthRb);
    glBindRenderbuffer(GL_RENDERBUFFER, g->depthRb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, fb->width, fb->height);
    st_fbo(g->fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->tex, 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g->depthRb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    {
        pc_log("[gles3] render target %dx%d incomplete", fb->width, fb->height);
    }
    st_fbo(cur_fbo());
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
    update_mv_draw();
    st_fbo(cur_fbo());
    set_viewport();
    load_projection();
}

void gpu_set_target(PcRaster* target)
{
    if (!s_gl)
        return;
    bind_target(target);
    set_viewport();
}

PcRaster* gpu_target() { return s_target; }

void gpu_set_projection(const float* m)
{
    memcpy(s_proj, m, sizeof(s_proj));
    load_projection();
}

void gpu_set_modelview(const float* m)
{
    memcpy(s_mv, m, sizeof(s_mv));
    pipe_mv(m);
}

void gpu_clear(PcRaster* target, const RwRGBA* col, bool depth)
{
    if (!s_gl)
        return;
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
    set_viewport();
    GLbitfield bits = 0;
    if (col)
    {
        glClearColor(col->red / 255.0f, col->green / 255.0f, col->blue / 255.0f, col->alpha / 255.0f);
        bits |= GL_COLOR_BUFFER_BIT;
    }
    if (depth)
    {
        st_depth_mask(true);
        bits |= GL_DEPTH_BUFFER_BIT;
    }
    // The GameCube clears with an EFB copy, which ignores the write masks.
    st_color_mask(true, true, true, true);
    if ((bits & GL_COLOR_BUFFER_BIT) && !s_target && !s_mvActive)
    {
        // Image clears on the window: the bars beside or above the game area
        // black, the game area in the camera's colour.
        GLint vp[4] = { C.vp[0], C.vp[1], C.vp[2], C.vp[3] };
        st_scissor(false);
        glClearColor(0, 0, 0, s_vrHudOn && !s_vrLive ? 0.0f : 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        st_scissor(true);
        glScissor(vp[0], vp[1], vp[2], vp[3]);
        glClearColor(col->red / 255.0f, col->green / 255.0f, col->blue / 255.0f, col->alpha / 255.0f);
        glClear(bits);
        st_scissor(false);
    }
    else if (bits)
    {
        st_scissor(false);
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

// The fixed-function state of a draw (gpu_gl.cpp's apply_state); returns the
// program bits it implies (texture, fog, alpha test).
static unsigned apply_state(const GpuState& s)
{
    unsigned bits = 0;
    if (s.tex && bind_texture(s.tex, s.filter, s.addrU, s.addrV))
    {
        bits |= PB_TEX;
    }
    st_depth_test(s.zTest);
    st_depth_mask(s.zWrite);
    st_blend(s.blend);
    if (s.blend)
    {
        if (s.srcBlend == 4 && s.dstBlend == 9)
        {
            // INVSRCCOLOR/DESTCOLOR (the drop shadows): GX has neither factor,
            // and on GameCube this darkens the frame by the source alpha.
            st_blend_func(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA);
        }
        else if (s_vrHudOn && !s_target && !s_mvActive)
        {
            // HUD buffer: alpha keeps the coverage, so the colour is
            // premultiplied and the quad layer blends it (ONE, 1-SRC_ALPHA).
            st_blend_func(gl_blend(s.srcBlend), gl_blend(s.dstBlend), GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        }
        else
        {
            GLenum sb = gl_blend(s.srcBlend), db = gl_blend(s.dstBlend);
            st_blend_func(sb, db, sb, db);
        }
    }
    if (s_vrHudOn && !s_target && !s_mvActive)
    {
        st_color_mask(s.colorWrite, s.colorWrite, s.colorWrite, s.colorWrite);
    }
    else
    {
        st_color_mask(s.colorWrite, s.colorWrite, s.colorWrite, s.alphaWrite);
    }
    if (s.alphaFunc >= 1 && s.alphaFunc <= 7)
    {
        bits |= PB_ATEST;
    }
    if (s.cull == PC_CULL_BACK || s.cull == PC_CULL_FRONT)
    {
        // RW back faces (cull mode 2) are GL back faces here; render targets are
        // drawn flipped vertically, which swaps them.
        bool front = (s.cull == PC_CULL_FRONT) != (s_target != NULL);
        st_cull(true);
        st_cull_face(front ? GL_FRONT : GL_BACK);
    }
    else
    {
        st_cull(false);
    }
    if (s.fog)
    {
        bits |= PB_FOG;
    }
    return bits;
}

// Sends one draw whose arrays are resolved.
static void draw_core(const GpuState& s, const Bound& b, const RwRGBA& constCol, GpuPrim prim, int count, int nidx,
                      bool indexed, const RwMatrix* bones, int numBones)
{
    unsigned bits = apply_state(s);
    if (bones)
        bits |= PB_SKIN;
    if (s_mvDraw)
        bits |= PB_MV;
    Program* p = program(bits);
    if (!p)
    {
        return;
    }
    st_program(p->prog);
    set_uniforms(p, s.addColor, s.matColor, s.fog, s.fogColor, s.fogStart, s.fogEnd, s.alphaFunc, s.alphaRef);
    if (bones)
    {
        bind_bones(bones, numBones);
    }
    bind_vertices(b, constCol);
    if (indexed)
    {
        st_buffer(GL_ELEMENT_ARRAY_BUFFER, b.ebo);
        glDrawElements(gl_prim(prim), nidx, GL_UNSIGNED_SHORT, (const void*)b.oIdx);
    }
    else
    {
        glDrawArrays(gl_prim(prim), 0, count);
    }
}

static void draw_now(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx)
{
    if (!v.pos || v.count <= 0 || (idx && nidx <= 0))
    {
        return;
    }
    Bound b;
    memset(&b, 0, sizeof(b));
    resolve(v, NULL, idx, nidx, b);
    draw_core(s, b, v.constCol, prim, v.count, nidx, idx != NULL, NULL, 0);
}

static bool vr_record(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx,
                      const GpuSkin* skin);
static bool vr_screen_fade(const GpuState& s, const GpuVerts& v);
static void vr_note_live();

void gpu_draw(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx)
{
    if (!s_window || !s_gl)
    {
        return;
    }
    if (vr_screen_fade(s, v))
    {
        return; // VR: a full-screen fade goes over the whole eye instead
    }
    if (vr_record(s, v, prim, idx, nidx, NULL))
    {
        return; // VR without the mirror: the eyes draw it
    }
    vr_note_live();
    draw_now(s, v, prim, idx, nidx);
}

// ---------------------------------------------------------------- skinning
bool gpu_skinning() { return s_gpuSkin && s_gl != NULL; }

static bool gpu_skin_ok(const GpuVerts& v, const GpuSkin& skin)
{
    return s_gpuSkin && v.cacheKey && skin.indices && skin.weights && skin.bones && skin.numBones > 0 &&
           skin.numBones <= PC_GLES3_MAX_BONES;
}

static void draw_skinned_now(const GpuState& s, const GpuVerts& v, const GpuSkin& skin, GpuPrim prim, const RwUInt16* idx,
                             int nidx)
{
    if (!v.pos || v.count <= 0 || (idx && nidx <= 0))
    {
        return;
    }
    Bound b;
    memset(&b, 0, sizeof(b));
    resolve(v, &skin, idx, nidx, b);
    static const RwRGBA white = { 255, 255, 255, 255 };
    draw_core(s, b, white, prim, v.count, nidx, idx != NULL, skin.bones, skin.numBones);
}

void gpu_draw_skinned(const GpuState& s, const GpuVerts& v, const GpuSkin& skin, GpuPrim prim, const RwUInt16* idx,
                      int nidx)
{
    if (!s_window || !s_gl || !v.pos || v.count <= 0)
    {
        return;
    }
    if (!gpu_skin_ok(v, skin))
    {
        // Too many bones (or no cache key): skin here like rw_render.cpp's CPU path and draw that.
        static std::vector<float> pos;
        pos.resize((size_t)v.count * 3);
        const int pstr = v.posStride ? v.posStride : v.posSize * (int)sizeof(float);
        for (int i = 0; i < v.count; i++)
        {
            const float* q = (const float*)((const unsigned char*)v.pos + (size_t)i * pstr);
            float x = q[0], y = q[1], z = v.posSize > 2 ? q[2] : 0.0f;
            float o[3] = { 0, 0, 0 };
            for (int k = 0; k < 4; k++)
            {
                int bi = skin.indices[i * 4 + k];
                float w = skin.weights[i * 4 + k];
                if (w == 0.0f || bi >= skin.numBones)
                    continue;
                const RwMatrix& M = skin.bones[bi];
                o[0] += w * (x * M.right.x + y * M.up.x + z * M.at.x + M.pos.x);
                o[1] += w * (x * M.right.y + y * M.up.y + z * M.at.y + M.pos.y);
                o[2] += w * (x * M.right.z + y * M.up.z + z * M.at.z + M.pos.z);
            }
            memcpy(&pos[(size_t)i * 3], o, sizeof(o));
        }
        GpuVerts cv = v;
        cv.pos = pos.data();
        cv.posSize = 3;
        cv.posStride = 3 * sizeof(float);
        cv.cacheKey = NULL;
        cv.reuseKey = NULL;
        if (!cv.col)
            cv.constCol = RwRGBA{ 255, 255, 255, 255 };
        gpu_draw(s, cv, prim, idx, nidx);
        return;
    }
    if (vr_record(s, v, prim, idx, nidx, &skin))
    {
        return;
    }
    vr_note_live();
    draw_skinned_now(s, v, skin, prim, idx, nidx);
}

// ---------------------------------------------------------------- immediate quads (layers, movies, brightness)
struct ImmV
{
    float x, y, z, u, v;
    RwRGBA c;
};

static void imm_draw(GLenum mode, const ImmV* v, int n, GLuint tex)
{
    if (n <= 0)
        return;
    GLintptr off;
    size_t size = (size_t)n * sizeof(ImmV);
    void* p = ring_begin(s_vring, size, 16, &off);
    memcpy(p, v, size);
    ring_end(s_vring, off, size);
    Bound b;
    memset(&b, 0, sizeof(b));
    b.vbo = s_vring.buf;
    b.posSize = 3, b.oPos = off, b.sPos = sizeof(ImmV);
    b.col = true, b.oCol = off + offsetof(ImmV, c), b.sCol = sizeof(ImmV);
    b.uv = tex != 0, b.oUv = off + offsetof(ImmV, u), b.sUv = sizeof(ImmV);
    unsigned bits = (tex ? PB_TEX : 0) | (s_mvDraw ? PB_MV : 0);
    Program* pr = program(bits);
    if (!pr)
        return;
    st_program(pr->prog);
    static const RwRGBA zero = { 0, 0, 0, 0 }, white = { 255, 255, 255, 255 };
    set_uniforms(pr, zero, white, false, zero, 0, 0, 8, 0);
    if (tex)
        st_texture(tex);
    bind_vertices(b, white);
    glDrawArrays(mode, 0, n);
}

static RwRGBA rgba_f(float r, float g, float b, float a)
{
    auto u8 = [](float x) { return (RwUInt8)(x <= 0.0f ? 0 : x >= 1.0f ? 255 : (int)(x * 255.0f + 0.5f)); };
    RwRGBA c = { u8(r), u8(g), u8(b), u8(a) };
    return c;
}

static void imm_rect(float x0, float y0, float x1, float y1, RwRGBA c, GLuint tex, bool flipV)
{
    float v0 = flipV ? 1.0f : 0.0f, v1 = flipV ? 0.0f : 1.0f;
    ImmV q[4] = { { x0, y0, 0, 0, v0, c }, { x1, y0, 0, 1, v0, c }, { x1, y1, 0, 1, v1, c }, { x0, y1, 0, 0, v1, c } };
    imm_draw(GL_TRIANGLE_FAN, q, 4, tex);
}

// Identity matrices for a full-viewport pass (both views in a multiview pass).
static void identity_matrices()
{
    pipe_proj(kIdentity);
    pipe_mv(kIdentity);
    if (s_mvDraw)
    {
        float i2[32];
        memcpy(i2, kIdentity, sizeof(kIdentity));
        memcpy(i2 + 16, kIdentity, sizeof(kIdentity));
        pipe_views(i2, i2);
    }
}

// Back to the game's matrices.
static void game_matrices()
{
    load_projection();
    pipe_mv(s_mv);
}

int gpu_overlay_begin(int* width, int* height)
{
    st_viewport(0, 0, s_winW, s_winH);
    *width = s_winW;
    *height = s_winH;
    int k = s_vrHudOn ? pc_vr_overlay_scale(s_winW, s_winH) : 0;
    return k > 0 ? k : 3;
}

// ---------------------------------------------------------------- present
// Debug: PC_SHOT=<frame>[,<step>] saves shot.bmp / shot_<frame>.bmp under
// PC_SHOT_DIR (see gpu_gl.cpp).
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
    if (!surf)
    {
        return;
    }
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
    pc_log("[gles3] screenshot at frame %d", frame);
}

// The player's graphics.brightness (0.5-2): the finished frame is scaled by it.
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

// Scales what is in the bound framebuffer (w x h) by b with a blend pass.
static void brightness_pass(float b, int w, int h)
{
    st_viewport(0, 0, w, h);
    st_depth_test(false);
    st_cull(false);
    st_scissor(false);
    st_color_mask(true, true, true, false);
    st_blend(true);
    RwRGBA c;
    if (b > 1.0f)
    {
        st_blend_func(GL_DST_COLOR, GL_ONE, GL_DST_COLOR, GL_ONE);
        c = rgba_f(b - 1.0f, b - 1.0f, b - 1.0f, 1.0f);
    }
    else
    {
        st_blend_func(GL_ZERO, GL_SRC_COLOR, GL_ZERO, GL_SRC_COLOR);
        c = rgba_f(b, b, b, 1.0f);
    }
    identity_matrices();
    imm_rect(-1, -1, 1, 1, c, 0, false);
    game_matrices();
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

static void swap_window()
{
    // The window's depth is not needed past the frame: no store on a tiler.
    st_fbo(0);
    invalidate(false, true);
    SDL_GL_SwapWindow(s_window);
}

void gpu_present()
{
    if (!s_gl)
        return;
    if (s_vrHudOn)
    {
        vr_present_window();
        return;
    }
    apply_brightness();
    st_fbo(0);
    maybe_screenshot();
    swap_window();
    st_fbo(cur_fbo());
    set_viewport();
}

void gpu_fmv_frame(const unsigned char* rgba, int w, int h)
{
    if (!s_gl || !rgba || w <= 0 || h <= 0)
        return;
    static GLuint tex;
    static int texW, texH;
    static SDL_GLContext texCtx;
    if (texCtx != s_gl)
    {
        tex = 0, texW = texH = 0, texCtx = s_gl; // a new context: the old name is gone
    }
    if (!tex)
    {
        glGenTextures(1, &tex);
    }
    bind_target(NULL);
    st_texture(tex);
    if (w != texW || h != texH)
    {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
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
    st_viewport(0, 0, s_winW, s_winH);
    st_scissor(false);
    st_depth_mask(true);
    st_color_mask(true, true, true, true);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    bool wide = s_wide; // movies are 4:3, also in play
    s_wide = false;
    set_viewport();
    s_wide = wide;
    st_depth_test(false);
    st_blend(false);
    st_cull(false);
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
    identity_matrices();
    imm_rect(-sx, -sy, sx, sy, RwRGBA{ 255, 255, 255, 255 }, tex, true);
    game_matrices();
    if (s_vrHudOn)
    {
        pc_vr_movie_frame(); // VR: the movie (now in the HUD buffer) on the theater screen
        vr_present_window();
        return;
    }
    maybe_screenshot();
    swap_window();
    st_fbo(cur_fbo());
}

// ---------------------------------------------------------------- VR
// See gpu.h. Recorded draws keep their arrays by offset into one arena, which
// goes to one buffer object at the first replay of the frame (both eyes read it).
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
    const void* cacheKey; // non-NULL: the arrays below are borrowed (valid until gpu_forget)
    const float* pos;
    const RwRGBA* col;
    const float* uv;
    const RwUInt16* idx;
    long posOff, colOff, uvOff, idxOff; // -1: none (owned arrays, offsets in the arena)
    bool hasCol, hasUv, hasIdx;
    const RwUInt8* skIdx; // skinned (GPU): borrowed bone indices / weights, bones copied
    const float* skW;
    int numBones;
    size_t boneOff;
};

static bool s_vrOn, s_vrMirror;
static int s_vrSeg = -1;
static bool s_vrPaused;
static std::vector<VrSeg> s_vrSegs;
static std::vector<VrRec> s_vrRecs;
static std::vector<unsigned char> s_vrArena;
static std::vector<RwMatrix> s_vrBones;
static int s_vrOwned;
static unsigned long long s_vrCaptureTicks;
static int s_vrLiveDraws; // draws that went to the HUD buffer this frame
static float s_vrFade[4]; // the game's full-screen fade this frame (rgb, alpha)
static GLuint s_arenaVbo;
static size_t s_arenaCap;
static bool s_arenaUp;

static long arena_put(const void* src, int stride, int elemSize, int count)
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

static bool vr_record(const GpuState& s, const GpuVerts& v, GpuPrim prim, const RwUInt16* idx, int nidx,
                      const GpuSkin* skin)
{
    if (!s_vrOn || s_vrLive || s_vrSeg < 0 || s_vrPaused || s_target || s_mvActive)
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
    if (v.cacheKey)
    {
        // Static arrays (a world sector, an unskinned model): valid until gpu_forget.
        r.cacheKey = v.cacheKey;
        r.pos = v.pos, r.posStride = v.posStride;
        r.col = v.col, r.colStride = v.colStride;
        r.uv = v.uv, r.uvStride = v.uvStride;
        r.idx = idx;
    }
    else if (v.pos && v.count > 0)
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
        if (idx && nidx > 0)
        {
            r.idxOff = arena_put(idx, 0, (int)sizeof(RwUInt16), nidx);
        }
        s_vrOwned++;
    }
    else
    {
        return true; // nothing to draw
    }
    if (skin)
    {
        r.skIdx = skin->indices;
        r.skW = skin->weights;
        r.numBones = skin->numBones;
        r.boneOff = s_vrBones.size();
        s_vrBones.insert(s_vrBones.end(), skin->bones, skin->bones + skin->numBones);
    }
    s_vrRecs.push_back(r);
    s_vrCaptureTicks += SDL_GetPerformanceCounter() - t0;
    return true;
}

void gpu_vr_set_recording(bool on, bool mirror)
{
    s_vrOn = on;
    s_vrHudOn = on;
    s_vrMirror = mirror; // a copy of the left eye in the window
    if (on && s_window)
    {
        SDL_GL_SetSwapInterval(0); // the headset paces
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
    st->bytes = s_vrArena.size() + s_vrBones.size() * sizeof(RwMatrix);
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
    s_vrBones.clear();
    s_vrOwned = 0;
    s_arenaUp = false;
    s_vrCaptureTicks = 0;
    s_vrSeg = -1;
    s_vrLiveDraws = 0;
    memset(s_vrFade, 0, sizeof(s_vrFade));
}

// The HUD buffer counts the draws that land in it; a full-screen untextured
// 2D draw while paused is the game's own fade: it goes over the whole eye.
static void vr_note_live()
{
    if (s_vrHudOn && !s_target && !s_mvActive)
    {
        s_vrLiveDraws++;
    }
}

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

static bool vr_screen_fade(const GpuState& s, const GpuVerts& v)
{
    if (!s_vrHudOn || s_vrLive || s_target || s_mvActive || !s_vrPaused || s.tex || !s.blend || !v.pos || v.count < 3)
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

// ---- eye targets
// MSAA: 0 none, 1 multisampled render-to-texture (resolved on tile store), 2 MSAA renderbuffers + blit.
enum
{
    MS_NONE,
    MS_IMPLICIT,
    MS_BLIT
};
struct EyeFb
{
    GLuint tex, fbo, depth;          // the eye image (our own; the runtime's goes through ExtFb)
    GLuint msFbo, msColor, msDepth;  // MS_BLIT
    GLuint mirrorFbo;                // single-sample view of tex (window mirror)
};
struct ExtFb
{
    GLuint color, depth, fbo;
    bool ok, depthDirect; // depthDirect: the runtime's depth image is rendered to (no copy)
};
struct EyeOut
{
    GLuint lastFinal; // the framebuffer holding the finished eye image
    bool ext;
    GLuint mvColor;   // multiview: the array texture and layer holding it
    int mvLayer, mvW, mvH;
};
static EyeFb s_eye[2];
static std::vector<ExtFb> s_extFbs[2];
static EyeOut s_eyeOut[2];
static GLint s_msDepthFmt = GL_DEPTH_COMPONENT24; // format of the MS_BLIT depth renderbuffers
static int s_eyeW, s_eyeH, s_eyeMsaa = -1, s_msMode;
static bool s_depthBlitFailed;

static void free_ext_fbs(int e)
{
    for (ExtFb& x : s_extFbs[e])
        delete_fbo(x.fbo);
    s_extFbs[e].clear();
}

static void free_eyes()
{
    for (int e = 0; e < 2; e++)
    {
        EyeFb& f = s_eye[e];
        delete_fbo(f.fbo);
        delete_rb(f.depth);
        delete_texture(f.tex);
        delete_fbo(f.msFbo);
        delete_rb(f.msColor);
        delete_rb(f.msDepth);
        delete_fbo(f.mirrorFbo);
        memset(&f, 0, sizeof(f));
        free_ext_fbs(e);
        memset(&s_eyeOut[e], 0, sizeof(s_eyeOut[e]));
    }
    s_eyeW = s_eyeH = 0;
    s_eyeMsaa = -1;
}

static bool fb_complete() { return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE; }

bool gpu_vr_eye_targets(int w, int h, int msaa)
{
    if (!s_gl || w <= 0 || h <= 0)
    {
        return false;
    }
    if (msaa > s_maxSamples)
    {
        msaa = s_maxSamples;
    }
    if (msaa < 2)
    {
        msaa = 0;
    }
    if (w == s_eyeW && h == s_eyeH && msaa == s_eyeMsaa && s_eye[0].fbo)
    {
        return true;
    }
    free_eyes();
    const int mode = msaa ? (s_extMsrtt ? MS_IMPLICIT : MS_BLIT) : MS_NONE;
    bool ok = true;
    for (int e = 0; e < 2 && ok; e++)
    {
        EyeFb& f = s_eye[e];
        glGenTextures(1, &f.tex);
        st_texture(f.tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glGenRenderbuffers(1, &f.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, f.depth);
        if (mode == MS_IMPLICIT)
            glRenderbufferStorageMultisampleEXT(GL_RENDERBUFFER, msaa, GL_DEPTH_COMPONENT24, w, h);
        else
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glGenFramebuffers(1, &f.fbo);
        st_fbo(f.fbo);
        if (mode == MS_IMPLICIT)
            glFramebufferTexture2DMultisampleEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f.tex, 0, msaa);
        else
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f.tex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, f.depth);
        ok = fb_complete();
        if (ok && mode == MS_BLIT)
        {
            glGenFramebuffers(1, &f.msFbo);
            glGenRenderbuffers(1, &f.msColor);
            glGenRenderbuffers(1, &f.msDepth);
            glBindRenderbuffer(GL_RENDERBUFFER, f.msColor);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa, GL_RGBA8, w, h);
            glBindRenderbuffer(GL_RENDERBUFFER, f.msDepth);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, msaa, GL_DEPTH_COMPONENT24, w, h);
            st_fbo(f.msFbo);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, f.msColor);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, f.msDepth);
            ok = fb_complete();
        }
    }
    if (!ok)
    {
        pc_log("[vr] eye target %dx%d (msaa %d, mode %d) incomplete", w, h, msaa, mode);
        free_eyes();
        st_fbo(cur_fbo());
        if (mode == MS_IMPLICIT)
        {
            s_extMsrtt = s_extMsrtt2 = false; // try renderbuffers + blit
            return gpu_vr_eye_targets(w, h, msaa);
        }
        return false;
    }
    st_fbo(cur_fbo());
    s_eyeW = w, s_eyeH = h, s_eyeMsaa = msaa, s_msMode = mode;
    s_msDepthFmt = GL_DEPTH_COMPONENT24;
    s_depthBlitFailed = false;
    pc_log("[vr] eye targets %dx%d, msaa %d (%s)", w, h, msaa,
           mode == MS_IMPLICIT ? "render-to-texture" : mode == MS_BLIT ? "renderbuffers + blit" : "off");
    return true;
}

// MS_BLIT: a depth blit needs the same format on both sides (gpu_gl.cpp's M11
// fix): re-make the MSAA depth in the runtime's depth format once. true =
// formats match (blit now), false = just re-made (skip this frame) or not possible.
static bool ms_depth_match(GLuint extDepth)
{
    static GLuint checked;
    static GLint extFmt;
    if (!glGetTexLevelParameteriv)
    {
        return true; // ES 3.0: can't ask; the blit's error check catches a mismatch
    }
    if (checked != extDepth)
    {
        st_texture(extDepth);
        extFmt = 0;
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &extFmt);
        checked = extDepth;
    }
    if (!extFmt || extFmt == s_msDepthFmt)
        return true;
    const bool stencil = extFmt == GL_DEPTH24_STENCIL8 || extFmt == GL_DEPTH32F_STENCIL8 || extFmt == GL_DEPTH_STENCIL;
    bool ok = true;
    for (int e = 0; e < 2 && ok; e++)
    {
        EyeFb& f = s_eye[e];
        if (!f.msFbo)
            continue;
        glBindRenderbuffer(GL_RENDERBUFFER, f.msDepth);
        glRenderbufferStorageMultisample(GL_RENDERBUFFER, s_eyeMsaa, (GLenum)extFmt, s_eyeW, s_eyeH);
        st_fbo(f.msFbo);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, stencil ? GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT,
                                  GL_RENDERBUFFER, f.msDepth);
        ok = fb_complete();
    }
    if (!ok)
    {
        for (int e = 0; e < 2; e++)
        {
            EyeFb& f = s_eye[e];
            if (!f.msFbo)
                continue;
            glBindRenderbuffer(GL_RENDERBUFFER, f.msDepth);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, s_eyeMsaa, GL_DEPTH_COMPONENT24, s_eyeW, s_eyeH);
            st_fbo(f.msFbo);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, f.msDepth);
        }
        s_depthBlitFailed = true;
    }
    pc_log("[vr] MSAA depth: runtime depth format 0x%x, MSAA depth %s", extFmt,
           ok ? "re-made in that format (depth layer copied)" : "can't use it (depth layer stays clear)");
    s_msDepthFmt = ok ? extFmt : (GLint)GL_DEPTH_COMPONENT24;
    return false;
}

// Attaches a depth texture (depth or depth-stencil), multisampled render-to-texture when samples > 1.
static bool attach_depth_tex(GLuint tex, int samples)
{
    const GLenum atts[2] = { GL_DEPTH_ATTACHMENT, GL_DEPTH_STENCIL_ATTACHMENT };
    for (int i = 0; i < 2; i++)
    {
        if (samples > 1)
            glFramebufferTexture2DMultisampleEXT(GL_FRAMEBUFFER, atts[i], GL_TEXTURE_2D, tex, 0, samples);
        else
            glFramebufferTexture2D(GL_FRAMEBUFFER, atts[i], GL_TEXTURE_2D, tex, 0);
        if (fb_complete())
            return true;
        glFramebufferTexture2D(GL_FRAMEBUFFER, atts[i], GL_TEXTURE_2D, 0, 0);
    }
    return false;
}

// The framebuffer the finished eye goes into: the runtime's image (one FBO per
// swapchain image), or our own eye buffer (mock).
static GLuint eye_final_fb(int eye, const GpuVrEyeFx* fx, bool* depthDirect)
{
    EyeOut& o = s_eyeOut[eye];
    o.ext = fx && fx->extColor;
    *depthDirect = false;
    if (!o.ext)
    {
        return s_eye[eye].fbo;
    }
    std::vector<ExtFb>& list = s_extFbs[eye];
    for (const ExtFb& x : list)
    {
        if (x.color == fx->extColor && x.depth == fx->extDepth)
        {
            if (!x.ok)
            {
                o.ext = false;
                return s_eye[eye].fbo;
            }
            *depthDirect = x.depthDirect;
            return x.fbo;
        }
    }
    if (list.size() >= 8)
    {
        free_ext_fbs(eye); // the runtime made new swapchains
    }
    ExtFb x;
    memset(&x, 0, sizeof(x));
    x.color = fx->extColor, x.depth = fx->extDepth;
    glGenFramebuffers(1, &x.fbo);
    st_fbo(x.fbo);
    if (s_msMode == MS_IMPLICIT)
        glFramebufferTexture2DMultisampleEXT(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fx->extColor, 0, s_eyeMsaa);
    else
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fx->extColor, 0);
    bool depthDone = false;
    if (fx->extDepth && (s_msMode != MS_IMPLICIT || s_extMsrtt2))
    {
        depthDone = attach_depth_tex(fx->extDepth, s_msMode == MS_IMPLICIT ? s_eyeMsaa : 0);
        x.depthDirect = depthDone && s_msMode != MS_BLIT; // MS_BLIT: the resolve target gets the depth by blit
    }
    if (!depthDone)
    {
        if (fx->extDepth && s_msMode == MS_IMPLICIT)
        {
            static int warned;
            if (!warned++)
                pc_log("[vr] runtime depth image can't take multisampled render-to-texture; depth layer stays clear");
        }
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, s_eye[eye].depth);
    }
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    x.ok = st == GL_FRAMEBUFFER_COMPLETE;
    if (!x.ok)
    {
        static int warned;
        if (warned++ < 3)
        {
            pc_log("[vr] runtime eye image %u/%u: framebuffer incomplete (0x%x)", fx->extColor, fx->extDepth, st);
        }
    }
    list.push_back(x);
    if (!x.ok)
    {
        o.ext = false;
        return s_eye[eye].fbo;
    }
    *depthDirect = x.depthDirect;
    return x.fbo;
}

// ---- replay and the eye's layers
// The frame's owned arrays go to one buffer once (both eyes / the multiview pass read it).
static void upload_arena()
{
    if (s_arenaUp || s_vrArena.empty())
    {
        return;
    }
    if (!s_arenaVbo)
    {
        glGenBuffers(1, &s_arenaVbo);
    }
    st_buffer(GL_ARRAY_BUFFER, s_arenaVbo);
    size_t size = s_vrArena.size();
    if (size > s_arenaCap)
    {
        s_arenaCap = size * 3 / 2 + 4096;
    }
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s_arenaCap, NULL, GL_DYNAMIC_DRAW); // orphan: no stall
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)size, s_vrArena.data());
    s_arenaUp = true;
}

// The eye's projection: its asymmetric frustum (tangents l, r, u, d) with the segment's depth range.
static void eye_projection(const float* sp, const float* t, float* p)
{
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

// Replays the recorded frame into nv views (1: one eye, 2: the multiview pass).
static void replay(int nv, const float* eyeViews, const float* tans)
{
    static std::vector<float> corr, proj;
    const size_t ns = s_vrSegs.size();
    corr.resize(ns * 16 * nv);
    proj.resize(ns * 16 * nv);
    for (size_t i = 0; i < ns; i++)
    {
        float inv[16];
        inverse_affine(s_vrSegs[i].view, inv);
        for (int v = 0; v < nv; v++)
        {
            // Per segment: correction from the game's (culling) view to this eye.
            mul16(eyeViews + v * 16, inv, &corr[(i * nv + v) * 16]);
            eye_projection(s_vrSegs[i].proj, tans + v * 4, &proj[(i * nv + v) * 16]);
        }
    }
    upload_arena();
    int lastSeg = -1;
    bool haveMv = false;
    float prevMv[16];
    for (const VrRec& r : s_vrRecs)
    {
        if (r.seg != lastSeg)
        {
            if (nv == 1)
                pipe_proj(&proj[(size_t)r.seg * 16]);
            else
                pipe_views(&proj[(size_t)r.seg * 32], &corr[(size_t)r.seg * 32]);
            lastSeg = r.seg;
            haveMv = false;
        }
        if (!haveMv || memcmp(prevMv, r.mv, sizeof(prevMv)) != 0)
        {
            if (nv == 1)
            {
                float mv[16];
                mul16(&corr[(size_t)r.seg * 16], r.mv, mv);
                pipe_mv(mv);
            }
            else
            {
                pipe_mv(r.mv);
            }
            memcpy(prevMv, r.mv, sizeof(prevMv));
            haveMv = true;
        }
        Bound b;
        memset(&b, 0, sizeof(b));
        GpuSkin sk;
        const GpuSkin* skin = NULL;
        if (r.skIdx)
        {
            sk.indices = r.skIdx, sk.weights = r.skW, sk.bones = &s_vrBones[r.boneOff], sk.numBones = r.numBones;
            skin = &sk;
        }
        if (r.cacheKey)
        {
            GpuVerts v;
            memset(&v, 0, sizeof(v));
            v.pos = r.pos, v.posStride = r.posStride, v.posSize = r.posSize;
            v.col = r.col, v.colStride = r.colStride, v.uv = r.uv, v.uvStride = r.uvStride;
            v.count = r.count, v.constCol = r.constCol, v.cacheKey = r.cacheKey;
            resolve(v, skin, r.idx, r.nidx, b);
        }
        else
        {
            b.vbo = s_arenaVbo;
            b.posSize = r.posSize, b.oPos = r.posOff;
            b.col = r.hasCol, b.oCol = r.colOff;
            b.uv = r.hasUv, b.oUv = r.uvOff;
            b.ebo = s_arenaVbo, b.oIdx = r.idxOff;
        }
        static const RwRGBA white = { 255, 255, 255, 255 };
        draw_core(r.s, b, skin ? white : r.constCol, r.prim, r.count, r.nidx, r.hasIdx, skin ? sk.bones : NULL,
                  skin ? sk.numBones : 0);
    }
}

// Seated-space matrices for the layers (room, HUD quad), per view.
static void layer_matrices(int nv, const GpuVrEyeFx* const* fx)
{
    if (nv == 1)
    {
        pipe_proj(fx[0]->xrProj);
        pipe_mv(fx[0]->xrView);
    }
    else
    {
        float p[32], v[32];
        memcpy(p, fx[0]->xrProj, 64);
        memcpy(p + 16, fx[1]->xrProj, 64);
        memcpy(v, fx[0]->xrView, 64);
        memcpy(v + 16, fx[1]->xrView, 64);
        pipe_views(p, v);
        pipe_mv(kIdentity);
    }
    st_cull(false);
    st_color_mask(true, true, true, true);
}

static ImmV quad_vertex(const GpuVrQuad& q, float sx, float sy, float u, float v, RwRGBA c)
{
    ImmV o = { q.c[0] + q.r[0] * sx + q.u[0] * sy, q.c[1] + q.r[1] * sx + q.u[1] * sy, q.c[2] + q.r[2] * sx + q.u[2] * sy,
               u, v, c };
    return o;
}

static void draw_tex_quad(const GpuVrQuad& q, GLuint tex, RwRGBA c)
{
    ImmV v[4] = { quad_vertex(q, -1, -1, 0, 0, c), quad_vertex(q, 1, -1, 1, 0, c), quad_vertex(q, 1, 1, 1, 1, c),
                  quad_vertex(q, -1, 1, 0, 1, c) };
    imm_draw(GL_TRIANGLE_FAN, v, 4, tex);
}

// An axis-aligned rectangle as 2 triangles: axis 0 = x is constant (x0), 1 = y, 2 = z.
static void box_face(std::vector<ImmV>& out, float x0, float y0, float z0, float x1, float y1, float z1, int axis, RwRGBA c)
{
    float p[4][3];
    if (axis == 1)
    {
        float q[4][3] = { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y0, z1 }, { x0, y0, z1 } };
        memcpy(p, q, sizeof(p));
    }
    else if (axis == 2)
    {
        float q[4][3] = { { x0, y0, z0 }, { x1, y0, z0 }, { x1, y1, z0 }, { x0, y1, z0 } };
        memcpy(p, q, sizeof(p));
    }
    else
    {
        float q[4][3] = { { x0, y0, z0 }, { x0, y1, z0 }, { x0, y1, z1 }, { x0, y0, z1 } };
        memcpy(p, q, sizeof(p));
    }
    static const int k[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++)
    {
        ImmV v = { p[k[i]][0], p[k[i]][1], p[k[i]][2], 0, 0, c };
        out.push_back(v);
    }
}

// The theater: a dim, still room around the seated player with the screen on the far wall.
static void draw_room(int nv, const GpuVrEyeFx* const* fx)
{
    layer_matrices(nv, fx);
    const GpuVrEyeFx* f = fx[0];
    st_blend(false);
    st_depth_test(true);
    st_depth_mask(true);
    const float fl = -1.15f, ce = 2.4f, back = -7.0f, front = 3.0f, side = 4.5f;
    std::vector<ImmV> tris;
    tris.reserve(48);
    box_face(tris, -side, fl, front, side, fl, back, 1, rgba_f(0.075f, 0.07f, 0.085f, 1)); // floor
    box_face(tris, -side, ce, front, side, ce, back, 1, rgba_f(0.04f, 0.04f, 0.05f, 1));    // ceiling
    RwRGBA wall = rgba_f(0.055f, 0.05f, 0.065f, 1);
    box_face(tris, -side, fl, back, side, ce, back, 2, wall); // far wall
    box_face(tris, -side, fl, front, side, ce, front, 2, wall);
    RwRGBA sides = rgba_f(0.06f, 0.055f, 0.07f, 1);
    box_face(tris, -side, fl, front, -side, ce, back, 0, sides);
    box_face(tris, side, fl, front, side, ce, back, 0, sides);
    // A darker frame just behind the screen.
    GpuVrQuad frame = f->screen;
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
    RwRGBA fc = rgba_f(0.01f, 0.01f, 0.012f, 1);
    ImmV fq[4] = { quad_vertex(frame, -1, -1, 0, 0, fc), quad_vertex(frame, 1, -1, 0, 0, fc),
                   quad_vertex(frame, 1, 1, 0, 0, fc), quad_vertex(frame, -1, 1, 0, 0, fc) };
    static const int k[6] = { 0, 1, 2, 0, 2, 3 };
    for (int i = 0; i < 6; i++)
        tris.push_back(fq[k[i]]);
    imm_draw(GL_TRIANGLES, tris.data(), (int)tris.size(), 0);
    draw_tex_quad(f->screen, s_hud.tex, RwRGBA{ 255, 255, 255, 255 });
}

static void draw_fade(const float* c)
{
    identity_matrices();
    st_depth_test(false);
    st_cull(false);
    st_color_mask(true, true, true, true);
    st_blend(true);
    st_blend_func(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    imm_rect(-1, -1, 1, 1, rgba_f(c[0], c[1], c[2], c[3] > 1 ? 1 : c[3]), 0, false);
}

// Draws one eye (nv 1) or both (nv 2, multiview) into the bound framebuffer.
static void render_views(int nv, const float* eyeViews, const float* tans, const GpuVrEyeFx* const* fxs, int w, int h)
{
    st_viewport(0, 0, w, h);
    st_scissor(false);
    st_depth_mask(true);
    st_color_mask(true, true, true, true);
    const GpuVrEyeFx* fx = fxs[0];
    bool world = !fx || fx->world;
    if (world)
        glClearColor(s_vrClear.red / 255.0f, s_vrClear.green / 255.0f, s_vrClear.blue / 255.0f, 1.0f);
    else
        glClearColor(0.02f, 0.02f, 0.025f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); // also: nothing loaded from memory on a tiler
    if (world && !s_vrRecs.empty())
    {
        replay(nv, eyeViews, tans);
    }
    if (fx && fx->room && s_hud.fbo)
    {
        draw_room(nv, fxs);
    }
    if (fx && fx->dim > 0.001f)
    {
        float d[4] = { 0, 0, 0, fx->dim };
        draw_fade(d);
    }
    if (fx && fx->hud.on && s_hud.fbo)
    {
        // HUD quad layer: premultiplied, over the world, no depth.
        layer_matrices(nv, fxs);
        st_depth_test(false);
        st_depth_mask(false);
        st_blend(true);
        st_blend_func(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        float a = fx->hud.alpha;
        draw_tex_quad(fx->hud, s_hud.tex, rgba_f(a, a, a, a));
        st_depth_mask(true);
    }
    if (fx && fx->fade[3] > 0.001f)
    {
        draw_fade(fx->fade);
    }
    if (fx && (fx->brightness < 0.99f || fx->brightness > 1.01f))
    {
        brightness_pass(fx->brightness, w, h);
        st_color_mask(true, true, true, true);
    }
}

// Multiview pass state (gpu_mv_*).
struct MvFb
{
    GLuint color, depth, fbo;
    int msaa;
    bool ok;
};
struct MvStash
{
    bool have, hasFx;
    float view[16], tans[4];
    GpuVrEyeFx fx;
};
static std::vector<MvFb> s_mvFbs;
static GLuint s_mvOwnColor, s_mvOwnDepth;
static int s_mvOwnW, s_mvOwnH;
static bool s_mvOwnDepthUsed;
static GLuint s_mvColorCur;
static MvStash s_mvStash[2];
static float s_mvUserProjs[32], s_mvUserViews[32];

static void render_mv_pass();

void gpu_vr_render_eye(int eye, const float* eyeView, const float* t, const GpuVrEyeFx* fx)
{
    if (!s_gl || eye < 0 || eye > 1)
    {
        return;
    }
    if (s_mvActive)
    {
        // Multiview: keep eye 0's parameters; eye 1 draws both views in one pass.
        MvStash& m = s_mvStash[eye];
        m.have = true;
        memcpy(m.view, eyeView, sizeof(m.view));
        memcpy(m.tans, t, sizeof(m.tans));
        m.hasFx = fx != NULL;
        if (fx)
            m.fx = *fx;
        if (eye == 1)
        {
            if (!s_mvStash[0].have)
                s_mvStash[0] = m;
            render_mv_pass();
        }
        return;
    }
    if (!s_eye[eye].fbo)
    {
        return;
    }
    cache_reset(); // the runtime (image acquire) may have touched GL state
    EyeFb& f = s_eye[eye];
    PcRaster* prevTarget = s_target;
    s_target = NULL; // eyes are upright like the window: no flip, normal culling
    update_mv_draw();
    bool depthDirect = false;
    GLuint finalFb = eye_final_fb(eye, fx, &depthDirect);
    GLuint drawFb = s_msMode == MS_BLIT ? f.msFbo : finalFb;
    s_eyeOut[eye].lastFinal = finalFb;
    s_eyeOut[eye].mvColor = 0;
    st_fbo(drawFb);
    const GpuVrEyeFx* fxs[2] = { fx, fx };
    render_views(1, eyeView, t, fxs, s_eyeW, s_eyeH);
    if (s_msMode == MS_BLIT)
    {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, f.msFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, finalFb);
        C.fbo = ~0u;
        glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, 0, 0, s_eyeW, s_eyeH, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (s_eyeOut[eye].ext && fx->extDepth && !s_depthBlitFailed && ms_depth_match(fx->extDepth))
        {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, f.msFbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, finalFb);
            C.fbo = ~0u;
            while (glGetError() != GL_NO_ERROR)
            {
            }
            glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, 0, 0, s_eyeW, s_eyeH, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
            if (glGetError() != GL_NO_ERROR)
            {
                s_depthBlitFailed = true;
                pc_log("[vr] MSAA depth can't be copied to the runtime's depth image (format differs); depth layer stays clear");
            }
        }
        st_fbo(f.msFbo);
        invalidate(true, true); // the MSAA buffers are resolved: never stored
    }
    else if (!depthDirect)
    {
        invalidate(false, true); // our own depth: transient
    }
    s_target = prevTarget;
    update_mv_draw();
    st_fbo(cur_fbo());
    set_viewport();
    game_matrices();
}

// ---- multiview hooks (optional, gpu.h)
bool gpu_mv_supported() { return s_gl != NULL && s_extMultiview; }

static void free_mv()
{
    for (MvFb& m : s_mvFbs)
        delete_fbo(m.fbo);
    s_mvFbs.clear();
    if (s_mvOwnColor)
        glDeleteTextures(1, &s_mvOwnColor);
    if (s_mvOwnDepth)
        glDeleteTextures(1, &s_mvOwnDepth);
    s_mvOwnColor = s_mvOwnDepth = 0;
    s_mvOwnW = s_mvOwnH = 0;
    s_mvActive = false;
    s_mvFbo = 0;
    for (int e = 0; e < 2; e++)
        s_eyeOut[e].mvColor = 0;
}

static void ensure_own_arrays(int w, int h)
{
    if (s_mvOwnColor && s_mvOwnW == w && s_mvOwnH == h)
        return;
    // Drop the FBOs made around the old arrays.
    for (size_t i = 0; i < s_mvFbs.size();)
    {
        if (s_mvFbs[i].color == s_mvOwnColor || s_mvFbs[i].depth == s_mvOwnDepth)
        {
            delete_fbo(s_mvFbs[i].fbo);
            s_mvFbs.erase(s_mvFbs.begin() + (long)i);
        }
        else
            i++;
    }
    if (s_mvOwnColor)
        glDeleteTextures(1, &s_mvOwnColor);
    if (s_mvOwnDepth)
        glDeleteTextures(1, &s_mvOwnDepth);
    glGenTextures(1, &s_mvOwnColor);
    glBindTexture(GL_TEXTURE_2D_ARRAY, s_mvOwnColor);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_RGBA8, w, h, 2);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glGenTextures(1, &s_mvOwnDepth);
    glBindTexture(GL_TEXTURE_2D_ARRAY, s_mvOwnDepth);
    glTexStorage3D(GL_TEXTURE_2D_ARRAY, 1, GL_DEPTH_COMPONENT24, w, h, 2);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
    s_mvOwnW = w, s_mvOwnH = h;
}

static void mv_attach(GLenum att, GLuint tex, int msaa)
{
    if (msaa > 1)
        glFramebufferTextureMultisampleMultiviewOVR(GL_FRAMEBUFFER, att, tex, 0, msaa, 0, 2);
    else
        glFramebufferTextureMultiviewOVR(GL_FRAMEBUFFER, att, tex, 0, 0, 2);
}

// Binds the runtime's 2-layer colour/depth arrays (questvr ARRAY layout:
// qvr_acquire_views; layer 0 left, 1 right) or our own (0 names) for a
// multiview pass, msaa > 1 with multisampled render-to-texture (questvr's
// msaa_render_samples; the swapchain stays 1x). Clears colour (the screen's)
// and depth. Inside the pass, gpu_vr_render_eye(0, ...) then (1, ...) replays
// the recorded frame and the layers into both views at once, and direct draws
// use gpu_mv_set_views' matrices.
bool gpu_mv_begin(unsigned int colorArray, unsigned int depthArray, int w, int h, int msaa)
{
    if (!gpu_mv_supported() || w <= 0 || h <= 0)
    {
        return false;
    }
    if (s_mvActive)
    {
        gpu_mv_end();
    }
    cache_reset(); // the runtime (image acquire) may have touched GL state
    if (msaa > s_maxSamples)
        msaa = s_maxSamples;
    if (msaa > 1 && !s_extMultiviewMs)
    {
        static int warned;
        if (!warned++)
            pc_log("[gles3] no GL_OVR_multiview_multisampled_render_to_texture: multiview without MSAA");
        msaa = 0;
    }
    if (msaa < 2)
        msaa = 0;
    bool ownDepth = false;
    if (!colorArray || !depthArray)
    {
        ensure_own_arrays(w, h);
        if (!colorArray)
            colorArray = s_mvOwnColor;
        if (!depthArray)
        {
            depthArray = s_mvOwnDepth;
            ownDepth = true;
        }
    }
    MvFb* fb = NULL;
    for (MvFb& m : s_mvFbs)
    {
        if (m.color == colorArray && m.depth == depthArray && m.msaa == msaa)
        {
            fb = &m;
            break;
        }
    }
    if (!fb)
    {
        if (s_mvFbs.size() >= 8)
        {
            for (MvFb& m : s_mvFbs)
                delete_fbo(m.fbo);
            s_mvFbs.clear();
        }
        MvFb m;
        memset(&m, 0, sizeof(m));
        m.color = colorArray, m.depth = depthArray, m.msaa = msaa;
        glGenFramebuffers(1, &m.fbo);
        st_fbo(m.fbo);
        mv_attach(GL_COLOR_ATTACHMENT0, colorArray, msaa);
        mv_attach(GL_DEPTH_ATTACHMENT, depthArray, msaa);
        m.ok = fb_complete();
        if (!m.ok)
        {
            // A depth-stencil array.
            mv_attach(GL_DEPTH_ATTACHMENT, 0, msaa);
            mv_attach(GL_DEPTH_STENCIL_ATTACHMENT, depthArray, msaa);
            m.ok = fb_complete();
        }
        if (!m.ok)
        {
            pc_log("[gles3] multiview target %u/%u %dx%d (msaa %d) incomplete (0x%x)", colorArray, depthArray, w, h, msaa,
                   glCheckFramebufferStatus(GL_FRAMEBUFFER));
        }
        s_mvFbs.push_back(m);
        fb = &s_mvFbs.back();
    }
    if (!fb->ok)
    {
        st_fbo(cur_fbo());
        return false;
    }
    s_mvActive = true;
    s_mvFbo = fb->fbo;
    s_mvW = w, s_mvH = h;
    s_mvOwnDepthUsed = ownDepth;
    s_mvColorCur = colorArray;
    s_mvStash[0].have = s_mvStash[1].have = false;
    // Until gpu_mv_set_views: the game's projection in both views.
    float p[32], v[32];
    load_projection();
    memcpy(p, s_pProj, 64), memcpy(p + 16, s_pProj, 64);
    memcpy(v, kIdentity, 64), memcpy(v + 16, kIdentity, 64);
    memcpy(s_mvUserProjs, p, sizeof(p));
    memcpy(s_mvUserViews, v, sizeof(v));
    pipe_views(p, v);
    update_mv_draw();
    st_fbo(s_mvFbo);
    st_viewport(0, 0, w, h);
    st_scissor(false);
    st_depth_mask(true);
    st_color_mask(true, true, true, true);
    glClearColor(s_vrClear.red / 255.0f, s_vrClear.green / 255.0f, s_vrClear.blue / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    st_fbo(cur_fbo());
    set_viewport();
    return true;
}

// Direct draws in the pass: clip = projs2[view] * views2[view] * modelview.
void gpu_mv_set_views(const float* views2, const float* projs2)
{
    if (!s_mvActive || !views2 || !projs2)
    {
        return;
    }
    memcpy(s_mvUserProjs, projs2, sizeof(s_mvUserProjs));
    memcpy(s_mvUserViews, views2, sizeof(s_mvUserViews));
    pipe_views(projs2, views2);
}

static void render_mv_pass()
{
    PcRaster* prevTarget = s_target;
    s_target = NULL;
    update_mv_draw();
    st_fbo(s_mvFbo);
    float views[32], tans[8];
    const GpuVrEyeFx* fxs[2];
    for (int e = 0; e < 2; e++)
    {
        memcpy(views + e * 16, s_mvStash[e].view, 64);
        memcpy(tans + e * 4, s_mvStash[e].tans, 16);
        fxs[e] = s_mvStash[e].hasFx ? &s_mvStash[e].fx : NULL;
    }
    if (!fxs[0])
        fxs[0] = fxs[1];
    if (!fxs[1])
        fxs[1] = fxs[0];
    render_views(2, views, tans, fxs, s_mvW, s_mvH);
    for (int e = 0; e < 2; e++)
    {
        s_eyeOut[e].mvColor = s_mvColorCur;
        s_eyeOut[e].mvLayer = e;
        s_eyeOut[e].mvW = s_mvW, s_eyeOut[e].mvH = s_mvH;
        s_mvStash[e].have = false;
    }
    s_target = prevTarget;
    update_mv_draw();
    pipe_views(s_mvUserProjs, s_mvUserViews);
    st_fbo(cur_fbo());
    set_viewport();
    game_matrices();
}

void gpu_mv_end()
{
    if (!s_mvActive)
    {
        return;
    }
    if (s_mvStash[0].have || s_mvStash[1].have)
    {
        // Only one eye was given: both views get it.
        if (!s_mvStash[1].have)
            s_mvStash[1] = s_mvStash[0];
        if (!s_mvStash[0].have)
            s_mvStash[0] = s_mvStash[1];
        render_mv_pass();
    }
    st_fbo(s_mvFbo);
    if (s_mvOwnDepthUsed)
    {
        invalidate(false, true); // our own depth array: transient
    }
    s_mvActive = false;
    s_mvFbo = 0;
    update_mv_draw();
    st_fbo(cur_fbo());
    set_viewport();
    game_matrices();
}

// ---- finish, debug saves, window present
// After both eyes: 0 glFlush (default), 1 glFinish, 2 nothing.
static int s_vrFinish;
void gpu_vr_set_finish(int mode) { s_vrFinish = mode; }
void gpu_vr_finish()
{
    if (!s_gl)
        return;
    if (s_vrFinish == 1)
        glFinish();
    else if (s_vrFinish == 0)
        glFlush();
}
unsigned int gpu_vr_hud_texture() { return s_hud.fbo ? s_hud.tex : 0; }

static bool save_bmp(GLuint fb, int w, int h, const char* path, bool opaque)
{
    if (w <= 0 || h <= 0)
        return false;
    std::vector<unsigned char> px((size_t)w * h * 4);
    st_fbo(fb);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    st_fbo(cur_fbo());
    SDL_Surface* surf = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ABGR8888);
    if (!surf)
    {
        return false;
    }
    for (int y = 0; y < h; y++)
    {
        unsigned char* row = (unsigned char*)surf->pixels + y * surf->pitch;
        memcpy(row, &px[(size_t)(h - 1 - y) * w * 4], (size_t)w * 4);
        for (int x = 0; opaque && x < w; x++)
        {
            row[x * 4 + 3] = 255;
        }
    }
    bool ok = SDL_SaveBMP(surf, path) == 0;
    SDL_FreeSurface(surf);
    return ok;
}

bool gpu_vr_save_eye(int eye, const char* path)
{
    if (!s_gl || eye < 0 || eye > 1)
    {
        return false;
    }
    const EyeOut& o = s_eyeOut[eye];
    if (o.mvColor)
    {
        // Multiview: a single-sample view of the eye's layer.
        GLuint fb = 0;
        glGenFramebuffers(1, &fb);
        st_fbo(fb);
        glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, o.mvColor, 0, o.mvLayer);
        bool ok = fb_complete() && save_bmp(fb, o.mvW, o.mvH, path, true);
        delete_fbo(fb);
        st_fbo(cur_fbo());
        return ok;
    }
    if (!s_eye[eye].fbo)
    {
        return false;
    }
    return save_bmp(o.lastFinal ? o.lastFinal : s_eye[eye].fbo, s_eyeW, s_eyeH, path, true);
}

// Saves the HUD buffer (debug: PC_VRHUDSHOT).
bool gpu_vr_save_hud(const char* path)
{
    if (!s_hud.fbo)
    {
        return false;
    }
    return save_bmp(s_hud.fbo, s_hud.w, s_hud.h, path, false);
}

// VR present: the window shows black (or the left eye with vr.mirror = 1, own
// eye buffers only), and the next frame's HUD starts clear.
static void vr_present_window()
{
    st_fbo(window_fbo());
    maybe_screenshot(); // PC_SHOT in VR: the HUD buffer
    st_fbo(0);
    st_viewport(0, 0, s_winW, s_winH);
    st_scissor(false);
    st_color_mask(true, true, true, true);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (s_vrMirror && s_eye[0].tex && !s_eyeOut[0].ext && !s_eyeOut[0].mvColor)
    {
        // A single-sample view of the eye texture (the eye's own FBO may be multisampled-render-to-texture).
        EyeFb& f = s_eye[0];
        if (!f.mirrorFbo)
        {
            glGenFramebuffers(1, &f.mirrorFbo);
            st_fbo(f.mirrorFbo);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, f.tex, 0);
        }
        int w = s_winW, h = s_winW * s_eyeH / (s_eyeW ? s_eyeW : 1);
        if (h > s_winH)
        {
            h = s_winH, w = s_winH * s_eyeW / (s_eyeH ? s_eyeH : 1);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, f.mirrorFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        C.fbo = ~0u;
        glBlitFramebuffer(0, 0, s_eyeW, s_eyeH, (s_winW - w) / 2, (s_winH - h) / 2, (s_winW + w) / 2, (s_winH + h) / 2,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }
    swap_window();
    GLuint hud = window_fbo();
    st_fbo(hud);
    st_viewport(0, 0, s_hud.w, s_hud.h);
    glClearColor(0, 0, 0, 0);
    st_depth_mask(true);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    st_fbo(cur_fbo());
    set_viewport();
}

#endif // PC_GPU_GLES3
