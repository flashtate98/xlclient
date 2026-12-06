#pragma once

class CM2Model;
class CM2Scene;

// The world side of model physics (kb: item-physics): the world's collision triangles around each simulated model, gathered
// through the client's collision query (terrain, WMOs, M2 collision meshes: the player's own) on the main thread, since the
// bone update that runs the simulation is split over two threads and the world's queries aren't for them.
namespace SXC::PhysicsWorld {
    // CM2Scene's animate, before the bone update: every model's pending world query (M2Physics::WorldQueryOf) gathered.
    void GatherWorld(CM2Scene* scene);

    // The model whose world is being gathered: the doodads' facet query (CMap::GetDoodadDefFacets) and the scene's hit test
    // (CM2Scene::SphereTestModels) skip it, so a body never collides with its own model's frozen rest pose. Null otherwise.
    const CM2Model* IgnoredModel();
}
