#pragma once

// The Spawn panel (Client module, kb: tools-overlay): a WMO by path or FileDataID put into the world at the
// character's position and facing, as a game object's WMO is (CWorld::ObjectCreate, snapped into the terrain's
// chunks), and taken out again. For looking at a WMO without finding a placement of it (the retail shaders,
// placements that don't show). Nothing is saved: spawned WMOs live until removed, or until the map unloads.
namespace SXC::SpawnTool {
    void DrawPanel(void* user);

    // Removes every spawned WMO (CWorld::ObjectDestroy: its root's reference given back). Before the map unloads
    // (World::UnloadMap) and the world goes (CWorld::Destroy): a root still referenced stayed in CMapObj::mapObjHash
    // past the heap's end and the client crashed on exit (Seyri, 2026-11-21).
    void ReleaseAll();
}
