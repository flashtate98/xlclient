#pragma once

#include <cstdint>
#include <string>
#include <vector>

class CM2Model;
class CM2Shared;
class M2Data;

namespace SXC::Data {
    class Table;
}

// Bones added to models (kb: physics-editor, research bone-adder-2026-12-05): a model feature, not a physics one - physics
// bodies are their first user; lights, attachments, items can use them too. Rows of two cdbc tables keyed by model path:
//
// ModelBones: a new bone - its parent (an existing bone or another new one), its pivot (the top or centre of what it takes,
// or a point), optionally a key bone id and a name CRC (off by default: the game looks bones up by those, so a new bone
// only answers to them when asked to). ModelBoneRules: what a new bone takes - submesh (by geoset id, + a radius), island
// (the connected piece of mesh nearest a point), sphere, capsule, box; each adds or cuts out, with a falloff for soft
// edges. Adds together make the selection (none: the whole model), cuts take from it; the order doesn't matter.
//
// Applied at load in two steps (CM2Shared): the bones appended to the model's bone list (Initialize, before the skin
// loads), then the weights, the touched submeshes' palettes and influence counts (InitializeSkinProfile). The number of
// bones is fixed at load (instances size their bone arrays once): a model loads with its rows' bones plus some spares
// (settings), which later rows take live; past them a row waits for the model to load again. Never baked into a file.
namespace SXC::ModelBones {
    // Stored: never renumber.
    enum RuleKind : uint32_t { RuleSubmesh = 0, RuleIsland = 1, RuleSphere = 2, RuleCapsule = 3, RuleBox = 4 };
    enum RuleMode : uint32_t { ModeAdd = 0, ModeCut = 1 };
    enum PivotMode : uint32_t { PivotTop = 0, PivotCentre = 1, PivotPoint = 2 };
    constexpr uint32_t kFlagDisabled = 0x1;
    constexpr uint32_t kNone = 0xFFFFFFFFu;

    void Register();
    Data::Table* Bones();
    Data::Table* Rules();

    // Every frame (main thread): an edit re-applies the rules on the loaded models (bones taken from their spares).
    void Tick();

    // CM2Shared::Initialize, before the skin profile (any thread): the model's new bones appended. `retail` (read by the
    // retail loader): only with rows of its own, never by "spare bones on every model".
    void OnInitialize(CM2Shared* shared, bool retail);
    // CM2Shared::InitializeSkinProfile, first (any thread): the weights, palettes and influence counts.
    void OnSkinProfile(CM2Shared* shared);
    // CM2Shared::ConvertTextureValuesToCombos copies the model's data block to a bigger one (x64): called between the copy
    // and freeing the old (`from`, `size` bytes). Our arrays outside the block are pointed at again from the new one, and
    // our bones' tracks shifted into it.
    void OnDataMoved(CM2Shared* shared, const M2Data* from, uint32_t size, M2Data* to);
    // CM2Shared::InitializeSkinProfile, after it chose m_maxInstances: one instance per draw for a model with new bones
    // (instanced draws offset bone indices by the palette's size, which our edits change).
    void AfterSkinProfile(CM2Shared* shared);

    // The bone a ModelBones row has in this model now (kNone: not given one - no slot left, or not loaded yet).
    uint32_t BoneOf(const CM2Shared* shared, uint32_t rowId);
    // The ModelBones row a bone of this model belongs to (0: a file's bone or a free spare).
    uint32_t RowOf(const CM2Shared* shared, uint32_t bone);

    struct Status {
        uint32_t original = 0;   // the file's bones
        uint32_t total = 0;      // with ours
        uint32_t used = 0;       // ours given to rows
        uint32_t waiting = 0;    // rows of this model without a bone (none free: load the model again)
        bool retail = false;     // read by the retail loader (added bones only with rows of its own)
    };
    bool StatusOf(const CM2Shared* shared, Status& out);

    // The model's submeshes by geoset id (vertices in each), and its islands (connected pieces, vertices welded by
    // position): for the editor.
    struct Geoset { uint32_t id; uint32_t vertices; };
    void GeosetsOf(const CM2Shared* shared, std::vector<Geoset>& out);
    struct Island { float centre[3]; float top[3]; uint32_t vertices; uint32_t bone; uint32_t geoset; };
    void IslandsOf(const CM2Shared* shared, std::vector<Island>& out);   // top to bottom (by their highest vertex)
    // The island an island rule at `point` takes (x, y, z, its vertices' main bone - model space, rest pose): the page's hover.
    void IslandAt(const CM2Shared* shared, const float point[3], std::vector<float>& xyzb);
    // The model's vertex nearest `point` (rest pose): an island rule's point snapped onto the mesh.
    bool NearestVertex(const CM2Shared* shared, const float point[3], float out[3]);

    // A new bone's rules as they apply now (the enabled ones): drawn in the world.
    struct RuleShape { uint32_t id, kind, mode; float a[3], b[3], radius, falloff; };
    void RulesOf(const CM2Shared* shared, uint32_t boneRow, std::vector<RuleShape>& out);

    // The vertices weighted to `bone` (model space) and their weight 0..1: for the marker.
    void WeightsOf(const CM2Shared* shared, uint32_t bone, std::vector<float>& xyzw);

    // The key the rows carry: the path in lower case with '\', .mdx as .m2.
    std::string ModelKey(const char* fileName);
}
