#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <malloc.h>
#include <limits>
#include <new>
#include <typeinfo>
#include "Engine/Source/Model2/M2Log.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Base/Handle.h"
#include "Engine/Source/Base/SIMD.h"
#include "Engine/Source/Base/Status.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxPool.h"
#include "Engine/Source/Gx/CGxTexFlags.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"  // SXC: kb item-physics
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Services/AsyncFile.h"
#include "Engine/Source/Services/Texture.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include "Engine/Source/ShaderEffect/ShaderEffectManager.h"
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/Tempest/CImVector.h"
#include "Engine/Source/Os/OsMemory.h"
#include "SXC/Log.h"  // SXC:
#include "SXC/Physics/PhysicsEdits.h"  // SXC: kb physics-editor
#include "SXC/Models/ModelBones.h"     // SXC: bones added to models
#if defined(WOWDECOMP_RETAIL_MODELS)
#include <mutex>
#include <string>
#include <unordered_map>
#include "Engine/Source/Retail/LocalSource.h"
#include "Engine/Source/Retail/RetailModel.h"
#endif
#include "WarcraftXL/Seams.h"
#include "SXC/Settings/Settings.h"  // FlashWOW: [Models] BackgroundNativeRead
#include "WarcraftXL/Points.h"
#include "SXC/Profiler/Profiler.h"  // SXC: the frame profiler's loading rows

// STATIC: 0x00A45644
static const uint32_t s_skinProfileBoneCounts[4] = { 256, 64, 53, 21 };

// STATIC: 0x00AF59D8
static uint32_t s_sequenceIndex = 0xFFFFFFFF;

// STATIC: 0x00AF59E8
static const EGxTexOp s_alphaOps[8] = { static_cast<EGxTexOp>(3), static_cast<EGxTexOp>(0), static_cast<EGxTexOp>(3), static_cast<EGxTexOp>(2), static_cast<EGxTexOp>(1), static_cast<EGxTexOp>(3), static_cast<EGxTexOp>(3), static_cast<EGxTexOp>(3) };

// STATIC: 0x00AF5A08
static const EGxTexOp s_colorOps[8] = { static_cast<EGxTexOp>(0), static_cast<EGxTexOp>(0), static_cast<EGxTexOp>(4), static_cast<EGxTexOp>(2), static_cast<EGxTexOp>(1), static_cast<EGxTexOp>(5), static_cast<EGxTexOp>(1), static_cast<EGxTexOp>(2) };

// STATIC: 0x00D41258
static uint8_t* s_sequenceData;

// STATIC: 0x00D4125C
static uint32_t s_sequenceSize;

#if defined(WOWDECOMP_RETAIL_MODELS)
// Not in the original: a chunked Retail .anim keeps bone and attachment keyframes in their own
// payloads (AFSB / AFSA), each with its own offsets. These point at them while one is relocated.
static uint8_t* s_sequenceBoneData;
static uint8_t* s_sequenceAttachmentData;

class SequenceDataScope {
    uint8_t* saved;
public:
    explicit SequenceDataScope(uint8_t* payload) : saved(s_sequenceData) {
        if (payload) s_sequenceData = payload;
    }
    ~SequenceDataScope() { s_sequenceData = saved; }
};

static bool IsRetailModel(const char* fileName) {
    return Retail::Source().Handles(fileName);
}

struct CM2Shared::SxcNativeModel {
    std::vector<uint8_t> body;      // the MD20 payload, fixed, unrelocated
    Retail::ModelFiles files;
    uint32_t modelFixes = 0;
    uint32_t skinFixes = 0;
};

#if defined(WOWDECOMP_RETAIL_MODELS)
// FlashWOW: [Models] BackgroundNativeRead (read once): a retail model's native read done on the reader thread (on), or on the
// main thread when it has loaded (off, as before).
static bool SxcBackgroundNative() {
    static SXC::Settings::Bool s_setting("Models", "BackgroundNativeRead", true, "Background native reading (retail models)",
        "A retail model's native read (its skeletons combined, its inherited events, its payload) is done by the background "
        "loader right after the file is read, not on the main thread. Needs a restart.");
    static const bool s_on = s_setting.Get();
    return s_on;
}
#endif

// FlashWOW (native M2 reading): the native read's result, worked out on the reader thread (or the main thread) by
// SxcPrepareNative, adopted by SxcReadNative.
struct CM2Shared::SxcNativeWork {
    std::string fileName;
    bool done = false;      // SxcPrepareNative ran
    bool native = false;    // an MD21 file, read natively
    bool ok = false;        // and read
    uint8_t* data = nullptr;    // the payload, 16-aligned (SIMD::AllocA16), for m_data
    uint32_t size = 0;
    std::shared_ptr<SxcNativeModel> model;
    std::vector<std::string> log;   // M2Log lines, written on the main thread

    SxcNativeWork() = default;
    SxcNativeWork(const SxcNativeWork&) = delete;
    SxcNativeWork& operator=(const SxcNativeWork&) = delete;
    ~SxcNativeWork() { SIMD::FreeA16(data); }

    void Log(const char* format, ...) {
        char line[1024];
        va_list args;
        va_start(args, format);
        vsnprintf(line, sizeof(line), format, args);
        va_end(args);
        log.emplace_back(line);
    }
};

// Whether the client has the shader file `Shaders\<kind>\<profile>\<name>.bls` in a profile the engine
// loads (3_0, or 2_0 it falls back to): retail's shaders past 3.3.5's come from Cataclysm's files, deployed
// loose by Tools/VulkanShaders --cata, and may be absent. Asked once per name.
static bool HaveShader(const char* kind, const char* name) {
    static std::mutex lock;
    static std::unordered_map<std::string, bool> known;
    const std::string key = std::string(kind) + '\\' + name;
    std::lock_guard<std::mutex> guard(lock);
    auto it = known.find(key);
    if (it != known.end()) return it->second;
    const char* prefix = kind[0] == 'V' ? "vs" : "ps";
    bool found = false;
    for (const char* profile : {"3_0", "2_0"}) {
        char path[260];
        std::snprintf(path, sizeof(path), "Shaders\\%s\\%s_%s\\%s.bls", kind, prefix, profile, name);
        if (SFile::FileExistsEx(path, 0)) {
            found = true;
            break;
        }
    }
    known.emplace(key, found);
    return found;
}

void M2RetailBatchShaders(const M2Batch* batch, const char** vertex, const char** pixel, char* name, size_t size, bool* cataFiles) {
    const uint16_t index = batch->m_shader & Retail::kRetailIndexMask;
    const Retail::RetailShader& real = Retail::RetailPackedShader(index);
    const bool present = real.vertex && HaveShader("Vertex", real.vertex) && HaveShader("Pixel", real.pixel);
    *vertex = real.vertex;
    *pixel = real.pixel;
    int length = 0;

    // Whether what's drawn includes one of Cataclysm's files: retail's shaders or a stand-in (the depth-fade rows'
    // stand-ins keep Cata's edge-fade vertex shaders).
    struct CataFiles {
        bool* out; const char** vertex; const char** pixel;
        ~CataFiles() { if (out) *out = Retail::IsCataclysmModelShader(*vertex) || Retail::IsCataclysmModelShader(*pixel); }
    } setCataFiles{cataFiles, vertex, pixel};

    if (name) {
        length = !real.vertex
            ? std::snprintf(name, size, "Retail 0x%04X (not in Cataclysm's table)", Retail::RetailPackedId(batch->m_shader))
            : real.nameUnknown
            ? std::snprintf(name, size, "Retail 0x%04X (past Cataclysm's table) %s / %s", Retail::RetailPackedId(batch->m_shader), real.vertex, real.pixel)
            : std::snprintf(name, size, "Retail 0x%04X %s / %s", Retail::RetailPackedId(batch->m_shader), real.vertex, real.pixel);
    }

    if (present && !real.unavailable && batch->m_textureCount >= real.textures) {
        return;
    }

    const Retail::RetailShader* standIn = batch->m_textureCount < real.standInTextures ? &Retail::RetailFirstTextureStandIn() : &real;
    *vertex = standIn->standInVertex;
    *pixel = standIn->standInPixel;

    if (!name) {
        return;
    }

    char reason[256] = "";

    if (real.vertex && batch->m_textureCount < real.textures) {
        std::snprintf(reason, sizeof(reason), "only %u texture(s); ", static_cast<unsigned>(batch->m_textureCount));
    } else if (real.unavailable) {
        std::snprintf(reason, sizeof(reason), "needs %s; ", real.unavailable);
    } else if (real.vertex && !present) {
        std::snprintf(reason, sizeof(reason), "its shaders aren't deployed (Tools/VulkanShaders --cata); ");
    }

    if (standIn->missing) {
        std::snprintf(name + length, size - length, " [WIP: %swithout %s; drawn as %s / %s]", reason, standIn->missing, *vertex, *pixel);
    } else {
        std::snprintf(name + length, size - length, " [WIP: %sdrawn as %s / %s]", reason, *vertex, *pixel);
    }
}
#endif

// VERIFY: eb5cb8e9 auto
// OFFSET: 0x00835950
static void AsyncFileReadFreeA16(CAsyncObject* object) {
    void* buffer = object->m_buffer;
    AsyncFileReadDestroyObject(object);
    SIMD::FreeA16(buffer);
}

#if defined(WOWDECOMP_ARCH_64)
static void AsyncFileReadFreeNear(CAsyncObject* object) {
    void* buffer = object->m_buffer;
    AsyncFileReadDestroyObject(object);
    OsFreeNear(buffer);
}
#endif

// VERIFY: d89467e7 manual
// OFFSET: 0x00835970
uint32_t CM2Shared::AddRef() {
    if (!this->m_refCount && this->m_cache) {
        if (this->m_freePrev) {
            *this->m_freePrev = this->m_freeNext;
        }

        if (this->m_freeNext) {
            this->m_freeNext->m_freePrev = this->m_freePrev;
        } else {
            this->m_cache->m_freeListTail = this->m_freePrev;
        }

        this->m_freePrev = nullptr;
        this->m_freeNext = nullptr;
        this->m_freeTime = 0;
    }

    return ++this->m_refCount;
}

// VERIFY: 306d8f75 manual
// OFFSET: 0x008359C0
int32_t CM2Shared::CallbackWhenLoaded(CM2Model* model) {
    if (!(model->m_flags & 0x20)) {
        if ((this->m_flags & 1) && (this->m_flags & 2)) {
            model->InitializeLoaded();
            return 1;
        }

        model->LinkToCallbackListTail();
    }

    return 1;
}

// VERIFY: b11b96a7 auto
// OFFSET: 0x00835A00
void CM2Shared::LoadFailedCallback(void* param) {
    CM2Shared* shared = static_cast<CM2Shared*>(param);
    AsyncFileReadDestroyObject(shared->m_asyncObject);
    shared->m_asyncObject = nullptr;
}

// VERIFY: df13c778 manual
// OFFSET: 0x00835A20
static void MakeAnimFileName(const char* fileName, uint32_t id, uint32_t variation, char* result) {
    strcpy(result, fileName);

    char* extension = strrchr(result, '.');

    if (extension) {
        *extension = '\0';
    }

    sprintf(&result[strlen(result)], "%04d-%02d.anim", id, variation);
}

// VERIFY: 90b40e33 manual
// OFFSET: 0x00835A80
static void MakeSkinFileName(const char* fileName, uint32_t profile, char* result) {
    strcpy(result, fileName);

    char* extension = strrchr(result, '.');

    if (extension) {
        *extension = '\0';
    }

    sprintf(&result[strlen(result)], "%02d.skin", profile);
}

// VERIFY: b5295fba manual
// OFFSET: [0x00835AE0, 0x00835B30, 0x00835B80, 0x00835BD0, 0x00835C20, 0x00835DF0, 0x00835E40]
template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Array<T>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(T) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    return 1;
}

// VERIFY: 22da6990 manual
// OFFSET: [0x00836AD0, 0x00836C00, 0x00836F80, 0x00837010, 0x008370A0, 0x00837130, 0x008371C0]
template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Array<T> >& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Array<T>) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i])) {
            return 0;
        }
    }

    return 1;
}

// INLINED
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2TrackBase& track) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (track.m_loopIndex == 0xFFFF) {
            track.m_sequenceTimes.Relocate(base);

            for (uint32_t i = 0; i < track.m_sequenceTimes.m_count; i++) {
                if (data.m_sequences[i].m_flags & 0x20) {
                    track.m_sequenceTimes[i].Relocate(base);
                }
            }
        } else if (!M2Init(base, size, data, track.m_sequenceTimes)) {
            return 0;
        }
    } else if (s_sequenceIndex < track.m_sequenceTimes.m_count) {
        track.m_sequenceTimes[s_sequenceIndex].Relocate(s_sequenceData);
    }

    return 1;
}

// INLINED
template <class T>
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Track<T>& track) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (track.m_loopIndex == 0xFFFF) {
            track.m_sequenceTimes.Relocate(base);

            for (uint32_t i = 0; i < track.m_sequenceTimes.m_count; i++) {
                if (data.m_sequences[i].m_flags & 0x20) {
                    track.m_sequenceTimes[i].Relocate(base);
                }
            }
        } else if (!M2Init(base, size, data, track.m_sequenceTimes)) {
            return 0;
        }

        if (track.m_loopIndex == 0xFFFF) {
            track.m_sequenceKeys.Relocate(base);

            for (uint32_t i = 0; i < track.m_sequenceTimes.m_count; i++) {
                if (data.m_sequences[i].m_flags & 0x20) {
                    track.m_sequenceKeys[i].Relocate(base);
                }
            }
        } else if (!M2Init(base, size, data, track.m_sequenceKeys)) {
            return 0;
        }
    } else {
        if (s_sequenceIndex < track.m_sequenceTimes.m_count) {
            track.m_sequenceTimes[s_sequenceIndex].Relocate(s_sequenceData);
        }

        if (s_sequenceIndex < track.m_sequenceKeys.m_count) {
            track.m_sequenceKeys[s_sequenceIndex].Relocate(s_sequenceData);
        }
    }

    return 1;
}

// VERIFY: 89b5df34 auto
// OFFSET: 0x00835C70
template <>
int32_t M2Init<M2Sequence>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Sequence>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Sequence) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2Sequence* sequence = &array[i];

        if (sequence->m_flags & 1) {
            sequence->m_flags |= 0x80;
        }

        switch (sequence->m_id) {
            case 0:
            case 4:
            case 5:
            case 13:
            case 41:
            case 42:
            case 43:
            case 44:
            case 45:
            case 69:
            case 119:
            case 120:
            case 143:
            case 223:
                sequence->m_flags &= ~1u;
                break;
            default:
                break;
        }
    }

    return 1;
}

// VERIFY: eccaa05a manual
// OFFSET: 0x00835E90
void CM2Shared::ConvertTextureCombosToValues() {
    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_textureCount == 2) {
            uint16_t* combos = &this->m_data->m_textureCombos[batch->m_textureComboIndex];
            uint16_t* transforms = &this->m_data->m_textureTransformCombos[batch->m_textureTransformComboIndex];
            uint8_t transform0 = transforms[0] == 0xFFFF ? 0 : static_cast<uint8_t>(transforms[0] + 1);
            uint8_t transform1 = transforms[1] == 0xFFFF ? 0 : static_cast<uint8_t>(transforms[1] + 1);
            batch->m_textureComboIndex = static_cast<uint16_t>((combos[0] & 0xFF) | (combos[1] << 8));
            batch->m_textureTransformComboIndex = static_cast<uint16_t>(transform0 | (transform1 << 8));
        } else {
            uint16_t combo = this->m_data->m_textureCombos[batch->m_textureComboIndex];
            uint16_t transform = this->m_data->m_textureTransformCombos[batch->m_textureTransformComboIndex];
            batch->m_textureComboIndex = combo;
            batch->m_textureTransformComboIndex = transform == 0xFFFF ? 0 : static_cast<uint16_t>(transform + 1);
        }
    }
}

// VERIFY: 77d0f7de manual
// OFFSET: 0x00835F90
static void ConvertTextureComboEntry(TextureComboList* list, int32_t adjust, uint16_t value) {
    uint16_t first = value & 0xFF;
    uint16_t second = value >> 8;

    if (adjust) {
        first = first ? first - 1 : 0xFFFF;
        second = second ? second - 1 : 0xFFFF;
    }

    uint32_t count = list->m_count;
    int32_t last = static_cast<int32_t>(count) - 1;

    for (int32_t i = 0; i < last; i++) {
        if (list->m_data[i] == first && list->m_data[i + 1] == second) {
            return;
        }
    }

    uint32_t index = count;

    for (int32_t i = 0; i < last; i += 2) {
        if (list->m_data[i] > first || (list->m_data[i] == first && list->m_data[i + 1] > second)) {
            index = i;
            break;
        }
    }

    if (count + 2 != count) {
        list->m_count = count + 2;
    }

    memmove(&list->m_data[index + 2], &list->m_data[index], sizeof(uint16_t) * (count - index));
    list->m_data[index] = first;
    list->m_data[index + 1] = second;
}

// VERIFY: 59c9e83f manual
// OFFSET: 0x008360A0
int32_t CM2Shared::SetIndices() {
    if (!this->m_indexPool) {
#if defined(WOWDECOMP_RETAIL_MODELS)
        // Not in the original: size the packed buffer from the sections, which may index past 65535
        // (M2WideIndexStart) or share triangles, instead of from the raw index count.
        uint64_t indexCount = 0;

        for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; ++i) {
            const M2SkinSection& section = this->m_skinData->m_skinSections[i];
            const uint32_t start = M2WideIndexStart(&section, this->m_skinData->m_indices.m_count);

            if (start > this->m_skinData->m_indices.m_count || section.m_indexCount > this->m_skinData->m_indices.m_count - start) {
                return 0;
            }

            indexCount += section.m_indexCount;
        }

        const uint32_t maxIndexCount = std::numeric_limits<uint32_t>::max() / sizeof(uint16_t);

        if (!indexCount || !this->m_instances || indexCount > maxIndexCount / this->m_instances) {
            return 0;
        }

        const uint32_t packedCount = static_cast<uint32_t>(indexCount * this->m_instances);
        this->m_indexPool = g_theGxDevicePtr->PoolCreate(GxPoolTarget_Index, GxPoolUsage_Dynamic, sizeof(uint16_t) * packedCount, GxPoolHintBit_Unk1, this->m_fileNameWithoutPath);
        this->m_indexBuf = g_theGxDevicePtr->BufCreate(this->m_indexPool, sizeof(uint16_t), packedCount, 0);
#else
        this->m_indexPool = g_theGxDevicePtr->PoolCreate(GxPoolTarget_Index, GxPoolUsage_Dynamic, sizeof(uint16_t) * this->m_instances * this->m_skinData->m_indices.m_count, GxPoolHintBit_Unk1, this->m_fileNameWithoutPath);
        this->m_indexBuf = g_theGxDevicePtr->BufCreate(this->m_indexPool, sizeof(uint16_t), this->m_instances * this->m_skinData->m_indices.m_count, 0);
#endif

        if (!this->m_indexPool || !this->m_indexBuf) {
            return 0;
        }
    }

    if (!this->m_indexBuf->m_hasData || !this->m_indexBuf->m_valid) {
        uint16_t* indices = reinterpret_cast<uint16_t*>(g_theGxDevicePtr->BufLock(this->m_indexBuf));

        if (!indices) {
            return 0;
        }

        int32_t sharedVertices = (this->m_cache->m_flags & 8) || (this->m_data->m_bones.m_count == 1 && (this->m_cache->m_flags & 0x40));
        uint32_t indexStart = 0;

        for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; i++) {
            M2SkinSection* section = &this->m_skinSections[i];
            uint32_t start = M2SkinSectionIndexStart(*this->m_skinData, this->m_skinData->m_skinSections[i]);
            uint16_t offset = sharedVertices ? 0 : static_cast<uint16_t>(-section->m_vertexStart);

            for (uint32_t instance = 0; instance < this->m_instances; instance++) {
                for (uint32_t j = 0; j < section->m_indexCount; j++) {
                    indices[j] = offset + this->m_skinData->m_indices[start + j];
                }

                indices += section->m_indexCount;
                offset += sharedVertices ? static_cast<uint16_t>(this->m_skinData->m_vertices.m_count) : section->m_vertexCount;
            }

            M2SkinSectionSetDrawStart(*section, indexStart);
            indexStart += this->m_instances * section->m_indexCount;
        }

        CGxBuf* buf = this->m_indexBuf;
        g_theGxDevicePtr->BufUnlock(buf, 0);
        buf->m_hasData = 1;
    }

    g_theGxDevicePtr->PrimIndexPtr(this->m_indexBuf);

    return 1;
}

// VERIFY: fe5131e0 manual
// OFFSET: 0x008362B0
int32_t CM2Shared::SetVertices(uint32_t texCoordIndex) {
    if (!this->m_vertexPool) {
        this->m_vertexPool = g_theGxDevicePtr->PoolCreate(GxPoolTarget_Vertex, GxPoolUsage_Static, sizeof(M2Vertex) * this->m_instances * this->m_skinData->m_vertices.m_count, GxPoolHintBit_Unk1, this->m_fileNameWithoutPath);
        this->m_vertexBuf = g_theGxDevicePtr->BufCreate(this->m_vertexPool, sizeof(M2Vertex), this->m_instances * this->m_skinData->m_vertices.m_count, 0);

        if (!this->m_vertexPool || !this->m_vertexBuf) {
            return 0;
        }
    }

    if (!CShaderEffect::s_enableShaders) {
        if (!this->m_vertexBuf->m_hasData || !this->m_vertexBuf->m_valid) {
            M2VertexPNT2* vertices = reinterpret_cast<M2VertexPNT2*>(g_theGxDevicePtr->BufLock(this->m_vertexBuf));

            if (!vertices) {
                return 0;
            }

            for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; i++) {
                M2SkinSection* section = &this->m_skinData->m_skinSections[i];
                uint32_t end = section->m_vertexStart + section->m_vertexCount;

                for (uint32_t j = section->m_vertexStart; j < end; j++) {
                    M2Vertex* source = &this->m_data->m_vertices[this->m_skinData->m_vertices[j]];
                    M2VertexPNT2* vertex = &vertices[j];
                    vertex->m_position = source->m_position;
                    vertex->m_normal = source->m_normal;
                    vertex->m_texcoord[0] = source->m_texcoord[texCoordIndex];
                    vertex->m_texcoord[1] = source->m_texcoord[texCoordIndex == 0];
                }
            }

            CGxBuf* buf = this->m_vertexBuf;
            g_theGxDevicePtr->BufUnlock(buf, 0);
            buf->m_hasData = 1;
        }

        GxPrimVertexPtr(this->m_vertexBuf, GxVBF_PNT2);

        return 1;
    }

    if (!this->m_vertexBuf->m_hasData || !this->m_vertexBuf->m_valid) {
        M2Vertex* vertices = reinterpret_cast<M2Vertex*>(g_theGxDevicePtr->BufLock(this->m_vertexBuf));

        if (!vertices) {
            return 0;
        }

        for (uint32_t instance = 0; instance < this->m_instances; instance++) {
            for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; i++) {
                M2SkinSection* section = &this->m_skinData->m_skinSections[i];
                uint32_t boneOffset = 0x01010101 * instance * section->m_boneCount;
                uint32_t end = section->m_vertexStart + section->m_vertexCount;

                for (uint32_t j = section->m_vertexStart; j < end; j++) {
                    memcpy(&vertices[j], &this->m_data->m_vertices[this->m_skinData->m_vertices[j]], sizeof(M2Vertex));
                    *reinterpret_cast<uint32_t*>(&vertices[j].m_indices) = boneOffset + *reinterpret_cast<uint32_t*>(&this->m_skinData->m_bones[j]);
                }
            }

            vertices += this->m_skinData->m_vertices.m_count;
        }

        CGxBuf* buf = this->m_vertexBuf;
        g_theGxDevicePtr->BufUnlock(buf, 0);
        buf->m_hasData = 1;
    }

    GxPrimVertexPtr(this->m_vertexBuf, GxVBF_PBNT2);

    return 1;
}

#if defined(WOWDECOMP_RETAIL_MODELS)
// Not in the original: retail's decode of a non-packed id (Retail::RetailUnpackedShaders), with 3.3.5's
// Diffuse_Env_T2 standing in for Cataclysm's Diffuse_Env_T1 where that isn't deployed (Tools/VulkanShaders --cata).
static void RetailUnpacked(uint32_t textureCount, uint16_t shader, const char** vertex, const char** pixel) {
    Retail::RetailUnpackedShaders(textureCount, shader, vertex, pixel);

    if (std::strcmp(*vertex, "Diffuse_Env_T1") == 0 && !HaveShader("Vertex", *vertex)) {
        static bool s_logged = false;

        if (!s_logged) {
            s_logged = true;
            M2Log("Retail models: Diffuse_Env_T1 isn't deployed (Tools/VulkanShaders --cata); env-first batches read their second texture from UV set 2 (Diffuse_Env_T2)\n");
        }

        *vertex = "Diffuse_Env_T2";
    }
}

bool M2RetailOwnShaders(const M2Batch* batch, const char** vertex, const char** pixel) {
    if (Retail::IsRetailPacked(batch->m_shader)) {
        const Retail::RetailShader& real = Retail::RetailPackedShader(batch->m_shader & Retail::kRetailIndexMask);

        // Retail's names even where the translated shaders can't draw them (`unavailable`: the depth fade, Illum, retail's own
        // programs): SXC::ModelShader::Decode decides what our model shader covers (not guild, not a third UV set).
        if (!real.vertex || real.nameUnknown || batch->m_textureCount < real.textures) {
            return false;
        }

        *vertex = real.vertex;
        *pixel = real.pixel;
        return true;
    }

    Retail::RetailUnpackedShaders(batch->m_textureCount, batch->m_shader, vertex, pixel);
    return *vertex && *pixel;
}

void M2RetailShaders(const M2Batch* batch, const char** vertex, const char** pixel, bool* cataFiles) {
    if (Retail::IsRetailPacked(batch->m_shader)) {
        M2RetailBatchShaders(batch, vertex, pixel, nullptr, 0, cataFiles);
        return;
    }

    RetailUnpacked(batch->m_textureCount, batch->m_shader, vertex, pixel);

    if (cataFiles) {
        *cataFiles = Retail::IsCataclysmModelShader(*vertex) || Retail::IsCataclysmModelShader(*pixel);
    }
}
#endif

// VERIFY: 76031c3f manual
// OFFSET: 0x00836600
CShaderEffect* CM2Shared::GetEffect(uint32_t textureCount, uint16_t shader, uint16_t textureCoordComboIndex) {
    uint32_t ops[2];
    ops[0] = (shader >> 4) & M2COMBINER_OP_MASK;
    ops[1] = shader & M2COMBINER_OP_MASK;

    const char* vertexShader;
    const char* pixelShader;

#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: a retail model's non-packed ids decode as retail decodes them (they disagree with 3.3.5's
    // decoder on UV sets and some combiners); 3.3.5 models keep the stock decoder below.
    if (IsRetailModel(this->m_fileName)) {
        RetailUnpacked(textureCount, shader, &vertexShader, &pixelShader);
        goto build;
    }
#endif

    if (textureCount == 1) {
        if (shader & (M2COMBINER_ENVMAP << 4)) {
            vertexShader = "Diffuse_Env";
        } else {
            vertexShader = "Diffuse_T2";

            if (!this->m_data->m_textureCoordCombos[textureCoordComboIndex]) {
                vertexShader = "Diffuse_T1";
            }
        }

        switch (ops[0]) {
            case M2COMBINER_OPAQUE:
                pixelShader = "Combiners_Opaque";
                break;
            case M2COMBINER_DECAL:
                pixelShader = "Combiners_Decal";
                break;
            case M2COMBINER_ADD:
                pixelShader = "Combiners_Add";
                break;
            case M2COMBINER_MOD2X:
                pixelShader = "Combiners_Mod2x";
                break;
            case M2COMBINER_FADE:
                pixelShader = "Combiners_Fade";
                break;
            default:
                pixelShader = "Combiners_Mod";
                break;
        }
    } else {
        if (shader & (M2COMBINER_ENVMAP << 4)) {
            vertexShader = (shader & M2COMBINER_ENVMAP) ? "Diffuse_Env_Env" : "Diffuse_Env_T2";
        } else {
            vertexShader = (shader & M2COMBINER_ENVMAP) ? "Diffuse_T1_Env" : "Diffuse_T1_T2";
        }

        switch (ops[0]) {
            case M2COMBINER_OPAQUE:
                switch (ops[1]) {
                    case M2COMBINER_OPAQUE:
                        pixelShader = "Combiners_Opaque_Opaque";
                        break;
                    case M2COMBINER_ADD:
                        pixelShader = "Combiners_Opaque_Add";
                        break;
                    case M2COMBINER_MOD2X:
                        pixelShader = "Combiners_Opaque_Mod2x";
                        break;
                    case M2COMBINER_MOD2X_NA:
                        pixelShader = "Combiners_Opaque_Mod2xNA";
                        break;
                    case M2COMBINER_ADD_NA:
                        pixelShader = "Combiners_Opaque_AddNA";
                        break;
                    default:
                        pixelShader = "Combiners_Opaque_Mod";
                        break;
                }
                break;
            case M2COMBINER_MOD:
                switch (ops[1]) {
                    case M2COMBINER_OPAQUE:
                        pixelShader = "Combiners_Mod_Opaque";
                        break;
                    case M2COMBINER_ADD:
                        pixelShader = "Combiners_Mod_Add";
                        break;
                    case M2COMBINER_MOD2X:
                        pixelShader = "Combiners_Mod_Mod2x";
                        break;
                    case M2COMBINER_MOD2X_NA:
                        pixelShader = "Combiners_Mod_Mod2xNA";
                        break;
                    case M2COMBINER_ADD_NA:
                        pixelShader = "Combiners_Mod_AddNA";
                        break;
                    default:
                        pixelShader = "Combiners_Mod_Mod";
                        break;
                }
                break;
            case M2COMBINER_ADD:
                if (ops[1] != M2COMBINER_MOD) {
                    return nullptr;
                }

                pixelShader = "Combiners_Add_Mod";
                break;
            case M2COMBINER_MOD2X:
                if (ops[1] == M2COMBINER_MOD) {
                    pixelShader = "Combiners_Mod_Mod2x";
                } else if (ops[1] == M2COMBINER_MOD2X) {
                    pixelShader = "Combiners_Mod2x_Mod2x";
                } else {
                    return nullptr;
                }
                break;
            default:
                return nullptr;
        }
    }

#if defined(WOWDECOMP_RETAIL_MODELS)
build:
#endif
    char effectName[256];
    strcpy(effectName, vertexShader);
    strcat(effectName, pixelShader);

    CShaderEffect* effect = CShaderEffectManager::GetEffect(effectName);

    if (!effect) {
        effect = CShaderEffectManager::CreateEffect(effectName);
        effect->InitEffect(vertexShader, pixelShader);

        EGxTexOp colorOps[2];
        EGxTexOp alphaOps[2];

        for (uint32_t i = 0; i < textureCount; i++) {
            colorOps[i] = s_colorOps[ops[i]];
            alphaOps[i] = s_alphaOps[ops[i]];
        }

        effect->InitFixedFuncPass(colorOps, alphaOps, textureCount);
    }

    return effect;
}

// VERIFY: f6943826 auto
// OFFSET: 0x008368B0
void CM2Shared::DestroyBuffers() {
    if (this->m_indexBuf) {
        CGxBuf* buf = this->m_indexBuf;

        if (buf != g_theGxDevicePtr->BufStream(buf->m_pool->m_target, 0, 0)) {
            g_theGxDevicePtr->BufDestroy(buf);
        }

        this->m_indexBuf = nullptr;
    }

    if (this->m_indexPool) {
        g_theGxDevicePtr->PoolDestroy(this->m_indexPool);
        this->m_indexPool = nullptr;
    }

    if (this->m_vertexBuf) {
        CGxBuf* buf = this->m_vertexBuf;

        if (buf != g_theGxDevicePtr->BufStream(buf->m_pool->m_target, 0, 0)) {
            g_theGxDevicePtr->BufDestroy(buf);
        }

        this->m_vertexBuf = nullptr;
    }

    if (this->m_vertexPool) {
        g_theGxDevicePtr->PoolDestroy(this->m_vertexPool);
        this->m_vertexPool = nullptr;
    }
}

// VERIFY: dc20dca6 manual
// OFFSET: 0x00836980
void CM2Shared::SubstituteSimpleShaders() {
    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_shader & 0x8000) {
            continue;
        }

        M2Material* material = &this->m_data->m_materials[batch->m_materialIndex];

        if (!(this->m_data->m_flags & 8)) {
            uint16_t coord = this->m_data->m_textureCoordCombos[batch->m_textureCoordComboIndex];
            uint16_t op = material->m_blendMode != M2BLEND_OPAQUE;

            if (coord > 2) {
                op |= M2COMBINER_ENVMAP;
            }

            batch->m_shader = op << 4;

            if (coord == 1) {
                batch->m_shader |= 0x4000;
            }
        } else {
            uint16_t combiner = batch->m_shader;
            uint32_t ops[2] = { M2COMBINER_OPAQUE, M2COMBINER_OPAQUE };
            batch->m_shader = 0;

            for (uint32_t j = 0; j < batch->m_textureCount; j++) {
                uint32_t op = this->m_data->m_textureCombinerCombos[combiner + j];

                if (j == 0 && material->m_blendMode == M2BLEND_OPAQUE) {
                    op = M2COMBINER_OPAQUE;
                }

                uint16_t coord = this->m_data->m_textureCoordCombos[batch->m_textureCoordComboIndex + j];
                ops[j] = op;

                if (coord > 2) {
                    ops[j] = op | M2COMBINER_ENVMAP;
                }

                if (coord == 1 && j + 1 == batch->m_textureCount) {
                    batch->m_shader |= 0x4000;
                }
            }

            batch->m_shader |= ops[1] | (ops[0] << 4);
        }
    }
}

// VERIFY: f05983e3 manual
// OFFSET: 0x00836B60
template <>
int32_t M2Init<M2Texture>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Texture>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Texture) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i].m_filename)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 74236fcb manual
// OFFSET: 0x00836C90
CShaderEffect* CM2Shared::GetEffect(M2Batch* batch) {
    CShaderEffect* effect;

#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: a retail packed shader (tagged by Retail::PrepareSkin, or for a 3.3.5-format
    // model by InitializeSkinProfile) gets an effect named after retail's shaders, drawn with them where
    // the client has them (3.3.5's own, or Cataclysm's: Tools/VulkanShaders --cata). Otherwise the effect is
    // an explicitly unfinished stand-in, and its name says what draws it and what is missing, so the
    // Batches panel shows the truth.
    if (Retail::IsRetailPacked(batch->m_shader)) {
        const char* vertex;
        const char* pixel;
        char name[512];
        M2RetailBatchShaders(batch, &vertex, &pixel, name, sizeof(name));

        if (CShaderEffect* existing = CShaderEffectManager::GetEffect(name)) {
            return existing;
        }

        effect = CShaderEffectManager::CreateEffect(name);
        effect->InitEffect(vertex, pixel);
        return effect;
    }
#endif

    if (!(batch->m_shader & 0x8000)) {
        effect = this->GetEffect(batch->m_textureCount, batch->m_shader, batch->m_textureCoordComboIndex);
    } else {
        const char* vertexShader = nullptr;
        const char* pixelShader = nullptr;
        EGxTexOp colorOp = static_cast<EGxTexOp>(0);
        EGxTexOp alphaOp = static_cast<EGxTexOp>(0);

        switch (batch->m_shader & 0x7FFF) {
            case 0:
                return nullptr;
            case 1:
                pixelShader = "Combiners_Opaque_Mod2xNA_Alpha";
                vertexShader = "Diffuse_T1_Env";
                colorOp = static_cast<EGxTexOp>(0);
                alphaOp = static_cast<EGxTexOp>(3);
                break;
            case 2:
                pixelShader = "Combiners_Opaque_AddAlpha";
                vertexShader = "Diffuse_T1_Env";
                colorOp = static_cast<EGxTexOp>(0);
                alphaOp = static_cast<EGxTexOp>(3);
                break;
            case 3:
                pixelShader = "Combiners_Opaque_AddAlpha_Alpha";
                vertexShader = "Diffuse_T1_Env";
                colorOp = static_cast<EGxTexOp>(0);
                alphaOp = static_cast<EGxTexOp>(3);
                break;
            default:
                // A packed shader id past the three named here (later model files carry more)
                // names no shaders: no effect, as for 0.
                return nullptr;
        }

        char effectName[256];
        strcpy(effectName, vertexShader);
        strcat(effectName, pixelShader);

        effect = CShaderEffectManager::GetEffect(effectName);

        if (effect) {
            return effect;
        }

        effect = CShaderEffectManager::CreateEffect(effectName);
        effect->InitEffect(vertexShader, pixelShader);
        effect->InitFixedFuncPass(&colorOp, &alphaOp, 1);
    }

    if (!effect) {
        return this->GetEffect(batch->m_textureCount, 0x11, batch->m_textureCoordComboIndex);
    }

    return effect;
}

// VERIFY: 02384724 auto
// OFFSET: 0x00836DF0
uint32_t CM2Shared::AllocInstances(uint32_t count) {
    if (this->m_instances < count && this->m_instances < this->m_maxInstances) {
        this->m_instances = (count + 15) & ~15u;

        if (this->m_instances > this->m_maxInstances) {
            this->m_instances = this->m_maxInstances;
        }

        this->DestroyBuffers();
    }

    return this->m_instances;
}

// VERIFY: f95bb01b manual
// OFFSET: 0x00836E40
template <>
int32_t M2Init<M2Event>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Event>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Event) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i].m_enabled)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 6ef16f8f manual
// OFFSET: 0x00837250
void CM2Shared::ConvertTextureValuesToCombos() {
    uint32_t count = this->m_skinData->m_batches.m_count;

    TextureComboList combos;
    combos.m_data = static_cast<uint16_t*>(_alloca(sizeof(uint16_t) * 2 * count));
    combos.m_count = 0;

    TextureComboList transforms;
    transforms.m_data = static_cast<uint16_t*>(_alloca(sizeof(uint16_t) * 2 * count));
    transforms.m_count = 0;

    uint32_t materialIndex = 0xFFFFFFFF;

    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_materialIndex != materialIndex) {
            materialIndex = batch->m_materialIndex;

            if (batch->m_textureCount >= 2) {
                ConvertTextureComboEntry(&combos, 0, batch->m_textureComboIndex);
                ConvertTextureComboEntry(&transforms, 1, batch->m_textureTransformComboIndex);
            }
        }
    }

    materialIndex = 0xFFFFFFFF;

    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_materialIndex == materialIndex) {
            continue;
        }

        materialIndex = batch->m_materialIndex;

        if (batch->m_textureCount > 1) {
            continue;
        }

        uint16_t* combo = combos.m_data;
        uint16_t* combosEnd = combos.m_data + combos.m_count;

        while (combo != combosEnd && *combo != batch->m_textureComboIndex) {
            combo++;
        }

        if (combo == combosEnd) {
            new (&combos.m_data[combos.m_count++]) uint16_t(batch->m_textureComboIndex);
        }

        uint16_t transform = batch->m_textureTransformComboIndex ? batch->m_textureTransformComboIndex - 1 : 0xFFFF;
        uint16_t* entry = transforms.m_data;
        uint16_t* transformsEnd = transforms.m_data + transforms.m_count;

        while (entry != transformsEnd && *entry != transform) {
            entry++;
        }

        if (entry == transformsEnd) {
            new (&transforms.m_data[transforms.m_count++]) uint16_t(transform);
        }
    }

#if defined(WOWDECOMP_ARCH_64)
    uint32_t comboBytes = combos.m_count > this->m_data->m_textureCombos.m_count ? sizeof(uint16_t) * combos.m_count : 0;
    uint32_t transformBytes = transforms.m_count > this->m_data->m_textureTransformCombos.m_count ? sizeof(uint16_t) * transforms.m_count : 0;

    if (comboBytes || transformBytes) {
        uint32_t size = (this->m_fileSize + 15) & ~15u;
        M2Data* data = static_cast<M2Data*>(SIMD::AllocA16(size + comboBytes + transformBytes, __FILE__, __LINE__));
        memcpy(data, this->m_data, this->m_fileSize);
        SXC::ModelBones::OnDataMoved(this, this->m_data, this->m_fileSize, data);   // SXC: our arrays outside the block
        SIMD::FreeA16(this->m_data);
        this->m_data = data;
        this->m_fileSize = size + comboBytes + transformBytes;
        uint8_t* tail = reinterpret_cast<uint8_t*>(data) + size;

        if (comboBytes) {
            data->m_textureCombos.Set(reinterpret_cast<uint16_t*>(tail));
            tail += comboBytes;
        }

        if (transformBytes) {
            data->m_textureTransformCombos.Set(reinterpret_cast<uint16_t*>(tail));
        }
    }
#else
    if (combos.m_count > this->m_data->m_textureCombos.m_count) {
        this->m_data->m_textureCombos.Set(static_cast<uint16_t*>(SMemAlloc(sizeof(uint16_t) * combos.m_count, __FILE__, __LINE__, 0)));
        this->m_data->m_flags |= 0x20;
    }

    if (transforms.m_count > this->m_data->m_textureTransformCombos.m_count) {
        this->m_data->m_textureTransformCombos.Set(static_cast<uint16_t*>(SMemAlloc(sizeof(uint16_t) * transforms.m_count, __FILE__, __LINE__, 0)));
        this->m_data->m_flags |= 0x40;
    }
#endif

    memcpy(this->m_data->m_textureCombos.Data(), combos.m_data, sizeof(uint16_t) * combos.m_count);
    this->m_data->m_textureCombos.m_count = combos.m_count;

    memcpy(this->m_data->m_textureTransformCombos.Data(), transforms.m_data, sizeof(uint16_t) * transforms.m_count);
    this->m_data->m_textureTransformCombos.m_count = transforms.m_count;
}

// VERIFY: 059df86f manual
// OFFSET: 0x008374A0
void CM2Shared::AssignBatchTextureComboIndices() {
    uint32_t materialIndex = 0xFFFFFFFF;

    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_materialIndex == materialIndex) {
            continue;
        }

        materialIndex = batch->m_materialIndex;

        uint16_t transformIndex;

        if (batch->m_textureCount == 2) {
            M2Array<uint16_t>& combos = this->m_data->m_textureCombos;
            uint16_t first = batch->m_textureComboIndex & 0xFF;
            uint16_t second = batch->m_textureComboIndex >> 8;
            uint16_t comboIndex = 0;
            uint32_t j;

            for (j = 0; j < combos.m_count - 1; j++) {
                if (combos[j] == first && combos[j + 1] == second) {
                    break;
                }
            }

            if (j < combos.m_count - 1) {
                comboIndex = static_cast<uint16_t>(j);
            } else {
                M2Log("Failed to fix up texture combo!\n");
            }

            batch->m_textureComboIndex = comboIndex;

            M2Array<uint16_t>& transforms = this->m_data->m_textureTransformCombos;
            uint16_t value = batch->m_textureTransformComboIndex;
            first = (value & 0xFF) ? (value & 0xFF) - 1 : 0xFFFF;
            second = (value >> 8) ? (value >> 8) - 1 : 0xFFFF;
            transformIndex = 0;

            for (j = 0; j < transforms.m_count - 1; j++) {
                if (transforms[j] == first && transforms[j + 1] == second) {
                    break;
                }
            }

            if (j < transforms.m_count - 1) {
                transformIndex = static_cast<uint16_t>(j);
            } else {
                M2Log("Failed to fix up texture combo!\n");
            }
        } else {
            uint16_t* combo = this->m_data->m_textureCombos.Data();
            uint16_t* combosEnd = combo + this->m_data->m_textureCombos.m_count;

            while (combo != combosEnd && *combo != batch->m_textureComboIndex) {
                combo++;
            }

            batch->m_textureComboIndex = static_cast<uint16_t>(combo - this->m_data->m_textureCombos.Data());

            uint16_t transform = batch->m_textureTransformComboIndex ? batch->m_textureTransformComboIndex - 1 : 0xFFFF;
            uint16_t* entry = this->m_data->m_textureTransformCombos.Data();
            uint16_t* transformsEnd = entry + this->m_data->m_textureTransformCombos.m_count;

            while (entry != transformsEnd && *entry != transform) {
                entry++;
            }

            transformIndex = static_cast<uint16_t>(entry - this->m_data->m_textureTransformCombos.Data());
        }

        batch->m_textureTransformComboIndex = transformIndex;
    }
}

// VERIFY: 5e824557 manual
// OFFSET: 0x00837680
void CM2Shared::SubstituteSpecializedShaders() {
    M2SkinProfile* skinData = this->m_skinData;

    if (!skinData->m_indices.m_count) {
        return;
    }

    uint32_t layered;

    for (layered = 0; layered < skinData->m_batches.m_count; layered++) {
        if (skinData->m_batches[layered].m_materialLayer) {
            break;
        }
    }

    if (layered >= skinData->m_batches.m_count) {
        return;
    }

    int8_t state0 = 0;
    int8_t state1 = 0;

    this->ConvertTextureCombosToValues();

    M2Batch* base = nullptr;
    uint32_t materialIndex = 0xFFFFFFFF;
    bool sharedMaterials = false;
    bool combined = false;

    for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
        M2Batch* batch = &this->m_skinData->m_batches[i];

        if (batch->m_materialIndex == materialIndex) {
            sharedMaterials = true;
            continue;
        }

        uint32_t op = batch->m_shader & M2COMBINER_OP_MASK;
        M2Material* material = &this->m_data->m_materials[batch->m_materialIndex];
        materialIndex = batch->m_materialIndex;

        if (!batch->m_materialLayer) {
            state0 = 0;
            state1 = 0;

            if (batch->m_textureCount && material->m_blendMode == M2BLEND_OPAQUE) {
                batch->m_shader &= 0xFF8F;
            }

            base = &this->m_skinData->m_batches[i];
        }

        switch (state0) {
            case 1:
                if ((material->m_blendMode == M2BLEND_ALPHA || material->m_blendMode == M2BLEND_ALPHA_KEY) && batch->m_textureCount == 1 && !((material->m_flags ^ this->m_data->m_materials[base->m_materialIndex].m_flags) & 1) && batch->m_textureComboIndex == (base->m_textureComboIndex & 0xFF) && this->m_data->m_textureWeightCombos[base->m_textureWeightComboIndex] == this->m_data->m_textureWeightCombos[batch->m_textureWeightComboIndex]) {
                    batch->m_shader = 0x8000;
                    base->m_shader = 0x8001;
                    state0 = 3;
                    continue;
                }

                state0 = 0;
                [[fallthrough]];
            case 0:
                if (material->m_blendMode == M2BLEND_OPAQUE && batch->m_textureCount == 2 && (op == M2COMBINER_MOD2X || op == M2COMBINER_MOD2X_NA)) {
                    uint16_t* coords = &this->m_data->m_textureCoordCombos[batch->m_textureCoordComboIndex];

                    if (!coords[0] && coords[1] > 2) {
                        state0 = 1;
                    }
                }
                break;
            default:
                break;
        }

        switch (state1) {
            case 0:
                break;
            case 1:
                if ((material->m_blendMode == M2BLEND_ADD || material->m_blendMode == M2BLEND_MOD2X) && batch->m_textureCount == 1 && this->m_data->m_textureCoordCombos[batch->m_textureCoordComboIndex] > 2 && this->m_data->m_textureWeightCombos[base->m_textureWeightComboIndex] == this->m_data->m_textureWeightCombos[batch->m_textureWeightComboIndex]) {
                    batch->m_shader = 0x8000;
                    combined = true;
                    base->m_shader = material->m_blendMode != M2BLEND_ADD ? 0xE : 0x8002;
                    base->m_textureCount = 2;
                    state1 = 2;
                    base->m_textureComboIndex = static_cast<uint16_t>((base->m_textureComboIndex & 0xFF) | (batch->m_textureComboIndex << 8));
                    base->m_textureTransformComboIndex = static_cast<uint16_t>((base->m_textureTransformComboIndex & 0xFF) | (batch->m_textureTransformComboIndex << 8));
                    continue;
                }

                state1 = 0;
                break;
            case 2:
                if ((material->m_blendMode == M2BLEND_ALPHA || material->m_blendMode == M2BLEND_ALPHA_KEY) && batch->m_textureCount == 1 && !((material->m_flags ^ this->m_data->m_materials[base->m_materialIndex].m_flags) & 1) && (base->m_textureComboIndex & 0xFF) == (batch->m_textureComboIndex & 0xFF) && this->m_data->m_textureWeightCombos[base->m_textureWeightComboIndex] == this->m_data->m_textureWeightCombos[batch->m_textureWeightComboIndex]) {
                    batch->m_shader = 0x8000;
                    state1 = 3;
                    base->m_shader = base->m_shader == 0x8002 ? 0x8003 : 0x8001;
                    continue;
                }

                state1 = 0;
                break;
            default:
                continue;
        }

        if (material->m_blendMode == M2BLEND_OPAQUE && batch->m_textureCount == 1 && !this->m_data->m_textureCoordCombos[batch->m_textureCoordComboIndex]) {
            state1 = 1;
        }
    }

    if (combined) {
        this->ConvertTextureValuesToCombos();
    }

    this->AssignBatchTextureComboIndices();

    if (sharedMaterials) {
        materialIndex = 0xFFFFFFFF;

        for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
            M2Batch* batch = &this->m_skinData->m_batches[i];

            if (batch->m_materialIndex == materialIndex) {
                batch->m_shader = batch[-1].m_shader;
                batch->m_textureCount = batch[-1].m_textureCount;
                batch->m_textureComboIndex = batch[-1].m_textureComboIndex;
                batch->m_textureTransformComboIndex = batch[-1].m_textureTransformComboIndex;
            } else {
                materialIndex = batch->m_materialIndex;
            }
        }
    }
}

// VERIFY: 6736c39f manual
// OFFSET: 0x00837A40
int32_t CM2Shared::InitializeSkinProfile() {
    if (wxl::seam::Listening(WXL_EV_SkinProfileParsed)) {
        wxl::seam::M2Shared::InitializeSkinProfile::Before(this);
    }

    // Not in the original: SXC, the added bones' weights, palettes and influence counts (SXC::ModelBones) - before the
    // instancing below reads the palettes and the effects are chosen by the influence counts.
    SXC::ModelBones::OnSkinProfile(this);

    M2SkinProfile* skinData = this->m_skinData;

    this->m_maxInstances = skinData->m_indices.m_count ? 0x10000 / skinData->m_indices.m_count : 1;

    for (uint32_t i = 0; i < skinData->m_skinSections.m_count; i++) {
        uint32_t instances = skinData->m_boneCountMax / skinData->m_skinSections[i].m_boneCount;

        if (this->m_maxInstances > instances) {
            this->m_maxInstances = instances;
        }
    }

    if (!this->m_maxInstances) {
        this->m_maxInstances = 1;
    }

    SXC::ModelBones::AfterSkinProfile(this);   // SXC: one instance per draw with added bones (their palettes change live)

    this->m_instances = 1;

    uint32_t size = sizeof(M2SkinSection) * skinData->m_skinSections.m_count;

    if (skinData->m_indices.m_count) {
        size += sizeof(CShaderEffect*) * skinData->m_batches.m_count;
    }

    uint8_t* memory = static_cast<uint8_t*>(SMemAlloc(size, __FILE__, __LINE__, 0));

    if (!memory) {
        return 0;
    }

    this->m_skinSections = reinterpret_cast<M2SkinSection*>(memory);

    size_t sectionsSize = 0;

    if (this->m_skinData->m_skinSections.m_count) {
        sectionsSize = sizeof(M2SkinSection) * this->m_skinData->m_skinSections.m_count;
        memcpy(memory, this->m_skinData->m_skinSections.Data(), sectionsSize);
    }

    if (this->m_skinData->m_indices.m_count) {
        this->m_effects = reinterpret_cast<CShaderEffect**>(&memory[sectionsSize]);
        memset(this->m_effects, 0, sizeof(CShaderEffect*) * this->m_skinData->m_batches.m_count);
    }

    // Not in the original: the Retail adapter has already resolved shader IDs and texture runs, and
    // the legacy specialisation would misread its batches (and their 0xFFFF coordinate combos).
#if defined(WOWDECOMP_RETAIL_MODELS)
    if (!IsRetailModel(this->m_fileName) && !this->m_sxcNative)   // FlashWOW: a natively read one is retail's too
#endif
    {
#if defined(WOWDECOMP_RETAIL_MODELS)
        // Not in the original: stored packed ids in a 3.3.5-format model. Blizzard stores none (3.3.5 makes
        // 0x8000..0x8003 itself, in SubstituteSpecializedShaders), but stock draws stored ones by its own
        // table (GetEffect: 0x8001 Mod2xNA_Alpha, 0x8002 AddAlpha, 0x8003 AddAlpha_Alpha; 0x8000 nothing),
        // and exporters for 3.3.5 store them (Project Reforged's ogres and rams): those keep 3.3.5's meaning.
        // Retail's table (Cataclysm's) is numbered one off and goes further; an id past 0x8003, which stock
        // can't draw, can only mean retail's, so a model with one is read by retail's table throughout
        // (a retroport that kept retail's ids; logged once). Retroports keeping retail's ids within
        // 0x8000..0x8003 alone draw as stock draws them (Seyri, 2026-11-20: no guessing past that). The layer
        // merging packs two texture slots and would mangle the tagged batches' texture runs, so a model
        // read as retail's is drawn unmerged.
        bool retailIds = false;

        for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count && !retailIds; i++) {
            const uint16_t shader = this->m_skinData->m_batches[i].m_shader;
            retailIds = (shader & 0x8000) && (shader & 0x7FFF) > 3 && (shader & 0x7FFF) <= Retail::kRetailIndexMask;
        }

        if (retailIds) {
            char key[300];
            SStrPrintf(key, sizeof(key), "retailids|%s", this->m_fileName);
            SXC::LogOnce(key, "model %s stores packed shader ids past 3.3.5's (0x8003): all its packed ids read by retail's table", this->m_fileName);

            for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
                M2Batch* batch = &this->m_skinData->m_batches[i];
                const uint16_t index = batch->m_shader & 0x7FFF;

                if ((batch->m_shader & 0x8000) && index <= Retail::kRetailIndexMask) {
                    batch->m_shader = static_cast<uint16_t>(Retail::kRetailPackedTag | index);
                }
            }
        }
#endif
        this->SubstituteSimpleShaders();
#if defined(WOWDECOMP_RETAIL_MODELS)
        if (!retailIds)
#endif
        this->SubstituteSpecializedShaders();
    }

    if (this->m_skinData->m_indices.m_count) {
        for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
            this->m_effects[i] = this->GetEffect(&this->m_skinData->m_batches[i]);
        }
    }

    if (!(this->m_cache->m_flags & 8)) {
        uint32_t count = this->m_skinData->m_vertices.m_count;
        M2Vertex* vertices = new (__FILE__, __LINE__) M2Vertex[count];

        for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; i++) {
            M2SkinSection* section = &this->m_skinData->m_skinSections[i];
            uint32_t end = section->m_vertexStart + section->m_vertexCount;

            for (uint32_t j = section->m_vertexStart; j < end; j++) {
                vertices[j] = this->m_data->m_vertices[this->m_skinData->m_vertices[j]];

                for (uint32_t k = 0; k < section->m_boneInfluences; k++) {
                    vertices[j].m_indices.b[k] = static_cast<uint8_t>(this->m_data->m_boneCombos[section->m_boneComboIndex + this->m_skinData->m_bones[j].b[k]]);
                }
            }
        }

        for (uint32_t i = 0; i < this->m_skinData->m_skinSections.m_count; i++) {
            this->m_skinSections[i].m_boneComboIndex = 0;
            this->m_skinData->m_skinSections[i].m_boneComboIndex = 0;
        }

        for (uint32_t i = 0; i < this->m_data->m_boneCombos.m_count; i++) {
            this->m_data->m_boneCombos[i] = static_cast<uint16_t>(i);
        }

        for (uint32_t i = 0; i < this->m_skinData->m_vertices.m_count; i++) {
            this->m_skinData->m_vertices[i] = static_cast<uint16_t>(i);
        }

        if (this->m_skinData->m_vertices.m_count <= this->m_data->m_vertices.m_count) {
            memcpy(this->m_data->m_vertices.Data(), vertices, sizeof(M2Vertex) * this->m_skinData->m_vertices.m_count);
            delete[] vertices;
        } else {
            this->m_flags |= 8;
#if defined(WOWDECOMP_ARCH_64)
            uint32_t bytes = sizeof(M2Vertex) * this->m_skinData->m_vertices.m_count;
            M2Vertex* buffer = static_cast<M2Vertex*>(OsAllocNear(this->m_data, bytes));
            memcpy(buffer, vertices, bytes);
            delete[] vertices;
            this->m_data->m_vertices.Set(buffer);
#else
            this->m_data->m_vertices.Set(vertices);
#endif
        }

        this->m_data->m_vertices.m_count = this->m_skinData->m_vertices.m_count;
    }

    if (!(this->m_cache->m_flags & 8)) {
        for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
            M2Batch* batches = this->m_skinData->m_batches.Data();

            if (batches[i].m_textureCount > 1) {
                batches[i - batches[i].m_materialLayer].m_flags |= 0x40;
            }
        }

        for (uint32_t i = 0; i < this->m_skinData->m_batches.m_count; i++) {
            M2Batch* batches = this->m_skinData->m_batches.Data();
            uint16_t layer = batches[i].m_materialLayer;

            if (layer && (batches[i - layer].m_flags & 0x40)) {
                batches[i].m_flags |= 0x40;
            }
        }
    }

    return 1;
}

// VERIFY: 07cdd50c manual
// OFFSET: 0x00837EE0
template <>
int32_t M2Init<M2Color>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Color>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Color) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2Color* color = &array[i];

        if (!M2Init(base, size, data, color->m_color) || !M2Init(base, size, data, color->m_alpha)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: b51b71bf manual
// OFFSET: 0x008382A0
template <>
int32_t M2Init<M2TextureWeight>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2TextureWeight>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2TextureWeight) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i].m_weight)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 2f176c2e auto
// OFFSET: 0x00838490
int32_t CM2Shared::FinishLoadingSkinProfile(uint32_t size) {
    if (wxl::seam::Listening(WXL_EV_SkinProfileLoad)) {
        wxl::seam::M2Shared::FinishLoadingSkinProfile::Before(this, size);
    }

    if (this->m_flags & 2) {
        return 1;
    }

    M2Data* data = this->m_data;
    M2SkinProfile* skinData = this->m_skinData;
    uint8_t* base = reinterpret_cast<uint8_t*>(skinData);

#if defined(WOWDECOMP_RETAIL_MODELS)
    // FlashWOW (native M2 reading): a natively read model's skin, as it is in the file, gets the transitional fixes the
    // converter gives (Retail::PrepareSkin: influence counts, tagged packed shaders, texture counts) and its checks, in
    // place, against the model's unrelocated payload.
    if (this->m_sxcNative) {
        std::vector<uint8_t> skin(base, base + size);
        std::string error;
        uint32_t fixes = 0;

        if (!Retail::PrepareSkin(skin, this->m_sxcNative->body, error, true, &fixes, true) || skin.size() != size) {
            M2Log("Retail skin profile can't be read natively: %s: %s", this->m_fileName, error.c_str());
            return 0;
        }

        memcpy(base, skin.data(), size);
        this->m_sxcNative->skinFixes |= fixes;
    }
#endif

    if (!M2Init(base, size, *data, skinData->m_vertices) || !M2Init(base, size, *data, skinData->m_indices) || !M2Init(base, size, *data, skinData->m_bones) || !M2Init(base, size, *data, skinData->m_skinSections) || !M2Init(base, size, *data, skinData->m_batches)) {
        M2Log("Corrupt skin profile data: %s", this->m_fileName);
        return 0;
    }

#if defined(WOWDECOMP_RETAIL_MODELS)
    if (this->m_sxcNative) {
        this->SxcSkinInfluences();   // FlashWOW (native M2 reading)
        this->SxcTagRetailShaders();
        this->SxcClampTextureCounts();
    }
#endif

    if (!this->InitializeSkinProfile()) {
        M2Log("Failed to initialize model skin profile: %s", this->m_fileName);
        return 0;
    }

    this->m_flags |= 2;

    while (this->m_callbackList) {
        CM2Model* model = this->m_callbackList;
        model->UnlinkFromCallbackList();
        model->InitializeLoaded();
    }

    return 1;
}

// VERIFY: 48995230 manual
// OFFSET: 0x008385A0
template <>
int32_t M2Init<M2CompBone>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2CompBone>& array) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    SequenceDataScope source(s_sequenceBoneData);
#endif
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2CompBone) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2CompBone* bone = &array[i];

        if (!M2Init(base, size, data, bone->m_translationTrack) || !M2Init(base, size, data, bone->m_rotationTrack) || !M2Init(base, size, data, bone->m_scaleTrack)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 37b60e50 manual
// OFFSET: 0x00838B10
template <>
int32_t M2Init<M2TextureTransform>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2TextureTransform>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2TextureTransform) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2TextureTransform* transform = &array[i];

        if (!M2Init(base, size, data, transform->m_translation) || !M2Init(base, size, data, transform->m_rotation) || !M2Init(base, size, data, transform->m_scaling)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: b489ace2 manual
// OFFSET: 0x00839080
template <>
int32_t M2Init<M2Attachment>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Attachment>& array) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    SequenceDataScope source(s_sequenceAttachmentData);
#endif
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Attachment) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i].m_animateAttached)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 038dfeab manual
// OFFSET: 0x00839270
template <>
int32_t M2Init<M2Light>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Light>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Light) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2Light* light = &array[i];

        if (!M2Init(base, size, data, light->m_ambientColor) || !M2Init(base, size, data, light->m_ambientIntensity) || !M2Init(base, size, data, light->m_diffuseColor) || !M2Init(base, size, data, light->m_diffuseIntensity) || !M2Init(base, size, data, light->m_attenuationStart) || !M2Init(base, size, data, light->m_attenuationEnd) || !M2Init(base, size, data, light->m_visibility)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: f7f844ee manual
// OFFSET: 0x00839EF0
template <>
int32_t M2Init<M2Camera>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Camera>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Camera) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2Camera* camera = &array[i];

        if (!M2Init(base, size, data, camera->m_positions) || !M2Init(base, size, data, camera->m_targetPositions) || !M2Init(base, size, data, camera->m_roll)
            || !M2Init(base, size, data, camera->m_fieldOfView)) {  // FlashWOW: retail's camera (M2Data.h)
            return 0;
        }
    }

    return 1;
}

// VERIFY: 6bc5fca7 manual
// OFFSET: 0x0083A460
template <>
int32_t M2Init<M2Ribbon>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Ribbon>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Ribbon) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        M2Ribbon* ribbon = &array[i];

        if (!M2Init(base, size, data, ribbon->m_textureIndices) || !M2Init(base, size, data, ribbon->m_materialIndices) || !M2Init(base, size, data, ribbon->m_colorTrack) || !M2Init(base, size, data, ribbon->m_alphaTrack) || !M2Init(base, size, data, ribbon->m_heightAboveTrack) || !M2Init(base, size, data, ribbon->m_heightBelowTrack) || !M2Init(base, size, data, ribbon->m_textureSlotTrack) || !M2Init(base, size, data, ribbon->m_visibilityTrack)) {
            return 0;
        }
    }

    return 1;
}

// INLINED
int32_t M2Init(uint8_t* base, uint32_t size, const M2Data& data, M2Particle& particle) {
    return M2Init(base, size, data, particle.m_geometryMdl) && M2Init(base, size, data, particle.m_recursionMdl) && M2Init(base, size, data, particle.m_speedTrack) && M2Init(base, size, data, particle.m_variationTrack) && M2Init(base, size, data, particle.m_latitudeTrack) && M2Init(base, size, data, particle.m_longitudeTrack) && M2Init(base, size, data, particle.m_gravityTrack) && M2Init(base, size, data, particle.m_lifeTrack) && M2Init(base, size, data, particle.m_emissionRateTrack) && M2Init(base, size, data, particle.m_widthTrack) && M2Init(base, size, data, particle.m_lengthTrack) && M2Init(base, size, data, particle.m_zsourceTrack) && M2Init(base, size, data, particle.m_colorTrack.m_times) && M2Init(base, size, data, particle.m_colorTrack.m_values) && M2Init(base, size, data, particle.m_alphaTrack.m_times) && M2Init(base, size, data, particle.m_alphaTrack.m_values) && M2Init(base, size, data, particle.m_scaleTrack.m_times) && M2Init(base, size, data, particle.m_scaleTrack.m_values) && M2Init(base, size, data, particle.m_headCellTrack.m_times) && M2Init(base, size, data, particle.m_headCellTrack.m_values) && M2Init(base, size, data, particle.m_tailCellTrack.m_times) && M2Init(base, size, data, particle.m_tailCellTrack.m_values) && M2Init(base, size, data, particle.m_spline) && M2Init(base, size, data, particle.m_visibilityTrack);
}

// VERIFY: 628c56d4 manual
// OFFSET: 0x0083AF90
template <>
int32_t M2Init<M2Particle>(uint8_t* base, uint32_t size, const M2Data& data, M2Array<M2Particle>& array) {
    if (s_sequenceIndex == 0xFFFFFFFF) {
        if (array.m_offset > size || array.m_offset + sizeof(M2Particle) * array.m_count > size) {
            return 0;
        }

        array.Relocate(base);
    }

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!M2Init(base, size, data, array[i])) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 95d98bd6 manual
// OFFSET: 0x0083C5F0
CM2Shared::CM2Shared(CM2Cache* cache) {
    this->m_flags &= ~0x7Fu;
    this->m_cache = cache;
    this->m_callbackList = nullptr;
    this->m_refCount = 1;
    this->m_asyncObject = nullptr;
    this->m_callbackListTail = &this->m_callbackList;
    this->m_lowPrioritySequenceCapacity = 0;
    this->m_lowPrioritySequenceBuffers = nullptr;
    this->m_lowPrioritySequenceCount = 0;
    this->m_freePrev = nullptr;
    this->m_freeNext = nullptr;
    this->m_freeTime = 0;
    this->m_fileNameWithoutPath = nullptr;
    this->m_previous = nullptr;
    this->m_next = nullptr;
    this->m_fileNameHash = 0;
    this->m_data = nullptr;
    this->m_fileSize = 0;
    this->m_skinData = nullptr;
    this->m_textures = nullptr;
    this->m_indexPool = nullptr;
    this->m_indexBuf = nullptr;
    this->m_vertexPool = nullptr;
    this->m_vertexBuf = nullptr;
    this->m_effects = nullptr;
    this->m_skinSections = nullptr;
    this->m_instances = 0;
    this->m_maxInstances = 0;
    this->m_billboardBoneCount = 0;
    this->m_lastUsedTime = 0;
    this->m_fileName[0] = '\0';
}

// INLINED
int32_t M2Init(uint8_t* base, uint32_t size, M2Data& data) {
    if (reinterpret_cast<uint8_t*>(&data) < base || reinterpret_cast<uint8_t*>(&data + 1) > base + size) {
        return 0;
    }

    if (data.m_magic != 0x3032444D) {
        return 0;
    }

    // FlashWOW (native M2 reading): 264 (3.3.5) through 274 (retail). The records are retail's (M2Data.h); a v264 model's
    // emitters and cameras were upgraded to them before this (CM2Shared::SxcUpgradeLegacyRecords).
    if (data.m_version < 0x108 || data.m_version > 0x112) {
        return 0;
    }

    return M2Init(base, size, data, data.m_name) && M2Init(base, size, data, data.m_loops) && M2Init(base, size, data, data.m_sequences) && M2Init(base, size, data, data.m_sequenceIdxHashById) && M2Init(base, size, data, data.m_bones) && M2Init(base, size, data, data.m_boneIndicesById) && M2Init(base, size, data, data.m_vertices) && M2Init(base, size, data, data.m_colors) && M2Init(base, size, data, data.m_textures) && M2Init(base, size, data, data.m_textureWeights) && M2Init(base, size, data, data.m_textureTransforms) && M2Init(base, size, data, data.m_textureIndicesById) && M2Init(base, size, data, data.m_materials) && M2Init(base, size, data, data.m_boneCombos) && M2Init(base, size, data, data.m_textureCombos) && M2Init(base, size, data, data.m_textureCoordCombos) && M2Init(base, size, data, data.m_textureWeightCombos) && M2Init(base, size, data, data.m_textureTransformCombos) && M2Init(base, size, data, data.m_collisionIndices) && M2Init(base, size, data, data.m_collisionPositions) && M2Init(base, size, data, data.m_collisionFaceNormals) && M2Init(base, size, data, data.m_attachments) && M2Init(base, size, data, data.m_attachmentIndicesById) && M2Init(base, size, data, data.m_events) && M2Init(base, size, data, data.m_lights) && M2Init(base, size, data, data.m_cameras) && M2Init(base, size, data, data.m_cameraIndicesById) && M2Init(base, size, data, data.m_ribbons) && M2Init(base, size, data, data.m_particles) && (!(data.m_flags & 8) || M2Init(base, size, data, data.m_textureCombinerCombos));
}

// VERIFY: 8000b812 manual
// OFFSET: 0x0083C6E0
int32_t CM2Shared::FinishLoadingLowPrioritySequence(uint32_t sequenceIndex, uint8_t* buffer, uint32_t size) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    Retail::AnimationLayout layout;
    const bool retail = IsRetailModel(this->m_fileName);

    if (retail) {
        std::string error;

        if (!Retail::InspectAnimation(buffer, size, layout, error)) {
            M2Log("Invalid Retail sequence chunks: %s (%d): %s", this->m_fileName, sequenceIndex, error.c_str());
            return 0;
        }

        // FlashWOW (native M2 reading): a natively read model's .anim, as it is in the file, gets the converter's checks
        // (Retail::ValidateAnimation); its chunks are read in place below.
        const M2Sequence& sequence = this->m_data->m_sequences[sequenceIndex];

        if (this->m_sxcNative && !(sequence.m_flags & 0x40) && !Retail::ValidateAnimation(std::vector<uint8_t>(buffer, buffer + size),
                this->m_sxcNative->body, sequence.m_id, sequence.m_variationIndex, error)) {
            M2Log("Invalid Retail sequence: %s (%d): %s", this->m_fileName, sequenceIndex, error.c_str());
            return 0;
        }
    }
#endif
    if (wxl::seam::Listening(WXL_EV_ModelSequenceLoad)) {
        wxl::seam::M2Shared::FinishLoadingLowPrioritySequence::Before(this, sequenceIndex, buffer, size);
    }

    s_sequenceIndex = sequenceIndex;
    s_sequenceData = buffer;
#if defined(WOWDECOMP_RETAIL_MODELS)
    if (retail && layout.chunked) {
        if (layout.model.present) s_sequenceData = buffer + layout.model.offset;
        if (layout.bones.present) s_sequenceBoneData = buffer + layout.bones.offset;
        if (layout.attachments.present) s_sequenceAttachmentData = buffer + layout.attachments.offset;
    }
#endif

    int32_t result = M2Init(reinterpret_cast<uint8_t*>(this->m_data), this->m_fileSize, *this->m_data);
    M2Sequence* sequence = &this->m_data->m_sequences[sequenceIndex];

    s_sequenceIndex = 0xFFFFFFFF;
    s_sequenceData = nullptr;
    s_sequenceSize = 0;
#if defined(WOWDECOMP_RETAIL_MODELS)
    s_sequenceBoneData = nullptr;
    s_sequenceAttachmentData = nullptr;
#endif

    if (!result) {
        M2Log("Corrupt model sequence data: %s (%d)", this->m_fileName, sequenceIndex);
        return 0;
    }

    sequence->m_flags = (sequence->m_flags & ~0x30u) | 0x20;

    return 1;
}

// VERIFY: b8d661f9 manual
// OFFSET: 0x0083CA90
int32_t CM2Shared::FinishLoadingLowPrioritySequence(uint32_t sequenceIndex, CAsyncObject* object) {
    M2Sequence* sequence = &this->m_data->m_sequences[sequenceIndex];

    if (!this->FinishLoadingLowPrioritySequence(sequenceIndex, static_cast<uint8_t*>(object->m_buffer), object->m_size)) {
        return 0;
    }

#if defined(WOWDECOMP_RETAIL_MODELS)
    uint32_t aliasSteps = 0;    // Not in the original: bounded as in LoadLowPrioritySequence.
    for (uint16_t* alias = &sequence->m_aliasNext; *alias != sequenceIndex && *alias < this->m_data->m_sequences.m_count &&
         aliasSteps++ < this->m_data->m_sequences.m_count; alias = &this->m_data->m_sequences[*alias].m_aliasNext) {
#else
    for (uint16_t* alias = &sequence->m_aliasNext; *alias != sequenceIndex; alias = &this->m_data->m_sequences[*alias].m_aliasNext) {
#endif
        if (!this->FinishLoadingLowPrioritySequence(*alias, static_cast<uint8_t*>(object->m_buffer), object->m_size)) {
            return 0;
        }
    }

    return 1;
}

// VERIFY: 803bac57 auto
// OFFSET: 0x0083CB10
void CM2Shared::SkinProfileLoadedCallback(void* param) {
    CM2Shared* shared = static_cast<CM2Shared*>(param);
    shared->FinishLoadingSkinProfile(shared->m_asyncObject->m_size);
    AsyncFileReadDestroyObject(shared->m_asyncObject);
    shared->m_asyncObject = nullptr;
}

// VERIFY: 2fc725dd manual
// OFFSET: 0x0083CB40
int32_t CM2Shared::LoadSkinProfile(uint32_t profile) {
    char fileName[260];
    MakeSkinFileName(this->m_fileName, profile, fileName);
#if defined(WOWDECOMP_RETAIL_MODELS)
    // FlashWOW (native M2 reading): a natively read model's skins by their FileDataIDs (SFID).
    if (this->m_sxcNative && profile < this->m_sxcNative->files.skins.size() && this->m_sxcNative->files.skins[profile]) {
        snprintf(fileName, sizeof(fileName), "%s", Retail::FileName(this->m_sxcNative->files.skins[profile], ".skin").c_str());
    }
#endif

    SFileImpl* file;

    if (!SFile::OpenEx(nullptr, fileName, (this->m_flags & 4) >> 2, &file)) {
        M2Log("Model2: File not found: %s\n", fileName);
        return 0;
    }

    uint32_t size = SFileGetFileSize(file, nullptr);
    this->m_skinData = static_cast<M2SkinProfile*>(SIMD::AllocA16(size, __FILE__, __LINE__));

    if (!this->m_skinData) {
        SFileCloseFile(file);
        return 0;
    }

    this->m_asyncObject = AsyncFileReadAllocObject();

    if (!this->m_asyncObject) {
        SFileCloseFile(file);
        SIMD::FreeA16(this->m_skinData);
        this->m_skinData = nullptr;
        return 0;
    }

    this->m_asyncObject->m_file = file;
    this->m_asyncObject->m_buffer = this->m_skinData;
    this->m_asyncObject->m_size = size;
    this->m_asyncObject->m_userArg = this;
    this->m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(&CM2Shared::SkinProfileLoadedCallback);
    this->m_asyncObject->m_userPostUnloadCallback = reinterpret_cast<void*>(&CM2Shared::LoadFailedCallback);
    this->m_asyncObject->m_isRead = 0;
    this->m_asyncObject->m_isProcessed = 0;
    this->m_asyncObject->m_priority = 125;
    AsyncFileReadObject(this->m_asyncObject, 1);

    return 1;
}

// INLINED
uint32_t CM2Shared::GetSkinProfileIndex(uint32_t maxBones) {
    // SXC: a model that declares more than 4 skin profiles made the index below negative: the 32-bit
    // original read whatever lies before the table, x64 wraps it to ~4 billion and faults (crash in
    // Elwynn, 2026-10-18). Profiles before the table's four count as full detail (its first entry).
    const uint32_t numProfiles = this->m_data->m_numSkinProfiles;

    if (numProfiles > 4) {
        char key[300];
        SStrPrintf(key, sizeof(key), "skins|%s", this->m_fileName);
        SXC::LogOnce(key, "model %s declares %u skin profiles; the client knows 4, the extra ones count as full detail", this->m_fileName, numProfiles);
    }

    for (uint32_t i = 0; i < numProfiles; i++) {
        const int32_t slot = 4 - static_cast<int32_t>(numProfiles) + static_cast<int32_t>(i);

        if (s_skinProfileBoneCounts[slot < 0 ? 0 : slot] <= maxBones) {
            return i;
        }
    }

    return 0xFFFFFFFF;
}

// VERIFY: 38f10509 manual
// OFFSET: 0x0083CC80
int32_t CM2Shared::Initialize() {
    if (wxl::seam::Listening(WXL_EV_ModelParsed)) {
        wxl::seam::M2Shared::Initialize::Before(this);
    }

    uint32_t maxBones = 256;

    if (this->m_cache->m_flags & 8) {
        uint32_t constants = g_theGxDevicePtr->Caps().m_shaderConstants[0];
        uint32_t bones = (constants > 0xC0 ? constants - 64 : constants - 32) / 3;

        if (bones < maxBones) {
            maxBones = bones;
        }
    }

    // Not in the original: SXC, bones added to the model (kb: physics-editor; SXC::ModelBones) - before the skin profile
    // loads, which may happen right here (a cached file) and needs them.
#if defined(WOWDECOMP_RETAIL_MODELS)
    SXC::ModelBones::OnInitialize(this, IsRetailModel(this->m_fileName));
#else
    SXC::ModelBones::OnInitialize(this, false);
#endif

    this->m_skinData = nullptr;

    uint32_t profile = this->GetSkinProfileIndex(maxBones);

    if (profile == 0xFFFFFFFF) {
        M2Log("Failed to choose skin profile: %s", this->m_fileName);
        return 0;
    }

    if (!this->LoadSkinProfile(profile)) {
        M2Log("Failed to load skin profile: %s", this->m_fileName);
        return 0;
    }

    this->m_textures = static_cast<CTexture**>(SMemAlloc(sizeof(CTexture*) * this->m_data->m_textures.m_count, __FILE__, __LINE__, 8));

    if (!this->m_textures) {
        M2Log("Failed to allocate texture array: %s", this->m_fileName);
        return 0;
    }

    for (uint32_t i = 0; i < this->m_data->m_materials.m_count; i++) {
        M2Material* material = &this->m_data->m_materials[i];

        // SXC: not blend add (7, WarcraftXL's), which retail lights like any other batch unless the
        // material says unlit (WebWowViewerCpp's m2 shader); unlit, the infernal's fel glow shone at full
        // strength in the dark.
        if (material->m_blendMode >= M2BLEND_MOD && material->m_blendMode != M2BLEND_BLEND_ADD) {
            material->m_flags |= 1;
        }
    }

    for (uint32_t i = 0; i < this->m_data->m_textures.m_count; i++) {
        M2Texture* texture = &this->m_data->m_textures[i];
        // FlashWOW (native M2 reading): a natively read model's textures by their FileDataIDs (TXID).
        const std::string sxcName = this->m_sxcNative && !texture->m_type ? this->SxcTextureName(i) : std::string();

        if (!sxcName.empty() || (!this->m_sxcNative && texture->m_filename.m_count > 1)) {
            CGxTexFlags texFlags;
            texFlags.m_filter = GxTex_LinearMipLinear;
            texFlags.m_wrapU = 1;
            texFlags.m_wrapV = 1;

            uint32_t flags = (this->m_flags & 4) ? 2 : 0;

            if (this->m_flags & 0x40) {
                flags |= 0x30;
            }

            this->m_textures[i] = TextureCreate(sxcName.empty() ? texture->m_filename.Data() : sxcName.c_str(), texFlags,
                &GetGlobalStatusObj(), flags);
        } else {
            static const uint32_t white = 0xFFFFFFFF;
            this->m_textures[i] = TextureCreateSolid(*reinterpret_cast<const CImVector*>(&white));
        }
    }

    for (uint32_t i = 0; i < this->m_data->m_bones.m_count; i++) {
        if (this->m_data->m_bones[i].m_flags & 0x2F8) {
            this->m_billboardBoneCount++;
        }
    }

#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: SXC, a retail model's emitters' own data (see m_sxcParticles).
    this->m_sxcRetail = IsRetailModel(this->m_fileName) || this->m_sxcNative;
    this->m_sxcParticles.clear();
    this->SxcComputeBounds();   // FlashWOW (native M2 reading)
    std::vector<Retail::ParticleExtra> extras;
    // FlashWOW (native M2 reading): a natively read model's own chunks; a converted one's, from the source.
    const Retail::ModelFiles* nativeFiles = this->m_sxcNative ? &this->m_sxcNative->files : nullptr;

    if (nativeFiles) {
        extras = nativeFiles->particles;
    }

    if (this->m_sxcRetail && (nativeFiles ? !extras.empty() : Retail::Source().ParticleExtras(this->m_fileName, extras))) {
        this->m_sxcParticles.resize(extras.size());

        for (size_t i = 0; i < extras.size(); i++) {
            const Retail::ParticleExtra& extra = extras[i];
            SxcParticleExtra& out = this->m_sxcParticles[i];
            out.colorMult = extra.colorMult;
            out.alphaMult = extra.alphaMult;
            out.flags = extra.flags;
            std::memcpy(out.textures, extra.textures, sizeof(out.textures));
            std::memcpy(out.texScale, extra.texScale, sizeof(out.texScale));
            std::memcpy(out.scrollMid, extra.scrollMid, sizeof(out.scrollMid));
            std::memcpy(out.scrollRange, extra.scrollRange, sizeof(out.scrollRange));
            out.gravityVector = extra.gravityVector;
            std::memcpy(out.gravityDir, extra.gravityDir, sizeof(out.gravityDir));
            out.exp2 = extra.exp2;
            out.zSource = extra.zSource;
            const size_t keys = extra.cutoffTimes.size();

            if (keys && keys == extra.cutoffValues.size()) {
                out.cutoff.assign(sizeof(M2PartTrack<fixed16>) + keys * 4, 0);
                auto* track = reinterpret_cast<M2PartTrack<fixed16>*>(out.cutoff.data());
                auto* times = reinterpret_cast<fixed16*>(out.cutoff.data() + sizeof(M2PartTrack<fixed16>));
                auto* values = times + keys;

                for (size_t k = 0; k < keys; k++) {
                    times[k].m_value = extra.cutoffTimes[k];
                    values[k].m_value = extra.cutoffValues[k];
                }

                track->m_times.m_count = static_cast<uint32_t>(keys);
                track->m_times.Set(times);
                track->m_values.m_count = static_cast<uint32_t>(keys);
                track->m_values.Set(values);
            }
        }
    }

    // Not in the original: SXC, a retail model's edge fade per material (see m_sxcEdgeFades).
    this->m_sxcEdgeFades.clear();
    std::vector<Retail::EdgeFade> fades;

    if (nativeFiles) {
        fades = nativeFiles->edgeFades;
    }

    if (this->m_sxcRetail && (nativeFiles ? !fades.empty() : Retail::Source().EdgeFades(this->m_fileName, fades))) {
        this->m_sxcEdgeFades.resize(this->m_data->m_materials.m_count);

        for (const Retail::EdgeFade& fade : fades) {
            if (fade.material < this->m_sxcEdgeFades.size()) {
                this->m_sxcEdgeFades[fade.material] = SxcEdgeFade{fade.x, fade.y, fade.z};
            }
        }
    }

    // Not in the original: SXC, a retail model's depth-based opacity per material (see m_sxcDepthOpacities).
    this->m_sxcDepthOpacities.clear();
    std::vector<Retail::DepthOpacity> opacities;

    if (nativeFiles) {
        opacities = nativeFiles->depthOpacities;
    }

    if (this->m_sxcRetail && (nativeFiles ? !opacities.empty() : Retail::Source().DepthOpacities(this->m_fileName, opacities))) {
        this->m_sxcDepthOpacities.resize(this->m_data->m_materials.m_count);

        for (const Retail::DepthOpacity& entry : opacities) {
            if (entry.material < this->m_sxcDepthOpacities.size()) {
                this->m_sxcDepthOpacities[entry.material] = SxcDepthOpacity{true, entry.scale, entry.power};
            }
        }
    }
#endif

    // Not in the original: SXC, the model's physics (see m_sxcPhysics): the file's, else the physics editor's rows.
    this->SxcLoadPhysics();
    SXC::PhysicsEdits::OnLoaded(this);

    return 1;
}

// Not in the original: SXC (kb: item-physics). A retail model's PFDC or PFID first, else a .phys beside the model (older
// retail models kept theirs there; a retroport can carry one if its bones keep retail's order). Logged once per model.
void CM2Shared::SxcLoadPhysics() {
    this->m_sxcPhysics.reset();
#if defined(WOWDECOMP_RETAIL_MODELS)
    std::vector<uint8_t> bytes;
    std::string from, error;

    if (this->m_sxcNative) {
        // FlashWOW (native M2 reading): its own PFDC or PFID, as Retail::LocalSource::Physics reads a converted model's.
        const Retail::ModelFiles& files = this->m_sxcNative->files;

        if (!files.physics.empty()) {
            bytes = files.physics;
            from = "PFDC";
        } else if (files.physicsFile) {
            from = "PFID " + std::to_string(files.physicsFile);

            if (!Retail::Source().ReadFileDataId(files.physicsFile, bytes, error)) {
                SXC::Log("physics: %s: %s can't be read: %s", this->m_fileName, from.c_str(), error.c_str());
                bytes.clear();
            }
        }
    } else if (this->m_sxcRetail && !Retail::Source().Physics(this->m_fileName, bytes, from, error) && !error.empty()) {
        SXC::Log("physics: %s: %s can't be read: %s", this->m_fileName, from.c_str(), error.c_str());
    }

    if (bytes.empty()) {
        std::string beside = this->m_fileName;
        const size_t dot = beside.find_last_of('.');
        const size_t slash = beside.find_last_of("\\/");

        if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) {
            return;
        }

        beside.replace(dot, std::string::npos, ".phys");
        std::string missing;

        if (!Retail::ReadArchiveFile(beside.c_str(), bytes, missing) || bytes.empty()) {
            return;
        }

        from = beside;
    }

    auto data = std::make_shared<M2Physics::Data>();

    if (!M2Physics::Parse(bytes.data(), bytes.size(), *data, error)) {
        SXC::Log("physics: %s: %s isn't readable: %s", this->m_fileName, from.c_str(), error.c_str());
        return;
    }

    std::vector<uint32_t> flags(this->m_data->m_bones.m_count);

    for (uint32_t i = 0; i < this->m_data->m_bones.m_count; i++) {
        flags[i] = this->m_data->m_bones[i].m_flags;
    }

    std::string notes;

    if (!M2Physics::Check(*data, flags, error, notes)) {
        SXC::Log("physics: %s: %s doesn't fit the model: %s", this->m_fileName, from.c_str(), error.c_str());
        return;
    }

    SXC::Log("physics: %s (%s): %s%s%s", this->m_fileName, from.c_str(), M2Physics::Summary(*data).c_str(),
        notes.empty() ? "" : "; ", notes.c_str());
    this->m_sxcPhysics = std::move(data);
#endif
}

// FlashWOW (native M2 reading, phase 2): a retail model file as it is (MD21; Retail::LocalSource serves it so with [Models]
// NativeM2). Its chunks are read (Retail::ReadNativeModel: SFID, TXID, AFID, EXP2, EDGF, DBOC, PFDC / PFID), its MD20
// payload, with the transitional fixes, replaces the file as m_data, and a copy stays as it is for the skins and
// animations. Nothing happens for any other file; false (logged) when it can't be read.
int32_t CM2Shared::SxcReadNative() {
    this->m_sxcNative.reset();
#if defined(WOWDECOMP_RETAIL_MODELS)
    // Done on the reader thread when it read the file (SxcNativeThreadWork), else here.
    std::shared_ptr<SxcNativeWork> prepared = std::move(this->m_sxcPrepared);
    SxcNativeWork here;
    SxcNativeWork* work = prepared && prepared->done ? prepared.get() : &here;

    if (work == &here) {
        SxcPrepareNative(this->m_fileName, reinterpret_cast<const uint8_t*>(this->m_data), this->m_fileSize, here);
    }

    for (const auto& line : work->log) {
        M2Log("%s", line.c_str());
    }

    if (!work->native) {
        return 1;
    }

    if (!work->ok) {
        return 0;
    }

    SIMD::FreeA16(this->m_data);
    this->m_data = reinterpret_cast<M2Data*>(work->data);
    this->m_fileSize = work->size;
    work->data = nullptr;
    this->m_sxcNative = std::move(work->model);
#endif
    return 1;
}

// FlashWOW (native M2 reading): the reader thread, right after it read the file (CAsyncObject::m_sxcThreadWork, set by
// Load). Only the read bytes and the work's own state are used: a cancelled load's model may be gone already.
void CM2Shared::SxcNativeThreadWork(CAsyncObject* object) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    auto* work = static_cast<SxcNativeWork*>(object->m_sxcWork);

    if (!work || work->done) {
        return;
    }

    SxcPrepareNative(work->fileName.c_str(), static_cast<const uint8_t*>(object->m_buffer), object->m_size, *work);
#else
    (void)object;
#endif
}

// FlashWOW (native M2 reading, phase 2): a retail model file as it is (MD21; Retail::LocalSource serves it so with [Models]
// NativeM2). Its chunks are read (Retail::ReadNativeModel: SFID, TXID, AFID, EXP2, EDGF, DBOC, PFDC / PFID), its MD20
// payload, with the transitional fixes, becomes `work.data` (16-aligned, for m_data), and a copy stays as it is for the
// skins and animations (`work.model`). Nothing for any other file (`work.native` false); `work.ok` false when it can't be
// read. Runs on the reader thread or the main thread: what it has to say goes to `work.log`, written by SxcReadNative.
void CM2Shared::SxcPrepareNative(const char* fileName, const uint8_t* raw, uint32_t fileSize, SxcNativeWork& work) {
    work.done = true;
    work.native = false;
    work.ok = false;
#if defined(WOWDECOMP_RETAIL_MODELS)
    uint32_t magic = 0;

    if (fileSize >= 8) {
        memcpy(&magic, raw, 4);
    }

    if (magic != 0x3132444D) {   // "MD21"
        return;
    }

    work.native = true;
    // SXC: profiler rows (main thread only: nothing on the reader thread, or while the profiler is off)
    static const int s_rowRead = SXC::Profiler::Register("loading: native M2s read", SXC::Profiler::kCpuOnly);
    static const int s_rowFetch = SXC::Profiler::Register("loading: native skeletons fetched", SXC::Profiler::kCpuOnly);
    static const int s_rowMerge = SXC::Profiler::Register("loading: native skeletons combined", SXC::Profiler::kCpuOnly);
    static const int s_rowEvents = SXC::Profiler::Register("loading: native inherited events", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRead(s_rowRead);

    auto native = std::make_shared<SxcNativeModel>();
    std::string error;

    // FlashWOW (native M2 reading, characters): a model with a .skel reads it too, and its parents' (SKPD): the files as they
    // are (LocalSource::SkeletonChain), combined here into the one skeleton the model animates with, from the top down: each
    // child keeps its own bones and sequences and takes the rest from its parent (Retail::MergeSkeleton).
    Retail::ModelFiles inspected;
    std::vector<Retail::LocalSource::SkeletonFile> chain;
    std::vector<uint8_t> skeleton, parentSkeleton;

    // In place: its small chunks alone, not a copy of the whole file.
    if (!Retail::InspectModel(raw, fileSize, inspected, error)) {
        work.Log("Retail model can't be read natively: %s: %s", fileName, error.c_str());
        return;
    }

    if (inspected.skeleton) {
        {
            SXC::Profiler::Scope sxcFetch(s_rowFetch);

            if (!Retail::Source().SkeletonChain(fileName, inspected.skeleton, chain, error)) {
                work.Log("Retail model can't be read natively: %s: its skeleton: %s", fileName, error.c_str());
                return;
            }
        }

        SXC::Profiler::Scope sxcMerge(s_rowMerge);
        skeleton = std::move(chain.back().bytes);

        for (size_t i = chain.size() - 1; i-- > 0;) {
            std::vector<uint8_t> combined;

            if (!Retail::MergeSkeleton(chain[i].bytes, skeleton, combined, error)) {
                work.Log("Retail model can't be read natively: %s: skeleton %u on its parent %u: %s", fileName, chain[i].id,
                    chain[i + 1].id, error.c_str());
                return;
            }

            if (i == 0) {
                parentSkeleton = std::move(skeleton);   // the parent's own, combined: its model's events go with it
            }

            skeleton = std::move(combined);
        }
    }

    if (!Retail::ReadNativeModel(raw, fileSize, native->body, native->files, native->modelFixes, error,
            inspected.skeleton ? &skeleton : nullptr)) {
        work.Log("Retail model can't be read natively: %s: %s", fileName, error.c_str());
        return;
    }

    // A skeleton with a parent (Void Elf on Blood Elf) inherits sequences whose events (sheathe, footsteps) only the parent
    // model lists: they come from the model beside the parent skeleton (Retail::InheritEvents), or weapons never move to
    // their sheaths.
    if (chain.size() > 1) {
        SXC::Profiler::Scope sxcEvents(s_rowEvents);
        std::vector<uint8_t> parentModel;
        std::string path;
        uint32_t filled = 0;

        if (Retail::Source().SkeletonModel(chain[1].id, parentModel, path, error) &&
            Retail::InheritEvents(native->body, parentModel, parentSkeleton, filled, error)) {
            work.Log("%s: %u inherited event timelines from %s", fileName, filled, path.c_str());
        } else {
            work.Log("%s: inherited events not added (%s): %s", fileName, path.empty() ? "parent skeleton has no path" : path.c_str(),
                error.c_str());
        }
    }

    if (native->body.size() > 0x7FFFFFFF) {
        work.Log("Retail model can't be read natively: %s: too large", fileName);
        return;
    }

    const uint32_t size = static_cast<uint32_t>(native->body.size());
    uint8_t* data = static_cast<uint8_t*>(SIMD::AllocA16(size, __FILE__, __LINE__));

    if (!data) {
        return;
    }

    memcpy(data, native->body.data(), size);
    work.data = data;
    work.size = size;
    work.model = std::move(native);
    work.ok = true;
#else
    (void)fileName;
    (void)raw;
    (void)fileSize;
#endif
}

void CM2Shared::SxcClampTextureCounts() {
    M2SkinProfile* skin = this->m_skinData;

    for (uint32_t i = 0; i < skin->m_batches.m_count; i++) {
        M2Batch& batch = skin->m_batches[i];

        if (Retail::IsRetailPacked(batch.m_shader)) {
            if (batch.m_textureCount > 4) {
                const Retail::RetailShader& entry = Retail::RetailPackedShader(batch.m_shader & Retail::kRetailIndexMask);
                const uint16_t stages = entry.vertex && !entry.unavailable ? entry.textures : entry.standInTextures;
                batch.m_textureCount = stages ? stages : 1;
            }
        } else if (batch.m_textureCount > 3) {
            batch.m_textureCount = 3;
        }
    }
}

void CM2Shared::SxcTagRetailShaders() {
    M2SkinProfile* skin = this->m_skinData;

    for (uint32_t i = 0; i < skin->m_batches.m_count; i++) {
        M2Batch& batch = skin->m_batches[i];
        const uint16_t index = batch.m_shader & 0x7FFF;

        // Retail::ValidateSkin (PrepareSkin, just before) refused any packed id past kRetailIndexMask.
        if ((batch.m_shader & 0x8000) && index <= Retail::kRetailIndexMask) {
            batch.m_shader = static_cast<uint16_t>(Retail::kRetailPackedTag | index);
        }
    }
}

void CM2Shared::SxcSkinInfluences() {
    M2SkinProfile* skin = this->m_skinData;

    for (uint32_t i = 0; i < skin->m_skinSections.m_count; i++) {
        M2SkinSection& section = skin->m_skinSections[i];

        if (section.m_boneInfluences) {
            continue;
        }

        uint16_t influences = 0;

        // Retail::ValidateSkin checked the ranges and indices (PrepareSkin, just before).
        for (uint32_t v = section.m_vertexStart; v < static_cast<uint32_t>(section.m_vertexStart) + section.m_vertexCount; v++) {
            const ubyte4& weights = this->m_data->m_vertices[skin->m_vertices[v]].m_weights;

            for (uint16_t k = influences; k < 4; k++) {
                if (weights.b[k]) {
                    influences = k + 1;
                }
            }
        }

        section.m_boneInfluences = influences;
    }
}

void CM2Shared::SxcComputeBounds() {
    this->m_sxcBoundsSet = false;

    if (!this->m_sxcNative || !this->m_data) {
        return;
    }

    constexpr uint16_t kLegacyAnimations = 506;
    CAaBox box(C3Vector(FLT_MAX, FLT_MAX, FLT_MAX), C3Vector(-FLT_MAX, -FLT_MAX, -FLT_MAX));
    bool any = false;

    for (uint32_t i = 0; i < this->m_data->m_sequences.m_count; i++) {
        const M2Sequence& sequence = this->m_data->m_sequences[i];

        if (sequence.m_id >= kLegacyAnimations) {
            continue;
        }

        box |= sequence.m_bounds.m_extent;
        any = true;
    }

    if (!any || box.b.x > box.t.x || box.b.y > box.t.y || box.b.z > box.t.z) {
        return;
    }

    const float dx = box.t.x - box.b.x, dy = box.t.y - box.b.y, dz = box.t.z - box.b.z;
    this->m_sxcBounds.m_extent = box;
    this->m_sxcBounds.m_radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
    this->m_sxcBoundsSet = true;
}

bool CM2Shared::SxcBatchFlat(uint32_t batch) {
    if (!this->m_skinData || !this->m_data || batch >= this->m_skinData->m_batches.m_count) {
        return false;
    }

    if (this->m_sxcFlatSkin != this->m_skinData) {
        this->m_sxcFlatBatches.assign(this->m_skinData->m_batches.m_count, 0);
        this->m_sxcFlatSkin = this->m_skinData;
    }

    uint8_t& known = this->m_sxcFlatBatches[batch];

    if (known) {
        return known == 2;
    }

    known = 1;
    const M2SkinProfile* skin = this->m_skinData;
    const uint16_t sectionIndex = skin->m_batches[batch].m_skinSectionIndex;

    if (sectionIndex >= skin->m_skinSections.m_count) {
        return false;
    }

    const M2SkinSection& section = skin->m_skinSections[sectionIndex];
    float lo[3] = { 1e9f, 1e9f, 1e9f }, hi[3] = { -1e9f, -1e9f, -1e9f };

    for (uint32_t k = section.m_vertexStart; k < static_cast<uint32_t>(section.m_vertexStart) + section.m_vertexCount; k++) {
        if (k >= skin->m_vertices.m_count || skin->m_vertices[k] >= this->m_data->m_vertices.m_count) {
            return false;
        }

        const C3Vector& p = this->m_data->m_vertices[skin->m_vertices[k]].m_position;
        const float v[3] = { p.x, p.y, p.z };

        for (int a = 0; a < 3; a++) {
            lo[a] = v[a] < lo[a] ? v[a] : lo[a];
            hi[a] = v[a] > hi[a] ? v[a] : hi[a];
        }
    }

    const float width = (hi[0] - lo[0]) > (hi[1] - lo[1]) ? (hi[0] - lo[0]) : (hi[1] - lo[1]);
    const float height = hi[2] - lo[2];

    // And at the model's feet (within half a yard): a flat ring up in the air stays a mesh.
    if (section.m_vertexCount < 4 || width < 1.0f || height > 0.1f || height > width * 0.05f || lo[2] < -0.5f || hi[2] > 0.5f) {
        return false;
    }

    // And its UVs a plane's in x and y: the projection works its UV mapping out from the section's first three vertices
    // (CM2Model::GetRegionBounds), so every other vertex must land where that mapping puts it, within a hundredth of the
    // texture. (Thunder Blast's cracks, a quad, do; its cast's wavy disc doesn't, and stays a mesh.)
    const M2Vertex* v[3];

    for (uint32_t k = 0; k < 3; k++) {
        v[k] = &this->m_data->m_vertices[skin->m_vertices[section.m_vertexStart + k]];
    }

    const float ax = v[1]->m_position.x - v[0]->m_position.x, ay = v[1]->m_position.y - v[0]->m_position.y;
    const float bx = v[2]->m_position.x - v[0]->m_position.x, by = v[2]->m_position.y - v[0]->m_position.y;
    const float det = ax * by - ay * bx;

    if (std::fabs(det) < 1e-4f * width * width) {
        return false;
    }

    for (uint32_t k = section.m_vertexStart; k < static_cast<uint32_t>(section.m_vertexStart) + section.m_vertexCount; k++) {
        const M2Vertex& w = this->m_data->m_vertices[skin->m_vertices[k]];
        const float px = w.m_position.x - v[0]->m_position.x, py = w.m_position.y - v[0]->m_position.y;
        const float s = (px * by - py * bx) / det, t = (ax * py - ay * px) / det;   // w = v0 + s (v1 - v0) + t (v2 - v0)

        for (int c = 0; c < 2; c++) {
            const float uv0 = c ? v[0]->m_texcoord[0].y : v[0]->m_texcoord[0].x;
            const float uv1 = c ? v[1]->m_texcoord[0].y : v[1]->m_texcoord[0].x;
            const float uv2 = c ? v[2]->m_texcoord[0].y : v[2]->m_texcoord[0].x;
            const float uv = c ? w.m_texcoord[0].y : w.m_texcoord[0].x;

            if (std::fabs(uv0 + s * (uv1 - uv0) + t * (uv2 - uv0) - uv) > 0.01f) {
                return false;
            }
        }
    }

    known = 2;
    return true;
}

uint32_t CM2Shared::SxcTransitionalFixes() const {
#if defined(WOWDECOMP_RETAIL_MODELS)
    if (this->m_sxcNative) {
        return this->m_sxcNative->modelFixes | this->m_sxcNative->skinFixes;
    }
#endif
    return 0;
}

std::string CM2Shared::SxcTextureName(uint32_t texture) const {
#if defined(WOWDECOMP_RETAIL_MODELS)
    if (this->m_sxcNative && this->m_data && texture < this->m_data->m_textures.m_count) {
        const std::vector<uint32_t>& ids = this->m_sxcNative->files.textures;

        if (texture < ids.size() && ids[texture]) {
            return Retail::FileName(ids[texture], ".blp");
        }

        const M2Array<char>& name = this->m_data->m_textures[texture].m_filename;

        if (name.m_count > 1) {
            return std::string(Retail::SourcePrefix()) + std::string(name.Data(), name.m_count - 1);
        }
    }
#endif
    (void)texture;
    return std::string();
}

// FlashWOW (native M2 reading): the engine's emitter and camera records are retail's (M2Data.h). A 3.3.5 (v264) model's,
// still unrelocated (its offsets from the file's start), get moved into new arrays past the file's end in retail's
// layout:
//   - each 476-byte emitter becomes 492: the same fields, then retail's 16 bytes of multi-texture scroll, zeroed; 0x2C /
//     0x2D, 3.3.5's particleType / headOrTail (its emitter never read them), are zeroed too, being retail's UV scales.
//   - each 100-byte camera becomes 116: the constant field of view at 0x04 drops out (everything after moves down
//     four) and becomes the track at 0x60, one key at time 0 for each sequence kept in the file (an empty list for one
//     kept in an .anim file, which the camera never had keys in).
// False when either array doesn't fit the file. Nothing happens for other versions, or without emitters and cameras.
int32_t CM2Shared::SxcUpgradeLegacyRecords() {
    if (this->m_fileSize < sizeof(M2Data) || this->m_data->m_magic != 0x3032444D || this->m_data->m_version != 0x108) {
        return 1;
    }

    const uint8_t* old = reinterpret_cast<const uint8_t*>(this->m_data);
    const uint32_t size = this->m_fileSize;
    const uint32_t particles = this->m_data->m_particles.m_count, particleAt = this->m_data->m_particles.m_offset;
    const uint32_t cameras = this->m_data->m_cameras.m_count, cameraAt = this->m_data->m_cameras.m_offset;
    const uint32_t sequences = this->m_data->m_sequences.m_count, sequenceAt = this->m_data->m_sequences.m_offset;
    constexpr uint32_t kOldParticle = 476, kOldCamera = 100;

    if (!particles && !cameras) {
        return 1;
    }

    auto fits = [size](uint64_t at, uint64_t count, uint64_t stride) { return at <= size && count * stride <= size - at; };

    if ((particles && !fits(particleAt, particles, kOldParticle)) || (cameras && !fits(cameraAt, cameras, kOldCamera))
        || (cameras && !fits(sequenceAt, sequences, sizeof(M2Sequence)))) {
        return 0;
    }

    auto inFile = [&](uint32_t s) { return (reinterpret_cast<const M2Sequence*>(old + sequenceAt)[s].m_flags & 0x20) != 0; };
    uint32_t kept = 0;

    for (uint32_t s = 0; cameras && s < sequences; s++) {
        kept += inFile(s) ? 1 : 0;
    }

    // Past the file: the emitters, the cameras, then per camera its lists (times, keys) and the keys of the kept sequences.
    const uint32_t start = (size + 15) & ~15u;
    const uint32_t perCamera = sequences * 16 + kept * (4 + sizeof(M2SplineKey<float>));
    const uint64_t total = uint64_t(start) + uint64_t(particles) * sizeof(M2Particle) + uint64_t(cameras) * (sizeof(M2Camera) + perCamera);

    if (total > 0x7FFFFFFF) {
        return 0;
    }

    uint8_t* data = static_cast<uint8_t*>(SIMD::AllocA16(static_cast<uint32_t>(total), __FILE__, __LINE__));

    if (!data) {
        return 0;
    }

    memcpy(data, old, size);
    memset(data + size, 0, static_cast<size_t>(total) - size);
    uint32_t at = start;
    M2Data* header = reinterpret_cast<M2Data*>(data);

    if (particles) {
        header->m_particles.m_offset = at;

        for (uint32_t i = 0; i < particles; i++, at += sizeof(M2Particle)) {
            memcpy(data + at, old + particleAt + size_t(i) * kOldParticle, kOldParticle);
            data[at + 0x2C] = data[at + 0x2D] = 0;
        }
    }

    if (cameras) {
        header->m_cameras.m_offset = at;
        uint32_t lists = at + cameras * sizeof(M2Camera);

        for (uint32_t i = 0; i < cameras; i++, at += sizeof(M2Camera)) {
            const uint8_t* from = old + cameraAt + size_t(i) * kOldCamera;
            float fov;
            memcpy(data + at, from, 4);                     // type
            memcpy(&fov, from + 4, 4);
            memcpy(data + at + 4, from + 8, kOldCamera - 8);  // far, near, the tracks and bases: each four lower

            M2Camera* camera = reinterpret_cast<M2Camera*>(data + at);
            M2Track<M2SplineKey<float> >& track = camera->m_fieldOfView;
            track.m_trackType = static_cast<M2TRACKTYPE>(0);
            track.m_loopIndex = 0xFFFF;
            track.m_sequenceTimes.m_count = sequences;
            track.m_sequenceTimes.m_offset = lists;
            track.m_sequenceKeys.m_count = sequences;
            track.m_sequenceKeys.m_offset = lists + sequences * 8;
            uint32_t keys = lists + sequences * 16;

            for (uint32_t s = 0; s < sequences; s++) {
                if (!inFile(s)) {
                    continue;                               // an empty list: zeroed above
                }

                uint32_t* times = reinterpret_cast<uint32_t*>(data + lists + size_t(s) * 8);
                uint32_t* values = reinterpret_cast<uint32_t*>(data + lists + sequences * 8 + size_t(s) * 8);
                times[0] = 1;
                times[1] = keys;                            // one time, 0 (zeroed above)
                values[0] = 1;
                values[1] = keys + 4;
                M2SplineKey<float>* key = reinterpret_cast<M2SplineKey<float>*>(data + keys + 4);
                key->m_value = fov;
                keys += 4 + sizeof(M2SplineKey<float>);
            }

            lists = keys;
        }
    }

    SIMD::FreeA16(this->m_data);
    this->m_data = header;
    this->m_fileSize = static_cast<uint32_t>(total);
    return 1;
}

// INLINED
int32_t CM2Shared::FinishLoading() {
    WXL_POINT_5(this); // wxl.point
    // SXC: a profiler row (main thread only; nothing while the profiler is off)
    static const int s_row = SXC::Profiler::Register("loading: models (M2s created, finished)", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRow(s_row);
    if (this->m_flags & 1) {
        return 1;
    }

    if (!this->SxcReadNative()) {
        return 0;
    }

    if (!this->SxcUpgradeLegacyRecords()) {
        M2Log("Corrupt model data: %s (its particle emitter or camera arrays don't fit the file)", this->m_fileName);
        return 0;
    }

    if (!M2Init(reinterpret_cast<uint8_t*>(this->m_data), this->m_fileSize, *this->m_data)) {
        M2Log("Corrupt model data: %s", this->m_fileName);
        return 0;
    }

    this->m_data->m_flags &= ~0x60u;

    if (!this->Initialize()) {
        M2Log("Failed to initialize model: %s", this->m_fileName);
        return 0;
    }

    uint32_t count = 0;

    for (uint32_t i = 0; i < this->m_data->m_sequences.m_count; i++) {
        if (!(this->m_data->m_sequences[i].m_flags & 0x20)) {
            count++;
        }
    }

    this->m_lowPrioritySequenceBuffers = static_cast<uint8_t**>(SMemAlloc(sizeof(uint8_t*) * count, __FILE__, __LINE__, 8));
    this->m_lowPrioritySequenceCapacity = count;
    this->m_flags |= 1;
    this->m_lowPrioritySequenceCount = 0;

    return 1;
}

// VERIFY: 77f453a0 manual
// OFFSET: 0x0083D340
void CM2Shared::LoadSucceededCallback(void* param) {
    if (wxl::seam::Listening(WXL_EV_ModelLoad)) {
        wxl::seam::M2Shared::LoadSucceededCallback::Before(param);
    }

    CM2Shared* shared = static_cast<CM2Shared*>(param);
#if defined(WOWDECOMP_RETAIL_MODELS)
    // FlashWOW: the native read done on the reader thread (SxcNativeThreadWork) goes with the model. Not when a mod listens
    // above: it may change the file's bytes first, and then the read is done again, here (SxcReadNative).
    if (shared->m_asyncObject->m_sxcWork && !wxl::seam::Listening(WXL_EV_ModelLoad)) {
        shared->m_sxcPrepared.reset(static_cast<SxcNativeWork*>(shared->m_asyncObject->m_sxcWork));
        shared->m_asyncObject->m_sxcWork = nullptr;
    }
#endif
    AsyncFileReadDestroyObject(shared->m_asyncObject);
    shared->m_asyncObject = nullptr;
    shared->FinishLoading();
}

// INLINED
CM2SequenceLoad::CM2SequenceLoad() {
    this->m_asyncObject = nullptr;
    this->m_shared = nullptr;
    this->m_sequenceIndex = 0;
    this->m_sequenceBufferIndex = 0;
}

// VERIFY: c0e38fed manual
// OFFSET: 0x0083D370
CM2SequenceLoad::~CM2SequenceLoad() {
    this->m_playbacks.Clear();

    if (this->m_asyncObject) {
        AsyncFileReadDestroyObject(this->m_asyncObject);
    }
}

// VERIFY: bacb8d39 manual
// OFFSET: 0x0083D410
int32_t CM2Shared::Load(SFileImpl* file, int32_t flags, CAaBox* boundingBox) {
    this->m_flags = (this->m_flags & ~4u) | (flags ? 4 : 0);
    this->m_fileSize = SFileGetFileSize(file, nullptr);
    this->m_data = static_cast<M2Data*>(SIMD::AllocA16(this->m_fileSize, __FILE__, __LINE__));

    if (!this->m_data) {
        return 0;
    }

    if (boundingBox) {
        this->m_boundingBox = *boundingBox;
    }

    this->m_asyncObject = AsyncFileReadAllocObject();

    if (!this->m_asyncObject) {
        return 0;
    }

    this->m_asyncObject->m_file = file;
    this->m_asyncObject->m_buffer = this->m_data;
    this->m_asyncObject->m_size = this->m_fileSize;
    this->m_asyncObject->m_userArg = this;
    this->m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(&CM2Shared::LoadSucceededCallback);
    this->m_asyncObject->m_userPostUnloadCallback = reinterpret_cast<void*>(&CM2Shared::LoadFailedCallback);
    this->m_asyncObject->m_isRead = 0;
    this->m_asyncObject->m_isProcessed = 0;
#if defined(WOWDECOMP_RETAIL_MODELS)
    // FlashWOW (native M2 reading): a retail model's native read is done on the reader thread, right after the file is read
    // (SxcNativeThreadWork). By its name, taken now (the cache names a model before it loads): the model may be gone by then.
    if (Retail::NativeModels() && SxcBackgroundNative()) {
        auto* work = new SxcNativeWork();
        work->fileName = this->m_fileName;
        this->m_asyncObject->m_sxcWork = work;
        this->m_asyncObject->m_sxcWorkFree = [](void* state) { delete static_cast<SxcNativeWork*>(state); };
        this->m_asyncObject->m_sxcThreadWork = &CM2Shared::SxcNativeThreadWork;
    }
#endif
    AsyncFileReadObject(this->m_asyncObject, 0);

    return 1;
}

// VERIFY: 33be3357 manual
// OFFSET: 0x0083D510
void CM2Shared::CancelAllDeferredSequences() {
    for (CM2SequenceLoad* load = this->m_sequenceLoads.Head(); !this->m_sequenceLoads.IsEnd(load); load = this->m_sequenceLoads.RawNext(load)) {
        if (load->m_asyncObject) {
#if defined(WOWDECOMP_ARCH_64)
            if (!AsyncFile::Cancel(load->m_asyncObject, AsyncFileReadFreeNear)) {
#else
            if (!AsyncFile::Cancel(load->m_asyncObject, AsyncFileReadFreeA16)) {
#endif
                this->m_lowPrioritySequenceBuffers[load->m_sequenceBufferIndex] = nullptr;
            }

            load->m_asyncObject = nullptr;
        }
    }

    if (this->m_flags & 0x10) {
        this->m_flags |= 0x20;
    } else {
        this->m_sequenceLoads.Clear();
    }
}

// VERIFY: 7f65a462 manual
// OFFSET: 0x0083D5B0
CM2Shared::~CM2Shared() {
    this->CancelAllDeferredSequences();

    int32_t pending = 0;

    if (this->m_asyncObject) {
        pending = !AsyncFile::Cancel(this->m_asyncObject, AsyncFileReadFreeA16);
    }

    if (this->m_cache) {
        if (this->m_previous) {
            *this->m_previous = this->m_next;
        }

        if (this->m_next) {
            this->m_next->m_previous = this->m_previous;
        }

        this->m_previous = nullptr;
        this->m_next = nullptr;
        this->m_updateLink.Unlink();
    }

    if (this->m_textures) {
        for (uint32_t i = 0; i < this->m_data->m_textures.m_count; i++) {
            if (this->m_textures[i]) {
                HandleClose(reinterpret_cast<HOBJECT>(this->m_textures[i]));
            }
        }

        SMemFree(this->m_textures, __FILE__, __LINE__, 0);
    }

    this->DestroyBuffers();

    if (this->m_skinSections) {
        SMemFree(this->m_skinSections, __FILE__, __LINE__, 0);
    }

    if (this->m_skinData) {
        if (pending) {
            pending = 0;
        } else {
            SIMD::FreeA16(this->m_skinData);
        }
    }

    if (this->m_lowPrioritySequenceCapacity) {
        for (uint32_t i = 0; i < this->m_lowPrioritySequenceCount; i++) {
#if defined(WOWDECOMP_ARCH_64)
            OsFreeNear(this->m_lowPrioritySequenceBuffers[i]);
#else
            SIMD::FreeA16(this->m_lowPrioritySequenceBuffers[i]);
#endif
        }

        SMemFree(this->m_lowPrioritySequenceBuffers, __FILE__, __LINE__, 0);
        this->m_lowPrioritySequenceBuffers = nullptr;
        this->m_lowPrioritySequenceCapacity = 0;
    }

    if (this->m_flags & 8) {
#if defined(WOWDECOMP_ARCH_64)
        OsFreeNear(this->m_data->m_vertices.Data());
#else
        delete[] this->m_data->m_vertices.Data();
#endif
    }

#if !defined(WOWDECOMP_ARCH_64)
    if (this->m_flags & 1) {
        if (this->m_data->m_flags & 0x20) {
            SMemFree(this->m_data->m_textureCombos.Data(), __FILE__, __LINE__, 0);
        }

        if (this->m_data->m_flags & 0x40) {
            SMemFree(this->m_data->m_textureTransformCombos.Data(), __FILE__, __LINE__, 0);
        }
    }
#endif

    if (!pending) {
        SIMD::FreeA16(this->m_data);
    }

#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: unpublish a Retail model's skin/anim names once the last user is gone.
    Retail::Source().ReleaseModel(this->m_fileName);
#endif
}

// VERIFY: aeff737a manual
// OFFSET: 0x0083D840
void CM2Shared::LowPrioritySequenceLoadedCallback(void* param) {
    CM2SequenceLoad* load = static_cast<CM2SequenceLoad*>(param);
    CM2Shared* shared = load->m_shared;

    shared->m_flags |= 0x10;
    shared->FinishLoadingLowPrioritySequence(load->m_sequenceIndex, load->m_asyncObject);

    CM2SequencePlayBack* playback = load->m_playbacks.Head();

    while (!load->m_playbacks.IsEnd(playback)) {
        CM2SequencePlayBack* next = load->m_playbacks.RawNext(playback);

        if (playback->m_flags & 8) {
            load->m_playbacks.DeleteNode(playback);
            playback = next;
            continue;
        }

        CM2Model* model = playback->m_model;

        if (model->OnSequenceInterrupted(shared->m_data->m_bones[playback->m_boneIndex].m_boneId, playback->m_boneIndex)) {
            uint16_t boneIndex = playback->m_boneIndex;
            M2ModelBone* bone = &model->m_bones[boneIndex];

            if (playback->m_flags & 2) {
                M2Sequence* sequence = &shared->m_data->m_sequences[load->m_sequenceIndex];
                bone->m_sequenceId = sequence->m_id;
                bone->m_variationIndex = sequence->m_variationIndex;
                model->SetPrimaryBoneSequence(load->m_sequenceIndex, playback->m_boneIndex, playback->m_fallback, playback->m_time, playback->m_speed, playback->m_flags & 1);
                bone->m_sequence.m_pickRandomVariation = playback->m_flags & 4;
            } else {
                model->SetSecondaryBoneSequence(load->m_sequenceIndex, boneIndex, playback->m_fallback, playback->m_time, playback->m_speed);
                bone->m_secondarySequence.m_pickRandomVariation = playback->m_flags & 4;
            }

            playback->m_model = nullptr;
        }

        playback = next;
    }

    if (shared->m_flags & 0x20) {
        shared->m_sequenceLoads.Clear();
        shared->m_flags &= ~0x30u;
    } else {
        load->~CM2SequenceLoad();
        SMemFree(load, typeid(CM2SequenceLoad).raw_name(), SLOG_OBJECT, 0);
        shared->m_flags &= ~0x10u;
    }
}

// VERIFY: 8862ce16 auto
// OFFSET: 0x0083D9F0
void CM2Shared::LowPrioritySequenceFailedCallback(void* param) {
    CM2SequenceLoad* load = static_cast<CM2SequenceLoad*>(param);
    load->~CM2SequenceLoad();
    SMemFree(load, typeid(CM2SequenceLoad).raw_name(), SLOG_OBJECT, 0);
}

// VERIFY: 0ec0803c manual
// OFFSET: 0x0083DA10
CM2SequenceLoad* CM2Shared::LoadLowPrioritySequence(uint16_t sequenceIndex) {
    M2Sequence* sequence = &this->m_data->m_sequences[sequenceIndex];
    CM2SequenceLoad* load = this->m_sequenceLoads.NewNode(2, 0, 0);

    if (!load) {
        return nullptr;
    }

    load->m_sequenceIndex = sequenceIndex;
    load->m_shared = this;

    M2Sequence* source = sequence;

    while (source->m_flags & 0x40) {
        source = &this->m_data->m_sequences[source->m_aliasNext];
    }

    char fileName[260];
    MakeAnimFileName(this->m_fileName, source->m_id, source->m_variationIndex, fileName);
#if defined(WOWDECOMP_RETAIL_MODELS)
    // FlashWOW (native M2 reading): a natively read model's animations by their FileDataIDs (AFID).
    if (this->m_sxcNative) {
        for (const Retail::AnimationFile& anim : this->m_sxcNative->files.animations) {
            if (anim.fileId && anim.id == source->m_id && anim.variation == source->m_variationIndex) {
                snprintf(fileName, sizeof(fileName), "%s", Retail::FileName(anim.fileId, ".anim").c_str());
                break;
            }
        }
    }
#endif

    SFileImpl* file;

    if (!SFile::OpenEx(nullptr, fileName, (this->m_flags & 4) >> 2, &file)) {
        M2Log("Model2: File not found: %s\n", fileName);
        this->m_sequenceLoads.DeleteNode(load);
        return nullptr;
    }

    uint32_t size = SFileGetFileSize(file, nullptr);
#if defined(WOWDECOMP_ARCH_64)
    uint8_t* buffer = static_cast<uint8_t*>(OsAllocNear(this->m_data, size));
#else
    uint8_t* buffer = static_cast<uint8_t*>(SIMD::AllocA16(size, __FILE__, __LINE__));
#endif

    if (!buffer) {
        this->m_sequenceLoads.DeleteNode(load);
        SFileCloseFile(file);
        return nullptr;
    }

    load->m_asyncObject = AsyncFileReadAllocObject();

    if (!load->m_asyncObject) {
        SFileCloseFile(file);
#if defined(WOWDECOMP_ARCH_64)
        OsFreeNear(buffer);
#else
        SIMD::FreeA16(buffer);
#endif
        this->m_sequenceLoads.DeleteNode(load);
        return nullptr;
    }

    load->m_sequenceBufferIndex = static_cast<uint16_t>(this->m_lowPrioritySequenceCount);
    this->m_lowPrioritySequenceBuffers[this->m_lowPrioritySequenceCount++] = buffer;

    sequence->m_flags |= 0x10;

#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: an alias ring that never returns to the sequence (a malformed or mis-merged
    // model) would spin forever; one pass over the sequences is the most a ring can hold.
    uint32_t ringSteps = 0;
    for (uint16_t i = sequence->m_aliasNext; i != sequenceIndex && i < this->m_data->m_sequences.m_count &&
         ringSteps++ < this->m_data->m_sequences.m_count; i = this->m_data->m_sequences[i].m_aliasNext) {
#else
    for (uint16_t i = sequence->m_aliasNext; i != sequenceIndex; i = this->m_data->m_sequences[i].m_aliasNext) {
#endif
        this->m_data->m_sequences[i].m_flags |= 0x10;
    }

    load->m_asyncObject->m_file = file;
    load->m_asyncObject->m_buffer = buffer;
    load->m_asyncObject->m_size = size;
    load->m_asyncObject->m_userArg = load;
    load->m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(&CM2Shared::LowPrioritySequenceLoadedCallback);
    load->m_asyncObject->m_userPostUnloadCallback = reinterpret_cast<void*>(&CM2Shared::LowPrioritySequenceFailedCallback);
    load->m_asyncObject->m_isRead = 0;
    load->m_asyncObject->m_isProcessed = 0;
    load->m_asyncObject->m_priority = 125;
    AsyncFileReadObject(load->m_asyncObject, 0);

    return load;
}

// VERIFY: 554f14ce auto
// OFFSET: 0x0083DC90
void CM2Shared::Release() {
    if (this->m_refCount-- != 1) {
        return;
    }

    if (this->m_cache && this->m_previous) {
        this->m_freeTime = OsGetAsyncTimeMs();
        this->m_freePrev = this->m_cache->m_freeListTail;
        this->m_freeNext = nullptr;
        *this->m_cache->m_freeListTail = this;
        this->m_cache->m_freeListTail = &this->m_freeNext;
    } else {
        delete this;
    }
}

// VERIFY: e4a58b26 manual
// OFFSET: 0x0083DCF0
void M2HeapSort(int32_t (*compare)(uint32_t, uint32_t, const void*), uint32_t* array, uint32_t count, const void* param) {
    if (count <= 1) {
        return;
    }

    for (uint32_t i = count >> 1; i;) {
        i--;

        uint32_t value = array[i];
        uint32_t parent = i;

        for (uint32_t child = 2 * i + 1; child < count; child = 2 * child + 1) {
            uint32_t childValue = array[child];

            if (child + 1 < count && compare(array[child + 1], array[child], param) > 0) {
                child++;
                childValue = array[child];
            }

            if (compare(childValue, value, param) <= 0) {
                break;
            }

            array[parent] = array[child];
            parent = child;
        }

        array[parent] = value;
    }

    for (uint32_t i = count - 1; i; i--) {
        uint32_t value = array[i];
        array[i] = array[0];

        uint32_t parent = 0;

        for (uint32_t child = 1; child < i; child = 2 * child + 1) {
            uint32_t childValue = array[child];

            if (child + 1 < i && compare(array[child + 1], array[child], param) > 0) {
                child++;
                childValue = array[child];
            }

            if (compare(childValue, value, param) <= 0) {
                break;
            }

            array[parent] = array[child];
            parent = child;
        }

        array[parent] = value;
    }
}
