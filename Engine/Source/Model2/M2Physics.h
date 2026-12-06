#ifndef ENGINE_SOURCE_MODEL2_M2PHYSICS_H
#define ENGINE_SOURCE_MODEL2_M2PHYSICS_H

// Not in the original: SXC. Retail's model physics (.phys, version 0-6): bodies on bones, their shapes, the joints between
// them (kb: item-physics). Read from an M2's PFDC chunk, from the file a PFID chunk names, or from a .phys beside a model.
// Every chunk version is read into one layout; values not understood yet are kept by name of their offset.
//
// The file is a chunk list with every tag stored reversed (PHYS on disk is "SYHP"). Positions are in model space; a frame
// is twelve floats: the x, y and z axes, then the translation; a joint frame's z axis is its main axis (a shoulder's twist
// and cone axis). Angles are in degrees, springs in Hz with a damping ratio.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace M2Physics {

// wowdev calls type 0 kinematic (it follows its bone; a body without shapes is one whatever its type) and any type past 1
// static (unused in shipped files).
enum BodyType : uint16_t {
    BodyAnimated = 0,   // follows its bone's animation and pushes the others (Lorthemar's legs, chest, head)
    BodyDynamic = 1,    // simulated; drives its bone (bone flag 0x400)
    BodyKinematic = 2,  // "static" on wowdev; in no shipped file
};

enum ShapeType : int16_t { ShapeBox = 0, ShapeCapsule = 1, ShapeSphere = 2, ShapeHull = 3 };

enum JointType : int16_t {
    JointSpherical = 0, JointShoulder = 1, JointWeld = 2, JointRevolute = 3, JointPrismatic = 4, JointDistance = 5,
};

struct Frame {
    float axes[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
    float origin[3] = { 0, 0, 0 };
};

struct Body {
    BodyType type = BodyDynamic;
    uint16_t bone = 0;
    float position[3] = { 0, 0, 0 };
    uint32_t firstShape = 0, shapeCount = 0;
    // Names from wowdev's PHYS page (2026-12-01): BDY2 on gravityScale; BDY3 on inertiaScale and the two dampings (per
    // second; retail's engine: v *= max(0, 1 - h damping) per step); BDY4 followFactor (how far a following body moves towards its animated pose each
    // step, the rest turned into velocity). attachment: 0x8000 = bodies hang off this one, 0x4000 = the ragdoll's root, else
    // bits 0..13 the body this one hangs off (BDY3 at 0x28, BDY4 at 0x2C).
    float gravityScale = 1.0f, inertiaScale = 1.0f, linearDamping = 0.0f, angularDamping = 0.0f, followFactor = 0.9f;
    uint16_t attachment = 0;
    // Ours (the physics editor, kb: physics-editor): write the simulated pose into the bone though the file doesn't flag it
    // 0x400 - an old model's bone the editor gave a body.
    bool sxcWrite = false;
};

struct Shape {
    ShapeType type = ShapeCapsule;
    uint16_t index = 0;             // into boxes / capsules / spheres / hulls
    float friction = 0.7f, restitution = 0.1f, density = 1000.0f;
    uint32_t x14 = 0; float x18 = 1.0f; uint16_t x1c = 0, x1e = 0;  // SHP2
};

struct Box { Frame frame; float halfExtents[3] = { 0, 0, 0 }; };
struct Capsule { float a[3] = { 0, 0, 0 }, b[3] = { 0, 0, 0 }; float radius = 0.0f; };
struct Sphere { float center[3] = { 0, 0, 0 }; float radius = 0.0f; };
// A convex hull (PLYT): its vertices and face planes (normal, d), in the body's model space. The chunk also holds per-face
// and half-edge data, skipped (layout checked 2026-12-01 on the paladin shoulders, Lorthemar and Rexxar: it adds up).
struct Hull {
    std::vector<float> vertices;    // x, y, z per vertex
    std::vector<float> planes;      // nx, ny, nz, d per face
};

struct Joint {
    uint32_t bodyA = 0, bodyB = 0;
    JointType type = JointWeld;
    uint16_t index = 0;             // into that type's list
};

struct Weld {
    Frame a, b;
    float angularHz = 0.0f, angularDamping = 1.0f;
    float linearHz = 0.0f, linearDamping = 0.0f;    // WLJ2 on (0 Hz: rigid)
    float x70 = 0.0f;                               // WLJ3
};
struct Spherical { float anchorA[3] = { 0, 0, 0 }, anchorB[3] = { 0, 0, 0 }; float frictionTorque = 0.0f; };
struct Shoulder {
    Frame a, b;
    float lowerTwist = 0.0f, upperTwist = 0.0f, cone = 0.0f;
    float motorTorque = 0.0f; uint32_t motorMode = 0;   // the 116-byte record on
    float motorHz = 0.0f, motorDamping = 0.0f;          // SHJ2
    bool motorSpring = false;                           // SHJ2: motorHz / motorDamping are the file's
    // Ours (the physics editor): the position motor pulls towards the pose the animation gives the two bones this frame
    // instead of the rest pose - a baked sway shows through, softened, pushed by wind and units.
    bool sxcAnimationTarget = false;
};
struct Revolute {
    Frame a, b;
    float lower = 0.0f, upper = 0.0f, motorTorque = 0.0f; uint32_t motorMode = 0;
    float motorHz = 0.0f, motorDamping = 0.0f; bool motorSpring = false;    // REV2
    bool sxcAnimationTarget = false;   // ours, as the shoulder's
};
struct Prismatic {
    Frame a, b;
    float lower = 0.0f, upper = 0.0f, x68 = 0.0f, motorForce = 0.0f, x70 = 0.0f; uint32_t motorMode = 0;
    float motorHz = 0.0f, motorDamping = 0.0f; bool motorSpring = false;    // PRS2
};
struct Distance { float anchorA[3] = { 0, 0, 0 }, anchorB[3] = { 0, 0, 0 }; float factor = 1.0f; };

struct Data {
    int16_t version = 0;
    bool hasPhyt = false; uint32_t phyt = 0;
    // PHYV (wowdev): a vegetation phantom's push (PHYT 2) - posMaxPush, posPushAmt, posRelaxSpeed, velMaxPush, velSpeed,
    // minPushDist (squared yd). Retail's values without the chunk.
    bool hasPhyv = false;
    float phyv[6] = { 1.25f, 0.25f, 8.0f, 0.1f, 20.0f, 8.0f };
    std::vector<Body> bodies;
    std::vector<Shape> shapes;
    std::vector<Box> boxes;
    std::vector<Capsule> capsules;
    std::vector<Sphere> spheres;
    std::vector<Hull> hulls;
    std::vector<Joint> joints;
    std::vector<Weld> welds;
    std::vector<Spherical> sphericals;
    std::vector<Shoulder> shoulders;
    std::vector<Revolute> revolutes;
    std::vector<Prismatic> prismatics;
    std::vector<Distance> distances;
    std::string chunks;             // the chunk tags in file order, for the log
    // Ours: the physics editor's data - solved with the passes of retail's own-world type (PHYT 4) while keeping PHYT 0's
    // rules (units push it): editor chains link pieces of very different weight, which 2 passes leave stretching and
    // jittering.
    bool sxcEditor = false;
};

// Read a .phys (PFDC's payload is one). False with a reason when it is malformed.
bool Parse(const uint8_t* bytes, size_t size, Data& out, std::string& error);
// Indices in range: a body's bone and shapes, a shape's record, a joint's bodies and record. `boneFlags` holds every bone's
// flags; a dynamic body on a bone without 0x400, or with 0x200 (its keys would win), is a note in `notes`, not a failure.
bool Check(const Data& data, const std::vector<uint32_t>& boneFlags, std::string& error, std::string& notes);
// One line: version, bodies by type, shapes by kind, joints by kind.
std::string Summary(const Data& data);

}

#endif
