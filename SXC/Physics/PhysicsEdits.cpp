#include "SXC/Physics/PhysicsEdits.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "SXC/Data/Data.h"
#include "SXC/Log.h"
#include "SXC/Models/ModelBones.h"

namespace {
    using namespace SXC::PhysicsEdits;

    SXC::Data::Table* s_bodies;
    SXC::Data::Table* s_joints;

    // --- the tables ---------------------------------------------------------------------------------------------------------

    SXC::Data::Schema BodySchema() {
        SXC::Data::Schema s("PhysicsBodies", "DBFilesClient\\PhysicsBodies.cdbc");
        s.Description("The physics editor's bodies (kb: physics-editor): one per row, on a bone of a model, following it or "
                      "simulated, with one shape given from the bone's pivot along the model's axes. Joints (PhysicsJoints) tie "
                      "them together and to the model. Models with physics of their own (a retail file) keep theirs.");
        s.Id();
        s.String("Name").Group("Body").Tooltip("A name for the editor (\"lamp\", \"flag tip\"); never read.");
        s.Path("Model").Group("Body").Tooltip("The model's path (any case, / or \\; .mdx and .m2 alike).");
        s.Uint("Bone").Group("Body").Tooltip("The bone it sits on (the model's bone index).");
        s.Enum("Type").Group("Body").Value(BodyFollows, "follows its bone").Value(BodySimulated, "simulated").Default(BodySimulated)
            .Tooltip("Simulated: the solver moves it and writes its pose into the bone (the bones below follow). Follows its bone: "
                     "it moves with the animation and pushes the simulated ones (a collider, or the anchor of a chain).");
        s.Enum("Shape").Group("Shape").Value(ShapeCapsule, "capsule").Value(ShapeSphere, "sphere").Value(ShapeBox, "box")
            .Tooltip("Its shape, for mass and collisions.");
        s.Vector("A", 3).Group("Shape").Tooltip("yd from the bone's pivot, model axes: a capsule's first end, a sphere's or a box's centre.");
        s.Vector("B", 3).Group("Shape").Tooltip("A capsule's second end; a box's half sizes. Unused for a sphere.");
        s.Float("Radius").Group("Shape").Default(0.05).Tooltip("yd: a capsule's or a sphere's radius.");
        s.Float("Density").Group("Material").Default(1000.0).Tooltip("Mass per volume (water 1000). Only the bodies' ratios matter: "
                                                                      "a heavy lamp on a light chain.");
        s.Float("Friction").Group("Material").Default(0.7).Tooltip("Against the world and the other bodies.");
        s.Float("Restitution").Group("Material").Default(0.1).Tooltip("Bounce, 0..1.");
        s.Float("GravityScale").Group("Motion").Default(1.0).Tooltip("x gravity (10 yd/s2); 0 floats.");
        s.Float("LinearDamping").Group("Motion").Default(0.5).Tooltip("Per second, against the air - which our wind moves: 0 ignores "
                                                                       "the wind, higher is lighter (carried sooner) and calmer.");
        s.Float("AngularDamping").Group("Motion").Default(0.5).Tooltip("Per second: how soon its spin dies down.");
        s.Float("FollowFactor").Group("Motion").Default(0.9).Tooltip("A following body: how far it jumps to its bone's pose each "
                                                                      "step, the rest swept (retail's).");
        s.Flags("Flags").Group("Body").Bit(kFlagDisabled, "disabled (kept, not built)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        // Appended (2026-12-05): a body on a bone added to the model (ModelBones), by its row - a new bone's index can change.
        s.ForeignKey("ModelBone", "ModelBones").Group("Body").Tooltip("A bone added to the model (ModelBones) it sits on, in place "
                                                                      "of Bone; 0: Bone.");
        return s;
    }

    SXC::Data::Schema JointSchema() {
        SXC::Data::Schema s("PhysicsJoints", "DBFilesClient\\PhysicsJoints.cdbc");
        s.Description("The physics editor's joints (kb: physics-editor): two bodies of PhysicsBodies held together - body A the "
                      "anchor side (0: the bone's parent, an implicit body following it), body B the hanging side.");
        s.Id();
        s.Path("Model").Group("Joint").Tooltip("The model's path (the bodies' model).");
        s.ForeignKey("BodyA", "PhysicsBodies").Group("Joint").Tooltip("What body B hangs from: a body, or 0 = a bone that only "
                                                                       "follows its animation (HangBone).");
        s.ForeignKey("BodyB", "PhysicsBodies").Group("Joint").Tooltip("The hanging side.");
        s.Enum("Type").Group("Joint").Value(JointShoulder, "shoulder - ball in a socket, limited to a cone")
            .Value(JointHinge, "hinge - turns around one axis, like a door").Value(JointWeld, "weld - held in place, springy or rigid")
            .Value(JointBall, "ball - ball in a socket, no limits").Tooltip("How the two may move against each other.");
        s.Vector("Anchor", 3).Group("Frame").Tooltip("yd from body B's bone pivot, model axes: the point the two turn around (the "
                                                     "hinge's pin, the socket's centre). 0 = body B's pivot.");
        s.Vector("Axis", 3).Group("Frame").Tooltip("A direction in model axes (x, y, z; only the direction counts; 0,0,0 reads as "
                                                   "down). Shoulder: along the hanging part, from the anchor - the cone opens around "
                                                   "it and twist turns around it. Hinge: the pin it turns around. Unused by weld and "
                                                   "ball.");
        s.Vector("Limits", 2).Group("Limits").Tooltip("Degrees, lower and upper (equal: no limit). Shoulder: how far it may turn "
                                                      "around its own axis (twist). Hinge: how far it may turn around the pin.");
        s.Float("Cone").Group("Limits").Default(45.0).Tooltip("Shoulder only: degrees the hanging part may tilt away from where it "
                                                              "rests (10..170).");
        s.Vector("Spring", 4).Group("Springs").Tooltip("A weld's springs: angular Hz, damping ratio, linear Hz, damping ratio (0 Hz: rigid).");
        s.Vector("Motor", 3).Group("Motor").Tooltip("A shoulder's or hinge's pull back to its target: Hz, damping ratio, the most torque "
                                                    "(0: off).");
        s.Enum("Target").Group("Motor").Value(TargetRest, "the rest pose").Value(TargetAnimation, "the animation")
            .Tooltip("What the motor pulls towards. The animation: a bone's baked sway shows through, softened, pushed by wind "
                     "and units (and out of the physics range the bone plays its animation anyway). The rest pose: the "
                     "simulation replaces the animation.");
        s.Flags("Flags").Group("Joint").Bit(kFlagDisabled, "disabled (kept, not built)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        // Appended (2026-12-05): which bone a joint with BodyA 0 hangs from. Old rows read 0: the parent bone, as before.
        s.Uint("HangBone").Group("Joint").Tooltip("With BodyA 0: the file's bone body B hangs from, + 1 (0: body B's bone's parent). "
                                                  "The page shows it as \"follows bone N\".");
        // Appended (2026-12-06): an added bone's number changes between loads, so a joint names one by its row.
        s.ForeignKey("HangNew", "ModelBones").Group("Joint").Tooltip("With BodyA 0: a bone added to the model (ModelBones) body B "
                                                                     "hangs from, by its row; wins over HangBone. 0: HangBone.");
        return s;
    }

    // --- the snapshot the loader thread may read ---------------------------------------------------------------------------

    struct BodyRow {
        uint32_t id = 0, bone = 0, type = BodySimulated, shape = ShapeCapsule, modelBone = 0;
        float a[3] = {}, b[3] = {}, radius = 0.05f, density = 1000.0f, friction = 0.7f, restitution = 0.1f;
        float gravity = 1.0f, linearDamping = 0.5f, angularDamping = 0.5f, follow = 0.9f;
    };

    struct JointRow {
        uint32_t id = 0, bodyA = 0, bodyB = 0, type = JointShoulder, target = TargetRest, hangBone = 0, hangNew = 0;
        float anchor[3] = {}, axis[3] = { 0.0f, 0.0f, -1.0f }, limits[2] = {}, cone = 45.0f, spring[4] = {}, motor[3] = {};
    };

    struct ModelRows {
        std::vector<BodyRow> bodies;
        std::vector<JointRow> joints;
    };

    std::mutex s_mutex;
    uint32_t s_generation = ~0u;
    std::unordered_map<std::string, ModelRows> s_rows;                        // by model key
    std::unordered_map<const CM2Shared*, const M2Physics::Data*> s_ours;       // the data we gave each model

    void Snapshot() {
        std::unordered_map<std::string, ModelRows> rows;

        for (uint32_t i = 0; i < s_bodies->RowCount(); i++) {
            const SXC::Data::Row r = s_bodies->At(i);

            if (r.Uint("Flags") & kFlagDisabled) {
                continue;
            }

            BodyRow b;
            b.id = r.Id();
            b.bone = r.Uint("Bone");
            b.modelBone = r.Uint("ModelBone");
            b.type = r.Uint("Type");
            b.shape = r.Uint("Shape");

            for (uint32_t k = 0; k < 3; k++) {
                b.a[k] = r.Float("A", k);
                b.b[k] = r.Float("B", k);
            }

            b.radius = r.Float("Radius");
            b.density = r.Float("Density");
            b.friction = r.Float("Friction");
            b.restitution = r.Float("Restitution");
            b.gravity = r.Float("GravityScale");
            b.linearDamping = r.Float("LinearDamping");
            b.angularDamping = r.Float("AngularDamping");
            b.follow = r.Float("FollowFactor");
            rows[ModelKey(r.String("Model").c_str())].bodies.push_back(b);
        }

        for (uint32_t i = 0; i < s_joints->RowCount(); i++) {
            const SXC::Data::Row r = s_joints->At(i);

            if (r.Uint("Flags") & kFlagDisabled) {
                continue;
            }

            JointRow j;
            j.id = r.Id();
            j.bodyA = r.Uint("BodyA");
            j.bodyB = r.Uint("BodyB");
            j.type = r.Uint("Type");
            j.target = r.Uint("Target");
            j.hangBone = r.Uint("HangBone");
            j.hangNew = r.Uint("HangNew");

            for (uint32_t k = 0; k < 3; k++) {
                j.anchor[k] = r.Float("Anchor", k);
                j.axis[k] = r.Float("Axis", k);
                j.motor[k] = r.Float("Motor", k);
            }

            for (uint32_t k = 0; k < 2; k++) {
                j.limits[k] = r.Float("Limits", k);
            }

            for (uint32_t k = 0; k < 4; k++) {
                j.spring[k] = r.Float("Spring", k);
            }

            j.cone = r.Float("Cone");
            rows[ModelKey(r.String("Model").c_str())].joints.push_back(j);
        }

        std::lock_guard<std::mutex> lock(s_mutex);
        s_rows.swap(rows);
    }

    // --- building M2Physics::Data ------------------------------------------------------------------------------------------

    struct Vec { float x = 0, y = 0, z = 0; };
    Vec Of(const float* f) { return Vec{ f[0], f[1], f[2] }; }
    Vec Sub(Vec a, Vec b) { return Vec{ a.x - b.x, a.y - b.y, a.z - b.z }; }
    Vec Add(Vec a, Vec b) { return Vec{ a.x + b.x, a.y + b.y, a.z + b.z }; }
    Vec Mul(Vec a, float s) { return Vec{ a.x * s, a.y * s, a.z * s }; }
    float Dot(Vec a, Vec b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
    Vec Cross(Vec a, Vec b) { return Vec{ a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
    float Length(Vec a) { return std::sqrt(Dot(a, a)); }
    Vec Normal(Vec a, Vec fallback) { const float l = Length(a); return l > 1e-6f ? Mul(a, 1.0f / l) : fallback; }
    void Put(float* out, Vec v) { out[0] = v.x; out[1] = v.y; out[2] = v.z; }

    Vec PivotOf(const M2Data* m, uint32_t bone) {
        const C3Vector& p = m->m_bones[bone].m_pivot;
        return Vec{ p.x, p.y, p.z };
    }

    // A joint frame: z the given axis, x any perpendicular, y = z x x (right-handed); the same axes on both bodies, so the rest
    // pose has no error.
    void Axes(M2Physics::Frame& f, Vec axis) {
        const Vec z = Normal(axis, Vec{ 0.0f, 0.0f, -1.0f });
        const Vec helper = std::fabs(z.x) < 0.9f ? Vec{ 1.0f, 0.0f, 0.0f } : Vec{ 0.0f, 1.0f, 0.0f };
        const Vec x = Normal(Sub(helper, Mul(z, Dot(helper, z))), Vec{ 1.0f, 0.0f, 0.0f });
        const Vec y = Cross(z, x);
        Put(f.axes, x);
        Put(f.axes + 3, y);
        Put(f.axes + 6, z);
    }

    std::shared_ptr<M2Physics::Data> Build(const CM2Shared* shared, const ModelRows& rows, std::string& notes) {
        const M2Data* m = shared->m_data;
        const uint32_t boneCount = m ? m->m_bones.m_count : 0;

        if (!boneCount || rows.bodies.empty()) {
            return nullptr;
        }

        auto d = std::make_shared<M2Physics::Data>();
        d->version = 6;
        d->hasPhyt = true;
        d->phyt = 0;   // a ragdoll following the model, as worn items
        std::unordered_map<uint32_t, uint32_t> byId;            // row id -> body
        std::unordered_map<uint32_t, uint32_t> followingOnBone; // bone -> a following body on it

        for (const BodyRow& row : rows.bodies) {
            BodyRow r = row;

            // On a bone added to the model: where its row sits in this model now.
            if (r.modelBone) {
                const uint32_t bone = SXC::ModelBones::BoneOf(shared, r.modelBone);

                if (bone == SXC::ModelBones::kNone) {
                    notes += "body " + std::to_string(r.id) + ": its new bone #" + std::to_string(r.modelBone) + " isn't in the model (yet); ";
                    continue;
                }

                r.bone = bone;
            }

            if (r.bone >= boneCount) {
                notes += "body " + std::to_string(r.id) + ": no bone " + std::to_string(r.bone) + "; ";
                continue;
            }

            M2Physics::Body b;
            b.type = r.type == BodySimulated ? M2Physics::BodyDynamic : M2Physics::BodyAnimated;
            b.bone = static_cast<uint16_t>(r.bone);
            Put(b.position, PivotOf(m, r.bone));
            b.gravityScale = r.gravity;
            b.linearDamping = std::max(0.0f, r.linearDamping);
            b.angularDamping = std::max(0.0f, r.angularDamping);
            b.followFactor = r.follow;
            b.sxcWrite = b.type == M2Physics::BodyDynamic;
            b.attachment = b.type == M2Physics::BodyDynamic ? 0 : 0x8000;

            M2Physics::Shape s;
            s.friction = r.friction;
            s.restitution = r.restitution;
            s.density = r.density > 0.0f ? r.density : 1000.0f;
            const float radius = std::max(0.005f, r.radius);

            if (r.shape == ShapeSphere) {
                M2Physics::Sphere sp;
                std::copy(r.a, r.a + 3, sp.center);
                sp.radius = radius;
                s.type = M2Physics::ShapeSphere;
                s.index = static_cast<uint16_t>(d->spheres.size());
                d->spheres.push_back(sp);
            } else if (r.shape == ShapeBox) {
                M2Physics::Box bx;
                std::copy(r.a, r.a + 3, bx.frame.origin);

                for (int k = 0; k < 3; k++) {
                    bx.halfExtents[k] = std::max(0.005f, std::fabs(r.b[k]));
                }

                s.type = M2Physics::ShapeBox;
                s.index = static_cast<uint16_t>(d->boxes.size());
                d->boxes.push_back(bx);
            } else {
                M2Physics::Capsule c;
                std::copy(r.a, r.a + 3, c.a);
                std::copy(r.b, r.b + 3, c.b);
                c.radius = radius;
                s.type = M2Physics::ShapeCapsule;
                s.index = static_cast<uint16_t>(d->capsules.size());
                d->capsules.push_back(c);
            }

            b.firstShape = static_cast<uint32_t>(d->shapes.size());
            b.shapeCount = 1;
            d->shapes.push_back(s);
            byId[r.id] = static_cast<uint32_t>(d->bodies.size());

            if (b.type != M2Physics::BodyDynamic && !followingOnBone.count(r.bone)) {
                followingOnBone[r.bone] = static_cast<uint32_t>(d->bodies.size());
            }

            d->bodies.push_back(b);
        }

        if (d->bodies.empty()) {
            return nullptr;
        }

        // An implicit body following `bone` (no shape: it only anchors), shared by every joint that names that bone.
        const auto following = [&](uint32_t bone) {
            const auto found = followingOnBone.find(bone);

            if (found != followingOnBone.end()) {
                return found->second;
            }

            M2Physics::Body b;
            b.type = M2Physics::BodyAnimated;
            b.bone = static_cast<uint16_t>(bone);
            Put(b.position, PivotOf(m, bone));
            b.attachment = 0x8000;
            const uint32_t index = static_cast<uint32_t>(d->bodies.size());
            d->bodies.push_back(b);
            followingOnBone[bone] = index;
            return index;
        };

        for (const JointRow& r : rows.joints) {
            const auto b = byId.find(r.bodyB);

            if (b == byId.end()) {
                notes += "joint " + std::to_string(r.id) + ": no body B; ";
                continue;
            }

            uint32_t a;

            if (r.bodyA == 0) {
                const uint32_t bone = d->bodies[b->second].bone;
                uint32_t parent = r.hangBone > 0 && r.hangBone - 1 < boneCount ? r.hangBone - 1 : m->m_bones[bone].m_parentIndex;

                if (r.hangNew) {
                    parent = SXC::ModelBones::BoneOf(shared, r.hangNew);

                    if (parent == SXC::ModelBones::kNone) {
                        notes += "joint " + std::to_string(r.id) + ": its new bone #" + std::to_string(r.hangNew) + " isn't in the model (yet); ";
                        continue;
                    }
                }

                if (parent >= boneCount) {
                    parent = bone == 0 ? 0xFFFFFFFFu : 0;   // a root bone hangs off bone 0, bone 0 off nothing
                }

                if (parent == 0xFFFFFFFFu) {
                    notes += "joint " + std::to_string(r.id) + ": body B's bone has no parent to hang off; ";
                    continue;
                }

                a = following(parent);
            } else {
                const auto found = byId.find(r.bodyA);

                if (found == byId.end()) {
                    notes += "joint " + std::to_string(r.id) + ": no body A; ";
                    continue;
                }

                a = found->second;
            }

            if (a == b->second) {
                continue;
            }

            // Frames from each body's position (its bone's pivot), along the model's axes.
            const Vec pivotA = Of(d->bodies[a].position), pivotB = Of(d->bodies[b->second].position);
            const Vec anchor = Of(r.anchor);
            const Vec fromA = Sub(Add(pivotB, anchor), pivotA);
            M2Physics::Frame fa, fb;
            Axes(fa, Of(r.axis));
            Axes(fb, Of(r.axis));
            Put(fa.origin, fromA);
            Put(fb.origin, anchor);
            M2Physics::Joint j;
            j.bodyA = a;
            j.bodyB = b->second;
            const bool motor = r.motor[2] > 0.0f && r.motor[0] > 0.0f;

            switch (r.type) {
                case JointHinge: {
                    M2Physics::Revolute v;
                    v.a = fa;
                    v.b = fb;
                    v.lower = r.limits[0];
                    v.upper = r.limits[1];
                    v.motorMode = motor ? 1 : 0;
                    v.motorHz = r.motor[0];
                    v.motorDamping = r.motor[1];
                    v.motorTorque = r.motor[2];
                    v.motorSpring = true;
                    v.sxcAnimationTarget = r.target == TargetAnimation;
                    j.type = M2Physics::JointRevolute;
                    j.index = static_cast<uint16_t>(d->revolutes.size());
                    d->revolutes.push_back(v);
                    break;
                }
                case JointWeld: {
                    M2Physics::Weld v;
                    v.a = fa;
                    v.b = fb;
                    v.angularHz = r.spring[0];
                    v.angularDamping = r.spring[1];
                    v.linearHz = r.spring[2];
                    v.linearDamping = r.spring[3];
                    j.type = M2Physics::JointWeld;
                    j.index = static_cast<uint16_t>(d->welds.size());
                    d->welds.push_back(v);
                    break;
                }
                case JointBall: {
                    M2Physics::Spherical v;
                    Put(v.anchorA, fromA);
                    Put(v.anchorB, anchor);
                    j.type = M2Physics::JointSpherical;
                    j.index = static_cast<uint16_t>(d->sphericals.size());
                    d->sphericals.push_back(v);
                    break;
                }
                default: {
                    M2Physics::Shoulder v;
                    v.a = fa;
                    v.b = fb;
                    v.lowerTwist = r.limits[0];
                    v.upperTwist = r.limits[1];
                    v.cone = r.cone;
                    v.motorMode = motor ? 1 : 0;
                    v.motorHz = r.motor[0];
                    v.motorDamping = r.motor[1];
                    v.motorTorque = r.motor[2];
                    v.motorSpring = true;
                    v.sxcAnimationTarget = r.target == TargetAnimation;
                    j.type = M2Physics::JointShoulder;
                    j.index = static_cast<uint16_t>(d->shoulders.size());
                    d->shoulders.push_back(v);
                    break;
                }
            }

            d->joints.push_back(j);
        }

        // Who each simulated body hangs off (retail's attachment): up its joints to the first following body - the chain's
        // anchor, which carries it when the model moves. Without one it's simulated but never written back.
        for (uint32_t i = 0; i < d->bodies.size(); i++) {
            if (d->bodies[i].type != M2Physics::BodyDynamic) {
                continue;
            }

            uint32_t at = i;

            for (size_t step = 0; step <= d->bodies.size(); step++) {
                const auto up = std::find_if(d->joints.begin(), d->joints.end(), [at](const M2Physics::Joint& j) { return j.bodyB == at; });

                if (up == d->joints.end()) {
                    notes += "body on bone " + std::to_string(d->bodies[i].bone) + " hangs off nothing; ";
                    break;
                }

                at = up->bodyA;

                if (d->bodies[at].type != M2Physics::BodyDynamic) {
                    d->bodies[i].attachment = static_cast<uint16_t>(at & 0x3FFF);
                    break;
                }
            }
        }

        d->chunks = "editor";
        d->sxcEditor = true;
        return d;
    }

    // Main thread: the model's physics from the current rows (the file's kept), or none any more.
    void Apply(CM2Shared* shared, void*) {
        if (!shared || !shared->m_data || !shared->m_fileName || !shared->m_data->m_bones.m_count) {
            return;
        }

        const bool ours = IsOurs(shared);

        if (shared->m_sxcPhysics && !ours) {
            return;   // the file's own
        }

        const std::string key = ModelKey(shared->m_fileName);
        std::shared_ptr<M2Physics::Data> data;
        std::string notes;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            const auto found = s_rows.find(key);

            if (found != s_rows.end()) {
                data = Build(shared, found->second, notes);
            }
        }

        if (!data && !ours) {
            return;
        }

        if (data) {
            SXC::Log("physics: %s (the physics editor): %s%s%s", shared->m_fileName, M2Physics::Summary(*data).c_str(),
                     notes.empty() ? "" : "; ", notes.c_str());
        } else {
            SXC::Log("physics: %s: the physics editor's rows are gone", shared->m_fileName);
        }

        {
            std::lock_guard<std::mutex> lock(s_mutex);
            s_ours[shared] = data.get();
        }

        shared->m_sxcPhysics = std::move(data);
    }

    // The vertices weighted mostly to `bone` (model space).
    void VerticesOf(const M2Data* m, uint32_t bone, std::vector<Vec>& out) {
        out.clear();

        for (uint32_t i = 0; i < m->m_vertices.m_count; i++) {
            const M2Vertex& v = m->m_vertices[i];
            uint32_t best = 0;

            for (uint32_t k = 1; k < 4; k++) {
                if (v.m_weights.b[k] > v.m_weights.b[best]) {
                    best = k;
                }
            }

            if (v.m_weights.b[best] && v.m_indices.b[best] == bone) {
                out.push_back(Vec{ v.m_position.x, v.m_position.y, v.m_position.z });
            }
        }
    }

    // A capsule along the vertices' main axis (from the bone's pivot): the axis by power iteration on their covariance, the
    // ends at the extremes less the radius, the radius 1.25 x their mean distance from the axis. Few vertices: a short one
    // hanging below the pivot.
    // `top`: the highest of those vertices (model space) - where a hanging part is held; the pivot when there are none.
    void Fit(const M2Data* m, uint32_t bone, float a[3], float b[3], float& radius, Vec& hang, Vec& top) {
        const Vec pivot = PivotOf(m, bone);
        std::vector<Vec> points;
        VerticesOf(m, bone, points);
        top = pivot;

        for (size_t i = 0; i < points.size(); i++) {
            if (i == 0 || points[i].z > top.z) {
                top = points[i];
            }
        }

        if (points.size() < 3) {
            Put(a, Vec{ 0.0f, 0.0f, -0.05f });
            Put(b, Vec{ 0.0f, 0.0f, -0.25f });
            radius = 0.05f;
            hang = Vec{ 0.0f, 0.0f, -1.0f };
            top = pivot;
            return;
        }

        Vec mean;

        for (const Vec& p : points) {
            mean = Add(mean, p);
        }

        mean = Mul(mean, 1.0f / static_cast<float>(points.size()));
        float c[3][3] = {};

        for (const Vec& p : points) {
            const Vec q = Sub(p, mean);
            const float v[3] = { q.x, q.y, q.z };

            for (int i = 0; i < 3; i++) {
                for (int k = 0; k < 3; k++) {
                    c[i][k] += v[i] * v[k];
                }
            }
        }

        Vec axis{ 0.3f, 0.2f, 1.0f };

        for (int iteration = 0; iteration < 24; iteration++) {
            const Vec next{ c[0][0] * axis.x + c[0][1] * axis.y + c[0][2] * axis.z, c[1][0] * axis.x + c[1][1] * axis.y + c[1][2] * axis.z,
                            c[2][0] * axis.x + c[2][1] * axis.y + c[2][2] * axis.z };
            axis = Normal(next, Vec{ 0.0f, 0.0f, 1.0f });
        }

        float lo = 1e9f, hi = -1e9f, spread = 0.0f;

        for (const Vec& p : points) {
            const Vec q = Sub(p, mean);
            const float t = Dot(q, axis);
            lo = std::min(lo, t);
            hi = std::max(hi, t);
            spread += Length(Sub(q, Mul(axis, t)));
        }

        radius = std::max(0.01f, 1.25f * spread / static_cast<float>(points.size()));
        const float half = std::max(0.0f, (hi - lo) * 0.5f - radius);
        const float middle = (hi + lo) * 0.5f;
        const Vec centre = Add(mean, Mul(axis, middle));
        // A the upper end, B the lower (the fit's axis has no sign of its own): a hanging part is held at A.
        Vec upper = Sub(centre, Mul(axis, half)), lower = Add(centre, Mul(axis, half));

        if (upper.z < lower.z) {
            std::swap(upper, lower);
        }

        Put(a, Sub(upper, pivot));
        Put(b, Sub(lower, pivot));
        hang = Normal(Sub(centre, top), Vec{ 0.0f, 0.0f, -1.0f });
    }

    // The closest distance from point p to segment a-b.
    float SegmentDistance(Vec p, Vec a, Vec b) {
        const Vec ab = Sub(b, a);
        const float l = Dot(ab, ab);
        const float t = l > 1e-9f ? std::min(1.0f, std::max(0.0f, Dot(Sub(p, a), ab) / l)) : 0.0f;
        return Length(Sub(p, Add(a, Mul(ab, t))));
    }

    int Column(SXC::Data::Table* t, const char* name) {
        return t->GetSchema().IndexOf(name);
    }
}

namespace SXC::PhysicsEdits {
    void Register() {
        if (s_bodies) {
            return;
        }

        s_bodies = Data::Register(BodySchema());
        s_joints = Data::Register(JointSchema());
    }

    Data::Table* Bodies() { return s_bodies; }
    Data::Table* Joints() { return s_joints; }

    std::string ModelKey(const char* fileName) {
        std::string key = fileName ? fileName : "";

        for (char& c : key) {
            c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        if (key.size() > 4 && key.compare(key.size() - 4, 4, ".mdx") == 0) {
            key.replace(key.size() - 4, 4, ".m2");
        }

        return key;
    }

    bool IsOurs(const CM2Shared* shared) {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto found = s_ours.find(shared);
        return found != s_ours.end() && found->second && found->second == shared->m_sxcPhysics.get();
    }

    bool HasRows(const std::string& key) {
        std::lock_guard<std::mutex> lock(s_mutex);
        const auto found = s_rows.find(key);
        return found != s_rows.end() && !found->second.bodies.empty();
    }

    void Invalidate() {
        s_generation = ~0u;
    }

    void Tick() {
        if (!s_bodies || !s_joints) {
            return;
        }

        const uint32_t generation = s_bodies->Generation() * 31u + s_joints->Generation();

        if (generation == s_generation) {
            return;
        }

        s_generation = generation;
        Snapshot();
        M2ForEachShared(Apply, nullptr);
    }

    void OnLoaded(CM2Shared* shared) {
        if (!shared || shared->m_sxcPhysics || !shared->m_fileName) {
            return;
        }

        const std::string key = ModelKey(shared->m_fileName);
        std::shared_ptr<M2Physics::Data> data;
        std::string notes;
        {
            std::lock_guard<std::mutex> lock(s_mutex);
            const auto found = s_rows.find(key);

            if (found == s_rows.end()) {
                return;
            }

            data = Build(shared, found->second, notes);

            if (data) {
                s_ours[shared] = data.get();
            }
        }

        if (data) {
            SXC::Log("physics: %s (the physics editor): %s%s%s", shared->m_fileName, M2Physics::Summary(*data).c_str(),
                     notes.empty() ? "" : "; ", notes.c_str());
            shared->m_sxcPhysics = std::move(data);
        }
    }

    bool Animated(const CM2Shared* shared, uint32_t bone) {
        return shared && shared->m_data && bone < shared->m_data->m_bones.m_count && (shared->m_data->m_bones[bone].m_flags & 0x280);
    }

    uint32_t VerticesOn(const CM2Shared* shared, uint32_t bone) {
        if (!shared || !shared->m_data) {
            return 0;
        }

        std::vector<Vec> points;
        VerticesOf(shared->m_data, bone, points);
        return static_cast<uint32_t>(points.size());
    }

    uint32_t AddBody(const CM2Model* model, uint32_t bone, std::string& error) {
        if (!s_bodies || !s_joints) {
            error = "the tables aren't registered";
            return 0;
        }

        const CM2Shared* shared = model ? model->m_shared : nullptr;

        if (!shared || !shared->m_data || bone >= shared->m_data->m_bones.m_count) {
            error = "no such bone";
            return 0;
        }

        if (shared->m_sxcPhysics && !IsOurs(shared)) {
            error = "this model has physics of its own (a retail file); overriding it comes later";
            return 0;
        }

        const std::string key = ModelKey(shared->m_fileName);
        const M2Data* m = shared->m_data;

        float a[3], b[3], radius;
        Vec hang, top;
        Fit(m, bone, a, b, radius, hang, top);

        // What it hangs from, by position rather than by the bone tree (a lamp's bones can run the other way round): the
        // model's simulated body whose shape holds the hinge point (the top of this one's vertices) - a chain; else a bone that
        // only follows its animation, the nearest above this one with no simulated body on it (the post).
        uint32_t parentBody = 0;
        float nearest = 1e9f;
        std::vector<uint32_t> simulatedBones;

        for (uint32_t i = 0; i < s_bodies->RowCount(); i++) {
            const Data::Row r = s_bodies->At(i);

            if (ModelKey(r.String("Model").c_str()) != key) {
                continue;
            }

            const uint32_t on = r.Uint("ModelBone") ? SXC::ModelBones::BoneOf(shared, r.Uint("ModelBone")) : r.Uint("Bone");

            if (on == bone) {
                error = "the bone has a body already (#" + std::to_string(r.Id()) + ")";
                return 0;
            }

            if (r.Uint("Type") != BodySimulated || on >= m->m_bones.m_count) {
                continue;
            }

            simulatedBones.push_back(on);
            const Vec pivot = PivotOf(m, on);
            const Vec ra = Add(pivot, Vec{ r.Float("A", 0), r.Float("A", 1), r.Float("A", 2) });
            const Vec rb = Add(pivot, Vec{ r.Float("B", 0), r.Float("B", 1), r.Float("B", 2) });
            const float reach = r.Uint("Shape") == ShapeCapsule ? r.Float("Radius") * 1.5f + 0.05f : 0.1f;
            const float distance = SegmentDistance(top, ra, r.Uint("Shape") == ShapeCapsule ? rb : ra);

            if (distance <= reach && distance < nearest) {
                nearest = distance;
                parentBody = r.Id();
            }
        }

        uint32_t hangBone = 0;

        if (!parentBody) {
            uint32_t up = m->m_bones[bone].m_parentIndex;

            for (uint32_t step = 0; up < m->m_bones.m_count && step < m->m_bones.m_count; step++) {
                if (std::find(simulatedBones.begin(), simulatedBones.end(), up) == simulatedBones.end()) {
                    break;
                }

                up = m->m_bones[up].m_parentIndex;
            }

            hangBone = up < m->m_bones.m_count ? up + 1 : 0;
        }

        Data::Row body = s_bodies->Add();
        body.SetString(Column(s_bodies, "Name"), 0, ("bone " + std::to_string(bone)).c_str());
        body.SetString(Column(s_bodies, "Model"), 0, shared->m_fileName);
        body.SetUint(Column(s_bodies, "Bone"), 0, bone);
        body.SetUint(Column(s_bodies, "Type"), 0, BodySimulated);
        body.SetUint(Column(s_bodies, "Shape"), 0, ShapeCapsule);

        for (uint32_t k = 0; k < 3; k++) {
            body.SetFloat(Column(s_bodies, "A"), k, a[k]);
            body.SetFloat(Column(s_bodies, "B"), k, b[k]);
        }

        body.SetFloat(Column(s_bodies, "Radius"), 0, radius);
        body.SetFloat(Column(s_bodies, "Density"), 0, 1000.0f);
        body.SetFloat(Column(s_bodies, "Friction"), 0, 0.7f);
        body.SetFloat(Column(s_bodies, "Restitution"), 0, 0.1f);
        body.SetFloat(Column(s_bodies, "GravityScale"), 0, 1.0f);
        body.SetFloat(Column(s_bodies, "LinearDamping"), 0, 0.5f);
        body.SetFloat(Column(s_bodies, "AngularDamping"), 0, 0.5f);
        body.SetFloat(Column(s_bodies, "FollowFactor"), 0, 0.9f);

        // A bone added to the model: the body follows its row, not its index.
        if (const uint32_t row = SXC::ModelBones::RowOf(shared, bone)) {
            body.SetUint(Column(s_bodies, "ModelBone"), 0, row);
            body.SetString(Column(s_bodies, "Name"), 0, ("new bone " + std::to_string(row)).c_str());
        }

        const uint32_t id = body.Id();

        // The joint: a shoulder hinged at the top of the part, its axis from there down through the part; it swings freely
        // (gravity brings it back), except on a bone with its own animation, which a soft motor pulls it back to.
        Data::Row joint = s_joints->Add();
        joint.SetString(Column(s_joints, "Model"), 0, shared->m_fileName);
        joint.SetUint(Column(s_joints, "BodyA"), 0, parentBody);
        joint.SetUint(Column(s_joints, "BodyB"), 0, id);
        // Hanging from an added bone: by its row (its number changes between loads).
        if (const uint32_t row = hangBone ? SXC::ModelBones::RowOf(shared, hangBone - 1) : 0) {
            joint.SetUint(Column(s_joints, "HangNew"), 0, row);
        } else {
            joint.SetUint(Column(s_joints, "HangBone"), 0, hangBone);
        }
        joint.SetUint(Column(s_joints, "Type"), 0, JointShoulder);
        const Vec anchor = Sub(top, PivotOf(m, bone));
        const float anchors[3] = { anchor.x, anchor.y, anchor.z };
        const float axis[3] = { hang.x, hang.y, hang.z };

        for (uint32_t k = 0; k < 3; k++) {
            joint.SetFloat(Column(s_joints, "Anchor"), k, anchors[k]);
            joint.SetFloat(Column(s_joints, "Axis"), k, axis[k]);
        }

        const bool animated = Animated(shared, bone);
        joint.SetFloat(Column(s_joints, "Limits"), 0, -15.0f);
        joint.SetFloat(Column(s_joints, "Limits"), 1, 15.0f);
        joint.SetFloat(Column(s_joints, "Cone"), 0, 30.0f);
        joint.SetFloat(Column(s_joints, "Motor"), 0, 0.5f);
        joint.SetFloat(Column(s_joints, "Motor"), 1, 0.5f);
        joint.SetFloat(Column(s_joints, "Motor"), 2, animated ? 1000.0f : 0.0f);
        joint.SetUint(Column(s_joints, "Target"), 0, animated ? TargetAnimation : TargetRest);
        return id;
    }

    bool Refit(const CM2Model* model, uint32_t bodyId, std::string& error) {
        const CM2Shared* shared = model ? model->m_shared : nullptr;
        Data::Row body = s_bodies ? s_bodies->Find(bodyId) : Data::Row();

        if (!shared || !shared->m_data || !body) {
            error = "no such body";
            return false;
        }

        const uint32_t bone = body.Uint("Bone");

        if (bone >= shared->m_data->m_bones.m_count) {
            error = "the body's bone isn't in this model";
            return false;
        }

        float a[3], b[3], radius;
        Vec hang, top;
        Fit(shared->m_data, bone, a, b, radius, hang, top);
        body.SetUint(Column(s_bodies, "Shape"), 0, ShapeCapsule);

        for (uint32_t k = 0; k < 3; k++) {
            body.SetFloat(Column(s_bodies, "A"), k, a[k]);
            body.SetFloat(Column(s_bodies, "B"), k, b[k]);
        }

        body.SetFloat(Column(s_bodies, "Radius"), 0, radius);
        return true;
    }
}
