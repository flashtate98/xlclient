// The shader modules: the backend's own (the SPIR-V of Shaders/*.vert and *.frag, embedded by
// Shaders/Compile.py) and the translated ones, fetched from the manifest's files.
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Pipelines/Internal.hpp"

#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/Spirv.inc"
#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/TerrainSpirv.inc"  // SXC: our terrain shader
#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/WaterSpirv.inc"    // SXC: our water
#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/WmoSpirv.inc"      // SXC: our WMO shader
#include "Engine/Source/Gx/CGxDeviceVulkan/Shaders/ModelSpirv.inc"    // SXC: our model shader
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Cover.hpp"         // SXC: which set of its pixel modules
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/DeviceCaps.hpp"
#include "Engine/Source/Gx/CGxDeviceVulkan/Vulkan/Ground.hpp"       // SXC: which WMO pixel module

namespace
{
    using namespace gxvk::vk::pipelines::detail;

    // SXC: FNV-1a over every own module's SPIR-V, in creation order (ProgramsHash; the pipeline cache's key).
    uint64_t s_programsHash = 14695981039346656037ull;

    bool CreateModule(const uint32_t* words, size_t bytes, VkShaderModule& out, const char* what)
    {
        const uint8_t* data = reinterpret_cast<const uint8_t*>(words);
        for (size_t i = 0; i < bytes; ++i)
        {
            s_programsHash = (s_programsHash ^ data[i]) * 1099511628211ull;
        }

        VkShaderModuleCreateInfo info = {};
        info.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        info.codeSize = bytes;
        info.pCode    = words;
        const VkResult r = s.dapi->CreateShaderModule(s.device, &info, nullptr, &out);
        if (r != VK_SUCCESS)
        {
            out = VK_NULL_HANDLE;
            Write(Error, "vulkan: pipelines: vkCreateShaderModule (%s) failed: %s", what, ResultName(r));
            return false;
        }
        return true;
    }

    /// A translated record's module, by its manifest path.
    VkShaderModule RecordModule(uint16_t index)
    {
        const manifest::Record* r = manifest::At(index);
        return r ? shaders::Get(r->spv) : VK_NULL_HANDLE;
    }

    // SXC: our terrain pixel modules, by layers - 1 and shadow group (Shaders/Compile.py's order).
    struct TerrainFragSource
    {
        const uint32_t* words;
        size_t          bytes;
    };
    // [0] the cover textures in 16 slots, [1] in one array indexed per pixel (Vulkan/Cover's bindless mode);
    // then [0] a plain layer 0, [1] a cube map (a reflective layer).
#define SXC_FRAG(name) { name, sizeof name }
    const TerrainFragSource kTerrainFrags[2][2][4][3] = {
        {
            {
                { SXC_FRAG(kTerrainFrag10), SXC_FRAG(kTerrainFrag11), SXC_FRAG(kTerrainFrag12) },
                { SXC_FRAG(kTerrainFrag20), SXC_FRAG(kTerrainFrag21), SXC_FRAG(kTerrainFrag22) },
                { SXC_FRAG(kTerrainFrag30), SXC_FRAG(kTerrainFrag31), SXC_FRAG(kTerrainFrag32) },
                { SXC_FRAG(kTerrainFrag40), SXC_FRAG(kTerrainFrag41), SXC_FRAG(kTerrainFrag42) },
            },
            {
                { SXC_FRAG(kTerrainFrag10C), SXC_FRAG(kTerrainFrag11C), SXC_FRAG(kTerrainFrag12C) },
                { SXC_FRAG(kTerrainFrag20C), SXC_FRAG(kTerrainFrag21C), SXC_FRAG(kTerrainFrag22C) },
                { SXC_FRAG(kTerrainFrag30C), SXC_FRAG(kTerrainFrag31C), SXC_FRAG(kTerrainFrag32C) },
                { SXC_FRAG(kTerrainFrag40C), SXC_FRAG(kTerrainFrag41C), SXC_FRAG(kTerrainFrag42C) },
            },
        },
        {
            {
                { SXC_FRAG(kTerrainFrag10B), SXC_FRAG(kTerrainFrag11B), SXC_FRAG(kTerrainFrag12B) },
                { SXC_FRAG(kTerrainFrag20B), SXC_FRAG(kTerrainFrag21B), SXC_FRAG(kTerrainFrag22B) },
                { SXC_FRAG(kTerrainFrag30B), SXC_FRAG(kTerrainFrag31B), SXC_FRAG(kTerrainFrag32B) },
                { SXC_FRAG(kTerrainFrag40B), SXC_FRAG(kTerrainFrag41B), SXC_FRAG(kTerrainFrag42B) },
            },
            {
                { SXC_FRAG(kTerrainFrag10CB), SXC_FRAG(kTerrainFrag11CB), SXC_FRAG(kTerrainFrag12CB) },
                { SXC_FRAG(kTerrainFrag20CB), SXC_FRAG(kTerrainFrag21CB), SXC_FRAG(kTerrainFrag22CB) },
                { SXC_FRAG(kTerrainFrag30CB), SXC_FRAG(kTerrainFrag31CB), SXC_FRAG(kTerrainFrag32CB) },
                { SXC_FRAG(kTerrainFrag40CB), SXC_FRAG(kTerrainFrag41CB), SXC_FRAG(kTerrainFrag42CB) },
            },
        },
    };
#undef SXC_FRAG

    // SXC: boolean / integer constants as 32-bit values, ids 0.. in order.
    const VkSpecializationInfo* Specialize(TerrainSpecialization& sp, const uint32_t* values, uint32_t count)
    {
        for (uint32_t i = 0; i < count; ++i)
        {
            sp.values[i]           = values[i];
            sp.entries[i].constantID = i;
            sp.entries[i].offset     = i * sizeof(uint32_t);
            sp.entries[i].size       = sizeof(uint32_t);
        }
        sp.info.mapEntryCount = count;
        sp.info.pMapEntries   = sp.entries;
        sp.info.dataSize      = count * sizeof(uint32_t);
        sp.info.pData         = sp.values;
        return &sp.info;
    }
}

namespace gxvk::vk::pipelines::detail
{
    uint64_t ProgramsHash() { return s_programsHash; }

    bool CreatePrograms()
    {
        s_programsHash = 14695981039346656037ull;
        return CreateModule(kFfVert, sizeof kFfVert, s.vert[static_cast<uint32_t>(VertexProgram::FixedFunction)], "Ff.vert")
            && CreateModule(kUiVert, sizeof kUiVert, s.vert[static_cast<uint32_t>(VertexProgram::Ui)], "Ui.vert")
            && CreateModule(kFfSemVert, sizeof kFfSemVert, s.vert[static_cast<uint32_t>(VertexProgram::FixedFunctionSemantic)], "FfSem.vert")
            && CreateModule(kFfFrag, sizeof kFfFrag, s.frag[static_cast<uint32_t>(FragmentProgram::FixedFunction)], "Ff.frag")
            && CreateModule(kUiFrag, sizeof kUiFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Ui)], "Ui.frag")
            && CreateModule(kDesaturateFrag, sizeof kDesaturateFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Desaturate)], "Desaturate.frag")
            && CreateModule(kFfTranslatedFrag, sizeof kFfTranslatedFrag, s.frag[static_cast<uint32_t>(FragmentProgram::FixedFunctionTranslated)], "FfTranslated.frag")
            && CreateTerrainModules();  // SXC:
    }

    // SXC: our terrain shader's modules.
    bool CreateTerrainModules()
    {
        if (!CreateModule(kTerrainVert, sizeof kTerrainVert, s.terrainVert, "Terrain.vert")) return false;
        // The projected textures on the raised covers (step 5e), in the generic slots.
        if (!CreateModule(kDecalVert, sizeof kDecalVert, s.vert[static_cast<uint32_t>(VertexProgram::Decal)], "Decal.vert")
            || !CreateModule(kDecalFrag, sizeof kDecalFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Decal)], "Decal.frag"))
            return false;
        // Our water (SXC/Water), in the generic slots.
        if (!CreateModule(kWaterVert, sizeof kWaterVert, s.vert[static_cast<uint32_t>(VertexProgram::Water)], "Water.vert")
            || !CreateModule(kWaterFrag, sizeof kWaterFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Water)], "Water.frag"))
            return false;
        // Our WMO shader (kb: our-shaders), in the generic slots: its pixel module with the terrain's table (16's
        // terrain blend; SPIR-V 1.5) where the device can take it (Vulkan/Ground; WMO set 2 follows the same test).
        const bool ground = gxvk::vk::ground::Possible();
        if (!CreateModule(kWmoVert, sizeof kWmoVert, s.vert[static_cast<uint32_t>(VertexProgram::Wmo)], "Wmo.vert")
            || !(ground ? CreateModule(kWmoFragGround, sizeof kWmoFragGround, s.frag[static_cast<uint32_t>(FragmentProgram::Wmo)], "Wmo.frag (ground)")
                        : CreateModule(kWmoFrag, sizeof kWmoFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Wmo)], "Wmo.frag")))
            return false;
        // Our model shader for retail models (kb: model-uber-shader), in the generic slots.
        if (!CreateModule(kModelVert, sizeof kModelVert, s.vert[static_cast<uint32_t>(VertexProgram::Model)], "Model.vert")
            || !CreateModule(kModelFrag, sizeof kModelFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Model)], "Model.frag")
            || !CreateModule(kModelFragDepth, sizeof kModelFragDepth, s.frag[static_cast<uint32_t>(FragmentProgram::ModelDepth)], "Model.frag (depth)"))
            return false;
        // Our particle shader for retail emitters (kb: modern-model-shaders, Particles).
        if (!CreateModule(kParticleVert, sizeof kParticleVert, s.vert[static_cast<uint32_t>(VertexProgram::Particle)], "Particle.vert")
            || !CreateModule(kParticleFrag, sizeof kParticleFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Particle)], "Particle.frag")
            || !CreateModule(kParticleFragDepth, sizeof kParticleFragDepth, s.frag[static_cast<uint32_t>(FragmentProgram::ParticleDepth)],
                             "Particle.frag (depth)"))
            return false;
        // Our projected-texture shader for retail models' projected batches.
        if (!CreateModule(kProjectedVert, sizeof kProjectedVert, s.vert[static_cast<uint32_t>(VertexProgram::Projected)], "Projected.vert")
            || !CreateModule(kProjectedFrag, sizeof kProjectedFrag, s.frag[static_cast<uint32_t>(FragmentProgram::Projected)], "Projected.frag"))
            return false;
        // The liquid windows (10, 14), replayed after the water's scene copy (Vulkan/WmoWindows).
        if (!CreateModule(kWmoVertWindow, sizeof kWmoVertWindow, s.vert[static_cast<uint32_t>(VertexProgram::WmoWindow)], "Wmo.vert (window)")
            || !CreateModule(kWmoWindowFrag, sizeof kWmoWindowFrag, s.frag[static_cast<uint32_t>(FragmentProgram::WmoWindow)], "WmoWindow.frag")
            || !CreateModule(kWmoGlassFrag, sizeof kWmoGlassFrag, s.frag[static_cast<uint32_t>(FragmentProgram::WmoGlass)], "WmoWindow.frag (glass)")
            || !CreateModule(kWmoGlassFarFrag, sizeof kWmoGlassFarFrag, s.frag[static_cast<uint32_t>(FragmentProgram::WmoGlassFar)], "WmoWindow.frag (far glass)"))
            return false;
        // The bindless set (SPIR-V 1.5) only where the device is 1.2 with non-uniform indexing.
        const bool bindless = (context::Caps().enabled & gxvk::vk::kCapSampledArrayNonUniform) != 0;
        for (uint32_t b = 0; b < (bindless ? 2u : 1u); ++b)
            for (uint32_t c = 0; c < 2; ++c)
                for (uint32_t l = 0; l < 4; ++l)
                    for (uint32_t g = 0; g < 3; ++g)
                        if (!CreateModule(kTerrainFrags[b][c][l][g].words, kTerrainFrags[b][c][l][g].bytes, s.terrainFrag[b][c][l][g], "Terrain.frag")) return false;
        // The raised chunks' stages (step 5c) only where the device tessellates.
        if (context::Caps().enabled & gxvk::vk::kCapTessellation)
        {
            const TerrainFragSource tesc[4] = {
                { kTerrainTesc1, sizeof kTerrainTesc1 }, { kTerrainTesc2, sizeof kTerrainTesc2 },
                { kTerrainTesc3, sizeof kTerrainTesc3 }, { kTerrainTesc4, sizeof kTerrainTesc4 },
            };
            const TerrainFragSource tese[4] = {
                { kTerrainTese1, sizeof kTerrainTese1 }, { kTerrainTese2, sizeof kTerrainTese2 },
                { kTerrainTese3, sizeof kTerrainTese3 }, { kTerrainTese4, sizeof kTerrainTese4 },
            };
            if (!CreateModule(kTerrainPatchVert, sizeof kTerrainPatchVert, s.terrainPatchVert, "TerrainPatch.vert")) return false;
            for (uint32_t l = 0; l < 4; ++l)
                if (!CreateModule(tesc[l].words, tesc[l].bytes, s.terrainTesc[l], "Terrain.tesc")
                    || !CreateModule(tese[l].words, tese[l].bytes, s.terrainTese[l], "Terrain.tese"))
                    return false;
        }
        return true;
    }

    // Vertex constants 0..5 (the record's options), 6 the underlay, 7 big alpha; the evaluation stage of
    // a raised chunk takes the same.
    // SXC: our WMO shader's constants, the same for both stages: 0 the retail shader id, 1 lit, 2 the shadow
    // mode, 3 a second vertex colour and UV set, 4 a third texture, 5 an alpha-key material, 6 the pass of an
    // alpha-blended material in a transition batch.
    const VkSpecializationInfo* WmoSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        const uint32_t o = k.wmoOptions;
        const uint32_t values[7] = {
            wmo::Shader(o), (o & wmo::kLit) ? 1u : 0u, wmo::ShadowMode(o), (o & wmo::kSecondSet) ? 1u : 0u, (o & wmo::kThirdTexture) ? 1u : 0u,
            (o & wmo::kAlphaKey) ? 1u : 0u, wmo::TransitionPass(o),
        };
        return Specialize(storage, values, 7);
    }

    // SXC: our model shader's constants (kb: model-uber-shader), the same for both stages: 0 retail's combiner, 1 the four
    // stages' coordinates (2 bits each, stage 0 lowest), 2 the edge fade, 3 the bones, 4 lit, 5 the stock local lights,
    // 6 the shadow mode, 7 the alpha test.
    const VkSpecializationInfo* ModelSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        const uint32_t o = k.modelOptions;
        const uint32_t values[8] = {
            model::Combiner(o), model::Sources(o), (o & model::kEdgeFade) ? 1u : 0u, model::Bones(o),
            (o & model::kLit) ? 1u : 0u, model::Lights(o), model::ShadowMode(o), (o & model::kAlphaTest) ? 1u : 0u,
        };
        return Specialize(storage, values, 8);
    }

    // SXC: our particle shader's constants, the same for both stages: 0 the program, 1 its bits, 2 lit.
    const VkSpecializationInfo* ParticleSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        const uint32_t o = k.modelOptions;
        const uint32_t values[3] = { o & particle::kProgramMask, (o >> particle::kBitsShift) & 3u, (o & particle::kLit) ? 1u : 0u };
        return Specialize(storage, values, 3);
    }

    // SXC: our projected-texture shader's constants, the same for both stages: 0 the batch's textures (1-3), 1 lit.
    const VkSpecializationInfo* ProjectedSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        const uint32_t o = k.modelOptions;
        const uint32_t values[2] = { o & projected::kTexturesMask, (o & projected::kLit) ? 1u : 0u };
        return Specialize(storage, values, 2);
    }

    const VkSpecializationInfo* VertexSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Wmo) || k.vertex == static_cast<uint32_t>(VertexProgram::WmoWindow)) return WmoSpecialization(k, storage);
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Model)) return ModelSpecialization(k, storage);
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Particle)) return ParticleSpecialization(k, storage);
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Projected)) return ProjectedSpecialization(k, storage);
        if (k.vertex != static_cast<uint32_t>(VertexProgram::Terrain)) return nullptr;
        const uint32_t o = k.terrainVertex;
        const uint32_t values[8] = {
            terrain::Layers(o), (o & terrain::kVertexShadow) ? 1u : 0u, (o & terrain::kVertexEnv) ? 1u : 0u,
            (o & terrain::kVertexColor) ? 1u : 0u, (o & terrain::kVertexSpecular) ? 1u : 0u, (o & terrain::kVertexPointLights) ? 1u : 0u,
            (o & terrain::kVertexSunk) ? 1u : 0u, (o & terrain::kVertexBigAlpha) ? 1u : 0u,
        };
        return Specialize(storage, values, 8);
    }

    bool TerrainTessellated(const Key& k)
    {
        return k.vertex == static_cast<uint32_t>(VertexProgram::Terrain) && (k.terrainVertex & terrain::kVertexTess) != 0;
    }

    VkShaderModule TessControlModule(const Key& k)
    {
        return TerrainTessellated(k) ? s.terrainTesc[terrain::Layers(k.terrainVertex) - 1] : VK_NULL_HANDLE;
    }

    VkShaderModule TessEvalModule(const Key& k)
    {
        return TerrainTessellated(k) ? s.terrainTese[terrain::Layers(k.terrainVertex) - 1] : VK_NULL_HANDLE;
    }

    const VkSpecializationInfo* FragmentSpecialization(const Key& k, TerrainSpecialization& storage)
    {
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Wmo)) return WmoSpecialization(k, storage);
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Model) || k.fragment == static_cast<uint32_t>(FragmentProgram::ModelDepth))
            return ModelSpecialization(k, storage);
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Particle) || k.fragment == static_cast<uint32_t>(FragmentProgram::ParticleDepth))
            return ParticleSpecialization(k, storage);
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Projected)) return ProjectedSpecialization(k, storage);
        if (k.fragment != static_cast<uint32_t>(FragmentProgram::Terrain)) return nullptr;
        // 3: the underlay of a raised chunk (its pixels don't write the covers' surface grid); 4: a second
        // view's copy (Vulkan/View.cpp: nor do its, they aren't the screen's).
        const uint32_t o = k.terrainFragment;
        const uint32_t values[5] = {
            (o & terrain::kFragmentBigAlpha) ? 1u : 0u, (o & terrain::kFragmentUnlit) ? 1u : 0u, (o & terrain::kFragmentNineTaps) ? 1u : 0u,
            (k.terrainVertex & terrain::kVertexSunk) ? 1u : 0u, (o & terrain::kFragmentSecondView) ? 1u : 0u,
        };
        return Specialize(storage, values, 5);
    }

    void DestroyPrograms()
    {
        for (VkShaderModule& m : s.vert)
        {
            if (m != VK_NULL_HANDLE) s.dapi->DestroyShaderModule(s.device, m, nullptr);
            m = VK_NULL_HANDLE;
        }
        for (VkShaderModule& m : s.frag)
        {
            if (m != VK_NULL_HANDLE) s.dapi->DestroyShaderModule(s.device, m, nullptr);
            m = VK_NULL_HANDLE;
        }
        // SXC: our terrain shader's modules.
        VkShaderModule* singles[] = { &s.terrainVert, &s.terrainPatchVert, &s.terrainTesc[0], &s.terrainTesc[1], &s.terrainTesc[2], &s.terrainTesc[3],
                                      &s.terrainTese[0], &s.terrainTese[1], &s.terrainTese[2], &s.terrainTese[3] };
        for (VkShaderModule* m : singles)
        {
            if (*m != VK_NULL_HANDLE) s.dapi->DestroyShaderModule(s.device, *m, nullptr);
            *m = VK_NULL_HANDLE;
        }
        for (auto& set : s.terrainFrag)
            for (auto& kind : set)
            for (auto& row : kind)
                for (VkShaderModule& m : row)
                {
                    if (m != VK_NULL_HANDLE) s.dapi->DestroyShaderModule(s.device, m, nullptr);
                    m = VK_NULL_HANDLE;
                }
    }

    /// The vertex module of a key: the backend's own for its program, the record's for Translated.
    VkShaderModule VertexModule(const Key& k)
    {
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Translated)) return RecordModule(k.vertexRecord);
        if (k.vertex == static_cast<uint32_t>(VertexProgram::Terrain)) return TerrainTessellated(k) ? s.terrainPatchVert : s.terrainVert;  // SXC:
        return k.vertex < kVertexPrograms ? s.vert[k.vertex] : VK_NULL_HANDLE;
    }

    VkShaderModule FragmentModule(const Key& k)
    {
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Translated)) return RecordModule(k.fragmentRecord);
        // SXC: our terrain pixel module of the options' layers and shadow group.
        if (k.fragment == static_cast<uint32_t>(FragmentProgram::Terrain))
        {
            const uint32_t group = terrain::ShadowGroup(k.terrainFragment);
            const uint32_t cube = (k.terrainFragment & terrain::kFragmentCube) ? 1u : 0u;
            return group < 3 ? s.terrainFrag[gxvk::vk::cover::Bindless() ? 1 : 0][cube][terrain::Layers(k.terrainFragment) - 1][group] : VK_NULL_HANDLE;
        }
        return k.fragment < kFragmentPrograms ? s.frag[k.fragment] : VK_NULL_HANDLE;
    }
}
