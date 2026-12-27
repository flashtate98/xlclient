#ifndef ENGINE_SOURCE_RETAIL_RETAILMODEL_H
#define ENGINE_SOURCE_RETAIL_RETAILMODEL_H

#include <cstdint>
#include <cstddef>
#include <array>
#include <string>
#include <vector>

namespace Retail {

struct AnimationFile {
    uint16_t id;
    uint16_t variation;
    uint32_t fileId;
};

struct AnimationSpan {
    size_t offset = 0, size = 0;
    bool present = false;
};

struct AnimationLayout {
    bool chunked = false;
    AnimationSpan model, bones, attachments;
};

// Chunk offsets are independent address spaces: AFM2 model tracks, AFSB skeleton bones,
// AFSA skeleton attachments. Legacy flat files use one span for all three.
bool InspectAnimation(const uint8_t* bytes, size_t size, AnimationLayout& layout, std::string& error);

// One retail emitter's own data, past what the legacy layout carries (LegacyParticles fills one per emitter; kb:
// modern-model-shaders, Particles):
//   - its EXP2 record (M2ExtendedParticle, 28 bytes), where the model has one (`exp2`): zSource (replaces the emitter's
//     own zSource track, where retail's exporter leaves 255), colorMult, alphaMult, and alphaCutoff, a fixed16 curve over
//     the particle's life (M2PartTrack: times and values, both fixed16);
//   - the emitter's own flags (the legacy copy keeps the low 23 bits), its three textures (flag 0x10000000 packs three
//     5-bit indices), the second and third textures' UV scale (multiTexScale, the bytes 3.3.5 read as particleType /
//     headOrTail: 5.5 fixed point) and UV speed (multiTexScrollMid / Range, fp 6.9 vectors: mid + range x a random -1..1
//     per particle);
//   - compressed gravity pointing sideways (`gravityVector`): its direction from the first key, the track then holding
//     the magnitude along it (the legacy float is vertical only).
struct ParticleExtra {
    bool exp2 = false;
    float zSource = 0.0f;
    float colorMult = 1.0f;
    float alphaMult = 1.0f;
    std::vector<int16_t> cutoffTimes;
    std::vector<int16_t> cutoffValues;

    uint32_t flags = 0;
    uint16_t textures[3] = { 0, 0, 0 };
    float texScale[2] = { 1.0f, 1.0f };
    float scrollMid[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    float scrollRange[2][2] = { { 0.0f, 0.0f }, { 0.0f, 0.0f } };
    bool gravityVector = false;
    float gravityDir[3] = { 0.0f, 0.0f, -1.0f };
};

// One material's edge fade (EDGF, 24 bytes an entry): the EdgeFade vertex shaders' visibility = pow(saturate((min(|N.V|, 1)
// - y) / (x - y)), z), retail's Diffuse_EdgeFade_* (kb: model-uber-shader). Without an entry: (0.72, 0.385, 1.22), Cataclysm's
// hard-coded fade re-fitted.
struct EdgeFade {
    float x = 0.72f, y = 0.385f, z = 1.22f;
    uint16_t material = 0;
};

// One material's depth-based opacity (DBOC, 16 bytes an entry) [believed, kb: model-uber-shader]: opacity x pow(saturate((the
// scene's depth - the pixel's) x scale), power), retail's c_depthBasedOpacity. The fourth field is 0 in every file seen.
struct DepthOpacity {
    float scale = 0.6667f, power = 1.5f;
    uint32_t material = 0;
};

struct ModelFiles {
    uint32_t version = 0;
    uint32_t skeleton = 0;
    std::vector<uint32_t> skins;
    std::vector<uint32_t> textures;
    std::vector<AnimationFile> animations;
    std::vector<ParticleExtra> particles;   // one per emitter once prepared (LegacyParticles); from Parse, EXP2's alone
    std::vector<EdgeFade> edgeFades;        // EDGF, by material; empty without the chunk
    std::vector<DepthOpacity> depthOpacities;   // DBOC, by material; empty without the chunk
    // SXC: the model's physics (kb: item-physics): PFDC's payload (a whole .phys), or the FileDataID of the .phys a PFID
    // chunk names. Parsed by M2Physics when the model initializes.
    std::vector<uint8_t> physics;
    uint32_t physicsFile = 0;
};

struct HelmetAnchor {
    std::array<float, 3> head{};
    std::array<float, 3> socket{};
    std::array<float, 3> jaw{};     // key bone 7, for the head's size
    bool hasJaw = false;
};

// Read head key-bone 6 and attachment 11 from an unrelocated, flat model. Used to retain
// installed helmet origins when a player body uses a different skeleton/socket convention.
bool ReadHelmetAnchor(const std::vector<uint8_t>& model, HelmetAnchor& anchor, std::string& error);
std::array<float, 3> HelmetTranslation(const HelmetAnchor& donor, const HelmetAnchor& target);

// All offsets remain file-relative. Preparation happens before the existing M2 relocation
// pass; cached CDN bytes are never changed. Unsupported features fail with a reason.
bool InspectModel(const std::vector<uint8_t>& bytes, ModelFiles& files, std::string& error);
// FlashWOW: the same from a chunked (MD21) file in place, without copying its body: only the chunks InspectModel reads are
// looked at, and MD21's MD20 header (kInspectedBodyBytes). False for an unchunked (MD20) file, which the one above reads.
constexpr uint32_t kInspectedBodyBytes = 0x130;
bool InspectedChunk(uint32_t tag);
bool InspectModel(const uint8_t* bytes, size_t size, ModelFiles& files, std::string& error);
// Flatten one already-resolved parent into a child SKEL. Resident offsets are
// rebuilt; external tracks keep their owning AFID. Inputs are never modified.
bool MergeSkeleton(const std::vector<uint8_t>& child, const std::vector<uint8_t>& parent,
    std::vector<uint8_t>& merged, std::string& error);
bool PrepareModel(const std::vector<uint8_t>& bytes, std::vector<uint8_t>& prepared,
    ModelFiles& files, std::string& error, const std::vector<uint8_t>* skeleton = nullptr);

// FlashWOW (native M2 reading, phase 2). Retail values the engine doesn't read as retail stores them yet are rewritten
// in memory, once, while the model loads: the transitional fixes. Each one is retired in its own phase, as the engine
// learns to read that value itself; m2LoadTest lists the ones each model still needed. The converter (PrepareModel,
// PrepareSkin) runs the same fixes, so both paths draw alike.
enum TransitionalFix : uint32_t {
    kFixEmitters = 1u << 0,             // emitters: packed textures, compressed gravity, flags past 3.3.5's (LegacyParticles;
                                        // the converter only since the engine reads retail's emitters, 0421)
    kFixEmittersDropped = 1u << 1,      // emitters left out (a model with a .skel; or unreadable)
    kFixBlendModes = 1u << 2,           // material blend modes 8-14 to the closest legacy one (natively: only those; the
                                        // converter also clears render flags past 3.3.5's)
    kFixRibbonTextures = 1u << 3,       // ribbons: the first texture only, no texture transform
    kFixTransformLookup = 1u << 4,      // texture transform lookups past the model's transforms: none (the converter only
                                        // since the engine reads those as none itself)
    kFixEventOrder = 1u << 5,           // event times out of order: sorted
    kFixBlendTime = 1u << 6,            // sequences' blend time split in two (in / out): the incoming one (the converter
                                        // only since the engine reads the halves, CM2Shared::SxcSequenceBlendTime)
    kFixSwimFly = 1u << 7,              // flight under 229 / 364 swapped onto 41 / 42 (the converter only since the client
                                        // asks a retail body in flight for 229 / 364, kAnimReplacements)
    kFixBounds = 1u << 8,               // bounds: of the animations 3.3.5 plays (ids below 506; the converter only since
                                        // the engine works them out itself, CM2Shared::SxcComputeBounds)
    kFixOpacity = 1u << 9,              // opacity lookup 0xFFFF (constant one): a real track added (the converter only since
                                        // the engine reads 0xFFFF as one, CM2Shared::SxcAlphaTakesWeight)
    kFixSkinInfluences = 1u << 16,      // skin: sections' influence counts, from the vertices
    kFixSkinPackedShaders = 1u << 17,   // skin: packed shader ids tagged (kRetailPackedTag; the converter only since the
                                        // engine tags a native skin's, CM2Shared::SxcTagRetailShaders)
    kFixSkinTextureCounts = 1u << 18,   // (the converter only since the engine cuts a native skin's,
                                        // CM2Shared::SxcClampTextureCounts)   // skin: batches' texture counts cut to what the shader samples
};
std::string TransitionalFixNames(uint32_t fixes);   // "emitters, bounds", empty for none
const uint32_t* TransitionalFixList(size_t& count);  // every fix, in order
// The model-level fixes, on an MD20 payload (offsets payload-relative). Also validates it as PrepareModel does. `native`
// (ReadNativeModel): the engine reads retail's emitters as they are (M2Data.h, M2PARTICLE_*), so they're left untouched
// and only their extras gathered; the converter (PrepareModel) still rewrites them into 3.3.5's (LegacyParticles).
bool ApplyTransitionalFixes(std::vector<uint8_t>& body, ModelFiles& files, uint32_t& applied, std::string& error, bool native = false);
// The engine's own read of a retail model file (MD21, as LocalSource serves it with [Models] NativeM2): the chunks
// (SFID, TXID, AFID, EXP2, EDGF, DBOC, PFDC / PFID) into `files`, the MD20 payload into `body` with the transitional
// fixes applied. Texture names are left to the engine (TXID). FlashWOW (native M2 reading, characters): a model with a
// .skel needs `skeleton`, its .skel file (combined with its parents by the engine, MergeSkeleton): the skeleton's chunks are placed after the payload and their arrays pointed at, their offsets relocated, as the
// engine relocates the payload's own (SpliceSkeleton): nothing in them changes.
bool ReadNativeModel(const uint8_t* bytes, size_t size, std::vector<uint8_t>& body, ModelFiles& files, uint32_t& applied,
    std::string& error, const std::vector<uint8_t>* skeleton = nullptr);
// A skeleton that inherits sequences from a parent (Void Elf from Blood Elf) gets them appended after
// its own, but the model's event tracks (sheathe, footsteps, spell casts) list only the child's own
// sequences. Extend each event track to every sequence, taking the parent model's times for the
// inherited ones (matched by event identifier and sequence id/variation). `filled` counts the timelines
// added. Call on PrepareModel's output.
bool InheritEvents(std::vector<uint8_t>& prepared, const std::vector<uint8_t>& parentModel,
    const std::vector<uint8_t>& parentSkeleton, uint32_t& filled, std::string& error);
// `native`: retail's packed ids untagged (a natively read model's skin, before the engine tags them).
bool ValidateSkin(const std::vector<uint8_t>& bytes, const std::vector<uint8_t>& model,
    std::string& error, bool native = false);
// Retail's packed shader ids (0x8000 + an index into retail's shader table) keep their index in the
// loaded skin, tagged so the stock code can't misread them: 3.3.5 numbers its own three packed effects
// from 1 and uses 0x8000 itself as "disabled layer" (CM2Shared::InitializeSkinProfile, the draw paths).
// PrepareSkin writes kRetailPackedTag | index into the batch (only in memory, never into a file), the engine does it
// for a natively read model's skin when it loads (CM2Shared::SxcTagRetailShaders), and
// CM2Shared::InitializeSkinProfile does for the packed ids a 3.3.5-format model stores (retroports);
// CM2Shared::GetEffect draws it by RetailPackedShader(index), and the Batches panel shows it as retail's id.
constexpr uint16_t kRetailPackedTag = 0xA000;   // 0x8000 kept (a packed id), 0x2000 marks retail numbering
constexpr uint16_t kRetailPackedMask = 0xF000;
constexpr uint16_t kRetailIndexMask = 0x0FFF;

inline bool IsRetailPacked(uint16_t shader) { return (shader & kRetailPackedMask) == kRetailPackedTag; }
inline uint16_t RetailPackedId(uint16_t shader) { return uint16_t(0x8000 | (shader & kRetailIndexMask)); }

// One entry of retail's packed shader table: retail's own shaders, and the stand-in that draws it when
// they can't be used.
struct RetailShader {
    const char* vertex;         // retail's shaders: Cataclysm's table (4.3.4), drawn with Cataclysm's own
    const char* pixel;          // shader files where 3.3.5 lacks them (Tools/VulkanShaders --cata); nullptr
                                // past what we know
    uint8_t textures;           // the stages retail's shaders sample
    const char* standInVertex;  // the stock shaders that draw it when retail's are missing, or the batch
    const char* standInPixel;   // has fewer textures than they sample
    const char* missing;        // what the stand-in lacks (nullptr: nothing)
    uint8_t standInTextures;    // the stages the stand-in samples; a batch with fewer gets the
                                // first-texture stand-in instead
    const char* unavailable = nullptr;  // why retail's shaders are never used here (they need what 3.3.5
                                        // doesn't have), else nullptr
    bool nameUnknown = false;   // past Cataclysm's table: vertex / pixel draw what it does; its name is unknown
};

// The entry for packed index `index` (retail id 0x8000 + index). Never null: an index we know nothing
// about gets the first-texture stand-in, named as unknown.
const RetailShader& RetailPackedShader(uint16_t index);
// Whether `index` has an entry of its own (else RetailPackedShader returns the unknown stand-in).
bool IsKnownRetailPacked(uint16_t index);
// The first-texture stand-in: Diffuse_T1 + Combiners_Mod, which keeps the texture's alpha (Combiners_Opaque
// drew an additive headlight beam as a solid panel; Esteria's wowdecomp found it).
const RetailShader& RetailFirstTextureStandIn();
// The texture transforms a retail model vertex shader reads, as Cataclysm sets them
// (CM2SceneRender::SetupTextureTransforms there): up to two {transform combo slot, matrix stage} pairs,
// in order, -1 where unused. Env stages read no transform.
struct RetailTransforms { int8_t slot[2]; int8_t stage[2]; };
RetailTransforms RetailVertexTransforms(const char* vertexShader);
// Whether a model shader is one of Cataclysm's files (Tools/VulkanShaders --cata; 3.3.5 lacks it). Their
// permutations have no stock sun shadow (CM2Scene::ComputeElementShaders gives such a batch none).
bool IsCataclysmModelShader(const char* name);
// Non-packed retail ids (stage ops in the low byte, 0x80 / 0x8 env maps, 0x4000 = second UV set) stay as they
// are in the file; a retail model's are decoded as retail does (CM2Shared::GetEffect), 3.3.5 models' by the
// stock decoder. The vertex and pixel shader retail draws such a batch with.
void RetailUnpackedShaders(uint32_t textureCount, uint16_t shader, const char** vertex, const char** pixel);
// `applied`, where given, gets the transitional fixes the skin needed (kFixSkin*). `native` (CM2Shared, a natively read
// model): the sections' influence counts and packed shader ids stay as they are (retail leaves the counts zero; the
// engine works them out and tags the ids, CM2Shared::SxcSkinInfluences / SxcTagRetailShaders).
bool PrepareSkin(std::vector<uint8_t>& bytes, const std::vector<uint8_t>& model,
    std::string& error, bool degradeShaders = false, uint32_t* applied = nullptr, bool native = false);
// Unwrap model-only AFM2 files. Preserve split skeleton chunks for category-specific relocation.
bool StripAnimationChunk(std::vector<uint8_t>& bytes, std::string& error);
bool ValidateAnimation(const std::vector<uint8_t>& bytes, const std::vector<uint8_t>& model,
    uint16_t id, uint16_t variation, std::string& error);
std::string FileName(uint32_t fileId, const char* extension);

}
#endif
