#pragma once

#include <cstdint>

// Our particle shader for retail (MD21) models' emitters (kb: modern-model-shaders, Particles): the seam between the
// model renderer and the Vulkan device, as SXC::ModelShader is for their batches. CM2SceneRender::DrawParticle announces a
// retail emitter it draws; the device draws it with our program pair (Shaders/Particle.vert, Particle.frag) when the
// setting is on: retail's particle programs (WoW Forever's particle_mod and particle_3colortex_3alphatex), the second and
// third textures with their scrolling coordinates, colorMult past 1 and EXP2's alpha cutoff per particle. 3.3.5 models'
// emitters keep the stock path. Main thread.
namespace SXC::ParticleShader {
    // The setting Model/OurParticleShader.
    bool OurShader();

    // Model/ParticleWind: how strongly our wind (the grass's wind grid, SXC::Grass::WindAt) drifts retail emitters that ask
    // for dynamic wind (flag 0x80000000; 156 in Seyri's export): the wind's strength (0..1, more in storms) x (1 + gust)
    // x this, in yd/s^2. Retail's callback scale isn't known. 0 turns it off (they then drift without wind, as their
    // static wind is ignored under the flag).
    float ParticleWind();
    // Model/ParticleAirWind: the wind's speed in yd/s at strength 1 for the particle editor's air wind (drag towards the
    // wind's velocity; CParticleEmitter2::m_sxcOverride.airWind).
    float ParticleAirWind();

    // FlashWOW: retail's soft particles. [Model] ParticleDepthFade: a retail emitter's particle fades out where the scene
    // behind it comes within [Model] ParticleDepthFadeDistance yards (ground, walls, water beds), as retail draws them,
    // instead of cutting a hard line where it meets them (the Worgen transformation's smoke, spell effects on slopes). The
    // device reads the scene's depth for it (Vulkan/SceneDepth, the copy the models' depth-based opacity already makes;
    // Particle.frag's DEPTH build).
    bool DepthFade();
    float DepthFadeDistance();
    // [Model] ParticleDepthFadeLegacy: 3.3.5-format emitters with one texture (spells\worgen_transform_fx.m2) are drawn by
    // our particle shader too while DepthFade is on (Particle_Mod: t0 x the vertex colour, as the stock records), so they
    // get the soft edges. Off: they keep the stock path, hard edges.
    bool DepthFadeLegacy();

    // Retail's particle program: 0 Particle_Mod (one texture), 1 the multi-texture one (flag 0x10000000: colour t0 x t1, or
    // x t2 too with kThreeColours; alpha t0 x t1 x t2; x2 each, x4 under kColourX4 / kAlphaX4).
    enum Program : uint32_t { kMod = 0, kMultiTexture = 1 };
    // The multi-texture program's material bits (Forever's c_genericParams[0].x: bit 0 the third texture's colour and colour
    // x4, bit 1 alpha x4), from the emitter's flags 0x40000000 (MultitexUse3Colors) and 0x20000000 (MultitexUseModx4)
    // [believed: which flag is which bit; the two are almost always set together, 3,264 / 3,269 emitters in Seyri's export].
    enum Bits : uint32_t { kThreeColours = 1u, kAlphaX4 = 2u };

    struct Batch {
        uint32_t program = kMod;
        uint32_t bits = 0;
        bool lit = false;          // the emitter is shaded (flag 0x1 clear): the stock model light, the particle facing the camera
        float colorMult = 1.0f;    // EXP2, past 1
        float alphaMult = 1.0f;    // EXP2 (the vertex alpha carries it already: 1 here; kept for the record)
        // A lit particle's normal, as the stock records light it: the world's up axis in view space (the view's third row,
        // CParticleEmitter2's s_particleNormal).
        float normal[3] = { 0.0f, 0.0f, 1.0f };
    };

    // Around one draw of a retail emitter our shader covers.
    void BeginDraw(const Batch& batch);
    void EndDraw();
    // The emitter being drawn now, if any.
    bool Drawing(Batch& batch);
}
