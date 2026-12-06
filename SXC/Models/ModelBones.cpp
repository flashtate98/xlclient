#include "SXC/Models/ModelBones.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Os/OsMemory.h"
#include "SXC/Data/Data.h"
#include "SXC/Log.h"
#include "SXC/Physics/PhysicsEdits.h"
#include "SXC/Settings/Settings.h"

namespace {
    using namespace SXC::ModelBones;

    SXC::Data::Table* s_bones;
    SXC::Data::Table* s_rules;

    // --- settings -------------------------------------------------------------------------------------------------------

    SXC::Settings::Int& Spares() {
        static SXC::Settings::Int s("Models", "SpareBones", 10, 0, 64, "Spare bones per edited model",
                                    "A model that loads with rows of ModelBones or the physics editor gets this many unused bones "
                                    "too, which new bones take live; past them a new bone waits for the model to load again. 0 "
                                    "when you're done editing: models then load with exactly their rows' bones.");
        return s;
    }

    SXC::Settings::Bool& SparesEverywhere() {
        static SXC::Settings::Bool s("Models", "SpareBonesEverywhere", false, "Spare bones on every model",
                                     "For an editing session: every model of the folders below loads with spare bones, so any of "
                                     "them can get new bones live. Costs a little on every model (single-bone models lose their "
                                     "fast path); off again, only models with rows get them.");
        return s;
    }

    SXC::Settings::Bool& SparesIn(int folder) {
        static SXC::Settings::Bool s[4] = {
            { "Models", "SpareBonesWorld", true, "... in world\\", "With \"spare bones on every model\": doodads and buildings' models." },
            { "Models", "SpareBonesItem", true, "... in item\\", "With \"spare bones on every model\": items." },
            { "Models", "SpareBonesCreature", true, "... in creature\\", "With \"spare bones on every model\": creatures." },
            { "Models", "SpareBonesCharacter", false, "... in character\\", "With \"spare bones on every model\": characters." },
        };
        return s[folder];
    }

    bool SparesFor(const std::string& key) {
        if (!SparesEverywhere().Get()) {
            return false;
        }

        static const char* const prefixes[4] = { "world\\", "item\\", "creature\\", "character\\" };

        for (int i = 0; i < 4; i++) {
            if (SparesIn(i).Get() && key.compare(0, std::strlen(prefixes[i]), prefixes[i]) == 0) {
                return true;
            }
        }

        return false;
    }

    // --- the tables -----------------------------------------------------------------------------------------------------

    SXC::Data::Schema BoneSchema() {
        SXC::Data::Schema s("ModelBones", "DBFilesClient\\ModelBones.cdbc");
        s.Description("Bones added to models (kb: physics-editor): each takes what its rules (ModelBoneRules) select, applied when "
                      "the model loads - never baked into a file. Physics bodies, lights and other features can sit on them.");
        s.Id();
        s.String("Name").Group("Bone").Tooltip("A name for the editor; never read (the bone gets no name the game sees).");
        s.Path("Model").Group("Bone").Tooltip("The model's path (any case, / or \\; .mdx and .m2 alike).");
        s.Int("ParentBone").Group("Bone").Default(0).Tooltip("The file's bone it hangs from (its index; -1: the model's root). Only the "
                                                              "file's bones: an added bone as parent goes in ParentNew.");
        s.ForeignKey("ParentNew", "ModelBones").Group("Bone").Tooltip("Or a new bone it hangs from (a chain); 0: ParentBone.");
        s.Enum("PivotMode").Group("Pivot").Value(PivotTop, "the top of what it takes").Value(PivotCentre, "the centre of what it takes")
            .Value(PivotPoint, "the defined Pivot point").Tooltip("Where the bone turns (its pivot): the highest vertex it takes, the "
                                                                 "weighted middle of what it takes (more vertices pull harder), or the "
                                                                 "Pivot field. Taking nothing: its parent's pivot.");
        s.Vector("Pivot", 3).Group("Pivot").Tooltip("Model space, yd: the pivot - read only when PivotMode is the defined Pivot point.");
        s.Int("KeyBone").Group("Game").Default(-1).Tooltip("A key bone id the game may look this bone up by (-1: none - the safe "
                                                            "default). Applied when the model loads.");
        s.Uint("NameCrc").Group("Game").Tooltip("A bone name CRC (0: none), for matching bones between models (the item extension).");
        s.Flags("Flags").Group("Bone").Bit(kFlagDisabled, "disabled (kept, not applied)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    SXC::Data::Schema RuleSchema() {
        SXC::Data::Schema s("ModelBoneRules", "DBFilesClient\\ModelBoneRules.cdbc");
        s.Description("What a new bone (ModelBones) takes: the adds together make its selection (none: the whole model), the cuts "
                      "take from it - in any order. A falloff gives soft edges: full weight inside, fading to none over it.");
        s.Id();
        s.ForeignKey("Bone", "ModelBones").Group("Rule").Tooltip("The new bone this rule is for.");
        s.Enum("Kind").Group("Rule").Value(RuleSubmesh, "submesh (by geoset id)").Value(RuleIsland, "island (a connected piece)")
            .Value(RuleSphere, "sphere").Value(RuleCapsule, "capsule").Value(RuleBox, "box").Tooltip("What it selects.");
        s.Enum("Mode").Group("Rule").Value(ModeAdd, "add").Value(ModeCut, "cut out").Tooltip("Adds to the selection, or cuts out of it.");
        s.Uint("Geoset").Group("Rule").Tooltip("Submesh: the geoset id (the editor lists the model's); every submesh with it.");
        s.Vector("A", 3).Group("Shape").Tooltip("Model space, yd: the island's point (the piece nearest it), a sphere's or box's centre, "
                                                "a capsule's first end.");
        s.Vector("B", 3).Group("Shape").Tooltip("A capsule's second end; a box's half sizes (from A to each face, along the model's axes).");
        s.Float("Radius").Group("Shape").Tooltip("yd: a sphere's or capsule's radius; for a submesh, how far around it vertices count too (0: the submesh only).");
        s.Float("Falloff").Group("Shape").Tooltip("yd past the edge over which the weight fades to none (0: a hard edge).");
        s.Int("OnlyBone").Group("Rule").Default(-1).Tooltip("Only vertices that were mostly on this existing bone (-1: any) - so a shape "
                                                            "can't take a neighbour's mesh.");
        s.Flags("Flags").Group("Rule").Bit(kFlagDisabled, "disabled (kept, not applied)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    // --- the snapshot the loader thread may read -----------------------------------------------------------------------

    struct BoneRow {
        uint32_t id = 0, parentNew = 0, pivotMode = PivotTop, crc = 0;
        int32_t parentBone = 0, keyBone = -1;
        float pivot[3] = {};
    };

    struct RuleRow {
        uint32_t id = 0, bone = 0, kind = RuleSubmesh, mode = ModeAdd, geoset = 0;
        int32_t onlyBone = -1;
        float a[3] = {}, b[3] = {}, radius = 0.0f, falloff = 0.0f;
    };

    struct ModelRows {
        std::vector<BoneRow> bones;     // parents before children
        std::vector<RuleRow> rules;
    };

    // What we did to a loaded model, to do it again after an edit.
    struct State {
        uint32_t original = 0, total = 0;
        std::vector<uint32_t> rowOf;    // per added bone (index - original): its row, 0 a free spare
        uint32_t waiting = 0;
        // The skin as the file had it (restored before each application).
        const M2SkinProfile* skin = nullptr;
        std::vector<M2Vertex> vertices;
        std::vector<ubyte4> skinBones;
        struct SectionBones { uint16_t count, combo, influences; };
        std::vector<SectionBones> sections;
        uint32_t boneCountMax = 0;
        std::vector<uint16_t> combos;
        uint16_t* combosBuffer = nullptr;
        uint32_t combosCapacity = 0;
        // Our arrays outside the model's data block (its fields point at them; OnDataMoved re-points them).
        M2CompBone* bones = nullptr;
        uint16_t* lookup = nullptr;
        uint32_t lookupCount = 0;
    };

    std::mutex s_mutex;
    uint32_t s_generation = ~0u;
    std::unordered_map<std::string, ModelRows> s_rows;
    std::unordered_map<const CM2Shared*, State> s_state;
    std::unordered_set<const CM2Shared*> s_retail;   // models the retail loader read (for the editor)

    // Parents first (a chain's root, then its links); a loop of parents is cut where it closes.
    void Order(std::vector<BoneRow>& bones) {
        std::vector<BoneRow> out;
        std::vector<bool> placed(bones.size(), false);

        for (size_t pass = 0; pass <= bones.size() && out.size() < bones.size(); pass++) {
            for (size_t i = 0; i < bones.size(); i++) {
                if (placed[i]) continue;
                const uint32_t parent = bones[i].parentNew;
                const bool ready = !parent || std::none_of(bones.begin(), bones.end(), [parent](const BoneRow& b) { return b.id == parent; }) ||
                    std::any_of(out.begin(), out.end(), [parent](const BoneRow& b) { return b.id == parent; }) || pass == bones.size();
                if (ready) {
                    out.push_back(bones[i]);
                    placed[i] = true;
                }
            }
        }

        bones.swap(out);
    }

    void Snapshot() {
        std::unordered_map<std::string, ModelRows> rows;
        std::unordered_map<uint32_t, std::string> modelOfBone;

        for (uint32_t i = 0; i < s_bones->RowCount(); i++) {
            const SXC::Data::Row r = s_bones->At(i);
            if (r.Uint("Flags") & kFlagDisabled) continue;
            BoneRow b;
            b.id = r.Id();
            b.parentBone = r.Int("ParentBone");
            b.parentNew = r.Uint("ParentNew");
            b.pivotMode = r.Uint("PivotMode");
            b.keyBone = r.Int("KeyBone");
            b.crc = r.Uint("NameCrc");
            for (uint32_t k = 0; k < 3; k++) b.pivot[k] = r.Float("Pivot", k);
            const std::string key = ModelKey(r.String("Model").c_str());
            modelOfBone[b.id] = key;
            rows[key].bones.push_back(b);
        }

        for (uint32_t i = 0; i < s_rules->RowCount(); i++) {
            const SXC::Data::Row r = s_rules->At(i);
            if (r.Uint("Flags") & kFlagDisabled) continue;
            RuleRow u;
            u.id = r.Id();
            u.bone = r.Uint("Bone");
            u.kind = r.Uint("Kind");
            u.mode = r.Uint("Mode");
            u.geoset = r.Uint("Geoset");
            u.onlyBone = r.Int("OnlyBone");
            u.radius = r.Float("Radius");
            u.falloff = r.Float("Falloff");
            for (uint32_t k = 0; k < 3; k++) { u.a[k] = r.Float("A", k); u.b[k] = r.Float("B", k); }
            const auto model = modelOfBone.find(u.bone);
            if (model != modelOfBone.end()) rows[model->second].rules.push_back(u);
        }

        for (auto& [key, model] : rows) {
            Order(model.bones);
        }

        std::lock_guard<std::mutex> lock(s_mutex);
        s_rows.swap(rows);
    }

    // --- small maths ------------------------------------------------------------------------------------------------------

    struct Vec { float x = 0, y = 0, z = 0; };
    Vec Of(const C3Vector& v) { return Vec{ v.x, v.y, v.z }; }
    Vec Of(const float* f) { return Vec{ f[0], f[1], f[2] }; }
    Vec Sub(Vec a, Vec b) { return Vec{ a.x - b.x, a.y - b.y, a.z - b.z }; }
    Vec Add(Vec a, Vec b) { return Vec{ a.x + b.x, a.y + b.y, a.z + b.z }; }
    Vec Mul(Vec a, float s) { return Vec{ a.x * s, a.y * s, a.z * s }; }
    float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    float Length(Vec a) { return std::sqrt(Dot(a, a)); }

    float SegmentDistance(Vec p, Vec a, Vec b) {
        const Vec ab = Sub(b, a);
        const float l = Dot(ab, ab);
        const float t = l > 1e-9f ? std::min(1.0f, std::max(0.0f, Dot(Sub(p, a), ab) / l)) : 0.0f;
        return Length(Sub(p, Add(a, Mul(ab, t))));
    }

    // Full weight up to `edge`, fading to none over `falloff` past it.
    float Fade(float distance, float edge, float falloff) {
        if (distance <= edge) return 1.0f;
        if (falloff <= 0.0f) return 0.0f;
        return std::max(0.0f, 1.0f - (distance - edge) / falloff);
    }

    // --- the skin as one list -----------------------------------------------------------------------------------------

    // A skin vertex's influences as global bones.
    struct Influence { uint32_t bone; float weight; };

    struct Skin {
        const CM2Shared* shared = nullptr;
        M2Data* data = nullptr;
        M2SkinProfile* skin = nullptr;
        uint32_t count = 0;
        std::vector<uint16_t> section;        // per skin vertex
        std::vector<Vec> position;
        std::vector<uint32_t> geoset;
        std::vector<uint32_t> dominant;
        std::vector<std::vector<Influence>> influences;
        std::vector<uint32_t> island;         // filled on demand
        bool haveIslands = false;
    };

    // Read from the model's current state (its palettes and weights as they are now).
    bool Read(const CM2Shared* shared, Skin& s) {
        s.shared = shared;
        s.data = shared->m_data;
        s.skin = shared->m_skinData;

        if (!s.data || !s.skin || !s.skin->m_vertices.m_count) {
            return false;
        }

        s.count = s.skin->m_vertices.m_count;
        s.section.assign(s.count, 0xFFFF);
        s.position.resize(s.count);
        s.geoset.assign(s.count, 0);
        s.dominant.assign(s.count, 0);
        s.influences.assign(s.count, {});

        for (uint32_t i = 0; i < s.skin->m_skinSections.m_count; i++) {
            const M2SkinSection& section = s.skin->m_skinSections[i];
            const uint32_t id = M2SkinSectionGeosetId(*s.skin, section);

            for (uint32_t j = section.m_vertexStart; j < static_cast<uint32_t>(section.m_vertexStart) + section.m_vertexCount && j < s.count; j++) {
                s.section[j] = static_cast<uint16_t>(i);
                s.geoset[j] = id;
            }
        }

        for (uint32_t j = 0; j < s.count; j++) {
            const uint32_t g = s.skin->m_vertices[j];
            if (g >= s.data->m_vertices.m_count) continue;
            const M2Vertex& v = s.data->m_vertices[g];
            s.position[j] = Of(v.m_position);

            if (s.section[j] == 0xFFFF) continue;
            const M2SkinSection& section = s.skin->m_skinSections[s.section[j]];
            float best = -1.0f;

            for (uint32_t k = 0; k < 4; k++) {
                if (!v.m_weights.b[k]) continue;
                const uint32_t local = s.skin->m_bones[j].b[k];
                const uint32_t combo = section.m_boneComboIndex + local;
                if (local >= section.m_boneCount || combo >= s.data->m_boneCombos.m_count) continue;
                const Influence in{ s.data->m_boneCombos[combo], v.m_weights.b[k] / 255.0f };
                s.influences[j].push_back(in);
                if (in.weight > best) { best = in.weight; s.dominant[j] = in.bone; }
            }
        }

        return true;
    }

    // Islands: triangles join their vertices, and vertices at one position (UV seams) are joined too.
    void FindIslands(Skin& s) {
        if (s.haveIslands) return;
        std::vector<uint32_t> parent(s.count);
        for (uint32_t j = 0; j < s.count; j++) parent[j] = j;
        const auto find = [&parent](uint32_t x) { while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; } return x; };
        const auto join = [&](uint32_t a, uint32_t b) { a = find(a); b = find(b); if (a != b) parent[a] = b; };

        for (uint32_t i = 0; i < s.skin->m_skinSections.m_count; i++) {
            const M2SkinSection& section = s.skin->m_skinSections[i];
            const uint32_t start = M2SkinSectionIndexStart(*s.skin, section);

            for (uint32_t t = 0; t + 2 < section.m_indexCount; t += 3) {
                if (start + t + 2 >= s.skin->m_indices.m_count) break;
                const uint32_t a = s.skin->m_indices[start + t], b = s.skin->m_indices[start + t + 1], c = s.skin->m_indices[start + t + 2];
                if (a >= s.count || b >= s.count || c >= s.count) continue;
                join(a, b);
                join(b, c);
            }
        }

        // Within 1 mm: a grid of 1 mm cells, each vertex checked against its cell and the 26 around it (snapping to the grid
        // alone missed neighbours on either side of a cell's edge).
        std::unordered_map<uint64_t, std::vector<uint32_t>> at;
        const auto cell = [](float v) { return static_cast<int64_t>(std::floor(v * 1000.0f)); };
        const auto keyOf = [](int64_t x, int64_t y, int64_t z) { return static_cast<uint64_t>((x & 0x1FFFFF) | ((y & 0x1FFFFF) << 21) | ((z & 0x1FFFFF) << 42)); };
        for (uint32_t j = 0; j < s.count; j++) {
            const Vec p = s.position[j];
            const int64_t cx = cell(p.x), cy = cell(p.y), cz = cell(p.z);
            for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) for (int dz = -1; dz <= 1; dz++) {
                const auto found = at.find(keyOf(cx + dx, cy + dy, cz + dz));
                if (found == at.end()) continue;
                for (uint32_t k : found->second) if (Length(Sub(s.position[k], p)) <= 0.001f) join(j, k);
            }
            at[keyOf(cx, cy, cz)].push_back(j);
        }

        s.island.resize(s.count);
        for (uint32_t j = 0; j < s.count; j++) s.island[j] = find(j);
        s.haveIslands = true;
    }

    // A rule's weight per vertex (0..1).
    void Evaluate(Skin& s, const RuleRow& r, std::vector<float>& w) {
        w.assign(s.count, 0.0f);
        const auto allowed = [&](uint32_t j) { return r.onlyBone < 0 || s.dominant[j] == static_cast<uint32_t>(r.onlyBone); };
        const Vec a = Of(r.a), b = Of(r.b);

        switch (r.kind) {
            case RuleSubmesh: {
                std::vector<Vec> members;
                for (uint32_t j = 0; j < s.count; j++) {
                    if (s.geoset[j] == r.geoset && s.section[j] != 0xFFFF) { members.push_back(s.position[j]); if (allowed(j)) w[j] = 1.0f; }
                }
                const float reach = std::max(0.0f, r.radius) + std::max(0.0f, r.falloff);
                if (reach <= 0.0f || members.empty()) break;
                // Around the submesh: a grid of its vertices, a cell the reach wide.
                std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
                const auto cell = [reach](float v) { return static_cast<int64_t>(std::floor(v / reach)); };
                const auto keyOf = [](int64_t x, int64_t y, int64_t z) { return static_cast<uint64_t>(((x & 0x1FFFFF) | ((y & 0x1FFFFF) << 21) | ((z & 0x1FFFFF) << 42))); };
                for (uint32_t m = 0; m < members.size(); m++) grid[keyOf(cell(members[m].x), cell(members[m].y), cell(members[m].z))].push_back(m);
                for (uint32_t j = 0; j < s.count; j++) {
                    if (w[j] >= 1.0f || !allowed(j)) continue;
                    const Vec p = s.position[j];
                    float nearest = 1e9f;
                    for (int dx = -1; dx <= 1; dx++) for (int dy = -1; dy <= 1; dy++) for (int dz = -1; dz <= 1; dz++) {
                        const auto found = grid.find(keyOf(cell(p.x) + dx, cell(p.y) + dy, cell(p.z) + dz));
                        if (found == grid.end()) continue;
                        for (uint32_t m : found->second) nearest = std::min(nearest, Length(Sub(members[m], p)));
                    }
                    w[j] = Fade(nearest, std::max(0.0f, r.radius), r.falloff);
                }
                break;
            }
            case RuleIsland: {
                FindIslands(s);
                uint32_t best = kNone;
                float nearest = 1e9f;
                for (uint32_t j = 0; j < s.count; j++) {
                    if (s.section[j] == 0xFFFF || !allowed(j)) continue;
                    const float d = Length(Sub(s.position[j], a));
                    if (d < nearest) { nearest = d; best = j; }
                }
                if (best == kNone) break;
                for (uint32_t j = 0; j < s.count; j++) if (s.island[j] == s.island[best] && allowed(j)) w[j] = 1.0f;
                break;
            }
            case RuleSphere:
            case RuleCapsule:
            case RuleBox:
                for (uint32_t j = 0; j < s.count; j++) {
                    if (s.section[j] == 0xFFFF || !allowed(j)) continue;
                    const Vec p = s.position[j];
                    float d, edge = std::max(0.0f, r.radius);
                    if (r.kind == RuleSphere) {
                        d = Length(Sub(p, a));
                    } else if (r.kind == RuleCapsule) {
                        d = SegmentDistance(p, a, b);
                    } else {
                        const Vec q = Sub(p, a);
                        const Vec out{ std::max(0.0f, std::fabs(q.x) - std::fabs(b.x)), std::max(0.0f, std::fabs(q.y) - std::fabs(b.y)),
                                       std::max(0.0f, std::fabs(q.z) - std::fabs(b.z)) };
                        d = Length(out);
                        edge = 0.0f;
                    }
                    w[j] = Fade(d, edge, r.falloff);
                }
                break;
            default:
                break;
        }
    }

    // A new bone's weight per vertex: the adds together (none: everything), less the cuts.
    void Selection(Skin& s, const std::vector<RuleRow>& rules, uint32_t boneRow, std::vector<float>& out) {
        std::vector<float> add(s.count, 0.0f), cut(s.count, 0.0f), w;
        bool anyAdd = false;

        for (const RuleRow& r : rules) {
            if (r.bone != boneRow) continue;
            Evaluate(s, r, w);
            std::vector<float>& into = r.mode == ModeCut ? cut : add;
            anyAdd |= r.mode != ModeCut;
            for (uint32_t j = 0; j < s.count; j++) into[j] = std::max(into[j], w[j]);
        }

        out.resize(s.count);
        for (uint32_t j = 0; j < s.count; j++) {
            out[j] = s.section[j] == 0xFFFF ? 0.0f : (anyAdd ? add[j] : 1.0f) * (1.0f - cut[j]);
        }
    }

    // --- applying ---------------------------------------------------------------------------------------------------------

    // The skin back to the file's (palettes, weights, influence counts).
    void Restore(CM2Shared* shared, State& st) {
        M2Data* data = shared->m_data;
        M2SkinProfile* skin = shared->m_skinData;
        if (st.skin != skin || st.vertices.size() != data->m_vertices.m_count) return;
        std::memcpy(data->m_vertices.Data(), st.vertices.data(), st.vertices.size() * sizeof(M2Vertex));
        std::memcpy(skin->m_bones.Data(), st.skinBones.data(), st.skinBones.size() * sizeof(ubyte4));
        for (uint32_t i = 0; i < skin->m_skinSections.m_count && i < st.sections.size(); i++) {
            skin->m_skinSections[i].m_boneCount = st.sections[i].count;
            skin->m_skinSections[i].m_boneComboIndex = st.sections[i].combo;
            skin->m_skinSections[i].m_boneInfluences = st.sections[i].influences;
        }
        skin->m_boneCountMax = st.boneCountMax;
        if (st.combosBuffer) {
            std::memcpy(st.combosBuffer, st.combos.data(), st.combos.size() * sizeof(uint16_t));
            data->m_boneCombos.Set(st.combosBuffer);
            data->m_boneCombos.m_count = static_cast<uint32_t>(st.combos.size());
        }
    }

    void Save(CM2Shared* shared, State& st) {
        M2Data* data = shared->m_data;
        M2SkinProfile* skin = shared->m_skinData;
        st.skin = skin;
        st.vertices.assign(data->m_vertices.Data(), data->m_vertices.Data() + data->m_vertices.m_count);
        st.skinBones.assign(skin->m_bones.Data(), skin->m_bones.Data() + skin->m_bones.m_count);
        st.sections.clear();
        uint32_t biggest = 0;
        for (uint32_t i = 0; i < skin->m_skinSections.m_count; i++) {
            const M2SkinSection& sec = skin->m_skinSections[i];
            st.sections.push_back(State::SectionBones{ sec.m_boneCount, sec.m_boneComboIndex, sec.m_boneInfluences });
            biggest = std::max<uint32_t>(biggest, sec.m_boneCount);
        }
        st.boneCountMax = skin->m_boneCountMax;
        st.combos.assign(data->m_boneCombos.Data(), data->m_boneCombos.Data() + data->m_boneCombos.m_count);
        // Room for a block per section with every added bone in it, allocated once near the model's data (the array's offsets
        // are 32-bit and self-relative).
        const uint32_t added = st.total - st.original;
        st.combosCapacity = static_cast<uint32_t>(st.combos.size()) + skin->m_skinSections.m_count * (biggest + added);
        st.combosBuffer = static_cast<uint16_t*>(OsAllocNear(data, std::max<uint32_t>(1, st.combosCapacity) * sizeof(uint16_t)));
        if (st.combosBuffer) {
            std::memcpy(st.combosBuffer, st.combos.data(), st.combos.size() * sizeof(uint16_t));
            data->m_boneCombos.Set(st.combosBuffer);
        }
    }

    // The bones' parents, pivots, and (`skinToo`) the weights, palettes and influence counts from the rows. The skin must have
    // been restored (or be as loaded).
    void Apply(CM2Shared* shared, State& st, const ModelRows& rows, bool skinToo) {
        M2Data* data = shared->m_data;
        M2SkinProfile* skin = shared->m_skinData;

        // Rows onto the added bones: those that have one keep it; new rows take free spares; parents must come first.
        std::vector<uint32_t> keep(st.rowOf.size(), 0);
        for (uint32_t i = 0; i < st.rowOf.size(); i++) {
            if (st.rowOf[i] && std::any_of(rows.bones.begin(), rows.bones.end(), [&](const BoneRow& b) { return b.id == st.rowOf[i]; })) keep[i] = st.rowOf[i];
        }
        st.rowOf = keep;
        st.waiting = 0;
        for (const BoneRow& b : rows.bones) {
            if (std::find(st.rowOf.begin(), st.rowOf.end(), b.id) != st.rowOf.end()) continue;
            const auto free = std::find(st.rowOf.begin(), st.rowOf.end(), 0u);
            if (free == st.rowOf.end()) { st.waiting++; continue; }
            *free = b.id;
        }

        const auto boneOfRow = [&](uint32_t row) -> uint32_t {
            const auto found = std::find(st.rowOf.begin(), st.rowOf.end(), row);
            return found == st.rowOf.end() ? kNone : st.original + static_cast<uint32_t>(found - st.rowOf.begin());
        };

        Skin s;
        const bool haveSkin = skinToo && skin && Read(shared, s);
        std::vector<float> weight;

        for (const BoneRow& b : rows.bones) {
            const uint32_t bone = boneOfRow(b.id);
            if (bone == kNone || bone >= data->m_bones.m_count) continue;
            M2CompBone& out = data->m_bones[bone];

            uint32_t parent = b.parentBone < 0 ? 0xFFFFu : static_cast<uint32_t>(b.parentBone);
            // ParentBone names a file's bone only: an added bone's number changes between loads (ParentNew names those).
            if (parent != 0xFFFFu && parent >= st.original && !b.parentNew) {
                SXC::LogOnce(("bones parent|" + std::to_string(b.id)).c_str(), "model bones: row %u: ParentBone %u isn't one of the file's "
                             "bones (0..%u); bone 0 used - an added bone as parent goes in ParentNew", b.id, parent, st.original - 1);
                parent = 0;
            }
            if (b.parentNew) {
                const uint32_t p = boneOfRow(b.parentNew);
                if (p != kNone && p < bone) parent = p;   // a parent must come before its child in the bone list
            }
            if (parent != 0xFFFFu && parent >= bone) parent = 0;
            out.m_parentIndex = static_cast<uint16_t>(parent);
            out.m_boneNameCRC = b.crc;

            Vec pivot = parent != 0xFFFFu ? Of(data->m_bones[parent].m_pivot) : Vec{};
            if (b.pivotMode == PivotPoint) pivot = Of(b.pivot);

            if (!haveSkin) {
                out.m_pivot = C3Vector(pivot.x, pivot.y, pivot.z);
                continue;
            }

            Selection(s, rows.rules, b.id, weight);

            // The pivot from what it takes: its highest vertex, or the weighted centre.
            if (b.pivotMode != PivotPoint) {
                float total = 0.0f, top = -1e9f;
                Vec centre;
                for (uint32_t j = 0; j < s.count; j++) {
                    if (weight[j] <= 0.0f) continue;
                    total += weight[j];
                    centre = Add(centre, Mul(s.position[j], weight[j]));
                    if (weight[j] >= 0.5f && s.position[j].z > top) { top = s.position[j].z; if (b.pivotMode == PivotTop) pivot = s.position[j]; }
                }
                if (total > 0.0f && (b.pivotMode == PivotCentre || top < -1e8f)) pivot = Mul(centre, 1.0f / total);
            }
            out.m_pivot = C3Vector(pivot.x, pivot.y, pivot.z);

            // The new bone takes its share of each vertex; the others keep the rest in proportion.
            for (uint32_t j = 0; j < s.count; j++) {
                const float w = std::min(1.0f, weight[j]);
                if (w <= 0.0f) continue;
                for (Influence& in : s.influences[j]) in.weight *= 1.0f - w;
                s.influences[j].push_back(Influence{ bone, w });
            }
        }

        if (!haveSkin) return;

        // Each vertex: its four strongest, summing to 255.
        for (uint32_t j = 0; j < s.count; j++) {
            auto& list = s.influences[j];
            list.erase(std::remove_if(list.begin(), list.end(), [](const Influence& in) { return in.weight <= 1e-4f; }), list.end());
            std::sort(list.begin(), list.end(), [](const Influence& a, const Influence& b) { return a.weight > b.weight; });
            if (list.size() > 4) list.resize(4);
        }

        // Palettes: a touched section gets a block of its own - its old bones, then the added ones it needs.
        uint32_t used = static_cast<uint32_t>(st.combos.size());
        std::vector<std::vector<uint32_t>> palette(skin->m_skinSections.m_count);

        for (uint32_t i = 0; i < skin->m_skinSections.m_count; i++) {
            M2SkinSection& sec = skin->m_skinSections[i];
            for (uint32_t k = 0; k < sec.m_boneCount && sec.m_boneComboIndex + k < st.combos.size(); k++) palette[i].push_back(st.combos[sec.m_boneComboIndex + k]);
            const size_t before = palette[i].size();
            uint32_t influences = sec.m_boneInfluences;

            for (uint32_t j = sec.m_vertexStart; j < static_cast<uint32_t>(sec.m_vertexStart) + sec.m_vertexCount && j < s.count; j++) {
                for (const Influence& in : s.influences[j]) {
                    if (std::find(palette[i].begin(), palette[i].end(), in.bone) == palette[i].end()) palette[i].push_back(in.bone);
                }
                influences = std::max<uint32_t>(influences, static_cast<uint32_t>(s.influences[j].size()));
            }

            if (palette[i].size() > 255) {
                SXC::LogOnce(("bones|" + std::string(shared->m_fileName)).c_str(), "model bones: %s: a submesh would need more than 255 bones; its new bones left out",
                             shared->m_fileName);
                palette[i].resize(before);
            }

            if (palette[i].size() != before) {
                if (!st.combosBuffer || used + palette[i].size() > st.combosCapacity) { palette[i].resize(before); continue; }
                sec.m_boneComboIndex = static_cast<uint16_t>(used);
                sec.m_boneCount = static_cast<uint16_t>(palette[i].size());
                for (uint32_t k = 0; k < palette[i].size(); k++) st.combosBuffer[used + k] = static_cast<uint16_t>(palette[i][k]);
                used += static_cast<uint32_t>(palette[i].size());
                skin->m_boneCountMax = std::max<uint32_t>(skin->m_boneCountMax, sec.m_boneCount);
            }

            sec.m_boneInfluences = static_cast<uint16_t>(std::min<uint32_t>(4, std::max<uint32_t>(1, influences)));
        }

        if (st.combosBuffer) data->m_boneCombos.m_count = used;

        // The vertices: palette indices in the skin, weights (and global bones, for the CPU paths) in the model's data.
        for (uint32_t j = 0; j < s.count; j++) {
            if (s.section[j] == 0xFFFF) continue;
            const uint32_t g = skin->m_vertices[j];
            if (g >= data->m_vertices.m_count) continue;
            M2Vertex& v = data->m_vertices[g];
            const std::vector<uint32_t>& pal = palette[s.section[j]];
            const auto& list = s.influences[j];
            // Unchanged when no added bone reached it (its file weights stand).
            if (std::none_of(list.begin(), list.end(), [&](const Influence& in) { return in.bone >= st.original; })) continue;
            float sum = 0.0f;
            for (const Influence& in : list) sum += in.weight;
            int total = 0, strongest = 0;
            for (uint32_t k = 0; k < 4; k++) {
                if (k < list.size() && sum > 0.0f) {
                    const auto at = std::find(pal.begin(), pal.end(), list[k].bone);
                    const uint8_t local = static_cast<uint8_t>(at == pal.end() ? 0 : at - pal.begin());
                    const int w = static_cast<int>(std::lround(list[k].weight / sum * 255.0f));
                    skin->m_bones[j].b[k] = local;
                    v.m_weights.b[k] = static_cast<uint8_t>(std::min(255, std::max(0, w)));
                    v.m_indices.b[k] = static_cast<uint8_t>(list[k].bone < 256 ? list[k].bone : s.dominant[j]);
                    total += v.m_weights.b[k];
                } else {
                    skin->m_bones[j].b[k] = 0;
                    v.m_weights.b[k] = 0;
                    v.m_indices.b[k] = 0;
                }
            }
            v.m_weights.b[strongest] = static_cast<uint8_t>(std::min(255, std::max(0, v.m_weights.b[strongest] + 255 - total)));
        }
    }

    // After a live change: the shared model's copy of the sections, the batches' effects (influence counts pick the vertex
    // shader), and the vertex buffer uploaded again.
    void Refresh(CM2Shared* shared) {
        M2SkinProfile* skin = shared->m_skinData;
        if (!skin) return;

        if (shared->m_skinSections) {
            for (uint32_t i = 0; i < skin->m_skinSections.m_count; i++) {
                shared->m_skinSections[i].m_boneCount = skin->m_skinSections[i].m_boneCount;
                shared->m_skinSections[i].m_boneComboIndex = skin->m_skinSections[i].m_boneComboIndex;
                shared->m_skinSections[i].m_boneInfluences = skin->m_skinSections[i].m_boneInfluences;
            }
        }

        if (shared->m_effects && skin->m_indices.m_count) {
            for (uint32_t i = 0; i < skin->m_batches.m_count; i++) {
                shared->m_effects[i] = shared->GetEffect(&skin->m_batches[i]);
            }
        }

        if (shared->m_vertexBuf) {
            shared->m_vertexBuf->m_hasData = 0;
        }
    }

    void Live(CM2Shared* shared, void*) {
        if (!shared || !shared->m_data) return;
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto st = s_state.find(shared);
        if (st == s_state.end()) return;
        static const ModelRows none;
        const auto rows = s_rows.find(ModelKey(shared->m_fileName));
        const bool skinReady = st->second.skin && st->second.skin == shared->m_skinData;
        if (skinReady) Restore(shared, st->second);
        Apply(shared, st->second, rows == s_rows.end() ? none : rows->second, skinReady);
        if (skinReady) Refresh(shared);
    }
}

namespace SXC::ModelBones {
    void Register() {
        if (s_bones) return;
        Spares();
        SparesEverywhere();
        for (int i = 0; i < 4; i++) SparesIn(i);
        s_bones = Data::Register(BoneSchema());
        s_rules = Data::Register(RuleSchema());
    }

    Data::Table* Bones() { return s_bones; }
    Data::Table* Rules() { return s_rules; }

    std::string ModelKey(const char* fileName) {
        return SXC::PhysicsEdits::ModelKey(fileName);
    }

    void Tick() {
        if (!s_bones || !s_rules) return;
        const uint32_t generation = s_bones->Generation() * 31u + s_rules->Generation();
        if (generation == s_generation) return;
        const bool first = s_generation == ~0u;
        s_generation = generation;
        Snapshot();
        if (!first) {
            M2ForEachShared(Live, nullptr);
            SXC::PhysicsEdits::Invalidate();   // bodies on new bones find them anew
        }
    }

    void OnInitialize(CM2Shared* shared, bool retail) {
        if (!shared || !shared->m_data) return;
        M2Data* data = shared->m_data;
        const std::string key = ModelKey(shared->m_fileName);
        ModelRows rows;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_state.erase(shared);   // a freed model's address may be reused
            const auto found = s_rows.find(key);
            if (found != s_rows.end()) rows = found->second;
        }

        {
            std::lock_guard<std::mutex> lock(s_mutex);
            if (retail) s_retail.insert(shared); else s_retail.erase(shared);
        }

        const bool edited = !rows.bones.empty() || SXC::PhysicsEdits::HasRows(key);
        // Retail files (read by the retail loader into the same layout) only when edited (2026-12-06, first tried on
        // 7az_ivybush_a03): "spare bones on every model" leaves them alone until they've proven themselves.
        if (retail && !edited) return;
        const uint32_t spares = (edited || SparesFor(key)) ? static_cast<uint32_t>(Spares().Get()) : 0u;
        const uint32_t added = static_cast<uint32_t>(rows.bones.size()) + spares;
        const uint32_t original = data->m_bones.m_count;

        if (!added || original + added > 0xFFFE) return;

        // The bone list grown: a bigger array near the model's data (32-bit self-relative offsets), the file's bones first.
        M2CompBone* bones = static_cast<M2CompBone*>(OsAllocNear(data, (original + added) * sizeof(M2CompBone)));
        if (!bones) return;
        std::memcpy(bones, data->m_bones.Data(), original * sizeof(M2CompBone));
        std::memset(bones + original, 0, added * sizeof(M2CompBone));

        // A bone's tracks hold M2Arrays, whose offsets are relative to the array itself: copied to a new address they point
        // elsewhere. Each is set back onto the data it pointed at (crashed in M2AnimateTrack on the first animated bone).
        const M2CompBone* from = data->m_bones.Data();
        const auto fix = [](auto& to, const auto& source) {
            to.m_sequenceTimes.Set(source.m_sequenceTimes.m_count ? source.m_sequenceTimes.Data() : nullptr);
            to.m_sequenceKeys.Set(source.m_sequenceKeys.m_count ? source.m_sequenceKeys.Data() : nullptr);
        };

        for (uint32_t i = 0; i < original; i++) {
            fix(bones[i].m_translationTrack, from[i].m_translationTrack);
            fix(bones[i].m_rotationTrack, from[i].m_rotationTrack);
            fix(bones[i].m_scaleTrack, from[i].m_scaleTrack);
        }

        for (uint32_t i = original; i < original + added; i++) {
            bones[i].m_boneId = 0xFFFFFFFFu;     // no key bone unless a row asks
            bones[i].m_parentIndex = original ? 0 : 0xFFFF;
            bones[i].m_translationTrack.m_loopIndex = 0xFFFF;
            bones[i].m_rotationTrack.m_loopIndex = 0xFFFF;
            bones[i].m_scaleTrack.m_loopIndex = 0xFFFF;
            if (original) bones[i].m_pivot = bones[0].m_pivot;
        }

        data->m_bones.Set(bones);
        data->m_bones.m_count = original + added;

        State st;
        st.original = original;
        st.total = original + added;
        st.rowOf.assign(added, 0);
        st.bones = bones;

        // Key bones the rows ask for (at load only: the game's lookups read them from here on).
        for (uint32_t i = 0; i < rows.bones.size(); i++) {
            const int32_t id = rows.bones[i].keyBone;
            st.rowOf[i] = rows.bones[i].id;
            if (id < 0 || id > 1024) continue;
            const uint32_t bone = original + i;
            bones[bone].m_boneId = static_cast<uint32_t>(id);

            if (static_cast<uint32_t>(id) >= data->m_boneIndicesById.m_count) {
                const uint32_t count = static_cast<uint32_t>(id) + 1;
                uint16_t* lookup = static_cast<uint16_t*>(OsAllocNear(data, count * sizeof(uint16_t)));
                if (!lookup) continue;
                for (uint32_t k = 0; k < count; k++) lookup[k] = k < data->m_boneIndicesById.m_count ? data->m_boneIndicesById[k] : 0xFFFF;
                data->m_boneIndicesById.Set(lookup);
                data->m_boneIndicesById.m_count = count;
                st.lookup = lookup;
                st.lookupCount = count;
            }

            if (data->m_boneIndicesById[id] == 0xFFFF || data->m_boneIndicesById[id] >= original) {
                data->m_boneIndicesById[id] = static_cast<uint16_t>(bone);
            } else {
                SXC::Log("model bones: %s: key bone %d exists already (bone %u); the new bone doesn't take it", shared->m_fileName, id,
                         data->m_boneIndicesById[id]);
            }
        }

        Apply(shared, st, rows, false);   // parents and pivots (the skin isn't there yet)
        SXC::Log("model bones: %s: %u bone(s) added (%u for rows, %u spare)", shared->m_fileName, added,
                 static_cast<uint32_t>(rows.bones.size()), spares);
        std::lock_guard<std::mutex> lock(s_mutex);
        s_state[shared] = std::move(st);
    }

    void OnSkinProfile(CM2Shared* shared) {
        if (!shared || !shared->m_skinData) return;
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto st = s_state.find(shared);
        if (st == s_state.end()) return;
        if (st->second.skin != shared->m_skinData) Save(shared, st->second);   // a profile seen for the first time
        else Restore(shared, st->second);
        static const ModelRows none;
        const auto rows = s_rows.find(ModelKey(shared->m_fileName));
        Apply(shared, st->second, rows == s_rows.end() ? none : rows->second, true);
    }

    void OnDataMoved(CM2Shared* shared, const M2Data* from, uint32_t size, M2Data* to) {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto found = s_state.find(shared);
        if (found == s_state.end() || !from || !to) return;
        State& st = found->second;
        const uintptr_t oldBase = reinterpret_cast<uintptr_t>(from), oldEnd = oldBase + size;
        const intptr_t delta = reinterpret_cast<intptr_t>(to) - reinterpret_cast<intptr_t>(from);
        const auto reach = [](const void* field, const void* target) {
            const intptr_t d = reinterpret_cast<intptr_t>(target) - reinterpret_cast<intptr_t>(field);
            return d > INT32_MIN && d < INT32_MAX;
        };

        // Our bones' tracks point at keyframes inside the block: shift them with it.
        if (st.bones) {
            const auto shift = [&](auto& array) {
                if (!array.m_count) return;
                const uintptr_t target = reinterpret_cast<uintptr_t>(array.Data());
                if (target >= oldBase && target < oldEnd) array.Set(reinterpret_cast<decltype(array.Data())>(target + delta));
            };
            for (uint32_t i = 0; i < st.total; i++) {
                shift(st.bones[i].m_translationTrack.m_sequenceTimes); shift(st.bones[i].m_translationTrack.m_sequenceKeys);
                shift(st.bones[i].m_rotationTrack.m_sequenceTimes); shift(st.bones[i].m_rotationTrack.m_sequenceKeys);
                shift(st.bones[i].m_scaleTrack.m_sequenceTimes); shift(st.bones[i].m_scaleTrack.m_sequenceKeys);
            }

            // The block's field back onto our array - copied near the new block if it's out of the offsets' reach.
            if (!reach(&to->m_bones, st.bones)) {
                M2CompBone* moved = static_cast<M2CompBone*>(OsAllocNear(to, st.total * sizeof(M2CompBone)));
                if (moved) {
                    std::memcpy(moved, st.bones, st.total * sizeof(M2CompBone));
                    for (uint32_t i = 0; i < st.total; i++) {
                        const auto fix = [](auto& dst, const auto& src) {
                            dst.m_sequenceTimes.Set(src.m_sequenceTimes.m_count ? src.m_sequenceTimes.Data() : nullptr);
                            dst.m_sequenceKeys.Set(src.m_sequenceKeys.m_count ? src.m_sequenceKeys.Data() : nullptr);
                        };
                        fix(moved[i].m_translationTrack, st.bones[i].m_translationTrack);
                        fix(moved[i].m_rotationTrack, st.bones[i].m_rotationTrack);
                        fix(moved[i].m_scaleTrack, st.bones[i].m_scaleTrack);
                    }
                    st.bones = moved;
                }
            }
            to->m_bones.Set(st.bones);
            to->m_bones.m_count = st.total;
        }

        const auto again = [&](auto& field, auto*& ours, uint32_t count) {
            if (!ours) return;
            if (!reach(&field, ours)) {
                using T = std::remove_pointer_t<std::remove_reference_t<decltype(ours)>>;
                T* moved = static_cast<T*>(OsAllocNear(to, std::max<uint32_t>(1, count) * sizeof(T)));
                if (!moved) return;
                std::memcpy(moved, ours, count * sizeof(T));
                ours = moved;
            }
            field.Set(ours);
        };
        again(to->m_boneIndicesById, st.lookup, st.lookupCount);
        again(to->m_boneCombos, st.combosBuffer, st.combosCapacity);
    }

    void AfterSkinProfile(CM2Shared* shared) {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_state.count(shared)) shared->m_maxInstances = 1;
    }

    uint32_t BoneOf(const CM2Shared* shared, uint32_t rowId) {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto st = s_state.find(shared);
        if (st == s_state.end() || !rowId) return kNone;
        const auto found = std::find(st->second.rowOf.begin(), st->second.rowOf.end(), rowId);
        return found == st->second.rowOf.end() ? kNone : st->second.original + static_cast<uint32_t>(found - st->second.rowOf.begin());
    }

    uint32_t RowOf(const CM2Shared* shared, uint32_t bone) {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto st = s_state.find(shared);
        if (st == s_state.end() || bone < st->second.original || bone - st->second.original >= st->second.rowOf.size()) return 0;
        return st->second.rowOf[bone - st->second.original];
    }

    bool StatusOf(const CM2Shared* shared, Status& out) {
        out = Status();
        out.original = out.total = shared && shared->m_data ? shared->m_data->m_bones.m_count : 0;
        std::lock_guard<std::mutex> lock(s_mutex);
        out.retail = s_retail.count(shared) != 0;
        const auto st = s_state.find(shared);
        const auto rows = s_rows.find(ModelKey(shared ? shared->m_fileName : ""));
        if (st == s_state.end()) {
            out.waiting = rows == s_rows.end() ? 0 : static_cast<uint32_t>(rows->second.bones.size());
            return false;
        }
        out.original = st->second.original;
        out.total = st->second.total;
        out.used = static_cast<uint32_t>(std::count_if(st->second.rowOf.begin(), st->second.rowOf.end(), [](uint32_t r) { return r != 0; }));
        out.waiting = st->second.waiting;
        return true;
    }

    void GeosetsOf(const CM2Shared* shared, std::vector<Geoset>& out) {
        out.clear();
        const M2SkinProfile* skin = shared ? shared->m_skinData : nullptr;
        if (!skin) return;
        for (uint32_t i = 0; i < skin->m_skinSections.m_count; i++) {
            const uint32_t id = M2SkinSectionGeosetId(*skin, skin->m_skinSections[i]);
            const auto found = std::find_if(out.begin(), out.end(), [id](const Geoset& g) { return g.id == id; });
            if (found != out.end()) found->vertices += skin->m_skinSections[i].m_vertexCount;
            else out.push_back(Geoset{ id, skin->m_skinSections[i].m_vertexCount });
        }
        std::sort(out.begin(), out.end(), [](const Geoset& a, const Geoset& b) { return a.id < b.id; });
    }

    void IslandsOf(const CM2Shared* shared, std::vector<Island>& out) {
        out.clear();
        Skin s;
        if (!shared || !Read(shared, s)) return;
        FindIslands(s);
        std::unordered_map<uint32_t, size_t> index;
        std::vector<Vec> sums;
        for (uint32_t j = 0; j < s.count; j++) {
            if (s.section[j] == 0xFFFF) continue;
            auto found = index.find(s.island[j]);
            if (found == index.end()) {
                found = index.emplace(s.island[j], out.size()).first;
                Island is{};
                is.top[2] = -1e9f;
                is.bone = s.dominant[j];
                is.geoset = s.geoset[j];
                out.push_back(is);
                sums.push_back(Vec{});
            }
            Island& is = out[found->second];
            is.vertices++;
            sums[found->second] = Add(sums[found->second], s.position[j]);
            if (s.position[j].z > is.top[2]) { is.top[0] = s.position[j].x; is.top[1] = s.position[j].y; is.top[2] = s.position[j].z; }
        }
        for (size_t i = 0; i < out.size(); i++) {
            const Vec c = Mul(sums[i], 1.0f / static_cast<float>(std::max<uint32_t>(1, out[i].vertices)));
            out[i].centre[0] = c.x; out[i].centre[1] = c.y; out[i].centre[2] = c.z;
        }
        // Top to bottom (by each island's highest vertex): what you can tell from looking at the model.
        std::sort(out.begin(), out.end(), [](const Island& a, const Island& b) { return a.top[2] > b.top[2]; });
    }

    void IslandAt(const CM2Shared* shared, const float point[3], std::vector<float>& xyzb) {
        xyzb.clear();
        Skin s;
        if (!shared || !Read(shared, s)) return;
        FindIslands(s);
        const Vec a = Of(point);
        uint32_t best = kNone;
        float nearest = 1e9f;
        for (uint32_t j = 0; j < s.count; j++) {
            if (s.section[j] == 0xFFFF) continue;
            const float d = Length(Sub(s.position[j], a));
            if (d < nearest) { nearest = d; best = j; }
        }
        if (best == kNone) return;
        for (uint32_t j = 0; j < s.count; j++) {
            if (s.island[j] == s.island[best]) xyzb.insert(xyzb.end(), { s.position[j].x, s.position[j].y, s.position[j].z, static_cast<float>(s.dominant[j]) });
        }
    }

    bool NearestVertex(const CM2Shared* shared, const float point[3], float out[3]) {
        Skin s;
        if (!shared || !Read(shared, s)) return false;
        const Vec a = Of(point);
        float nearest = 1e9f;
        for (uint32_t j = 0; j < s.count; j++) {
            if (s.section[j] == 0xFFFF) continue;
            const float d = Length(Sub(s.position[j], a));
            if (d < nearest) { nearest = d; out[0] = s.position[j].x; out[1] = s.position[j].y; out[2] = s.position[j].z; }
        }
        return nearest < 1e8f;
    }

    void RulesOf(const CM2Shared* shared, uint32_t boneRow, std::vector<RuleShape>& out) {
        out.clear();
        if (!shared || !boneRow) return;
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto rows = s_rows.find(ModelKey(shared->m_fileName));
        if (rows == s_rows.end()) return;
        for (const RuleRow& r : rows->second.rules) {
            if (r.bone != boneRow) continue;
            RuleShape shape{};
            shape.id = r.id;
            shape.kind = r.kind;
            shape.mode = r.mode;
            shape.radius = r.radius;
            shape.falloff = r.falloff;
            for (int k = 0; k < 3; k++) { shape.a[k] = r.a[k]; shape.b[k] = r.b[k]; }
            out.push_back(shape);
        }
    }

    void WeightsOf(const CM2Shared* shared, uint32_t bone, std::vector<float>& xyzw) {
        xyzw.clear();
        Skin s;
        if (!shared || !Read(shared, s)) return;
        for (uint32_t j = 0; j < s.count; j++) {
            for (const Influence& in : s.influences[j]) {
                if (in.bone != bone) continue;
                xyzw.insert(xyzw.end(), { s.position[j].x, s.position[j].y, s.position[j].z, in.weight });
            }
        }
    }
}
