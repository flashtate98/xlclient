#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our particle pixel shader for retail (MD21) emitters (Vulkan/Pipelines: FragmentProgram::Particle; kb:
// modern-model-shaders, Particles): retail's particle programs as WoW Forever's Metal sources have them.
//   Particle_Mod (kProgram 0): t0 x colorMult x the vertex colour; the alpha t0.a x the vertex alpha.
//   particle_3colortex_3alphatex (kProgram 1, the multi-texture emitters): t0 x t1 (x t2 with kBits 1), its alpha
//     t0.a x t1.a x t2.a; the colour x2 (x4 with kBits 1) x colorMult x the vertex colour, the alpha x2 (x4 with kBits 2)
//     x the vertex alpha. (WebWowViewerCpp's version leaves the x2 out.)
// Both cut the pixel where the textures' alpha is below the particle's alpha cutoff (EXP2, per particle), then the
// render state's alpha test (misc.x), then the stock fog toward the fog colour (p2). EXP2's alphaMult is in the vertex
// alpha already (CParticleEmitter2::InterpolateAllTracks); colorMult past 1 here (the push block's first column, x).
// TODO(modern-model-shaders): the _UV program (TXAC: the layers' texture transforms), refraction (flag 0x100000),
// retail's lighting model and depth fade for particles.

layout(constant_id = 0) const int  kProgram = 0;
layout(constant_id = 1) const int  kBits    = 0;
layout(constant_id = 2) const bool kLit     = false;

layout(location = 0) in vec4 inColor;
layout(location = 1) in vec2 inTex0;
layout(location = 2) in vec2 inTex1;
layout(location = 3) in vec2 inTex2;
layout(location = 4) in float inCutoff;
layout(location = 5) in float inFog;
layout(location = 6) in vec3 inView;
layout(location = 7) in vec3 inLight;

layout(location = 0) out vec4 oC0;

layout(set = 0, binding = 0) uniform sampler2D s0;
layout(set = 0, binding = 1) uniform sampler2D s1;
layout(set = 0, binding = 2) uniform sampler2D s2;

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Lights.glsl"
#include "Push.glsl"

void main()
{
    // Lit (the emitter is shaded): the stock light with our lamps (Lights.glsl, set 3), the world's up axis as the normal as
    // the stock records take it; then saturate(colour x light + c29) as they do. First: its derivatives want uniform flow.
    vec4 lit = LightsModelColor(vec4(inLight, 1.0), vec4(inView, 1.0), vec4(pc.xform[1].xyz, 1.0));
    vec4 vertexColour = kLit ? clamp(inColor * vec4(lit.rgb, 1.0) + regs.v[29], 0.0, 1.0) : inColor;

    vec4 t0 = texture(s0, inTex0);
    vec3 colour;
    float alpha;
    float mask;

    if (kProgram == 0)
    {
        colour = t0.rgb;
        alpha = t0.a;
        mask = t0.a;
    }
    else
    {
        vec4 t1 = texture(s1, inTex1);
        vec4 t2 = texture(s2, inTex2);
        vec4 m = t0 * t1;
        bool three = (kBits & 1) != 0;
        m = three ? m * t2 : vec4(m.rgb, m.a * t2.a);
        colour = m.rgb * (three ? 4.0 : 2.0);
        alpha = m.a * ((kBits & 2) != 0 ? 4.0 : 2.0);
        mask = m.a;
    }

    // EXP2's alpha cutoff: retail's step(cutoff, the textures' alpha).
    if (mask < inCutoff)
    {
        discard;
    }

    colour *= pc.xform[0].x * vertexColour.rgb;
    alpha = clamp(alpha * vertexColour.a, 0.0, 1.0);

    // The render state's alpha test (the blend mode's key; CM2SceneRender::SetupMaterial).
    if (regs.misc.x > 0.0 && alpha < regs.misc.x)
    {
        discard;
    }

    colour = mix(regs.p[2].rgb, colour, inFog);
    oC0 = vec4(colour, alpha);
}
