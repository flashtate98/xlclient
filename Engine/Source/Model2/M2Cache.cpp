#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include "Engine/Source/Model2/M2Log.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Base/ObjectAlloc.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Os/Processor.h"
#include "Engine/Source/Os/System.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Services/GfxSingletonManager.h"
#include "Engine/Source/Services/ModelBlob.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/Tempest/CRandom.h"
#include "WarcraftXL/Points.h"
#include "SXC/Profiler/Profiler.h"  // SXC: the frame profiler's loading rows
#include "SXC/Settings/Settings.h"  // FlashWOW: [Models] KeepUnusedSeconds, KeepUnusedMB
#include "SXC/Log.h"

// STATIC: 0x00D3FCE8
CM2ModelHeap* g_modelPool;

// STATIC: 0x00D3FCEC
uint32_t CM2Cache::s_processorFeatures;

// STATIC: 0x00D3FCF0
static CM2Cache s_cache;

// STATIC: 0x00DCE690
static float s_randomTable[128];

// Not in the original: SXC. Every shared model in the cache's hash (kb: physics-editor - an edit rebuilds the physics of
// the models it names). Main thread, outside the scene's animation.
void M2ForEachShared(void (*fn)(CM2Shared* shared, void* user), void* user) {
    for (uint32_t i = 0; i < sizeof(s_cache.m_shared) / sizeof(s_cache.m_shared[0]); i++) {
        for (CM2Shared* shared = s_cache.m_shared[i]; shared; shared = shared->m_next) {
            fn(shared, user);
        }
    }
}

// VERIFY: d79458b6 auto
// OFFSET: 0x0081BF50
void CM2Cache::ClearSharedHash() {
    for (uint32_t i = 0; i < sizeof(this->m_shared) / sizeof(this->m_shared[0]); i++) {
        CM2Shared* shared = this->m_shared[i];

        while (shared) {
            CM2Shared* next = shared->m_next;
            shared->m_previous = nullptr;
            shared->m_next = nullptr;
            shared = next;
        }

        this->m_shared[i] = nullptr;
    }
}

// VERIFY: de6dcef8 auto
// OFFSET: 0x0081BFA0
void CM2Cache::BeginThread(void (*func)(void*), void* param) {
    this->m_threadFunc = func;
    this->m_threadParam = param;
    this->m_threadStart.Set();
}

// VERIFY: b68bbc6f auto
// OFFSET: 0x0081BFD0
void CM2Cache::WaitThread() {
    this->m_threadDone.Wait(0xFFFFFFFF);
}

// VERIFY: 7d58516f manual
// OFFSET: 0x0081BFE0
uint32_t STORMAPI CM2Cache::ThreadProc(void* param) {
    CM2Cache* cache = static_cast<CM2Cache*>(param);

    PropSelectContext(cache->m_propContext);
    cache->m_flags |= 0x400;
    cache->m_threadStart.Wait(0xFFFFFFFF);

    while (!(cache->m_flags & 0x800)) {
        cache->m_threadFunc(cache->m_threadParam);
        cache->m_threadDone.Set();
        cache->m_threadStart.Wait(0xFFFFFFFF);
    }

    cache->m_flags &= ~0x400u;

    return 0;
}

// VERIFY: c0d77014 auto
// OFFSET: 0x0081C060
void M2SetGlobalOptFlags(uint32_t flags) {
    s_cache.m_flags |= flags & 0xE000;
}

// VERIFY: 01e775e8 manual
// OFFSET: 0x0081C080
CM2Scene* M2CreateScene() {
    return new (SMemAlloc(sizeof(CM2Scene), __FILE__, __LINE__, 0)) CM2Scene(&s_cache);
}

// VERIFY: 3f7a837f auto
// OFFSET: 0x0081C0B0
uint32_t M2GetCacheFlags() {
    return s_cache.m_flags;
}

// VERIFY: 40919c5c auto
// OFFSET: 0x0081C0C0
void M2SetCacheFlags(uint32_t flags) {
    s_cache.m_flags = flags;
}

// VERIFY: e915f95e manual
// OFFSET: 0x0081C0D0
int32_t CM2Cache::Initialize(uint32_t flags) {
    if (this->m_initialized) {
        M2Log("Model2: M2Initialize called more than once\n");
        return 1;
    }

    CM2Cache::s_processorFeatures = OsGetProcessorFeatures();

    if (OsGetNumberOfProcessors() > 1) {
        this->m_flags |= flags & 4;
    }

    if (this->m_flags & 4) {
        this->m_flags &= ~0xC00u;
        this->m_threadStart.Reset();
        this->m_threadDone.Reset();
        this->m_propContext = PropGetSelectedContext();
        SThread::Create(CM2Cache::ThreadProc, this, this->m_thread, const_cast<char*>("Model2"), 0);
    }

    if (flags & 8) {
        int32_t vertexTarget = g_theGxDevicePtr->Caps().m_shaderTargets[0];
        int32_t pixelTarget = g_theGxDevicePtr->Caps().m_shaderTargets[4];

        if (vertexTarget > 0 && pixelTarget > 0) {
            this->m_flags |= 8;
        }
    }

    if (!(this->m_flags & 8) && !(CM2Cache::s_processorFeatures & 4)) {
        this->m_flags |= 0x40;
    }

    if (g_theGxDevicePtr->Caps().m_colorWrite) {
        this->m_flags |= flags & 1;
    }

    if (g_theGxDevicePtr->Caps().m_maxClipPlanes) {
        uint32_t vertexTarget = g_theGxDevicePtr->Caps().m_shaderTargets[0];

        if (vertexTarget - 6 > 1) {
            this->m_flags |= flags & 2;
        } else if (!(this->m_flags & 8)) {
            this->m_flags |= flags & 2;
        }
    }

    this->m_flags |= flags & 0x1A0;

    uint32_t high = rand() << 16;
    CRndSeed seed(high | static_cast<uint16_t>(rand()));

    for (uint32_t i = 0; i < sizeof(s_randomTable) / sizeof(s_randomTable[0]); i++) {
        uint32_t bits = (CRandom::uint32_(seed) & 0x7FFFFF) | 0x3F800000;
        s_randomTable[i] = *reinterpret_cast<float*>(&bits) - 1.0f;
    }

    CParticleEmitter2::Init();
    this->m_initialized = 1;

    return 1;
}

// VERIFY: 7d576eb4 manual
// OFFSET: 0x0081C290
void CM2Cache::GarbageCollect(int32_t force) {
    uint32_t now = OsGetAsyncTimeMs();

    // FlashWOW: a model nobody uses stays loaded for [Models] KeepUnusedSeconds (stock: 10 s), so a bot walking
    // back into range doesn't load (and, for retail models, convert) it again; [Models] KeepUnusedMB caps what
    // the unused ones may hold (their files' sizes), the oldest freed first past it. The free list is in the
    // order models were let go, oldest first.
    static SXC::Settings::Int s_keepSeconds("Models", "KeepUnusedSeconds", 120, 10, 600,
        "Models: keep unused ones loaded (seconds; 10 is stock)",
        "A model no one in view uses stays loaded this long, so it needn't be loaded (or converted) again when "
        "something using it comes back into range. Longer uses more memory; see the cap below.");
    static SXC::Settings::Int s_keepMB("Models", "KeepUnusedMB", 512, 32, 4096,
        "Models: memory cap for unused ones (MB of model files)",
        "Past this, the unused models let go longest ago are freed first, however recent. Counts the models' "
        "files, not their textures.");
    const int32_t keepMs = s_keepSeconds.Get() * 1000;
    const uint64_t capBytes = static_cast<uint64_t>(s_keepMB.Get()) << 20;

    uint64_t total = 0;
    uint32_t count = 0;
    for (CM2Shared* shared = this->m_freeList; shared; shared = shared->m_freeNext) {
        total += shared->m_fileSize;
        count++;
    }

    while (this->m_freeList) {
        CM2Shared* shared = this->m_freeList;

        if (!force && static_cast<int32_t>(now - shared->m_freeTime) < keepMs && total <= capBytes) {
            break;
        }

        total -= shared->m_fileSize < total ? shared->m_fileSize : total;
        count--;
        this->m_freeList = shared->m_freeNext;

        if (shared->m_freeNext) {
            shared->m_freeNext->m_freePrev = &this->m_freeList;
        } else {
            this->m_freeListTail = &this->m_freeList;
        }

        shared->m_freePrev = nullptr;
        shared->m_freeNext = nullptr;
        delete shared;
    }

    // FlashWOW: every 5 minutes, what the unused models held at most, to size the cap.
    static uint32_t s_lastReport = now;
    static uint64_t s_peakBytes = 0;
    static uint32_t s_peakCount = 0;
    if (total > s_peakBytes) {
        s_peakBytes = total;
        s_peakCount = count;
    }
    if (now - s_lastReport >= 300000u) {
        if (s_peakBytes) {
            SXC::Log("models: unused ones kept: %u now (%.1f MB); the most in the last 5 min: %u (%.1f MB of %d MB allowed)",
                     count, total / 1048576.0, s_peakCount, s_peakBytes / 1048576.0, s_keepMB.Get());
        }
        s_lastReport = now;
        s_peakBytes = total;
        s_peakCount = count;
    }
}

// VERIFY: 370cb080 auto
// OFFSET: 0x0081C300
void CM2Cache::Destroy() {
    if (this->m_flags & 4) {
        this->m_flags |= 0x800;
        this->m_threadStart.Set();
        this->m_thread.Wait(0xFFFFFFFF);
    }

    while (this->m_freeList) {
        CM2Shared* shared = this->m_freeList;

        if (shared->m_freePrev) {
            *shared->m_freePrev = shared->m_freeNext;
        }

        if (shared->m_freeNext) {
            shared->m_freeNext->m_freePrev = shared->m_freePrev;
        } else {
            this->m_freeListTail = shared->m_freePrev;
        }

        shared->m_freePrev = nullptr;
        shared->m_freeNext = nullptr;
        delete shared;
    }

    this->ClearSharedHash();
    CParticleEmitter2::Destroy();
    this->m_initialized = 0;
}

// VERIFY: ac4bc72b manual
// OFFSET: 0x0081C390
CM2Shared* CM2Cache::CreateShared(const char* name, uint32_t flags) {
    WXL_POINT_1(this, name, flags); // wxl.point
    // SXC: a profiler row (main thread only; nothing while the profiler is off)
    static const int s_row = SXC::Profiler::Register("loading: models (M2s created, finished)", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRow(s_row);
    char path[260];
    SStrCopy(path, name, sizeof(path));
    SStrLower(path);

    char* ext = strrchr(path, '.');

    if (!(flags & 0x1000)) {
        if (!ext) {
            M2Log("Model2: Invalid file extension: %s\n", path);
            return nullptr;
        }

        if (!strcmp(ext, ".mdl") || !strcmp(ext, ".mdx")) {
            strcpy(ext, ".m2");
        } else if (strcmp(ext, ".m2")) {
            M2Log("Model2: Invalid file extension: %s\n", path);
            return nullptr;
        }
    }

    if (ext) {
        *ext = '\0';
    }

    CAaBox boundingBox;
    boundingBox.b = C3Vector();
    boundingBox.t = C3Vector();
    ModelBlobQuery(path, boundingBox.b, boundingBox.t);

    if (ext) {
        *ext = '.';
    }

    uint32_t fullPath = flags & 0x10;
    char* key;

    if (fullPath) {
        key = path;
    } else {
        key = ext;

        if (ext > path) {
            while (true) {
                if (*key == '\\' || *key == '/') {
                    key++;
                    break;
                }

                if (--key <= path) {
                    break;
                }
            }
        }
    }

    uint32_t hash = 0;

    for (const char* c = key; *c; c++) {
        hash = *c + 19 * hash;
    }

    CM2Shared** link = &this->m_shared[hash % (sizeof(this->m_shared) / sizeof(this->m_shared[0]))];
    int32_t cmp = 1;

    for (CM2Shared* shared = *link; shared; link = &shared->m_next, shared = shared->m_next) {
        if (shared->m_fileNameHash < hash) {
            continue;
        }

        if (shared->m_fileNameHash > hash) {
            break;
        }

        cmp = strcmp(fullPath ? shared->m_fileName : shared->m_fileNameWithoutPath, key);

        if (cmp >= 0) {
            break;
        }
    }

    if (*link && cmp == 0) {
        (*link)->AddRef();
        return *link;
    }

    SFileImpl* file;

    if (!SFile::OpenEx(nullptr, path, (flags >> 2) & 1, &file)) {
        // FlashWOW: the High Elf NPC rows of CreatureModelData name Character\HighElf\Male\BloodElfMale.mdx,
        // a file that is in no archive. They only ever drew because the cache above is keyed by the bare
        // file name: with a Blood Elf of that sex already loaded they got its model, without one the
        // error cube (Dalaran's Silver Covenant, a different NPC each login). A character model that is
        // not found is now looked for in the folder its own name gives: Character\BloodElf\Male\.
        char moved[260];
        moved[0] = '\0';

        if (!fullPath && !strncmp(path, "character\\", 10)) {
            const char* fileName = key;                                  // "bloodelfmale.m2"
            const char* sexEnd = fileName > path ? fileName - 1 : path;  // the separator before it
            const char* sex = sexEnd;

            while (sex > path && sex[-1] != '\\' && sex[-1] != '/') {
                sex--;
            }

            const size_t sexLength = sexEnd - sex;                       // "male"
            const char* dot = strrchr(fileName, '.');
            const size_t stemLength = dot ? dot - fileName : strlen(fileName);

            if (sexLength && stemLength > sexLength && !strncmp(fileName + stemLength - sexLength, sex, sexLength)) {
                SStrPrintf(moved, sizeof(moved), "character\\%.*s\\%.*s\\%s", static_cast<int>(stemLength - sexLength), fileName,
                    static_cast<int>(sexLength), sex, fileName);
            }
        }

        if (!moved[0] || !strcmp(moved, path) || !SFile::OpenEx(nullptr, moved, (flags >> 2) & 1, &file)) {
            M2Log("Model2: File not found: %s\n", path);
            return nullptr;
        }

        M2Log("Model2: %s not found; loading %s for it\n", path, moved);
        strcpy(path, moved);    // its .skin and .anim files are found from this name; the hash is by file name
    }

    CM2Shared* shared = new (SMemAlloc(sizeof(CM2Shared), __FILE__, __LINE__, 0)) CM2Shared(this);

    if (!shared) {
        SFileCloseFile(file);
        return nullptr;
    }

    // Not in the original: named before it loads (FlashWOW: a natively read model's work on the reader thread takes its
    // name then, CM2Shared::Load), not after.
    strcpy(shared->m_fileName, path);

    if (!shared->Load(file, flags & 4, &boundingBox)) {
        SFileCloseFile(file);
        delete shared;
        return nullptr;
    }

    shared->m_fileNameHash = hash;
    shared->m_fileNameWithoutPath = strrchr(shared->m_fileName, '.');

    if (shared->m_fileNameWithoutPath > shared->m_fileName) {
        while (true) {
            if (*shared->m_fileNameWithoutPath == '\\' || *shared->m_fileNameWithoutPath == '/') {
                shared->m_fileNameWithoutPath++;
                break;
            }

            if (--shared->m_fileNameWithoutPath <= shared->m_fileName) {
                break;
            }
        }
    }

    if (!(flags & 8)) {
        shared->m_previous = link;
        shared->m_next = *link;

        if (*link) {
            (*link)->m_previous = &shared->m_next;
        }

        *link = shared;
    }

    if (flags & 0x40) {
        shared->m_flags |= 0x40;
    }

    return shared;
}

// VERIFY: 928376c1 manual
// OFFSET: 0x0081C6E0
void M2Initialize(uint32_t flags, uint32_t modelCount) {
    s_cache.Initialize(flags);

    if (!modelCount) {
        modelCount = 2048;
    }

    g_modelPool = new (SMemAlloc(sizeof(CM2ModelHeap), __FILE__, __LINE__, 0)) CM2ModelHeap;

    if (g_modelPool) {
        g_modelPool->m_heapId = ObjectAllocAddHeap(sizeof(CM2Model), modelCount, "CM2Model", true);
    }
}

// VERIFY: 7fec2348 manual
// OFFSET: 0x0081C750
void M2Destroy() {
    s_cache.Destroy();
    ParticleSystemManager::Destroy();
    RibbonManager::Destroy();
    delete g_modelPool;
    g_modelPool = nullptr;
}

// VERIFY: 5ec5f7ac auto
// OFFSET: 0x0081C790
void CM2Cache::UpdateShared() {
    this->m_updateTime = OsGetAsyncTimeMs();

    CM2Shared* shared = this->m_sharedUpdateList.Head();

    while (!this->m_sharedUpdateList.IsEnd(shared)) {
        CM2Shared* next = this->m_sharedUpdateList.RawNext(shared);

        if (this->m_updateTime - shared->m_lastUsedTime < 10000) {
            break;
        }

        shared->DestroyBuffers();
        shared->m_updateLink.Unlink();
        shared = next;
    }
}

// VERIFY: 570b2300 manual
// OFFSET: 0x0081C840
void CM2Cache::LinkToSharedUpdateList(CM2Shared* shared) {
    shared->m_lastUsedTime = this->m_updateTime;
    this->m_sharedUpdateList.LinkToTail(shared);
}

// VERIFY: 1f730c93 manual
// OFFSET: 0x0081C870
CM2Cache::~CM2Cache() {
    if (this->m_initialized) {
        DebugLog("Model2: M2Destroy never called\n");
    }
}

// VERIFY: 902f5653 manual
// OFFSET: 0x0081C900
CM2Cache::CM2Cache() : m_threadStart(0, 0), m_threadDone(0, 0) {
    this->m_freeList = nullptr;
    this->m_freeListTail = &this->m_freeList;
    this->m_initialized = 0;
    this->m_flags = 0;
    memset(this->m_shared, 0, sizeof(this->m_shared));
    this->m_threadFunc = nullptr;
    this->m_threadParam = nullptr;
    this->unused_101C[0] = '\0';
    this->unused_105C[0] = '\0';
}
