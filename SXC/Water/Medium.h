// The underwater medium (kb: underwater): with the camera in water drawn by our shader, the view loses its
// colour channels with distance (red first), goes grey, and fades into the water's glow; the light from
// above dims and tints with depth. Ours instead of the stock underwater fog (one colour, every channel at
// the same rate) and the stock darkening by LiquidType MaxDarkenDepth.
//
// Per place, depth keyframes in the UnderwaterMedium table (DBFilesClient\UnderwaterMedium.cdbc): rows with
// a LiquidType (0 every water), a Scope (LiquidSurface's rules: empty everywhere, a map, an area, a tile)
// and a Depth (yd below the water's surface). The most specific Scope with rows owns the curve; its rows
// are blended by depth. Without rows, the defaults below (the stock look plus the colour shift). Across borders
// the curves of the places within 200 yd of the camera blend by their share (17 samples, eased).
#pragma once

#include <cstdint>

namespace SXC::Water {
    // The light per surface's samples (MediumLightTable) and its deepest depth (yd).
    constexpr uint32_t kLightDepths = 24;
    constexpr float kLightDeepest = 2000.0f;

    // What the device draws (Vulkan/Medium.hpp's Frame without the view).
    struct MediumFrame {
        float loss[3] = {};       // per yd: log2 of each channel's loss
        float glow[3] = {};       // what far things fade into (at the camera's depth)
        // The glow by depth ([Liquid] GlowByDepth, with the light per surface): each view fades into the glow of the
        // depth it ends at, the glow x the light there / the light at the camera (per sample, depths as
        // MediumLightTable's). `glowDepth`: the still surface (world z), the deepest depth, the samples (0 off), the
        // lowest share (MinGlow); `farClip`: where a view with nothing drawn ends (yd).
        float glowByDepth[kLightDepths][3] = {};
        float glowDepth[4] = {};
        float farClip = 0.0f;
        float desaturate = 0.0f;  // yd until grey; 0 never
        float fadeStart = 0.0f;   // yd: things fade into the glow linearly from here (may be negative: some fog at once)
        float fadeEnd = 0.0f;     // ... to here, all glow (stock's fog ramp); 0 off
        float fadeCurve = 1.0f;   // the ramp as ramp^curve: 1 stock's line, more fades later ([Liquid] MediumFadeCurve)
        int debug = 0;            // 1 the fade, 2 distance bands, 3 the lamps in the water alone
        float origin[3] = {};     // the camera's world position
        float halo = 0.0f;        // our lamps lighting the water: per yd scattered (0 off)
        float haloRange = 96.0f;  // yd: how far out their light in the water is gathered
        float haloGlow = 0.5f;    // forward scattering (Henyey-Greenstein g)
        float haloFade = 0.0f;    // per yd: their light dimmed on its way to the camera (exponential, 95% at the
                                  // visibility; not the view's ramp, clear up to its start)
        // The waterline: the moving surface relative to the camera (yd; far above: all under, far below: all
        // dry), its slopes dz/dx, dz/dy, 1 = on; the lens: seconds, how wet (1 just surfaced).
        float line[4] = { 1000.0f, 0.0f, 0.0f, 1.0f };
        float lens[2] = {};
        float still = 0.0f;       // the still surface at the camera (world z)
    };

    using MediumFn = bool (*)(const MediumFrame& frame);
    using MediumStatusFn = const char* (*)();

    // The Vulkan device's pass (null when it goes).
    void SetMediumRenderer(MediumFn render, MediumStatusFn status);

    // Registers the table (SXC::Startup).
    void RegisterMedium();

    // DayNight::SetColors: true while the medium takes the light under water, so the stock darkening by
    // depth is skipped.
    bool MediumTakesLight();

    // The light per surface (kb: underwater, Next 4 step 2; [Liquid] LightBySurface): every lit surface under the
    // water takes the light for its own depth below the local surface (Lights.glsl's LightsUnderwater: the shore
    // field's surface around the player), indoor WMO surfaces the air's. While it does, the frame keeps the air's
    // light set (DayNight::SetColors doesn't switch to the underwater LightParams) and the medium no longer dims the
    // frame's sun and ambient by the camera's depth.
    bool LightBySurface();

    // The light at depths 0 .. 2000 yd (the medium's curve where the player is: LightFromAbove x the light's tint,
    // no lower than DarkFloor), kLightDepths samples spaced as (i / (n - 1))^2: `info` (1 on, the deepest depth, the
    // samples, 0) and per sample (r, g, b, 0); with the camera under our water, the first two samples' w hold 1 and
    // the water's surface there (world z), for surfaces past the shore field. FillWaves, for the device (the lights'
    // set 3), with the LiquidType of the water the player is in or near (its curve; the camera's while it is under).
    void MediumLightTable(uint32_t liquidType, float info[4], float table[kLightDepths][4]);

    // DayNight::SetColors, while the frame keeps the air's light set under water: the underwater LightParams' fog
    // (its colour 0..1, its end, its start as a share of the end), blended aside, for the medium's Stock and Hue
    // colours and its fade (stock's start and end).
    void SetStockUnderwaterFog(const float colour[3], float end, float startMul);

    // World's lighting update, after DayNight::UpdateFog: this frame's medium for the camera; the stock fog
    // never shorter than stock's (it also sets how far models and WMOs draw), acting only in its last yard (the medium
    // fades), the sun and ambient dimmed and tinted by the light from above.
    void MediumLighting();

    // CWorldScene::UpdateViewerLiquid: true while the camera is less than the waves' recent reach (and half a
    // yard) below the still surface (terrain water, the waterline on): the client then treats the camera as
    // above water (its sky, fog, light and render order the air's) and the medium draws the water's part of
    // the view, by the surface as drawn.
    bool WaterlineHoldsAir(float cameraZ);

    // The world render, after the water's surface (under water, and above it while the camera is near the
    // surface or the lens is wet): the medium over the opaque world.
    void MediumComposite();

    // The medium's glow this frame (rgb, w 1), what the deep looks like far off; false (w 0) while it doesn't
    // draw. The water's surface mirrors it from below where its own search finds nothing.
    bool MediumGlow(float out[4]);

    // The Water module's "Underwater" panel.
    void DrawMediumPanel(void* user);
}
