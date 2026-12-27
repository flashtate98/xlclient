#ifndef ENGINE_SOURCE_MODEL2_M2SHARED_H
#define ENGINE_SOURCE_MODEL2_M2SHARED_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Tempest/CAaBox.h"
#include "Engine/Source/Storm/H/stpl.h"

class CAsyncObject;
struct CGxBuf;
struct CGxPool;
class CM2Cache;
class CM2Model;
class CM2SequencePlayBack;
class CM2Shared;
class CShaderEffect;
class CTexture;
class SFileImpl;
namespace M2Physics { struct Data; }

class TextureComboList {
    public:
    /* 0000 */ uint32_t m_count;
    /* 0004 */ uint16_t* m_data;
};

class CM2SequenceLoad : public TSLinkedNode<CM2SequenceLoad> {
    public:
    /* 0008 */ CAsyncObject* m_asyncObject;
    /* 000C */ CM2Shared* m_shared;
    /* 0010 */ uint16_t m_sequenceIndex;
    /* 0012 */ uint16_t m_sequenceBufferIndex;
    /* 0014 */ TSList<CM2SequencePlayBack> m_playbacks;

    CM2SequenceLoad();
    ~CM2SequenceLoad();
};

class CM2Shared {
    public:
    /* 0000 */ uint32_t m_refCount;
    /* 0004 */ CM2Cache* m_cache;
    /* 0008 */ uint32_t m_flags;
    /* 000C */ CAsyncObject* m_asyncObject;
    /* 0010 */ CM2Model* m_callbackList;
    /* 0014 */ CM2Model** m_callbackListTail;
    /* 0018 */ TSList<CM2SequenceLoad> m_sequenceLoads;
    /* 0024 */ uint32_t m_lowPrioritySequenceCapacity;
    /* 0028 */ uint8_t** m_lowPrioritySequenceBuffers;
    /* 002C */ uint32_t m_lowPrioritySequenceCount;
    /* 0030 */ CM2Shared** m_freePrev;
    /* 0034 */ CM2Shared* m_freeNext;
    /* 0038 */ uint32_t m_freeTime;
    /* 003C */ char m_fileName [260];
    /* 0140 */ char* m_fileNameWithoutPath;
    /* 0144 */ CM2Shared** m_previous;
    /* 0148 */ CM2Shared* m_next;
    /* 014C */ uint32_t m_fileNameHash;
    /* 0150 */ M2Data* m_data;
    /* 0154 */ CAaBox m_boundingBox;
    /* 016C */ uint32_t m_fileSize;
    /* 0170 */ M2SkinProfile* m_skinData;
    /* 0174 */ CTexture** m_textures;
    /* 0178 */ CGxPool* m_indexPool;
    /* 017C */ CGxBuf* m_indexBuf;
    /* 0180 */ CGxPool* m_vertexPool;
    /* 0184 */ CGxBuf* m_vertexBuf;
    /* 0188 */ CShaderEffect** m_effects;
    /* 018C */ M2SkinSection* m_skinSections;
    /* 0190 */ uint32_t m_instances;
    /* 0194 */ uint32_t m_maxInstances;
    /* 0198 */ uint16_t m_billboardBoneCount;
    /* 019C */ uint32_t m_lastUsedTime;
    /* 01A0 */ TSLink<CM2Shared> m_updateLink;

    // Not in the original: SXC. A retail model's emitters' own data (Retail::ParticleExtra: EXP2, the flags, three
    // textures, their UV scale and scroll, sideways gravity), one per particle emitter, read once in Initialize
    // (Retail::LocalSource::ParticleExtras) and handed to the emitters in CM2Model::InitializeLoaded. `cutoff` holds
    // the alphaCutoff curve as an M2PartTrack<fixed16> with its keys right behind it (M2Array offsets are
    // self-relative), empty where the emitter has none.
    struct SxcParticleExtra {
        float colorMult = 1.0f;
        float alphaMult = 1.0f;
        std::vector<uint8_t> cutoff;
        uint32_t flags = 0;
        uint16_t textures[3] = { 0, 0, 0 };
        float texScale[2] = { 1.0f, 1.0f };
        float scrollMid[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
        float scrollRange[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
        bool gravityVector = false;
        float gravityDir[3] = { 0.0f, 0.0f, -1.0f };
        bool exp2 = false;        // FlashWOW (native M2 reading): EXP2's zSource is the emitter's (its track a placeholder)
        float zSource = 0.0f;
    };
    std::vector<SxcParticleExtra> m_sxcParticles;
    // Not in the original: SXC. A retail model's edge fade per material (EDGF: x, y, z; Retail::EdgeFade), read once in
    // Initialize; a material without an entry takes Cataclysm's re-fitted (0.72, 0.385, 1.22). Our model shader reads it
    // for its EdgeFade vertex shaders (SXC::Model; kb: model-uber-shader).
    struct SxcEdgeFade {
        float x = 0.72f, y = 0.385f, z = 1.22f;
    };
    std::vector<SxcEdgeFade> m_sxcEdgeFades;
    SxcEdgeFade SxcEdgeFadeOf(uint32_t material) const { return material < m_sxcEdgeFades.size() ? m_sxcEdgeFades[material] : SxcEdgeFade(); }
    // Not in the original: SXC. A retail model's depth-based opacity per material (DBOC: scale, power; Retail::DepthOpacity),
    // read once in Initialize; `on` where the model names the material. Our model shader fades those batches by the scene's
    // depth behind them (SXC::ModelShader; kb: model-uber-shader).
    struct SxcDepthOpacity {
        bool on = false;
        float scale = 0.0f, power = 1.0f;
    };
    std::vector<SxcDepthOpacity> m_sxcDepthOpacities;
    SxcDepthOpacity SxcDepthOpacityOf(uint32_t material) const { return material < m_sxcDepthOpacities.size() ? m_sxcDepthOpacities[material] : SxcDepthOpacity(); }
    // Not in the original: SXC. The model's physics (M2Physics::Data: bodies on bones, shapes, joints; kb: item-physics), read
    // once in Initialize from a retail model's PFDC or PFID, else from a .phys beside the model; null without. Shared by the
    // instances, which keep their own simulation state.
    std::shared_ptr<const M2Physics::Data> m_sxcPhysics;
    void SxcLoadPhysics();
    int32_t SxcUpgradeLegacyRecords();  // FlashWOW (native M2 reading): a v264 model's emitters and cameras to retail's records
    // FlashWOW (native M2 reading, phase 2): a retail model the engine read itself (MD21, Retail::ReadNativeModel, with
    // [Models] NativeM2): its files by FileDataID, its chunks' data, its MD20 payload as it was before relocation (for
    // preparing its skins and checking its animations), and the transitional fixes it needed. Null for any other model.
    struct SxcNativeModel;
    std::shared_ptr<SxcNativeModel> m_sxcNative;
    int32_t SxcReadNative();                    // in FinishLoading, before anything else reads m_data
    // FlashWOW (native M2 reading): the native read's work (SxcPrepareNative: the model's chunks, its skeletons combined, the
    // inherited events, the payload), done on the reader thread right after the file is read (SxcNativeThreadWork, from
    // Load: CAsyncObject::m_sxcThreadWork) and handed over when it has loaded (LoadSucceededCallback); SxcReadNative adopts
    // it, or does it there when it wasn't done.
    struct SxcNativeWork;
    std::shared_ptr<SxcNativeWork> m_sxcPrepared;
    static void SxcPrepareNative(const char* fileName, const uint8_t* raw, uint32_t size, SxcNativeWork& work);
    static void SxcNativeThreadWork(CAsyncObject* object);
    bool SxcReadNatively() const { return m_sxcNative != nullptr; }
    // FlashWOW (native M2 reading): the bounds the engine sizes, culls and places by. The header's cover every animation,
    // and a retail model's newest ones reach far (the bodies' 1056-1062 sweep 9 yd out: a radius of 15.5 against 1-2 for
    // the rest), yet 3.3.5 plays only those AnimationData.dbc knows (ids below 506). A natively read model's are those of
    // the animations it can play, where it has any (SxcComputeBounds, at load); any other model's are the header's (the
    // converter rewrote a converted one's the same way).
    const M2Bounds& SxcBounds() const { return m_sxcBoundsSet ? m_sxcBounds : m_data->m_bounds; }
    void SxcComputeBounds();
    // FlashWOW (native M2 reading): a retail skin's sections leave 3.3.5's influence count unused (zero); the engine
    // needs it to pick each section's vertex shader and bone palette. Worked out from the section's vertices' weights
    // (the highest weighted of the four), for a natively read model's sections that have none.
    void SxcSkinInfluences();
    // FlashWOW (native M2 reading): a natively read model's packed shader ids (0x8000 + an index into retail's table) get
    // the engine's retail tag (Retail::kRetailPackedTag) when its skin loads, so the stock code, which numbers its own
    // packed effects from 0x8000, can't misread them (the converter's PrepareSkin did it in the file).
    void SxcTagRetailShaders();
    // FlashWOW (native M2 reading): a retail batch may carry more textures than the engine samples (a packed shader's
    // character layers up to six, 0x801C on the bodies; a non-packed batch four). Cut when the skin loads to what draws
    // it: a packed batch past four to its shader's stages (retail's, or the stand-in's where those aren't available),
    // a non-packed batch to three (the third our model shader's mask). The file keeps retail's counts.
    void SxcClampTextureCounts();
    // FlashWOW (native M2 reading): retail split 3.3.5's sequence frequency and blend time into 16-bit halves (frequency
    // and padding; blend in and blend out). The engine has one blend: the incoming. A natively read model's are read so;
    // any other's whole (the converter cut a converted one's).
    uint32_t SxcSequenceFrequency(const M2Sequence& sequence) const { return m_sxcNative ? (sequence.m_frequency & 0xFFFF) : sequence.m_frequency; }
    uint32_t SxcSequenceBlendTime(const M2Sequence& sequence) const { return m_sxcNative ? (sequence.m_blendTime & 0xFFFF) : sequence.m_blendTime; }
    M2Bounds m_sxcBounds;
    bool m_sxcBoundsSet = false;
    uint32_t SxcTransitionalFixes() const;      // the model's and its skins' (Retail::TransitionalFix); 0 when not native
    std::string SxcTextureName(uint32_t texture) const;   // native: TXID's retail/<id>.blp, or the embedded name
    // FlashWOW: whether a batch of the loaded skin lies flat on the ground: its section's bind-pose vertices within 0.1 yd
    // of one height and a twentieth of its width, at least a yard across, within half a yard of the model's feet, and its
    // UVs planar. A ground effect paints such a batch onto the ground under it (SXC::GroundEffects; CM2Scene's projected
    // batches). Worked out on first ask, per skin.
    bool SxcBatchFlat(uint32_t batch);
    std::vector<uint8_t> m_sxcFlatBatches;   // 0 unknown, 1 not flat, 2 flat; by batch
    const void* m_sxcFlatSkin = nullptr;     // the skin they were worked out for
    // Not in the original: SXC. A retail (MD21) model, served by Retail::LocalSource; set in Initialize, read where
    // asking the source each frame would cost (its batches' shaders and texture matrices follow retail).
    bool m_sxcRetail = false;
    // Not in the original: SXC. Whether a batch's alpha takes its first texture's weight (the stock's transparency). Not for a
    // retail batch with a weight per texture (flag 0x40: the crossfades', the _Wgt combiners'), whose weights go to the shader
    // (SetupRetailTextures), as Cataclysm skips it there: the Maelstrom's crossfading water faded to a tenth with its first
    // texture's turn (Seyri 2026-11-30). 3.3.5 models keep the stock's.
    bool SxcAlphaTakesWeight(const M2Batch* batch) const {
        if (!batch->m_textureCount || (m_sxcRetail && (batch->m_flags & 0x40))) {
            return false;
        }

        // FlashWOW (native M2 reading): retail's opacity lookup 0xFFFF stands for a constant one, as does a model with no
        // lookups at all: nothing to multiply in (the converter added a real track of one for them).
        if (m_sxcNative) {
            const uint32_t combo = batch->m_textureWeightComboIndex;
            return combo < m_data->m_textureWeightCombos.m_count && m_data->m_textureWeightCombos[combo] < m_data->m_textureWeights.m_count;
        }

        return true;
    }

    static void LoadFailedCallback(void* param);
    static void LoadSucceededCallback(void* param);
    static void LowPrioritySequenceFailedCallback(void* param);
    static void LowPrioritySequenceLoadedCallback(void* param);
    static void SkinProfileLoadedCallback(void* param);

    CM2Shared(CM2Cache* cache);
    ~CM2Shared();
    uint32_t AddRef();
    uint32_t AllocInstances(uint32_t count);
    void AssignBatchTextureComboIndices();
    int32_t CallbackWhenLoaded(CM2Model* model);
    void CancelAllDeferredSequences();
    void ConvertTextureCombosToValues();
    void ConvertTextureValuesToCombos();
    void DestroyBuffers();
    int32_t FinishLoading();
    int32_t FinishLoadingLowPrioritySequence(uint32_t sequenceIndex, uint8_t* buffer, uint32_t size);
    int32_t FinishLoadingLowPrioritySequence(uint32_t sequenceIndex, CAsyncObject* object);
    int32_t FinishLoadingSkinProfile(uint32_t size);
    uint32_t GetSkinProfileIndex(uint32_t maxBones);
    CShaderEffect* GetEffect(M2Batch* batch);
    CShaderEffect* GetEffect(uint32_t textureCount, uint16_t shader, uint16_t textureCoordComboIndex);
    int32_t Initialize();
    int32_t InitializeSkinProfile();
    int32_t Load(SFileImpl* file, int32_t flags, CAaBox* boundingBox);
    CM2SequenceLoad* LoadLowPrioritySequence(uint16_t sequenceIndex);
    int32_t LoadSkinProfile(uint32_t profile);
    void Release();
    int32_t SetIndices();
    int32_t SetVertices(uint32_t texCoordIndex);
    void SubstituteSimpleShaders();
    void SubstituteSpecializedShaders();
};

template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Array<T>& array);

template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Array<T> >& array);

template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Track<T>& track);

int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2TrackBase& track);
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Particle& particle);
int32_t M2Init(uint8_t* base, uint32_t size, M2Data& data);
void M2HeapSort(int32_t (*compare)(uint32_t, uint32_t, const void*), uint32_t* array, uint32_t count, const void* param);

#if defined(WOWDECOMP_RETAIL_MODELS)
// Not in the original: the shaders a retail packed batch (Retail::IsRetailPacked) draws with -- retail's
// own where the client has them, else the stand-in -- and, when `name` is given, its effect's name.
// `cataFiles`, when given, says whether they include Cataclysm's files (Tools/VulkanShaders --cata).
void M2RetailBatchShaders(const M2Batch* batch, const char** vertex, const char** pixel, char* name, size_t size, bool* cataFiles = nullptr);
// Not in the original: the shaders any batch of a retail model draws with: a packed one's as above, a non-packed
// one's by retail's decode (Retail::RetailUnpackedShaders, CM2Shared::GetEffect). `cataFiles` as above.
void M2RetailShaders(const M2Batch* batch, const char** vertex, const char** pixel, bool* cataFiles = nullptr);
// Not in the original: SXC. Retail's own shader names for a retail model's batch (never a stand-in or a deployment fallback:
// our model shader draws them itself; SXC::ModelShader, whose Decode says which it covers). False where retail's aren't known
// (too few textures, unknown rows).
bool M2RetailOwnShaders(const M2Batch* batch, const char** vertex, const char** pixel);
#endif

#endif
