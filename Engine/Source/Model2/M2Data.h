#ifndef ENGINE_SOURCE_MODEL2_M2DATA_H
#define ENGINE_SOURCE_MODEL2_M2DATA_H

#include <cmath>
#include <cstddef>
#include <cstdint>
#include "Engine/Source/Model2/Types.h"
#include "Engine/Source/Tempest/C2Vector.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/C4Quaternion.h"
#include "Engine/Source/Tempest/CAaBox.h"
#include "Engine/Source/Tempest/CRange.h"

template <class T>
class M2Array {
    public:
    /* 0000 */ uint32_t m_count;
    /* 0004 */ uint32_t m_offset;

    T& operator[](uint32_t index) const;
    T* Data() const;
    void Relocate(const void* base);
    void Set(const T* data);
};

class fixed16 {
    public:
    /* 0000 */ int16_t m_value;

    fixed16() = default;
    fixed16(float value);
};

class ubyte4 {
    public:
    /* 0000 */ uint8_t b [4];

    uint8_t operator[](uint32_t index) const;
    operator uint32_t() const;
};

template <class T>
class M2SplineKey {
    public:
    /* 0000 */ T m_value;
    T m_inTan;
    T m_outTan;
};

class M2CompQuat {
    public:
    /* 0000 */ uint16_t m_values [4];
};

class M2TrackBase {
    public:
    /* 0000 */ M2TRACKTYPE m_trackType;
    /* 0002 */ uint16_t m_loopIndex;
    /* 0004 */ M2Array<M2Array<uint32_t> > m_sequenceTimes;
};

template <class T>
class M2Track : public M2TrackBase {
    public:
    /* 000C */ M2Array<M2Array<T> > m_sequenceKeys;
};

template <class T>
class M2PartTrack {
    public:
    /* 0000 */ M2Array<fixed16> m_times;
    /* 0008 */ M2Array<T> m_values;
};

class M2Bounds {
    public:
    /* 0000 */ CAaBox m_extent;
    /* 0018 */ float m_radius;
};

class M2Loop {
    public:
    /* 0000 */ uint32_t m_length;
};

class M2Sequence {
    public:
    /* 0000 */ uint16_t m_id;
    /* 0002 */ uint16_t m_variationIndex;
    /* 0004 */ uint32_t m_duration;
    /* 0008 */ float m_moveSpeed;
    /* 000C */ uint32_t m_flags;
    /* 0010 */ uint32_t m_frequency;
    /* 0014 */ CiRange m_replay;
    /* 001C */ uint32_t m_blendTime;
    /* 0020 */ M2Bounds m_bounds;
    /* 003C */ uint16_t m_variationNext;
    /* 003E */ uint16_t m_aliasNext;
};

class M2CompBone {
    public:
    /* 0000 */ uint32_t m_boneId;
    /* 0004 */ uint32_t m_flags;
    /* 0008 */ uint16_t m_parentIndex;
    /* 000A */ uint16_t m_uDistToParent;
    /* 000C */ uint32_t m_boneNameCRC;
    /* 0010 */ M2Track<C3Vector> m_translationTrack;
    /* 0024 */ M2Track<M2CompQuat> m_rotationTrack;
    /* 0038 */ M2Track<C3Vector> m_scaleTrack;
    /* 004C */ C3Vector m_pivot;
};

class M2VertexPNT2 {
    public:
    /* 0000 */ C3Vector m_position;
    /* 000C */ C3Vector m_normal;
    /* 0018 */ C2Vector m_texcoord [2];
};

class M2Vertex {
    public:
    /* 0000 */ C3Vector m_position;
    /* 000C */ ubyte4 m_weights;
    /* 0010 */ ubyte4 m_indices;
    /* 0014 */ C3Vector m_normal;
    /* 0020 */ C2Vector m_texcoord [2];
};

class M2Color {
    public:
    /* 0000 */ M2Track<C3Vector> m_color;
    /* 0014 */ M2Track<fixed16> m_alpha;
};

class M2Texture {
    public:
    /* 0000 */ uint32_t m_type;
    /* 0004 */ uint32_t m_flags;
    /* 0008 */ M2Array<char> m_filename;
};

class M2TextureWeight {
    public:
    /* 0000 */ M2Track<fixed16> m_weight;
};

class M2TextureTransform {
    public:
    /* 0000 */ M2Track<C3Vector> m_translation;
    /* 0014 */ M2Track<C4Quaternion> m_rotation;
    /* 0028 */ M2Track<C3Vector> m_scaling;
};

class M2Material {
    public:
    /* 0000 */ uint16_t m_flags;
    /* 0002 */ M2BLEND m_blendMode;
};

class M2Attachment {
    public:
    /* 0000 */ uint32_t m_id;
    /* 0004 */ uint16_t m_bone;
    /* 0006 */ uint16_t unused_0006;
    /* 0008 */ C3Vector m_position;
    /* 0014 */ M2Track<uint8_t> m_animateAttached;
};

class M2Event {
    public:
    /* 0000 */ uint32_t m_eventId;
    /* 0004 */ uint32_t m_data;
    /* 0008 */ uint16_t m_bone;
    /* 000A */ uint16_t unused_000A;
    /* 000C */ C3Vector m_position;
    /* 0018 */ M2TrackBase m_enabled;
};

class M2Light {
    public:
    /* 0000 */ uint16_t m_type;
    /* 0002 */ uint16_t m_bone;
    /* 0004 */ C3Vector m_position;
    /* 0010 */ M2Track<C3Vector> m_ambientColor;
    /* 0024 */ M2Track<float> m_ambientIntensity;
    /* 0038 */ M2Track<C3Vector> m_diffuseColor;
    /* 004C */ M2Track<float> m_diffuseIntensity;
    /* 0060 */ M2Track<float> m_attenuationStart;
    /* 0074 */ M2Track<float> m_attenuationEnd;
    /* 0088 */ M2Track<uint8_t> m_visibility;
};

// FlashWOW (native M2 reading): retail's camera, the engine's own record since 2026-12-26. 3.3.5's (v264) had the field of
// view as a constant float at 0x04; retail animates it as a spline track after the roll, and every offset from 0x04 on
// moved down by four. A v264 model's cameras are upgraded to this layout at load (CM2Shared::SxcUpgradeLegacyRecords),
// its field of view becoming a one-key list per sequence.
class M2Camera {
    public:
    /* 0000 */ uint32_t m_type;
    /* 0004 */ float m_farClip;
    /* 0008 */ float m_nearClip;
    /* 000C */ M2Track<M2SplineKey<C3Vector> > m_positions;
    /* 0020 */ C3Vector m_positionBase;
    /* 002C */ M2Track<M2SplineKey<C3Vector> > m_targetPositions;
    /* 0040 */ C3Vector m_targetPositionBase;
    /* 004C */ M2Track<M2SplineKey<float> > m_roll;
    /* 0060 */ M2Track<M2SplineKey<float> > m_fieldOfView;   // radians, as 3.3.5's float was
};
static_assert(sizeof(M2Camera) == 0x74, "retail's camera record");

class M2Ribbon {
    public:
    /* 0000 */ uint32_t m_ribbonId;
    /* 0004 */ uint16_t m_boneIndex;
    /* 0006 */ uint16_t unused_0006;
    /* 0008 */ C3Vector m_position;
    /* 0014 */ M2Array<uint16_t> m_textureIndices;
    /* 001C */ M2Array<uint16_t> m_materialIndices;
    /* 0024 */ M2Track<C3Vector> m_colorTrack;
    /* 0038 */ M2Track<fixed16> m_alphaTrack;
    /* 004C */ M2Track<float> m_heightAboveTrack;
    /* 0060 */ M2Track<float> m_heightBelowTrack;
    /* 0074 */ float m_edgesPerSecond;
    /* 0078 */ float m_edgeLifetime;
    /* 007C */ float m_gravity;
    /* 0080 */ uint16_t m_textureRows;
    /* 0082 */ uint16_t m_textureCols;
    /* 0084 */ M2Track<uint16_t> m_textureSlotTrack;
    /* 0098 */ M2Track<uint8_t> m_visibilityTrack;
    /* 00AC */ int16_t m_priorityPlane;
    // Not in the original (FlashWOW, native M2 reading): retail's last two bytes, padding in 3.3.5 (0 there). The texture
    // transform lookup is the first of the ribbon's texture transform combos, one per texture (the Earthen totem's four
    // ribbons: 0, 3, 6, 9); CM2Model scrolls each layer by it. The colour index is not read.
    /* 00AE */ uint8_t m_sxcColorIndex;
    /* 00AF */ uint8_t m_sxcTextureTransformLookup;
};

class M2Particle {
    public:
    /* 0000 */ uint32_t m_particleId;
    /* 0004 */ uint32_t m_flags;
    /* 0008 */ C3Vector m_position;
    /* 0014 */ uint16_t m_boneIndex;
    /* 0016 */ uint16_t m_textureIndex;
    /* 0018 */ M2Array<char> m_geometryMdl;
    /* 0020 */ M2Array<char> m_recursionMdl;
    /* 0028 */ M2PARTICLEBLENDMODE m_blendMode;
    /* 0029 */ uint8_t m_emitterType;
    /* 002A */ uint16_t m_colorIndex;
    // FlashWOW (native M2 reading): retail's multi-texture UV scale of the second and third textures (5.5 fixed point:
    // low five bits / 32 + the rest). 3.3.5 stored particleType / headOrTail here, which its emitter never read.
    /* 002C */ uint8_t m_multiTexScale[2];
    /* 002E */ int16_t m_priorityPlane;
    /* 0030 */ uint16_t m_rows;
    /* 0032 */ uint16_t m_cols;
    /* 0034 */ M2Track<float> m_speedTrack;
    /* 0048 */ M2Track<float> m_variationTrack;
    /* 005C */ M2Track<float> m_latitudeTrack;
    /* 0070 */ M2Track<float> m_longitudeTrack;
    /* 0084 */ M2Track<float> m_gravityTrack;
    /* 0098 */ M2Track<float> m_lifeTrack;
    /* 00AC */ float m_lifeVariation;
    /* 00B0 */ M2Track<float> m_emissionRateTrack;
    /* 00C4 */ float m_emissionRateVariation;
    /* 00C8 */ M2Track<float> m_widthTrack;
    /* 00DC */ M2Track<float> m_lengthTrack;
    /* 00F0 */ M2Track<float> m_zsourceTrack;
    /* 0104 */ M2PartTrack<C3Vector> m_colorTrack;
    /* 0114 */ M2PartTrack<fixed16> m_alphaTrack;
    /* 0124 */ M2PartTrack<C2Vector> m_scaleTrack;
    /* 0134 */ C2Vector m_scaleVariation;
    /* 013C */ M2PartTrack<uint16_t> m_headCellTrack;
    /* 014C */ M2PartTrack<uint16_t> m_tailCellTrack;
    /* 015C */ float m_tailLength;
    /* 0160 */ float m_twinkleFPS;
    /* 0164 */ float m_twinkleOnOff;
    /* 0168 */ CRange m_twinkleScale;
    /* 0170 */ float m_ivelScale;
    /* 0174 */ float m_drag;
    /* 0178 */ float m_initialSpin;
    /* 017C */ float m_initialSpinVariation;
    /* 0180 */ float m_spin;
    /* 0184 */ float m_spinVariation;
    /* 0188 */ CAaBox m_tumble;
    /* 01A0 */ C3Vector m_windVector;
    /* 01AC */ float m_windTime;
    /* 01B0 */ float m_followSpeed1;
    /* 01B4 */ float m_followScale1;
    /* 01B8 */ float m_followSpeed2;
    /* 01BC */ float m_followScale2;
    /* 01C0 */ M2Array<C3Vector> m_spline;
    /* 01C8 */ M2Track<uint8_t> m_visibilityTrack;
    // FlashWOW (native M2 reading): retail's emitter is 3.3.5's with these 16 bytes after it, the engine's own record since
    // 2026-12-26: the second and third textures' UV speed per particle, mid + range x random -1..1, each an (x, y) pair of
    // fp 6.9 values (a sign bit, six integer bits, nine fraction bits). A v264 model's emitters are upgraded to this
    // stride at load with these zeroed (CM2Shared::SxcUpgradeLegacyRecords).
    /* 01DC */ uint16_t m_multiTexScrollMid[2][2];
    /* 01E4 */ uint16_t m_multiTexScrollRange[2][2];
};
static_assert(sizeof(M2Particle) == 0x1EC, "retail's particle emitter record");

// FlashWOW (native M2 reading): retail emitter fields the engine reads as they are in the file, instead of the converter
// rewriting them into 3.3.5's (Retail::LegacyParticles, which the converter path still uses: it clears these flags then).
constexpr uint32_t M2PARTICLE_COMPRESSED_GRAVITY = 0x00800000;   // gravity keys are M2CompGravity, not floats
constexpr uint32_t M2PARTICLE_MULTI_TEXTURE = 0x10000000;        // the texture field packs three 5-bit indices

// A compressed gravity key (wowdev's M2, Compressed Particle Gravity): the direction's x and y over 128, z from the unit
// length (its sign the magnitude's), the magnitude int16 x 0.04238648. The vector points where particles are pulled.
class M2CompGravity {
    public:
    /* 0000 */ int8_t m_x;
    /* 0001 */ int8_t m_y;
    /* 0002 */ int16_t m_z;

    C3Vector Vector() const {
        const float x = this->m_x / 128.0f, y = this->m_y / 128.0f;
        const float squared = 1.0f - x * x - y * y;
        float z = squared > 0.0f ? std::sqrt(squared) : 0.0f;
        float magnitude = this->m_z * 0.04238648f;

        if (magnitude < 0.0f) {
            z = -z;
            magnitude = -magnitude;
        }

        return C3Vector(x * magnitude, y * magnitude, z * magnitude);
    }
};
static_assert(sizeof(M2CompGravity) == 4, "retail's compressed gravity key");

// The emitter's texture of a layer (0-2): a multi-texture emitter's packed index, else the field (every layer the same).
inline uint16_t M2ParticleTexture(const M2Particle& particle, uint32_t layer) {
    return (particle.m_flags & M2PARTICLE_MULTI_TEXTURE) ? (particle.m_textureIndex >> (5 * layer)) & 0x1F : particle.m_textureIndex;
}

// The emitter's type as the engine makes it: plane (1), sphere (2) or spline (3); any other a sphere, as the converter
// made it (3.3.5 made no emitter at all, and its emitter's every use would crash).
inline uint8_t M2ParticleEmitterType(const M2Particle& particle) {
    return particle.m_emitterType >= 1 && particle.m_emitterType <= 3 ? particle.m_emitterType : 2;
}

class M2Batch {
    public:
    /* 0000 */ uint8_t m_flags;
    /* 0001 */ int8_t m_priorityPlane;
    /* 0002 */ uint16_t m_shader;
    /* 0004 */ uint16_t m_skinSectionIndex;
    /* 0006 */ uint16_t m_geosetIndex;
    /* 0008 */ uint16_t m_colorIndex;
    /* 000A */ uint16_t m_materialIndex;
    /* 000C */ uint16_t m_materialLayer;
    /* 000E */ uint16_t m_textureCount;
    /* 0010 */ uint16_t m_textureComboIndex;
    /* 0012 */ uint16_t m_textureCoordComboIndex;
    /* 0014 */ uint16_t m_textureWeightComboIndex;
    /* 0016 */ uint16_t m_textureTransformComboIndex;
};

class M2SkinSection {
    public:
    /* 0000 */ uint32_t m_skinSectionId;
    /* 0004 */ uint16_t m_vertexStart;
    /* 0006 */ uint16_t m_vertexCount;
    /* 0008 */ uint16_t m_indexStart;
    /* 000A */ uint16_t m_indexCount;
    /* 000C */ uint16_t m_boneCount;
    /* 000E */ uint16_t m_boneComboIndex;
    /* 0010 */ uint16_t m_boneInfluences;
    /* 0012 */ uint16_t m_centerBoneIndex;
    /* 0014 */ C3Vector m_centerPosition;
    /* 0020 */ C3Vector m_sortCenterPosition;
    /* 002C */ float m_sortRadius;
};

class M2Data {
    public:
    /* 0000 */ uint32_t m_magic;
    /* 0004 */ uint32_t m_version;
    /* 0008 */ M2Array<char> m_name;
    /* 0010 */ uint32_t m_flags;
    /* 0014 */ M2Array<M2Loop> m_loops;
    /* 001C */ M2Array<M2Sequence> m_sequences;
    /* 0024 */ M2Array<uint16_t> m_sequenceIdxHashById;
    /* 002C */ M2Array<M2CompBone> m_bones;
    /* 0034 */ M2Array<uint16_t> m_boneIndicesById;
    /* 003C */ M2Array<M2Vertex> m_vertices;
    /* 0044 */ uint32_t m_numSkinProfiles;
    /* 0048 */ M2Array<M2Color> m_colors;
    /* 0050 */ M2Array<M2Texture> m_textures;
    /* 0058 */ M2Array<M2TextureWeight> m_textureWeights;
    /* 0060 */ M2Array<M2TextureTransform> m_textureTransforms;
    /* 0068 */ M2Array<uint16_t> m_textureIndicesById;
    /* 0070 */ M2Array<M2Material> m_materials;
    /* 0078 */ M2Array<uint16_t> m_boneCombos;
    /* 0080 */ M2Array<uint16_t> m_textureCombos;
    /* 0088 */ M2Array<uint16_t> m_textureCoordCombos;
    /* 0090 */ M2Array<uint16_t> m_textureWeightCombos;
    /* 0098 */ M2Array<uint16_t> m_textureTransformCombos;
    /* 00A0 */ M2Bounds m_bounds;
    /* 00BC */ M2Bounds m_collisionBounds;
    /* 00D8 */ M2Array<uint16_t> m_collisionIndices;
    /* 00E0 */ M2Array<C3Vector> m_collisionPositions;
    /* 00E8 */ M2Array<C3Vector> m_collisionFaceNormals;
    /* 00F0 */ M2Array<M2Attachment> m_attachments;
    /* 00F8 */ M2Array<uint16_t> m_attachmentIndicesById;
    /* 0100 */ M2Array<M2Event> m_events;
    /* 0108 */ M2Array<M2Light> m_lights;
    /* 0110 */ M2Array<M2Camera> m_cameras;
    /* 0118 */ M2Array<uint16_t> m_cameraIndicesById;
    /* 0120 */ M2Array<M2Ribbon> m_ribbons;
    /* 0128 */ M2Array<M2Particle> m_particles;
    /* 0130 */ M2Array<uint16_t> m_textureCombinerCombos;
};

class M2SkinProfile {
    public:
    /* 0000 */ uint32_t m_magic;
    /* 0004 */ M2Array<uint16_t> m_vertices;
    /* 000C */ M2Array<uint16_t> m_indices;
    /* 0014 */ M2Array<ubyte4> m_bones;
    /* 001C */ M2Array<M2SkinSection> m_skinSections;
    /* 0024 */ M2Array<M2Batch> m_batches;
    /* 002C */ uint32_t m_boneCountMax;
};

// Not in the original: skins whose index list exceeds 65535 keep the high 16 bits of a section's
// index start in the upper word of m_skinSectionId (the "level" field). Retail models use this.
// `totalIndices` validates it; a start that does not fit falls back to the 16-bit value.
inline uint32_t M2WideIndexStart(const M2SkinSection* section, uint32_t totalIndices) {
#if !defined(WOWDECOMP_RETAIL_MODELS)
    (void)totalIndices;
    return section->m_indexStart;
#else
    uint32_t wide = (section->m_skinSectionId >> 16 << 16) | section->m_indexStart;

    if (wide <= totalIndices && section->m_indexCount <= totalIndices - wide) {
        return wide;
    }

    return section->m_indexStart;
#endif
}

// The start CM2Shared::SetIndices wrote into its processed copy of a section (same encoding).
inline uint32_t M2ProcessedIndexStart(const M2SkinSection* section) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    return (section->m_skinSectionId >> 16 << 16) | section->m_indexStart;
#else
    return section->m_indexStart;
#endif
}

// OFFSET: [0x0081CD50]
template <class T>
inline T& M2Array<T>::operator[](uint32_t index) const {
    return this->Data()[index];
}

template <class T>
inline T* M2Array<T>::Data() const {
    return reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(this) + static_cast<intptr_t>(static_cast<int32_t>(this->m_offset)));
}

template <class T>
inline void M2Array<T>::Relocate(const void* base) {
    this->Set(this->m_count ? reinterpret_cast<const T*>(static_cast<const uint8_t*>(base) + this->m_offset) : nullptr);
}

template <class T>
inline void M2Array<T>::Set(const T* data) {
    this->m_offset = data ? static_cast<uint32_t>(reinterpret_cast<uintptr_t>(data) - reinterpret_cast<uintptr_t>(this)) : 0;
}

// WIDE SKIN INDICES
//
// A submesh's first index is a 16-bit field, so a skin of more than 65535 indices cannot say where
// a submesh past that begins on its own. Later skins give the high half in the top 16 bits of the
// section's id ("level"), which the 3.3.5 files use as an occasional LOD marker. The high half is
// taken only when the window it names lies inside the skin's own index array: a marker names one it
// cannot contain, and the 16-bit start stands, so a skin of 65535 indices or fewer reads as it is.
inline uint32_t M2SkinSectionIndexStart(const M2SkinProfile& skin, const M2SkinSection& section) {
    uint32_t wide = (section.m_skinSectionId & 0xFFFF0000u) | section.m_indexStart;
    uint32_t count = skin.m_indices.m_count;

    if (wide != section.m_indexStart && wide <= count && section.m_indexCount <= count - wide) {
        return wide;
    }

    return section.m_indexStart;
}

// The geoset id a skin's section answers to: without the high half of its first index.
inline uint32_t M2SkinSectionGeosetId(const M2SkinProfile& skin, const M2SkinSection& section) {
    return M2SkinSectionIndexStart(skin, section) != section.m_indexStart ? (section.m_skinSectionId & 0xFFFFu) : section.m_skinSectionId;
}

// The client's own copies of a section -- the shared index buffer's, an optimized geometry's --
// carry their first index in the buffer the same way, the high half in the top of the id, which
// none of them reads as one.
inline uint32_t M2SkinSectionDrawStart(const M2SkinSection& section) {
    return (section.m_skinSectionId & 0xFFFF0000u) | section.m_indexStart;
}

inline void M2SkinSectionSetDrawStart(M2SkinSection& section, uint32_t start) {
    section.m_indexStart = static_cast<uint16_t>(start);
    section.m_skinSectionId = (section.m_skinSectionId & 0xFFFFu) | (start & 0xFFFF0000u);
}

#endif
