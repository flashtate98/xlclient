// The graphics pipelines a draw binds, cached by what the draw needs; the samplers, the per-frame
// descriptor sets and the uniform slices a draw binds; and the record of one draw.
#pragma once

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Vk.hpp"

#include <cstdint>

namespace gxvk::vk::manifest { struct Record; }

// Two families of programs, combined per draw:
//
//   The backend's own (Shaders/*.vert, *.frag), in their own interface -- position, colour,
//   texcoord 0 and texcoord 1 at locations 0..3, the transform and parameters pushed:
//     vertex    FixedFunction  the position through the matrix the draw pushes (World * View * ProjNative),
//                              the texcoords through the stages' texture transforms
//               Ui             the engine's "UI" vertex shader: the position against c0..c3 pushed
//     fragment  FixedFunction  D3D9's texture stages 0 and 1 as the engine configures them, then the alpha test
//               Ui             the engine's "UI" pixel shader: texture * vertex colour, alpha test
//               Desaturate     the engine's "Desaturate" pixel shader: the texture's luminance * colour
//
//   The translated (Tools/VulkanShaders: the client's own DX9 shaders), in the translated interface --
//   vertex inputs and varyings at fixed locations per semantic, the constant registers in a uniform
//   slice at set 1, one combined image sampler per D3D sampler slot at set 0 binding <slot>:
//     vertex    Translated             a manifest vertex record's module
//               FixedFunctionSemantic  the fixed-function vertex stage in that interface, for a
//                                      translated pixel module drawn with no vertex shader
//     fragment  Translated             a manifest pixel record's module (a generated companion included)
//               FixedFunctionTranslated the fixed-function pixel stage in that interface, for a
//                                      translated vertex module drawn with no pixel shader
//
//   SXC: our terrain shader (Shaders/Terrain.vert, Terrain.frag), in the translated interface, in place
//   of the client's terrain records when [Terrain] OurShader is on: Terrain for both stages, the
//   record's options as specialization constants (Draw::terrainVertex / terrainFragment). And Decal for
//   both (Shaders/Decal.vert, Decal.frag): a projected texture's box, shaded onto the raised covers. And
//   Water for both (Shaders/Water.vert, Water.frag): the stock water materials' meshes, drawn by SXC/Water
//   through shaders named "SxcWater"; they read the lights' set 3.
//
// A pipeline is built for each distinct combination of vertex layout, programs (and records),
// topology, blend mode, depth and culling state, colour write mask, fill mode, sampler-slot set and
// render pass, on first use, and kept for the device's life. The viewport, the scissor, the depth
// bias and the blend constants are dynamic. Everything is Vulkan 1.0 core.
namespace gxvk::vk::pipelines
{
    /// Streams one draw may bind: one per distinct buffer of the engine's attribute table.
    constexpr uint32_t kMaxStreams = 8;

    /// The engine's vertex attributes (EGxVertexAttrib): position, blend weight, blend indices,
    /// normal, colour 0, colour 1, texcoord 0..7.
    constexpr uint32_t kAttribCount = 14;

    /// D3D's texture stages / sampler slots.
    constexpr uint32_t kTextureStages = 16;

    /// The constant register files of the translated interface: pixel c0..c15, vertex c0..c63 or
    /// c0..c255 (c0..c1023 with Retail models) by the vertex record's `vconst`.
    constexpr uint32_t kPixelRows       = 16;
    constexpr uint32_t kVertexRowsSmall = 64;
#if defined(WOWDECOMP_RETAIL_MODELS)
    constexpr uint32_t kVertexRowsLarge = 1024; // Retail bone palettes; 256-row modules read the front
#else
    constexpr uint32_t kVertexRowsLarge = 256;
#endif

    enum class VertexProgram : uint32_t
    {
        FixedFunction = 0,
        Ui            = 1,
        FixedFunctionSemantic = 2,
        Translated    = 3,
        Terrain       = 4,   // SXC:
        Decal         = 5,   // SXC: projected textures on the raised covers (step 5e)
        Water         = 6,   // SXC: our water (SXC/Water)
        Wmo           = 7,   // SXC: our WMO shader (kb: our-shaders)
        WmoWindow     = 8,   // SXC: the liquid windows (10, 14): Wmo.vert's WINDOW build (Vulkan/WmoWindows)
        Model         = 9,   // SXC: our model shader for retail models (kb: model-uber-shader)
        Particle      = 10,  // SXC: our particle shader for retail emitters (kb: modern-model-shaders, Particles)
        Projected     = 11,  // SXC: our projected-texture shader for retail models' projected batches
        Count
    };

    enum class FragmentProgram : uint32_t
    {
        FixedFunction = 0,
        Ui            = 1,
        Desaturate    = 2,
        FixedFunctionTranslated = 3,
        Translated    = 4,
        Terrain       = 5,   // SXC:
        Decal         = 6,   // SXC: projected textures on the raised covers (step 5e)
        Water         = 7,   // SXC: our water (SXC/Water)
        Wmo           = 8,   // SXC: our WMO shader (kb: our-shaders)
        WmoWindow     = 9,   // SXC: the liquid windows (10, 14), reading the water's scene copy (Vulkan/WmoWindows)
        WmoGlass      = 10,  // SXC: the liquid windows' glass depth (WmoWindow.frag's GLASS build; Vulkan/WmoWindows)
        WmoGlassFar   = 11,  // SXC: ... the next window the view enters after leaving the first (GLASS and FAR)
        Model         = 12,  // SXC: our model shader for retail models (kb: model-uber-shader)
        ModelDepth    = 13,  // SXC: ... a depth-faded batch: Model.frag's DEPTH build, reading the scene's depth (Vulkan/SceneDepth)
        Particle      = 14,  // SXC: our particle shader for retail emitters (kb: modern-model-shaders, Particles)
        Projected     = 15,  // SXC: our projected-texture shader for retail models' projected batches
        ParticleDepth = 16,  // FlashWOW: ... a soft (depth-faded) retail particle: Particle.frag's DEPTH build (Vulkan/SceneDepth)
        Count
    };

    // SXC: our model shader's options, packed (Shaders/Model.vert, Model.frag; kb: model-uber-shader). The same word for
    // both stages: bits 0-4 retail's pixel combiner (SXC::ModelShader's list), 5-6 / 7-8 / 9-10 the three texture stages'
    // coordinates (0 T1, 1 T2, 2 Env, 3 none), 11 the edge fade (Diffuse_EdgeFade_*), 12-13 the bones (the stock
    // permutation's: 0 the c31 matrix, 1 one bone, 2 four weights), 14 lit (the stock local-lighting permutation), 15-17 the
    // stock local lights (0-4), 18-19 the shadow mode (as the WMOs'), 20 the alpha test (the pixel permutation's: an alpha-key
    // material, cut below pixel c2.w, the [Models] AlphaKeyRetail threshold).
    namespace model
    {
        // Bits 0-5 the combiner (SXC::ModelShader's index, 0-63), 6-13 the four texture stages' coordinates (2 bits each:
        // 0 T1, 1 T2, 2 Env, 3 none), 14 the edge fade, 15-16 the bones, 17 lit, 18-20 the stock local lights, 21-22 the
        // shadow mode, 23 the alpha test.
        constexpr uint32_t kCombinerMask = 0x3Fu, kSourceShift = 6, kSourceMask = 0xFFu, kEdgeFade = 1u << 14, kBonesShift = 15;
        constexpr uint32_t kLit = 1u << 17, kLightsShift = 18, kShadowShift = 21, kAlphaTest = 1u << 23;
        inline uint32_t Combiner(uint32_t o) { return o & kCombinerMask; }
        inline uint32_t Sources(uint32_t o) { return (o >> kSourceShift) & kSourceMask; }
        inline uint32_t Source(uint32_t o, uint32_t stage) { return (o >> (kSourceShift + 2u * stage)) & 3u; }
        inline uint32_t Bones(uint32_t o) { return (o >> kBonesShift) & 3u; }
        inline uint32_t Lights(uint32_t o) { return (o >> kLightsShift) & 7u; }
        inline uint32_t ShadowMode(uint32_t o) { return (o >> kShadowShift) & 3u; }
        /// The samplers the pixel module declares: the batch's textures (0-3; 3 the masked crossfade's mask) and the stock
        /// shadow cascades (4-7). Always all eight, whatever the shadow mode: Model.frag declares and loads s4-s7 in every
        /// permutation (behind the kShadowMode branch, which the specialisation folds but SPIR-V still counts as a static
        /// use), and a layout without them is invalid (VUID-VkGraphicsPipelineCreateInfo-layout-07988). A mode the draw
        /// doesn't sample in binds whatever the stage holds, or the white image.
        inline uint32_t SamplerMask(uint32_t)
        {
            return 0xFFu;
        }
    }

    // SXC: our particle shader's options (Shaders/Particle.vert, Particle.frag; SXC::ParticleShader), in Draw::modelOptions:
    // bit 0 the program (0 Particle_Mod, 1 multi-texture), 1-2 its bits (1 the third texture's colour and colour x4, 2 alpha
    // x4), 3 lit. FlashWOW: the soft particles (ParticleDepth) take the push block's third column (the native projection's
    // P22, P32, P23, P33) and fourth (the viewport's depth range, the fade distance in yd, how the blend fades: 0 the alpha,
    // 1 the colour and alpha, 2 towards white, 3 towards grey).
    namespace particle
    {
        constexpr uint32_t kProgramMask = 0x1u, kBitsShift = 1, kLit = 1u << 3;
    }

    // SXC: our projected-texture shader's options (Shaders/Projected.vert, Projected.frag; SXC::ProjectedShader), in
    // Draw::modelOptions: bits 0-1 the batch's textures (1-3), 2 lit (the stock Diffuse_Proj_Proj records).
    namespace projected
    {
        constexpr uint32_t kTexturesMask = 0x3u, kLit = 1u << 2;
    }

    // SXC: our WMO shader's options, packed (Shaders/Wmo.vert, Wmo.frag; kb: our-shaders). The same word
    // for both stages: bits 0-4 the material's retail shader id (0-31), 5 lit (the stock lighting mode
    // isn't 0), 6-7 the shadow mode (CShaderEffect::s_shadowValue: 0 none, 1 one cascade, 2-3 all), 8 a
    // second vertex colour and UV set in the vertex (PNC2T2), 9 a third texture (Cataclysm's three-texture
    // shaders), 10 an alpha-key material (blend mode 1: cut where texture 0's alpha is below half, retail's).
    namespace wmo
    {
        constexpr uint32_t kShaderMask = 0x1Fu, kLit = 1u << 5, kShadowShift = 6, kSecondSet = 1u << 8, kThirdTexture = 1u << 9;
        constexpr uint32_t kAlphaKey = 1u << 10;
        /// An alpha-blended material (mode 2) in a transition batch: which of its two passes (1 the exterior light,
        /// premultiplied over; 2 the interior light, added). The stock passes (blends 9, 7) drew it opaque.
        constexpr uint32_t kTransitionShift = 11, kTransitionExterior = 1u << kTransitionShift, kTransitionInterior = 2u << kTransitionShift;
        inline uint32_t TransitionPass(uint32_t o) { return (o >> kTransitionShift) & 3u; }
        inline uint32_t Shader(uint32_t o) { return o & kShaderMask; }
        inline uint32_t ShadowMode(uint32_t o) { return (o >> kShadowShift) & 3u; }
        /// The samplers the pixel module declares: the material's textures (0, 1, 2), the stock shadow
        /// cascades (4-7), and retail's 22 and 23's further textures (8-13: color_3, flags_3,
        /// runTimeData[0..3]; MapObjCata::Apply). Always every one of them, whatever the shader and shadow mode: Wmo.frag loads all of them in every permutation
        /// (behind specialisation-constant branches, still static uses in SPIR-V), and a layout without one is invalid
        /// (VUID-VkGraphicsPipelineCreateInfo-layout-07988). A slot the draw doesn't sample in binds the white image.
        inline uint32_t SamplerMask(uint32_t)
        {
            return 0x7u | 0xF0u | (0x3Fu << 8);
        }
    }

    // SXC: our terrain shader's options, packed (Shaders/Terrain.vert, Terrain.frag).
    namespace terrain
    {
        // Vertex: bits 0-1 layers - 1, 2 shadow, 3 env, 4 vertex colour, 5 specular, 6 point lights; the
        // covers (step 5c): 7 raised through the tessellation, 8 the lowered underlay of a raised chunk,
        // 9 big alpha (the raised points read the alpha map like the pixel record does).
        constexpr uint32_t kVertexShadow = 1u << 2, kVertexEnv = 1u << 3, kVertexColor = 1u << 4, kVertexSpecular = 1u << 5, kVertexPointLights = 1u << 6;
        constexpr uint32_t kVertexTess = 1u << 7, kVertexSunk = 1u << 8, kVertexBigAlpha = 1u << 9;
        // Fragment: bits 0-1 layers - 1, 2-3 shadow group (0 none, 1 one cascade, 2 all), 4 big alpha,
        // 5 unlit layers, 6 nine taps (shadow mode 3), 7 layer 0 a cube map (a reflective layer), 8 a second
        // view's copy (Vulkan/View.cpp: writes nothing into the covers' grids).
        constexpr uint32_t kFragmentBigAlpha = 1u << 4, kFragmentUnlit = 1u << 5, kFragmentNineTaps = 1u << 6, kFragmentCube = 1u << 7;
        constexpr uint32_t kFragmentSecondView = 1u << 8;
        inline uint32_t Layers(uint32_t options) { return (options & 3u) + 1u; }
        inline uint32_t ShadowGroup(uint32_t fragment) { return (fragment >> 2) & 3u; }
        /// The first slot of the layers' height textures (`_h`, one per layer; white where a layer has none).
        constexpr uint32_t kHeightSlot = 9;
        /// The samplers a fragment module of these options declares: the layers, the alpha map, the
        /// cascades, the layers' height textures.
        inline uint32_t SamplerMask(uint32_t fragment)
        {
            const uint32_t group = ShadowGroup(fragment);
            const uint32_t layers = Layers(fragment);
            return ((1u << (layers + 1u)) - 1u) | (group >= 1 ? 1u << 5 : 0u) | (group >= 2 ? 0xEu << 5 : 0u) | (((1u << layers) - 1u) << kHeightSlot);
        }
    }

    struct Stream
    {
        VkBuffer     buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;     ///< byte offset the stream starts at inside the buffer
        uint32_t     stride = 0;
    };

    /// One vertex attribute: where in which stream, and how it is encoded.
    struct Attribute
    {
        uint32_t binding = 0;        ///< the stream
        uint32_t offset  = 0;        ///< inside the vertex
        VkFormat format  = VK_FORMAT_UNDEFINED;
    };

    /// One texture stage: the image's view and id (texture::Image), its sampler key (CGxTexFlags
    /// bits 0-4 and 9-13) and whether the image is a cube map.
    struct Texture
    {
        VkImageView view       = VK_NULL_HANDLE;
        uint32_t    imageId    = 0;
        uint32_t    samplerKey = 0;
        bool        cube       = false;
    };

    /// SXC: one instanced draw of a run list (the instanced grass, step 7): indices of the bound index
    /// buffer, instances of the instance-rate streams; `copy` picks the copy stream's entry (the grass
    /// density, step 7d: 0 the plants themselves).
    struct Run
    {
        uint32_t firstIndex    = 0;
        uint32_t indexCount    = 0;
        int32_t  vertexOffset  = 0;
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 0;
        uint32_t copy          = 0;
        float    distance      = 0.0f;   ///< SXC: yd from the player to the run's chunk (a second view takes the near ones)
    };

    /// One draw, as the device reads it off the engine.
    struct Draw
    {
        Stream    streams[kMaxStreams];
        uint32_t  streamCount = 0;
        Attribute attribs[kAttribCount];   ///< by EGxVertexAttrib; set where attribMask has the bit
        uint32_t  attribMask  = 0;

        bool     indexed     = false;
        VkBuffer indexBuffer = VK_NULL_HANDLE;   ///< 16-bit indices, bound at offset 0
        uint32_t firstIndex  = 0;
        uint32_t count       = 0;                ///< indices when indexed, vertices otherwise

        uint32_t topology = 3;       ///< EGxPrim
        uint32_t blend    = 0;       ///< EGxBlend

        /// The render states that shape the pipeline, as D3D9 would see them after the master
        /// enables: the depth test (its compare op by the engine's GxRs_DepthFunc value: 0
        /// LESS_OR_EQUAL, 1 EQUAL, 2 GREATER_OR_EQUAL, 3 LESS), the depth write, the culling (0
        /// none, 1 the clockwise face, 2 the counter-clockwise face), the colour write mask (R 1, G
        /// 2, B 4, A 8), the fill mode.
        bool     depthTest  = false;
        bool     depthWrite = false;
        uint32_t depthFunc  = 0;
        uint32_t cull       = 0;
        uint32_t colourMask = 0xF;
        bool     wireframe  = false;

        /// The dynamic states: D3D9's DEPTHBIAS, as Vulkan's constant depth bias factor (units of
        /// the depth buffer's smallest step); D3D9's BLENDFACTOR, for the ConstantAlpha blend.
        float depthBias        = 0.0f;
        float depthBiasSlope   = 0.0f;    ///< SXC: the slope factor with it (CGxDeviceVulkan::IRenderStates)
        float blendConstant[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        VertexProgram           vertex         = VertexProgram::FixedFunction;
        FragmentProgram         fragment       = FragmentProgram::FixedFunction;
        const manifest::Record* vertexRecord   = nullptr;   ///< with VertexProgram::Translated
        const manifest::Record* fragmentRecord = nullptr;   ///< with FragmentProgram::Translated
        uint32_t terrainVertex   = 0;   ///< SXC: with VertexProgram::Terrain, terrain::kVertex* options
        uint32_t terrainFragment = 0;   ///< SXC: with FragmentProgram::Terrain, terrain::kFragment* options
        bool     terrainUnderlay = false; ///< SXC: a raised terrain chunk: draw it flat and lowered first (kVertexSunk)
        uint32_t wmoOptions      = 0;     ///< SXC: with VertexProgram::Wmo, wmo::k* options (both stages)
        uint32_t modelOptions    = 0;     ///< SXC: with VertexProgram::Model, model::k* options (both stages)
        uint32_t lightsSurface = 0;       ///< SXC: which of our lights a lit translated module takes (lights::Surface: any, outdoor, indoor, off)

        /// The push constants (Shaders/Push.glsl): the transform (the row-major matrix, or c0..c3),
        /// the parameters (alpha reference, textured stages, colour ops, alpha ops) and the texture
        /// transforms of stages 0 and 1 (identity by default): per stage the columns giving u and v
        /// from (x, y, z, 1), stage s at tex[8s] (u) and tex[8s + 4] (v).
        float xform[16] = {};
        float params[4] = {};
        float tex[16]   = { 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f };
        /// SXC: D3D9's linear vertex fog for the fixed-function programs: GxRs_FogStart,
        /// GxRs_FogEnd, GxRs_FogColor's RGB as one integer (exact in a float), 1 when on.
        float fog[4]    = {};

        Texture  textures[kTextureStages];   ///< set where textureMask has the bit
        uint32_t textureMask = 0;

        /// The translated interface's constants: the vertex register file (vertexRows rows of four
        /// floats), the pixel register file (kPixelRows rows) and the misc row (alpha reference / 255,
        /// 0, colour op, alpha op). Read when either program is of the translated family.
        const float* vertexRegs = nullptr;
        uint32_t     vertexRows = kVertexRowsSmall;
        uint32_t     vertexRowsUsed = 0;   ///< rows of vertexRegs worth uploading (0 = all vertexRows)
        /// SXC: which state of the device's vertex register file vertexRegs holds (bumped at every flush that
        /// changes it); 0 = not known (a copy, other registers): the slice is compared or written whole.
        uint64_t     vertexRegsGen = 0;
        const float* pixelRegs  = nullptr;
        float        misc[4]    = {};

        VkViewport viewport = {};
        VkRect2D   scissor  = {};

        /// SXC: the instanced grass (step 7): the streams fed per instance (bit per stream), the stream
        /// whose first 48 bytes are a plant's rows (a grass vertex record reads them at locations
        /// 13..15; -1 none), and the runs recorded instead of the one draw (indexed; `count` ignored).
        /// Step 7d: the copy stream (stride 0, 16 bytes an entry: a run's `copy` binds its entry; -1 none).
        uint32_t   instanceStreams = 0;
        int32_t    plantStream     = -1;
        int32_t    copyStream      = -1;
        const Run* runs     = nullptr;
        uint32_t   runCount = 0;
    };

    /**
     * The shader modules, the descriptor set layouts, the pipeline cache, the per-slot descriptor
     * pools, the uniform ring and the constant stream. After memory::Init(), texture::Init() and
     * shaders::Init(). Idempotent.
     */
    bool Init();

    /// Everything, after the device is idle. Before shaders::Shutdown(), texture::Shutdown() and
    /// memory::Shutdown().
    void Shutdown();

    /// SXC: something else bound its own pipeline, sets and viewport on the main command buffer (an
    /// effect between the engine's draws): the next draw binds everything again.
    void ForgetBound();

    /// SXC: the draws recorded next are a second view's copies (Vulkan/View.cpp): they may not take the uniform
    /// ring's last chunks, kept for the frame's own draws.
    void SetSecondView(bool on);

    /**
     * Records one draw into an open render pass: the pipeline for the draw's key (built on first
     * use), the descriptor sets of its textures and constants, the vertex and index buffers, the
     * viewport and scissor, the push constants, the draw call. Binds only what changed since the
     * last draw of the same command buffer and frame.
     *
     * @param VkCommandBuffer cmd : the frame's main command buffer, its pass open
     * @param VkRenderPass pass : the pass it is open on (the frame's RenderPass())
     * @param uint32 passGeneration : frame::PassGeneration(); a change discards every pipeline
     * @param uint64 serial : frame::Serial()
     * @param uint32 slot : frame::Slot(), which per-slot pools the frame uses
     * @return bool drawn : false when the draw could not be issued (logged once per reason)
     */
    bool Record(VkCommandBuffer cmd, VkRenderPass pass, uint32_t passGeneration, uint64_t serial, uint32_t slot, const Draw& draw);

    struct Stats
    {
        uint64_t drawn          = 0;
        uint64_t skipped        = 0;   ///< draws refused for any reason below or a missing position
        uint64_t refusedKeys    = 0;   ///< draws whose pipeline could not be built (logged once per reason)
        uint64_t cubeMismatch   = 0;   ///< draws whose texture is not the kind the sampler slot wants
        uint64_t pipelineBuilds = 0;
        uint32_t pipelines      = 0;   ///< live
        uint32_t samplers       = 0;   ///< live
        uint32_t layouts        = 0;   ///< distinct sampler-slot sets
        uint64_t descriptorSets = 0;   ///< set-0 sets allocated over the session
        uint64_t descriptorHits = 0;   ///< draws that found their set written this frame
        uint64_t descriptorFull = 0;   ///< draws refused because the frame's pool was exhausted
        uint64_t regsSlices     = 0;   ///< uniform slices written
        uint64_t regsReused     = 0;   ///< draws that bound the previous slice again
        uint64_t regsBytes      = 0;
        uint64_t regsFull       = 0;   ///< draws refused because the frame's uniform ring was exhausted
        uint64_t regsSecondRefused = 0;   ///< SXC: second-view copies refused at the ring's reserve
    };
    void GetStats(Stats& out);
}
