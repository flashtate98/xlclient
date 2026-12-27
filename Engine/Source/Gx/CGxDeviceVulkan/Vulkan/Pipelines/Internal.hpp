// The pipelines' shared internals: the key, the tables, the state and the helpers every part of
// Vulkan/Pipelines/ uses.
#pragma once

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Pipelines.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Context.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Frame.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Loader.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Log.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Manifest.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Memory.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Shaders.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Texture.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Vk.hpp"

#include <cstdint>

// The pipelines live in Vulkan/Pipelines/, one file per responsibility, over this one header.
// Nothing here is visible outside it: the public face is Vulkan/Pipelines.hpp.
//
//   Programs     the backend's own shader modules (Shaders/Spirv.inc) and the translated ones
//   Layouts      the set-0 layouts (one per sampler-slot set), the set-1 layout, the pipeline layouts
//   Build        the blend and topology tables, the vertex input of each program family, the
//                pipeline of a key, the pipeline table
//   Samplers     the sampler cache, keyed on CGxTexFlags
//   Descriptors  the per-slot set-0 pools and their per-frame cache, the 1x1 white images
//   Regs         the per-slot uniform ring the translated interface's constant slices are written into
//   Pipelines.cpp  Init, Shutdown and the record of one draw
namespace gxvk::vk::pipelines::detail
{
    namespace context  = gxvk::vk::context;
    namespace frame    = gxvk::vk::frame;
    namespace loader   = gxvk::vk::loader;
    namespace manifest = gxvk::vk::manifest;
    namespace memory   = gxvk::vk::memory;
    namespace shaders  = gxvk::vk::shaders;
    namespace texture  = gxvk::vk::texture;

    using gxvk::log::Write;
    using gxvk::log::Debug;
    using gxvk::log::Info;
    using gxvk::log::Warn;
    using gxvk::log::Error;
    using gxvk::vk::ResultName;
    using gxvk::vk::pipelines::kMaxStreams;
    using gxvk::vk::pipelines::kAttribCount;
    using gxvk::vk::pipelines::kTextureStages;
    using gxvk::vk::pipelines::kPixelRows;
    using gxvk::vk::pipelines::kVertexRowsSmall;
    using gxvk::vk::pipelines::kVertexRowsLarge;
    using gxvk::vk::pipelines::Attribute;
    using gxvk::vk::pipelines::Draw;
    using gxvk::vk::pipelines::Texture;
    using gxvk::vk::pipelines::VertexProgram;
    using gxvk::vk::pipelines::FragmentProgram;

    /// Pipelines kept at once: a session's distinct combinations are some hundreds with the
    /// translated families; a full table refuses the draw and says so once.
    constexpr uint32_t kMaxPipelines = 2048;

    /// The push constants of Shaders/Push.glsl: a mat4, a vec4, three vec4 of texture transform and
    /// the fixed-function fog vec4, 144 bytes (above Vulkan's guaranteed 128; Init() declines a
    /// device that offers less). Every pipeline layout carries the range; the translated modules do
    /// not read it.
    // SXC: + 4 floats of fixed-function fog (was 128 bytes).
    constexpr uint32_t kPushBytes = 16 * sizeof(float) + 4 * sizeof(float) + 16 * sizeof(float) + 4 * sizeof(float);

    /// Samplers kept at once.
    constexpr uint32_t kMaxSamplers = 64;

    /// The sampler key of the white images: nearest, clamp.
    constexpr uint32_t kWhiteSamplerKey = 0;

    /// Distinct sampler-slot sets (set-0 layouts) kept at once.
    constexpr uint32_t kMaxLayouts = 32;

    /// Set-0 descriptor sets one frame may allocate, and the combined image samplers behind them.
    // SXC (FlashWOW): the sets are kept across the slot's frames (Descriptors.cpp); the pool holds four times a
    // frame's old ceiling, and is reset at a frame's start once fewer than kSetsPerFrame are left.
    constexpr uint32_t kSetsPerFrame       = 4096;
    constexpr uint32_t kSetsPerSlot        = 4 * kSetsPerFrame;
    constexpr uint32_t kDescriptorsPerSlot = 6 * kSetsPerSlot;  // SXC: our terrain's sets hold up to 13 (heights)

    /// The per-slot cache over those sets: twice the sets, a power of two, for short probes.
    constexpr uint32_t kCacheSlots = 2 * kSetsPerSlot;
    static_assert((kCacheSlots & (kCacheSlots - 1)) == 0, "the probe masks with kCacheSlots - 1");

    /// The uniform ring: chunks per frame slot, each a mapped UNIFORM_BUFFER with one set-1
    /// descriptor over it; a frame that fills a chunk moves to the next.
    constexpr uint32_t     kRegsChunkBytes = 4u * 1024u * 1024u;
    // SXC: 16 chunks (64 MiB, ~15,000 slices of 4.4 KB) ran out over Boralus with the water's mirror copying every
    // draw, and the frame's later draws (units, M2s, sky, water, far WMOs) were dropped (Seyri, 2026-11-27). Made on
    // demand, so a lighter frame never opens them.
    constexpr uint32_t     kMaxRegsChunks  = 32;
    // SXC: the last chunks only for the frame's own draws: a second view's copies (the mirror) stop before them, so
    // the mirror can lose reflections but never the world its draws.
    constexpr uint32_t     kRegsMainReserve = 8;

    /// One uniform slice of the translated interface: p[16], misc, v[rows] (Shaders: the Regs
    /// block). The set-1 descriptor's range is the larger class; a 64-row module reads the first
    /// kSliceBytesSmall bytes of it.
    constexpr uint32_t kSliceHeadBytes  = (kPixelRows + 1) * 16;
    constexpr uint32_t kSliceBytesSmall = kSliceHeadBytes + kVertexRowsSmall * 16;
    constexpr uint32_t kSliceBytesLarge = kSliceHeadBytes + kVertexRowsLarge * 16;

    /// The constant stream a vertex without a colour or a texcoord reads at stride 0: 16 bytes of
    /// D3DCOLOR white at 0 (opaque white), 16 zero bytes at 16 (a zero texcoord).
    constexpr uint32_t kConstantColourOffset   = 0;
    constexpr uint32_t kConstantTexcoordOffset = 16;
    constexpr uint32_t kConstantBytes          = 32;

    constexpr uint32_t kVertexPrograms   = static_cast<uint32_t>(VertexProgram::Count);
    constexpr uint32_t kFragmentPrograms = static_cast<uint32_t>(FragmentProgram::Count);

    /// The engine attribute indices (EGxVertexAttrib) the programs read.
    constexpr uint32_t kAttribPosition  = 0;
    constexpr uint32_t kAttribBlendWeight  = 1;  // SXC: our model shader (the bones)
    constexpr uint32_t kAttribBlendIndices = 2;
    constexpr uint32_t kAttribNormal    = 3;  // SXC: our terrain shader
    constexpr uint32_t kAttribColor0    = 4;
    constexpr uint32_t kAttribColor1    = 5;  // SXC: our WMO shader (the blend set)
    constexpr uint32_t kAttribTexCoord0 = 6;
    constexpr uint32_t kAttribTexCoord1 = 7;
    constexpr uint32_t kAttribTexCoord2 = 8;  // the fixed-function semantic stage's four-tap sets (FfSem.vert)
    constexpr uint32_t kAttribTexCoord3 = 9;

    /// Whether a program is of the translated family (reads set 1, the semantic interface).
    inline bool TranslatedFamily(VertexProgram v) { return v == VertexProgram::Translated || v == VertexProgram::FixedFunctionSemantic || v == VertexProgram::Terrain || v == VertexProgram::Decal || v == VertexProgram::Water || v == VertexProgram::Wmo || v == VertexProgram::WmoWindow || v == VertexProgram::Model || v == VertexProgram::Particle || v == VertexProgram::Projected; }
    inline bool TranslatedFamily(FragmentProgram f) { return f == FragmentProgram::Translated || f == FragmentProgram::FixedFunctionTranslated || f == FragmentProgram::Terrain || f == FragmentProgram::Decal || f == FragmentProgram::Water || f == FragmentProgram::Wmo || f == FragmentProgram::WmoWindow || f == FragmentProgram::WmoGlass || f == FragmentProgram::WmoGlassFar || f == FragmentProgram::Model || f == FragmentProgram::ModelDepth || f == FragmentProgram::Particle || f == FragmentProgram::Projected || f == FragmentProgram::ParticleDepth; }

    /// What a pipeline is built from. Compared bytewise, so every byte is set (zeroed first).
    struct Key
    {
        VkRenderPass pass;
        uint32_t     passGen;
        uint32_t     streamCount;
        uint32_t     stride[kMaxStreams];
        Attribute    attribs[kAttribCount];
        uint32_t     attribMask;
        uint32_t     topology;
        uint32_t     blend;
        uint32_t     depthTest;       ///< 0 / 1
        uint32_t     depthWrite;      ///< 0 / 1
        uint32_t     depthFunc;
        uint32_t     cull;
        uint32_t     colourMask;
        uint32_t     wireframe;       ///< 0 / 1
        uint32_t     vertex;
        uint32_t     fragment;
        uint16_t     vertexRecord;    ///< manifest index, kNoRecord when not Translated
        uint16_t     fragmentRecord;
        uint32_t     layoutIndex;     ///< the set-0 layout (sampler-slot set)
        uint32_t     terrainVertex;   ///< SXC: VertexProgram::Terrain's options, else 0
        uint32_t     terrainFragment; ///< SXC: FragmentProgram::Terrain's options, else 0
        uint32_t     instanceStreams; ///< SXC: streams fed per instance (instanced grass)
        uint32_t     plantStream;     ///< SXC: the plant rows' stream + 1; 0 none
        uint32_t     copyStream;      ///< SXC: the grass copies' number stream + 1; 0 none
        uint32_t     wmoOptions;      ///< SXC: VertexProgram::Wmo's options (wmo::k*), else 0
        uint32_t     modelOptions;    ///< SXC: VertexProgram::Model's options (model::k*), else 0
    };

    struct Entry
    {
        Key        key;
        VkPipeline pipeline = VK_NULL_HANDLE;   ///< VK_NULL_HANDLE: the key was refused, remembered so it is not retried
        uint64_t   hash     = 0;                ///< SXC: KeyHash(key), for the index below
    };

    /// SXC (FlashWOW): the entries' index, open addressing on the key's hash: Lookup scanned every entry
    /// with a whole-key memcmp (hundreds of pipelines with the retail models), per draw.
    constexpr uint32_t kIndexSlots = 4096;   ///< a power of two, at least twice kMaxPipelines

    /// What is bound on the command buffer being recorded; stale across command buffers and frames.
    struct Bound
    {
        VkCommandBuffer  cmd      = nullptr;
        uint64_t         serial   = 0;
        VkPipeline       pipeline = VK_NULL_HANDLE;
        VkPipelineLayout layout   = VK_NULL_HANDLE;
        VkDescriptorSet  set0     = VK_NULL_HANDLE;
        VkDescriptorSet  set1     = VK_NULL_HANDLE;
        VkDescriptorSet  set2     = VK_NULL_HANDLE;   ///< SXC: the covers' (our terrain shader)
        VkDescriptorSet  set3     = VK_NULL_HANDLE;   ///< SXC: the lights' (our terrain shader)
        VkDescriptorSet  set4     = VK_NULL_HANDLE;   ///< SXC: the covers' for our WMO shader (16's ground wetness)
        uint32_t         offset1  = 0;
        bool             have1    = false;
        VkBuffer         vbs[kMaxStreams + 1]     = {};
        VkDeviceSize     offsets[kMaxStreams + 1] = {};
        uint32_t         vbCount  = 0;
        VkBuffer         ib       = VK_NULL_HANDLE;
        VkViewport       viewport = {};
        VkRect2D         scissor  = {};
        bool             placed   = false;
        float            push[kPushBytes / sizeof(float)] = {};
        bool             pushed   = false;
        float            depthBias        = 0.0f;
        float            depthBiasSlope   = 0.0f;   ///< SXC:
        bool             biasSet          = false;
        float            blendConstant[4] = {};
        bool             blendSet         = false;
    };

    struct SamplerEntry
    {
        uint32_t  key     = 0;
        VkSampler sampler = VK_NULL_HANDLE;
    };

    /// One set-0 layout: binding s for each slot s of the mask, and the pipeline layout over it
    /// and the set-1 layout (SXC: and the covers' set 2, for our terrain shader).
    struct LayoutEntry
    {
        uint32_t              mask   = 0;
        uint32_t              extra  = 0;       ///< SXC: kExtraCover (set 2 Vulkan/Cover's, set 3 Vulkan/Lights'), kExtraLights (set 2 empty, set 3 the lights'), kExtraWater (set 2 Vulkan/Water's, set 3 the lights')

        VkDescriptorSetLayout set0   = VK_NULL_HANDLE;
        VkPipelineLayout      layout = VK_NULL_HANDLE;
    };

    /// One set-0 descriptor set written this frame, for one (mask, images, samplers) tuple.
    struct CacheEntry
    {
        uint64_t        serial = 0;   ///< SXC: the pool generation it was written in; another means empty
        uint32_t        mask   = 0;
        uint32_t        imageId[kTextureStages]    = {};
        uint32_t        samplerKey[kTextureStages] = {};
        VkDescriptorSet set    = VK_NULL_HANDLE;
    };

    /// One frame slot's set-0 pool and the cache over the sets allocated from it this frame, and
    /// its uniform ring.
    struct SlotSets
    {
        VkDescriptorPool pool      = VK_NULL_HANDLE;
        uint64_t         serial    = 0;        ///< the frame the pool was last reset for
        uint32_t         allocated = 0;        ///< sets taken from the pool since its last reset
        uint64_t         generation = 0;       ///< SXC: bumped at each reset of the pool (the cache's entries carry it)
        CacheEntry*      cache     = nullptr;  ///< kCacheSlots entries, heap

        memory::Buffer  regs[kMaxRegsChunks];
        VkDescriptorSet regsSet[kMaxRegsChunks] = {};
        uint32_t        regsCount  = 0;        ///< chunks made
        uint32_t        regsUsed   = 0;        ///< chunks written this frame (the current one included)
        uint32_t        regsCursor = 0;        ///< next free byte of the current chunk
        uint64_t        regsSerial = 0;        ///< the frame the ring was last reset for
        /// The last slice written this frame, to bind again rather than write twice: its head (the pixel
        /// rows and misc) and which state of the vertex registers it holds (SXC: compared by that, not
        /// row by row; 0 = written from registers of no known state).
        uint8_t         lastHead[kSliceHeadBytes] = {};
        uint64_t        lastVertexGen   = 0;
        uint32_t        lastSliceBytes  = 0;
        VkDescriptorSet lastSliceSet    = VK_NULL_HANDLE;
        uint32_t        lastSliceOffset = 0;
    };

    struct State
    {
        bool                  ready  = false;
        VkDevice              device = nullptr;
        const loader::Device* dapi   = nullptr;
        VkShaderModule        vert[kVertexPrograms]   = {};   ///< the backend's own; Translated stays null
        VkShaderModule        frag[kFragmentPrograms] = {};
        VkShaderModule        terrainVert       = VK_NULL_HANDLE;   ///< SXC: Shaders/Terrain.vert
        VkShaderModule        terrainFrag[2][2][4][3] = {};         ///< SXC: Shaders/Terrain.frag by bindless covers, cube layer 0, layers - 1, shadow group
        VkShaderModule        terrainPatchVert = VK_NULL_HANDLE;    ///< SXC: raised chunks (step 5c): Shaders/TerrainPatch.vert,
        VkShaderModule        terrainTesc[4]   = {};                ///<      Terrain.tesc by layers - 1,
        VkShaderModule        terrainTese[4]   = {};                ///<      Terrain.tese by layers - 1 (made where the device tessellates)
        VkDescriptorSetLayout regsLayout = VK_NULL_HANDLE;    ///< set 1: one dynamic uniform buffer, both stages
        VkDescriptorSetLayout emptyLayout = VK_NULL_HANDLE;   ///< SXC: set 2 of the lit translated pipelines (they read set 3 only)
        VkDescriptorPool      regsPool   = VK_NULL_HANDLE;    ///< the set-1 sets, for the session
        VkPipelineCache       cache      = VK_NULL_HANDLE;
        memory::Buffer        constant;                       ///< the constant stream (kConstantBytes)
        Entry*                entries    = nullptr;           ///< kMaxPipelines, heap
        uint16_t              index[kIndexSlots] = {};        ///< SXC: entry + 1 per slot, 0 = empty (Lookup)
        const Entry*          lastEntry = nullptr;            ///< SXC: the last draw's entry and its key: a run of draws on one
        Key                   lastKey   = {};                 ///<      pipeline skips the hash (Lookup); cleared with the entries
        uint32_t              entryCount = 0;
        uint32_t              passGen    = 0;                 ///< the generation the entries were built for
        Bound                 bound;
        Bound                 boundSecond;                    ///< SXC: a second view's secondary buffer (Vulkan/View.cpp), recorded alongside
        bool                  secondView = false;             ///< SXC: the draw being recorded is a second view's copy (SetSecondView)
        bool                  warnedSecondRegs = false;       ///< SXC: the copies' stop at the ring's reserve, logged once

        LayoutEntry  layouts[kMaxLayouts];
        uint32_t     layoutCount = 0;

        SamplerEntry samplers[kMaxSamplers];
        uint32_t     samplerCount = 0;
        float        anisoMax     = 1.0f;                     ///< maxSamplerAnisotropy when the feature is on, else 1

        uint32_t     regsAlign = 256;                         ///< minUniformBufferOffsetAlignment
        bool         wireframe = false;                       ///< fillModeNonSolid: a LINE polygon mode is legal

        SlotSets       slots[frame::kFramesInFlight];
        texture::Image white;                                 ///< 1x1 opaque white, made on first need
        texture::Image whiteCube;                             ///< 1x1 opaque white cube map, made on first need
        bool           whiteFailed     = false;
        bool           whiteCubeFailed = false;

        gxvk::vk::pipelines::Stats stats;
        bool warnedFull     = false;
        bool warnedKey      = false;
        bool warnedSamplers = false;
        bool warnedSets     = false;
        bool warnedLayouts  = false;
        bool warnedRegs     = false;
    };
    extern State s;

    // Programs.cpp
    bool CreatePrograms();
    /// SXC: a hash of the backend's own modules' SPIR-V (after CreatePrograms): the saved pipeline cache's key.
    uint64_t ProgramsHash();
    bool CreateTerrainModules();  // SXC:
    void DestroyPrograms();
    VkShaderModule VertexModule(const Key& k);
    VkShaderModule FragmentModule(const Key& k);
    /// SXC: the specialization constants of a key's terrain stage (null for any other program). The
    /// returned info points into `storage`, which must outlive the pipeline's creation.
    struct TerrainSpecialization
    {
        VkSpecializationMapEntry entries[8];
        uint32_t                 values[8];
        VkSpecializationInfo     info;
    };
    const VkSpecializationInfo* VertexSpecialization(const Key& k, TerrainSpecialization& storage);
    const VkSpecializationInfo* FragmentSpecialization(const Key& k, TerrainSpecialization& storage);
    /// SXC: a raised terrain chunk's tessellation stages (null modules for any other key); the
    /// evaluation stage takes the vertex constants (VertexSpecialization).
    bool TerrainTessellated(const Key& k);
    VkShaderModule TessControlModule(const Key& k);
    VkShaderModule TessEvalModule(const Key& k);

    // Layouts.cpp
    bool CreateRegsLayout();
    constexpr uint32_t kExtraNone = 0, kExtraCover = 1, kExtraLights = 2, kExtraWater = 3;  // SXC: LayoutEntry::extra
    constexpr uint32_t kExtraWmo = 4;   // SXC: our WMO shader: set 2 its extra vertex data (Vulkan/WmoExtra), set 3 the lights'
    constexpr uint32_t kExtraSceneDepth = 5;   // SXC: our model shader's depth-faded batches: set 2 the scene's depth (Vulkan/SceneDepth), set 3 the lights'
    bool LayoutFor(uint32_t samplerMask, uint32_t extra, uint32_t& index);
    void DestroyLayouts();

    // Build.cpp
    const Entry* Lookup(const Key& k);
    void DropPipelines();

    // Samplers.cpp
    VkSampler Sampler(uint32_t key);
    void DestroySamplers();

    // Descriptors.cpp
    bool CreateDescriptorObjects();
    void DestroyDescriptorObjects();
    VkDescriptorSet DescriptorFor(uint32_t slot, uint64_t serial, const LayoutEntry& layout, const Texture* stages);
    const texture::Image* White(bool cube);

    // Regs.cpp
    bool RegsSlice(uint32_t slot, uint64_t serial, const Draw& draw, VkDescriptorSet& set, uint32_t& offset);
    void DestroyRegs(SlotSets& slot);
}
