#pragma once

#include <cstdint>

class C3Vector;
class CM2Model;

// Where a model is, for the curves' inputs (kb: particle-editor, Next 1): inside a WMO interior or not, and the liquid
// it is in - the way the client decides it for units (CMap::UpdateEntity): inside an interior group only that group's
// own liquid; elsewhere an exterior group's own liquid where the point is below its surface, else the terrain's. The
// model's world object is the root of its attach chain (held items and spell models reach their creature) when that
// is a placed doodad, a game object or a unit; other models (a free spell missile) are asked about at their spot.
// Stock's own doodad check (CMapDoodadDef::SelectUnderwater) asks only the doodad's WMO groups - a lighting shortcut
// that leaves sunken ships dry; we apply the unit rule to doodads too.
namespace SXC::Conditions {
    // Map.dbc's Underwater Map (Flags 0x4000): exterior counts as this deep (Seyri: deep sea; curves cap depth anyway).
    constexpr float kUnderwaterMapDepth = 3000.0f;

    struct Place {
        bool object = false;        // a world object answered (else the spot was asked)
        bool interior = false;      // in a WMO interior group
        bool underwaterMap = false; // Map.dbc's Underwater Map, and not interior
        bool liquid = false;
        float surface = 0.0f;       // the liquid's surface (world z)
        int32_t category = -1;      // LiquidType.dbc's Type: 0 fresh water, 1 ocean, 2 magma, 3 slime; -1 none
        uint32_t liquidType = 0;    // LiquidType.dbc ID (0 on the underwater map)
    };

    // The place of a model (cached per model for a quarter second; `at` is the spot for a model without a world
    // object). Main thread.
    const Place& PlaceOf(const CM2Model* model, const C3Vector& at);

    // Yards below the liquid's surface at height z: 0 above it or with no liquid.
    float DepthOf(const Place& place, float z);
}
