#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our model vertex shader for retail (MD21) models (Vulkan/Pipelines: VertexProgram::Model; kb: model-uber-shader), in
// place of the translated stock and Cataclysm model vertex records. One shader for every batch, chosen by specialization
// constants; the engine's registers read here and in Model.frag only (as the stock Diffuse_* records read them):
//   v2..v5    the projection             v10, v11, v12  the sun's colour, the ambient, the sun's direction (view space)
//   v6, v7    texture matrix 0 (T1)      v17..v20       the stock local lights' colours
//   v8, v9    texture matrix 1 (T2)      v21..v24       ... their positions (view space)
//   v28, v29  the colour and emissive    v25..v27       ... their attenuation (constant, linear, quadratic)
//   v30       fog: scale, offset, power  v31..         bone palettes, three rows each (world x view; v31..v33 alone
//   v224..v235 the sun shadow's cascades                 without bones)
// The light is Model.frag's, per pixel (Seyri 2026-11-30); this shader passes the view position and normal. The texture
// coordinates follow retail's vertex shader names (Diffuse_[EdgeFade_]S1_S2_S3): T1 the first UV set through matrix 0, T2
// the second through matrix 1, Env a sphere map of the reflection (the stock env shaders' maths). The edge fade is
// retail's Diffuse_EdgeFade_* (DXBC disassembly of WoW Forever's): visibility = pow(saturate((min(|N.V|, 1) - y) / (x - y)),
// z), x, y, z the material's EDGF in the push block's first column.

layout(constant_id = 0) const int  kCombiner   = 0;
layout(constant_id = 1) const int  kSources    = 255;   // the four stages' coordinates, 2 bits each: 0 T1, 1 T2, 2 Env, 3 none
layout(constant_id = 2) const bool kEdgeFade   = false;
layout(constant_id = 3) const int  kBones      = 0;     // 0 the c31 matrix, 1 one bone, 2 four weights
layout(constant_id = 4) const bool kLit        = false;
layout(constant_id = 5) const int  kLights     = 0;
layout(constant_id = 6) const int  kShadowMode = 0;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 4) in vec2 inTex0;
layout(location = 5) in vec2 inTex1;
layout(location = 6) in vec4 inWeights;
layout(location = 7) in vec4 inIndices;

layout(location = 1) out float outEdge;   // the edge fade's visibility (1 without)
layout(location = 2) out vec2 outTex0;
layout(location = 3) out vec2 outTex1;
layout(location = 4) out vec2 outTex2;
layout(location = 5) out vec3 outView;     // the view-space position
layout(location = 6) out vec3 outNormal;   // the view-space normal
layout(location = 7) out vec4 outShadow0;  // the cascades' coordinates (w: the far one's, CShadowCache)
layout(location = 8) out vec4 outShadow1;
layout(location = 9) out vec4 outShadow2;
layout(location = 10) out float outFog;    // 1 clear, 0 all fog
layout(location = 11) out vec2 outTex3;    // the fourth stage (the masked crossfade's mask)

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Push.glsl"

// D3D9's pow: 0 at 0.
float DxPow(float x, float y) { return x == 0.0 ? 0.0 : exp2(y * log2(abs(x))); }

int Source(int stage) { return (kSources >> (2 * stage)) & 3; }

vec2 Matrix(int row, vec2 uv)
{
    vec3 t = vec3(uv, 1.0);
    return vec2(dot(regs.v[row].xyw, t), dot(regs.v[row + 1].xyw, t));
}

vec2 Coordinates(int stage, vec2 sphere)
{
    int source = Source(stage);
    return source == 0 ? Matrix(6, inTex0) : source == 1 ? Matrix(8, inTex1) : source == 2 ? sphere : vec2(0.0);
}

void main()
{
    // The bones as the stock permutations take them: three rows of the palette from c31 per bone (USCALED indices x 3).
    vec4 row0, row1, row2;

    if (kBones == 2)
    {
        ivec4 i = ivec4(inIndices + 0.5) * 3 + 31;
        row0 = regs.v[i.x] * inWeights.x + regs.v[i.y] * inWeights.y + regs.v[i.z] * inWeights.z + regs.v[i.w] * inWeights.w;
        row1 = regs.v[i.x + 1] * inWeights.x + regs.v[i.y + 1] * inWeights.y + regs.v[i.z + 1] * inWeights.z + regs.v[i.w + 1] * inWeights.w;
        row2 = regs.v[i.x + 2] * inWeights.x + regs.v[i.y + 2] * inWeights.y + regs.v[i.z + 2] * inWeights.z + regs.v[i.w + 2] * inWeights.w;
    }
    else if (kBones == 1)
    {
        int i = int(inIndices.x + 0.5) * 3 + 31;
        row0 = regs.v[i];
        row1 = regs.v[i + 1];
        row2 = regs.v[i + 2];
    }
    else
    {
        row0 = regs.v[31];
        row1 = regs.v[32];
        row2 = regs.v[33];
    }

    vec4 position = vec4(inPosition, 1.0);
    vec4 view = vec4(dot(row0, position), dot(row1, position), dot(row2, position), 1.0);
    vec4 clip = vec4(dot(regs.v[2], view), dot(regs.v[3], view), dot(regs.v[4], view), dot(regs.v[5], view));
    // D3D clip space has +y up, Vulkan +y down; z is already in [0, 1].
    gl_Position = vec4(clip.x, -clip.y, clip.z, clip.w);

    vec3 n = vec3(dot(row0.xyz, inNormal), dot(row1.xyz, inNormal), dot(row2.xyz, inNormal));
    n = dot(n, n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
    vec3 eye = normalize(view.xyz);

    // The texture coordinates: the env shaders' sphere map (-reflect, z + 1, normalised, x 0.5 + 0.5).
    vec2 sphere = normalize(-reflect(eye, n) + vec3(0.0, 0.0, 1.0)).xy * 0.5 + 0.5;
    outTex0 = Coordinates(0, sphere);
    outTex1 = Coordinates(1, sphere);
    // FlashWOW: a third texture a two-texture combiner doesn't read is a mask (Model.frag): the first UV set as it is, not
    // moved by t0's texture transform (a scrolling swirl keeps its ring still).
    const bool kReadsT2 = kCombiner == 15 || kCombiner == 19 || kCombiner == 25 || kCombiner == 26 || kCombiner == 27 ||
                          kCombiner == 28 || kCombiner == 35;
    outTex2 = (!kReadsT2 && Source(2) == 0) ? inTex0 : Coordinates(2, sphere);
    outTex3 = Coordinates(3, sphere);

    // Retail's edge fade.
    outEdge = 1.0;

    if (kEdgeFade)
    {
        float facing = min(abs(dot(-eye, n)), 1.0);
        float range = pc.xform[0].x - pc.xform[0].y;
        range = abs(range) < 0.000001 ? 0.000001 : range;
        outEdge = DxPow(clamp((facing - pc.xform[0].y) / range, 0.0, 1.0), pc.xform[0].z);
    }

    outView = view.xyz;
    outNormal = n;

    // The fog factor as the stock computes it.
    outFog = min(DxPow(max(view.z * regs.v[30].x + regs.v[30].y, 0.0), regs.v[30].z), 1.0);

    // The cascades, as the WMO shader reads them (CShadowCache).
    outShadow0 = vec4(0.0);
    outShadow1 = vec4(0.0);
    outShadow2 = vec4(0.0);

    if (kShadowMode >= 1)
    {
        outShadow0.xyz = vec3(dot(view, regs.v[224]), dot(view, regs.v[225]), dot(view, regs.v[226]));
    }

    if (kShadowMode >= 2)
    {
        outShadow1.xyz = vec3(dot(view, regs.v[227]), dot(view, regs.v[228]), dot(view, regs.v[229]));
        outShadow2.xyz = vec3(dot(view, regs.v[230]), dot(view, regs.v[231]), dot(view, regs.v[232]));
        outShadow0.w = dot(view, regs.v[233]);
        outShadow1.w = dot(view, regs.v[234]);
        outShadow2.w = dot(view, regs.v[235]);
    }
}
