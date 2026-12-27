#pragma once

#include <cstdint>

class C3Vector;
class SpellVisualKitModelAttachRec;

// FlashWOW: retail's spell effects that lie on the ground (Thunder Blast's cracks). Retail's SpellVisualKitModelAttach has
// a Flags column 3.3.5's lacks; an attachment with 0x20 (and attachment -1, in the world) is placed on the floor under the
// unit and lies along its slope [believed: 0x20's meaning read from retail's use of it, 10,784 attachments, mostly in the
// world, Thunder Blast's crack model among them]. 3.3.5 places such an effect at the unit's exact position: in the air
// mid-jump, flat into a slope.
//
// The flags come from a client-only table beside the stock one, DBFilesClient\SpellVisualKitModelAttachFlags.dbc (WDBC,
// two columns: the SpellVisualKitModelAttach row's ID, retail's Flags). No file or no row: the stock placement.
namespace SXC::GroundEffects {
    constexpr uint32_t kOnGround = 0x20;

    // [Spells] GroundEffects (on by default): the placement below is used.
    bool Enabled();
    // The attachment's retail flags (0 without a row).
    uint32_t AttachFlags(uint32_t attachId);
    // Whether an attachment is placed on the ground (Enabled and kOnGround).
    bool OnGround(const SpellVisualKitModelAttachRec* attach);
    // Moves a world position onto the floor under it (terrain, buildings, doodads; from just above it, up to 50 yd down).
    // False when there is no floor: the position stays as it was.
    bool Place(C3Vector& position);
    // How far above and below a ground effect's flat batch its projection reaches (CM2SceneRender::DrawBatchProj), for a
    // batch `halfWidth` across from its centre: as far as ground 45 degrees steep would rise or fall at its edge, 2-12 yd.
    float ProjectionReach(float halfWidth);
}
