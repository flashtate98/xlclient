#include "Engine/Source/Model2/M2PhysicsSim.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "SXC/Grass/Grass.h"  // our wind (the grass's wind grid)

// Not in the original: SXC (kb: item-physics). XPBD after Mueller et al., "Detailed Rigid Body Simulation with Extended
// Position Based Dynamics" (2020): small substeps, one pass over the constraints each, velocities from the positions.
// Inertia is taken as a sphere's about the centre of mass (parallel-axis from each shape): enough for swinging parts.

namespace {
using namespace M2Physics;

constexpr float kPi = 3.14159265f;
constexpr float kDegrees = kPi / 180.0f;
constexpr float kGravity = 10.0f;           // retail's (wowdev: (0, 0, -10)), in yd/s^2
constexpr float kRetailStep = 1.0f / 30.0f; // retail's longest step: below 30 fps its physics slows down
constexpr float kMaxGap = 0.5f;             // s: a longer gap (out of view, a hitch) starts again from the pose
constexpr float kTeleport = 5.0f;           // yd an anchor may move in one frame before the simulation starts again
constexpr uint32_t kMaxSubsteps = 8;

struct V {
    float x = 0, y = 0, z = 0;
    V() = default;
    V(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}
};
V operator+(V a, V b) { return V(a.x + b.x, a.y + b.y, a.z + b.z); }
V operator-(V a, V b) { return V(a.x - b.x, a.y - b.y, a.z - b.z); }
V operator*(V a, float s) { return V(a.x * s, a.y * s, a.z * s); }
float Dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V Cross(V a, V b) { return V(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x); }
float Length(V a) { return std::sqrt(Dot(a, a)); }
V Normal(V a) { const float l = Length(a); return l > 1e-12f ? a * (1.0f / l) : V(0, 0, 0); }
V Of(const float* f) { return V(f[0], f[1], f[2]); }

struct Q {
    float x = 0, y = 0, z = 0, w = 1;
    Q() = default;
    Q(float x_, float y_, float z_, float w_) : x(x_), y(y_), z(z_), w(w_) {}
};
Q operator*(Q a, Q b) {
    return Q(a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}
Q Conj(Q q) { return Q(-q.x, -q.y, -q.z, q.w); }
Q Norm(Q q) {
    const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    return l > 1e-12f ? Q(q.x / l, q.y / l, q.z / l, q.w / l) : Q();
}
V Rotate(Q q, V v) {
    const V u(q.x, q.y, q.z);
    const V t = Cross(u, v) * 2.0f;
    return v + t * q.w + Cross(u, t);
}
// Turned by the world-space rotation vector `phi` (small): q + 1/2 [phi, 0] q.
Q Turn(Q q, V phi) {
    const Q d = Q(phi.x, phi.y, phi.z, 0.0f) * q;
    return Norm(Q(q.x + 0.5f * d.x, q.y + 0.5f * d.y, q.z + 0.5f * d.z, q.w + 0.5f * d.w));
}
// The rotation vector (axis x angle) of q.
V AxisAngle(Q q) {
    if (q.w < 0.0f) q = Q(-q.x, -q.y, -q.z, -q.w);
    const V u(q.x, q.y, q.z);
    const float s = Length(u);
    if (s < 1e-7f) return u * 2.0f;
    return u * (2.0f * std::atan2(s, q.w) / s);
}
// The rotation whose rows (row-vector convention: world = local * R) are r0, r1, r2: the images of x, y and z.
Q FromRows(V r0, V r1, V r2) {
    // As a column matrix M = R transposed: M[i][j] = row j, component i.
    const float m00 = r0.x, m01 = r1.x, m02 = r2.x;
    const float m10 = r0.y, m11 = r1.y, m12 = r2.y;
    const float m20 = r0.z, m21 = r1.z, m22 = r2.z;
    const float trace = m00 + m11 + m22;
    Q q;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = Q((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s);
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = Q(0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = Q((m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s);
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = Q((m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s);
    }
    return Norm(q);
}
Q Nlerp(Q a, Q b, float t) {
    if (a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.0f) b = Q(-b.x, -b.y, -b.z, -b.w);
    return Norm(Q(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t));
}

// A joint frame: its orientation in the body (from the file's axes) and its origin from the body's centre of mass.
struct LocalFrame {
    Q rotation;
    V axisX, axisZ;     // unit, body-local (model axes)
    V origin;           // body-local, world units (x the model's scale), from the centre of mass
};

struct SimBody {
    bool dynamic = false;
    uint16_t bone = 0;
    V restPosition;     // the body's position (model space)
    V centre;           // its centre of mass from restPosition (model units)
    float scale = 1.0f;
    float invMass = 0.0f, invInertia = 0.0f;
    float gravityScale = 1.0f, linearDamping = 0.0f, angularDamping = 0.0f;
    V x, xPrev, v, w;
    Q q, qPrev;
    V fromX, toX;       // an anchor's pose last frame and now, followed across the substeps
    Q fromQ, toQ;
    float followFactor = 1.0f;  // the file's: the share of an anchor's way it jumps at once
    float follow = 1.0f;        // this frame's (fast motion jumps it all)
    // Attachment (wowdev): a parent's dynamic bodies are carried with it; only a body a parent names is written back.
    std::vector<uint32_t> children;
    bool written = false;
    // Its shapes for collisions, as capsules from the centre of mass (body-local, world units): a hull or box fitted
    // along its longest side, a sphere as a capsule of no length. `reach`: how far they reach from the centre.
    struct Capsule { V a, b; float radius; float friction; };
    std::vector<Capsule> shapes;
    float reach = 0.0f;
    V contactPush;      // how far contacts (the floor, the model's other bodies) moved it this substep
    V contactTurn;      // and turned it (rotation vector)
    V unitPush, unitTurn;   // the same from units' capsules, capped apart: they may give the unit's own speed
    float unitSpeed = 0.0f; // the fastest unit that touched it this substep
    // The world's triangles near it this frame (indices into the model's), and the contacts it had at rest: how deep into
    // which triangle it may stay (a handle placed into a wall stays there; it may not go deeper).
    std::vector<uint32_t> near;
    struct Allowed { uint32_t triangle; float depth; };
    std::vector<Allowed> allowed;
    V stillFrom;        // where it was when the model's still frames began
};

struct SimJoint {
    uint32_t a = 0, b = 0;
    JointType type = JointWeld;
    uint16_t index = 0;
    LocalFrame fa, fb;
    bool supported = true;
    // The physics editor's "spring to the animation": b's frame relative to a's in this frame's animated pose (identity: the
    // rest pose), the position motor's target. Set each frame in Simulate.
    bool animTarget = false;
    Q anim;
};

}

struct M2PhysicsModel {
    std::shared_ptr<const M2Physics::Data> data;
    std::vector<SimBody> bodies;
    std::vector<SimJoint> joints;
    std::vector<C44Matrix> old;
    std::vector<uint8_t> changed;
    bool started = false;
    uint32_t lastTime = 0;
    uint32_t kickSeen = 0;
    uint32_t stepSeen = 0;
    M2Physics::Stats stats;
    // Pairs of bodies that collide (one of them dynamic, not joined); `touching` the ones already touching at rest, left out.
    struct Pair { uint32_t a, b; bool touching; };
    std::vector<Pair> pairs;
    SimBody world;      // the world's side of a contact: immovable
    // The world's triangles around the model (asked through `query`, gathered on the main thread), in the simulation's
    // space with their bounds; `lo`..`hi` the box they cover. `checkRest`: the next frame with triangles notes the contacts
    // already there at rest (each body's `allowed` depths).
    M2Physics::WorldQuery query;
    struct Triangle { V a, b, c, n; float d; V lo, hi; };
    std::vector<Triangle> triangles;
    V lo, hi;
    bool haveTriangles = false;
    bool checkRest = false;
    bool worldPushed = false;   // a world contact pushed a body this frame
    // Sleeping (Controls::sleeping): frames the dynamic bodies stayed near stillFrom; asleep, the wind and controls then.
    uint32_t still = 0;
    bool asleep = false;
    V sleepWind;
    float sleepControls = 0.0f;
    // The simulation's space: the world's axes, its origin moved to `origin` (the model's root where the simulation last
    // started). Far from the map's origin (13,000 yd in Kul Tiras) a float resolves only ~1 mm; the bones taken through the
    // view and back (bone x viewInv, both holding such numbers) came out with a millimetre of noise that changed with the
    // camera, shaking the bodies. toSim takes a bone matrix (view space) here through the root's own matrices, all small.
    V origin;
    C44Matrix toSim, fromSim;
    // The units near the bodies this frame (simulation space): their feet at the frame's start and end, swept across the
    // substeps (`unitT`: the substep's end, 0..1).
    struct NearUnit { V from, to; float radius, height, speed; };
    std::vector<NearUnit> units;
    float unitT = 1.0f;
    float unitStepT = 1.0f; // one substep's share of the frame
    // A vegetation phantom (PHYT 2): each bone's push from its pose (simulation space), and its lean along a unit's move.
    std::vector<V> pushPos, pushVel;
    // The ragdoll's root (a following body flagged 0x4000) whose motion carries every carried body; none: past the bodies.
    uint32_t root = 0xFFFFFFFFu;
};

namespace {

// The model this one hangs off at the end (itself when it hangs off none): its world transform is exact.
const CM2Model* RootOf(const CM2Model* model) {
    while (model->m_attachParent) model = model->m_attachParent;
    return model;
}

// The view space -> simulation space frame for this frame: inverse(root's matrixF4) gives the root's model space (no large
// numbers: matrixF4 = worldTransform x view, the model near the camera), the root's world transform less the origin the rest.
void UpdateFrame(M2PhysicsModel& s, const CM2Model* model) {
    const CM2Model* root = RootOf(model);
    C44Matrix relative = root->m_worldTransform;
    relative.d0 -= s.origin.x;
    relative.d1 -= s.origin.y;
    relative.d2 -= s.origin.z;
    const C44Matrix& f4 = root->m_matrixF4;
    s.toSim = f4.Inverse(f4.Determinant()) * relative;
    s.fromSim = s.toSim.Inverse(s.toSim.Determinant());
}

// The origin at the root's position now.
void ResetOrigin(M2PhysicsModel& s, const CM2Model* model) {
    const C44Matrix& w = RootOf(model)->m_worldTransform;
    s.origin = V(w.d0, w.d1, w.d2);
}

// A bone's matrix in the simulation's space (the bone matrices are in the scene's view space).
C44Matrix BoneSim(const C44Matrix& toSim, const CM2Model* model, uint16_t bone) {
    return model->m_boneMatrices[bone] * toSim;
}

// The pose of a body on its bone now: its centre of mass in the simulation's space, the bone's rotation and scale.
void PoseFromBone(const C44Matrix& toSim, const CM2Model* model, const SimBody& body, V& x, Q& q, float& scale) {
    // A billboarded bone's matrix faces the camera; its pose before that is its parent's (a bone without keys takes its
    // parent's matrix, then the billboard turns it) - so a body there doesn't start out turned towards the camera.
    uint16_t source = body.bone;
    const M2Data* bones = model->m_shared->m_data;
    if (source < bones->m_bones.m_count && (bones->m_bones[source].m_flags & 0x78) && bones->m_bones[source].m_parentIndex < bones->m_bones.m_count) {
        source = bones->m_bones[source].m_parentIndex;
    }
    const C44Matrix w = BoneSim(toSim, model, source);
    const V r0(w.a0, w.a1, w.a2), r1(w.b0, w.b1, w.b2), r2(w.c0, w.c1, w.c2);
    scale = Length(r0);
    const float inv = scale > 1e-9f ? 1.0f / scale : 1.0f;
    q = FromRows(r0 * inv, r1 * inv, r2 * inv);
    const V p = body.restPosition + body.centre;
    x = V(p.x * w.a0 + p.y * w.b0 + p.z * w.c0 + w.d0, p.x * w.a1 + p.y * w.b1 + p.z * w.c1 + w.d1,
          p.x * w.a2 + p.y * w.b2 + p.z * w.c2 + w.d2);
}

// Mass, centre of mass and inertia from the body's shapes (density x volume; a sphere's inertia per shape, moved to the
// centre of mass). Model units; the inertia is scaled once the model's scale is known.
void MassOf(const Data& d, const Body& body, float& mass, V& centre, float& inertiaUnits) {
    struct Part { float mass; V centre; float radius; };
    std::vector<Part> parts;
    for (uint32_t k = 0; k < body.shapeCount; ++k) {
        const Shape& s = d.shapes[body.firstShape + k];
        Part part{ 0.0f, V(), 0.0f };
        float volume = 0.0f;
        if (s.type == ShapeCapsule) {
            const Capsule& c = d.capsules[s.index];
            const float length = Length(Of(c.b) - Of(c.a));
            volume = kPi * c.radius * c.radius * length + 4.0f / 3.0f * kPi * c.radius * c.radius * c.radius;
            part.centre = (Of(c.a) + Of(c.b)) * 0.5f;
            part.radius = length * 0.5f + c.radius;
        } else if (s.type == ShapeSphere) {
            const Sphere& sp = d.spheres[s.index];
            volume = 4.0f / 3.0f * kPi * sp.radius * sp.radius * sp.radius;
            part.centre = Of(sp.center);
            part.radius = sp.radius;
        } else if (s.type == ShapeBox) {
            const Box& b = d.boxes[s.index];
            volume = 8.0f * b.halfExtents[0] * b.halfExtents[1] * b.halfExtents[2];
            part.centre = Of(b.frame.origin);
            part.radius = Length(Of(b.halfExtents));
        } else if (s.type == ShapeHull) {
            const Hull& h = d.hulls[s.index];
            V lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            for (size_t i = 0; i + 2 < h.vertices.size(); i += 3) {
                lo = V(std::min(lo.x, h.vertices[i]), std::min(lo.y, h.vertices[i + 1]), std::min(lo.z, h.vertices[i + 2]));
                hi = V(std::max(hi.x, h.vertices[i]), std::max(hi.y, h.vertices[i + 1]), std::max(hi.z, h.vertices[i + 2]));
            }
            if (h.vertices.empty()) continue;
            const V size = hi - lo;
            volume = 0.6f * size.x * size.y * size.z;
            part.centre = (lo + hi) * 0.5f;
            part.radius = Length(size) * 0.5f;
        }
        part.mass = std::max(0.0f, s.density) * volume;
        if (part.mass > 0.0f) parts.push_back(part);
    }
    mass = 0.0f;
    centre = V();
    for (const Part& p : parts) { mass += p.mass; centre = centre + p.centre * p.mass; }
    if (mass <= 0.0f) {
        mass = 1.0f;
        centre = V();
        inertiaUnits = 0.4f * 0.05f * 0.05f;
        return;
    }
    centre = centre * (1.0f / mass);
    inertiaUnits = 0.0f;
    for (const Part& p : parts) {
        const V offset = p.centre - centre;
        inertiaUnits += p.mass * (0.4f * p.radius * p.radius + Dot(offset, offset));
    }
    inertiaUnits = std::max(inertiaUnits / mass, 1e-6f);   // per unit mass
}

LocalFrame MakeFrame(const Frame& f, const SimBody& body) {
    LocalFrame out;
    const V x = Normal(Of(f.axes)), y = Normal(Of(f.axes + 3)), z = Normal(Of(f.axes + 6));
    out.rotation = FromRows(x, y, z);
    out.axisX = x;
    out.axisZ = z;
    out.origin = (Of(f.origin) - body.centre) * body.scale;
    return out;
}

// A body's shapes as capsules from its centre of mass (body-local, world units).
void CollisionShapes(const Data& d, const Body& src, SimBody& b) {
    b.shapes.clear();
    b.reach = 0.0f;
    auto add = [&](V a, V c, float radius, float friction) {
        SimBody::Capsule k{ (a - b.restPosition - b.centre) * b.scale, (c - b.restPosition - b.centre) * b.scale, radius * b.scale, friction };
        b.shapes.push_back(k);
        b.reach = std::max(b.reach, std::max(Length(k.a), Length(k.b)) + k.radius);
    };
    // Shapes are given from the body's position (confirmed: the joints' two ends meet at rest), hence + restPosition.
    for (uint32_t k = 0; k < src.shapeCount; ++k) {
        const Shape& s = d.shapes[src.firstShape + k];
        const V p = b.restPosition;
        if (s.type == ShapeCapsule) {
            const Capsule& c = d.capsules[s.index];
            add(p + Of(c.a), p + Of(c.b), c.radius, s.friction);
        } else if (s.type == ShapeSphere) {
            const Sphere& sp = d.spheres[s.index];
            add(p + Of(sp.center), p + Of(sp.center), sp.radius, s.friction);
        } else if (s.type == ShapeHull || s.type == ShapeBox) {
            // Fitted along the longest side of its box: radius the mean of the other two half sides.
            V lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
            if (s.type == ShapeHull) {
                const Hull& h = d.hulls[s.index];
                for (size_t i = 0; i + 2 < h.vertices.size(); i += 3) {
                    lo = V(std::min(lo.x, h.vertices[i]), std::min(lo.y, h.vertices[i + 1]), std::min(lo.z, h.vertices[i + 2]));
                    hi = V(std::max(hi.x, h.vertices[i]), std::max(hi.y, h.vertices[i + 1]), std::max(hi.z, h.vertices[i + 2]));
                }
                if (h.vertices.empty()) continue;
            } else {
                const Box& box = d.boxes[s.index];
                const V o = Of(box.frame.origin), e = Of(box.halfExtents);
                lo = o - e; hi = o + e;   // the box's own rotation left out: no shipped file has one
            }
            const V half = (hi - lo) * 0.5f, mid = (hi + lo) * 0.5f;
            int axis = half.x >= half.y && half.x >= half.z ? 0 : half.y >= half.z ? 1 : 2;
            const float longest = axis == 0 ? half.x : axis == 1 ? half.y : half.z;
            const float radius = axis == 0 ? (half.y + half.z) * 0.5f : axis == 1 ? (half.x + half.z) * 0.5f : (half.x + half.y) * 0.5f;
            const float along = std::max(0.0f, longest - radius);
            const V dir = axis == 0 ? V(1, 0, 0) : axis == 1 ? V(0, 1, 0) : V(0, 0, 1);
            add(p + mid - dir * along, p + mid + dir * along, radius, s.friction);
        }
    }
}

void Build(M2PhysicsModel& s, const CM2Model* model) {
    const Data& d = *s.data;
    ResetOrigin(s, model);
    UpdateFrame(s, model);
    s.bodies.assign(d.bodies.size(), SimBody());
    for (size_t i = 0; i < d.bodies.size(); ++i) {
        const Body& src = d.bodies[i];
        SimBody& b = s.bodies[i];
        b.dynamic = src.type == BodyDynamic && src.shapeCount > 0;   // a body without shapes follows its bone (wowdev)
        b.bone = src.bone;
        b.restPosition = Of(src.position);
        float mass, inertia;
        MassOf(d, src, mass, b.centre, inertia);
        if (!b.dynamic) b.centre = V();
        V x; Q q; float scale;
        PoseFromBone(s.toSim, model, b, x, q, scale);
        b.scale = scale;
        b.invMass = b.dynamic ? 1.0f / mass : 0.0f;
        const float inertiaScale = src.inertiaScale > 0.0f ? src.inertiaScale : 1.0f;
        b.invInertia = b.dynamic ? 1.0f / (mass * inertia * scale * scale * inertiaScale) : 0.0f;
        b.gravityScale = src.gravityScale;
        b.linearDamping = src.linearDamping;
        b.angularDamping = src.angularDamping;
        b.followFactor = std::min(1.0f, std::max(0.0f, src.followFactor));
        CollisionShapes(d, src, b);
    }
    // Who hangs off whom (wowdev): attachment 0x8000 makes a body a parent; a dynamic body's bits 0..13 name the body it
    // hangs off, and only a parent's are carried and written back (on a bone flagged 0x400). A file without any parent
    // (upgraded BODY / BDY2) gets the first following body as one, every later body hanging off it. The ragdoll root flag
    // (0x4000, also 0xC000 with 0x8000): the first following body with it carries the model's carried bodies by its motion
    // [believed: wowdev doesn't say more; a dynamic body with it isn't used - it would carry the ragdoll by its own
    // simulated motion]. None of our files has it.
    const uint32_t n = static_cast<uint32_t>(d.bodies.size());
    std::vector<uint8_t> parent(n, 0);
    std::vector<uint32_t> hangsOff(n, 0xFFFFFFFFu);
    bool anyParent = false;
    s.root = 0xFFFFFFFFu;
    for (uint32_t i = 0; i < n; ++i) {
        if ((d.bodies[i].attachment & 0x4000) && !s.bodies[i].dynamic && s.root >= n) s.root = i;
        parent[i] = (d.bodies[i].attachment & 0x8000) && !s.bodies[i].dynamic;
        anyParent |= parent[i] != 0;
        hangsOff[i] = d.bodies[i].attachment & 0x3FFF;
    }
    s.stats.defaultParent = false;
    if (!anyParent) {
        for (uint32_t i = 0; i < n; ++i) {
            if (s.bodies[i].dynamic) continue;
            parent[i] = 1;
            for (uint32_t k = i + 1; k < n; ++k) hangsOff[k] = i;
            s.stats.defaultParent = true;
            break;
        }
    }
    const M2Data* bones = model->m_shared->m_data;
    s.stats.parents = s.stats.carried = s.stats.unwritten = 0;
    s.stats.root = s.root < n ? static_cast<int32_t>(s.root) : -1;
    for (uint32_t i = 0; i < n; ++i) {
        s.stats.parents += parent[i];
        SimBody& b = s.bodies[i];
        if (!b.dynamic) continue;
        const uint32_t p = hangsOff[i];
        if (p < n && p != i && parent[p]) {
            s.bodies[p].children.push_back(i);
            b.written = b.bone < bones->m_bones.m_count && ((bones->m_bones[b.bone].m_flags & 0x400) || d.bodies[i].sxcWrite);
            ++s.stats.carried;
        }
        if (!b.written) ++s.stats.unwritten;
    }
    s.joints.clear();
    s.stats.unsupportedJoints = 0;
    for (const Joint& j : d.joints) {
        SimJoint sj;
        sj.a = j.bodyA; sj.b = j.bodyB; sj.type = j.type; sj.index = j.index;
        const Frame* fa = nullptr;
        const Frame* fb = nullptr;
        Frame pointA, pointB;
        switch (j.type) {
            case JointWeld: fa = &d.welds[j.index].a; fb = &d.welds[j.index].b; break;
            case JointShoulder: fa = &d.shoulders[j.index].a; fb = &d.shoulders[j.index].b; sj.animTarget = d.shoulders[j.index].sxcAnimationTarget; break;
            case JointRevolute: fa = &d.revolutes[j.index].a; fb = &d.revolutes[j.index].b; sj.animTarget = d.revolutes[j.index].sxcAnimationTarget; break;
            case JointSpherical:
                std::copy(d.sphericals[j.index].anchorA, d.sphericals[j.index].anchorA + 3, pointA.origin);
                std::copy(d.sphericals[j.index].anchorB, d.sphericals[j.index].anchorB + 3, pointB.origin);
                fa = &pointA; fb = &pointB;
                break;
            default:
                sj.supported = false;
                ++s.stats.unsupportedJoints;
        }
        if (fa) {
            sj.fa = MakeFrame(*fa, s.bodies[j.bodyA]);
            sj.fb = MakeFrame(*fb, s.bodies[j.bodyB]);
        }
        s.joints.push_back(sj);
    }
    // Every pair with a dynamic body and shapes on both sides, except a joint's two (retail: collideConnected off).
    s.pairs.clear();
    for (uint32_t i = 0; i < s.bodies.size(); ++i) {
        for (uint32_t k = i + 1; k < s.bodies.size(); ++k) {
            if (!(s.bodies[i].dynamic || s.bodies[k].dynamic) || s.bodies[i].shapes.empty() || s.bodies[k].shapes.empty()) continue;
            bool joined = false;
            for (const Joint& j : d.joints) {
                joined |= (j.bodyA == i && j.bodyB == k) || (j.bodyA == k && j.bodyB == i);
            }
            if (!joined) s.pairs.push_back(M2PhysicsModel::Pair{ i, k, false });
        }
    }
    s.old.resize(model->m_shared->m_data->m_bones.m_count);
    s.changed.assign(model->m_shared->m_data->m_bones.m_count, 0);
}

// The closest points of segments p1-q1 and p2-q2 (Ericson, Real-Time Collision Detection 5.1.9).
void ClosestPoints(V p1, V q1, V p2, V q2, V& c1, V& c2) {
    const V d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    const float a = Dot(d1, d1), e = Dot(d2, d2), f = Dot(d2, r);
    float s = 0.0f, t = 0.0f;
    if (a <= 1e-9f && e <= 1e-9f) {
    } else if (a <= 1e-9f) {
        t = std::min(1.0f, std::max(0.0f, f / e));
    } else {
        const float c = Dot(d1, r);
        if (e <= 1e-9f) {
            s = std::min(1.0f, std::max(0.0f, -c / a));
        } else {
            const float b = Dot(d1, d2), denom = a * e - b * b;
            s = denom > 1e-9f ? std::min(1.0f, std::max(0.0f, (b * f - c * e) / denom)) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) { t = 0.0f; s = std::min(1.0f, std::max(0.0f, -c / a)); }
            else if (t > 1.0f) { t = 1.0f; s = std::min(1.0f, std::max(0.0f, (b - c) / a)); }
        }
    }
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
}

// How deep two bodies' shapes overlap now (0: apart).
float Overlap(const SimBody& a, const SimBody& b) {
    if (Length(a.x - b.x) > a.reach + b.reach) return 0.0f;
    float deepest = 0.0f;
    for (const SimBody::Capsule& ka : a.shapes) {
        const V a1 = a.x + Rotate(a.q, ka.a), a2 = a.x + Rotate(a.q, ka.b);
        for (const SimBody::Capsule& kb : b.shapes) {
            V ca, cb;
            ClosestPoints(a1, a2, b.x + Rotate(b.q, kb.a), b.x + Rotate(b.q, kb.b), ca, cb);
            deepest = std::max(deepest, ka.radius + kb.radius - Length(ca - cb));
        }
    }
    return deepest;
}

// Every body to its bone's pose, at rest.
void Restart(M2PhysicsModel& s, const CM2Model* model) {
    const V oldOrigin = s.origin;
    ResetOrigin(s, model);
    UpdateFrame(s, model);
    // The world's triangles are kept in the simulation's space: a new origin (the model moved) asks for them again.
    if (Length(s.origin - oldOrigin) > 0.0f) {
        s.haveTriangles = false;
        s.query.wanted = s.query.ready = false;
    }
    for (SimBody& b : s.bodies) {
        float scale;
        PoseFromBone(s.toSim, model, b, b.x, b.q, scale);
        b.xPrev = b.fromX = b.toX = b.x;
        b.qPrev = b.fromQ = b.toQ = b.q;
        b.v = b.w = V();
    }
    // Pairs already touching in the pose (a chain's first links inside the collider they hang from) would fight it from the
    // first step: left out.
    for (M2PhysicsModel::Pair& p : s.pairs) {
        p.touching = Overlap(s.bodies[p.a], s.bodies[p.b]) > 0.0f;
    }
    s.checkRest = true;   // the contacts at rest noted again, from this pose
    s.still = 0;
    s.asleep = false;
    s.started = true;
    ++s.stats.resets;
}

// How much of a soft constraint's error one pass takes away: a spring of `hz` (XPBD compliance 1 / (m omega^2), lambda
// starting at 0 each substep) takes (wh)^2 / (1 + (wh)^2) per substep; spread over `passes` passes so that together they
// take the same, and the spring keeps its frequency whatever the passes. 0 Hz: rigid.
float Soft(float hz, float h, uint32_t passes) {
    if (hz <= 0.0f) return 1.0f;
    const float wh = 2.0f * kPi * hz * h;
    const float substep = wh * wh / (1.0f + wh * wh);
    return passes <= 1 ? substep : 1.0f - std::pow(1.0f - substep, 1.0f / static_cast<float>(passes));
}

// Moves point `ra` of a (from its centre of mass, world) towards point `rb` of b by `d` (= pb - pa) x fraction.
void Positional(SimBody& a, SimBody& b, V ra, V rb, V d, float fraction) {
    const float c = Length(d);
    if (c < 1e-7f) return;
    const V n = d * (1.0f / c);
    const V an = Cross(ra, n), bn = Cross(rb, n);
    const float w = a.invMass + a.invInertia * Dot(an, an) + b.invMass + b.invInertia * Dot(bn, bn);
    if (w <= 0.0f) return;
    const V p = n * (c * fraction / w);
    if (a.invMass > 0.0f) { a.x = a.x + p * a.invMass; a.q = Turn(a.q, Cross(ra, p) * a.invInertia); }
    if (b.invMass > 0.0f) { b.x = b.x - p * b.invMass; b.q = Turn(b.q, Cross(rb, p) * -b.invInertia); }
}

// Turns a by `phi` relative to b (world rotation vector) x fraction, shared by their inertia.
void Angular(SimBody& a, SimBody& b, V phi, float fraction) {
    const float theta = Length(phi);
    if (theta < 1e-7f) return;
    const float w = a.invInertia + b.invInertia;
    if (w <= 0.0f) return;
    const V n = phi * (1.0f / theta);
    const float lambda = theta * fraction / w;
    if (a.invInertia > 0.0f) a.q = Turn(a.q, n * (lambda * a.invInertia));
    if (b.invInertia > 0.0f) b.q = Turn(b.q, n * (-lambda * b.invInertia));
}

void HoldAnchor(SimBody& a, SimBody& b, const SimJoint& j, float fraction) {
    const V ra = Rotate(a.q, j.fa.origin), rb = Rotate(b.q, j.fb.origin);
    Positional(a, b, ra, rb, (b.x + rb) - (a.x + ra), fraction);
}

// The angle of b's frame x axis about the shared main axis from a's, and that axis.
float TwistOf(const SimBody& a, const SimBody& b, const SimJoint& j, V& axis) {
    const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
    axis = Normal(za + zb);
    if (Length(axis) < 0.5f) axis = za;
    V xa = Rotate(a.q, j.fa.axisX), xb = Rotate(b.q, j.fb.axisX);
    xa = Normal(xa - axis * Dot(xa, axis));
    xb = Normal(xb - axis * Dot(xb, axis));
    return std::atan2(Dot(Cross(xa, xb), axis), Dot(xa, xb));
}

// Retail turns a limit on only where upper > lower (wowdev: the file has no flag for it).
void LimitTwist(SimBody& a, SimBody& b, const SimJoint& j, float lowerDegrees, float upperDegrees) {
    if (!(upperDegrees > lowerDegrees)) return;
    V axis;
    const float twist = TwistOf(a, b, j, axis);
    const float lo = lowerDegrees * kDegrees, hi = upperDegrees * kDegrees;
    if (twist < lo) Angular(a, b, axis * (twist - lo), 1.0f);
    else if (twist > hi) Angular(a, b, axis * (twist - hi), 1.0f);
}

// The rotation that takes b's frame onto a's, as a rotation vector (world).
V FrameError(const SimBody& a, const SimBody& b, const SimJoint& j) {
    const Q qa = a.q * j.fa.rotation, qb = b.q * j.fb.rotation;
    return AxisAngle(qa * Conj(qb));
}

// A joint's motor (wowdev): mode (low byte) 1 position - a spring back to the pose at its Hz, its torque capped at the
// file's maxMotorTorque (Lorthemar's cape hinges: 0.1, next to nothing against the cape's weight); 2 velocity - handled
// in DampMotors; 0 off. A version 5 joint has no spring values: 1 Hz, damping 0.7 (believed: SHJ2's usual ones).
struct MotorOf {
    uint32_t mode = 0;
    float torque = 0.0f, hz = 1.0f, damping = 0.7f;
    template <typename T> explicit MotorOf(const T& v) : mode(v.motorMode & 0xFF), torque(v.motorTorque) {
        if (v.motorSpring) { hz = v.motorHz; damping = v.motorDamping; }
    }
};

void PositionMotor(SimBody& a, SimBody& b, const SimJoint& j, const MotorOf& m, float h, uint32_t n, const Controls& c) {
    if (m.mode != 1 || m.torque <= 0.0f || m.hz <= 0.0f) return;
    // The target: b's frame on a's (the rest pose), or on a's turned by the animation's relative pose (the editor's
    // "spring to the animation").
    const V phi = (j.animTarget ? AxisAngle((a.q * j.fa.rotation * j.anim) * Conj(b.q * j.fb.rotation)) : FrameError(a, b, j)) * -1.0f;
    const float theta = Length(phi), w = a.invInertia + b.invInertia;
    if (theta < 1e-7f || w <= 0.0f) return;
    // XPBD's angular lambda is an impulse x h: a torque tau over the substep gives at most tau h^2, shared by the passes.
    float lambda = theta * Soft(m.hz, h, n) / w;
    if (c.motorCap) lambda = std::min(lambda, m.torque * h * h / static_cast<float>(n));
    Angular(a, b, phi, lambda * w / theta);
}

void Solve(M2PhysicsModel& s, float h, uint32_t n, const Controls& c) {
    const Data& d = *s.data;
    for (const SimJoint& j : s.joints) {
        if (!j.supported) continue;
        SimBody& a = s.bodies[j.a];
        SimBody& b = s.bodies[j.b];
        switch (j.type) {
            case JointShoulder: {
                const Shoulder& v = d.shoulders[j.index];
                HoldAnchor(a, b, j, 1.0f);
                const float cone = std::min(170.0f, std::max(10.0f, v.cone)) * kDegrees;   // retail's engine clamps it so
                {
                    const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
                    const float angle = std::acos(std::min(1.0f, std::max(-1.0f, Dot(za, zb))));
                    const V n = Normal(Cross(za, zb));
                    if (angle > cone && Length(n) > 0.5f) Angular(a, b, n * (angle - cone), 1.0f);
                }
                LimitTwist(a, b, j, v.lowerTwist, v.upperTwist);
                PositionMotor(a, b, j, MotorOf(v), h, n, c);
                break;
            }
            case JointRevolute: {
                const Revolute& v = d.revolutes[j.index];
                HoldAnchor(a, b, j, 1.0f);
                const V za = Rotate(a.q, j.fa.axisZ), zb = Rotate(b.q, j.fb.axisZ);
                const V across = Cross(za, zb);
                const float sine = Length(across);
                if (sine > 1e-6f) Angular(a, b, across * (std::atan2(sine, Dot(za, zb)) / sine), 1.0f);
                LimitTwist(a, b, j, v.lower, v.upper);
                PositionMotor(a, b, j, MotorOf(v), h, n, c);
                break;
            }
            case JointWeld: {
                const Weld& v = d.welds[j.index];
                HoldAnchor(a, b, j, Soft(v.linearHz, h, n));
                Angular(a, b, FrameError(a, b, j) * -1.0f, Soft(v.angularHz, h, n));
                break;
            }
            case JointSpherical:
                HoldAnchor(a, b, j, 1.0f);
                break;
            default:
                break;
        }
    }
}

// A weld's spring damping: their relative spin taken down by 2 zeta omega h (the file's damping ratio at its Hz).
void DampWelds(M2PhysicsModel& s, float h) {
    const Data& d = *s.data;
    for (const SimJoint& j : s.joints) {
        if (j.type != JointWeld || !j.supported) continue;
        const Weld& v = d.welds[j.index];
        if (v.angularHz <= 0.0f || v.angularDamping <= 0.0f) continue;
        SimBody& a = s.bodies[j.a];
        SimBody& b = s.bodies[j.b];
        const float w = a.invInertia + b.invInertia;
        if (w <= 0.0f) continue;
        const float k = std::min(1.0f, 2.0f * v.angularDamping * 2.0f * kPi * v.angularHz * h);
        const V relative = (b.w - a.w) * k;
        a.w = a.w + relative * (a.invInertia / w);
        b.w = b.w - relative * (b.invInertia / w);
    }
}

// The motors' velocity part: a position motor's damping (relative spin taken down by 2 zeta omega h), a velocity motor
// braking the relative spin to 0 (believed: the file holds no target speed); both within the torque cap (an angular
// impulse of at most tau h per substep).
void DampMotors(M2PhysicsModel& s, float h, const Controls& c) {
    const Data& d = *s.data;
    for (const SimJoint& j : s.joints) {
        if (!j.supported || (j.type != JointShoulder && j.type != JointRevolute)) continue;
        const MotorOf m = j.type == JointShoulder ? MotorOf(d.shoulders[j.index]) : MotorOf(d.revolutes[j.index]);
        if ((m.mode != 1 && m.mode != 2) || m.torque <= 0.0f) continue;
        SimBody& a = s.bodies[j.a];
        SimBody& b = s.bodies[j.b];
        const float w = a.invInertia + b.invInertia;
        if (w <= 0.0f) continue;
        const float k = m.mode == 2 ? 1.0f : std::min(1.0f, 2.0f * m.damping * 2.0f * kPi * m.hz * h);
        V relative = (b.w - a.w) * k;
        const float impulse = Length(relative) / w, most = m.torque * h;
        if (c.motorCap && impulse > most) relative = relative * (most / impulse);
        a.w = a.w + relative * (a.invInertia / w);
        b.w = b.w - relative * (b.invInertia / w);
    }
}

// The points of a capsule tested against the world: its two ends, and its middle when it's longer than it is wide (a
// long strand lying across an edge). Body-local.
struct Samples {
    V at[3];
    uint32_t count = 2;
    explicit Samples(const SimBody::Capsule& k) {
        at[0] = k.a;
        at[1] = k.b;
        if (Length(k.b - k.a) > 2.0f * k.radius) at[count++] = (k.a + k.b) * 0.5f;
    }
};

constexpr float kThrough = 0.25f;   // yd behind a surface (past the sphere) still pushed out; deeper is the other side

// How deep a sphere (centre `p`, `radius`) reaches into a triangle's solid side: false if it doesn't, or if its centre
// lies outside the triangle seen along the normal (a neighbour covers it), or so deep behind it that it's the other side.
bool TriangleDepth(const M2PhysicsModel::Triangle& t, V p, float radius, float& depth) {
    const float above = Dot(t.n, p) + t.d;
    if (above >= radius || above < -(radius + kThrough)) return false;
    const V q = p - t.n * above;
    const float e0 = Dot(Cross(t.b - t.a, q - t.a), t.n);
    const float e1 = Dot(Cross(t.c - t.b, q - t.b), t.n);
    const float e2 = Dot(Cross(t.a - t.c, q - t.c), t.n);
    if (!((e0 >= 0.0f && e1 >= 0.0f && e2 >= 0.0f) || (e0 <= 0.0f && e1 <= 0.0f && e2 <= 0.0f))) return false;
    depth = radius - above;
    return true;
}

float AllowedDepth(const SimBody& b, uint32_t triangle) {
    for (const SimBody::Allowed& a : b.allowed) {
        if (a.triangle == triangle) return a.depth;
    }
    return 0.0f;
}

// The world's triangles near each dynamic body this frame (its reach, and how far it may move in a frame).
void FindNear(M2PhysicsModel& s) {
    for (SimBody& b : s.bodies) {
        b.near.clear();
        if (!b.dynamic || !s.haveTriangles) continue;
        const float r = b.reach + 0.3f;
        const V lo = b.x - V(r, r, r), hi = b.x + V(r, r, r);
        for (uint32_t i = 0; i < s.triangles.size(); ++i) {
            const M2PhysicsModel::Triangle& t = s.triangles[i];
            if (t.hi.x < lo.x || t.lo.x > hi.x || t.hi.y < lo.y || t.lo.y > hi.y || t.hi.z < lo.z || t.lo.z > hi.z) continue;
            b.near.push_back(i);
        }
    }
}

// The contacts there in the rest pose (just after a (re)start, nothing stepped yet): each body may stay as deep in those
// triangles as it is now - a handle placed into a wall isn't pushed out or stretched, but goes no deeper; everything else
// collides fully. Needs FindNear first.
void NoteRestContacts(M2PhysicsModel& s) {
    s.stats.forgiven = 0;
    for (SimBody& b : s.bodies) {
        b.allowed.clear();
        if (!b.dynamic) continue;
        for (uint32_t index : b.near) {
            float deepest = 0.0f;
            for (const SimBody::Capsule& k : b.shapes) {
                Samples samples(k);
                for (uint32_t e = 0; e < samples.count; ++e) {
                    float depth;
                    if (TriangleDepth(s.triangles[index], b.x + Rotate(b.q, samples.at[e]), k.radius, depth)) deepest = std::max(deepest, depth);
                }
            }
            if (deepest > 0.0f) {
                b.allowed.push_back(SimBody::Allowed{ index, deepest });
                ++s.stats.forgiven;
            }
        }
    }
}

// Takes what the main thread gathered, and asks for a new box when there's none or a body left it. A doodad gathers once.
void KeepWorld(M2PhysicsModel& s) {
    if (s.query.ready) {
        s.query.ready = false;
        s.triangles.clear();
        s.triangles.reserve(s.query.triangles.size());
        for (const WorldTriangle& w : s.query.triangles) {
            M2PhysicsModel::Triangle t;
            t.a = V(w.v[0], w.v[1], w.v[2]) - s.origin;
            t.b = V(w.v[3], w.v[4], w.v[5]) - s.origin;
            t.c = V(w.v[6], w.v[7], w.v[8]) - s.origin;
            t.n = Normal(V(w.n[0], w.n[1], w.n[2]));
            if (Length(t.n) < 0.5f) continue;
            t.d = -Dot(t.n, t.a);
            t.lo = V(std::min({ t.a.x, t.b.x, t.c.x }), std::min({ t.a.y, t.b.y, t.c.y }), std::min({ t.a.z, t.b.z, t.c.z }));
            t.hi = V(std::max({ t.a.x, t.b.x, t.c.x }), std::max({ t.a.y, t.b.y, t.c.y }), std::max({ t.a.z, t.b.z, t.c.z }));
            s.triangles.push_back(t);
        }
        s.query.triangles.clear();
        s.query.triangles.shrink_to_fit();
        s.lo = V(s.query.lo[0], s.query.lo[1], s.query.lo[2]) - s.origin;
        s.hi = V(s.query.hi[0], s.query.hi[1], s.query.hi[2]) - s.origin;
        s.haveTriangles = true;
        s.checkRest = true;   // new triangles, new indices: the contacts at rest noted again
        s.stats.worldTriangles = static_cast<uint32_t>(s.triangles.size());
        ++s.stats.gathers;
    }
    if (s.query.wanted) return;
    bool inside = s.haveTriangles;
    V lo(1e9f, 1e9f, 1e9f), hi(-1e9f, -1e9f, -1e9f);
    for (const SimBody& b : s.bodies) {
        const float r = b.reach + 0.3f;
        lo = V(std::min(lo.x, b.x.x - r), std::min(lo.y, b.x.y - r), std::min(lo.z, b.x.z - r));
        hi = V(std::max(hi.x, b.x.x + r), std::max(hi.y, b.x.y + r), std::max(hi.z, b.x.z + r));
    }
    inside = inside && lo.x >= s.lo.x && lo.y >= s.lo.y && lo.z >= s.lo.z && hi.x <= s.hi.x && hi.y <= s.hi.y && hi.z <= s.hi.z;
    if (inside) return;
    // A margin, so a swinging or walking model doesn't ask again at once.
    constexpr float kMargin = 1.5f;
    const V a = lo - V(kMargin, kMargin, kMargin) + s.origin, b = hi + V(kMargin, kMargin, kMargin) + s.origin;
    s.query.lo[0] = a.x; s.query.lo[1] = a.y; s.query.lo[2] = a.z;
    s.query.hi[0] = b.x; s.query.hi[1] = b.y; s.query.hi[2] = b.z;
    s.query.wanted = true;
}

// The units that may reach the bodies this frame, in the simulation's space - for a loose model (attached to nothing) that
// units push (Controls::unitsPush), its own unit left out.
void NearUnits(M2PhysicsModel& s, const CM2Model* model, float dt, const Controls& c) {
    s.units.clear();
    s.stats.unitsNear = 0;
    const bool pushed = !model->m_attachParent && (c.unitsPush == 2 || (c.unitsPush == 1 && s.data->phyt <= 1));
    if (!pushed) return;
    for (const UnitCapsule& u : Units()) {
        if (u.model == model) continue;
        const V velocity(u.velocity[0], u.velocity[1], u.velocity[2]);
        const V to = V(u.at[0], u.at[1], u.at[2]) - s.origin, from = to - velocity * dt;
        const float speed = Length(velocity);
        bool near = false;
        for (const SimBody& b : s.bodies) {
            if (!b.dynamic) continue;
            const float r = b.reach + u.radius + speed * dt + 0.2f;
            const float dx = b.x.x - to.x, dy = b.x.y - to.y;
            if (dx * dx + dy * dy <= r * r && b.x.z + r >= to.z && b.x.z - r <= to.z + u.height) { near = true; break; }
        }
        if (!near) continue;
        s.units.push_back(M2PhysicsModel::NearUnit{ from, to, u.radius, u.height, speed });
    }
    s.stats.unitsNear = static_cast<uint32_t>(s.units.size());
}

// A vegetation phantom (PHYT 2; wowdev: no bodies, units moving through it push its bones as PHYV tunes). Wowdev names the
// six values; how they combine is ours [believed]: every bone below the root is pushed from its pivot while a unit within
// sqrt(minPushDist) of it moves towards it - away from the unit, posPushAmt a frame at retail's 30 fps (scaled by dt), at
// most posMaxPush - and leans along the unit's move up to velMaxPush at velSpeed; with no unit near it relaxes back at
// posRelaxSpeed. Written as a translation (a "distance from its base position"), the bones below carried along.
void Vegetation(M2PhysicsModel& s, CM2Model* model, float dt, const Controls& c) {
    const Data& d = *s.data;
    const M2Data* data = model->m_shared->m_data;
    const uint32_t count = data->m_bones.m_count;
    if (s.pushPos.size() != count) {
        s.pushPos.assign(count, V());
        s.pushVel.assign(count, V());
    }
    if (!s.started) {
        ResetOrigin(s, model);
        s.started = true;
        ++s.stats.resets;
    }
    UpdateFrame(s, model);
    const float maxPush = d.phyv[0], pushAmt = d.phyv[1], relax = d.phyv[2], velMax = d.phyv[3], velSpeed = d.phyv[4];
    const float minDist2 = d.phyv[5];
    uint32_t pushed = 0;
    s.stats.unitsNear = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (data->m_bones[i].m_parentIndex >= count) continue;   // the root stays
        const C3Vector& pv = data->m_bones[i].m_pivot;
        const C44Matrix w = BoneSim(s.toSim, model, static_cast<uint16_t>(i));
        const V base(pv.x * w.a0 + pv.y * w.b0 + pv.z * w.c0 + w.d0, pv.x * w.a1 + pv.y * w.b1 + pv.z * w.c1 + w.d1,
                     pv.x * w.a2 + pv.y * w.b2 + pv.z * w.c2 + w.d2);
        bool touched = false, leaning = false;
        V lean;
        if (c.unitsPush && dt > 0.0f) {
            for (const UnitCapsule& u : Units()) {
                if (u.model == model) continue;
                const V at = V(u.at[0], u.at[1], u.at[2]) - s.origin;
                const V axis(at.x, at.y, std::min(std::max(base.z, at.z + u.radius), at.z + std::max(u.radius, u.height - u.radius)));
                const V off = base - axis;
                if (Dot(off, off) > minDist2) continue;
                touched = true;
                ++s.stats.unitsNear;
                const V velocity(u.velocity[0], u.velocity[1], 0.0f);
                const float speed = Length(velocity);
                if (speed < 0.1f) continue;
                const V move = velocity * (1.0f / speed);
                const V away = Normal(V(off.x, off.y, 0.0f));
                const float towards = std::max(0.0f, Dot(move, away));
                s.pushPos[i] = s.pushPos[i] + away * (pushAmt * towards * dt * 30.0f);
                lean = lean + move * velMax;
                leaning = true;
            }
        }
        const float length = Length(s.pushPos[i]);
        if (length > maxPush) s.pushPos[i] = s.pushPos[i] * (maxPush / length);
        if (!touched) s.pushPos[i] = s.pushPos[i] * std::max(0.0f, 1.0f - relax * dt);
        if (Length(lean) > velMax) lean = Normal(lean) * velMax;
        s.pushVel[i] = s.pushVel[i] + ((leaning ? lean : V()) - s.pushVel[i]) * std::min(1.0f, (leaning ? velSpeed : relax) * dt);
        if (Length(s.pushPos[i]) + Length(s.pushVel[i]) > 1e-4f) ++pushed;
    }
    s.stats.pushedBones = pushed;
    // Written: each bone moved by its own push and its parents' (parents come first), through the simulation space's turn
    // into the view (a translation: the row-vector point p M + o x fromSim's 3x3).
    std::vector<V> total(count);
    const C44Matrix& f = s.fromSim;
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t parent = data->m_bones[i].m_parentIndex;
        if (parent >= count) continue;
        total[i] = s.pushPos[i] + s.pushVel[i] + total[parent];
        const V& o = total[i];
        if (Dot(o, o) < 1e-10f) continue;
        C44Matrix& m = model->m_boneMatrices[i];
        m.d0 += o.x * f.a0 + o.y * f.b0 + o.z * f.c0;
        m.d1 += o.x * f.a1 + o.y * f.b1 + o.z * f.c1;
        m.d2 += o.x * f.a2 + o.y * f.b2 + o.z * f.c2;
    }
}

// The safety net: the largest distance between a joint's two ends now (yd).
float WorstGap(const M2PhysicsModel& s) {
    float worst = 0.0f;
    for (const SimJoint& j : s.joints) {
        if (!j.supported) continue;
        if (j.type == JointWeld && s.data->welds[j.index].linearHz > 0.0f) continue;   // a spring: it may stretch
        const SimBody& a = s.bodies[j.a];
        const SimBody& b = s.bodies[j.b];
        if (!a.dynamic && !b.dynamic) continue;
        const V pa = a.x + Rotate(a.q, j.fa.origin), pb = b.x + Rotate(b.q, j.fb.origin);
        worst = std::max(worst, Length(pb - pa));
    }
    return worst;
}

// Contacts, after the joints in each pass: the bodies' capsules pushed apart (both sides by their mass, an anchor not at
// all), and each dynamic body's capsules against the world's triangles near it.
void Collide(M2PhysicsModel& s, const Controls& c) {
    if (c.selfCollision) {
        for (const M2PhysicsModel::Pair& p : s.pairs) {
            if (p.touching) continue;
            SimBody& a = s.bodies[p.a];
            SimBody& b = s.bodies[p.b];
            if (Length(a.x - b.x) > a.reach + b.reach) continue;
            for (const SimBody::Capsule& ka : a.shapes) {
                for (const SimBody::Capsule& kb : b.shapes) {
                    V ca, cb;
                    ClosestPoints(a.x + Rotate(a.q, ka.a), a.x + Rotate(a.q, ka.b), b.x + Rotate(b.q, kb.a), b.x + Rotate(b.q, kb.b), ca, cb);
                    const V between = ca - cb;
                    const float distance = Length(between);
                    const float depth = ka.radius + kb.radius - distance;
                    if (depth <= 0.0f) continue;
                    const V n = distance > 1e-6f ? between * (1.0f / distance) : V(0, 0, 1);
                    const V pa = ca - n * ka.radius, pb = cb + n * kb.radius;   // the touching surface points
                    const V beforeA = a.x, beforeB = b.x;
                    const Q turnA = a.q, turnB = b.q;
                    Positional(a, b, pa - a.x, pb - b.x, n * depth, 1.0f);
                    a.contactPush = a.contactPush + (a.x - beforeA);
                    b.contactPush = b.contactPush + (b.x - beforeB);
                    a.contactTurn = a.contactTurn + AxisAngle(a.q * Conj(turnA));
                    b.contactTurn = b.contactTurn + AxisAngle(b.q * Conj(turnB));
                }
            }
        }
    }
    // Units: a vertical capsule each (feet to head), where it is at this substep; a body pushed out of it, giving it at
    // most the unit's speed (Substep's cap).
    for (const M2PhysicsModel::NearUnit& u : s.units) {
        const V at = u.from + (u.to - u.from) * s.unitT;
        const V bottom = at + V(0.0f, 0.0f, u.radius), top = at + V(0.0f, 0.0f, std::max(u.radius, u.height - u.radius));
        for (SimBody& b : s.bodies) {
            if (!b.dynamic) continue;
            const V nearest = b.x.z < bottom.z ? bottom : b.x.z > top.z ? top : V(at.x, at.y, b.x.z);
            if (Length(b.x - nearest) > b.reach + u.radius) continue;
            for (const SimBody::Capsule& k : b.shapes) {
                V cb, cu;
                ClosestPoints(b.x + Rotate(b.q, k.a), b.x + Rotate(b.q, k.b), bottom, top, cb, cu);
                const V between = cb - cu;
                const float distance = Length(between);
                const float depth = k.radius + u.radius - distance;
                if (depth <= 0.0f) continue;
                V n = distance > 1e-6f ? between * (1.0f / distance) : Normal(V(b.x.x - at.x, b.x.y - at.y, 0.0f));
                if (Length(n) < 0.5f) n = V(1.0f, 0.0f, 0.0f);
                const V beforeX = b.x;
                const Q beforeQ = b.q;
                Positional(b, s.world, cb - n * k.radius - b.x, V(), n * depth, 1.0f);
                // Friction (grazing): the contact point's sliding along the capsule, against the unit's own move this
                // substep, taken back by the shape's friction - a body brushed past is dragged along a little.
                if (c.unitFriction) {
                    const float hold = std::min(1.0f, std::max(0.0f, k.friction));
                    const V local = Rotate(Conj(beforeQ), cb - beforeX);
                    const V now = b.x + Rotate(b.q, local), before = b.xPrev + Rotate(b.qPrev, local);
                    const V moved = (now - before) - (u.to - u.from) * s.unitStepT;
                    const V slide = moved - n * Dot(moved, n);
                    if (hold > 0.0f && Dot(slide, slide) > 1e-12f) Positional(b, s.world, now - n * k.radius - b.x, V(), slide * -hold, 1.0f);
                }
                b.unitPush = b.unitPush + (b.x - beforeX);
                b.unitTurn = b.unitTurn + AxisAngle(b.q * Conj(beforeQ));
                b.unitSpeed = std::max(b.unitSpeed, u.speed);
                ++s.stats.unitHits;
            }
        }
    }
    if (!c.floors || !s.haveTriangles) return;
    for (SimBody& b : s.bodies) {
        if (!b.dynamic || b.near.empty()) continue;
        for (const SimBody::Capsule& k : b.shapes) {
            Samples samples(k);
            for (uint32_t e = 0; e < samples.count; ++e) {
                for (uint32_t index : b.near) {
                    const M2PhysicsModel::Triangle& t = s.triangles[index];
                    const V point = b.x + Rotate(b.q, samples.at[e]);
                    float depth;
                    if (!TriangleDepth(t, point, k.radius, depth)) continue;
                    depth -= AllowedDepth(b, index);
                    if (depth <= 0.0f) continue;
                    // Out along the surface's normal; this push (not the friction below, which must keep slowing it)
                    // counts towards the push-out cap.
                    const V r = point - t.n * k.radius - b.x;
                    const V beforeX = b.x;
                    const Q beforeQ = b.q;
                    Positional(b, s.world, r, V(), t.n * depth, 1.0f);
                    b.contactPush = b.contactPush + (b.x - beforeX);
                    b.contactTurn = b.contactTurn + AxisAngle(b.q * Conj(beforeQ));
                    s.worldPushed = true;
                    // Friction: the point's sliding along the surface this substep taken back by the shape's friction.
                    const V now = b.x + Rotate(b.q, samples.at[e]), before = b.xPrev + Rotate(b.qPrev, samples.at[e]);
                    const V moved = now - before;
                    const V slide = moved - t.n * Dot(moved, t.n);
                    const float hold = std::min(1.0f, std::max(0.0f, k.friction));
                    if (hold > 0.0f) Positional(b, s.world, now - t.n * k.radius - b.x, V(), slide * -hold, 1.0f);
                }
            }
        }
    }
}

// How much of its way each anchor jumps at once this frame (wowdev, retail's kinematic follow): its followFactor, raised
// towards all of it by fast motion - over a quarter of the frame rate (capped at 45) in yd/s, or pi/8 of it in rad/s, ramping
// to all of it at twice that. Retail steps once a frame, so `dt` is the frame.
void FollowShares(M2PhysicsModel& s, float dt, const Controls& c) {
    const float rate = std::min(1.0f / std::max(dt, 1e-4f), 45.0f);
    for (SimBody& b : s.bodies) {
        if (b.dynamic) continue;
        if (!c.follow) { b.follow = 0.0f; continue; }
        const float f = b.followFactor;
        auto ramp = [f](float speed, float lo, float hi) {
            return speed <= lo ? 0.0f : speed > hi ? 1.0f : (speed - lo) / (hi - lo) * (1.0f - f) + f;
        };
        const float speed = Length(b.toX - b.fromX) / std::max(dt, 1e-4f);
        const float spin = Length(AxisAngle(b.toQ * Conj(b.fromQ))) / std::max(dt, 1e-4f);
        b.follow = std::max({ f, ramp(speed, 0.25f * rate, 0.5f * rate), ramp(spin, kPi / 8.0f * rate, kPi / 4.0f * rate) });
    }
}

// The anchors to `t` (0..1) of the frame: their jump at once, the rest swept (wowdev: the gap becomes velocity, which a
// step then covers). A parent's dynamic bodies are carried by its move rigidly, their velocities kept.
// With a ragdoll root (attachment 0x4000 on a following body), every carried body moves by the root's motion instead of its
// parent's (wowdev: "by the root's motion if the ragdoll has a root, otherwise by the parent's own").
void MoveAnchors(M2PhysicsModel& s, float t, const Controls& c) {
    for (SimBody& b : s.bodies) {
        if (b.dynamic) continue;
        b.xPrev = b.x;
        b.qPrev = b.q;
        const float u = b.follow + (1.0f - b.follow) * t;
        b.x = b.fromX + (b.toX - b.fromX) * u;
        b.q = Nlerp(b.fromQ, b.toQ, u);
    }
    if (!c.carry) return;
    for (const SimBody& b : s.bodies) {
        if (b.dynamic || b.children.empty()) continue;
        const SimBody& mover = s.root < s.bodies.size() ? s.bodies[s.root] : b;
        const Q turn = Norm(mover.q * Conj(mover.qPrev));
        for (uint32_t i : b.children) {
            SimBody& d = s.bodies[i];
            d.x = mover.x + Rotate(turn, d.x - mover.xPrev);
            d.q = Norm(turn * d.q);
        }
    }
}

// How much of a speed damping `d` leaves after one of `steps` substeps of a frame `dt` long: retail's max(0, 1 - h d) with
// its h (the frame, at most 1/30 s), spread evenly over the substeps; or Box2D's 1 / (1 + h d) per substep.
float Damping(float d, float dt, uint32_t steps, float h, const Controls& c) {
    if (d <= 0.0f) return 1.0f;
    if (!c.retailDamping) return 1.0f / (1.0f + h * d);
    const float frame = std::max(0.0f, 1.0f - std::min(dt, kRetailStep) * d);
    return steps <= 1 ? frame : std::pow(frame, 1.0f / static_cast<float>(steps));
}

void Substep(M2PhysicsModel& s, float h, float t, V gravity, V wind, uint32_t passes, float dt, uint32_t steps, const Controls& c) {
    MoveAnchors(s, t, c);
    s.unitT = t;
    s.unitStepT = 1.0f / static_cast<float>(std::max(1u, steps));
    for (SimBody& b : s.bodies) {
        b.contactPush = V();
        b.contactTurn = V();
        b.unitPush = b.unitTurn = V();
        b.unitSpeed = 0.0f;
        if (!b.dynamic) continue;
        b.xPrev = b.x;
        b.qPrev = b.q;
        b.v = b.v + gravity * (b.gravityScale * h);
        // Damping against the air: in still air it slows the body as retail does; our wind (retail has none) moves the air
        // it is damped against.
        const float linear = b.linearDamping * c.drag;
        if (linear > 0.0f) b.v = wind + (b.v - wind) * Damping(linear, dt, steps, h, c);
        b.x = b.x + b.v * h;
        const float spin = b.angularDamping * c.angularDamping;
        if (spin > 0.0f) b.w = b.w * Damping(spin, dt, steps, h, c);
        b.q = Turn(b.q, b.w * h);
    }
    for (uint32_t pass = 0; pass < passes; ++pass) {
        Solve(s, h, passes, c);
        Collide(s, c);
    }
    for (SimBody& b : s.bodies) {
        if (!b.dynamic) continue;
        b.v = (b.x - b.xPrev) * (1.0f / h);
        b.w = AxisAngle(b.q * Conj(b.qPrev)) * (1.0f / h);
        // A contact's push becomes speed only up to pushOut: a body pressed into the floor or another body (by a joint, or
        // stuck in it) is moved out but not flung - paper against stone doesn't bounce.
        // The same for the turn contacts gave it: at most the spin that moves its reach at pushOut.
        const float push = Length(b.contactPush) / h;
        if (push > c.pushOut) b.v = b.v - b.contactPush * ((1.0f - c.pushOut / push) / h);
        const float spin = Length(b.contactTurn) / h, maxSpin = c.pushOut / std::max(b.reach, 0.05f);
        if (spin > maxSpin) b.w = b.w - b.contactTurn * ((1.0f - maxSpin / spin) / h);
        // A unit's push: at most its own speed (and pushOut more) - walking into a lamp swings it, a unit appearing inside
        // one doesn't fling it.
        const float unitMost = b.unitSpeed + c.pushOut;
        const float unitPush = Length(b.unitPush) / h;
        if (unitPush > unitMost) b.v = b.v - b.unitPush * ((1.0f - unitMost / unitPush) / h);
        const float unitSpin = Length(b.unitTurn) / h, unitMaxSpin = unitMost / std::max(b.reach, 0.05f);
        if (unitSpin > unitMaxSpin) b.w = b.w - b.unitTurn * ((1.0f - unitMaxSpin / unitSpin) / h);
    }
    DampWelds(s, h);
    DampMotors(s, h, c);
}

// A bone's billboard (flags 0x78) on a matrix the simulation wrote or carried (view space), as CM2Model::AnimateMT does it:
// the simulation gives the bone's position and - for the cylindrical ones (0x10, 0x20, 0x40: x, y or z kept) - the axis it
// keeps; the billboard turns the rest to face the camera. A spherical one (0x8) faces the camera whole (its animated variant
// isn't followed here). Without it a billboarded chain froze facing wherever the camera was when the physics started.
void Billboard(C44Matrix& m, uint32_t flags, const C3Vector& p) {
    const uint32_t billboard = flags & 0x78;
    if (!billboard) return;
    C3Vector& rowA = *reinterpret_cast<C3Vector*>(&m.a0);
    C3Vector& rowB = *reinterpret_cast<C3Vector*>(&m.b0);
    C3Vector& rowC = *reinterpret_cast<C3Vector*>(&m.c0);
    const C3Vector scale(std::sqrt(m.a0 * m.a0 + m.a1 * m.a1 + m.a2 * m.a2), std::sqrt(m.b0 * m.b0 + m.b1 * m.b1 + m.b2 * m.b2),
                         std::sqrt(m.c0 * m.c0 + m.c1 * m.c1 + m.c2 * m.c2));
    const C3Vector pivot = p * m;
    switch (billboard) {
        case 8:
            rowA = C3Vector(0.0f, 0.0f, -1.0f);
            rowB = C3Vector(1.0f, 0.0f, 0.0f);
            rowC = C3Vector(0.0f, 1.0f, 0.0f);
            break;
        case 16: {
            rowA.NormalizeSafe();
            const float x = rowA.x;
            rowB = C3Vector(rowA.y, -x, 0.0f);
            rowB.NormalizeSafe();
            rowC = C3Vector(rowA.z * rowB.y - rowB.z * rowA.y, rowA.x * rowB.z - rowB.x * rowA.z, rowB.x * rowA.y - rowA.x * rowB.y);
            break;
        }
        case 32: {
            rowB.NormalizeSafe();
            const float x = rowB.x;
            rowA = C3Vector(-rowB.y, x, 0.0f);
            rowA.NormalizeSafe();
            rowC = C3Vector(rowA.z * rowB.y - rowB.z * rowA.y, rowA.x * rowB.z - rowB.x * rowA.z, rowB.x * rowA.y - rowA.x * rowB.y);
            break;
        }
        case 64: {
            rowC.NormalizeSafe();
            const float x = rowC.x;
            rowB = C3Vector(rowC.y, -x, 0.0f);
            rowB.NormalizeSafe();
            rowA = C3Vector(rowC.y * rowB.z - rowC.z * rowB.y, rowB.x * rowC.z - rowB.z * rowC.x, rowB.y * rowC.x - rowB.x * rowC.y);
            break;
        }
        default:
            return;   // more than one billboard bit: as stock, none applies
    }
    m.Scale(scale);
    m.d0 = pivot.x - (m.a0 * p.x + m.b0 * p.y + m.c0 * p.z);
    m.d1 = pivot.y - (m.a1 * p.x + m.b1 * p.y + m.c1 * p.z);
    m.d2 = pivot.z - (m.a2 * p.x + m.b2 * p.y + m.c2 * p.z);
    m.a3 = m.b3 = m.c3 = 0.0f;
    m.d3 = 1.0f;
}

// The dynamic bodies' poses into their bones (view space), the bones below them carried along; billboards applied again on
// both (the simulation's matrix carries no camera facing).
void WriteBones(M2PhysicsModel& s, CM2Model* model) {
    const M2Data* data = model->m_shared->m_data;
    const uint32_t count = data->m_bones.m_count;
    std::fill(s.changed.begin(), s.changed.end(), 0);
    const C44Matrix& fromSim = s.fromSim;
    for (const SimBody& b : s.bodies) {
        if (!b.dynamic || !b.written || b.bone >= count) continue;
        const V r0 = Rotate(b.q, V(1, 0, 0)) * b.scale, r1 = Rotate(b.q, V(0, 1, 0)) * b.scale, r2 = Rotate(b.q, V(0, 0, 1)) * b.scale;
        const V p = b.restPosition + b.centre;
        const V t = b.x - (r0 * p.x + r1 * p.y + r2 * p.z);
        const C44Matrix world(r0.x, r0.y, r0.z, 0.0f, r1.x, r1.y, r1.z, 0.0f, r2.x, r2.y, r2.z, 0.0f, t.x, t.y, t.z, 1.0f);
        s.old[b.bone] = model->m_boneMatrices[b.bone];
        model->m_boneMatrices[b.bone] = world * fromSim;
        Billboard(model->m_boneMatrices[b.bone], data->m_bones[b.bone].m_flags, data->m_bones[b.bone].m_pivot);
        s.changed[b.bone] = 1;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint16_t parent = data->m_bones[i].m_parentIndex;
        if (s.changed[i] || parent >= count || !s.changed[parent]) continue;
        s.old[i] = model->m_boneMatrices[i];
        model->m_boneMatrices[i] = model->m_boneMatrices[i] * s.old[parent].AffineInverse() * model->m_boneMatrices[parent];
        Billboard(model->m_boneMatrices[i], data->m_bones[i].m_flags, data->m_bones[i].m_pivot);
        s.changed[i] = 1;
    }
}

}

namespace M2Physics {

Controls& Control() {
    static Controls controls;
    return controls;
}

bool StatsOf(const CM2Model* model, Stats& out) {
    if (!model || !model->m_sxcPhysics) return false;
    out = model->m_sxcPhysics->stats;
    return true;
}

std::vector<UnitCapsule>& Units() {
    static std::vector<UnitCapsule> units;
    return units;
}

WorldQuery* WorldQueryOf(CM2Model* model) {
    return model && model->m_sxcPhysics && model->m_sxcPhysics->started ? &model->m_sxcPhysics->query : nullptr;
}

bool WorldTrianglesOf(const CM2Model* model, std::vector<float>& corners, std::vector<uint8_t>& allowed) {
    corners.clear();
    allowed.clear();
    const M2PhysicsModel* s = model ? model->m_sxcPhysics : nullptr;
    if (!s || !s->started || !s->haveTriangles) return false;
    std::vector<uint8_t> state(s->triangles.size(), 0);   // 1 near, 2 allowed
    for (const SimBody& b : s->bodies) {
        for (uint32_t i : b.near) if (i < state.size()) state[i] = std::max<uint8_t>(state[i], 1);
        for (const SimBody::Allowed& a : b.allowed) if (a.triangle < state.size()) state[a.triangle] = 2;
    }
    for (size_t i = 0; i < state.size(); ++i) {
        if (!state[i]) continue;
        const M2PhysicsModel::Triangle& t = s->triangles[i];
        for (const V& p : { t.a, t.b, t.c }) {
            corners.push_back(p.x + s->origin.x);
            corners.push_back(p.y + s->origin.y);
            corners.push_back(p.z + s->origin.z);
        }
        allowed.push_back(state[i] == 2 ? 1 : 0);
    }
    return true;
}

void Release(CM2Model* model) {
    delete model->m_sxcPhysics;
    model->m_sxcPhysics = nullptr;
}

void Simulate(CM2Model* model) {
    const std::shared_ptr<const Data>& data = model->m_shared->m_sxcPhysics;
    const Controls& c = Control();
    M2PhysicsModel* s = model->m_sxcPhysics;
    if (!c.enabled || !data || !model->m_boneMatrices || !model->m_scene) {
        if (s) s->started = false;   // the bones keep the animation's pose; starts again from it when switched on
        return;
    }
    // Retail's range: past it from the camera the bones keep their animation; back in range it starts again from the pose.
    // The bone matrices are in view space: the first body's bone's translation is its distance from the camera.
    if (c.range > 0.0f) {
        const uint16_t bone = data->bodies.empty() ? 0 : data->bodies.front().bone;
        if (bone < model->m_shared->m_data->m_bones.m_count) {
            const C44Matrix& m = model->m_boneMatrices[bone];
            if (m.d0 * m.d0 + m.d1 * m.d1 + m.d2 * m.d2 > c.range * c.range) {
                if (s) { s->started = false; s->stats.outOfRange = true; }
                return;
            }
        }
    }
    if (s) s->stats.outOfRange = false;
    if (!s || s->data != data) {
        delete s;
        s = model->m_sxcPhysics = new M2PhysicsModel();
        s->data = data;
        Build(*s, model);
    }

    // A vegetation phantom has no bodies: only its push.
    if (data->phyt == 2 || data->bodies.empty()) {
        const uint32_t time = model->m_scene->m_time;
        float frame = s->started ? static_cast<int32_t>(time - s->lastTime) / 1000.0f : 0.0f;
        if (frame < 0.0f || frame > kMaxGap) frame = 0.0f;
        if (c.paused) frame = c.stepRequests != s->stepSeen ? 1.0f / 60.0f : 0.0f;
        s->stepSeen = c.stepRequests;
        s->lastTime = time;
        if (data->phyt == 2) Vegetation(*s, model, std::min(frame, kRetailStep), c);
        return;
    }

    const uint32_t now = model->m_scene->m_time;
    UpdateFrame(*s, model);
    for (SimBody& b : s->bodies) {
        if (b.dynamic) continue;
        b.fromX = b.toX;
        b.fromQ = b.toQ;
        float scale;
        PoseFromBone(s->toSim, model, b, b.toX, b.toQ, scale);
    }
    // The editor's "spring to the animation": every bone holds this frame's animated pose now (the simulated ones are written
    // after this), so the two bodies' poses on their bones give the motor's target.
    for (SimJoint& j : s->joints) {
        if (!j.animTarget || !j.supported) continue;
        V xa, xb; Q qa, qb; float scale;
        PoseFromBone(s->toSim, model, s->bodies[j.a], xa, qa, scale);
        PoseFromBone(s->toSim, model, s->bodies[j.b], xb, qb, scale);
        j.anim = Norm(Conj(qa * j.fa.rotation) * (qb * j.fb.rotation));
    }

    float dt = s->started ? static_cast<int32_t>(now - s->lastTime) / 1000.0f : -1.0f;
    bool jumped = false;
    for (const SimBody& b : s->bodies) {
        if (!b.dynamic && Length(b.toX - b.fromX) > kTeleport) jumped = true;
    }
    s->lastTime = now;
    if (dt < 0.0f || dt > kMaxGap || jumped) {
        Restart(*s, model);
        s->stats.substeps = 0;
        WriteBones(*s, model);
        return;
    }
    if (c.floors) KeepWorld(*s);
    if (c.paused) {
        dt = 0.0f;
        if (c.stepRequests != s->stepSeen) dt = 1.0f / 60.0f;
    }
    s->stepSeen = c.stepRequests;

    bool kicked = false;
    if (c.kickModel == model && c.kickCount != s->kickSeen) {
        const float angle = static_cast<float>(c.kickCount) * 2.39996f;   // a new direction each kick
        for (SimBody& b : s->bodies) {
            if (b.dynamic) b.v = b.v + V(std::cos(angle), std::sin(angle), 0.0f) * c.kickSpeed;
        }
        kicked = true;
    }
    s->kickSeen = c.kickCount;

    V wind;
    if (c.testWind) {
        wind = V(std::cos(c.testWindDirection * kDegrees), std::sin(c.testWindDirection * kDegrees), 0.0f) * c.testWindSpeed;
    } else {
        const SimBody& first = s->bodies.front();
        float x, y, gust;
        if (SXC::Grass::WindAt(first.toX.x + s->origin.x, first.toX.y + s->origin.y, x, y, gust)) wind = V(x, y, 0.0f) * (c.windSpeed * c.wind * (1.0f + gust));
    }

    // The anchors moved this frame (the model walked, an animation played): the bodies can't be at rest.
    bool anchorsMoved = false;
    for (const SimBody& b : s->bodies) {
        if (b.dynamic) continue;
        const float turn = std::fabs(b.fromQ.x * b.toQ.x + b.fromQ.y * b.toQ.y + b.fromQ.z * b.toQ.z + b.fromQ.w * b.toQ.w);
        if (Length(b.toX - b.fromX) > 0.001f || turn < 0.999999f) { anchorsMoved = true; break; }
    }
    const float controls = c.gravity + c.drag * 3.0f + c.angularDamping * 7.0f + c.pushOut * 13.0f
        + static_cast<float>(c.passes * 17 + c.passesOwnWorld * 19) + (c.selfCollision ? 23.0f : 0.0f) + (c.floors ? 29.0f : 0.0f)
        + (c.carry ? 31.0f : 0.0f) + (c.follow ? 37.0f : 0.0f) + (c.motorCap ? 41.0f : 0.0f) + (c.retailDamping ? 43.0f : 0.0f) + static_cast<float>(c.unitsPush * 47) + (c.unitFriction ? 53.0f : 0.0f);

    if (s->asleep) {
        if (!c.sleeping || kicked || anchorsMoved || Length(wind - s->sleepWind) > 0.3f || controls != s->sleepControls) {
            s->asleep = false;
            s->still = 0;
        } else {
            // Asleep: the bodies hold their place, the anchors their bones'.
            for (SimBody& b : s->bodies) {
                if (!b.dynamic) { b.x = b.toX; b.q = b.toQ; }
            }
            s->stats.substeps = 0;
            s->stats.maxSpeed = 0.0f;
            s->stats.asleep = true;
            WriteBones(*s, model);
            return;
        }
    }
    s->stats.asleep = false;

    const uint32_t passes = std::max(1u, (data->phyt == 4 || data->sxcEditor) ? c.passesOwnWorld : c.passes);
    s->stats.passes = passes;

    if (c.floors) {
        FindNear(*s);
        if (s->haveTriangles && s->checkRest) {
            NoteRestContacts(*s);
            s->checkRest = false;
        }
    }

    if (dt > 0.0f) {
        const V gravity(0.0f, 0.0f, -kGravity * c.gravity);
        const uint32_t steps = std::min(kMaxSubsteps, std::max(1u, static_cast<uint32_t>(std::ceil(dt / std::max(c.substep, 1e-4f)))));
        const float h = dt / steps;
        FollowShares(*s, dt, c);
        NearUnits(*s, model, dt, c);
        s->stats.unitHits = 0;
        s->worldPushed = false;
        for (uint32_t k = 0; k < steps; ++k) Substep(*s, h, (k + 1) / static_cast<float>(steps), gravity, wind, passes, dt, steps, c);
        s->stats.substeps = steps;

        // The safety net (Seyri's): a joint pulled apart while the world pushed - something the rest contacts didn't catch
        // fighting a wall - snaps the bodies back to the pose instead of stretching into a line.
        if (s->worldPushed && WorstGap(*s) > c.gapLimit) {
            for (SimBody& b : s->bodies) {
                if (!b.dynamic) continue;
                float scale;
                PoseFromBone(s->toSim, model, b, b.x, b.q, scale);
                b.xPrev = b.x;
                b.qPrev = b.q;
                b.v = b.w = V();
            }
            ++s->stats.gapResets;
        }

        // Still or stuck: every dynamic body within stillDistance of where the still frames began, the anchors not moving.
        bool still = c.sleeping && !anchorsMoved && !kicked && s->still > 0;
        for (const SimBody& b : s->bodies) {
            if (still && b.dynamic && Length(b.x - b.stillFrom) > c.stillDistance) still = false;
        }
        if (!still) {
            s->still = 1;
            for (SimBody& b : s->bodies) b.stillFrom = b.x;
        } else if (++s->still > c.stillFrames) {
            s->asleep = true;
            s->sleepWind = wind;
            s->sleepControls = controls;
            ++s->stats.sleeps;
            for (SimBody& b : s->bodies) b.v = b.w = V();
        }
    } else {
        // Paused: the anchors still follow their bones, carrying their dynamic bodies; the others hold their place.
        MoveAnchors(*s, 1.0f, c);
        s->stats.substeps = 0;
    }

    float fastest = 0.0f;
    for (const SimBody& b : s->bodies) {
        if (b.dynamic) fastest = std::max(fastest, Length(b.v));
    }
    s->stats.maxSpeed = fastest;
    WriteBones(*s, model);
}

}
