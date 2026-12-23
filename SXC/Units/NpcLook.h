#pragma once

#include <cstdint>
#include <vector>

// SXC: how NPCs with a CreatureDisplayInfoExtra row look (kb: npc-outfits).
//
// The stock client draws such an NPC's body with one baked texture (Textures\BakedNpcTextures\<BakeName>)
// and builds no character at all when the row has no BakeName. With baked textures ignored, the NPC is
// composited like a player instead: skin, face, hair and facial hair from the row, the item textures
// on top. Off by default (the stock look).
namespace SXC::Units {
    // [Units] IgnoreBakedNpcTextures. Read when a unit's look is built: NPCs already in view keep
    // theirs until they're rebuilt (out of range and back, a relog).
    bool IgnoreBakedNpcTextures();

    // [Units] RetailNpcModels. NPCs whose CreatureDisplayInfoExtra row has a line in NpcCustomization.dbc are
    // drawn with the Retail body and the Retail customization choices that line names, composed like a
    // player's (RetailCharacter), instead of their 3.3.5 model and baked texture. On by default; read once per session.
    bool RetailNpcModels();

    // A line of NpcCustomization.dbc (client only): the Retail look of a CreatureDisplayInfoExtra row, from
    // Retail's CreatureDisplayInfoOption. Columns: Extra ID, ChrModel ID, choice count, the choice IDs.
    struct RetailNpcLook {
        uint32_t chrModel = 0;
        std::vector<uint32_t> choices;     // ChrCustomizationChoice IDs
    };

    // The Retail look of an Extra row, or null when RetailNpcModels is off or the table has no line for it.
    const RetailNpcLook* RetailNpcLookFor(uint32_t extraId);
}
