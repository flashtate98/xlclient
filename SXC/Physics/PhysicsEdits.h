#pragma once

#include <cstdint>
#include <string>

class CM2Model;
class CM2Shared;

namespace SXC::Data {
    class Table;
}

// The physics editor's data (kb: physics-editor): bodies and joints on a model's existing bones, as rows of two cdbc
// tables keyed by model path, baked into the same M2Physics::Data a retail .phys gives - so our solver, its collisions, the
// wind and the Physics panel work on them unchanged.
//
// PhysicsBodies: one body per row - a bone, follows it or simulated, one shape (capsule, sphere, box) given from the bone's
// pivot along the model's axes, mass and motion values. PhysicsJoints: two bodies (BodyA 0 = the bone's parent, an implicit
// body following it), the kind (shoulder, hinge, weld, ball), an anchor from body B's pivot, an axis, limits, springs, a
// motor and its target (the rest pose, or the animation - "spring to the animation", which also keeps a baked sway).
//
// Models with physics of their own (a retail file) keep it; overriding those is a later step. An edit rebuilds the physics of
// every loaded model it names (Tick); a model loaded later builds it at load (OnLoaded).
namespace SXC::PhysicsEdits {
    // Stored: never renumber.
    enum BodyKind : uint32_t { BodyFollows = 0, BodySimulated = 1 };
    enum ShapeKind : uint32_t { ShapeCapsule = 0, ShapeSphere = 1, ShapeBox = 2 };
    enum JointKind : uint32_t { JointShoulder = 0, JointHinge = 1, JointWeld = 2, JointBall = 3 };
    enum Target : uint32_t { TargetRest = 0, TargetAnimation = 1 };
    constexpr uint32_t kFlagDisabled = 0x1;

    void Register();
    Data::Table* Bodies();
    Data::Table* Joints();

    // Every frame (main thread, outside the scene's animation): an edit rebuilds the physics of the loaded models it names.
    void Tick();

    // CM2Shared::Initialize after the file's physics (any thread): the editor's bodies and joints when the file has none.
    void OnLoaded(CM2Shared* shared);

    // The model's physics is the editor's (false: the file's, or none).
    bool IsOurs(const CM2Shared* shared);

    // Rows for this model key exist (any thread; the model then loads with spare bones: SXC::ModelBones).
    bool HasRows(const std::string& key);
    // Rebuild every model's physics at the next Tick (the bones under it changed: SXC::ModelBones).
    void Invalidate();

    // The key the rows carry: the path in lower case with '\', .mdx as .m2.
    std::string ModelKey(const char* fileName);

    // The bone has its own animation (flags 0x280: keys of its own).
    bool Animated(const CM2Shared* shared, uint32_t bone);
    // Vertices weighted mostly to the bone.
    uint32_t VerticesOn(const CM2Shared* shared, uint32_t bone);

    // A simulated body on `bone` fitted to the vertices weighted to it, and a shoulder joint to the bone's parent (its body
    // if the editor gave it one: a chain), as two new rows. The body's row id; 0 with `error` on failure.
    uint32_t AddBody(const CM2Model* model, uint32_t bone, std::string& error);
    // The body row's shape fitted again to its bone's vertices.
    bool Refit(const CM2Model* model, uint32_t bodyId, std::string& error);
}
