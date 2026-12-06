#include "SXC/ModelShader/ModelShader.h"

#include <cstring>
#include "SXC/Settings/Settings.h"

namespace {
    bool s_drawing = false;
    SXC::ModelShader::Batch s_batch;

    SXC::Settings::Bool& Setting() {
        static SXC::Settings::Bool s_setting("Model", "OurShader", true, "Our model shader (Vulkan)",
            "Draw retail (MD21) models with our own shader instead of the translated stock and Cataclysm ones (kb: model-uber-shader): "
            "retail's combiners, lit per pixel, the sun shadow on every batch, the edge fade from the model's EDGF. On by default since "
            "2026-11-30 (Seyri). "
            "Guild and the Color_ vertex shaders stay translated; 3.3.5 models always do.");
        return s_setting;
    }

    // Retail's depth-based opacity (kb: model-uber-shader): DBOC's scale and power [believed], and what a depth-fade row
    // without DBOC takes.
    SXC::Settings::Bool& DepthSetting() {
        static SXC::Settings::Bool s_setting("Model", "DepthOpacity", true, "Models: depth-based opacity",
            "Retail's soft intersections: batches the model's DBOC names (mostly spells, fog and clouds) and the depth-fade shaders "
            "turn transparent as they come close to what lies behind them. Copies the scene's depth once a frame where such a batch "
            "draws. Off: they cut hard into the ground and walls.");
        return s_setting;
    }

    SXC::Settings::Float& DepthScale() {
        static SXC::Settings::Float s_setting("Model", "DepthDefaultScale", 0.6667f, 0.01f, 10.0f, "Models: depth fade scale (no DBOC)",
            "For depth-fade shaders whose material DBOC doesn't name: 1 / the yards over which they fade (0.67: 1.5 yd).");
        return s_setting;
    }

    SXC::Settings::Float& DepthPower() {
        static SXC::Settings::Float s_setting("Model", "DepthDefaultPower", 1.5f, 0.1f, 4.0f, "Models: depth fade power (no DBOC)",
            "For depth-fade shaders whose material DBOC doesn't name: the fade's curve (above 1 sharper near the surface).");
        return s_setting;
    }

    SXC::Settings::Int& DepthDebugSetting() {
        static SXC::Settings::Int s_setting("Model", "DepthOpacityDebugMode", 0, 0, 2, "Models: depth fade debug view",
            "Paints the depth-faded batches by what the fade reads. 1: red where the scene lies in front of the pixel, green the gap "
            "behind it (full at 2 yd), blue the scene's distance (full at 50 yd). 2: red the scene's distance, green the pixel's own "
            "(both full at 40 yd).");
        return s_setting;
    }

    // Retail's pixel combiners in wowdev's order (the index WoW Forever's combiners_uber_* programs switch on; the crossfades,
    // guild and Illum are programs of their own there, kept at their places in the list), and the textures each samples; 0
    // where our shader doesn't draw it yet. The texture weights (pixel c4, SetupRetailTextures; Forever's
    // c_genericParams[0]) drive the _Wgt combiners, 15's and 25's third texture, the crossfades and 35's constant.
    struct Combiner { const char* name; uint32_t textures; };
    constexpr Combiner kCombiners[] = {
        /*  0 */ {"Combiners_Opaque", 1},                     /*  1 */ {"Combiners_Mod", 1},
        /*  2 */ {"Combiners_Opaque_Mod", 2},                 /*  3 */ {"Combiners_Opaque_Mod2x", 2},
        /*  4 */ {"Combiners_Opaque_Mod2xNA", 2},             /*  5 */ {"Combiners_Opaque_Opaque", 2},
        /*  6 */ {"Combiners_Mod_Mod", 2},                    /*  7 */ {"Combiners_Mod_Mod2x", 2},
        /*  8 */ {"Combiners_Mod_Add", 2},                    /*  9 */ {"Combiners_Mod_Mod2xNA", 2},
        /* 10 */ {"Combiners_Mod_AddNA", 2},                  /* 11 */ {"Combiners_Mod_Opaque", 2},
        /* 12 */ {"Combiners_Opaque_Mod2xNA_Alpha", 2},       /* 13 */ {"Combiners_Opaque_AddAlpha", 2},
        /* 14 */ {"Combiners_Opaque_AddAlpha_Alpha", 2},
        /* 15 */ {"Combiners_Opaque_Mod2xNA_Alpha_Add", 3},
        /* 16 */ {"Combiners_Mod_AddAlpha", 2},               /* 17 */ {"Combiners_Mod_AddAlpha_Alpha", 2},
        /* 18 */ {"Combiners_Opaque_Alpha_Alpha", 2},         /* 19 */ {"Combiners_Opaque_Mod2xNA_Alpha_3s", 3},
        /* 20 */ {"Combiners_Opaque_AddAlpha_Wgt", 2},        /* 21 */ {"Combiners_Mod_Add_Alpha", 2},
        /* 22 */ {"Combiners_Opaque_ModNA_Alpha", 2},         /* 23 */ {"Combiners_Mod_AddAlpha_Wgt", 2},
        /* 24 */ {"Combiners_Opaque_Mod_Add_Wgt", 2},         /* 25 */ {"Combiners_Opaque_Mod2xNA_Alpha_UnshAlpha", 3},
        /* 26 */ {"Combiners_Mod_Dual_Crossfade", 3},         /* 27 */ {"Combiners_Opaque_Mod2xNA_Alpha_Alpha", 3},
        /* 28 */ {"Combiners_Mod_Masked_Dual_Crossfade", 4},  /* 29 */ {"Combiners_Opaque_Alpha", 2},
        // TODO(model-uber-shader): guild needs the guild's colours from the unit (pixel c0, c1, c3 in Cataclysm's
        // CM2SceneRender), which 3.3.5's models don't carry; Seyri: may need a core change to show at all.
        /* 30 */ {"Guild", 0},                                /* 31 */ {"Guild_NoBorder", 0},
        /* 32 */ {"Guild_Opaque", 0},
        /* 33 */ {"Combiners_Mod_Depth", 0},                  // decoded as Mod with the depth fade (Decode)
        /* 34 */ {"Illum", 2},                                /* 35 */ {"Combiners_Mod_Mod_Mod_Const", 3},
    };
}

namespace SXC::ModelShader {
    bool OurShader() {
        return Setting().Get();
    }

    bool DepthOpacity() {
        return DepthSetting().Get();
    }

    int DepthDebug() {
        return DepthDebugSetting().Get();
    }

    void DepthDefaults(float out[2]) {
        out[0] = DepthScale().Get();
        out[1] = DepthPower().Get();
    }

    bool Decode(const char* vertex, const char* pixel, Batch& out) {
        if (!vertex || !pixel) {
            return false;
        }

        out = Batch();

        // The depth-fade rows: their combiner with the depth-based opacity (Forever's combiners_mod_depth / _mod_mod_depth
        // compute Mod / Mod_Mod and fade by the scene's depth).
        const bool modMod = std::strcmp(pixel, "Combiners_Mod_Mod_Depth") == 0;

        if (modMod || std::strcmp(pixel, "Combiners_Mod_Depth") == 0) {
            out.depthRow = true;
            pixel = modMod ? "Combiners_Mod_Mod" : "Combiners_Mod";
        }
        uint32_t textures = 0;
        bool found = false;

        for (uint32_t i = 0; i < sizeof(kCombiners) / sizeof(kCombiners[0]); i++) {
            if (std::strcmp(kCombiners[i].name, pixel) == 0) {
                out.combiner = i;
                textures = kCombiners[i].textures;
                found = true;
                break;
            }
        }

        if (!found || textures == 0) {
            return false;
        }

        // Diffuse_[EdgeFade_]S1[_S2[_S3[_S4]]], each S T1 (UV set 1, matrix c6/c7), T2 (UV set 2, c8/c9) or Env (a sphere map).
        // TODO(model-uber-shader): CDiffuse_ vertex shaders (a colour from the draw). Diffuse_T1_T2_T3 and Color_T1_T2_T3
        // (0x801E / 0x801F, Mod_Mod_Mod_Const) read a third UV set, which M2 vertices don't have (WoW Forever's vertex
        // programs: T3 the vertex's third texcoord, untransformed; Color_ a vertex colour and no normal), so no M2 batch
        // can take them: they stay with the stand-in, and none of Seyri's 19,634 exported models has them (2026-11-30).
        const char* at = vertex;

        if (std::strncmp(at, "Diffuse_", 8) != 0) {
            return false;
        }

        at += 8;

        if (std::strncmp(at, "EdgeFade_", 9) == 0) {
            out.edgeFade = true;
            at += 9;
        }

        uint32_t stages = 0;

        while (*at) {
            uint32_t source;
            size_t length;

            if (std::strncmp(at, "T1", 2) == 0) {
                source = kSourceT1, length = 2;
            } else if (std::strncmp(at, "T2", 2) == 0) {
                source = kSourceT2, length = 2;
            } else if (std::strncmp(at, "Env", 3) == 0) {
                source = kSourceEnv, length = 3;
            } else {
                return false;
            }

            if (stages >= 4) {
                return false;
            }

            out.sources[stages++] = source;
            at += length;

            if (*at == '_') {
                at++;
            } else if (*at) {
                return false;
            }
        }

        return stages >= textures;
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
