#pragma once

// The Physics panel (Models module, kb: item-physics): the models with physics near you (M2Physics, read per model by
// CM2Shared::SxcLoadPhysics), their bodies, shapes and joints drawn over the world, and a selected model's records as
// tables. Animated bodies (moved by their bone's animation) blue, dynamic ones orange; a joint's two anchors joined by a
// line, red where they lie apart. For checking the reader against the model, and later for watching the solver.
namespace SXC::PhysicsView {
    void DrawPanel(void* user);
}
