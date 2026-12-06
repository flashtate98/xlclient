#include "SXC/Wmo/Wmo.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <unordered_map>
#include "SXC/Api/sxc_world.h"
#include "SXC/Settings/Settings.h"
#include "SXC/Water/Water.h"
#include "WoW/Source/DB/DBClient/DBClient.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    bool s_drawing = false;
    uint32_t s_shader = 0;
    uint32_t s_materialBlend = 0;
    const void* s_group = nullptr;
    uint32_t s_layers = 0;
    bool s_scrolls = false;
    float s_scroll[4] = {};
    std::unordered_map<const void*, SXC::Wmo::GroupExtra> s_extra;   // main thread
    uint64_t s_serial = 0;
    SXC::Wmo::WindowPassFn s_windowPass = nullptr;
    SXC::Wmo::WindowPassFn s_windowsPending = nullptr;
    bool s_windowBump = false;

    SXC::Settings::Bool& Setting() {
        static SXC::Settings::Bool s_setting("Wmo", "OurShader", true, "Our WMO shader (Vulkan)",
            "Draw WMOs with our own shader instead of the translated stock and Cataclysm ones (kb: our-shaders): retail's "
            "maths per shader id, the sun shadow on all of them, our reconstructions of 22 and 23, 16's terrain blend. On by "
            "default since 2026-11-20 (Seyri). The liquid windows (10, 14) as Cataclysm's portal effects, after the scene. 17 and the "
            "LOD groups (21) stay translated.");
        return s_setting;
    }

    // The goblin city's windows (retail's 22 with six textures; our reconstruction, kb: our-shaders): retail's
    // depths and scales aren't in the material. The defaults are Seyri's tuning in game (2026-11-19), likely a
    // little stronger than retail's.
    struct ParallaxSettings {
        SXC::Settings::Float depth1{"Wmo", "ParallaxDepth1", 0.25f, 0.0f, 1.0f, "Windows: curtains' depth",
            "How far behind the glass the curtains hang, in the window's UV units (goblin windows, shader 22)."};
        SXC::Settings::Float depth2{"Wmo", "ParallaxDepth2", 0.15f, 0.0f, 1.0f, "Windows: room's depth",
            "How far behind the glass the lit room lies, in the window's UV units."};
        SXC::Settings::Float scale1{"Wmo", "ParallaxScale1", 1.0f, 0.05f, 16.0f, "Windows: curtains' UV scale",
            "How often the curtain fabric and its mask repeat per window UV."};
        SXC::Settings::Float scale2{"Wmo", "ParallaxScale2", 1.0f, 0.05f, 16.0f, "Windows: room's UV scale",
            "How often the lit room repeats per window UV (1: it lines up with the panes)."};
        SXC::Settings::Bool invert{"Wmo", "ParallaxMaskInvert", true, "Windows: invert the curtain mask",
            "The curtain mask's alpha read the other way round (Seyri, 2026-11-19: inverted is right, else the chains "
            "are cut into the fabric)."};
        SXC::Settings::Int glassMode{"Wmo", "ParallaxGlassMode", 1, 0, 2, "Windows: how the glass sits",
            "0: the glass's alpha covers what's behind (retail's parallax); 1: its alpha is how much shows through "
            "(the curtains faint); 2: the glass added over all of it."};
        SXC::Settings::Float glow{"Wmo", "ParallaxRoomGlow", 1.0f, 0.0f, 4.0f, "Windows: room glow",
            "How brightly the lit room behind the curtains glows (added light; 0 = lit like a wall)."};
    };

    ParallaxSettings& Parallax() {
        static ParallaxSettings s_parallax;
        return s_parallax;
    }

    // 16's terrain blend (our own; kb: our-shaders): the terrain's layers under the WMO (SXC::Ground).
    struct TerrainBlendSettings {
        SXC::Settings::Bool on{"Wmo", "TerrainBlend", true, "WMOs: blend into the terrain (shader 16)",
            "Where a WMO's material is DiffuseTerrain (16), mix in the terrain's own layers under it by the blend colour's "
            "alpha, the way retail's baked blend meshes join cave mouths and ruins to the ground. Off: the WMO's texture alone."};
        SXC::Settings::Float strength{"Wmo", "TerrainBlendStrength", 1.0f, 0.0f, 8.0f, "WMOs: terrain blend strength",
            "How strongly the terrain shows, as a multiple of the share the blend colour's alpha gives it (capped at all terrain). "
            "1: the alpha as painted; retail's baked blend meshes may read it differently (unknown)."};
        SXC::Settings::Bool invert{"Wmo", "TerrainBlendInvert", false, "WMOs: terrain blend read inverted",
            "Off: the blend alpha's 1 is the WMO's texture, 0 the terrain (as the two-layer shaders read it). On: the other way round."};
        SXC::Settings::Int debug{"Wmo", "TerrainBlendDebug", 0, 0, 8, "WMOs: terrain blend debug view",
            "Recolours the WMO's shader-16 surfaces only (the terrain itself stays as it is): 0 normal; 1 the terrain's colour "
            "alone (magenta: no terrain chunk known there); 2 the terrain's share as grey (authored and proximity together); "
            "3 the terrain chunk under each spot, one colour per chunk; 4 that chunk's alpha map (layers 1-3 as red, green, blue); "
            "5 the layers' final weights (layer 0 red, 1 green, 2 blue, 3 yellow); 6 the terrain's vertex colour (mid grey: "
            "neutral); 7 the proximity share alone; 8 the ground's wetness the terrain share takes (white: soaked; black under "
            "terrain higher than the nearness ceiling, where the ground fields' value is the surface above's)."};
        SXC::Settings::Bool proximity{"Wmo", "TerrainBlendProximity", true, "WMOs: terrain blend by nearness",
            "Also blend the terrain in wherever the shader-16 surface lies at or under the terrain (not over its holes), on top "
            "of the authored blend: soft seams where a WMO is sunk deeper than its authored blend reaches."};
        SXC::Settings::Float above{"Wmo", "TerrainBlendAbove", 0.2f, 0.0f, 3.0f, "WMOs: nearness fade above the terrain (yd)",
            "Over how many yards above the terrain the nearness blend fades out (0.2 yd is about 18 cm). Longer fades reach the "
            "edge of the shader-16 material on badly placed WMOs (Seyri, 2026-11-20: 0.5 did)."};
        SXC::Settings::Float ceiling{"Wmo", "TerrainBlendCeiling", 3.0f, 0.5f, 20.0f, "WMOs: nearness ceiling (yd)",
            "Terrain more than this far above the surface is a roof, not ground at a seam: no nearness blend under it (fading "
            "over its last half yard), and no wetness from the ground fields either (their value there is the rained-on "
            "surface above). 3 yd is about 2.7 m, room for a character."};
    };

    SXC::Settings::Int& WindowCullSetting() {
        static SXC::Settings::Int s_cull("Wmo", "WindowCull", 0, 0, 2, "WMOs: liquid windows' culling",
            "Which faces of the liquid windows (shaders 10, 14: the submarines, the Uldum dam) are drawn: 0 both, as Cataclysm "
            "(FFX::SetupGx turns the culling off; their materials are two-sided, flag 0x4, and the submarine's metal bars around "
            "the glass are part of its mesh); 1 the faces toward the camera; 2 those away from it.");
        return s_cull;
    }

    SXC::Settings::Bool& WindowRimSetting() {
        static SXC::Settings::Bool s_rim("Wmo", "WindowRim", true, "WMOs: liquid windows' rim as solid glass",
            "Thick liquid windows (the submarines) are one mesh with holes between their inner and outer side, through which "
            "the hull's culled walls show. On: where the view enters such glass but finds no far side while one lies close "
            "by, it is drawn as solid glass. Single-sided panes stay clear.");
        return s_rim;
    }

    TerrainBlendSettings& TerrainBlend() {
        static TerrainBlendSettings s_blend;
        return s_blend;
    }

    // Retail's LOD groups (LodLevel).
    struct LodSettings {
        SXC::Settings::Bool on{"Wmo", "LodGroups", true, "WMOs: retail's LOD groups",
            "Retail WMOs with lower details (root flag 0x10, groups <name>_NNN_lodN.wmo) draw them from a distance: fewer "
            "vertices, baked textures (shader 21), their own doodad lists (a far exterior often none). Collision, portals and "
            "liquids stay the full groups'. A direct swap; live, for comparing the frame rate."};
        SXC::Settings::Float dist{"Wmo", "LodDist", 300.0f, 20.0f, 3000.0f, "WMOs: LOD distance (yd)",
            "Retail's wmoLodDist (default 300): beyond this distance from a group the first lower detail, beyond twice it the "
            "second, and so on [believed: retail documents only the one distance]."};
        SXC::Settings::Float scale{"Wmo", "LodDistScale", 1.0f, 0.1f, 10.0f, "WMOs: LOD distance scale",
            "Retail's wmoLodDistScale (its Environment Detail slider): x the LOD distance."};
        SXC::Settings::Bool perGroup{"Wmo", "LodPerGroup", false, "WMOs: LOD level per group",
            "On: each group draws the lower detail for its own distance (a large WMO mixes levels). Off: one level for the "
            "whole placed WMO, by the distance to its box. Retail's MGI2 says only how many lower details each group has, "
            "not when to switch."};
    };

    LodSettings& Lod() {
        static LodSettings s_lod;
        return s_lod;
    }
}

namespace SXC::Wmo {
    bool OurShader() {
        return Setting().Get();
    }

    void BeginDraw(uint32_t shader, uint32_t materialBlend, const void* group, uint32_t layers) {
        s_drawing = true;
        s_shader = shader;
        s_materialBlend = materialBlend;
        s_group = group;
        s_layers = layers;
    }

    uint32_t DrawingLayers() {
        return s_layers;
    }

    void EndDraw() {
        s_drawing = false;
        s_scrolls = false;
    }

    void SetUvScroll(const float* offsets) {
        s_scrolls = offsets != nullptr;
        for (int i = 0; i < 4; i++) s_scroll[i] = offsets ? offsets[i] : 0.0f;
    }

    bool UvScroll(float out[4]) {
        for (int i = 0; i < 4; i++) out[i] = s_scroll[i];
        return s_scrolls;
    }

    int RetailAntiportals() {
        static SXC::Settings::Int s_setting("Wmo", "RetailAntiportals", 0, 0, 1, "WMOs: retail antiportals",
            "How a retail WMO's antiportals hide what's behind them. 0: not at all (portals still cull). 1: 3.3.5's rule - each "
            "triangle's top edge becomes a screen line hiding everything farther and lower - which fits stock's flat vertical "
            "cards (Wintergrasp) but not retail's solid shapes, some hundreds of yards across (Proudmoore Keep's 317 x 150 x "
            "217, the seawall's 737 x 313 x 90): Boralus flickered, terrain and models vanished behind bridges (Seyri "
            "2026-11-27). Stock WMOs keep 3.3.5's rule. TODO: retail's own test (what lies behind the polygon itself).");
        return s_setting.Get();
    }

    bool ShadowBatches() {
        static SXC::Settings::Int s_setting("Wmo", "ShadowBatches", 1, 0, 1, "WMOs: retail shadow batches",
            "How the sun's shadow draws a retail WMO. 1: its shadow batches (MOBS: the opaque batches merged into one draw, "
            "alpha-keyed ones apart) or else its batches, plus its alpha-blended batches through the alpha key's test (a "
            "solid tarp roof casts with ragged edges, half-clear glass casts nothing); additive glows and materials flagged "
            "to cast none (0x100) cast nothing. 0: 3.3.5's way - one draw for a group of only opaque batches, else every "
            "batch, blended ones as solid panes. Stock WMOs keep 3.3.5's way.");
        return s_setting.Get() != 0;
    }

    int GroupAmbient() {
        static SXC::Settings::Int s_setting("Wmo", "GroupAmbient", 2, 0, 2, "WMOs: group ambient",
            "Where a retail WMO group's own ambient colour (MDAL) is used instead of the WMO's (MOHD). Few groups have one "
            "(caves, mines, the Kul Tiras ship, the garrison inn). 0: nowhere, the WMO's colour everywhere, as 3.3.5. "
            "1: the group's interior batches and the units and doodads in it. 2: only the units and doodads - the walls "
            "keep the WMO's - the default (MDAL reads as the doodads' ambient light; Seyri, 2026-11-29: the Kul Tiras "
            "ship's walls dark like retail's wallpapers, the Tiragarde cave a proper dark cave, the garrison inn fine).");
        return s_setting.Get();
    }

    bool Drawing(uint32_t& shader, uint32_t& materialBlend, const void*& group) {
        shader = s_shader;
        materialBlend = s_materialBlend;
        group = s_group;
        return s_drawing;
    }

    bool Covers(uint32_t shader) {
        // The liquid windows (10, 14): recorded by the device and drawn after the water's scene copy (Vulkan/
        // WmoWindows, WmoWindow.frag; DrawWindows). Past Cataclysm's: 15 and 19 (two UV sets, two
        // textures, as their fallback 6 loads them), 18 and 20 (and a third texture through the third UV set:
        // CreateMaterial loads it, Vulkan/WmoExtra carries the set); 23 wants its extra textures, 22 a
        // tangent-space view, 16 the terrain under it; 21 (Lod) the lower details' baked look: its second texture (the
        // baked light, _lodN_l) added to the ambient, a black one where there's none (CreateMaterial). 22 and 23 (our reconstructions):
        // their further textures on stages 8-13 (CreateMaterial loads them from SXMT); 22 its tangent space from
        // the pixel's derivatives, 23 the fourth UV set and MOC2 from Vulkan/WmoExtra. 16: retail's effect is
        // Diffuse's (mapobj.wfx), its terrain blend came from the ADT's baked meshes; ours draws it as 0 until
        // our own blend with the terrain under it.
        return shader <= 16 || (shader >= 18 && shader <= 23);
    }

    void ParallaxParams(float out[16]) {
        const ParallaxSettings& p = Parallax();
        const float s1 = p.scale1.Get(), s2 = p.scale2.Get();
        const float values[16] = {
            p.depth1.Get(), p.depth2.Get(), p.invert.Get() ? 1.0f : 0.0f, p.glow.Get(),
            1.0f, 1.0f, static_cast<float>(p.glassMode.Get()), 0.0f,   // the glass as it is; how it sits
            s1, s1, 0.0f, 0.0f,
            s2, s2, 0.0f, 0.0f,
        };
        for (int i = 0; i < 16; i++) out[i] = values[i];
    }

    void TerrainBlendParams(float out[8]) {
        const TerrainBlendSettings& t = TerrainBlend();
        out[0] = static_cast<float>(t.debug.Get());
        out[1] = t.invert.Get() ? 1.0f : 0.0f;
        out[2] = t.on.Get() ? 1.0f : 0.0f;
        out[3] = t.strength.Get();
        out[4] = t.proximity.Get() ? 1.0f : 0.0f;
        out[5] = t.above.Get();
        out[6] = t.ceiling.Get();
        out[7] = 0.0f;
    }

    void WindowParams(float out[4]) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);
        // Cataclysm's clock for the bump: (ms mod 100000) x 1e-5, wrapping every 100 s (FFX::s_curTimeMs).
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        // Cataclysm draws 10 as the water window on map 643 only (hardcoded, as its exterior-underwater rule); retail
        // marks that map as Map.dbc's Underwater Map (Flags 0x4000), and so do we.
        const MapRec* map = s.in_world ? g_mapDB.GetRecord(s.map_id) : nullptr;
        out[0] = map && (map->m_flags & 0x4000) ? 1.0f : 0.0f;
        out[1] = static_cast<float>(ms % 100000) * 0.00001f;
        out[2] = s_windowBump ? 1.0f : 0.0f;
        out[3] = WindowRimSetting().Get() ? 1.0f : 0.0f;   // the thick glass's rim (the glass pass, Vulkan/WmoWindows)
    }

    int WindowCull() {
        return WindowCullSetting().Get();
    }

    void SetWindowBump(bool have) {
        s_windowBump = have;
    }


    void SetWindowPass(WindowPassFn pending, WindowPassFn pass) {
        s_windowsPending = pending;
        s_windowPass = pass;
    }

    void DrawWindows(const C3Vector& cameraPos) {
        if (!s_windowPass || !s_windowsPending || !s_windowsPending()) {
            return;
        }

        SXC::Water::FreshScene(cameraPos);   // the scene behind them with the frame's water in it
        s_windowPass();
    }

    void SetGroupExtra(const void* group, uint32_t vertices, const float* uv3, uint32_t uv3Count, const float* uv4, uint32_t uv4Count,
                       const uint32_t* weights, uint32_t weightCount) {
        if (!uv3Count && !uv4Count && !weightCount) {
            s_extra.erase(group);
            return;
        }

        GroupExtra& e = s_extra[group];
        e.vertices = vertices;
        e.uv3.assign(uv3, uv3 + 2 * static_cast<size_t>(uv3Count));
        e.uv4.assign(uv4, uv4 + 2 * static_cast<size_t>(uv4Count));
        e.weights.assign(weights, weights + weightCount);
        e.serial = ++s_serial;
    }

    void ReleaseGroup(const void* group) {
        s_extra.erase(group);
    }

    const GroupExtra* Extra(const void* group) {
        const auto found = s_extra.find(group);
        return found == s_extra.end() ? nullptr : &found->second;
    }

    bool LodPerGroup() {
        return Lod().perGroup.Get();
    }

    uint32_t LodLevel(float distance, uint32_t numLod) {
        LodSettings& s = Lod();

        if (!s.on.Get() || numLod < 2 || !(distance > 0.0f)) {
            return 0;
        }

        const float step = std::max(s.dist.Get() * s.scale.Get(), 10.0f);
        const float level = std::floor(distance / step);
        return level >= static_cast<float>(numLod - 1) ? numLod - 1 : static_cast<uint32_t>(level);
    }
}
