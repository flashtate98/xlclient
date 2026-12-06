#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: the liquid windows, WMO shaders 10 and 14 (kb: our-shaders), as Cataclysm draws them: not as materials
// but as portal effects after the scene (CMapObjRender::RenderLiquidBatch -> FFX::AddPortalEffect; FFX::
// PassWaterWindow with Cataclysm's FFXSubmarineWindow / FFXWaterWindow, their high water detail: the depth).
// The batch is recorded at its WMO draw and replayed after the water's scene copy (Vulkan/WmoWindows), with
// Wmo.vert's WINDOW build. Cataclysm's maths (its arbfp1 programs, read 2026-11-21):
//   n       the bump normal: blobbybump.blp at uv0 + 4t and at uv0, each x 2 - 1, their xy summed, z the first's
//   v       the view in the surface's tangent space (Cataclysm's tangents per vertex; here from the derivatives)
//   behind  the scene copy, shifted by n.xy x the blend set's alpha (MOCV2) x 0.01 where that spot lies behind
//           the glass (else unshifted)
//   g       sat((1 - sat(dot(n x -v, (0.05, 0.05, 1))))^2 - 0.4) x 0.7: a teal (0.3, 0.7, 0.6) at grazing views
//   sheen   |dot(n, the tangent and bitangent's diagonal)| x (0.1, 0.1, 0.16)
//   submarine (14; 10 outside Throne of the Tides): behind + g^2 x teal + sheen
//   water (10 in Throne of the Tides, map 643):     behind x 1.2 + (g^2 + (n.h)^256) x teal + sheen,
//           h = normalize((0, 0, 1) - (v.x, v.y, -|v.z|))
//   alpha   (the depth behind - the glass's) x 0.5, blended over the scene (GxBlend_Alpha)
// The registers: pc.xform[0] = (1 water / 0 submarine, the time t: (ms mod 100000) x 1e-5, 1 when blobbybump.blp is
// bound, 1 to fill the thick glass's rim). Without the bump (a 3.3.5 client lacks the file) one of our own: smooth
// noise, its slopes as the normal.
// The GLASS build (Vulkan/WmoWindows, before the water): the view's w at the glass, packed into the target's four
// bytes (WaterGlass.glsl), where it lies in front of the scene; the depth test keeps the nearest.

layout(location = 1) in float inBlend;   // the blend set's alpha (MOCV2): how far the glass bends what's behind
layout(location = 2) in vec2 inTex0;
layout(location = 5) in vec3 inView;
layout(location = 6) in vec3 inNormal;

layout(location = 0) out vec4 oC0;

layout(set = 0, binding = 1) uniform sampler2D sBump;   // XTextures\FX\blobbybump.blp (MapObj.cpp binds it on stage 1)

// The water's set 2 (Vulkan/Water: the scene behind, copied before the frame's first water draw): the colour,
// the view's w, and its parameter block (WaterScene.glsl).
layout(set = 2, binding = 0) uniform sampler2D sceneColour;
layout(set = 2, binding = 1) uniform sampler2D sceneW;
#include "WaterScene.glsl"

#include "Push.glsl"
#if !defined(GLASS) || defined(FAR)
#include "WaterGlass.glsl"
#endif

// Our stand-in for blobbybump.blp: a soft blob field (two octaves of value noise), its slopes as a tangent-space
// normal packed as a normal map is (x 0.5 + 0.5), tiling over the UVs.
float Hash(vec2 p) { return fract(sin(dot(p, vec2(127.1, 311.7))) * 43758.5453); }

float Noise(vec2 p)
{
    vec2 i = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(Hash(i), Hash(i + vec2(1.0, 0.0)), f.x), mix(Hash(i + vec2(0.0, 1.0)), Hash(i + vec2(1.0, 1.0)), f.x), f.y);
}

float Blobs(vec2 p) { return 0.65 * Noise(p * 4.0) + 0.35 * Noise(p * 9.0); }

vec3 Bump(vec2 uv)
{
    if (pc.xform[0].z > 0.5)
    {
        return texture(sBump, uv).xyz;
    }

    const float e = 0.01;
    vec2 slope = vec2(Blobs(uv + vec2(e, 0.0)) - Blobs(uv - vec2(e, 0.0)), Blobs(uv + vec2(0.0, e)) - Blobs(uv - vec2(0.0, e))) / (2.0 * e);
    return normalize(vec3(-slope * 0.15, 1.0)) * 0.5 + 0.5;
}

void main()
{
#if defined(GLASS)
    // Glass hidden behind the scene counts too (Seyri, 2026-11-21: metal covering the glass from inside; what lies
    // beyond hidden glass is hidden as well, so it bounds nothing wrongly).
    float w = 1.0 / max(gl_FragCoord.w, 1e-6);
#if defined(FAR)
    // The next window the view enters, beyond where it left the first.
    ivec2 farPixel = ivec2(gl_FragCoord.xy);
    float left = max(GlassAt(glassEntry, farPixel), GlassAt(glassExit, farPixel));

    if (left <= 0.0 || w <= left + 0.05)
    {
        discard;
    }
#endif
    oC0 = unpackUnorm4x8(floatBitsToUint(w));
    return;
#else
    // The derivatives first, in uniform control flow (the rim and the view through the hull return early). The
    // surface's normal, two-sided (as Cataclysm's pass, culling off): from behind turned toward the viewer, so both
    // sides look alike (seen from inside a submarine).
    vec3 n0 = normalize(inNormal);
    n0 = dot(n0, inView) > 0.0 ? -n0 : n0;
    vec3 dp1 = dFdx(inView), dp2 = dFdy(inView);
    vec2 duv1 = dFdx(inTex0), duv2 = dFdy(inTex0);

    ivec2 pixel = ivec2(gl_FragCoord.xy);

    // The thick glass's rim (Seyri, 2026-11-21: one mesh with holes between its inner and outer side, the hull's
    // culled walls seen through them): where the view enters the glass but finds no far side while one lies close
    // by, solid glass. A single-sided pane has no far side anywhere and stays clear. (Wmo/WindowRim.)
    if (pc.xform[0].w > 0.5 && scene.portal.w > 0.5 && GlassAt(glassExit, pixel) <= 0.0)
    {
        const ivec2 ring[8] = ivec2[8](ivec2(6, 0), ivec2(-6, 0), ivec2(0, 6), ivec2(0, -6), ivec2(4, 4), ivec2(-4, 4), ivec2(4, -4), ivec2(-4, -4));
        bool near = false;

        for (int i = 0; i < 8 && !near; i++)
        {
            near = GlassAt(glassExit, pixel + ring[i]) > 0.0;
        }

        if (near)
        {
            vec3 behind = textureLod(sceneColour, gl_FragCoord.xy * scene.extent.zw, 0.0).rgb;
            oC0 = vec4(mix(behind, vec3(0.3, 0.7, 0.6) * 0.3, 0.85), 1.0);
            return;
        }
    }


    // The surface's tangent frame from the pixel's derivatives (as Wmo.frag's ViewInTangentSpace), in view space.
    vec3 dp2perp = cross(dp2, n0), dp1perp = cross(n0, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    t = dot(t, t) > 0.0 ? normalize(t) : vec3(1.0, 0.0, 0.0);
    b = dot(b, b) > 0.0 ? normalize(b) : vec3(0.0, 1.0, 0.0);
    // The view toward the surface (camera to pixel), in tangent space: Cataclysm's texcoord3.
    vec3 v = normalize(vec3(dot(inView, t), dot(inView, b), dot(inView, n0)));

    float time = pc.xform[0].y;
    vec3 moved = Bump(inTex0 + 4.0 * time) * 2.0 - 1.0;
    vec2 still = Bump(inTex0).xy * 2.0 - 1.0;
    vec3 n = normalize(vec3(still + moved.xy, moved.z));

    // What lies behind the glass, shifted by the bump where the shifted spot is behind it too.
    vec2 here = gl_FragCoord.xy * scene.extent.zw;
    float glassW = 1.0 / max(gl_FragCoord.w, 1e-6);
    vec2 shifted = here + n.xy * inBlend * 0.01;
    vec2 at = textureLod(sceneW, shifted, 0.0).r > glassW ? shifted : here;
    vec3 behind = textureLod(sceneColour, at, 0.0).rgb;

    float f = clamp(dot(n * -v, vec3(0.05, 0.05, 1.0)), 0.0, 1.0);
    float g = clamp((1.0 - f) * (1.0 - f) - 0.4, 0.0, 1.0) * 0.7;
    // Cataclysm's texcoord2: the tangent and bitangent's diagonal (0.7071 x (t + b)).
    float sheen = abs(dot(n, vec3(0.70710677, 0.70710677, 0.0)));
    vec3 teal = vec3(0.3, 0.7, 0.6);
    vec3 colour;

    if (pc.xform[0].x > 0.5)
    {
        vec3 h = normalize(vec3(0.0, 0.0, 1.0) - vec3(v.xy, -abs(v.z)));
        float spec = pow(clamp(dot(n, h), 0.0, 1.0), 256.0);
        colour = behind * 1.2 + (g * g + spec) * teal + sheen * vec3(0.1, 0.1, 0.16);
    }
    else
    {
        colour = behind + g * g * teal + sheen * vec3(0.1, 0.1, 0.16);
    }

    // The glass fades where what's behind touches it.
    float alpha = clamp((textureLod(sceneW, here, 0.0).r - glassW) * 0.5, 0.0, 1.0);
    oC0 = vec4(colour, alpha);
#endif
}
