#ifndef ENGINE_SOURCE_MODEL2_M2PHYSICSSIM_H
#define ENGINE_SOURCE_MODEL2_M2PHYSICSSIM_H

// Not in the original: SXC. The simulation of retail's model physics (M2Physics::Data; kb: item-physics): rigid bodies on
// bones, solved by XPBD (position based, substeps of about 1/120 s, one or more passes each), run once a frame per model at the end
// of CM2Model::AnimateMT's bone walk.
//
// Bodies of type 0 follow their bone (its matrix this frame, animated or not; followFactor of the way at once, the rest swept
// across the frame) and hold the others; the dynamic bodies hanging off a parent (attachment) are carried with it, keeping
// their velocities, and only those are written back to their bones (flag 0x400), as retail; dynamic bodies fall,
// swing (retail's gravity x their gravityScale; retail's linear and angular damping, the linear against the air, which
// our wind moves - retail applies no wind; nothing simulated past retail's 133 yd from the camera) and write their bones' matrices; the bones below a written bone are carried along.
// Joints: shoulder (anchor, cone clamped to 10..170 degrees, twist, the motor's pull back to the pose where the file turns
// it on), revolute (anchor, axis, angle limits, motor), weld (anchor and orientation, springs at the file's Hz), spherical
// (anchor); a limit only where upper > lower, as retail. Prismatic and distance joints aren't simulated yet.
// Collisions: a model's own bodies with each other except a joint's two (hulls fitted as capsules; pairs already touching
// at rest left out), and the world's triangles around the model (terrain, WMOs, other models' collision meshes; a contact
// already there at rest allowed its depth), and the units around as capsules (Controls::unitsPush). Contacts never
// fling: their push gives at most Controls::pushOut of speed (a unit's: its own speed more).
//
// A vegetation phantom (PHYT 2) has no bodies: units near its bones push them from their pose as its PHYV tunes.
//
// The simulation starts from the bones' pose, and starts again from it after a teleport or a gap of more than half a
// second (out of view: models aren't animated there).

#include <cstdint>
#include <vector>

class CM2Model;

namespace M2Physics {

// The panel's controls (SXC/Physics/PhysicsView), read by every model's simulation. Session only.
struct Controls {
    bool enabled = true;
    bool paused = false;
    uint32_t stepRequests = 0;      // while paused: each increment runs one frame of 1/60 s
    float gravity = 1.0f;           // x retail's 10 yd/s^2
    float wind = 1.0f;              // x our wind (the grid's 0..1 strength, x 1 + gust) in yd/s per unit (windSpeed)
    float windSpeed = 3.0f;         // yd/s at the grid's strength 1 (retail applies no wind at all: ours stays subtle)
    bool testWind = false;          // a fixed wind instead of the grid's (where the mod sends none)
    float testWindDirection = 0.0f; // degrees, 0 = +x
    float testWindSpeed = 4.0f;     // yd/s
    float drag = 1.0f;              // x the bodies' linearDamping (against the air, which our wind moves)
    // Retail's damping (wowdev): v x max(0, 1 - h d) per retail step (the frame, at most 1/30 s), spread over our substeps;
    // at d = 10 and 60 fps 0.83 of the speed is left a frame (Box2D's over our substeps: 0.85). Off: Box2D's 1 / (1 + h d) per substep (ours until 2026-12-02).
    bool retailDamping = true;
    // Retail disables physics more than this many yd from the camera; the bones keep their animation there.
    float range = 133.0f;
    float angularDamping = 1.0f;    // x the bodies' angularDamping
    float substep = 1.0f / 120.0f;
    // Passes over the joints and contacts per substep: chains converge (stretch and bounce less) with more. A model of
    // PHYT 4 (a ragdoll in its own world, which retail runs with 12 iterations instead of 2) takes `passesOwnWorld`.
    // Defaults: retail's 2 and 12 position iterations a frame, spread over our ~2 substeps.
    uint32_t passes = 2;
    uint32_t passesOwnWorld = 6;
    // Retail's carry (wowdev PHYS): the dynamic bodies hanging off a parent body (attachment 0x8000) are moved rigidly with
    // it and keep their velocities - a running, turning character takes his cape along instead of dragging it through the
    // air. Off: they stay in the world and only the joints pull them (our behaviour until 2026-12-02).
    bool carry = true;
    // Retail's followFactor: a following body jumps that share of its way at once and sweeps the rest across the frame
    // (fast motion jumps it all). Off: it sweeps all of its way.
    bool follow = true;
    // Retail's motor torque cap (maxMotorTorque): a joint's motor pulls back to the pose (and damps) with at most the file's
    // torque. Off: it pulls with its full spring, however heavy the body (our behaviour until 2026-12-02).
    bool motorCap = true;
    bool selfCollision = true;      // a model's bodies against each other, except a joint's two (as retail)
    // Units (players and creatures) as capsules pushing the bodies of models not attached to anything: 0 off, 1 retail's
    // (models of PHYT 0 / 1 only: the lamps), 2 every loose model (the mops and scrolls too). A unit's own model never.
    uint32_t unitsPush = 1;
    // Friction against units (grazing): a body brushed past is dragged a little along the unit's move, by its shape's
    // friction (our addition; within the unit-speed cap).
    bool unitFriction = true;
    // Dynamic bodies against the world's triangles (terrain, WMOs, other models' collision meshes), as the player collides:
    // pushed out along the surface's normal, no bounce, sliding held back by the shape's friction. A contact already there
    // at rest (a model placed into a wall) is allowed its depth, not pushed out.
    bool floors = true;
    float pushOut = 1.0f;           // yd/s: the most speed a contact may give a body (the rest of its push only moves it)
    // The safety net: a joint stretched further than this (yd) while the world pushed snaps its model's bodies to the pose.
    float gapLimit = 0.15f;
    // Sleeping: a model whose dynamic bodies stayed within `stillDistance` yd of where they were for `stillFrames` frames,
    // its anchors not moving - at rest, or stuck against a floor that keeps pushing it back - stops until an anchor moves,
    // the wind changes, a kick comes or the controls change.
    // Off by default (2026-12-02): it was for bodies stuck against the old floor rays, and it put gently swaying lamps
    // to sleep (their sway stays within stillDistance; the wind's change rarely wakes them).
    bool sleeping = false;
    uint32_t stillFrames = 10;
    float stillDistance = 0.02f;
    // A kick: the dynamic bodies of `kickModel` get `kickSpeed` yd/s sideways once (kickCount changes).
    const CM2Model* kickModel = nullptr;
    uint32_t kickCount = 0;
    float kickSpeed = 2.0f;
};
Controls& Control();

// What one model's simulation did in its last frame (for the panel).
struct Stats {
    uint32_t substeps = 0;
    uint32_t resets = 0;
    uint32_t unsupportedJoints = 0;
    uint32_t passes = 0;            // per substep
    uint32_t parents = 0;           // bodies others hang off (attachment 0x8000, or the default for files without one)
    uint32_t carried = 0;           // dynamic bodies hanging off a parent: carried with it, written to their bones
    uint32_t unwritten = 0;         // dynamic bodies simulated but not written back (no parent names them, or bone without 0x400)
    bool defaultParent = false;     // the file names no parent: the first following body is it (retail's rule)
    int32_t root = -1;              // the ragdoll root (0x4000) carrying every carried body by its motion; -1: none
    uint32_t worldTriangles = 0;    // the world's triangles held around the model
    uint32_t gathers = 0;           // times they were gathered
    uint32_t forgiven = 0;          // body-triangle contacts already there at rest, allowed their depth
    uint32_t gapResets = 0;         // times a joint stretched past the gap limit while the world pushed, and snapped back
    float maxSpeed = 0.0f;          // yd/s, the fastest dynamic body
    bool asleep = false;
    uint32_t sleeps = 0;            // times it fell asleep
    bool outOfRange = false;        // past Controls::range from the camera: not simulated, the bones animated
    uint32_t unitsNear = 0;         // unit capsules near its bodies this frame (0 when units don't push it)
    uint32_t unitHits = 0;          // body-unit contacts this frame (over every substep and pass)
    uint32_t pushedBones = 0;       // a vegetation phantom (PHYT 2): bones pushed out of their pose now
};
bool StatsOf(const CM2Model* model, Stats& out);

// The world's collision triangles around a model: terrain, WMOs and other models' collision meshes - the player's own
// collision query (World::GetFacets, flags 0x100111), the model's own mesh left out. The world's queries aren't for the
// animate threads, so the simulation asks for a box (wanted) and the main thread gathers it before the next bone update
// (SXC::PhysicsWorld::GatherWorld, from CM2Scene's animate). Kept until a body leaves the box: a doodad gathers once.
struct WorldTriangle {
    float v[9];                     // world space
    float n[3];                     // the plane's unit normal, out of the solid
};
struct WorldQuery {
    bool wanted = false;            // set by the simulation with the box
    float lo[3] = {}, hi[3] = {};   // world space
    bool ready = false;             // set by the main thread: `triangles` hold the box asked for
    std::vector<WorldTriangle> triangles;
};
// Null without a simulation.
WorldQuery* WorldQueryOf(CM2Model* model);

// The units around the camera as capsules (retail: a capsule per unit, moving at the unit's velocity), gathered by the
// main thread each frame before the bone updates (SXC::PhysicsWorld::GatherWorld). World space.
struct UnitCapsule {
    float at[3];                    // the unit's feet
    float velocity[3];              // yd/s, from its move since last frame
    float radius, height;           // its current display's collision box at its current scale
    const CM2Model* model;          // its own model (never pushed by itself)
};
std::vector<UnitCapsule>& Units();
// For the panel: the world's triangles near the model's simulated bodies this frame (world space, 9 floats each), and
// for each whether a body touched it at rest (allowed its depth). False without a simulation.
bool WorldTrianglesOf(const CM2Model* model, std::vector<float>& corners, std::vector<uint8_t>& allowed);

// The end of AnimateMT's bone walk (the model's CM2Shared has physics).
void Simulate(CM2Model* model);
// ~CM2Model.
void Release(CM2Model* model);

}

#endif
