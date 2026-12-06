// sxc.lights (SXC/Api/sxc_lights.h) and the light list the device pulls (SXC/Lights/Lights.h). Ported
// from WXL's env/Lights and features/DoodadLightTable (port plan, step 6a), reading the client's own
// structures instead of offsets.

#include "SXC/Math/FastMath.h"  // in-line fmax, fmin, floor
#include "SXC/Lights/Lights.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "SXC/Api/sxc_lights.h"
#include "SXC/Api/sxc_world.h"
#include "SXC/Log.h"
#include "SXC/Settings/Settings.h"  // [Lights] ScanCarriers
#include "SXC/Water/Liquid.h"
#include "SXC/Profiler/Profiler.h"
#include "SXC/Settings/Settings.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2ModelLight.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Services/Texture.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "WoW/Source/Object/ObjectClient/GameObject_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/WorldClient/CMapBaseObjLink.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapChunk.h"
#include "WoW/Source/WorldClient/MapDoodadDef.h"
#include "WoW/Source/WorldClient/MapLoad.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    using namespace SXC::Lights;

    static_assert(SXC_LIGHTS_MAX_POOL == kMaxPool && SXC_LIGHTS_MAX_PER_CELL == kMaxPerCell && SXC_LIGHTS_MAX_CELLS == kMaxCells,
                  "SXC/Lights/Lights.h follows the API");

    bool s_available = false;
    StatusFn s_deviceStatus = nullptr;

    sxc_lights_settings s_settings = {};
    bool s_haveSettings = false;

    sxc_lights_stats s_stats = {};
    char s_status[768] = "";

    // --- the lights by data ------------------------------------------------------------------------
    struct Row {
        sxc_lights_assignment a = {};
        std::string path;   // normalised
        int kind = -1;      // index into s_kinds, -1 none
        std::string condition;   // the texture the model must wear (TextureName), empty: any
    };

    // The glows (set_glows), by id.
    struct Glow {
        sxc_lights_glow g = {};
        std::string texture;   // TextureName, empty: any of the model's
    };
    std::unordered_map<uint32_t, Glow> s_glows;
    std::vector<sxc_lights_kind> s_kinds;
    std::vector<Row> s_rows;
    std::unordered_map<std::string, std::vector<uint32_t>> s_byPath; // normalised path -> rows
    uint32_t s_tableGeneration = 1;

    // FlashWOW: the scan's short list. A full walk of the world scene records the top-level models that carry
    // lights, have something attached, or aren't known yet (loading, faded); the frames between full walks visit
    // only those. A model leaves the scene (DetachFromScene, which its destructor calls) before it is freed, and
    // that raises s_sceneChanged, so the list never holds a freed model: the next frame walks it all again.
    constexpr uint32_t kFullWalkEvery = 8;   // frames; a model that finishes loading in between shows up by then
    std::atomic<bool> s_sceneChanged{ true };
    std::vector<CM2Model*> s_carriers;
    const CM2Scene* s_carrierScene = nullptr;
    uint32_t s_carrierGeneration = 0;
    uint32_t s_sinceFullWalk = kFullWalkEvery;
    bool s_anyEmitterRows = false;    // a row places an emitter (else emitters() walks nothing)

    // Per model file (CM2Shared, shared by every model of the file): its rows, and whether its own lights
    // are left out. The file name is kept to notice a CM2Shared freed and reused by another file.
    struct FileRows {
        uint32_t generation = 0;
        std::string name;
        uint32_t nameHash = 0;   // the shared's name hash the entry was made for (compared instead of the name; 0: the name)
        const std::vector<uint32_t>* rows = nullptr;
        bool suppress = false;
        bool glows = false;      // a row with a glow
        bool lands = false;      // a row moves its light to the ground or the water (up to kSurfaceReach)
        float rowOffset = 0.0f;  // the rows' largest offset (yd, model space)
        float reach = -1.0f;     // how far from its origin the file's lights can be (model space; -1 not yet known)
        bool carries = true;     // it has rows or point lights of its own (known with reach)
    };
    std::unordered_map<const CM2Shared*, FileRows> s_files;

    std::string Normalize(const char* path) {
        std::string s = path ? path : "";

        for (char& c : s) {
            c = c == '/' ? '\\' : (c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c);
        }

        return s;
    }

    // (s_files is trimmed only at the start of a frame's gathering: the lights keep pointers to its names.)
    FileRows& RowsFor(const CM2Shared* shared) {
        FileRows& f = s_files[shared];

        // The name compared by its hash, not as a string per model per frame.
        const uint32_t hash = shared->m_fileNameHash;

        if (f.generation != s_tableGeneration || f.nameHash != hash || (hash == 0 && f.name != shared->m_fileName)) {
            f.generation = s_tableGeneration;
            f.name = shared->m_fileName;
            const auto it = s_byPath.find(Normalize(shared->m_fileName));
            f.rows = it != s_byPath.end() ? &it->second : nullptr;
            f.suppress = false;
            f.glows = false;
            f.lands = false;
            f.rowOffset = 0.0f;
            f.reach = -1.0f;

            if (f.rows) {
                constexpr uint32_t kLands = SXC_LIGHTS_TO_WATER | SXC_LIGHTS_TO_GROUND;

                for (uint32_t r : *f.rows) {
                    const sxc_lights_assignment& a = s_rows[r].a;
                    f.suppress = f.suppress || (a.flags & SXC_LIGHTS_SUPPRESS_MODEL_LIGHTS) != 0;
                    f.glows = f.glows || a.glow_id != 0;
                    f.lands = f.lands || (a.flags & kLands) != 0;
                    f.rowOffset = fastmath::FastMax(f.rowOffset, std::sqrt(a.offset[0] * a.offset[0] + a.offset[1] * a.offset[1] + a.offset[2] * a.offset[2]));
                }
            }
        }

        f.nameHash = hash;

        return f;
    }

    // A texture's name as rows give it: lower case, backslashes, no extension.
    std::string TextureName(const char* path) {
        std::string s = Normalize(path);
        const size_t dot = s.rfind('.');

        if (dot != std::string::npos && s.find('\\', dot) == std::string::npos) {
            s.resize(dot);
        }

        return s;
    }

    // The textures' names, by texture (a texture keeps its file while it lives).
    std::unordered_map<const CTexture*, std::string> s_textureNames;

    const std::string& NameOf(CTexture* texture) {
        if (s_textureNames.size() > 16384) {
            s_textureNames.clear();
        }

        auto it = s_textureNames.find(texture);

        if (it == s_textureNames.end()) {
            it = s_textureNames.emplace(texture, TextureName(TextureGetFilename(texture))).first;
        }

        return it->second;
    }

    // Whether a model wears a texture: one of its own textures (a creature's replaceable ones as its
    // display set them) has that name.
    bool Wears(const CM2Model* model, const std::string& name) {
        const M2Data* data = model->m_shared ? model->m_shared->m_data : nullptr;

        if (!data || !model->m_textures) {
            return false;
        }

        for (uint32_t i = 0; i < data->m_textures.m_count; i++) {
            if (model->m_textures[i] && NameOf(model->m_textures[i]) == name) {
                return true;
            }
        }

        return false;
    }

    // --- this frame's lights -----------------------------------------------------------------------
    struct Found {
        C3Vector pos;
        C3Vector color;
        float radius = 0.0f;       // yd, scaled with the model; 0: the settings' radius
        float falloff = 1.0f;
        float attenStart = -1.0f;  // yd: retail's attenuation (full to here, fading to nothing at the radius); < 0 ours
        bool wmo = false;          // a WMO's own light (MNLD): kept before the models' when the pool is full
        C3Vector spotDir = C3Vector(0.0f, 0.0f, -1.0f);
        float cosOuter = -2.0f, spotScale = 1.0f;
        int flickerMode = SXC_LIGHTS_FLICKER_DEFAULT;
        float flickerSpeed = -1.0f, flickerAmount = -1.0f;
        float distance = 0.0f;     // from the camera
        bool merged = false;
        uint64_t key = 0;          // which light it is from frame to frame (its model and row / own light)
        bool still = false;        // on a model hanging on nothing (a doodad, a unit): may get a shadow map once it stands
        uint32_t rowId = 0;        // its DoodadLightAssignment row; 0 a model's own light
        const std::string* path = nullptr; // its model file (s_files' copy: stable until the next frame's gathering)
    };

    std::unordered_set<uint32_t> s_missingRows;  // assignment ids whose attachment a model lacked (since SetTable)

    // A light's identity: its model and which of its lights (a table row, or 0x80000000 | its own index).
    uint64_t LightKey(const CM2Model* model, uint32_t which) {
        uint64_t k = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(model)) * 0x9E3779B97F4A7C15ull;
        k ^= (static_cast<uint64_t>(which) + 1) * 0xC2B2AE3D27D4EB4Full;
        return k ? k : 1;
    }

    std::vector<Found> s_found;
    std::vector<sxc_lights_emitter> s_emitters;   // the rows' emitters, placed by the last gathering
    uint32_t s_emitterStamp = 0;                  // the scene frame they were placed in (0: never)
    std::vector<GpuLight> s_lights;
    std::vector<float> s_strength;   // per light: its brightness before fade and flicker (full cells rank by it)
    std::vector<uint32_t> s_cellLights;
    std::vector<sxc_lights_active> s_active;   // per drawn light, for the editor
    Frame s_frame;

    constexpr int kMaxAttachDepth = 8;

    bool Settled() { return s_available && s_haveSettings && s_settings.enabled; }

    float Brightest(const C3Vector& c) { return fastmath::FastMax(c.x, fastmath::FastMax(c.y, c.z)); }

    // A direction through a matrix's rotation and scale (row vectors), and the length it came out with.
    C3Vector Dir(const C3Vector& v, const C44Matrix& m) {
        return C3Vector(v.x * m.a0 + v.y * m.b0 + v.z * m.c0, v.x * m.a1 + v.y * m.b1 + v.z * m.c1, v.x * m.a2 + v.y * m.b2 + v.z * m.c2);
    }

    float Length(const C3Vector& v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

    // The first key of a track's first sequence, if it has one.
    template <class T>
    bool FirstKey(const M2Track<T>& track, T& out) {
        if (!track.m_sequenceKeys.m_count || !track.m_sequenceKeys[0].m_count) {
            return false;
        }

        out = track.m_sequenceKeys[0][0];
        return true;
    }

    bool Finite(const C3Vector& p) { return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z); }

    // How a model puts a point of its own space into the world this frame: through a bone (it animated
    // this frame: its bone matrices are this frame's, view space), else its world matrix (a doodad out of
    // view: at rest). An attached model not animated has no position to trust.
    struct Placement {
        const CM2Scene* scene;
        const CM2Model* model;
        bool animated;
    };

    bool Place(const Placement& at, const C3Vector& local, uint32_t bone, const C3Vector* localDir, C3Vector& out, C3Vector* outDir, float& scale) {
        const M2Data* data = at.model->m_shared->m_data;

        if (at.animated && at.model->m_boneMatrices && bone < data->m_bones.m_count) {
            const C44Matrix& b = at.model->m_boneMatrices[bone];
            out = local * b * at.scene->m_viewInv;
            const C3Vector unit = Dir(Dir(C3Vector(1.0f, 0.0f, 0.0f), b), at.scene->m_viewInv);
            scale = Length(unit);

            if (localDir && outDir) {
                *outDir = Dir(Dir(*localDir, b), at.scene->m_viewInv);
            }
        } else if (!at.model->m_attachParent) {
            out = local * at.model->m_worldTransform;
            scale = Length(Dir(C3Vector(1.0f, 0.0f, 0.0f), at.model->m_worldTransform));

            if (localDir && outDir) {
                *outDir = Dir(*localDir, at.model->m_worldTransform);
            }
        } else {
            return false;
        }

        if (outDir) {
            const float len = Length(*outDir);
            *outDir = len > 1e-6f ? *outDir * (1.0f / len) : C3Vector(0.0f, 0.0f, -1.0f);
        }

        scale = scale > 1e-4f && std::isfinite(scale) ? scale : 1.0f;
        return Finite(out);
    }

    // Where a row's source lands with SXC_LIGHTS_TO_* and whether it is below water, per model and row: kept
    // while the source holds still (found again when it moves or turns, and every few seconds, as the map
    // streams in), like the lights' shadows.
    constexpr float kSurfaceReach = 60.0f;  // yd along the direction
    constexpr float kVisitSlack = 8.0f;     // yd past a file's reach before Visit skips a model (what hangs on it: a torch in a hand)
    constexpr float kSurfaceGap = 0.1f;     // yd short of the surface (a light on it lights it)
    constexpr float kSurfaceMarch = 0.5f;   // yd between the water probes
    constexpr uint32_t kSurfaceRecheckMs = 5000;
    constexpr uint32_t kSurfaceForgetMs = 10000;

    struct Landing {
        C3Vector from, dir;       // the source as it was found for
        uint32_t flags = 0;
        bool placed = false;      // a surface in reach (or no TO_* flag)
        C3Vector at;
        uint32_t surface = SXC_LIGHTS_SURFACE_NONE, liquid = 0;
        bool under = false;
        uint32_t foundMs = 0, usedMs = 0;
    };

    std::unordered_map<uint64_t, Landing> s_landings;
    uint32_t s_landingSweepMs = 0;

    bool UnderWater(const C3Vector& p, float* height = nullptr, uint32_t* type = nullptr) {
        float h = 0.0f;
        uint32_t t = 0;

        if (!SXC::Water::LiquidAt(p, h, t)) {
            return false;
        }

        if (height) *height = h;
        if (type) *type = t;
        return p.z < h;
    }

    // How far along `dir` the line from `from` crosses a water surface (either way: a drip falling in, a
    // bubble rising out), probing the liquid every half yard.
    bool WaterAlong(const C3Vector& from, const C3Vector& dir, float& distance, uint32_t& liquid) {
        const bool startUnder = UnderWater(from);

        for (float s = kSurfaceMarch; s <= kSurfaceReach; s += kSurfaceMarch) {
            const C3Vector p = from + dir * s;
            float h = 0.0f;
            uint32_t t = 0;

            if (!SXC::Water::LiquidAt(p, h, t) || (p.z < h) == startUnder) {
                continue;
            }

            // Between the last probe and this one: where the line meets the surface's height.
            const float back = std::fabs(dir.z) > 0.05f ? (p.z - h) / dir.z : 0.0f;
            distance = std::clamp(s - back, s - kSurfaceMarch, s);
            liquid = t;
            return true;
        }

        return false;
    }

    bool GroundAlong(const C3Vector& from, const C3Vector& dir, float& distance) {
        // A little ahead: a source on a ceiling starts just inside it.
        const C3Vector start = from + dir * 0.05f, end = from + dir * kSurfaceReach;
        C3Vector hit;
        float fraction = 1.0f;

        if (!::World::Intersect(start, end, &hit, &fraction, SXC_TRACE_TERRAIN_AND_WMO, nullptr)) {
            return false;
        }

        distance = 0.05f + fraction * (kSurfaceReach - 0.05f);
        return true;
    }

    const Landing& LandingFor(uint64_t key, const C3Vector& from, const C3Vector& dir, uint32_t flags) {
        const uint32_t now = OsGetAsyncTimeMs();
        Landing& l = s_landings[key];
        const C3Vector moved = from - l.from;
        const bool still = l.foundMs && l.flags == flags && moved.x * moved.x + moved.y * moved.y + moved.z * moved.z < 0.05f * 0.05f &&
                           dir.x * l.dir.x + dir.y * l.dir.y + dir.z * l.dir.z > 0.9995f && now - l.foundMs < kSurfaceRecheckMs;
        l.usedMs = now;

        if (still) {
            return l;
        }

        l.from = from;
        l.dir = dir;
        l.flags = flags;
        l.foundMs = now ? now : 1;
        l.placed = true;
        l.at = from;
        l.surface = SXC_LIGHTS_SURFACE_NONE;
        l.liquid = 0;

        if (flags & (SXC_LIGHTS_TO_WATER | SXC_LIGHTS_TO_GROUND)) {
            float water = 1e9f, ground = 1e9f;
            uint32_t liquid = 0;
            const bool toWater = (flags & SXC_LIGHTS_TO_WATER) && WaterAlong(from, dir, water, liquid);
            const bool toGround = (flags & SXC_LIGHTS_TO_GROUND) && GroundAlong(from, dir, ground);
            l.placed = toWater || toGround;

            if (toWater && water <= ground) {
                l.at = from + dir * fastmath::FastMax(water - kSurfaceGap, 0.0f);
                l.surface = SXC_LIGHTS_SURFACE_WATER;
                l.liquid = liquid;
            } else if (toGround) {
                l.at = from + dir * fastmath::FastMax(ground - kSurfaceGap, 0.0f);
                l.surface = SXC_LIGHTS_SURFACE_GROUND;
            }
        }

        l.under = l.placed && UnderWater(l.at);
        return l;
    }

    // Landings not asked for in a while: forgotten (a model gone, a row changed).
    void SweepLandings() {
        const uint32_t now = OsGetAsyncTimeMs();

        if (now - s_landingSweepMs < kSurfaceForgetMs) {
            return;
        }

        s_landingSweepMs = now;

        for (auto it = s_landings.begin(); it != s_landings.end();) {
            it = now - it->second.usedMs > kSurfaceForgetMs ? s_landings.erase(it) : std::next(it);
        }
    }

    // An assignment's light and emitter on one model (`lights` false: the emitters' own scan, no lights).
    void AddRow(const Placement& at, const Row& row, uint64_t key, const std::string* path, const C3Vector& camera, float reach, bool lights) {
        const bool light = lights && row.kind >= 0;
        const bool emitter = row.a.emitter_id != 0;

        if (!light && !emitter) {
            return;
        }

        if (!row.condition.empty() && !Wears(at.model, row.condition)) {
            return;
        }

        const M2Data* data = at.model->m_shared->m_data;
        const sxc_lights_assignment& a = row.a;
        C3Vector local(a.offset[0], a.offset[1], a.offset[2]);
        uint32_t bone = 0;  // the root bone for the origin (it carries the model's own movement)
        bool found = a.attach_type == SXC_LIGHTS_ATTACH_ORIGIN;

        if (a.attach_type == SXC_LIGHTS_ATTACH_POINT && a.attach_index >= 0 && static_cast<uint32_t>(a.attach_index) < data->m_attachmentIndicesById.m_count) {
            const uint16_t index = data->m_attachmentIndicesById[a.attach_index];

            if (index < data->m_attachments.m_count) {
                const M2Attachment& p = data->m_attachments[index];
                local = local + p.m_position;
                bone = p.m_bone;
                found = true;
            }
        } else if (a.attach_type == SXC_LIGHTS_ATTACH_BONE && a.attach_index >= 0 && static_cast<uint32_t>(a.attach_index) < data->m_bones.m_count) {
            local = local + data->m_bones[a.attach_index].m_pivot;
            bone = static_cast<uint32_t>(a.attach_index);
            found = true;
        } else if (a.attach_type == SXC_LIGHTS_ATTACH_EMITTER && a.attach_index >= 0 && static_cast<uint32_t>(a.attach_index) < data->m_particles.m_count) {
            const M2Particle& p = data->m_particles[a.attach_index];
            local = local + p.m_position;
            bone = p.m_boneIndex;
            found = true;
        }

        if (!found) {
            s_stats.attach_missing++;
            s_missingRows.insert(a.id);
            char key[64];
            std::snprintf(key, sizeof(key), "lights-attach|%u|%u", a.id, s_tableGeneration);
            static const char* const kTypes[] = { "origin", "attachment point", "bone", "particle emitter" };
            const uint32_t count = a.attach_type == SXC_LIGHTS_ATTACH_POINT ? data->m_attachmentIndicesById.m_count
                                 : a.attach_type == SXC_LIGHTS_ATTACH_BONE  ? data->m_bones.m_count
                                                                            : data->m_particles.m_count;
            SXC::LogOnce(key, "lights: DoodadSourceAssignment %u (%s): %s %d not on the model (it has %u%s); placed at its origin", a.id,
                         at.model->m_shared->m_fileName, a.attach_type < 4 ? kTypes[a.attach_type] : "unknown attachment type", a.attach_index, count,
                         a.attach_type == SXC_LIGHTS_ATTACH_POINT ? " attachment IDs" : "");
        }

        Found f;
        const C3Vector localDir(a.direction[0], a.direction[1], a.direction[2]);
        float scale = 1.0f;

        if (!Place(at, local, bone, &localDir, f.pos, &f.spotDir, scale)) {
            return;
        }

        // Moved to a surface, kept from or to the water.
        uint32_t surface = SXC_LIGHTS_SURFACE_NONE, liquid = 0;
        constexpr uint32_t kWhere = SXC_LIGHTS_TO_WATER | SXC_LIGHTS_TO_GROUND | SXC_LIGHTS_OFF_UNDER_WATER | SXC_LIGHTS_ONLY_UNDER_WATER;

        if (a.flags & kWhere) {
            const C3Vector rough = f.pos - camera;

            // Out of reach anyway (the search is the dear part): not placed.
            if (Length(rough) > reach + kSurfaceReach) {
                return;
            }

            const Landing& l = LandingFor(key, f.pos, f.spotDir, a.flags & kWhere);

            if (!l.placed || ((a.flags & SXC_LIGHTS_OFF_UNDER_WATER) && l.under) || ((a.flags & SXC_LIGHTS_ONLY_UNDER_WATER) && !l.under)) {
                return;
            }

            f.pos = l.at;
            surface = l.surface;
            liquid = l.liquid;
        }

        const C3Vector d = f.pos - camera;
        f.distance = Length(d);

        if (f.distance > reach) {
            return;
        }

        // The emitter: placed only; what it does is the mod's.
        if (emitter) {
            sxc_lights_emitter e = {};
            e.row_id = a.id;
            e.emitter_id = a.emitter_id;
            std::memcpy(e.pos, &f.pos, sizeof e.pos);
            std::memcpy(e.direction, &f.spotDir, sizeof e.direction);
            e.scale = scale;
            e.distance = f.distance;
            e.model_path = path ? path->c_str() : "";
            e.surface = surface;
            e.liquid_type = liquid;
            s_emitters.push_back(e);
        }

        if (!light) {
            return;
        }

        const sxc_lights_kind& k = s_kinds[row.kind];
        f.color = C3Vector(k.color[0], k.color[1], k.color[2]);
        f.radius = k.radius > 0.0f ? k.radius * scale : 0.0f;
        f.falloff = k.falloff > 0.0f ? k.falloff : 1.0f;
        f.flickerMode = k.flicker_mode;
        f.flickerSpeed = k.flicker_speed;
        f.flickerAmount = k.flicker_amount;
        f.key = key;
        f.still = !at.model->m_attachParent;
        f.rowId = a.id;
        f.path = path;

        if (k.type == SXC_LIGHTS_SPOT) {
            constexpr float kRad = 3.14159265f / 180.0f;
            const float inner = std::cos(fastmath::FastMin(k.inner_angle, k.outer_angle) * kRad);
            f.cosOuter = std::cos(k.outer_angle * kRad);
            f.spotScale = inner - f.cosOuter > 1e-4f ? 1.0f / (inner - f.cosOuter) : 1e4f;
        }

        if (Brightest(f.color) > 0.0f) {
            s_found.push_back(f);
            s_stats.table_lights++;
        }
    }

    // A model's lights: its file's assignments, and its own point lights unless they're left out (where
    // the client placed them this frame, else the file's position through the model's world matrix; the
    // colour as the client last had it, else the file's first diffuse colour x intensity). Then the
    // models hanging on it (a torch in a hand).
    void Visit(const CM2Scene* scene, CM2Model* model, const C3Vector& camera, float reach, int depth, bool lights) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        // A model faded out to nothing: a despawned object the client keeps disabled for two minutes
        // (CGObject_C::Disable, ClntObjMgr's ExpireOldObjects); its lights and emitters went with it.
        // A model whose file carries no light or emitter (most of a scene's models), known from an earlier
        // frame (CM2Model::m_sxcLights, in the line the walk reads anyway): only what hangs on it is
        // walked. The scan's cost was reaching every model's file data and its table entry each frame
        // (Darkshire 3.7 ms with the lights' own work at 0.02, 2026-11-05).
        const uint16_t tag = static_cast<uint16_t>((s_tableGeneration - 1) % 0x7FFFu + 1);

        if (model->m_sxcLights == (tag | 0x8000u)) {
            s_stats.models++;

            for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
                Visit(scene, child, camera, reach, depth + 1, lights);
            }

            return;
        }

        if (model->m_alpha <= 0.001f) {
            return;
        }

        s_stats.models++;
        // Only a loaded model: one still loading can have its data's header but not its arrays (a crash
        // reading an emitter's position, 2026-10-24).
        const M2Data* data = model->m_shared && model->IsLoaded(0, 0) ? model->m_shared->m_data : nullptr;

        if (data) {
            FileRows& fileRows = RowsFor(model->m_shared);

            // The file's facts, once: whether it carries anything (rows, or point lights of its own), and
            // its reach: its bounds and the farthest of its lights, attachments and emitters, plus the
            // rows' offsets.
            if (fileRows.reach < 0.0f) {
                float r = fastmath::FastMax(data->m_bounds.m_radius, 0.0f);
                bool carries = fileRows.rows != nullptr;

                for (uint32_t i = 0; i < data->m_lights.m_count; i++) {
                    r = fastmath::FastMax(r, Length(data->m_lights[i].m_position));
                    carries = carries || data->m_lights[i].m_type == 1;
                }

                for (uint32_t i = 0; i < data->m_attachments.m_count; i++) {
                    r = fastmath::FastMax(r, Length(data->m_attachments[i].m_position));
                }

                for (uint32_t i = 0; i < data->m_particles.m_count; i++) {
                    r = fastmath::FastMax(r, Length(data->m_particles[i].m_position));
                }

                fileRows.reach = r + fileRows.rowOffset;
                fileRows.carries = carries;
            }

            model->m_sxcLights = static_cast<uint16_t>(tag | (fileRows.carries ? 0u : 0x8000u));

            // A model too far for any of its lights (or what hangs on it), plus kSurfaceReach for rows moved
            // to the ground or water: skipped before the work.
            if (depth == 0) {
                const auto& w = model->m_worldTransform;
                const float scale = std::sqrt(w.a0 * w.a0 + w.a1 * w.a1 + w.a2 * w.a2);
                const C3Vector origin(w.d0, w.d1, w.d2);
                const float limit = reach + fileRows.reach * (std::isfinite(scale) && scale > 0.0f ? scale : 1.0f) +
                                    (fileRows.lands ? kSurfaceReach : 0.0f) + kVisitSlack;
                const C3Vector d = origin - camera;

                if (Finite(origin) && d.x * d.x + d.y * d.y + d.z * d.z > limit * limit) {
                    return;
                }
            }

            const Placement at{ scene, model, model->m_frameStamp == scene->m_frameStamp };
            const bool suppress = fileRows.suppress;
            s_stats.suppressed += suppress ? 1 : 0;

            if (fileRows.rows) {
                for (uint32_t r : *fileRows.rows) {
                    AddRow(at, s_rows[r], LightKey(model, r), &fileRows.name, camera, reach, lights);
                }
            }

            for (uint32_t i = 0; lights && model->m_lights && !suppress && i < data->m_lights.m_count; i++) {
                const M2Light& file = data->m_lights[i];
                const M2ModelLight& light = model->m_lights[i];

                if (file.m_type != 1 || !light.m_enabled) {
                    continue;
                }

                s_stats.model_lights++;
                const bool placed = light.m_light.m_stamp != 0 && light.m_light.m_stamp + 1 >= scene->m_frameStamp;
                Found f;
                float scale = 1.0f;

                if (placed) {
                    if (!light.m_light.m_visible) {
                        continue;
                    }

                    f.pos = light.m_light.m_pos;
                    s_stats.placed++;
                } else if (!Place(at, file.m_position, file.m_bone, nullptr, f.pos, nullptr, scale)) {
                    continue;
                }

                f.color = light.m_light.m_dirColor;

                if (Brightest(f.color) <= 0.0f) {
                    C3Vector c(0.0f, 0.0f, 0.0f);
                    float intensity = 1.0f;
                    FirstKey(file.m_diffuseColor, c);
                    FirstKey(file.m_diffuseIntensity, intensity);
                    f.color = c * intensity;
                }

                if (Brightest(f.color) <= 0.001f || !Finite(f.pos)) {
                    continue;
                }

                f.distance = Length(f.pos - camera);
                f.key = LightKey(model, 0x80000000u | i);
                f.still = !model->m_attachParent;
                f.path = &fileRows.name;

                if (f.distance <= reach) {
                    s_found.push_back(f);
                }
            }
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            Visit(scene, child, camera, reach, depth + 1, lights);
        }
    }

    // --- retail WMOs' own lights (kb: modern-wmos) ----------------------------------------------------
    // Retail roots (Legion on) carry their dynamic lights in MNLD, which Retail::PrepareWmoRoot passes on after
    // what 3.3.5 reads. 184 bytes each (the layout from Seyri's wow-converter, versions/12.0/chunks/wmo/MNLD.ts;
    // checked against patch-V's 42 roots, 5,668 lights). Each becomes one of our point or spot lights in the
    // placed WMO's frame, while its doodad set is shown (0: always). The baked vertex colours stay: retail lights
    // over them too. TODO (parity): the colour gradient (flag 0x1: the outer colour from blendStart to blendEnd,
    // 22 lights), light cookies (328), attenStart, the spot falloff exponent, the shadow flag 0x2 (none in
    // patch-V; ours follow our shadow rules); the older retail roots' MOLT (48 roots) and the stock WMOs' (a table,
    // kb: wmo-dynamic-lights).
    struct WmoLight {
        uint32_t type, index, flags, doodadSet;
        uint8_t inner[4];   // B, G, R, A
        float pos[3], rot[3];   // rot: Euler radians; a spot points along +Z turned by Z . Y . X
        float attenStart, attenEnd, intensity;
        uint8_t outer[4];
        float blendStart, blendEnd;
        uint32_t gap0;
        float flickerIntensity, flickerSpeed;
        uint32_t flickerMode;   // 0 off, 1 sine, 2 noise, 3 noise steps: our modes' numbers
        float field54[3];
        uint32_t gap1, cookie;
        uint8_t gap2[20];
        float falloff, innerAngle, outerAngle;   // the angles in radians
        uint16_t scale, multiplier;   // half floats; a multiplier of 0 is 1
        uint32_t unused[11];
    };
    static_assert(sizeof(WmoLight) == 184, "MNLD's entry");

    SXC::Settings::Bool& WmoLightsSetting() {
        static SXC::Settings::Bool s_setting("Wmo", "RetailLights", true, "WMOs: retail WMOs' own lights",
            "Retail WMOs (Legion on) carry dynamic lights (MNLD: lamps, spots, signs); drawn as our point and spot lights in "
            "the placed WMO, over its baked vertex colours, while their doodad set is shown.");
        return s_setting;
    }

    SXC::Settings::Float& WmoLightsBrightness() {
        static SXC::Settings::Float s_setting("Wmo", "RetailLightsBrightness", 1.0f, 0.0f, 4.0f, "WMOs: retail lights' brightness",
            "x their colour and intensity as the file gives them (retail's light model differs from ours: tune by eye).");
        return s_setting;
    }

    SXC::Settings::Float& WmoFlickerRate() {
        static SXC::Settings::Float s_setting("Wmo", "RetailFlickerRate", 0.1f, 0.0f, 1.0f, "WMOs: retail lights' flicker rate",
            "Flickers per second for each unit of a retail light's flicker speed (the file's 5 to 112; the unit is unknown, so "
            "0.1 takes 30 as 3 a second). Their flicker intensity is a percentage.");
        return s_setting;
    }

    float Half(uint16_t h) {
        const uint32_t sign = (h & 0x8000u) << 16, exponent = (h >> 10) & 0x1Fu, mantissa = h & 0x3FFu;
        uint32_t bits;

        if (exponent == 0) {
            bits = sign;   // zero and the denormals (none expected)
        } else if (exponent == 31) {
            bits = sign | 0x7F800000u | (mantissa << 13);
        } else {
            bits = sign | ((exponent + 112) << 23) | (mantissa << 13);
        }

        float f;
        std::memcpy(&f, &bits, sizeof f);
        return f;
    }

    // The root's MNLD, in the file the map object keeps (its chunks point into it).
    const WmoLight* WmoLights(const CMapObj* obj, uint32_t& count) {
        count = 0;
        const uint8_t* at = static_cast<const uint8_t*>(obj->m_pWmoData);
        const uint8_t* end = at ? at + obj->m_wmoFileSize : nullptr;

        while (at && at + 8 <= end) {
            uint32_t token, size;
            std::memcpy(&token, at, 4);
            std::memcpy(&size, at + 4, 4);

            if (size > static_cast<size_t>(end - at - 8)) {
                break;
            }

            if (token == 0x4D4E4C44) {   // 'MNLD'
                count = size / sizeof(WmoLight);
                return reinterpret_cast<const WmoLight*>(at + 8);
            }

            at += 8 + size;
        }

        return nullptr;
    }

    std::unordered_map<const CMapObj*, std::string> s_wmoNames;   // the editor's path for a WMO light (trimmed with s_files)

    bool BoxReaches(const CAaBox& b, const C3Vector& c, float r);

    void VisitWmos(const C3Vector& camera, float reach) {
        if (!WmoLightsSetting().Get()) {
            return;
        }

        const float brightness = WmoLightsBrightness().Get();

        for (CMapObjDef* def = CMap::mapObjDefHash.m_fulllist.Head(); def; def = CMap::mapObjDefHash.m_fulllist.Next(def)) {
            if ((static_cast<uint32_t>(def->m_flags) & 0x20) || !BoxReaches(def->m_bbox, camera, reach)) {
                continue;
            }

            const CMapObj* obj = def->m_owner;

            if (!obj || !obj->m_isGroupLoaded) {
                continue;
            }

            uint32_t count = 0;
            const WmoLight* lights = WmoLights(obj, count);

            if (!count) {
                continue;
            }

            const C44Matrix& m = def->m_mat;
            const float scale = std::sqrt(m.a0 * m.a0 + m.a1 * m.a1 + m.a2 * m.a2);
            const C3Vector origin = C3Vector(0.0f, 0.0f, 0.0f) * m;
            std::string& name = s_wmoNames[obj];

            if (name.empty()) {
                name = Normalize(obj->m_wmoName);
            }

            for (uint32_t i = 0; i < count; i++) {
                const WmoLight& L = lights[i];

                if (L.doodadSet && static_cast<int32_t>(L.doodadSet) != def->m_doodadSet && L.doodadSet != def->m_doodadSetOverrides[0] &&
                    L.doodadSet != def->m_doodadSetOverrides[1] && L.doodadSet != def->m_doodadSetOverrides[2]) {
                    continue;
                }

                Found f;
                f.pos = C3Vector(L.pos[0], L.pos[1], L.pos[2]) * m;

                if (!Finite(f.pos)) {
                    continue;
                }

                f.distance = Length(f.pos - camera);

                if (f.distance > reach) {
                    continue;
                }

                float multiplier = Half(L.multiplier);
                multiplier = multiplier > 0.0f && std::isfinite(multiplier) ? multiplier : 1.0f;
                const float k = L.intensity * multiplier * brightness / 255.0f;
                f.color = C3Vector(L.inner[2] * k, L.inner[1] * k, L.inner[0] * k);
                const float placed = std::isfinite(scale) && scale > 0.0f ? scale : 1.0f;
                f.radius = std::fmax(L.attenEnd, 0.0f) * placed;
                f.attenStart = std::fmax(L.attenStart, 0.0f) * placed;
                // Retail's flicker: the intensity a percentage (100, 80, 40 ...; read as 0..1 it flickered every light
                // fully), the speed in units of unknown size (5 .. 112; as a multiplier of our rate it ran 30 times too
                // fast: the casino's roulette room flickered all over, Seyri 2026-11-27). Our modes' base rates: the
                // smooth one's main sine ~1.13 a second, the noise ~6 levels a second.
                const float rate = std::fmax(L.flickerSpeed, 0.0f) * WmoFlickerRate().Get();
                f.flickerMode = L.flickerMode <= 3 ? static_cast<int>(L.flickerMode) : SXC_LIGHTS_FLICKER_OFF;
                f.flickerAmount = L.flickerMode ? std::fmin(std::fmax(L.flickerIntensity * 0.01f, 0.0f), 1.0f) : 0.0f;
                f.flickerSpeed = L.flickerMode ? rate / (L.flickerMode == SXC_LIGHTS_FLICKER_SMOOTH ? 1.13f : 6.0f) : -1.0f;

                if (L.type == 1) {
                    // +Z turned by X, then Y, then Z (the most common spot, (-180, 0, 0), hangs from a ceiling pointing
                    // down), then by the placement.
                    const float cx = std::cos(L.rot[0]), sx = std::sin(L.rot[0]);
                    const float cy = std::cos(L.rot[1]), sy = std::sin(L.rot[1]);
                    const float cz = std::cos(L.rot[2]), sz = std::sin(L.rot[2]);
                    const C3Vector afterX(0.0f, -sx, cx);
                    const C3Vector afterY(afterX.x * cy + afterX.z * sy, afterX.y, -afterX.x * sy + afterX.z * cy);
                    const C3Vector local(afterY.x * cz - afterY.y * sz, afterY.x * sz + afterY.y * cz, afterY.z);
                    C3Vector dir = local * m - origin;
                    const float len = Length(dir);
                    f.spotDir = len > 1e-6f ? dir * (1.0f / len) : C3Vector(0.0f, 0.0f, -1.0f);
                    const float outer = std::fmax(L.outerAngle, 1e-3f);
                    const float inner = std::cos(std::fmin(std::fmax(L.innerAngle, 0.0f), outer));
                    f.cosOuter = std::cos(outer);
                    f.spotScale = inner - f.cosOuter > 1e-4f ? 1.0f / (inner - f.cosOuter) : 1e4f;
                }

                if (Brightest(f.color) <= 0.001f || f.radius <= 0.0f) {
                    continue;
                }

                uint64_t key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(def)) * 0x9E3779B97F4A7C15ull;
                key ^= (static_cast<uint64_t>(i) + 0x40000001ull) * 0xC2B2AE3D27D4EB4Full;
                f.key = key ? key : 1;
                f.still = true;   // placed once: may get a shadow map (our rules)
                f.path = &name;
                f.wmo = true;
                s_found.push_back(f);
            }
        }
    }

    // Point lights closer than the merge distance become one (Blizzard's torch groups): the colours
    // summed, the position weighted by them, the larger radius. Spots never merge (their cones differ).
    // Neighbours through a hash of merge-distance cells (a city holds thousands of lights: comparing every
    // pair cost hundreds of milliseconds in WXL, Dalaran 2026-10-08).
    void Merge(float distance) {
        if (distance <= 1e-3f) {
            return;
        }

        const float inv = 1.0f / distance, d2 = distance * distance;
        auto key = [inv](const C3Vector& p, int dx, int dy, int dz) {
            const int64_t x = static_cast<int64_t>(fastmath::FastFloor(p.x * inv)) + dx, y = static_cast<int64_t>(fastmath::FastFloor(p.y * inv)) + dy,
                          z = static_cast<int64_t>(fastmath::FastFloor(p.z * inv)) + dz;
            return (static_cast<uint64_t>(x + 1048576) & 0x1FFFFF) | ((static_cast<uint64_t>(y + 1048576) & 0x1FFFFF) << 21) |
                   ((static_cast<uint64_t>(z + 1048576) & 0x1FFFFF) << 42);
        };
        static std::vector<std::pair<uint64_t, uint32_t>> cells;
        static std::vector<C3Vector> original;
        cells.clear();
        original.resize(s_found.size());

        for (uint32_t k = 0; k < s_found.size(); k++) {
            original[k] = s_found[k].pos;

            if (s_found[k].cosOuter < -1.5f) {
                cells.emplace_back(key(s_found[k].pos, 0, 0, 0), k);
            }
        }

        std::sort(cells.begin(), cells.end());

        for (uint32_t a = 0; a < s_found.size(); a++) {
            Found& keep = s_found[a];

            if (keep.merged || keep.cosOuter > -1.5f) {
                continue;
            }

            float wa = keep.color.x + keep.color.y + keep.color.z;

            for (int n = 0; n < 27; n++) {
                const uint64_t k = key(original[a], n % 3 - 1, (n / 3) % 3 - 1, n / 9 - 1);

                for (auto it = std::lower_bound(cells.begin(), cells.end(), std::make_pair(k, 0u)); it != cells.end() && it->first == k; ++it) {
                    const uint32_t b = it->second;
                    Found& other = s_found[b];

                    if (b <= a || other.merged) {
                        continue;
                    }

                    const C3Vector d = original[a] - original[b];

                    if (d.x * d.x + d.y * d.y + d.z * d.z > d2) {
                        continue;
                    }

                    const float wb = other.color.x + other.color.y + other.color.z;
                    const float share = wa + wb > 0.0f ? wb / (wa + wb) : 0.5f;
                    keep.pos = keep.pos + (other.pos - keep.pos) * share;
                    keep.color = keep.color + other.color;
                    keep.radius = fastmath::FastMax(keep.radius, other.radius);
                    keep.distance = fastmath::FastMin(keep.distance, other.distance);
                    keep.still = keep.still && other.still;
                    wa += wb;
                    other.merged = true;
                    s_stats.merged++;
                }
            }
        }
    }

    uint32_t Hash(uint32_t x) {
        x ^= x >> 16;
        x *= 0x7FEB352Du;
        x ^= x >> 15;
        x *= 0x846CA68Bu;
        x ^= x >> 16;
        return x;
    }

    float Unit(uint32_t x) { return static_cast<float>(Hash(x) >> 8) * (1.0f / 16777216.0f); }

    // How much a flame dips now, 0..1; each light its own phase from its position, so neighbouring
    // torches don't pulse together (WXL's). Smooth: three sines at unrelated rates. Noise: random levels
    // ~6 a second, eased into each other. Steps: the same levels, held.
    float Flicker(int mode, const C3Vector& pos, double time) {
        const double phase = std::fmod(std::fabs(pos.x * 12.9898 + pos.y * 78.233 + pos.z * 37.719), 1000.0);
        const double t = time + phase;

        if (mode == SXC_LIGHTS_FLICKER_OFF) {
            return 0.0f;
        }

        if (mode == SXC_LIGHTS_FLICKER_NOISE || mode == SXC_LIGHTS_FLICKER_STEPS) {
            const double u = t * 6.0;
            const uint32_t seed = static_cast<uint32_t>(phase * 1000.0);
            const uint32_t k = static_cast<uint32_t>(static_cast<int64_t>(fastmath::FastFloor(u)));
            const float a = Unit(k * 2654435761u + seed), b = Unit((k + 1) * 2654435761u + seed);

            if (mode == SXC_LIGHTS_FLICKER_STEPS) {
                return a;
            }

            float f = static_cast<float>(u - fastmath::FastFloor(u));
            f = f * f * (3.0f - 2.0f * f);
            return a + (b - a) * f;
        }

        const double s = 0.5 * std::sin(t * 7.13) + 0.3 * std::sin(t * 13.71 + 1.3) + 0.2 * std::sin(t * 23.17 + 2.1);
        return static_cast<float>(0.5 + 0.5 * s);
    }

    // The grid snaps to whole cells around the camera. A light goes into every cell its radius reaches
    // (circle against square); a cell holding more than perCell keeps the strongest at its middle (the
    // light's base brightness x (1 - d / reach)^2: no flicker or fade, so the choice doesn't flip).
    void BuildGrid(const C3Vector& camera, float range, float cell, uint32_t perCell) {
        const int half = std::min(static_cast<int>(std::ceil(range / cell)), static_cast<int>(kMaxCells / 2));
        const int cells = std::max(1, half * 2);
        const float ox = (fastmath::FastFloor(camera.x / cell) - half) * cell, oy = (fastmath::FastFloor(camera.y / cell) - half) * cell;
        s_frame.originX = ox;
        s_frame.originY = oy;
        s_frame.cellSize = cell;
        s_frame.cells = static_cast<uint32_t>(cells);
        s_frame.perCell = perCell;
        s_cellLights.assign(static_cast<size_t>(cells) * cells * perCell, kNoLight);
        s_stats.cells = static_cast<uint32_t>(cells);

        struct Entry {
            uint32_t cell;
            float score;
            uint32_t light;
        };
        static std::vector<Entry> entries;
        entries.clear();
        const float halfDiagonal = cell * 0.70710678f;

        for (uint32_t i = 0; i < s_lights.size(); i++) {
            const GpuLight& l = s_lights[i];
            const float r = 1.0f / l.invRadius, lx = l.pos[0] - ox, ly = l.pos[1] - oy;
            const int x0 = std::max(0, static_cast<int>(fastmath::FastFloor((lx - r) / cell))), y0 = std::max(0, static_cast<int>(fastmath::FastFloor((ly - r) / cell)));
            const int x1 = std::min(cells - 1, static_cast<int>(fastmath::FastFloor((lx + r) / cell))), y1 = std::min(cells - 1, static_cast<int>(fastmath::FastFloor((ly + r) / cell)));

            for (int y = y0; y <= y1; y++) {
                for (int x = x0; x <= x1; x++) {
                    const float nx = fastmath::FastMax(x * cell, fastmath::FastMin(lx, (x + 1) * cell)) - lx, ny = fastmath::FastMax(y * cell, fastmath::FastMin(ly, (y + 1) * cell)) - ly;

                    if (nx * nx + ny * ny > r * r) {
                        continue;
                    }

                    const float cx = (x + 0.5f) * cell - lx, cy = (y + 0.5f) * cell - ly;
                    const float t = 1.0f - fastmath::FastMin(std::sqrt(cx * cx + cy * cy) / (r + halfDiagonal), 1.0f);
                    entries.push_back(Entry{ static_cast<uint32_t>(y * cells + x), s_strength[i] * t * t, i });
                }
            }
        }

        std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
            return a.cell != b.cell ? a.cell < b.cell : (a.score != b.score ? a.score > b.score : a.light < b.light);
        });

        for (size_t e = 0; e < entries.size();) {
            const uint32_t c = entries[e].cell;
            uint32_t n = 0;

            for (; e < entries.size() && entries[e].cell == c; e++, n++) {
                if (n < perCell) {
                    s_cellLights[static_cast<size_t>(c) * perCell + n] = entries[e].light;
                }
            }

            s_stats.busiest_cell = std::max(s_stats.busiest_cell, n);
            s_stats.full_cells += n > perCell ? 1 : 0;
        }
    }

    // --- inside or outside ---------------------------------------------------------------------------
    // Whether a point lies in an indoor WMO group: the client's own viewer locate, as CWorldScene::
    // LocateViewer3 calls it (a segment straight down, cut where it meets the terrain; true: the first
    // group below is an interior one). Cached per half yard; answers expire after 5-7 s, and at most
    // kTestsPerFrame new tests run per frame (the old answer, or outside, stands past that). WXL's
    // lights::IsIndoor.
    struct IndoorAnswer {
        bool indoor = false;
        uint32_t expires = 0;
    };
    std::unordered_map<uint64_t, IndoorAnswer> s_indoor;
    constexpr uint32_t kTestsPerFrame = 48;

    // `budgeted`: the lights' 48 a frame apply (the models count their own).
    bool IsIndoor(const C3Vector& p, uint32_t nowMs, bool budgeted = true) {
        const auto q = [](float v) { return static_cast<uint64_t>(static_cast<int64_t>(fastmath::FastFloor(v * 2.0f)) + 1048576) & 0x1FFFFF; };
        const uint64_t key = q(p.x) | (q(p.y) << 21) | (q(p.z) << 42);
        auto it = s_indoor.find(key);

        if (it != s_indoor.end() && it->second.expires > nowMs) {
            return it->second.indoor;
        }

        if (budgeted && s_stats.indoor_tests >= kTestsPerFrame) {
            return it != s_indoor.end() && it->second.indoor;
        }

        s_stats.indoor_tests += budgeted ? 1 : 0;

        if (s_indoor.size() > 16384) {
            s_indoor.clear();
        }

        C3Vector start = p;
        C3Vector end(p.x, p.y, p.z - 1760.0f);
        float dist = 1.0f;
        CMapChunk* chunk = nullptr;
        CMap::VectorIntersectTerrain(&start, &end, &dist, 0x100, &chunk);
        CMapObjDef* defs[2] = {};
        uint32_t groups[4] = {};
        IndoorAnswer& a = s_indoor[key];
        a.indoor = CMap::LocateViewerMapObjs(start, end, dist, defs, groups);
        a.expires = nowMs + 5000 + static_cast<uint32_t>(key % 2000);
        return a.indoor;
    }

    int s_groupDepth = 0;
    bool s_groupIndoor = false;

    // A model's side, located at its root's origin (a little above it: the floor it stands on is below),
    // cached per model; re-located when it moved more than kMoved yd, or after 3-5 s; at most
    // kModelTestsPerFrame a frame (a model not located yet takes every light: as before the test).
    struct ModelAnswer {
        C3Vector at;
        Surface surface = kSurfaceAny;
        uint32_t expires = 0;
    };
    std::unordered_map<const CM2Model*, ModelAnswer> s_models;
    constexpr uint32_t kModelTestsPerFrame = 128;
    constexpr float kMoved = 1.0f;
    const CM2Model* s_drawModel = nullptr;

    C3Vector RootOrigin(const CM2Model* model) {
        int guard = 0;

        while (model->m_attachParent && guard++ < 16) {
            model = model->m_attachParent;
        }

        return C3Vector(model->m_worldTransform.d0, model->m_worldTransform.d1, model->m_worldTransform.d2);
    }

    // --- shadows ----------------------------------------------------------------------------------
    // The nearest lights that stand still get a cube shadow map (the device's Vulkan/Shadows): the WMO
    // and terrain triangles within their radius, gathered here from the client's own data (each loaded
    // WMO group's triangles through its placement; the terrain chunks' heights, holes left open) and
    // drawn once into a slot; kept while the light stays within kShadowMoved of where it was drawn and
    // its surroundings don't change (a signature of the groups and chunks it reaches, rechecked every
    // few seconds: a WMO group or a chunk finishing loading). WMO faces that only collide (no material),
    // are additive or whose material says so (flag 0x100) cast nothing; alpha-keyed and blended ones cast
    // through their texture (glass mostly under the cut, a blended tarp roof solid).
    // Models cast nothing.
    std::vector<uint32_t> s_lightFound;   // per drawn light: its index in s_found

    uint32_t s_shadowSlotCount = 0;       // the device's
    uint32_t s_shadowMaxVertices = 0;

    struct ShadowSlot {
        uint64_t key = 0;
        C3Vector pos;
        float radius = 0.0f;
        uint32_t signature = 0;
        bool valid = false;        // drawn for this key, position and radius
        uint32_t usedFrame = 0;
        uint32_t checkMs = 0;      // when to look at its surroundings again
        uint32_t incomplete = 0;   // drawn with textures missing, in a row (the next look waits longer each time)
    };
    std::vector<ShadowSlot> s_shadowSlots;
    uint32_t s_shadowFrame = 0;

    // Where each keyed light has been standing, and since when (a light that moves gets no map until it
    // has stood kShadowSettleMs within kShadowMoved of one place).
    struct Anchor {
        C3Vector at;
        uint32_t sinceMs = 0;
        uint32_t seenMs = 0;
    };
    std::unordered_map<uint64_t, Anchor> s_anchors;

    constexpr float kShadowMoved = 0.35f;
    // A light's radius may stray this share from its map's before the map is drawn again; meanwhile it lights
    // with its map's radius. Fires on scale-animated bones pulse their radius (radius x the bone's scale):
    // at 5% their maps were gathered again at every look, 10 lights in Goldshire every 2 s (FlashWOW
    // 2026-11-23, the redraw log). Their brightness still flickers.
    constexpr float kShadowRadiusSlack = 0.25f;
    constexpr uint32_t kShadowSettleMs = 1000;
    constexpr uint32_t kShadowChecksPerFrame = 8;
    constexpr uint32_t kShadowMaxPerLight = 256 * 1024;   // vertices
    constexpr float kShadowKeepBonus = 4.0f;              // yd nearer a light that has its map counts as (no flapping at the edge)
    constexpr double kShadowGatherBudgetMs = 2.0;         // a frame's gathering (and checks) before the rest wait

    std::vector<float> s_shadowVertices;
    std::vector<ShadowJob> s_shadowJobs;
    std::vector<ShadowPart> s_shadowParts;
    std::vector<uint32_t> s_shadowJobSlots;

    // An axis-aligned box against a sphere.
    bool BoxReaches(const CAaBox& b, const C3Vector& c, float r) {
        const float dx = c.x < b.b.x ? b.b.x - c.x : (c.x > b.t.x ? c.x - b.t.x : 0.0f);
        const float dy = c.y < b.b.y ? b.b.y - c.y : (c.y > b.t.y ? c.y - b.t.y : 0.0f);
        const float dz = c.z < b.b.z ? b.b.z - c.z : (c.z > b.t.z ? c.z - b.t.z : 0.0f);
        return dx * dx + dy * dy + dz * dz <= r * r;
    }

    // A triangle's box against a sphere (conservative).
    bool TriangleReaches(const C3Vector& a, const C3Vector& b, const C3Vector& c, const C3Vector& centre, float r) {
        CAaBox box;
        box.b = C3Vector(fastmath::FastMin(a.x, fastmath::FastMin(b.x, c.x)), fastmath::FastMin(a.y, fastmath::FastMin(b.y, c.y)), fastmath::FastMin(a.z, fastmath::FastMin(b.z, c.z)));
        box.t = C3Vector(fastmath::FastMax(a.x, fastmath::FastMax(b.x, c.x)), fastmath::FastMax(a.y, fastmath::FastMax(b.y, c.y)), fastmath::FastMax(a.z, fastmath::FastMax(b.z, c.z)));
        return BoxReaches(box, centre, r);
    }

    // The light's sphere in a placement's own space (placements turn, move and scale evenly: WMOs and
    // doodads), so triangles are tested where they are and only the reaching ones are moved into the world.
    // Moving every vertex of every group and doodad in reach first was most of a map's cost (Stormwind:
    // milliseconds a map for a few hundred triangles, 2026-11-05).
    void LocalSphere(const C44Matrix& placement, const C3Vector& centre, float radius, C3Vector& localCentre, float& localRadius) {
        const C44Matrix inverse = placement.Inverse();
        localCentre = centre * inverse;
        const float scale = Length(Dir(C3Vector(1.0f, 0.0f, 0.0f), placement));
        localRadius = radius / (scale > 1e-4f && std::isfinite(scale) ? scale : 1.0f);
    }

    // A WMO group's triangles that can cast (not collision-only, not see-through), indexed by a coarse
    // grid in the group's own space, built the first time a light needs the group. A light then tests
    // the triangles of the cells its sphere reaches, not every triangle of the group: the walk through a
    // Stormwind group's tens of thousands of triangles per light was most of a map's cost (2.7 of 3.5 ms
    // gathering while walking, 2026-11-05). Rebuilt when the group's arrays change.
    struct GroupIndex {
        const void* vertices = nullptr;
        const void* indices = nullptr;
        int32_t vertexCount = 0;
        int32_t triangleCount = 0;
        C3Vector min;
        float cell = 8.0f;
        int32_t nx = 1, ny = 1, nz = 1;
        std::vector<uint32_t> start;    // per cell: its first entry in tris (cells + 1)
        std::vector<uint32_t> tris;     // triangle numbers by cell
        std::vector<uint32_t> stamp;    // per triangle: the query it was last tested in
        uint32_t query = 0;
    };
    std::unordered_map<const CMapObjGroup*, GroupIndex> s_groupIndex;
    constexpr int32_t kGroupCellsPerAxis = 32;

    GroupIndex& IndexFor(const CMapObj* obj, const CMapObjGroup* group) {
        if (s_groupIndex.size() > 8192) {
            s_groupIndex.clear();
        }

        GroupIndex& x = s_groupIndex[group];

        if (x.vertices == group->m_vertexList && x.indices == group->m_indices && x.vertexCount == group->m_vertexListCount &&
            x.triangleCount == std::min(group->m_indicesCount / 3, group->m_polyListSize)) {
            return x;
        }

        x = GroupIndex{};
        x.vertices = group->m_vertexList;
        x.indices = group->m_indices;
        x.vertexCount = group->m_vertexListCount;
        x.triangleCount = std::min(group->m_indicesCount / 3, group->m_polyListSize);
        const C3Vector* v = group->m_vertexList;
        const uint32_t vertices = static_cast<uint32_t>(std::max(group->m_vertexListCount, 0));
        C3Vector lo(1e30f, 1e30f, 1e30f), hi(-1e30f, -1e30f, -1e30f);

        for (uint32_t i = 0; i < vertices; i++) {
            lo = C3Vector(fastmath::FastMin(lo.x, v[i].x), fastmath::FastMin(lo.y, v[i].y), fastmath::FastMin(lo.z, v[i].z));
            hi = C3Vector(fastmath::FastMax(hi.x, v[i].x), fastmath::FastMax(hi.y, v[i].y), fastmath::FastMax(hi.z, v[i].z));
        }

        if (!vertices) {
            lo = hi = C3Vector(0.0f, 0.0f, 0.0f);
        }

        const float extent = fastmath::FastMax(hi.x - lo.x, fastmath::FastMax(hi.y - lo.y, hi.z - lo.z));
        x.min = lo;
        x.cell = fastmath::FastMax(4.0f, extent / kGroupCellsPerAxis);
        x.nx = std::min(kGroupCellsPerAxis, static_cast<int32_t>((hi.x - lo.x) / x.cell) + 1);
        x.ny = std::min(kGroupCellsPerAxis, static_cast<int32_t>((hi.y - lo.y) / x.cell) + 1);
        x.nz = std::min(kGroupCellsPerAxis, static_cast<int32_t>((hi.z - lo.z) / x.cell) + 1);
        const size_t cells = static_cast<size_t>(x.nx) * x.ny * x.nz;
        x.start.assign(cells + 1, 0);
        x.stamp.assign(static_cast<size_t>(std::max(x.triangleCount, 0)), 0);

        // The cells a casting triangle's box covers, counted, then filled (two passes).
        const auto cover = [&](int32_t t, int32_t c[6]) {
            const SMOPoly& poly = group->m_polyList[t];

            // (Material flag 0x100: casts no shadow, as Cataclysm's sun shadow skips it - the casino's grates, 24 materials
            // in patch-V's retail WMOs.)
            // Alpha-blended materials (2) cast through their texture like alpha-keyed ones (a dragonskin roof is blended
            // but solid; glass is mostly under the cut); additive and the other blends cast nothing.
            if (poly.m_materialId == SMOPoly::kNoMaterial || poly.m_materialId >= static_cast<uint32_t>(obj->m_materialsCount) ||
                (obj->m_materialList && (obj->m_materialList[poly.m_materialId].m_blendMode >= 3 ||
                                         (obj->m_materialList[poly.m_materialId].m_flags & 0x100)))) {
                return false;
            }

            const uint16_t* i = &group->m_indices[t * 3];

            if (i[0] >= vertices || i[1] >= vertices || i[2] >= vertices) {
                return false;
            }

            const C3Vector& a = v[i[0]];
            const C3Vector& b = v[i[1]];
            const C3Vector& d = v[i[2]];
            const float lx = fastmath::FastMin(a.x, fastmath::FastMin(b.x, d.x)), ly = fastmath::FastMin(a.y, fastmath::FastMin(b.y, d.y)), lz = fastmath::FastMin(a.z, fastmath::FastMin(b.z, d.z));
            const float hx = fastmath::FastMax(a.x, fastmath::FastMax(b.x, d.x)), hy = fastmath::FastMax(a.y, fastmath::FastMax(b.y, d.y)), hz = fastmath::FastMax(a.z, fastmath::FastMax(b.z, d.z));
            c[0] = std::clamp(static_cast<int32_t>((lx - x.min.x) / x.cell), 0, x.nx - 1);
            c[1] = std::clamp(static_cast<int32_t>((ly - x.min.y) / x.cell), 0, x.ny - 1);
            c[2] = std::clamp(static_cast<int32_t>((lz - x.min.z) / x.cell), 0, x.nz - 1);
            c[3] = std::clamp(static_cast<int32_t>((hx - x.min.x) / x.cell), 0, x.nx - 1);
            c[4] = std::clamp(static_cast<int32_t>((hy - x.min.y) / x.cell), 0, x.ny - 1);
            c[5] = std::clamp(static_cast<int32_t>((hz - x.min.z) / x.cell), 0, x.nz - 1);
            return true;
        };
        const auto cellOf = [&](int32_t cx, int32_t cy, int32_t cz) { return (static_cast<size_t>(cz) * x.ny + cy) * x.nx + cx; };
        int32_t c[6];

        for (int32_t t = 0; t < x.triangleCount; t++) {
            if (!cover(t, c)) continue;

            for (int32_t cz = c[2]; cz <= c[5]; cz++)
                for (int32_t cy = c[1]; cy <= c[4]; cy++)
                    for (int32_t cx = c[0]; cx <= c[3]; cx++) x.start[cellOf(cx, cy, cz) + 1]++;
        }

        for (size_t k = 1; k <= cells; k++) {
            x.start[k] += x.start[k - 1];
        }

        x.tris.resize(x.start[cells]);
        std::vector<uint32_t> fill(x.start.begin(), x.start.end() - 1);

        for (int32_t t = 0; t < x.triangleCount; t++) {
            if (!cover(t, c)) continue;

            for (int32_t cz = c[2]; cz <= c[5]; cz++)
                for (int32_t cy = c[1]; cy <= c[4]; cy++)
                    for (int32_t cx = c[0]; cx <= c[3]; cx++) x.tris[fill[cellOf(cx, cy, cz)]++] = static_cast<uint32_t>(t);
        }

        return x;
    }

    uint32_t Mix(uint32_t h, uint64_t v) {
        for (int i = 0; i < 8; i++, v >>= 8) {
            h = (h ^ static_cast<uint32_t>(v & 0xFF)) * 16777619u;
        }

        return h;
    }

    struct Gathered {
        std::vector<float>* out = nullptr;   // null: the signature only; else 5 floats a vertex (xyz, uv)
        std::vector<ShadowPart>* parts = nullptr; // the job's runs (from partBase on), with out
        size_t partBase = 0;
        C3Vector centre;
        float radius = 0.0f;
        uint32_t limit = 0;                  // vertices at most (out's size may grow by that much)
        uint32_t added = 0;
        bool truncated = false;
        std::unordered_set<const void*>* doodads = nullptr;  // the doodads taken so far (linked from several chunks)
        uint32_t doodadCount = 0;

        // A triangle; with a texture, alpha-keyed by it at the texture coordinates `uv`.
        void Add(const C3Vector& a, const C3Vector& b, const C3Vector& c, CGxTex* texture = nullptr, const C2Vector* uv = nullptr) {
            if (added + 3 > limit) {
                truncated = true;
                return;
            }

            if (parts->size() == partBase || parts->back().texture != texture) {
                parts->push_back(ShadowPart{ added, 0, texture });
            }

            const C3Vector v[3] = { a - centre, b - centre, c - centre };

            for (int k = 0; k < 3; k++) {
                out->push_back(v[k].x);
                out->push_back(v[k].y);
                out->push_back(v[k].z);
                out->push_back(uv ? uv[k].x : 0.0f);
                out->push_back(uv ? uv[k].y : 0.0f);
            }

            parts->back().vertexCount += 3;
            added += 3;
        }
    };

    bool Holds(const CAaBox& b, const C3Vector& p, float margin) {
        return p.x >= b.b.x - margin && p.x <= b.t.x + margin && p.y >= b.b.y - margin && p.y <= b.t.y + margin && p.z >= b.b.z - margin && p.z <= b.t.z + margin;
    }

    // A placed doodad's solid, alpha-keyed and alpha-blended batches (additive ones: glows, flames cast nothing), at
    // rest through its placement. Its alpha-keyed textures' readiness goes into the signature (a map drawn
    // before they loaded is drawn again).
    uint32_t AddModel(Gathered& g, CM2Model* model, const C44Matrix& placement, uint32_t h) {
        SXC::Profiler::Scope p(SXC::Profiler::kShadowModels);
        const M2Data* data = model->m_shared->m_data;
        const M2SkinProfile* skin = model->m_shared->m_skinData;
        static std::vector<uint8_t> sectionDone;
        sectionDone.assign(skin->m_skinSections.m_count, 0);
        C3Vector localCentre;
        float localRadius = 0.0f;

        if (g.out) {
            LocalSphere(placement, g.centre, g.radius, localCentre, localRadius);
        }

        // A skin vertex's position in the model's space (the origin for one out of range).
        const auto local = [&](uint16_t v) {
            const uint16_t global = v < skin->m_vertices.m_count ? skin->m_vertices[v] : 0xFFFF;
            return global < data->m_vertices.m_count ? data->m_vertices[global].m_position : C3Vector(0.0f, 0.0f, 0.0f);
        };

        for (uint32_t b = 0; b < skin->m_batches.m_count; b++) {
            const M2Batch& batch = skin->m_batches[b];

            if (batch.m_materialIndex >= data->m_materials.m_count || batch.m_skinSectionIndex >= skin->m_skinSections.m_count) {
                continue;
            }

            const uint16_t blend = data->m_materials[batch.m_materialIndex].m_blendMode;

            // Additive and modulating parts (glows, flames) cast nothing; alpha-blended ones (fence panes, nets;
            // glass is mostly under the cut) cast where their texture is at least half opaque, as alpha-keyed ones.
            if (blend >= 3 || sectionDone[batch.m_skinSectionIndex]) {
                continue;
            }

            CGxTex* texture = nullptr;

            if (blend == 1 || blend == 2) {
                const uint32_t combo = batch.m_textureComboIndex < data->m_textureCombos.m_count ? data->m_textureCombos[batch.m_textureComboIndex] : 0xFFFF;
                CTexture* t = combo < data->m_textures.m_count && model->m_textures ? model->m_textures[combo] : nullptr;
                texture = t ? TextureGetGxTex(t, 0, nullptr) : nullptr;
                h = Mix(h, texture ? 5 : 6);

                if (!texture) {
                    continue;   // not loaded yet: nothing rather than a solid blob
                }
            }

            sectionDone[batch.m_skinSectionIndex] = 1;

            if (!g.out) {
                continue;
            }

            const M2SkinSection& section = skin->m_skinSections[batch.m_skinSectionIndex];
            const uint32_t end = std::min<uint32_t>(section.m_indexStart + section.m_indexCount, skin->m_indices.m_count);

            for (uint32_t k = section.m_indexStart; k + 2 < end; k += 3) {
                const uint16_t i0 = skin->m_indices[k], i1 = skin->m_indices[k + 1], i2 = skin->m_indices[k + 2];

                if (i0 >= skin->m_vertices.m_count || i1 >= skin->m_vertices.m_count || i2 >= skin->m_vertices.m_count) {
                    continue;
                }

                const C3Vector l0 = local(i0), l1 = local(i1), l2 = local(i2);

                if (!TriangleReaches(l0, l1, l2, localCentre, localRadius)) {
                    continue;
                }

                if (texture) {
                    const C2Vector uv[3] = { data->m_vertices[skin->m_vertices[i0]].m_texcoord[0], data->m_vertices[skin->m_vertices[i1]].m_texcoord[0],
                                             data->m_vertices[skin->m_vertices[i2]].m_texcoord[0] };
                    g.Add(l0 * placement, l1 * placement, l2 * placement, texture, uv);
                } else {
                    g.Add(l0 * placement, l1 * placement, l2 * placement);
                }
            }
        }

        return h;
    }

    void GatherDoodad(Gathered& g, const CMapBaseObjLink* link, uint32_t& h);

    // Game objects the server spawned (chairs, braziers, mailboxes, lamp posts: in no chunk's or WMO group's
    // doodad list), collected once per frame for the shadow maps: the model and its box in the world.
    // Doors, transports and destructible buildings move or are WMOs: left out.
    struct CasterObject {
        CM2Model* model;
        CAaBox box;
        uint64_t guid;
    };
    std::vector<CasterObject> s_objects;

    int32_t CollectObject(WOWGUID guid, void* param) {
        CGObject_C* object = ClntObjMgrObjectPtr(guid, TYPE_GAMEOBJECT, __FILE__, __LINE__);

        if (!object) {
            return 1;
        }

        const CGGameObjectData* data = static_cast<CGGameObject_C*>(object)->m_gameObject;
        const int type = data ? data->m_typeID : -1;

        if (type < 0 || type == 0 || type == 11 || type == 15 || type == 33) {  // door, transport, map object transport, destructible building
            return 1;
        }

        CM2Model* model = object->GetObjectModel();

        if (!model || !model->m_shared || !model->m_shared->m_data) {
            return 1;
        }

        const CAaBox& e = model->m_shared->m_data->m_bounds.m_extent;
        CasterObject o;
        o.model = model;
        o.guid = guid.m_guid;
        o.box.b = C3Vector(1e30f, 1e30f, 1e30f);
        o.box.t = C3Vector(-1e30f, -1e30f, -1e30f);

        for (int k = 0; k < 8; k++) {
            const C3Vector corner = C3Vector(k & 1 ? e.t.x : e.b.x, k & 2 ? e.t.y : e.b.y, k & 4 ? e.t.z : e.b.z) * model->m_worldTransform;
            o.box.b = C3Vector(fastmath::FastMin(o.box.b.x, corner.x), fastmath::FastMin(o.box.b.y, corner.y), fastmath::FastMin(o.box.b.z, corner.z));
            o.box.t = C3Vector(fastmath::FastMax(o.box.t.x, corner.x), fastmath::FastMax(o.box.t.y, corner.y), fastmath::FastMax(o.box.t.z, corner.z));
        }

        static_cast<std::vector<CasterObject>*>(param)->push_back(o);
        return 1;
    }

    // What a light's map is drawn from (into g.out when set); the surroundings' signature either way.
    uint32_t Gather(Gathered& g) {
        uint32_t h = 2166136261u;
        static std::unordered_set<const void*> doodads;
        doodads.clear();
        g.doodads = &doodads;
        const bool withDoodads = s_settings.shadow_doodads != WXL_FALSE;
        SXC::Profiler::Enter(SXC::Profiler::kShadowWmo);

        for (CMapObjDef* def = CMap::mapObjDefHash.m_fulllist.Head(); def; def = CMap::mapObjDefHash.m_fulllist.Next(def)) {
            if ((static_cast<uint32_t>(def->m_flags) & 0x20) || !BoxReaches(def->m_bbox, g.centre, g.radius)) {
                continue;
            }

            CMapObj* obj = def->m_owner;
            h = Mix(h, reinterpret_cast<uintptr_t>(def));

            if (!obj || !obj->m_isGroupLoaded) {
                h = Mix(h, 1);
                continue;
            }

            C3Vector localCentre;
            float localRadius = 0.0f;

            if (g.out) {
                LocalSphere(def->m_mat, g.centre, g.radius, localCentre, localRadius);
            }

            for (CMapBaseObjLink* link = def->m_mapObjDefGroupLinkList.Head(); link; link = def->m_mapObjDefGroupLinkList.Next(link)) {
                CMapObjDefGroup* defGroup = static_cast<CMapObjDefGroup*>(link->m_owner);

                if (!defGroup || !BoxReaches(defGroup->m_bbox, g.centre, g.radius)) {
                    continue;
                }

                for (CMapBaseObjLink* d = withDoodads ? defGroup->m_doodadDefLinkList.Head() : nullptr; d; d = defGroup->m_doodadDefLinkList.Next(d)) {
                    GatherDoodad(g, d, h);
                }

                CMapObjGroup* group = obj->GetGroup(defGroup->m_groupNum, 0);
                h = Mix(h, group ? reinterpret_cast<uintptr_t>(group) : 2);

                // Alpha-keyed and blended materials cast through their texture (cut at half opaque, as the models'):
                // the texture per material, its readiness in the signature (a map drawn before it loaded is drawn
                // again); a triangle whose texture isn't there yet casts nothing rather than a solid blob.
                static std::vector<CGxTex*> materialTexture;
                materialTexture.assign(obj->m_materialList ? static_cast<size_t>(std::max(obj->m_materialsCount, 0)) : 0, nullptr);

                for (int32_t b = 0; group && b < group->m_batchListCount; b++) {
                    const uint32_t m = group->m_batchList[b].m_material;

                    if (m >= materialTexture.size() || obj->m_materialList[m].m_blendMode < 1 || obj->m_materialList[m].m_blendMode > 2) {
                        continue;
                    }

                    if (!materialTexture[m]) {
                        materialTexture[m] = TextureGetGxTex(obj->m_materialList[m].Textures()[0], 0, nullptr);
                    }

                    h = Mix(h, materialTexture[m] ? 5 : 6);
                }

                if (!g.out || !group || !group->m_vertexList || !group->m_indices || !group->m_polyList || group->m_vertexListCount <= 0) {
                    continue;
                }

                const C2Vector* uvs = group->m_textureVertexList;
                const uint32_t uvCount = uvs ? static_cast<uint32_t>(std::max(group->m_textureVertexListCount, 0)) : 0;

                // The triangles of the cells the light's sphere reaches (GroupIndex; casting ones only), each once.
                const C3Vector* local = group->m_vertexList;
                GroupIndex& index = IndexFor(obj, group);

                if (++index.query == 0) {
                    std::fill(index.stamp.begin(), index.stamp.end(), 0u);
                    index.query = 1;
                }

                const auto clampCell = [&](float value, float origin, int32_t n) {
                    return std::clamp(static_cast<int32_t>(fastmath::FastFloor((value - origin) / index.cell)), 0, n - 1);
                };
                const int32_t x0 = clampCell(localCentre.x - localRadius, index.min.x, index.nx), x1 = clampCell(localCentre.x + localRadius, index.min.x, index.nx);
                const int32_t y0 = clampCell(localCentre.y - localRadius, index.min.y, index.ny), y1 = clampCell(localCentre.y + localRadius, index.min.y, index.ny);
                const int32_t z0 = clampCell(localCentre.z - localRadius, index.min.z, index.nz), z1 = clampCell(localCentre.z + localRadius, index.min.z, index.nz);

                for (int32_t cz = z0; cz <= z1; cz++) {
                    for (int32_t cy = y0; cy <= y1; cy++) {
                        for (int32_t cx = x0; cx <= x1; cx++) {
                            const size_t cell = (static_cast<size_t>(cz) * index.ny + cy) * index.nx + cx;

                            for (uint32_t e = index.start[cell]; e < index.start[cell + 1]; e++) {
                                const uint32_t t = index.tris[e];

                                if (index.stamp[t] == index.query) {
                                    continue;
                                }

                                index.stamp[t] = index.query;
                                const uint16_t* i = &group->m_indices[t * 3];

                                if (!TriangleReaches(local[i[0]], local[i[1]], local[i[2]], localCentre, localRadius)) {
                                    continue;
                                }

                                const uint32_t m = group->m_polyList[t].m_materialId;
                                const uint16_t blend = m < materialTexture.size() ? obj->m_materialList[m].m_blendMode : 0;

                                if (blend == 1 || blend == 2) {
                                    CGxTex* texture = materialTexture[m];

                                    if (!texture || i[0] >= uvCount || i[1] >= uvCount || i[2] >= uvCount) {
                                        continue;
                                    }

                                    const C2Vector uv[3] = { uvs[i[0]], uvs[i[1]], uvs[i[2]] };
                                    g.Add(local[i[0]] * def->m_mat, local[i[1]] * def->m_mat, local[i[2]] * def->m_mat, texture, uv);
                                } else {
                                    g.Add(local[i[0]] * def->m_mat, local[i[1]] * def->m_mat, local[i[2]] * def->m_mat);
                                }
                            }
                        }
                    }
                }
            }
        }

        SXC::Profiler::Leave(SXC::Profiler::kShadowWmo);
        SXC::Profiler::Enter(SXC::Profiler::kShadowTerrain);

        for (CMapChunk* chunk = CMap::s_mapChunkList.Head(); chunk; chunk = CMap::s_mapChunkList.Next(chunk)) {
            if (!chunk->m_height || !chunk->m_header) {
                continue;
            }

            // Its box's x and y are its place on the map; its heights may not be in z yet.
            CAaBox box = chunk->m_bbox;

            if (!(box.b.z <= box.t.z)) {
                box.b.z = -1e9f;
                box.t.z = 1e9f;
            }

            if (!BoxReaches(box, g.centre, g.radius)) {
                continue;
            }

            h = Mix(h, reinterpret_cast<uintptr_t>(chunk));

            for (CMapBaseObjLink* d = withDoodads ? chunk->m_doodadDefLinkList.Head() : nullptr; d; d = chunk->m_doodadDefLinkList.Next(d)) {
                GatherDoodad(g, d, h);
            }

            if (!g.out) {
                continue;
            }

            const uint32_t holes = chunk->m_header->m_holes;

            // 9 x 9 outer vertices with 8 x 8 inner ones between them (rows of 9 then 8): each cell is
            // four triangles around its inner vertex.
            for (int32_t y = 0; y < 8; y++) {
                for (int32_t x = 0; x < 8; x++) {
                    if (holes & CMap::s_holeMask[4 * (y >> 1) + (x >> 1)]) {
                        continue;
                    }

                    C3Vector a, b, c, d, e;
                    chunk->GetVertexPosition(17 * y + x, &a);
                    chunk->GetVertexPosition(17 * y + x + 1, &b);
                    chunk->GetVertexPosition(17 * y + 9 + x, &c);
                    chunk->GetVertexPosition(17 * (y + 1) + x, &d);
                    chunk->GetVertexPosition(17 * (y + 1) + x + 1, &e);
                    const C3Vector* tris[4][3] = { { &a, &b, &c }, { &b, &e, &c }, { &e, &d, &c }, { &d, &a, &c } };

                    for (const auto& t : tris) {
                        if (TriangleReaches(*t[0], *t[1], *t[2], g.centre, g.radius)) {
                            g.Add(*t[0], *t[1], *t[2]);
                        }
                    }
                }
            }
        }

        SXC::Profiler::Leave(SXC::Profiler::kShadowTerrain);

        // The game objects (this frame's, collected by AssignShadows), as the doodads: where one stands goes
        // into the signature too (one put down or moved: the map again).
        for (const CasterObject& o : s_objects) {   // empty without doodads casting
            if (!BoxReaches(o.box, g.centre, g.radius) || Holds(o.box, g.centre, 0.1f)) {
                continue;
            }

            CM2Model* model = o.model;
            const bool ready = model->m_shared && model->m_shared->m_data && model->m_shared->m_skinData && model->IsLoaded(0, 0);
            const C44Matrix& at = model->m_worldTransform;
            h = Mix(h, o.guid);
            h = Mix(h, ready ? 3 : 4);
            h = Mix(h, (static_cast<uint64_t>(static_cast<int64_t>(at.d0 * 4.0f)) << 42) ^ (static_cast<uint64_t>(static_cast<int64_t>(at.d1 * 4.0f)) << 21)
                           ^ static_cast<uint64_t>(static_cast<int64_t>(at.d2 * 4.0f)));

            if (ready) {
                g.doodadCount++;
                h = AddModel(g, model, at, h);
            }
        }

        return h;
    }

    // A placed doodad (linked from the terrain chunks it stands on and the WMO groups it is in: units, game
    // objects and held items never are), once per gathering, except the light's own: a lantern's or a
    // torch's box holds its light. (CMap::doodadDefList is only the queue of doodads still loading.)
    void GatherDoodad(Gathered& g, const CMapBaseObjLink* link, uint32_t& h) {
        CMapDoodadDef* def = static_cast<CMapDoodadDef*>(link->m_owner);

        // The cheap tests before the set (a city's groups link hundreds of doodads each). A hidden doodad (a doodad set
        // switched off: game objects, transports, the Ray panel's set switch) casts nothing - and leaves the signature,
        // so the cached map is drawn again.
        if (!def || !def->m_model || (def->m_flags & MAPOBJ_FLAG_DISABLED) || !BoxReaches(def->m_bbox, g.centre, g.radius) ||
            Holds(def->m_bbox, g.centre, 0.1f) || !g.doodads->insert(def).second) {
            return;
        }

        CM2Model* model = def->m_model;

        const bool ready = model->m_shared && model->m_shared->m_data && model->m_shared->m_skinData && model->IsLoaded(0, 0);
        h = Mix(h, reinterpret_cast<uintptr_t>(def));
        h = Mix(h, ready ? 3 : 4);

        if (ready) {
            g.doodadCount++;
            h = AddModel(g, model, def->m_mat, h);
        }
    }

    // Which drawn lights get a shadow map this frame, and which maps are drawn. Lights in s_lights,
    // s_lightFound filled; sets GpuLight::shadow, fills s_shadowJobs.
    void AssignShadows(uint32_t nowMs) {
        s_shadowJobs.clear();
        s_shadowJobSlots.clear();
        s_shadowVertices.clear();
        s_shadowParts.clear();
        s_stats.shadow_slots = s_shadowSlotCount;
        s_shadowFrame++;

        if (!s_settings.shadows || !s_shadowSlotCount) {
            return;
        }

        if (s_shadowSlots.size() != s_shadowSlotCount) {
            s_shadowSlots.assign(s_shadowSlotCount, ShadowSlot{});
        }

        // The game objects that cast, for this frame's gatherings.
        s_objects.clear();

        // FlashWOW: not once the object manager is gone (a disconnect destroys it before the world's scene, and
        // ClntObjMgrEnumVisibleObjects doesn't check).
        if (s_settings.shadow_doodads != WXL_FALSE && ClntObjMgrGetActivePlayer().m_guid) {
            SXC::Profiler::Scope p(SXC::Profiler::kShadowObjects);
            ClntObjMgrEnumVisibleObjects(&CollectObject, &s_objects);
        }

        // Where each keyed light stands.
        if (s_anchors.size() > 4096) {
            for (auto it = s_anchors.begin(); it != s_anchors.end();) {
                it = nowMs - it->second.seenMs > 10000 ? s_anchors.erase(it) : std::next(it);
            }
        }

        struct Candidate {
            float score;
            uint32_t light;
        };
        static std::vector<Candidate> candidates;
        candidates.clear();
        static std::unordered_map<uint64_t, uint32_t> slotOf;
        slotOf.clear();

        for (uint32_t s = 0; s < s_shadowSlots.size(); s++) {
            if (s_shadowSlots[s].key) {
                slotOf[s_shadowSlots[s].key] = s;
            }
        }

        for (uint32_t i = 0; i < s_lights.size(); i++) {
            const Found& f = s_found[s_lightFound[i]];

            if (!f.key || !f.still) {
                continue;
            }

            Anchor& a = s_anchors[f.key];
            const C3Vector moved = f.pos - a.at;

            if (!a.seenMs || moved.x * moved.x + moved.y * moved.y + moved.z * moved.z > kShadowMoved * kShadowMoved) {
                a.at = f.pos;
                a.sinceMs = nowMs;
            }

            a.seenMs = nowMs;

            if (nowMs - a.sinceMs < kShadowSettleMs) {
                s_stats.shadow_waiting++;
                continue;
            }

            const auto held = slotOf.find(f.key);
            const bool hasMap = held != slotOf.end() && s_shadowSlots[held->second].valid;
            candidates.push_back(Candidate{ f.distance - (hasMap ? kShadowKeepBonus : 0.0f), i });
        }

        const uint32_t wanted = std::min(static_cast<uint32_t>(std::max(s_settings.shadow_count, 0)), s_shadowSlotCount);

        if (candidates.size() > wanted) {
            std::nth_element(candidates.begin(), candidates.begin() + wanted, candidates.end(),
                             [](const Candidate& a, const Candidate& b) { return a.score < b.score; });
            candidates.resize(wanted);
        }

        std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.score < b.score; });

        // The chosen keep their slots this frame (marked first, so a newcomer never takes one of theirs).
        for (const Candidate& c : candidates) {
            const auto held = slotOf.find(s_found[s_lightFound[c.light]].key);

            if (held != slotOf.end()) {
                s_shadowSlots[held->second].usedFrame = s_shadowFrame;
            }
        }

        const uint32_t updates = static_cast<uint32_t>(std::max(s_settings.shadow_updates, 0));
        uint32_t checks = 0;
        const auto gatherStart = std::chrono::steady_clock::now();
        std::vector<std::pair<size_t, uint32_t>> ranges; // per job: first float, vertex count
        std::vector<size_t> partRanges;                  // per job: its first part

        for (const Candidate& c : candidates) {
            GpuLight& light = s_lights[c.light];
            const Found& f = s_found[s_lightFound[c.light]];
            const float radius = 1.0f / light.invRadius;
            const auto held = slotOf.find(f.key);
            uint32_t slot = 0;
            bool draw = false, usable = false;
            const char* why = nullptr;   // why its map is drawn (the redraw log, below)

            if (held != slotOf.end()) {
                slot = held->second;
                ShadowSlot& s = s_shadowSlots[slot];
                const C3Vector d = f.pos - s.pos;
                const bool moved = d.x * d.x + d.y * d.y + d.z * d.z > kShadowMoved * kShadowMoved || std::fabs(s.radius - radius) > kShadowRadiusSlack * s.radius;
                usable = s.valid && !moved;
                draw = !usable;
                why = !s.valid ? "its map was dropped (not drawn last time)" : (moved ? "the light moved or changed radius" : nullptr);

                // Its surroundings, now and then (an old map still serves while a new one waits).
                if (usable && nowMs >= s.checkMs && checks < kShadowChecksPerFrame) {
                    checks++;
                    s.checkMs = nowMs + 2000 + static_cast<uint32_t>(f.key % 1000);
                    Gathered sig;
                    sig.centre = s.pos;
                    sig.radius = s.radius;
                    SXC::Profiler::Scope p(SXC::Profiler::kShadowChecks);
                    SXC::Profiler::CountDraw(0);   // the row's draws: checks run
                    draw = Gather(sig) != s.signature;
                    why = draw ? (s.signature == 0 ? "a texture was still loading last time" : "its surroundings changed") : why;

                    if (!draw) {
                        s.incomplete = 0;   // the last map came out whole
                    }
                }
            } else {
                // A free slot, else the one unused longest (never one chosen this frame).
                uint32_t best = UINT32_MAX;

                for (uint32_t s = 0; s < s_shadowSlots.size(); s++) {
                    const ShadowSlot& o = s_shadowSlots[s];

                    if (o.usedFrame == s_shadowFrame) {
                        continue;
                    }

                    if (best == UINT32_MAX || !o.key || (s_shadowSlots[best].key && o.usedFrame < s_shadowSlots[best].usedFrame)) {
                        best = s;

                        if (!o.key) {
                            break;
                        }
                    }
                }

                if (best == UINT32_MAX) {
                    continue;
                }

                slot = best;
                ShadowSlot& s = s_shadowSlots[slot];
                why = s.key ? "a new light took the slot of one unused longest" : "a new light, a free slot";
                slotOf.erase(s.key);
                s = ShadowSlot{};
                s.key = f.key;
                slotOf[f.key] = slot;
                draw = true;
            }

            ShadowSlot& s = s_shadowSlots[slot];
            s.usedFrame = s_shadowFrame;

            // A frame gathers for kShadowGatherBudgetMs (always one map): the rest wait for the next frames,
            // the old maps (or none) meanwhile.
            const bool inBudget = s_shadowJobs.empty() || std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - gatherStart).count() < kShadowGatherBudgetMs;

            if (draw && inBudget && s_shadowJobs.size() < updates && s_shadowVertices.size() / 5 < s_shadowMaxVertices) {
                Gathered g;
                g.out = &s_shadowVertices;
                g.centre = f.pos;
                g.radius = radius;
                g.limit = std::min(kShadowMaxPerLight, s_shadowMaxVertices - static_cast<uint32_t>(s_shadowVertices.size() / 5));
                g.parts = &s_shadowParts;
                g.partBase = s_shadowParts.size();
                const size_t first = s_shadowVertices.size();
                SXC::Profiler::Enter(SXC::Profiler::kShadowGather);
                s.signature = Gather(g);
                SXC::Profiler::CountDraw(g.added / 3);   // the row's draws: maps gathered, ktris: their triangles
                SXC::Profiler::Leave(SXC::Profiler::kShadowGather);

                // FlashWOW: why maps are drawn while nothing moves (Goldshire: 1 to 2 a frame standing still).
                // Each light at most once per 10 s, 300 lines a session.
                {
                    static std::unordered_map<uint64_t, uint32_t> s_loggedMs;
                    static uint32_t s_lines = 0;
                    auto& last = s_loggedMs[f.key];

                    if (s_lines < 300 && (!last || nowMs - last > 10000)) {
                        last = nowMs ? nowMs : 1;
                        s_lines++;
                        SXC::Log("lights: shadow map for the light at %.1f %.1f %.1f (key %016llx, slot %u, %.1f yd away): %s; %u triangles", f.pos.x, f.pos.y,
                                 f.pos.z, static_cast<unsigned long long>(f.key), slot, f.distance, why ? why : "?", g.added / 3);
                    }
                }

                if (g.truncated) {
                    SXC::LogOnce("lights-shadow-full", "lights: a shadow map was cut short at %u triangles (light at %.1f %.1f %.1f, radius %.1f)", g.added / 3, f.pos.x,
                                 f.pos.y, f.pos.z, radius);
                }

                s.pos = f.pos;
                s.radius = radius;
                s.valid = true;
                s.checkMs = nowMs + 2000 + static_cast<uint32_t>(f.key % 1000);
                s_shadowJobs.push_back(ShadowJob{ slot, radius, nullptr, g.added, nullptr, static_cast<uint32_t>(s_shadowParts.size() - g.partBase) });
                s_shadowJobSlots.push_back(slot);
                ranges.emplace_back(first, g.added);
                partRanges.push_back(g.partBase);
                s_stats.shadow_draws++;
                s_stats.shadow_triangles += g.added / 3;
                s_stats.shadow_doodads += g.doodadCount;
                usable = true;
            } else if (draw && !usable) {
                s_stats.shadow_waiting++;
            }

            if (usable) {
                light.shadow = static_cast<float>(slot + 1);
                // The map's radius, which its depths were drawn for (Lights.glsl reads them with the light's
                // radius): a light whose radius pulses within kShadowRadiusSlack keeps its map's.
                light.invRadius = 1.0f / fastmath::FastMax(s_shadowSlots[slot].radius, 0.5f);
                s_stats.shadowed++;
            }
        }

        // The vertices are all in place: point the jobs at them.
        for (size_t j = 0; j < s_shadowJobs.size(); j++) {
            s_shadowJobs[j].vertices = ranges[j].second ? s_shadowVertices.data() + ranges[j].first : nullptr;
            s_shadowJobs[j].parts = s_shadowJobs[j].partCount ? s_shadowParts.data() + partRanges[j] : nullptr;
        }
    }

    // --- the service -------------------------------------------------------------------------------
    wxl_bool WXL_CALL Available() { return s_available ? WXL_TRUE : WXL_FALSE; }

    void WXL_CALL SetSettings(const sxc_lights_settings* settings) {
        if (!settings || settings->struct_size < sizeof(sxc_lights_settings)) {
            s_haveSettings = false;
            return;
        }

        s_settings = *settings;
        s_haveSettings = true;
    }

    void WXL_CALL Stats(sxc_lights_stats* out) {
        if (!out || out->struct_size < sizeof(sxc_lights_stats)) {
            return;
        }

        const uint32_t size = out->struct_size;
        *out = s_stats;
        out->struct_size = size;
    }

    const char* WXL_CALL Status() {
        if (!s_available) {
            return "off: this renderer doesn't draw our lights (Vulkan with our terrain shader only)";
        }

        if (!Settled()) {
            return "off: no mod turned them on";
        }

        std::snprintf(s_status, sizeof(s_status),
                      "%u models; their own point lights %u (%u placed by the client this frame; left out on %u models by the table); "
                      "%u table lights (%u at the model's origin: attachment missing)\n"
                      "%u in range, %u merged, %u drawn%s (%u indoors); grid %u x %u cells of %.0f yd, busiest cell %u lights, %u cells over their limit; "
                      "stock terrain lights %s\n"
                      "shadows: %u lights with a map (of %u slots), %u waiting; %u maps drawn this frame (%u triangles, %u doodads)",
                      s_stats.models, s_stats.model_lights, s_stats.placed, s_stats.suppressed, s_stats.table_lights, s_stats.attach_missing,
                      s_stats.in_range, s_stats.merged, s_stats.active, s_stats.dropped ? " (the farthest left out: more than 512)" : "", s_stats.indoor, s_stats.cells,
                      s_stats.cells, s_frame.cellSize, s_stats.busiest_cell, s_stats.full_cells, StockTerrainOff() ? "off" : "on", s_stats.shadowed,
                      s_stats.shadow_slots, s_stats.shadow_waiting, s_stats.shadow_draws, s_stats.shadow_triangles, s_stats.shadow_doodads);
        return s_status;
    }

    void WXL_CALL SetTable(const sxc_lights_kind* kinds, uint32_t kindCount, const sxc_lights_assignment* rows, uint32_t rowCount) {
        s_kinds.assign(kinds && kindCount ? kinds : nullptr, kinds && kindCount ? kinds + kindCount : nullptr);
        s_rows.clear();
        s_byPath.clear();
        s_anyEmitterRows = false;
        std::unordered_map<uint32_t, int> kindIndex;

        for (size_t k = 0; k < s_kinds.size(); k++) {
            kindIndex[s_kinds[k].id] = static_cast<int>(k);
        }

        for (uint32_t r = 0; rows && r < rowCount; r++) {
            Row row;
            row.a = rows[r];
            row.path = Normalize(rows[r].model_path);
            row.a.model_path = nullptr; // not kept: the caller's
            row.condition = rows[r].texture_condition ? TextureName(rows[r].texture_condition) : std::string();
            row.a.texture_condition = nullptr;
            const auto it = kindIndex.find(rows[r].light_id);
            row.kind = rows[r].light_id && it != kindIndex.end() ? it->second : -1;

            if (row.path.empty()) {
                continue;
            }

            s_anyEmitterRows = s_anyEmitterRows || row.a.emitter_id != 0;
            s_byPath[row.path].push_back(static_cast<uint32_t>(s_rows.size()));
            s_rows.push_back(std::move(row));
        }

        s_tableGeneration++;
        s_missingRows.clear();
    }

    // --- the light editor's queries ----------------------------------------------------------------
    // Every model of the world scene and the models hanging on them, with where its origin is.
    struct SceneModel {
        CM2Model* model;
        C3Vector at;
        bool animated;
    };

    void CollectModels(const CM2Scene* scene, CM2Model* model, int depth, std::vector<SceneModel>& out) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        if (model->m_shared && model->m_shared->m_data && model->IsLoaded(0, 0)) {   // as Visit: loaded models only
            const Placement at{ scene, model, model->m_frameStamp == scene->m_frameStamp };
            C3Vector p;
            float scale = 1.0f;

            if (!Place(at, C3Vector(0.0f, 0.0f, 0.0f), 0, nullptr, p, nullptr, scale)) {
                p = RootOrigin(model);
            }

            out.push_back(SceneModel{ model, p, at.animated });
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            CollectModels(scene, child, depth + 1, out);
        }
    }

    std::deque<std::string> s_names;   // the paths handed out by the last call

    const char* Keep(const char* text) {
        s_names.emplace_back(text ? text : "");
        return s_names.back().c_str();
    }

    uint32_t WXL_CALL ModelsNear(const float pos[3], float range, sxc_lights_model* out, uint32_t max) {
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !pos || !out || !max) {
            return 0;
        }

        static std::vector<SceneModel> models;
        models.clear();

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            CollectModels(scene, model, 0, models);
        }

        const C3Vector centre(pos[0], pos[1], pos[2]);
        static std::vector<std::pair<float, uint32_t>> inRange;
        inRange.clear();

        for (uint32_t i = 0; i < models.size(); i++) {
            const float d = Length(models[i].at - centre);

            if (d <= range) {
                inRange.emplace_back(d, i);
            }
        }

        std::sort(inRange.begin(), inRange.end());
        s_names.clear();
        uint32_t n = 0;

        for (; n < inRange.size() && n < max; n++) {
            const SceneModel& m = models[inRange[n].second];
            const M2Data* data = m.model->m_shared->m_data;
            sxc_lights_model& o = out[n];
            o = sxc_lights_model{};
            o.path = Keep(m.model->m_shared->m_fileName);
            o.parent_path = m.model->m_attachParent && m.model->m_attachParent->m_shared ? Keep(m.model->m_attachParent->m_shared->m_fileName) : nullptr;
            o.pos[0] = m.at.x;
            o.pos[1] = m.at.y;
            o.pos[2] = m.at.z;
            o.distance = inRange[n].first;
            o.bones = data->m_bones.m_count;
            o.attachments = data->m_attachments.m_count;
            o.emitters = data->m_particles.m_count;
            o.own_lights = data->m_lights.m_count;
            o.animated = m.animated ? WXL_TRUE : WXL_FALSE;
        }

        return n;
    }

    // The placed model of file `path` nearest `pos` (valid until the next call), or null.
    const SceneModel* NearestOf(const char* path, const float pos[3]) {
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !path || !pos) {
            return nullptr;
        }

        static std::vector<SceneModel> models;
        models.clear();

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            CollectModels(scene, model, 0, models);
        }

        const std::string wanted = Normalize(path);
        const C3Vector centre(pos[0], pos[1], pos[2]);
        const SceneModel* best = nullptr;
        float bestDistance = 0.0f;

        for (const SceneModel& m : models) {
            const float d = Length(m.at - centre);

            if ((!best || d < bestDistance) && Normalize(m.model->m_shared->m_fileName) == wanted) {
                best = &m;
                bestDistance = d;
            }
        }

        return best;
    }

    wxl_bool WXL_CALL ModelAxes(const char* path, const float pos[3], float axes[9]) {
        const SceneModel* best = axes ? NearestOf(path, pos) : nullptr;

        // An attached model's placement is its parent's bone: not a rotation to hand out.
        if (!best || best->model->m_attachParent) {
            return WXL_FALSE;
        }

        const C44Matrix& w = best->model->m_worldTransform;
        const C3Vector unit[3] = { C3Vector(1.0f, 0.0f, 0.0f), C3Vector(0.0f, 1.0f, 0.0f), C3Vector(0.0f, 0.0f, 1.0f) };

        for (int k = 0; k < 3; k++) {
            const C3Vector a = Dir(unit[k], w);
            const float len = Length(a);

            if (!(len > 1e-6f)) {
                return WXL_FALSE;
            }

            axes[k * 3 + 0] = a.x / len;
            axes[k * 3 + 1] = a.y / len;
            axes[k * 3 + 2] = a.z / len;
        }

        return WXL_TRUE;
    }

    uint32_t WXL_CALL ModelPoints(const char* path, const float pos[3], wxl_bool bones, sxc_lights_point* out, uint32_t max) {
        if (!out || !max) {
            return 0;
        }

        const CM2Scene* scene = World::s_m2Scene;
        const SceneModel* best = NearestOf(path, pos);

        if (!best) {
            return 0;
        }

        const Placement at{ scene, best->model, best->animated };
        const M2Data* data = best->model->m_shared->m_data;
        uint32_t n = 0;

        auto add = [&](uint32_t kind, int32_t index, uint32_t bone, const C3Vector& local) {
            C3Vector p;
            float scale = 1.0f;

            if (n < max && Place(at, local, bone, nullptr, p, nullptr, scale)) {
                out[n++] = sxc_lights_point{ kind, index, bone, { p.x, p.y, p.z } };
            }
        };

        for (uint32_t i = 0; i < data->m_attachments.m_count; i++) {
            const M2Attachment& a = data->m_attachments[i];
            add(SXC_LIGHTS_ATTACH_POINT, static_cast<int32_t>(a.m_id), a.m_bone, a.m_position);
        }

        for (uint32_t i = 0; i < data->m_particles.m_count; i++) {
            add(SXC_LIGHTS_ATTACH_EMITTER, static_cast<int32_t>(i), data->m_particles[i].m_boneIndex, data->m_particles[i].m_position);
        }

        for (uint32_t i = 0; i < data->m_lights.m_count; i++) {
            add(SXC_LIGHTS_POINT_OWN_LIGHT, static_cast<int32_t>(i), data->m_lights[i].m_bone, data->m_lights[i].m_position);
        }

        for (uint32_t i = 0; bones && i < data->m_bones.m_count; i++) {
            add(SXC_LIGHTS_ATTACH_BONE, static_cast<int32_t>(i), i, data->m_bones[i].m_pivot);
        }

        return n;
    }

    uint32_t WXL_CALL ActiveLights(sxc_lights_active* out, uint32_t max) {
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(s_active.size(), out ? max : 0));
        std::copy(s_active.begin(), s_active.begin() + n, out);
        return n;
    }

    uint32_t WXL_CALL MissingRows(uint32_t* out, uint32_t max) {
        uint32_t n = 0;

        for (auto it = s_missingRows.begin(); out && it != s_missingRows.end() && n < max; ++it) {
            out[n++] = *it;
        }

        return n;
    }

    uint32_t WXL_CALL Emitters(sxc_lights_emitter* out, uint32_t max) {
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !s_anyEmitterRows) {
            s_emitters.clear();
            return 0;
        }

        // The lights' gathering of this frame or the last placed them; else (the lights off, another
        // renderer) a walk of the scene for the emitters alone.
        const uint32_t now = scene->m_frameStamp ? scene->m_frameStamp : 1;

        if (!s_emitterStamp || now - s_emitterStamp > 1) {
            s_emitters.clear();
            const C3Vector camera(scene->m_viewInv.d0, scene->m_viewInv.d1, scene->m_viewInv.d2);
            const float range = s_haveSettings ? fastmath::FastMax(s_settings.range, 8.0f) : 256.0f;
            SweepLandings();

            for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
                Visit(scene, model, camera, range, 0, false);
            }

            s_emitterStamp = now;
        }

        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(s_emitters.size(), out ? max : 0));
        std::copy(s_emitters.begin(), s_emitters.begin() + n, out);
        return n;
    }

    void WXL_CALL SetGlows(const sxc_lights_glow* glows, uint32_t count) {
        s_glows.clear();

        for (uint32_t i = 0; glows && i < count; i++) {
            Glow g;
            g.g = glows[i];
            g.texture = glows[i].texture ? TextureName(glows[i].texture) : std::string();
            g.g.texture = nullptr;   // not kept: the caller's
            s_glows[glows[i].id] = std::move(g);
        }
    }

    std::vector<std::string> s_textureList;   // ModelTextures' names (valid until its next call)

    uint32_t WXL_CALL ModelTextures(const char* path, const float pos[3], sxc_lights_texture* out, uint32_t max) {
        const SceneModel* best = out && max ? NearestOf(path, pos) : nullptr;
        const M2Data* data = best ? best->model->m_shared->m_data : nullptr;

        if (!data || !best->model->m_textures) {
            return 0;
        }

        s_textureList.clear();
        s_textureList.reserve(data->m_textures.m_count);
        uint32_t n = 0;

        for (uint32_t i = 0; i < data->m_textures.m_count && i < max; i++) {
            CTexture* texture = best->model->m_textures[i];
            const char* name = texture ? TextureGetFilename(texture) : nullptr;
            s_textureList.emplace_back(name ? name : "");
        }

        for (uint32_t i = 0; i < s_textureList.size(); i++) {
            out[n++] = sxc_lights_texture{ s_textureList[i].c_str(), data->m_textures[i].m_type };
        }

        return n;
    }

    const sxc_lights_api s_api = { sizeof(sxc_lights_api), Available, SetSettings, Stats, Status, SetTable, ModelsNear, ModelPoints, ActiveLights, MissingRows,
                                   Emitters, ModelAxes, SetGlows, ModelTextures };

    float s_drawGlow[8] = {};
}

namespace SXC::Lights {
    const sxc_lights_api* Api() {
        return &s_api;
    }

    void SetDevice(bool available, StatusFn status) {
        s_available = available;
        s_deviceStatus = status;
    }

    bool StockTerrainOff() {
        return Settled() && s_settings.stock_off;
    }

    static int s_otherScenes = 0; // scenes other than the world's drawing now (nested: a portrait's)

    void SceneDrawBegin(const CM2Scene* scene) {
        s_otherScenes += scene != World::s_m2Scene ? 1 : 0;
    }

    void SceneDrawEnd(const CM2Scene* scene) {
        s_otherScenes -= scene != World::s_m2Scene && s_otherScenes > 0 ? 1 : 0;
    }

    bool WorldDrawing() {
        return s_otherScenes == 0;
    }

    void SetDrawModel(const CM2Model* model) {
        s_drawModel = model;

        if (!model) {
            ClearDrawGlow();
        }
    }

    void ClearDrawGlow() {
        s_drawGlow[3] = 0.0f;
    }

    void SetDrawGlow(const CM2Model* model, CTexture* const stages[2]) {
        s_drawGlow[3] = 0.0f;

        if (!model || !model->m_shared || s_glows.empty()) {
            return;
        }

        const FileRows& file = RowsFor(model->m_shared);

        if (!file.glows || !file.rows) {
            return;
        }

        for (uint32_t r : *file.rows) {
            const Row& row = s_rows[r];
            const auto found = row.a.glow_id ? s_glows.find(row.a.glow_id) : s_glows.end();

            if (found == s_glows.end() || (!row.condition.empty() && !Wears(model, row.condition))) {
                continue;
            }

            const Glow& glow = found->second;

            for (uint32_t s = 0; s < 2; s++) {
                if (!stages[s] || (!glow.texture.empty() && NameOf(stages[s]) != glow.texture)) {
                    continue;
                }

                // A pulse dims it by up to its amount, smoothly.
                const sxc_lights_glow& g = glow.g;
                float strength = g.strength;

                if (g.pulse_speed > 0.0f && g.pulse_amount > 0.0f) {
                    const double t = static_cast<double>(OsGetAsyncTimeMs()) * 0.001 * g.pulse_speed;
                    const float phase = static_cast<float>(t - fastmath::FastFloor(t));
                    strength *= 1.0f - fastmath::FastMin(g.pulse_amount, 1.0f) * (0.5f - 0.5f * std::cos(phase * 6.2831853f));
                }

                s_drawGlow[0] = g.color[0] * strength;
                s_drawGlow[1] = g.color[1] * strength;
                s_drawGlow[2] = g.color[2] * strength;
                s_drawGlow[3] = static_cast<float>(g.mode >= SXC_LIGHTS_GLOW_WHOLE && g.mode <= SXC_LIGHTS_GLOW_BRIGHT ? g.mode : SXC_LIGHTS_GLOW_WHOLE);
                s_drawGlow[4] = static_cast<float>(s);
                s_drawGlow[5] = g.threshold;
                s_drawGlow[6] = g.knee > 0.0f ? g.knee : 0.1f;
                s_drawGlow[7] = 0.0f;
                return;
            }
        }
    }

    const float* DrawGlow() {
        return s_drawGlow;
    }

    bool DrawingModel() {
        return s_drawModel != nullptr;
    }

    Surface ModelSurface(const CM2Model* model) {
        if (!model || !s_settings.separate_indoor || !Settled()) {
            return kSurfaceAny;
        }

        // The budget is per frame (the frame's numbers start over in Current()).
        const uint32_t now = OsGetAsyncTimeMs();

        if (s_models.size() > 32768) {
            s_models.clear();
        }

        const C3Vector at = RootOrigin(model);
        ModelAnswer& a = s_models[model];
        const C3Vector d = at - a.at;
        const bool stale = a.expires <= now || d.x * d.x + d.y * d.y + d.z * d.z > kMoved * kMoved;

        if (stale && s_stats.model_tests < kModelTestsPerFrame && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(at.z)) {
            s_stats.model_tests++;
            a.at = at;
            a.surface = IsIndoor(C3Vector(at.x, at.y, at.z + 0.5f), now, false) ? kSurfaceIndoor : kSurfaceOutdoor;
            a.expires = now + 3000 + static_cast<uint32_t>(reinterpret_cast<uintptr_t>(model) % 2000);
        }

        return a.surface;
    }

    void GroupDrawBegin(bool indoor) {
        s_groupDepth++;
        s_groupIndoor = indoor;
    }

    void GroupDrawEnd() {
        s_groupDepth -= s_groupDepth > 0 ? 1 : 0;
    }

    Surface DrawSurface() {
        if (s_otherScenes) {
            return kSurfaceOff;
        }

        if (!s_settings.separate_indoor) {
            return kSurfaceAny;
        }

        if (s_groupDepth) {
            return s_groupIndoor ? kSurfaceIndoor : kSurfaceOutdoor;
        }

        return s_drawModel ? ModelSurface(s_drawModel) : kSurfaceAny;
    }

    void SceneChanged(const CM2Scene* scene) {
        // Only the world's scene has a short list (the interface's model frames have their own scenes).
        if (scene && scene == World::s_m2Scene) {
            s_sceneChanged.store(true, std::memory_order_relaxed);
        }
    }

    const Frame& Current() {
        const uint32_t size = s_stats.struct_size;
        s_stats = sxc_lights_stats{};
        s_stats.struct_size = size;
        s_frame = Frame{};
        s_found.clear();
        s_lights.clear();
        s_strength.clear();
        s_lightFound.clear();
        s_active.clear();

        if (s_files.size() > 16384) {
            s_files.clear();
        }

        if (s_wmoNames.size() > 4096) {
            s_wmoNames.clear();
        }
        const CM2Scene* scene = World::s_m2Scene;

        if (!Settled() || !scene) {
            return s_frame;
        }

        SXC::Profiler::Enter(SXC::Profiler::kLightsScan);
        const sxc_lights_settings& set = s_settings;
        const float range = fastmath::FastMax(set.range, 8.0f);
        const float radius = fastmath::FastMax(set.radius, 1.0f);
        const float cell = fastmath::FastMax(set.cell_size, 4.0f);
        const uint32_t perCell = static_cast<uint32_t>(std::min(std::max(set.max_per_cell, 1), static_cast<int32_t>(kMaxPerCell)));
        // The camera: the scene's view origin in the world (row vectors: world = view x the view's inverse).
        const C3Vector camera(scene->m_viewInv.d0, scene->m_viewInv.d1, scene->m_viewInv.d2);

        s_emitters.clear();
        SweepLandings();

        // FlashWOW: the whole scene every kFullWalkEvery frames or after a change, else only the carriers (above).
        static SXC::Settings::Bool s_shortList("Lights", "ScanCarriers", true, "Lights: between full walks, scan only models that carry lights",
                                               "Walk the whole scene for lights every 8 frames or when models come, go or change gear; in between, "
                                               "only the models found carrying lights (or something attached, or still loading).");
        const bool changed = s_sceneChanged.exchange(false);

        if (changed || !s_shortList.Get() || scene != s_carrierScene || s_carrierGeneration != s_tableGeneration ||
            ++s_sinceFullWalk >= kFullWalkEvery) {
            s_carriers.clear();
            s_carrierScene = scene;
            s_carrierGeneration = s_tableGeneration;
            s_sinceFullWalk = 0;
            const uint16_t empty = static_cast<uint16_t>(((s_tableGeneration - 1) % 0x7FFFu + 1) | 0x8000u);

            for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
                Visit(scene, model, camera, range, 0, true);

                if (model->m_sxcLights != empty || model->m_attachList) {
                    s_carriers.push_back(model);
                }
            }
        } else {
            for (CM2Model* model : s_carriers) {
                Visit(scene, model, camera, range, 0, true);
            }
        }

        VisitWmos(camera, range);
        s_emitterStamp = scene->m_frameStamp ? scene->m_frameStamp : 1;

        s_stats.in_range = static_cast<uint32_t>(s_found.size());
        SXC::Profiler::Enter(SXC::Profiler::kLightsMerge);
        Merge(set.merge_distance);

        // The nearest kMaxPool, kept in the scan's order (stable between frames: the grid doesn't reshuffle). A WMO's own
        // lights (large, they carry a room) go before the models' lamps: past the pool the farthest lamps go first
        // (Seyri 2026-11-27, the casino raid's ~1,500 lights in range).
        static std::vector<std::pair<float, uint32_t>> order;
        order.clear();

        for (uint32_t k = 0; k < s_found.size(); k++) {
            if (!s_found[k].merged) {
                order.emplace_back(s_found[k].distance + (s_found[k].wmo ? 0.0f : 1.0e6f), k);
            }
        }

        if (order.size() > kMaxPool) {
            s_stats.dropped = static_cast<uint32_t>(order.size() - kMaxPool);
            std::nth_element(order.begin(), order.begin() + kMaxPool, order.end());
            order.resize(kMaxPool);
            std::sort(order.begin(), order.end(), [](const std::pair<float, uint32_t>& a, const std::pair<float, uint32_t>& b) { return a.second < b.second; });
        }

        const uint32_t nowMs = OsGetAsyncTimeMs();
        const double now = static_cast<double>(nowMs) * 0.001;
        const float fadeStart = range * (2.0f / 3.0f);

        for (const std::pair<float, uint32_t>& o : order) {
            const Found& f = s_found[o.second];
            const float fade = f.distance <= fadeStart ? 1.0f : fastmath::FastMax(0.0f, 1.0f - (f.distance - fadeStart) / (range - fadeStart));

            if (fade <= 0.0f) {
                continue;
            }

            const int mode = f.flickerMode == SXC_LIGHTS_FLICKER_DEFAULT ? SXC_LIGHTS_FLICKER_SMOOTH : f.flickerMode;
            const float amount = fastmath::FastMin(f.flickerAmount >= 0.0f ? f.flickerAmount : fastmath::FastMax(set.flicker, 0.0f), 1.0f);
            const float speed = (f.flickerSpeed >= 0.0f ? f.flickerSpeed : 1.0f) * (set.flicker_speed > 0.0f ? set.flicker_speed : 1.0f);
            const float scale = set.brightness * fade * (1.0f - amount * Flicker(mode, f.pos, now * speed));
            GpuLight l = {};
            l.pos[0] = f.pos.x;
            l.pos[1] = f.pos.y;
            l.pos[2] = f.pos.z;
            l.invRadius = 1.0f / fastmath::FastMax(f.radius > 0.0f ? f.radius : radius, 0.5f);
            l.color[0] = f.color.x * scale;
            l.color[1] = f.color.y * scale;
            l.color[2] = f.color.z * scale;
            // Retail's attenuation (a WMO's MNLD lights) as a negative falloff: -(1 + start / radius); Lights.glsl.
            const float lightRadius = std::fmax(f.radius > 0.0f ? f.radius : radius, 0.5f);
            l.falloff = f.attenStart >= 0.0f ? -(1.0f + std::fmin(f.attenStart / lightRadius, 0.999f)) : f.falloff;
            l.spotDir[0] = f.spotDir.x;
            l.spotDir[1] = f.spotDir.y;
            l.spotDir[2] = f.spotDir.z;
            l.cosOuter = f.cosOuter;
            l.spotScale = f.spotScale;

            if (set.separate_indoor && IsIndoor(f.pos, nowMs)) {
                l.flags = kLightIndoor;
                s_stats.indoor++;
            }

            s_lights.push_back(l);
            s_strength.push_back((f.color.x + f.color.y + f.color.z) * set.brightness);
            s_lightFound.push_back(o.second);
        }

        s_stats.active = static_cast<uint32_t>(s_lights.size());
        SXC::Profiler::Leave(SXC::Profiler::kLightsMerge);
        SXC::Profiler::Leave(SXC::Profiler::kLightsScan);
        { SXC::Profiler::Scope p(SXC::Profiler::kLightsShadows); AssignShadows(nowMs); }
        { SXC::Profiler::Scope p(SXC::Profiler::kLightsGrid); BuildGrid(camera, range, cell, perCell); }

        // For the light editor's markers.
        for (uint32_t i = 0; i < s_lights.size(); i++) {
            const GpuLight& l = s_lights[i];
            const Found& f = s_found[s_lightFound[i]];
            sxc_lights_active a = {};
            std::memcpy(a.pos, l.pos, sizeof a.pos);
            a.radius = 1.0f / l.invRadius;
            std::memcpy(a.color, l.color, sizeof a.color);
            a.cos_outer = l.cosOuter;
            std::memcpy(a.spot_dir, l.spotDir, sizeof a.spot_dir);
            a.indoor = l.flags == kLightIndoor ? WXL_TRUE : WXL_FALSE;
            a.shadowed = l.shadow > 0.0f ? WXL_TRUE : WXL_FALSE;
            a.row_id = f.rowId;
            a.model_path = f.path ? f.path->c_str() : "";
            s_active.push_back(a);
        }

        // The view back to the world (row vectors: world = view x the view's inverse), a row per world axis.
        const C44Matrix& vi = scene->m_viewInv;
        const float rows[12] = { vi.a0, vi.b0, vi.c0, vi.d0, vi.a1, vi.b1, vi.c1, vi.d1, vi.a2, vi.b2, vi.c2, vi.d2 };
        std::memcpy(s_frame.viewInv, rows, sizeof rows);

        s_frame.on = true;
        s_frame.debug = set.debug;
        s_frame.lightCount = static_cast<uint32_t>(s_lights.size());
        s_frame.lights = s_lights.empty() ? nullptr : s_lights.data();
        s_frame.cellLights = s_cellLights.data();
        s_frame.shadowJobs = s_shadowJobs.empty() ? nullptr : s_shadowJobs.data();
        s_frame.shadowJobCount = static_cast<uint32_t>(s_shadowJobs.size());
        return s_frame;
    }

    void SetShadowDevice(uint32_t slots, uint32_t maxVertices) {
        s_shadowSlotCount = slots;
        s_shadowMaxVertices = maxVertices;
        s_shadowSlots.clear();   // a new device: nothing drawn
    }

    void ShadowIncomplete(uint32_t slot) {
        if (slot < s_shadowSlots.size()) {
            // Redrawn at its next look (a zero signature differs from any gathered one), each time a little
            // later: a texture that never comes costs a gathering every 16 s, not every half second.
            ShadowSlot& s = s_shadowSlots[slot];
            s.signature = 0;
            s.checkMs = OsGetAsyncTimeMs() + std::min(500u << std::min(s.incomplete, 5u), 16000u);
            s.incomplete++;
        }
    }

    void ShadowsDrawn(uint32_t drawn) {
        for (size_t j = drawn; j < s_shadowJobSlots.size(); j++) {
            if (s_shadowJobSlots[j] < s_shadowSlots.size()) {
                s_shadowSlots[s_shadowJobSlots[j]].valid = false;
            }
        }
    }
}
