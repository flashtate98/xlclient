#version 450
#extension GL_GOOGLE_include_directive : require
// SXC: our model pixel shader for retail (MD21) models (Vulkan/Pipelines: FragmentProgram::Model; kb: model-uber-shader).
// Retail's combiners as WoW Forever's combiners_uber_* programs switch on them (the index is SXC::ModelShader's list):
// each gives a base colour, an additive term and an alpha. The base is lit, the additive term added unlit after it (retail's
// emissive term; kept so, Seyri 2026-11-30), the alpha times the batch's (c28 / c29) and the edge fade's visibility.
// The light is the stock model light, per pixel: saturate(c28 x saturate(the sun's N.L x c10 + c11 + the stock local
// lights) + c29) (Diffuse_* records), our lamps joined (Lights.glsl's LightsModelColor), times the stock sun shadow's
// 0.7..1 (the WMO shader's SunShadow, the same constants). Then the stock fog, the draw's glow (pixel rows 13, 14, as the
// translator adds it) and the stock alpha test (misc.x).

layout(constant_id = 0) const int  kCombiner   = 0;
layout(constant_id = 1) const int  kSources    = 255;
layout(constant_id = 2) const bool kEdgeFade   = false;
layout(constant_id = 3) const int  kBones      = 0;
layout(constant_id = 4) const bool kLit        = false;
layout(constant_id = 5) const int  kLights     = 0;
layout(constant_id = 6) const int  kShadowMode = 0;
layout(constant_id = 7) const bool kAlphaTest  = false; // the pixel permutation's alpha test: cut below pixel c2.w

layout(location = 1) in float inEdge;
layout(location = 2) in vec2 inTex0;
layout(location = 3) in vec2 inTex1;
layout(location = 4) in vec2 inTex2;
layout(location = 5) in vec3 inView;
layout(location = 6) in vec3 inNormal;
layout(location = 7) in vec4 inShadow0;
layout(location = 8) in vec4 inShadow1;
layout(location = 9) in vec4 inShadow2;
layout(location = 10) in float inFog;
layout(location = 11) in vec2 inTex3;

layout(location = 0) out vec4 oC0;

layout(set = 0, binding = 0) uniform sampler2D s0;
layout(set = 0, binding = 1) uniform sampler2D s1;
layout(set = 0, binding = 2) uniform sampler2D s2;
layout(set = 0, binding = 3) uniform sampler2D s3;   // the masked crossfade's mask (white for other batches)
layout(set = 0, binding = 4) uniform sampler2D s4;
layout(set = 0, binding = 5) uniform sampler2D s5;
layout(set = 0, binding = 6) uniform sampler2D s6;
layout(set = 0, binding = 7) uniform sampler2D s7;

layout(std140, set = 1, binding = 0) uniform Regs {
    vec4 p[16];
    vec4 misc;
    vec4 v[1024];
} regs;

#include "Lights.glsl"
#include "Push.glsl"

#if DEPTH
// Retail's depth-based opacity (every model program has it; DBOC's materials, the depth-fade ids; kb: model-uber-shader):
// the scene's depth as it stood before this batch (Vulkan/SceneDepth), by pixel. The push block's second column: the scale,
// the power, the viewport's depth range.
layout(set = 2, binding = 0) uniform sampler2D sceneDepth;

// The view distance (yd) of a window depth: the native projection (the push block's third column: P22, P32, P23, P33, as
// WaterCapture.comp takes them) solved for the view's z, as a distance.
float ViewDistance(float d)
{
    float ndc = (d - pc.xform[1].z) / max(pc.xform[1].w - pc.xform[1].z, 1e-6);
    vec4 p = pc.xform[2];
    float denominator = ndc * p.z - p.x;
    return abs(denominator) > 1e-8 ? abs((p.y - ndc * p.w) / denominator) : 1e9;
}

// The scene's view distance behind this pixel (yd).
float SceneZ()
{
    return ViewDistance(texelFetch(sceneDepth, ivec2(gl_FragCoord.xy), 0).r);
}

// How far (yd) the scene lies behind this pixel: both distances from window depths through the same projection (the first
// build took the pixel's own from the view position, of the other sign: every pixel came out in front, Seyri 2026-11-30).
float SceneGap()
{
    return SceneZ() - ViewDistance(gl_FragCoord.z);
}
#endif

// One cascade's lit share: the centre and the taps (p5, p7, p9, p11; or p5..p12 with nine), each 1 where the map's depth
// is at or beyond the pixel's, summed (as Wmo.frag; the model records' shadow permutations read the same constants).
float Taps(sampler2D map, vec2 coord, float depth, bool nine)
{
    vec2 uv = coord * 0.5 + 0.5;
    float sum = textureLod(map, uv, 0.0).x - depth >= 0.0 ? 1.0 : 0.0;

    for (int i = 5; i <= 12; i++)
    {
        if (!nine && (i & 1) == 0)
        {
            continue;
        }

        sum += textureLod(map, uv + regs.p[i].xy, 0.0).x - depth >= 0.0 ? 1.0 : 0.0;
    }

    return sum;
}

// The stock sun shadow, 0 shadowed .. 1 lit.
float SunShadow()
{
    if (kShadowMode == 0)
    {
        return 1.0;
    }

    float fade = clamp(max(abs(inShadow0.x), abs(inShadow0.y)) * -3.44828 + 3.41379, 0.0, 1.0);
    float first = 1.0;

    if (fade > 0.01)
    {
        bool nine = kShadowMode == 3 || inView.z <= 10.0;
        float lit = nine ? Taps(s4, inShadow0.xy, inShadow0.z, true) * 0.111111 : Taps(s4, inShadow0.xy, inShadow0.z, false) * 0.2;
        first = min(fade * (lit - 1.0) + 1.0, 1.0);
    }

    first = mix(first, 1.0, clamp(dot(inView, regs.p[3].xyz) + regs.p[3].w, 0.0, 1.0));
    float shadow = first;

    if (kShadowMode >= 2)
    {
        float rest;

        if (max(abs(inShadow1.x), abs(inShadow1.y)) < 1.0)
        {
            rest = Taps(s5, inShadow1.xy, inShadow1.z, false) * 0.2;
        }
        else if (max(abs(inShadow2.x), abs(inShadow2.y)) < 1.0)
        {
            rest = Taps(s6, inShadow2.xy, inShadow2.z, false) * 0.2;
        }
        else
        {
            vec2 far = vec2(inShadow0.w, inShadow1.w);
            float farFade = clamp(max(abs(far.x), abs(far.y)) * -11.1111 + 11.0, 0.0, 1.0);
            rest = farFade * (Taps(s7, far, inShadow2.w, false) * 0.2 - 1.0) + 1.0;
        }

        shadow = min(rest, first);
    }

    // None where the surface faces along the sun's rays edge-on (the stock's fade by N.L). The stock reads the sun from
    // pixel c4, which a retail batch's texture weights take (SetupRetailTextures): the light's own direction (v12) instead.
    vec3 sun = dot(regs.v[12].xyz, regs.v[12].xyz) > 0.0 ? normalize(regs.v[12].xyz) : vec3(0.0, 0.0, 1.0);
    float facing = 1.2 - abs(dot(sun, normalize(inNormal)));
    facing = clamp(facing * facing * facing * facing, 0.0, 1.0);
    return mix(shadow, 1.0, facing);
}

// The stock model light at this pixel (Diffuse_* records' lit permutations): the sun on the ambient, the local lights
// (colour / (c + l d + q d^2) x N.L, up to four), saturated; then the batch's colour and emissive.
vec4 StockLight(vec3 n)
{
    if (!kLit)
    {
        return clamp(regs.v[28] + regs.v[29], 0.0, 1.0);
    }

    vec3 light = clamp(dot(-regs.v[12].xyz, n), 0.0, 1.0) * regs.v[10].xyz + regs.v[11].xyz;

    if (kLights > 0)
    {
        vec4 nDotL, d2;

        for (int i = 0; i < 4; i++)
        {
            vec3 toLight = regs.v[21 + i].xyz - inView;
            d2[i] = dot(toLight, toLight);
            nDotL[i] = dot(toLight, n) * inversesqrt(max(d2[i], 1e-12));
        }

        vec4 d = sqrt(d2);
        vec4 attenuation = regs.v[25] + d * regs.v[26] + d2 * regs.v[27];
        vec4 strength = max(nDotL, 0.0) / attenuation;
        light += regs.v[17].xyz * strength.x + regs.v[18].xyz * strength.y + regs.v[19].xyz * strength.z + regs.v[20].xyz * strength.w;
    }

    return clamp(regs.v[28] * vec4(clamp(light, 0.0, 1.0), 1.0) + regs.v[29], 0.0, 1.0);
}

float Luminance(vec3 c) { return 0.3 * c.r + 0.59 * c.g + 0.11 * c.b; }

// Retail's Illum (WoW Forever's illum program): the sun's specular from the second texture, added after the light. Its red is
// the reflectance head-on (Schlick's F0), its alpha x 64 the power; normalised Blinn-Phong, x N.L, x 0.8 x the shadow. Retail
// takes the sun's specular colour, which 3.3.5 doesn't have: the sun's colour (c10) instead.
vec3 IllumSpecular(vec3 n, vec4 t1, float shadow)
{
    if (!kLit)
    {
        return vec3(0.0);
    }

    vec3 l = dot(regs.v[12].xyz, regs.v[12].xyz) > 0.0 ? normalize(-regs.v[12].xyz) : vec3(0.0, 0.0, 1.0);
    vec3 h = normalize(l + normalize(-inView));
    float power = t1.a * 64.0;
    float spec = (power + 2.0) / 8.0 * pow(clamp(dot(n, h), 0.0, 1.0), power);
    float fresnel = mix(pow(1.0 - clamp(dot(l, h), 0.0, 1.0), 5.0), 1.0, t1.r);
    return fresnel * spec * regs.v[10].xyz * clamp(dot(n, l), 0.0, 1.0) * 0.8 * shadow;
}

void main()
{
    vec3 n = normalize(inNormal);
    // The light first (its derivatives want uniform control flow, before any discard), with our lamps.
    vec4 light = LightsModelColor(StockLight(n), vec4(inView, 1.0), vec4(n, 1.0));

    vec4 t0 = texture(s0, inTex0);
    vec4 t1 = texture(s1, inTex1);
    vec4 t2 = texture(s2, inTex2);
    vec4 t3 = texture(s3, inTex3);
    // The texture weights, one per texture (SetupRetailTextures, as Cataclysm's SetupTextures; WoW Forever's
    // c_genericParams[0], whose .y / .z its crossfades and 15 / 25 read): 1 without the batch's flag 0x40.
    vec4 w = regs.p[4];
    // The sun shadow's 0 shadowed .. 1 lit (Illum's specular takes it too).
    float sunLit = SunShadow();

    // Retail's combiner: base (lit), added (unlit), alpha.
    vec3 base = t0.rgb;
    vec3 added = vec3(0.0);
    float alpha = 1.0;

    switch (kCombiner)
    {
    case 0:  base = t0.rgb; alpha = 1.0; break;                                                   // Opaque
    case 1:  base = t0.rgb; alpha = t0.a; break;                                                  // Mod
    case 2:  base = t0.rgb * t1.rgb; alpha = t1.a; break;                                         // Opaque_Mod
    case 3:  base = t0.rgb * t1.rgb * 2.0; alpha = t1.a * 2.0; break;                             // Opaque_Mod2x
    case 4:  base = t0.rgb * t1.rgb * 2.0; alpha = 1.0; break;                                    // Opaque_Mod2xNA
    case 5:  base = t0.rgb * t1.rgb; alpha = 1.0; break;                                          // Opaque_Opaque
    case 6:  base = t0.rgb * t1.rgb; alpha = t0.a * t1.a; break;                                  // Mod_Mod
    case 7:  base = t0.rgb * t1.rgb * 2.0; alpha = t0.a * t1.a * 2.0; break;                      // Mod_Mod2x
    case 8:  base = t0.rgb; added = t1.rgb; alpha = t0.a + t1.a; break;                           // Mod_Add
    case 9:  base = t0.rgb * t1.rgb * 2.0; alpha = t0.a; break;                                   // Mod_Mod2xNA
    case 10: base = t0.rgb; added = t1.rgb; alpha = t0.a; break;                                  // Mod_AddNA
    case 11: base = t0.rgb * t1.rgb; alpha = t0.a; break;                                         // Mod_Opaque
    case 12: base = mix(t0.rgb * t1.rgb * 2.0, t0.rgb, t0.a); alpha = 1.0; break;                 // Opaque_Mod2xNA_Alpha
    case 13: base = t0.rgb; added = t1.rgb * t1.a; alpha = 1.0; break;                            // Opaque_AddAlpha
    case 14: base = t0.rgb; added = t1.rgb * t1.a * (1.0 - t0.a); alpha = 1.0; break;             // Opaque_AddAlpha_Alpha
    case 15: base = mix(t0.rgb * t1.rgb * 2.0, t0.rgb, t0.a);                                     // Opaque_Mod2xNA_Alpha_Add
             added = t2.rgb * t2.a * w.z; alpha = 1.0; break;
    case 16: base = t0.rgb; added = t1.rgb * t1.a; alpha = t0.a; break;                           // Mod_AddAlpha
    case 17: base = t0.rgb; added = t1.rgb * t1.a * (1.0 - t0.a);                                 // Mod_AddAlpha_Alpha
             alpha = t0.a + t1.a * Luminance(t1.rgb); break;
    case 18: base = mix(mix(t0.rgb, t1.rgb, t1.a), t0.rgb, t0.a); alpha = 1.0; break;             // Opaque_Alpha_Alpha
    case 19: base = mix(t0.rgb * t1.rgb * 2.0, t2.rgb, t2.a); alpha = 1.0; break;                 // Opaque_Mod2xNA_Alpha_3s
    case 20: base = t0.rgb; added = t1.rgb * t1.a * w.y; alpha = 1.0; break;                      // Opaque_AddAlpha_Wgt
    case 21: base = t0.rgb; added = t1.rgb * (1.0 - t0.a); alpha = t0.a + t1.a; break;            // Mod_Add_Alpha
    case 22: base = mix(t0.rgb * t1.rgb, t0.rgb, t0.a); alpha = 1.0; break;                       // Opaque_ModNA_Alpha
    case 23: base = t0.rgb; added = t1.rgb * t1.a * w.y; alpha = t0.a; break;                     // Mod_AddAlpha_Wgt
    case 24: base = mix(t0.rgb, t1.rgb, t1.a); added = t0.rgb * t0.a * w.x; alpha = 1.0; break;   // Opaque_Mod_Add_Wgt
    case 25:                                                                                      // Opaque_Mod2xNA_Alpha_UnshAlpha
    {
        float glow = clamp(t2.a * w.z, 0.0, 1.0);
        base = mix(t0.rgb * t1.rgb * 2.0, t0.rgb, t0.a) * (1.0 - glow); added = t2.rgb * glow; alpha = 1.0;
        break;
    }
    case 26:                                                                                      // Mod_Dual_Crossfade
    case 28:                                                                                      // Mod_Masked_Dual_Crossfade
    {
        // Three textures at the first coordinates, faded by the second's and third's weights; the masked one's alpha times
        // the fourth texture's (the second coordinates).
        vec4 c = mix(mix(t0, t1, clamp(w.y, 0.0, 1.0)), t2, clamp(w.z, 0.0, 1.0));
        base = c.rgb; alpha = kCombiner == 28 ? c.a * t3.a : c.a;
        break;
    }
    case 27: base = mix(mix(t0.rgb * t1.rgb * 2.0, t2.rgb, t2.a), t0.rgb, t0.a); alpha = 1.0; break;  // Opaque_Mod2xNA_Alpha_Alpha
    case 29: base = mix(t0.rgb, t1.rgb, t1.a); alpha = 1.0; break;                                // Opaque_Alpha
    case 34: base = t0.rgb; added = IllumSpecular(n, t1, sunLit); alpha = t0.a; break;            // Illum
    // Mod_Mod_Mod_Const: the constant is c_genericParams[0], which the crossfades read as the weights [believed]. No M2 batch
    // reaches it yet (its vertex shaders want a third UV set; SXC::ModelShader::Decode).
    case 35: { vec4 c = t0 * t1 * t2 * w; base = c.rgb; alpha = c.a; break; }
    default: break;
    }

    // FlashWOW: a non-packed batch with a third texture its two-texture combiner doesn't read (SXC::ModelShader::Batch's
    // stage 2 given coordinates, BeginModelShader): retail multiplies it in, usually a mask that shapes the quad (the ring
    // of fx_embraceofnothingness_precast's swirl, which drew as a square without it), as its projected and multi-texture
    // particle programs take their third texture.
    const int kThird = (kSources >> 4) & 3;
    const bool kReadsT2 = kCombiner == 15 || kCombiner == 19 || kCombiner == 25 || kCombiner == 26 || kCombiner == 27 ||
                          kCombiner == 28 || kCombiner == 35;
    if (kThird != 3 && !kReadsT2)
    {
        base *= t2.rgb;
        added *= t2.rgb;
        alpha *= t2.a;
    }

    // The alpha: the combiner's x the batch's (c28 / c29).
    alpha = clamp(alpha, 0.0, 1.0) * light.a;

    // The alpha key (blend mode 1). With the sun shadow on, the engine takes the alpha-tested pixel permutation and puts the
    // reference in pixel c2.w (CShaderEffect::UpdateAlphaRef; the render state's is 0 then), else the render state's
    // (misc.x). The reference is the batch's alpha x [Models] AlphaKeyRetail's threshold (128/255 as retail, else 3.3.5's
    // 224/255; CM2SceneRender::SetupMaterial), so the combiner's alpha x the batch's is tested, as the stock records do -
    // before the edge fade (retail cuts on the combiner's alpha, not the visibility).
    if ((kAlphaTest && alpha < regs.p[2].w) || (regs.misc.x > 0.0 && alpha < regs.misc.x))
    {
        discard;
    }

    alpha *= inEdge;

#if DEPTH
    // Retail's depth-based opacity: opacity x pow(saturate((the scene's depth - this pixel's) x scale), power).
    alpha *= pow(clamp(SceneGap() * pc.xform[1].x, 0.0, 1.0), max(pc.xform[1].y, 0.01));

    // [Model] DepthOpacityDebug (the push block's first column, w): red where the scene lies in front of the pixel (gap <= 0),
    // green the gap behind it (full at 2 yd), blue the scene's distance (full at 50 yd); opaque.
    if (pc.xform[0].w > 1.5)
    {
        // Mode 2: the raw distances (red the scene's, green the pixel's own; both full at 40 yd).
        oC0 = vec4(clamp(SceneZ() / 40.0, 0.0, 1.0), clamp(ViewDistance(gl_FragCoord.z) / 40.0, 0.0, 1.0), 0.0, 1.0);
        return;
    }

    if (pc.xform[0].w > 0.5)
    {
        float gap = SceneGap();
        oC0 = vec4(gap <= 0.0 ? 1.0 : 0.0, clamp(gap * 0.5, 0.0, 1.0), clamp(SceneZ() / 50.0, 0.0, 1.0), 1.0);
        return;
    }
#endif

    // Times the sun shadow's 0.7..1.
    float shade = sunLit * 0.3 + 0.7;
    vec3 colour = base * light.rgb * shade + added;

    // The stock fog: toward the fog colour as the factor falls.
    colour = mix(regs.p[2].rgb, colour, inFog);
    oC0 = vec4(colour, alpha);

    // The draw's glow (pixel rows 13, 14: SXC::Lights::DrawGlow), after the fog, faded by it.
    if (regs.p[13].w > 0.5)
    {
        vec4 g = int(regs.p[14].x + 0.5) == 0 ? t0 : t1;
        float mode = regs.p[13].w;
        float lit = max(g.r, max(g.g, g.b));
        float mask = mode < 1.5 ? 1.0 : mode < 2.5 ? g.a : smoothstep(regs.p[14].y, regs.p[14].y + max(regs.p[14].z, 0.001), lit);
        oC0.rgb += g.rgb * regs.p[13].rgb * mask * clamp(inFog, 0.0, 1.0);
    }
}
