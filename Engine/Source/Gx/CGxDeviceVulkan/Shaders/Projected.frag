#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our projected-texture pixel shader for retail (MD21) models' projected batches (Vulkan/Pipelines:
// FragmentProgram::Projected; SXC::ProjectedShader; kb: modern-model-shaders): retail's proj_* programs as WoW Forever's
// Metal sources have them -
//   one texture (proj_opaque / proj_add_single_texture): t0;
//   two (proj_two_texture): t0 x t1 x 2;   three (proj_three_texture): t0 x t1 x t2 x 4 (colour and alpha);
// t0 and t1 through their texture transforms (the push block's xform: t0 in columns 0-1, t1 in 2-3, xyz), t2 at the
// projected coordinates [believed: retail reads a third coordinate set]; times the projection's colour and retail's height fade
// saturate(min(6h, 6 - 6h)) (3.3.5 had a falloff texture in stage 1). Nothing outside the box: retail draws a decal
// volume, 3.3.5 paints whole terrain squares, where a wrapping texture repeated in steps (Seyri 2026-11-30). Then the
// render state's alpha test (misc.x) and the stock fog (p2).
// TODO(modern-model-shaders): the polar and spherical mappings (c_texTransformParams), retail's lighting.

layout(constant_id = 0) const int  kTextures = 1;
layout(constant_id = 1) const bool kLit      = false;

layout(location = 0) in vec4 inColor;
layout(location = 1) in vec2 inBox;
layout(location = 2) in float inHeight;
layout(location = 3) in float inFog;

layout(location = 0) out vec4 oC0;

layout(set = 0, binding = 0) uniform sampler2D s0;
layout(set = 0, binding = 1) uniform sampler2D s1;
layout(set = 0, binding = 2) uniform sampler2D s2;

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Push.glsl"

vec2 Transform(int column, vec2 uv)
{
    vec3 t = vec3(uv, 1.0);
    return vec2(dot(pc.xform[column].xyz, t), dot(pc.xform[column + 1].xyz, t));
}

void main()
{
    // Nothing outside the projected mesh: the UV range its vertices span (the push block's fourth components: min u, min v,
    // max u, max v; the projection reproduces the mesh's UVs) and the box's height. (Positions here are in camera space,
    // rotated with the view: a box there turned with the camera, Seyri 2026-11-30.)
    vec2 boxMin = vec2(pc.xform[0].w, pc.xform[1].w);
    vec2 boxMax = vec2(pc.xform[2].w, pc.xform[3].w);
    if (any(lessThan(inBox, boxMin)) || any(greaterThan(inBox, boxMax)) || inHeight < 0.0 || inHeight > 1.0)
    {
        discard;
    }

    vec4 m = texture(s0, Transform(0, inBox));

    if (kTextures >= 2)
    {
        m *= texture(s1, Transform(2, inBox));
    }

    if (kTextures >= 3)
    {
        m *= texture(s2, inBox);
    }

    m *= kTextures >= 3 ? 4.0 : (kTextures == 2 ? 2.0 : 1.0);

    float fade = clamp(min(6.0 * inHeight, 6.0 - 6.0 * inHeight), 0.0, 1.0);
    vec3 colour = m.rgb * inColor.rgb * fade;
    float alpha = clamp(m.a * inColor.a * fade, 0.0, 1.0);

    if (regs.misc.x > 0.0 && alpha < regs.misc.x)
    {
        discard;
    }

    colour = mix(regs.p[2].rgb, colour, inFog);
    oC0 = vec4(colour, alpha);
}
