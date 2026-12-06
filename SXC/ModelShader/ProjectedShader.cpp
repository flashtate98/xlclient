#include "SXC/ModelShader/ProjectedShader.h"

#include "SXC/Settings/Settings.h"

namespace {
    bool s_drawing = false;
    SXC::ProjectedShader::Batch s_batch;

    SXC::Settings::Bool& Setting() {
        static SXC::Settings::Bool s_setting("Model", "OurProjectedShader", true, "Our projected-texture shader (Vulkan)",
            "Draw retail (MD21) models' projected textures (fire lines, cracks, spell decals on the ground) with our own shader "
            "(kb: modern-model-shaders): retail's proj_* programs with all their textures and transforms, retail's height fade, "
            "nothing outside the projection's box. Off: the stock path (one texture and a falloff, painted over whole terrain "
            "squares). 3.3.5 models always take the stock path.");
        return s_setting;
    }
}

namespace SXC::ProjectedShader {
    bool OurShader() {
        return Setting().Get();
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
