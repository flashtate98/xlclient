#include "CharacterCreation.h"
#include <cstdint>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Frame/CScriptObject.h"
#include "Engine/Source/Frame/CSimpleModel.h"
#include "Engine/Source/FrameScript/FrameScript.h"
#include "Engine/Source/FrameScript/FrameScript_Object.h"
#include "Engine/Source/lua-5.1/src/lauxlib.h"
#include "Engine/Source/lua-5.1/src/lua.h"
#include "Engine/Source/Storm/H/storm.h"
#include "WoW/Common/ComponentCore/CharacterComponent.h"
#if defined(WOWDECOMP_RETAIL_MODELS)
#include "WoW/Common/ComponentCore/RetailCharacter.h"
#include "Engine/Source/Retail/Appearance.h"
#include <string>
#include "WoW/Source/Object/ObjectClient/AlteredForm.h"
#include "Engine/Source/ConsoleBase/IConsole.h"
#include "WoW/Source/Glue/CGlueLoading.h"
#include <cstdlib>
#include <vector>
#endif
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/ChrClassesRec.h"
#include "WoW/Source/DB/Rec/ChrRacesRec.h"
#include "WoW/Source/DB/Rec/FactionGroupRec.h"
#include "WoW/Source/DB/Rec/FactionTemplateRec.h"
#include "WoW/Source/Glue/CharacterSelection.h"
#include "WoW/Source/Glue/CSimpleModelFFX.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/Ui/BarberShop.h"
#include "WoW/Source/Ui/LFGInfo.h"
#include "WoW/Source/WowSvcs/WowSvcsClient/ClientServices.h"
#include "WoW/Source/WowSvcs/WowSvcsClient/Types.h"


// VERIFY: a2e71192 auto
// OFFSET: 0x004E05B0
static int32_t Script_SetCharCustomizeFrame(lua_State* L) {
    if (!lua_isstring(L, 1)) {
        luaL_error(L, "Usage: SetCharCustomizeFrame(\"frameName\")");
        return 0;
    }

    CSimpleModelFFX* frame = static_cast<CSimpleModelFFX*>(CScriptObject::GetScriptObjectByName(lua_tolstring(L, 1, nullptr), CSimpleModel::GetObjectType()));

    if (frame) {
        CCharacterCreation::m_charCustomizeFrame = frame;
    }

    return 0;
}

// VERIFY: 3c9ef8ef manual
// OFFSET: 0x004DFA70
static int32_t Script_IsRaceClassRestricted(lua_State* L) {
    if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
        luaL_error(L, "Usage: Script_IsRaceClassRestricted(raceID, classID)");
        return 0;
    }

    int32_t raceID = static_cast<int32_t>(lua_tonumber(L, 1));
    int32_t classID = static_cast<int32_t>(lua_tonumber(L, 2));
    bool restricted;

    switch (raceID) {
        case 1: {
            restricted = (CCharacterSelection::s_raceRestrictions[0] & (1 << classID)) != 0;
            break;
        }

        case 2: {
            restricted = (CCharacterSelection::s_raceRestrictions[5] & (1 << classID)) != 0;
            break;
        }

        case 3: {
            restricted = (CCharacterSelection::s_raceRestrictions[1] & (1 << classID)) != 0;
            break;
        }

        case 4: {
            restricted = (CCharacterSelection::s_raceRestrictions[3] & (1 << classID)) != 0;
            break;
        }

        case 5: {
            restricted = (CCharacterSelection::s_raceRestrictions[8] & (1 << classID)) != 0;
            break;
        }

        case 6: {
            restricted = (CCharacterSelection::s_raceRestrictions[7] & (1 << classID)) != 0;
            break;
        }

        case 7: {
            restricted = (CCharacterSelection::s_raceRestrictions[2] & (1 << classID)) != 0;
            break;
        }

        case 8: {
            restricted = (CCharacterSelection::s_raceRestrictions[6] & (1 << classID)) != 0;
            break;
        }

        case 10: {
            restricted = (CCharacterSelection::s_raceRestrictions[9] & (1 << classID)) != 0;
            break;
        }

        case 11: {
            restricted = (CCharacterSelection::s_raceRestrictions[4] & (1 << classID)) != 0;
            break;
        }

        default: {
            restricted = false;

            // The restriction bits only exist for the stock races. A race added through ChrRaces
            // is not restricted here (the server still decides); only IDs ChrRaces lacks error.
            if (!g_chrRacesDB.GetRecord(raceID)) {
                luaL_error(L, "Script_IsRaceClassRestricted: unsupported race ID(%d)", raceID);
            }

            break;
        }
    }

    lua_pushnumber(L, restricted);
    return 1;
}

// VERIFY: 8e30f704 auto
// OFFSET: 0x004DFC90
static int32_t Script_UpdateCustomizationScene(lua_State* L) {
    CCharacterCreation::m_character->RenderPrep(0);
    return 0;
}

// VERIFY: 262c3be3 manual
// OFFSET: 0x004DFCA0
static int32_t Script_GetRandomName(lua_State* L) {
    char name[16];
    uint32_t length;

    do {
        CCharacterCreation::m_nameGen.GenerateName(name, 14);
        length = SStrLen(name);
    } while (length && (ClientServices::CharacterValidateName(name) != CHAR_NAME_SUCCESS || length < 4 || length > 10));

    lua_pushstring(L, name);
    return 1;
}

// VERIFY: d0094aee auto
// OFFSET: 0x004E0620
static int32_t Script_SetCharCustomizeBackground(lua_State* L) {
    if (!lua_isstring(L, 1)) {
        luaL_error(L, "Usage: SetCharCustomizeBackground(\"filename\")");
        return 0;
    }

    CCharacterCreation::SetCharCustomizeModel(lua_tolstring(L, 1, nullptr));
    return 0;
}

// VERIFY: 63616981 auto
// OFFSET: 0x004E0670
static int32_t Script_GetNameForRace(lua_State* L) {
    ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(CCharacterCreation::m_character->m_data.m_preferences.m_raceID);
    const char* name = CGUnit_C::GetDisplayRaceNameFromRecord(raceRec, CCharacterCreation::m_character->m_data.m_preferences.m_sexID, nullptr);

    if (raceRec && name) {
        lua_pushstring(L, name);
        lua_pushstring(L, raceRec->m_clientFileString);
        return 2;
    }

    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

// VERIFY: d4e5d7f0 manual
// OFFSET: 0x004E06F0
static int32_t Script_GetFactionForRace(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: GetFactionForRace(index)");
        return 0;
    }

    uint32_t index = static_cast<int32_t>(lua_tonumber(L, 1)) - 1;
    int32_t raceID = index < CCharacterCreation::m_races.Count() ? CCharacterCreation::m_races.m_data[index] : 0;
    ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(raceID);

    if (raceRec) {
        FactionTemplateRec* factionTemplate = g_factionTemplateDB.GetRecord(raceRec->m_factionID);

        if (factionTemplate) {
            for (int32_t i = 0; i < g_factionGroupDB.m_numRecords; i++) {
                FactionGroupRec* group = i >= 0 && i < g_factionGroupDB.m_numRecords ? &g_factionGroupDB.m_records[i] : nullptr;

                if (group && group->m_maskID && ((1 << group->m_maskID) & factionTemplate->m_factionGroup)) {
                    lua_pushstring(L, group->m_name);
                    lua_pushstring(L, group->m_internalName);
                    return 2;
                }
            }
        }
    }

    lua_pushnil(L);
    lua_pushnil(L);
    return 2;
}

// VERIFY: 3d7dbaad manual
// OFFSET: 0x004E0830
static int32_t Script_GetAvailableClasses(lua_State* L) {
    int32_t count = g_chrClassesDB.m_numRecords;

    for (int32_t i = 0; i < count; i++) {
        ChrClassesRec* classRec = i >= 0 && i < g_chrClassesDB.m_numRecords ? &g_chrClassesDB.m_records[i] : nullptr;
        const char* name = CGUnit_C::GetDisplayClassNameFromRecord(classRec, CCharacterCreation::m_character->m_data.m_preferences.m_sexID, nullptr);
        bool available = ClientServices::Connection()->m_accountExpansion >= classRec->m_requiredExpansion;

        if (name) {
            lua_pushstring(L, name);
            lua_pushstring(L, classRec->m_filename);
            lua_pushnumber(L, available);
        } else {
            lua_pushnil(L);
            lua_pushnil(L);
            lua_pushnil(L);
        }
    }

    return 3 * count;
}

// VERIFY: 3d392030 auto
// OFFSET: 0x004E0900
int32_t Script_GetHairCustomization(lua_State* L) {
    int32_t raceID = CCharacterCreation::m_raceIndex < CCharacterCreation::m_races.Count() ? CCharacterCreation::m_races.m_data[CCharacterCreation::m_raceIndex] : 0;
    ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(raceID);

    if (raceRec) {
        lua_pushstring(L, raceRec->m_hairCustomization);
        return 1;
    }

    lua_pushstring(L, "NORMAL");
    return 1;
}

// VERIFY: 485ac57c auto
// OFFSET: 0x004E0970
int32_t Script_GetFacialHairCustomization(lua_State* L) {
    int32_t raceID = CCharacterCreation::m_raceIndex < CCharacterCreation::m_races.Count() ? CCharacterCreation::m_races.m_data[CCharacterCreation::m_raceIndex] : 0;
    ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(raceID);

    if (raceRec) {
        lua_pushstring(L, raceRec->m_facialHairCustomization[CCharacterCreation::m_character->m_data.m_preferences.m_sexID]);
        return 1;
    }

    lua_pushstring(L, "NORMAL");
    return 1;
}

// VERIFY: 611d2416 auto
// OFFSET: 0x004E09F0
static int32_t Script_GetSelectedRace(lua_State* L) {
    lua_pushnumber(L, CCharacterCreation::m_raceIndex + 1);
    return 1;
}

// VERIFY: 72ee83a9 auto
// OFFSET: 0x004E0A30
static int32_t Script_GetSelectedSex(lua_State* L) {
    lua_pushnumber(L, g_scriptSexIndex[CCharacterCreation::m_character->m_data.m_preferences.m_sexID]);
    return 1;
}

// VERIFY: 0cf46c80 manual
// OFFSET: 0x004E0A60
static int32_t Script_GetSelectedClass(lua_State* L) {
    int32_t classID = CCharacterCreation::m_selectedClassID;
    ChrClassesRec* classRec = g_chrClassesDB.GetRecord(classID);

    if (!classRec) {
        return 0;
    }

    lua_pushstring(L, CGUnit_C::GetDisplayClassNameFromRecord(classRec, CCharacterCreation::m_character->m_data.m_preferences.m_sexID, nullptr));
    lua_pushstring(L, classRec->m_filename);

    int32_t index = 0;

    for (int32_t i = 0; i < g_chrClassesDB.m_numRecords; i++) {
        ChrClassesRec* rec = i >= 0 && i < g_chrClassesDB.m_numRecords ? &g_chrClassesDB.m_records[i] : nullptr;

        if (rec->m_id == classID) {
            index = i;
        }
    }

    lua_pushnumber(L, index + 1);

    uint8_t roles = CGLookingForGroup::GetClassRoles(CCharacterCreation::m_selectedClassID);
    lua_pushboolean(L, roles & 0x2);
    lua_pushboolean(L, roles & 0x4);
    lua_pushboolean(L, roles & 0x8);
    return 6;
}

// VERIFY: 8c236267 manual
// OFFSET: 0x004E0B50
static int32_t Script_CycleCharCustomization(lua_State* L) {
    if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
        luaL_error(L, "Usage: CycleCharCustomization(index, delta)");
        return 0;
    }

    CHAR_CUSTOMIZATION_TYPE type = static_cast<CHAR_CUSTOMIZATION_TYPE>(static_cast<int32_t>(lua_tonumber(L, 1)) - 1);
    int32_t delta = static_cast<int32_t>(lua_tonumber(L, 2));
    CCharacterCreation::CycleCharCustomization(type, delta);
    return 0;
}

// VERIFY: e5380494 auto
// OFFSET: 0x004E0BE0
static int32_t Script_GetCharacterCreateFacing(lua_State* L) {
    lua_pushnumber(L, CCharacterCreation::m_charFacing * 57.29578f);
    return 1;
}

// VERIFY: 2d8b49e6 auto
// OFFSET: 0x004E0C10
static int32_t Script_SetCharacterCreateFacing(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: SetCharacterCreateFacing(degrees)");
        return 0;
    }

    CCharacterCreation::SetCharacterFacing(lua_tonumber(L, 1) * 0.017453292f);
    return 1;
}

// VERIFY: 8699a7d2 auto
// OFFSET: 0x004E0C60
static int32_t Script_CreateCharacter(lua_State* L) {
    if (lua_isstring(L, 1)) {
        lua_tolstring(L, 1, nullptr);
    }

    CCharacterCreation::CreateCharacter(lua_tolstring(L, 1, nullptr));
    return 0;
}

// VERIFY: 0866ae33 auto
// OFFSET: 0x004E0CA0
static int32_t Script_PaidChange_GetCurrentRaceIndex(lua_State* L) {
    lua_pushnumber(L, CCharacterCreation::GetExistingRaceIndex() + 1);
    return 1;
}

// VERIFY: 6c0afe43 auto
// OFFSET: 0x004E0CD0
static int32_t Script_PaidChange_GetCurrentClassIndex(lua_State* L) {
    lua_pushnumber(L, CCharacterCreation::GetExistingClassIndex() + 1);
    return 1;
}

// VERIFY: c7dacc88 manual
// OFFSET: 0x004E0D00
static int32_t Script_IsRaceClassValid(lua_State* L) {
    if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
        luaL_error(L, "Usage: IsRaceClassValid(raceIndex, classIndex)");
        return 0;
    }

    uint32_t raceIndex = static_cast<uint32_t>(lua_tointeger(L, 1) - 1);
    int32_t classIndex = static_cast<int32_t>(lua_tointeger(L, 2) - 1);
    ChrClassesRec* classRec = classIndex >= 0 && classIndex < g_chrClassesDB.m_numRecords ? &g_chrClassesDB.m_records[classIndex] : nullptr;

    if (!classRec) {
        return 0;
    }

    int32_t classID = classRec->m_id;
    int32_t raceID = raceIndex < CCharacterCreation::m_races.Count() ? CCharacterCreation::m_races.m_data[raceIndex] : 0;

    if (IsRaceClassValid(raceID, classID)) {
        lua_pushnumber(L, 1.0);
    } else {
        lua_pushnil(L);
    }

    return 1;
}

// VERIFY: e8f619c7 auto
// OFFSET: 0x004E0DD0
static int32_t Script_GetCreateBackgroundModel(lua_State* L) {
    if (SFile::IsTrial()) {
        lua_pushstring(L, "CharacterSelect");
        return 1;
    }

    if (CCharacterCreation::m_selectedClassID == 6) {
        ChrClassesRec* classRec = g_chrClassesDB.GetRecord(6);

        if (classRec) {
            lua_pushstring(L, classRec->m_filename);
            return 1;
        }
    } else {
        uint32_t raceID = CCharacterCreation::m_character->m_data.m_preferences.m_raceID;

        if (raceID == 7) {
            raceID = 3;
        } else if (raceID == 8) {
            raceID = 2;
        }

        ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(raceID);

        if (raceRec) {
            lua_pushstring(L, raceRec->m_clientFileString);
            return 1;
        }
    }

    lua_pushstring(L, "");
    return 1;
}

// VERIFY: 2c992d0a auto
// OFFSET: 0x004E1880
static int32_t Script_GetAvailableRaces(lua_State* L) {
    uint32_t count = CCharacterCreation::m_races.Count();
    // FlashWOW: three values each is past the 20 slots Lua guarantees a C function once there are more than six;
    // pushing past them overwrites the heap after the Lua stack.
    if (!lua_checkstack(L, static_cast<int>(count * 3 + 4))) {
        return 0;
    }

    for (uint32_t i = 0; i < count; i++) {
        lua_pushstring(L, CGUnit_C::GetDisplayRaceNameFromRecord(g_chrRacesDB.GetRecord(CCharacterCreation::m_races.m_data[i]), CCharacterCreation::m_character->m_data.m_preferences.m_sexID, nullptr));

        ChrRacesRec* raceRec = g_chrRacesDB.GetRecord(CCharacterCreation::m_races.m_data[i]);
        lua_pushstring(L, raceRec ? raceRec->m_clientFileString : nullptr);

        raceRec = g_chrRacesDB.GetRecord(CCharacterCreation::m_races.m_data[i]);
        bool available = raceRec ? ClientServices::Connection()->m_accountExpansion >= raceRec->m_requiredExpansion : false;
        lua_pushnumber(L, available);
    }

    return 3 * count;
}

// VERIFY: f1ab0bab manual
// OFFSET: 0x004E19A0
static int32_t Script_GetClassesForRace(lua_State* L) {
    uint32_t count = CCharacterCreation::m_classes.Count();
    // FlashWOW: three values each is past the 20 slots Lua guarantees a C function once there are more than six;
    // pushing past them overwrites the heap after the Lua stack.
    if (!lua_checkstack(L, static_cast<int>(count * 3 + 4))) {
        return 0;
    }

    for (uint32_t i = 0; i < count; i++) {
        ChrClassesRec* classRec = i < CCharacterCreation::m_classes.Count() ? CCharacterCreation::m_classes.m_data[i] : nullptr;
        const char* name = CGUnit_C::GetDisplayClassNameFromRecord(classRec, CCharacterCreation::m_character->m_data.m_preferences.m_sexID, nullptr);
        bool available = ClientServices::Connection()->m_accountExpansion >= classRec->m_requiredExpansion;

        if (name) {
            lua_pushstring(L, name);
            lua_pushstring(L, classRec->m_filename);
            lua_pushnumber(L, available);
        } else {
            lua_pushnil(L);
            lua_pushnil(L);
            lua_pushnil(L);
        }
    }

    return 3 * count;
}

// VERIFY: 21f49f77 auto
// OFFSET: 0x004E1A60
static int32_t Script_SetSelectedSex(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: SetSelectedSex(index)");
        return 0;
    }

    lua_Integer sex = lua_tointeger(L, 1);

    for (uint32_t i = 0; i < 3; i++) {
        if (sex == g_scriptSexIndex[i]) {
            CCharacterCreation::SetSelectedSex(i);
        }
    }

    return 0;
}

// VERIFY: 2a9ba016 manual
// OFFSET: 0x004E1AC0
static int32_t Script_SetSelectedClass(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: SetSelectedClass(index)");
        return 0;
    }

    int32_t index = static_cast<int32_t>(lua_tonumber(L, 1)) - 1;
    ChrClassesRec* classRec = index >= 0 && index < g_chrClassesDB.m_numRecords ? &g_chrClassesDB.m_records[index] : nullptr;
    CCharacterCreation::SetSelectedClass(classRec->m_id);
    return 0;
}

// VERIFY: 19e1ce07 auto
// OFFSET: 0x004E1B60
static int32_t Script_RandomizeCharCustomization(lua_State* L) {
#if defined(WOWDECOMP_RETAIL_MODELS)
    // Not in the original: the Retail rows are randomized with the stock selectors. First, so the stock randomize's
    // load (StartLoad prepares the character on the spot) builds the new look once: loading after each half built a
    // look with only the stock values changed, then the whole one (two builds per click, 0.3 s for a Dracthyr).
    if (CCharacterCreation::m_character) {
        RetailCustomizationCycle(CCharacterCreation::m_character, 0, 0, true);
    }
#endif
    CCharacterCreation::RandomizeCharCustomization();
    return 0;
}

#if defined(WOWDECOMP_RETAIL_MODELS)
// Not in the original: the Retail customization rows of the character being created (the options the
// 3.3.5 selectors do not drive). Indexes are 1-based, as in the stock customization functions.

// GetRetailCustomizationCount() -> number of rows (0 for stock bodies)
static int32_t Script_GetRetailCustomizationCount(lua_State* L) {
    std::vector<RetailCustomizationOption> options;
    if (CCharacterCreation::m_character) RetailCustomizationOptions(CCharacterCreation::m_character, options);
    lua_pushnumber(L, static_cast<double>(options.size()));
    return 1;
}

// GetRetailCustomizationInfo(index) -> name, choice (1-based), choiceCount
static int32_t Script_GetRetailCustomizationInfo(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: GetRetailCustomizationInfo(index)");
        return 0;
    }
    std::vector<RetailCustomizationOption> options;
    if (CCharacterCreation::m_character) RetailCustomizationOptions(CCharacterCreation::m_character, options);
    const int32_t index = static_cast<int32_t>(lua_tonumber(L, 1)) - 1;
    if (index < 0 || index >= static_cast<int32_t>(options.size())) {
        return 0;
    }
    lua_pushstring(L, options[index].name.c_str());
    lua_pushnumber(L, static_cast<double>(options[index].index + 1));
    lua_pushnumber(L, static_cast<double>(options[index].count));
    return 3;
}

// CycleRetailCustomization(index, delta)
static int32_t Script_CycleRetailCustomization(lua_State* L) {
    if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
        luaL_error(L, "Usage: CycleRetailCustomization(index, delta)");
        return 0;
    }
    const int32_t index = static_cast<int32_t>(lua_tonumber(L, 1)) - 1;
    const int32_t delta = static_cast<int32_t>(lua_tonumber(L, 2));
    if (CCharacterCreation::m_character && index >= 0 && delta &&
        RetailCustomizationCycle(CCharacterCreation::m_character, static_cast<uint32_t>(index), delta)) {
        CGlueLoading::StartLoad(CCharacterCreation::m_character, 1);
    }
    return 0;
}

// FlashWOW Two Forms, Cataclysm's names. HasAlteredForm() -> whether the selected race has a second form;
// IsViewingAlteredForm() -> whether it is shown; SetViewingAlteredForm(bool) shows it or the race's own form.
// GetAlteredFormNames() -> the own form's and the altered form's names, for the selected sex.
static int32_t Script_HasAlteredForm(lua_State* L) {
    lua_pushboolean(L, CharacterCreationHasAlteredForm());
    return 1;
}

static int32_t Script_IsViewingAlteredForm(lua_State* L) {
    lua_pushboolean(L, CharacterCreationViewingAlteredForm());
    return 1;
}

static int32_t Script_SetViewingAlteredForm(lua_State* L) {
    CharacterCreationSetViewingAlteredForm(lua_toboolean(L, 1) != 0);
    return 0;
}

static int32_t Script_GetAlteredFormNames(lua_State* L) {
    const int32_t race = CCharacterCreation::m_raceIndex < CCharacterCreation::m_races.Count() ? CCharacterCreation::m_races.m_data[CCharacterCreation::m_raceIndex] : 0;
    const ChrRacesRec* own = g_chrRacesDB.GetRecord(race);
    const ChrRacesRec* altered = g_chrRacesDB.GetRecord(AlteredFormRace(race));

    if (!own || !altered || !CCharacterCreation::m_character) {
        return 0;
    }

    const int32_t sex = CCharacterCreation::m_character->m_data.m_preferences.m_sexID;
    lua_pushstring(L, CGUnit_C::GetDisplayRaceNameFromRecord(own, sex, nullptr));
    lua_pushstring(L, CGUnit_C::GetDisplayRaceNameFromRecord(altered, sex, nullptr));
    return 2;
}

// FlashWOW "show clothing" toggle: IsCharacterClothingHidden() -> bool; SetCharacterClothingHidden(bool).
static int32_t Script_IsCharacterClothingHidden(lua_State* L) {
    lua_pushboolean(L, CharacterCreationClothingHidden());
    return 1;
}

static int32_t Script_SetCharacterClothingHidden(lua_State* L) {
    CharacterCreationSetClothingHidden(lua_toboolean(L, 1) != 0);
    return 0;
}

// FlashWOW create screen zoom: GetCharacterCreateZoom() -> 0..1; SetCharacterCreateZoom(value [, instant]);
// ZoomCharacterCreateCamera(steps) moves by steps tenths (the mouse wheel's delta).
static int32_t Script_GetCharacterCreateZoom(lua_State* L) {
    lua_pushnumber(L, CharacterCreationZoom());
    return 1;
}

// FlashWOW: GetCharacterCreateCustomizeScale() -> Retail's character-screen size for the race and sex shown
// (ChrModel.CustomizeScale; 1 without a Retail body), for scenes every race shares.
static int32_t Script_GetCharacterCreateCustomizeScale(lua_State* L) {
    const CCharacterComponent* character = CCharacterCreation::m_character;
    lua_pushnumber(L, character ? RetailCustomizeScale(character->m_data.m_preferences.m_raceID, character->m_data.m_preferences.m_sexID) : 1.0);
    return 1;
}

static int32_t Script_SetCharacterCreateZoom(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: SetCharacterCreateZoom(zoom [, instant])");
        return 0;
    }
    CharacterCreationSetZoom(static_cast<float>(lua_tonumber(L, 1)), lua_toboolean(L, 2) != 0);
    return 0;
}

// SetCharacterCreateZoomTuning(up, right [, minDistance [, frame [, size]]]): the shown race's zoom nudge, in shares of
// its height; the closest the camera may come (yards); the share of its height the close-up frames (0: the client's);
// how big it stands before any zoom, as a multiple of the scene's framing (FlashWOW; 0 or 1: as the scene shows it).
static int32_t Script_SetCharacterCreateZoomTuning(lua_State* L) {
    CharacterCreationSetZoomTuning(static_cast<float>(lua_tonumber(L, 1)), static_cast<float>(lua_tonumber(L, 2)),
        static_cast<float>(lua_tonumber(L, 3)), static_cast<float>(lua_tonumber(L, 4)), static_cast<float>(lua_tonumber(L, 5)));
    return 0;
}

// SetCharacterCreatePreviewGear(itemID, itemID, ...): the class gear preview; no arguments for the starting outfit.
static int32_t Script_SetCharacterCreatePreviewGear(lua_State* L) {
    std::vector<int32_t> items;
    for (int32_t i = 1; i <= lua_gettop(L); ++i) {
        if (lua_isnumber(L, i)) items.push_back(static_cast<int32_t>(lua_tonumber(L, i)));
    }
    CharacterCreationSetPreviewGear(items);
    return 0;
}

// SetCharacterCreateFormSpacing(x, y): Two Forms side by side; where the other form stands, from the edited one.
static int32_t Script_SetCharacterCreateFormSpacing(lua_State* L) {
    CharacterCreationSetFormSpacing(static_cast<float>(lua_tonumber(L, 1)), static_cast<float>(lua_tonumber(L, 2)));
    return 0;
}

static int32_t Script_ZoomCharacterCreateCamera(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: ZoomCharacterCreateCamera(steps)");
        return 0;
    }
    CharacterCreationSetZoom(CharacterCreationZoom() + static_cast<float>(lua_tonumber(L, 1)) * 0.1f, false);
    return 0;
}

// FlashWOW customization panel (1-based, like the stock functions). Every option the player can change, the
// five the 3.3.5 selectors drive included, with the category it is listed under.
//   GetCustomizationPanelCount() -> number of options (0 for stock bodies)
//   GetCustomizationPanelOption(index) -> name, choice, choiceCount, category, isCheckbox, isStock, shows, stride (false: no
//       choice changes the look with the other choices taken, as Eye Style with an ordinary eye colour)
//       stride: how many values GetCustomizationPanelChoices returns per choice (4)
//   GetCustomizationPanelChoices(index) -> name1, swatch1, id1, allowed1, name2, ... (swatch: 0xRRGGBB, or -1 for
//       none; name: "" for unnamed choices; id: the ChrCustomizationChoice ID; allowed: the class may take it)
//   SetCustomizationPanelChoice(index, choice)
static bool PanelOptions(std::vector<RetailPanelOption>& options) {
    return CCharacterCreation::m_character && RetailCustomizationPanel(CCharacterCreation::m_character, options);
}

static int32_t Script_GetCustomizationPanelCount(lua_State* L) {
    std::vector<RetailPanelOption> options;
    PanelOptions(options);
    lua_pushnumber(L, static_cast<double>(options.size()));
    return 1;
}

static int32_t Script_GetCustomizationPanelOption(lua_State* L) {
    std::vector<RetailPanelOption> options;
    PanelOptions(options);
    const int32_t index = lua_isnumber(L, 1) ? static_cast<int32_t>(lua_tonumber(L, 1)) - 1 : -1;
    if (index < 0 || index >= static_cast<int32_t>(options.size())) {
        return 0;
    }
    const RetailPanelOption& option = options[index];
    lua_pushstring(L, option.name.c_str());
    lua_pushnumber(L, static_cast<double>(option.index + 1));
    lua_pushnumber(L, static_cast<double>(option.choices.size()));
    lua_pushnumber(L, static_cast<double>(option.category));
    lua_pushboolean(L, option.type == 1);
    lua_pushboolean(L, option.stock >= 0);
    lua_pushboolean(L, option.shows);
    lua_pushnumber(L, 4);    // values per choice from GetCustomizationPanelChoices
    return 8;
}

static int32_t Script_GetCustomizationPanelChoices(lua_State* L) {
    std::vector<RetailPanelOption> options;
    PanelOptions(options);
    const int32_t index = lua_isnumber(L, 1) ? static_cast<int32_t>(lua_tonumber(L, 1)) - 1 : -1;
    if (index < 0 || index >= static_cast<int32_t>(options.size())) {
        return 0;
    }
    const auto& choices = options[index].choices;
    if (!lua_checkstack(L, static_cast<int>(choices.size() * 4 + 4))) {
        return 0;
    }
    const auto& allowed = options[index].allowed;
    for (size_t k = 0; k < choices.size(); ++k) {
        const uint32_t choice = choices[k];
        std::string name;
        uint32_t rgb = 0;
        const bool swatch = Retail::Appearance::ChoiceDetails(choice, name, rgb);
        lua_pushstring(L, name.c_str());
        lua_pushnumber(L, swatch ? static_cast<double>(rgb) : -1.0);
        lua_pushnumber(L, static_cast<double>(choice));
        lua_pushboolean(L, k >= allowed.size() || allowed[k]);
    }
    return static_cast<int32_t>(choices.size() * 4);
}

static int32_t Script_SetCustomizationPanelChoice(lua_State* L) {
    if (!lua_isnumber(L, 1) || !lua_isnumber(L, 2)) {
        luaL_error(L, "Usage: SetCustomizationPanelChoice(index, choice)");
        return 0;
    }
    const int32_t index = static_cast<int32_t>(lua_tonumber(L, 1)) - 1;
    const int32_t target = static_cast<int32_t>(lua_tonumber(L, 2)) - 1;
    std::vector<RetailPanelOption> options;
    if (!PanelOptions(options) || index < 0 || index >= static_cast<int32_t>(options.size())) {
        return 0;
    }
    const RetailPanelOption first = options[index];
    const int32_t count = static_cast<int32_t>(first.choices.size());
    if (target < 0 || target >= count || target == static_cast<int32_t>(first.index)) {
        return 0;
    }
    if (first.row >= 0) {
        if (RetailCustomizationCycle(CCharacterCreation::m_character, static_cast<uint32_t>(first.row), target - static_cast<int32_t>(first.index))) {
            CGlueLoading::StartLoad(CCharacterCreation::m_character, 1);
        }
        return 0;
    }
    // A driven option takes its 3.3.5 selector's value % count: jump to the first value that gives the choice and
    // that the selector's rows allow. None does for a choice the class may not take (the Death Knight skin
    // colours on other classes); the choice stays as it is then.
    CharacterCreationSetStockChoice(static_cast<CHAR_CUSTOMIZATION_TYPE>(first.stock), static_cast<uint32_t>(count), static_cast<uint32_t>(target));
    return 0;
}

static FrameScript_Method s_retailScriptFunctions[] = {
    { "GetCustomizationPanelCount", &Script_GetCustomizationPanelCount },
    { "GetCustomizationPanelOption", &Script_GetCustomizationPanelOption },
    { "GetCustomizationPanelChoices", &Script_GetCustomizationPanelChoices },
    { "SetCustomizationPanelChoice", &Script_SetCustomizationPanelChoice },
    { "GetCharacterCreateZoom", &Script_GetCharacterCreateZoom },
    { "SetCharacterCreateZoom", &Script_SetCharacterCreateZoom },
    { "ZoomCharacterCreateCamera", &Script_ZoomCharacterCreateCamera },
    { "SetCharacterCreateZoomTuning", &Script_SetCharacterCreateZoomTuning },
    { "GetCharacterCreateCustomizeScale", &Script_GetCharacterCreateCustomizeScale },
    { "SetCharacterCreateFormSpacing", &Script_SetCharacterCreateFormSpacing },
    { "SetCharacterCreatePreviewGear", &Script_SetCharacterCreatePreviewGear },
    { "IsCharacterClothingHidden", &Script_IsCharacterClothingHidden },
    { "SetCharacterClothingHidden", &Script_SetCharacterClothingHidden },
    { "HasAlteredForm", &Script_HasAlteredForm },
    { "IsViewingAlteredForm", &Script_IsViewingAlteredForm },
    { "SetViewingAlteredForm", &Script_SetViewingAlteredForm },
    { "GetAlteredFormNames", &Script_GetAlteredFormNames },
    { "GetRetailCustomizationCount", &Script_GetRetailCustomizationCount },
    { "GetRetailCustomizationInfo", &Script_GetRetailCustomizationInfo },
    { "CycleRetailCustomization", &Script_CycleRetailCustomization },
};

// Console command "retailCustomize": lists the rows; "retailCustomize <row> <delta>" steps one (for testing
// before the create screen has the rows).
int32_t CCommand_RetailCustomize(const char* command, const char* arguments) {
    CCharacterComponent* character = CCharacterCreation::m_character;
    if (!character) {
        ConsolePrintf("No character is being created.");
        return 1;
    }
    char* end = nullptr;
    const long row = arguments ? std::strtol(arguments, &end, 10) : 0;
    const long delta = end ? std::strtol(end, nullptr, 10) : 0;
    if (row > 0 && delta && RetailCustomizationCycle(character, static_cast<uint32_t>(row - 1), static_cast<int32_t>(delta))) {
        CGlueLoading::StartLoad(character, 1);
    }
    std::vector<RetailCustomizationOption> options;
    if (!RetailCustomizationOptions(character, options)) {
        ConsolePrintf("The character does not have a Retail body.");
        return 1;
    }
    for (size_t i = 0; i < options.size(); ++i) {
        ConsolePrintf("%u. %s: %u of %u", static_cast<unsigned>(i + 1), options[i].name.c_str(),
            static_cast<unsigned>(options[i].index + 1), static_cast<unsigned>(options[i].count));
    }
    return 1;
}
#endif

// VERIFY: d87303ff auto
// OFFSET: 0x004E1B70
static int32_t Script_PaidChange_GetName(lua_State* L) {
    CharacterSelectionDisplay* display = CCharacterCreation::m_existingCharacterIndex >= 0 && CCharacterCreation::m_existingCharacterIndex < static_cast<int32_t>(CCharacterSelection::s_characterList.Count()) ? &CCharacterSelection::s_characterList[CCharacterCreation::m_existingCharacterIndex] : nullptr;

    if (display) {
        lua_pushstring(L, display->m_characterInfo.m_name);
        return 1;
    }

    lua_pushstring(L, nullptr);
    return 1;
}

// VERIFY: 2ac1e3c9 auto
// OFFSET: 0x004E2460
static int32_t Script_ResetCharCustomize(lua_State* L) {
    CCharacterCreation::ResetCharCustomizeInfo();
    return 0;
}

// VERIFY: 9ab9fa1a manual
// OFFSET: 0x004E2470
static int32_t Script_SetSelectedRace(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: SetSelectedRace(index)");
        return 0;
    }

    CCharacterCreation::SetSelectedRace(static_cast<uint32_t>(lua_tonumber(L, 1)) - 1);
    return 0;
}

// VERIFY: 63830e9b auto
// OFFSET: 0x004E24E0
static int32_t Script_UpdateCustomizationBackground(lua_State* L) {
    CCharacterCreation::SetSelectedRace(CCharacterCreation::m_raceIndex);
    return 0;
}

// VERIFY: ca2799b8 manual
// OFFSET: 0x004E2500
static int32_t Script_CustomizeExistingCharacter(lua_State* L) {
    if (!lua_isnumber(L, 1)) {
        luaL_error(L, "Usage: CustomizeExistingCharacter(index)");
        return 0;
    }

    CCharacterCreation::SetToExistingCharacter(static_cast<uint32_t>(lua_tonumber(L, 1)) - 1);
    return 0;
}

// VERIFY: a77b42fd auto
// OFFSET: 0x00608560
static int32_t Script_PaidChange_GetPreviousRaceIndex(lua_State* L) {
    lua_pushnumber(L, 0.0);
    return 1;
}

// STATIC: 0x00AC4228
static FrameScript_Method s_scriptFunctions[] = {
    { "SetCharCustomizeFrame", &Script_SetCharCustomizeFrame },
    { "SetCharCustomizeBackground", &Script_SetCharCustomizeBackground },
    { "ResetCharCustomize", &Script_ResetCharCustomize },
    { "GetNameForRace", &Script_GetNameForRace },
    { "GetFactionForRace", &Script_GetFactionForRace },
    { "GetAvailableRaces", &Script_GetAvailableRaces },
    { "GetAvailableClasses", &Script_GetAvailableClasses },
    { "GetClassesForRace", &Script_GetClassesForRace },
    { "GetHairCustomization", &Script_GetHairCustomization },
    { "GetFacialHairCustomization", &Script_GetFacialHairCustomization },
    { "GetSelectedRace", &Script_GetSelectedRace },
    { "GetSelectedSex", &Script_GetSelectedSex },
    { "GetSelectedClass", &Script_GetSelectedClass },
    { "SetSelectedRace", &Script_SetSelectedRace },
    { "SetSelectedSex", &Script_SetSelectedSex },
    { "SetSelectedClass", &Script_SetSelectedClass },
    { "UpdateCustomizationBackground", &Script_UpdateCustomizationBackground },
    { "UpdateCustomizationScene", &Script_UpdateCustomizationScene },
    { "CycleCharCustomization", &Script_CycleCharCustomization },
    { "RandomizeCharCustomization", &Script_RandomizeCharCustomization },
    { "GetCharacterCreateFacing", &Script_GetCharacterCreateFacing },
    { "SetCharacterCreateFacing", &Script_SetCharacterCreateFacing },
    { "GetRandomName", &Script_GetRandomName },
    { "CreateCharacter", &Script_CreateCharacter },
    { "CustomizeExistingCharacter", &Script_CustomizeExistingCharacter },
    { "PaidChange_GetPreviousRaceIndex", &Script_PaidChange_GetPreviousRaceIndex },
    { "PaidChange_GetCurrentRaceIndex", &Script_PaidChange_GetCurrentRaceIndex },
    { "PaidChange_GetCurrentClassIndex", &Script_PaidChange_GetCurrentClassIndex },
    { "PaidChange_GetName", &Script_PaidChange_GetName },
    { "IsRaceClassValid", &Script_IsRaceClassValid },
    { "IsRaceClassRestricted", &Script_IsRaceClassRestricted },
    { "GetCreateBackgroundModel", &Script_GetCreateBackgroundModel },
};

// VERIFY: 88b9bf9d auto
// OFFSET: 0x004DFD00
void CharacterCreateRegisterScriptFunctions() {
    for (uint32_t i = 0; i < sizeof(s_scriptFunctions) / sizeof(s_scriptFunctions[0]); i++) {
        FrameScript_RegisterFunction(s_scriptFunctions[i].m_name, s_scriptFunctions[i].m_method);
    }
#if defined(WOWDECOMP_RETAIL_MODELS)
    for (const auto& function : s_retailScriptFunctions) {
        FrameScript_RegisterFunction(function.m_name, function.m_method);
    }
#endif
}

// VERIFY: 50e76597 auto
// OFFSET: 0x004DFD30
void CharacterCreateUnregisterScriptFunctions() {
    for (uint32_t i = 0; i < sizeof(s_scriptFunctions) / sizeof(s_scriptFunctions[0]); i++) {
        FrameScript_UnregisterFunction(s_scriptFunctions[i].m_name);
    }
#if defined(WOWDECOMP_RETAIL_MODELS)
    for (const auto& function : s_retailScriptFunctions) {
        FrameScript_UnregisterFunction(function.m_name);
    }
#endif
}
