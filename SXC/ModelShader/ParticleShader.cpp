#include "SXC/ModelShader/ParticleShader.h"

#include "SXC/Settings/Settings.h"

namespace {
    bool s_drawing = false;
    SXC::ParticleShader::Batch s_batch;

    SXC::Settings::Bool& Setting() {
        static SXC::Settings::Bool s_setting("Model", "OurParticleShader", true, "Our particle shader (Vulkan)",
            "Draw retail (MD21) models' particle emitters with our own shader (kb: modern-model-shaders, Particles): retail's "
            "particle programs with all three textures and their scrolling, colorMult past 1 and the alpha cutoff per particle. "
            "Off: the stock path (the first two textures, the fixed-function stages). 3.3.5 models always take the stock path.");
        return s_setting;
    }
}

namespace SXC::ParticleShader {
    bool OurShader() {
        return Setting().Get();
    }

    float ParticleAirWind() {
        static SXC::Settings::Float s_setting("Model", "ParticleAirWind", 3.0f, 0.0f, 20.0f, "Particles: air wind speed (yd/s)",
            "The wind's speed at strength 1 for emitters the particle editor gives air wind: they drift towards the wind's "
            "strength x (1 + gust) x this, as fast as their drag lets them. The physics bodies' default is the same, 3.");
        return s_setting.Get();
    }

    bool DepthFade() {
        static SXC::Settings::Bool s_setting("Model", "ParticleDepthFade", true, "Particles: soft edges (depth fade)",
            "Retail particles fade out where they meet the ground or a wall behind them, as retail draws them, instead of "
            "cutting a hard line through it. Reads the scene's depth once a frame.");
        return s_setting.Get();
    }

    float DepthFadeDistance() {
        static SXC::Settings::Float s_setting("Model", "ParticleDepthFadeDistance", 1.0f, 0.05f, 10.0f,
            "Particles: soft edge distance (yd)",
            "How close (in yards) a particle may come to the surface behind it before it is fully faded out. Larger is softer.");
        return s_setting.Get();
    }

    bool DepthFadeLegacy() {
        static SXC::Settings::Bool s_setting("Model", "ParticleDepthFadeLegacy", true, "Particles: soft edges on 3.3.5 effects",
            "Old-format (3.3.5) particles with one texture are drawn by our particle shader too, so they get the soft edges. "
            "Off: they keep the stock shaders and their hard edges.");
        return s_setting.Get();
    }

    float ParticleWind() {
        static SXC::Settings::Float s_setting("Model", "ParticleWind", 3.0f, 0.0f, 10.0f, "Particles: dynamic wind strength",
            "How strongly our wind drifts retail particles that ask for dynamic wind (smoke, embers, leaves): the wind's strength "
            "x (1 + gust) x this, in yards per second squared. 0 turns it off.");
        return s_setting.Get();
    }

    void BeginDraw(const Batch& batch) {
        s_drawing = true;
        s_batch = batch;
    }

    void EndDraw() {
        s_drawing = false;
    }

    bool Drawing(Batch& batch) {
        batch = s_batch;
        return s_drawing;
    }
}
