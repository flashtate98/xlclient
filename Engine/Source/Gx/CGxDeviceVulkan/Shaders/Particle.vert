#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our particle vertex shader for retail (MD21) emitters (Vulkan/Pipelines: VertexProgram::Particle; kb:
// modern-model-shaders, Particles), in place of the stock CDiffuse_T1 records the particle effects bind. The vertices
// (CParticleEmitter2::RenderParticles, PNCT2) are built in view space; the engine's registers as the stock records read
// them:
//   v2..v5    the projection             v10, v11, v12  the sun's colour, the ambient, the sun's direction (view space)
//   v6, v7    texture matrix 0           v29            the emissive
//   v30       fog: scale, offset, power  v31..v33       the world x view rows (identity for particles)
// The colour as the stock records give it: the vertex colour unlit; lit, saturate(colour x saturate(the sun's N.L x c10 +
// c11) + c29) with N the world's up axis in view space (the push block's second column, CParticleEmitter2's
// s_particleNormal) - the light passed on apart, so Particle.frag adds our lamps to it first. The second texture's coordinates come in texcoord1, the third's and the particle's alpha cutoff
// (EXP2) in the normal (AddVertex).

layout(constant_id = 0) const int  kProgram = 0;   // 0 Particle_Mod, 1 multi-texture
layout(constant_id = 1) const int  kBits    = 0;
layout(constant_id = 2) const bool kLit     = false;

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inLayer3;   // the third texture's coordinates, the alpha cutoff
layout(location = 2) in vec4 inColor;
layout(location = 4) in vec2 inTex0;
layout(location = 5) in vec2 inTex1;

layout(location = 0) out vec4 outColor;
layout(location = 1) out vec2 outTex0;
layout(location = 2) out vec2 outTex1;
layout(location = 3) out vec2 outTex2;
layout(location = 4) out float outCutoff;
layout(location = 5) out float outFog;
layout(location = 6) out vec3 outView;   // the view-space position (our lights, Particle.frag)
layout(location = 7) out vec3 outLight;  // lit: the stock light (the sun, the ambient), before the particle's colour

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Push.glsl"

// D3D9's pow: 0 at 0.
float DxPow(float x, float y) { return x == 0.0 ? 0.0 : exp2(y * log2(abs(x))); }

void main()
{
    vec4 position = vec4(inPosition, 1.0);
    vec4 view = vec4(dot(regs.v[31], position), dot(regs.v[32], position), dot(regs.v[33], position), 1.0);
    vec4 clip = vec4(dot(regs.v[2], view), dot(regs.v[3], view), dot(regs.v[4], view), dot(regs.v[5], view));
    gl_Position = vec4(clip.x, -clip.y, clip.z, clip.w);

    outFog = min(DxPow(max(view.z * regs.v[30].x + regs.v[30].y, 0.0), regs.v[30].z), 1.0);

    vec3 t = vec3(inTex0, 1.0);
    outTex0 = vec2(dot(regs.v[6].xyw, t), dot(regs.v[7].xyw, t));
    outTex1 = inTex1;
    outTex2 = inLayer3.xy;
    outCutoff = inLayer3.z;
    outView = view.xyz;
    outColor = inColor;
    outLight = vec3(1.0);

    // Lit: the stock light; Particle.frag adds our lamps and applies saturate(colour x light + c29).
    if (kLit)
    {
        vec3 up = pc.xform[1].xyz;
        vec3 n = vec3(dot(regs.v[31].xyz, up), dot(regs.v[32].xyz, up), dot(regs.v[33].xyz, up));
        n = dot(n, n) > 0.0 ? normalize(n) : vec3(0.0, 0.0, 1.0);
        outLight = clamp(clamp(dot(-regs.v[12].xyz, n), 0.0, 1.0) * regs.v[10].xyz + regs.v[11].xyz, 0.0, 1.0);
    }
}
