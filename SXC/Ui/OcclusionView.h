#pragma once

#include <cstdint>
#include <vector>
#include "Engine/Source/Tempest/C3Vector.h"

// What 3.3.5's occlusion did this frame, recorded for the Ray panel's Occlusion section (kb: modern-wmos): the edges
// that fed the clip buffer (each terrain chunk's far edge rows, the occluder lines: antiportals' top edges and the world
// occluders) in world space, whether a segment raised the buffer, and what the buffer then culled. Recording only while
// the view is on (CWorldOcclusion asks Recording()).
namespace SXC::OcclusionView {
    enum Kind : uint8_t { kTerrain = 0, kTerrainHoles = 1, kOccluder = 2 };

    struct Segment {
        C3Vector a, b;
        Kind kind;
        bool raised;   // set a column's height (it hides what's behind)
    };

    struct Culled {
        C3Vector centre;
        float radius;   // a sphere's; a box's half diagonal
        bool box;
    };

    bool Recording();
    void SetRecording(bool on);
    void BeginFrame();
    void AddSegment(const C3Vector& a, const C3Vector& b, Kind kind, bool raised);
    void AddCulled(const C3Vector& centre, float radius, bool box);

    // The last finished frame's.
    const std::vector<Segment>& Segments();
    const std::vector<Culled>& CulledThings();

    // The portal fills (CWorldScene::RenderPortalList): fog-coloured screen areas written with depth after the terrain
    // and WMOs, before the sky, units, M2s and liquids. Exterior: the inverse of the portals the outside is seen through
    // (the screen outside them); interior: portals into rooms seen from outside. A rect on the screen, 0..1, y up.
    struct Fill {
        float minX, minY, maxX, maxY;
        bool exterior;
    };

    void AddFill(const Fill& fill);
    const std::vector<Fill>& Fills();

    // Your character's (the camera target's) culling this frame: not tested (linked to nothing visited), drawn from the
    // terrain's list, culled by the frustum / an occlusion volume / the clip buffer, drawn or culled by a WMO group's
    // portal frustums.
    enum Verdict : uint8_t { kNotTested = 0, kDrawn, kFrustum, kVolume, kBuffer, kGroupDrawn, kGroupCulled };
    void TracePlayer(Verdict verdict);
    Verdict PlayerVerdict();

    // Debug: skip the fills, recorded or not (the Ray panel's "skip portal fills").
    bool SkipFills();
    void SetSkipFills(bool skip);
}
