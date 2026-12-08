#ifndef WOW_SOURCE_MAGIC_MAGICCLIENT_MASTERCRAFT_H
#define WOW_SOURCE_MAGIC_MAGICCLIENT_MASTERCRAFT_H

#include <cstdint>
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"

// Not in the original: FlashWOW's Mechagnome racial Mastercraft (spell 901117, mod-retail-racials). "You function as
// a personal Blacksmithing Anvil, Cooking Fire, and Mining Forge. In addition, your limbs include every profession
// tool." A player who knows it needs no tool (Totem items or TotemCategory) for a profession or secondary skill's
// spell, except Enchanting's (as on Retail); the server (Mechagnome.cpp, through the core's CanIgnoreTotem hook)
// agrees. The anvil, forge and cooking fire are only checked by the server, so they need nothing here. Mastercraft is a
// passive, and the server doesn't send passive auras to the client, so this goes by the spellbook instead.
constexpr int32_t kMastercraftSpellId = 901117;

// SkillLineCategory: professions (Mining, Herbalism, Skinning and the crafts) and secondary skills (Cooking, First
// Aid, Fishing).
constexpr int32_t kSkillCategoryProfession = 11;
constexpr int32_t kSkillCategorySecondary = 9;
constexpr int32_t kSkillLineEnchanting = 333;

inline bool Mastercraft_IgnoresTools(CGUnit_C* unit, int32_t spellId) {
    if (!unit || !unit->IsSpellKnown(kMastercraftSpellId)) {
        return false;
    }

    for (int32_t i = 0; i < g_skillLineAbilityDB.m_numRecords; i++) {
        SkillLineAbilityRec* ability = &g_skillLineAbilityDB.m_records[i];

        if (ability->m_spell != spellId || ability->m_skillLine == kSkillLineEnchanting) {
            continue;
        }

        SkillLineRec* line = g_skillLineDB.GetRecord(ability->m_skillLine);

        if (line && (line->m_categoryID == kSkillCategoryProfession || line->m_categoryID == kSkillCategorySecondary)) {
            return true;
        }
    }

    return false;
}

#endif
