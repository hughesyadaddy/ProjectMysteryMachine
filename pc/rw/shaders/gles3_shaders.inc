// GLSL ES shaders for pc/rw/gpu_gles3.cpp (shard s5_gles3_renderer).
//
// One "uber" program replaces gpu_gl.cpp's fixed-function pipeline: MODULATE
// texturing, the material colour (clamp(colour + add) * material, see gpu.h),
// linear fog on the eye-space depth, the alpha test and (optionally) 4-weight
// skinning and GL_OVR_multiview2. gpu_gles3.cpp compiles the variants it needs
// at run time, prefixing each source with
//     #version 320 es        (300 es on an ES 3.0/3.1 context)
//     #define PC_TEX         textured (MODULATE)
//     #define PC_FOG         linear fog (GL_FOG_MODE GL_LINEAR, fog coordinate |z_eye|)
//     #define PC_ATEST       alpha test (glAlphaFunc)
//     #define PC_SKIN        GPU skinning, PC_MAX_BONES bones in the PcBones block
//     #define PC_MULTIVIEW   both eyes in one pass (GL_OVR_multiview2, 2 views)
//     #define PC_MAX_BONES n
// Vertex attributes: 0 position (2 or 3 floats; z = 0, w = 1 when absent),
// 1 colour (normalised RGBA8), 2 uv, 3 bone indices (4 ubytes), 4 bone weights.
// check_shaders.py validates every variant with glslangValidator.
//
// Kept as C++ raw strings so gpu_gles3.cpp builds self-contained (no build step).

static const char kPcGles3VS[] = R"GLSL(
#ifdef PC_MULTIVIEW
#extension GL_OVR_multiview2 : require
layout(num_views = 2) in;
#endif
precision highp float;
precision highp int;

layout(location = 0) in vec4 a_pos;
layout(location = 1) in vec4 a_col;
layout(location = 2) in vec2 a_uv;
#ifdef PC_SKIN
layout(location = 3) in vec4 a_bidx;
layout(location = 4) in vec4 a_bw;
// Bone b: rows 3b..3b+2 of its 3x4 skin matrix (bind pose -> object space).
layout(std140) uniform PcBones
{
    vec4 u_bones[PC_MAX_BONES * 3];
};
#endif

#ifdef PC_MULTIVIEW
uniform mat4 u_projs[2]; // per view projection
uniform mat4 u_views[2]; // per view, applied after the modelview
#else
uniform mat4 u_proj;
#endif
uniform mat4 u_mv;
uniform mediump vec4 u_add; // gpu.h addColor
uniform mediump vec4 u_mat; // gpu.h matColor

out mediump vec4 v_col;
#ifdef PC_TEX
out highp vec2 v_uv;
#endif
#ifdef PC_FOG
uniform vec2 u_fog; // fog end, 1 / (end - start)
out mediump float v_fog;
#endif

#ifdef PC_SKIN
vec3 pc_bone(float index, vec4 p)
{
    int b = int(index + 0.5) * 3;
    return vec3(dot(u_bones[b], p), dot(u_bones[b + 1], p), dot(u_bones[b + 2], p));
}
#endif

void main()
{
    vec4 p = vec4(a_pos.xyz, 1.0);
#ifdef PC_SKIN
    // Weights of out-of-range bones were zeroed when the arrays were cached.
    vec3 s = a_bw.x * pc_bone(a_bidx.x, p) + a_bw.y * pc_bone(a_bidx.y, p) +
             a_bw.z * pc_bone(a_bidx.z, p) + a_bw.w * pc_bone(a_bidx.w, p);
    p = vec4(s, 1.0);
#endif
    vec4 eye = u_mv * p;
#ifdef PC_MULTIVIEW
    eye = u_views[gl_ViewID_OVR] * eye;
    gl_Position = u_projs[gl_ViewID_OVR] * eye;
#else
    gl_Position = u_proj * eye;
#endif
    v_col = vec4(min(a_col.rgb + u_add.rgb, vec3(1.0)) * u_mat.rgb, a_col.a * u_mat.a);
#ifdef PC_TEX
    v_uv = a_uv;
#endif
#ifdef PC_FOG
    v_fog = clamp((u_fog.x - abs(eye.z)) * u_fog.y, 0.0, 1.0);
#endif
    gl_PointSize = 1.0;
}
)GLSL";

static const char kPcGles3FS[] = R"GLSL(
precision mediump float;
precision highp int;

in mediump vec4 v_col;
#ifdef PC_TEX
in highp vec2 v_uv;
uniform lowp sampler2D u_tex;
#endif
#ifdef PC_FOG
in mediump float v_fog;
uniform mediump vec3 u_fogColor;
#endif
#ifdef PC_ATEST
uniform int u_alphaFunc;       // RenderWare: 1 never, 2 less, 3 equal, 4 lequal, 5 greater, 6 notequal, 7 gequal
uniform highp float u_alphaRef; // 0..1
#endif

layout(location = 0) out vec4 o_col;

void main()
{
    vec4 c = v_col;
#ifdef PC_TEX
    c *= texture(u_tex, v_uv);
#endif
#ifdef PC_FOG
    // Fixed-function fog: colour only, alpha untouched (the alpha test below sees it unfogged).
    c.rgb = mix(u_fogColor, c.rgb, v_fog);
#endif
#ifdef PC_ATEST
    highp float a = c.a;
    bool pass;
    if (u_alphaFunc == 5)
        pass = a > u_alphaRef;
    else if (u_alphaFunc == 7)
        pass = a >= u_alphaRef;
    else if (u_alphaFunc == 2)
        pass = a < u_alphaRef;
    else if (u_alphaFunc == 4)
        pass = a <= u_alphaRef;
    else if (u_alphaFunc == 3)
        pass = a == u_alphaRef;
    else if (u_alphaFunc == 6)
        pass = a != u_alphaRef;
    else
        pass = u_alphaFunc != 1;
    if (!pass)
        discard;
#endif
    o_col = c;
}
)GLSL";
