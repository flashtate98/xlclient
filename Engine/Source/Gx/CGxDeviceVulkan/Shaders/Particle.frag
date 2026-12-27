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
// FlashWOW: retail's soft particles (the DEPTH build, FragmentProgram::ParticleDepth): the particle fades out as the scene
// behind it comes within the fade distance, read from the scene's depth (Vulkan/SceneDepth), so it meets the ground or a
// wall without a hard line.
// TODO(modern-model-shaders): the _UV program (TXAC: the layers' texture transforms), refraction (flag 0x100000),
// retail's lighting model.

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

#if DEPTH
// The scene's depth as it stood before the particles (Vulkan/SceneDepth), by pixel; set 2 as the depth-faded models'.
layout(set = 2, binding = 0) uniform sampler2D sceneDepth;

// The view distance (yd) of a window depth: the native projection (the push block's third column: P22, P32, P23, P33) solved
// for the view's z, with the viewport's depth range (the fourth column's x, y); as Model.frag's DEPTH build.
float ViewDistance(float d)
{
    float ndc = (d - pc.xform[3].x) / max(pc.xform[3].y - pc.xform[3].x, 1e-6);
    vec4 p = pc.xform[2];
    float denominator = ndc * p.z - p.x;
    return abs(denominator) > 1e-8 ? abs((p.y - ndc * p.w) / denominator) : 1e9;
}

// 0 where the scene touches the particle .. 1 a fade distance or more behind it (smoothed).
float DepthFade()
{
    float gap = ViewDistance(texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r) - ViewDistance(gl_FragCoord.z);
    float t = clamp(gap / max(pc.xform[3].z, 0.01), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
#endif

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

#if DEPTH
    // The soft edge, by the blend mode (the fourth column's w): the alpha; the colour and alpha where the colour is added
    // without it; towards white for a multiply (Mod), towards grey for Mod2x.
    float fade = DepthFade();
    float mode = pc.xform[3].w;
    if (mode < 0.5)
    {
        alpha *= fade;
    }
    else if (mode < 1.5)
    {
        colour *= fade;
        alpha *= fade;
    }
    else
    {
        colour = mix(vec3(mode < 2.5 ? 1.0 : 0.5), colour, fade);
        alpha *= fade;
    }
#endif

    oC0 = vec4(colour, alpha);
}
