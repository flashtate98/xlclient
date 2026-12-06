#pragma once

#include <cstdint>

// Our model shader for retail (MD21) models (kb: model-uber-shader): the seam between the model renderer and the Vulkan
// device, as SXC::Wmo is for WMOs. CM2SceneRender announces a retail batch it draws (retail's shader names for it, its
// material's edge fade); the device draws it with our program pair (Shaders/Model.vert, Model.frag) instead of the
// translated records when the setting is on and the program covers the combination. 3.3.5 models keep the stock shaders.
// Main thread.
namespace SXC::ModelShader {
    // The setting Model/OurShader (off until our shader matches the look of the translated ones).
    bool OurShader();

    // A batch as our shader takes it: retail's pixel combiner (wowdev's list: 0 Opaque, 1 Mod, ... 29 Opaque_Alpha, 34 Illum,
    // 35 Mod_Mod_Mod_Const), each texture stage's coordinates (kSource*; four for the masked crossfade), whether the vertex
    // shader fades by the view's angle (Diffuse_EdgeFade_*) and the material's fade (EDGF; x, y, z).
    enum Source : uint32_t { kSourceT1 = 0, kSourceT2 = 1, kSourceEnv = 2, kSourceNone = 3 };
    struct Batch {
        uint32_t combiner = 0;
        uint32_t sources[4] = { kSourceNone, kSourceNone, kSourceNone, kSourceNone };
        bool edgeFade = false;
        float edge[3] = { 0.72f, 0.385f, 1.22f };
        // Retail's depth-based opacity: a depth-fade row (Combiners_Mod_Depth, _Mod_Mod_Depth: decoded as Mod, Mod_Mod with
        // `depthRow`), or a material DBOC names; scale and power (DBOC's, else DepthDefaults).
        bool depthRow = false;
        bool depthOpacity = false;
        float depth[2] = { 0.6667f, 1.5f };
    };

    // [Model] DepthOpacity: retail's depth-based opacity on (the scene's depth copied once a frame where such a batch draws).
    bool DepthOpacity();
    // The scale and power of a depth-fade row whose material DBOC doesn't name ([Model] DepthDefaultScale / DepthDefaultPower;
    // retail's own values unknown, DBOC's most common pair by default).
    void DepthDefaults(float out[2]);
    // [Model] DepthOpacityDebugMode: the depth-faded batches painted by what the fade reads (Model.frag). 1: red where the scene
    // lies in front of the pixel, green the gap behind it (full at 2 yd), blue the scene's distance (full at 50 yd); 2: red the
    // scene's distance, green the pixel's own (both full at 40 yd). 0 off.
    int DepthDebug();

    // Retail's shader names (Retail::RetailPackedShader, RetailUnpackedShaders) as our shader's batch; false where our shader
    // doesn't draw that combination yet (it stays with the translated records or the stand-in): guild, Color_ and CDiffuse_
    // vertex shaders.
    bool Decode(const char* vertex, const char* pixel, Batch& out);

    // Around one draw of a retail batch our shader covers.
    void BeginDraw(const Batch& batch);
    void EndDraw();
    // The batch being drawn now, if any.
    bool Drawing(Batch& batch);
}
