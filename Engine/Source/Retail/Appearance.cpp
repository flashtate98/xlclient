#include "Engine/Source/Retail/Appearance.h"
#include "Engine/Source/Retail/Db2.h"
#include "Engine/Source/Retail/Tables.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace Retail::Appearance
{
namespace
{
using Db2::Table;
using Db2::wdc5::Row;

struct Index {
    std::once_flag once;
    bool ready = false;
    const Table* raceModel = nullptr;
    const Table* option = nullptr;
    const Table* choice = nullptr;
    const Table* element = nullptr;
    const Table* geoset = nullptr;
    const Table* skinnedModel = nullptr;
    const Table* boneSet = nullptr;
    const Table* condModel = nullptr;
    const Table* displayInfo = nullptr;
    const Table* modelData = nullptr;
    const Table* requirement = nullptr;
    const Table* requirementChoice = nullptr;
    std::unordered_map<uint32_t, std::vector<uint32_t>> choicesByRequirement;
    const Table* chrModel = nullptr;
    const Table* material = nullptr;
    const Table* textureLayer = nullptr;
    const Table* layout = nullptr;
    const Table* section = nullptr;
    const Table* textureFile = nullptr;
    std::unordered_map<uint32_t, std::vector<const Row*>> layersByLayout;
    std::unordered_map<uint32_t, std::vector<const Row*>> sectionsByLayout;
    std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> filesByMaterial; // (usage, file)
    std::unordered_map<uint64_t, uint32_t> modelByRaceSex;
    std::unordered_map<uint32_t, std::vector<const Row*>> optionsByModel;
    std::unordered_map<uint32_t, std::vector<const Row*>> choicesByOption;
    std::unordered_map<uint32_t, std::vector<const Row*>> elementsByChoice;
};

constexpr uint64_t RaceSexKey(uint32_t race, uint32_t sex) {
    return (static_cast<uint64_t>(race) << 32) | sex;
}

// Ties on OrderIndex break on the row ID, so the order never changes between runs.
void SortByOrderIndex(std::unordered_map<uint32_t, std::vector<const Row*>>& index, const Table& table) {
    for (auto& entry : index) {
        std::sort(entry.second.begin(), entry.second.end(), [&table](const Row* a, const Row* b) {
            const uint32_t oa = table.Value(*a, "OrderIndex"), ob = table.Value(*b, "OrderIndex");
            return oa != ob ? oa < ob : a->id < b->id;
        });
    }
}

void Build(Index& x) {
    x.raceModel = Db2::tables::Get("chrracexchrmodel");
    x.option = Db2::tables::Get("chrcustomizationoption");
    x.choice = Db2::tables::Get("chrcustomizationchoice");
    x.element = Db2::tables::Get("chrcustomizationelement");
    x.geoset = Db2::tables::Get("chrcustomizationgeoset");
    x.skinnedModel = Db2::tables::Get("chrcustomizationskinnedmodel");
    x.boneSet = Db2::tables::Get("chrcustomizationboneset");
    x.condModel = Db2::tables::Get("chrcustomizationcondmodel");
    x.displayInfo = Db2::tables::Get("creaturedisplayinfo");
    x.modelData = Db2::tables::Get("creaturemodeldata");
    x.chrModel = Db2::tables::Get("chrmodel");
    x.requirement = Db2::tables::Get("chrcustomizationreq");
    x.requirementChoice = Db2::tables::Get("chrcustomizationreqchoice");
    x.material = Db2::tables::Get("chrcustomizationmaterial");
    x.textureLayer = Db2::tables::Get("chrmodeltexturelayer");
    x.layout = Db2::tables::Get("charcomponenttexturelayouts");
    x.section = Db2::tables::Get("charcomponenttexturesections");
    x.textureFile = Db2::tables::Get("texturefiledata");
    if (!x.raceModel || !x.option || !x.choice || !x.element || !x.geoset) return;
    if (x.requirementChoice)
        for (const Row& row : x.requirementChoice->Rows())
            x.choicesByRequirement[row.parentId].push_back(x.requirementChoice->Value(row, "ChrCustomizationChoiceID"));
    if (x.textureLayer)
        for (const Row& row : x.textureLayer->Rows()) x.layersByLayout[row.parentId].push_back(&row);
    if (x.section)
        for (const Row& row : x.section->Rows()) {
            const uint32_t layout = x.section->Value(row, "CharComponentTextureLayoutID");
            x.sectionsByLayout[layout ? layout : row.parentId].push_back(&row);
        }
    if (x.textureFile)
        for (const Row& row : x.textureFile->Rows())
            x.filesByMaterial[x.textureFile->Value(row, "MaterialResourcesID")].push_back(
                {x.textureFile->Value(row, "UsageType"), row.id});

    for (const Row& row : x.raceModel->Rows())
        x.modelByRaceSex[RaceSexKey(x.raceModel->Value(row, "ChrRacesID"), x.raceModel->Value(row, "Sex"))] =
            x.raceModel->Value(row, "ChrModelID");
    for (const Row& row : x.option->Rows())
        x.optionsByModel[x.option->Value(row, "ChrModelID")].push_back(&row);
    for (const Row& row : x.choice->Rows())
        x.choicesByOption[x.choice->Value(row, "ChrCustomizationOptionID")].push_back(&row);
    for (const Row& row : x.element->Rows())
        x.elementsByChoice[x.element->Value(row, "ChrCustomizationChoiceID")].push_back(&row);
    SortByOrderIndex(x.optionsByModel, *x.option);
    SortByOrderIndex(x.choicesByOption, *x.choice);
    x.ready = true;
}

Index& Ready() {
    static Index index;
    std::call_once(index.once, [] { Build(index); });
    return index;
}

// Whether a character of the class may take the choice: its ChrCustomizationReq must be a player
// requirement (NPC-only and Transmog choices are left out) whose class mask includes the class.
// Achievement, quest and item unlocks are not checked. Without the requirement table only the Transmog
// placeholders are skipped (Esteria's CreationPolicy.h).
// Whether a choice belongs to an Eye Color option.
static bool IsEyeColor(const Index& x, uint32_t choiceId) {
    const Row* choice = x.choice->Find(choiceId);
    const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
    return option && x.option->Text(*option, "Name_lang") == "Eye Color";
}

// ReqType 2 marks the choices Retail unlocks in play (achievements, quests, the Earthen horns and glowing
// hands). FlashWOW opens them all; Options lists them after the rest so saved selections keep their places.
constexpr uint32_t kReqClass = 3, kReqUnlock = 2;

bool Unlockable(const Index& x, const Row& choice) {
    const uint32_t id = x.choice->Value(choice, "ChrCustomizationReqID");
    const Row* requirement = id && x.requirement ? x.requirement->Find(id) : nullptr;
    return requirement && x.requirement->Value(*requirement, "ReqType") == kReqUnlock;
}

// Unlockable choices that do not work on the bodies they belong to, kept hidden (FlashWOW):
// the Tauren's old horn styles (Wide, Ram, Forward Pointing; 1158-1160 on the female) draw the
// Highmountain antlers, with the ordinary horn texture wrapped over them, and their unlockable horn
// colours (1103; 1164-1168 on the female) paint the antler texture onto the ordinary horns.
// The Orc's unlockable skin colours (orcmaleskin00_100-117, orcfemaleskin00_100-118 and the two
// skin_color textures) are the brown and grey Mag'har looks, which stay with the Mag'har Orc; only the
// fel red is left open (363, orcmaleskin00_101; 457, orcfemaleskin00_105).
bool Hidden(uint32_t choiceId) {
    static const uint32_t kHidden[] = {1097, 1098, 1099, 1158, 1159, 1160, 1103, 1164, 1165, 1166, 1167, 1168,
        // Orc male
        362, 364, 365, 366, 367, 371, 372, 373, 374, 375, 376, 377, 378, 379, 380, 381, 382, 31951,
        // Orc female
        449, 450, 454, 455, 456, 458, 459, 460, 461, 462, 463, 464, 465, 466, 467, 468, 469, 470, 31955};
    return std::find(std::begin(kHidden), std::end(kHidden), choiceId) != std::end(kHidden);
}

// FlashWOW: skins that suit only Death Knights (rotted, bone-showing or deathly NPC skins Retail never gave
// players, and two newer Worgen furs), kept for Death Knights though Retail lists them for every class. They keep
// their places in the selector's list (it lists choices as a Death Knight sees them), so no other colour moves.
// By the create screen's swatch number: Human male 22; Dwarf male 16, female 17; Night Elf male and female 24;
// Worgen male 16 and 19, female 20 and 23; Blood Elf male 24; Goblin male 19-22.
bool DeathKnightSkin(uint32_t choiceId) {
    static const uint32_t kDeathKnightSkins[] = {
        16,                         // Human male
        533, 625,                   // Dwarf male, female
        708, 814,                   // Night Elf male, female
        46053, 46056, 46274, 46277, // Worgen male, female
        1609,                       // Blood Elf male
        1441, 1442, 1443, 1444,     // Goblin male
    };
    return std::find(std::begin(kDeathKnightSkins), std::end(kDeathKnightSkins), choiceId) != std::end(kDeathKnightSkins);
}

bool CreationAllowed(const Index& x, const Row& choice, uint32_t classId) {
    const uint32_t id = x.choice->Value(choice, "ChrCustomizationReqID");
    if (id == 10 || x.choice->Text(choice, "Name_lang") == "Transmog" || Hidden(choice.id)) return false;
    if (DeathKnightSkin(choice.id) && classId && classId != 6) return false;
    if (!id || !x.requirement) return true;
    const Row* requirement = x.requirement->Find(id);
    if (!requirement) return true;
    const uint32_t type = x.requirement->Value(*requirement, "ReqType");
    if (type != kReqClass && type != kReqUnlock) return false;
    // Death Knights keep only their glowing eyes, unlocked eye colours included.
    if (type == kReqUnlock && classId == 6 && IsEyeColor(x, choice.id)) return false;
    const uint32_t classes = x.requirement->Value(*requirement, "ClassMask");
    if (!classes || classes == 0xFFFFFFFFu || !classId || classId > 32) return true;
    // FlashWOW has no Demon Hunter class (12): its choices (horns, blindfolds, fel eyes, the extra
    // skins and tattoos) are open to every class, on top of the class's own.
    constexpr uint32_t kDemonHunter = 1u << (12 - 1);
    if ((classes >> (classId - 1)) & 1) return true;
    // Death Knights (class 6) see only their glowing eyes: the ordinary eye colours are every class but
    // the Death Knight (mask 0x7FDF, which names the Demon Hunter too), so the opening above must not
    // hand them back.
    constexpr uint32_t kDeathKnight = 6;
    if (classId == kDeathKnight && IsEyeColor(x, choice.id)) return false;
    return (classes & kDemonHunter) != 0;
}
}

// Whether a choice is offered to Demon Hunters only (its requirement's class mask is class 12 alone).
static bool DemonHunterOnly(const Index& x, uint32_t choiceId) {
    const Row* choice = x.choice->Find(choiceId);
    const uint32_t id = choice ? x.choice->Value(*choice, "ChrCustomizationReqID") : 0;
    const Row* requirement = id && x.requirement ? x.requirement->Find(id) : nullptr;
    return requirement && x.requirement->Value(*requirement, "ClassMask") == (1u << (12 - 1));
}

bool DemonHunterOnly(uint32_t choiceId) {
    Index& x = Ready();
    return x.ready && DemonHunterOnly(x, choiceId);
}

bool OptionDetails(uint32_t optionId, uint32_t& category, uint32_t& type) {
    category = 0;
    type = 0;
    Index& x = Ready();
    const Row* option = x.ready ? x.option->Find(optionId) : nullptr;
    if (!option) return false;
    category = x.option->Value(*option, "ChrCustomizationCategoryID");
    type = x.option->Value(*option, "OptionType");
    return true;
}

bool OptionTextured(uint32_t optionId, const std::vector<uint32_t>& selected) {
    Index& x = Ready(); if (!x.ready) return true;
    const auto list = x.choicesByOption.find(optionId); if (list == x.choicesByOption.end()) return true;
    bool waits = false;
    for (const Row* choice : list->second) {
        const auto elements = x.elementsByChoice.find(choice->id); if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            if (!x.element->Value(*element, "ChrCustomizationMaterialID")) continue;
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (!needs) continue;
            waits = true;
            if (std::find(selected.begin(), selected.end(), needs) != selected.end()) return true;
        }
    }
    return !waits;
}

bool ChoiceTextured(uint32_t choiceId, const std::vector<uint32_t>& chosen) {
    Index& x = Ready(); if (!x.ready) return true;
    // The table choices on both sides (a Death Knight eye colour stands for its table choice).
    uint32_t rgb = 0;
    EyeTint(choiceId, choiceId, rgb);
    std::vector<uint32_t> selected;
    BaseChoices(chosen, selected);
    const auto elements = x.elementsByChoice.find(choiceId); if (elements == x.elementsByChoice.end()) return true;
    bool materials = false;
    for (const Row* element : elements->second) {
        if (!x.element->Value(*element, "ChrCustomizationMaterialID")) continue;
        materials = true;
        const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
        if (!needs || std::find(selected.begin(), selected.end(), needs) != selected.end()) return true;
    }
    return !materials;
}

bool OptionShows(uint32_t optionId, const std::vector<uint32_t>& selected) {
    Index& x = Ready();
    if (!x.ready) return true;
    const auto list = x.choicesByOption.find(optionId);
    if (list == x.choicesByOption.end()) return true;
    bool anyElement = false;
    for (const Row* choice : list->second) {
        const auto elements = x.elementsByChoice.find(choice->id);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            anyElement = true;
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (!needs || std::find(selected.begin(), selected.end(), needs) != selected.end()) return true;
        }
    }
    if (anyElement) return false;
    // An option with no elements of its own (Eye Style) works through the elements of other choices that wait on
    // one of its choices (the special eye colours): it shows when a choice taken has such an element.
    for (const uint32_t taken : selected) {
        const auto elements = x.elementsByChoice.find(taken);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (!needs) continue;
            for (const Row* choice : list->second)
                if (choice->id == needs) return true;
        }
    }
    return false;
}

bool ChoiceDetails(uint32_t choiceId, std::string& name, uint32_t& rgb) {
    name.clear();
    rgb = 0;
    uint32_t base = 0;
    if (EyeTint(choiceId, base, rgb)) return true;
    Index& x = Ready();
    const Row* choice = x.ready ? x.choice->Find(choiceId) : nullptr;
    if (!choice) return false;
    name = x.choice->Text(*choice, "Name_lang");
    // A swatch of 0 (or with no alpha) is "none": the NPC skins and most styles have none.
    const uint32_t swatch = x.choice->Value(*choice, "SwatchColor", 0);
    if (!(swatch & 0xFF000000u) && !(swatch & 0x00FFFFFFu)) return false;
    rgb = swatch & 0x00FFFFFFu;
    return rgb != 0;
}

bool ClassImplied(uint32_t optionId) {
    Index& x = Ready();
    if (!x.ready) return false;
    const Row* option = x.option->Find(optionId);
    if (!option || !x.option->Text(*option, "Name_lang").empty()) return false;
    const auto list = x.choicesByOption.find(optionId);
    if (list == x.choicesByOption.end() || list->second.size() < 2) return false;
    for (const Row* choice : list->second) {
        const uint32_t id = x.choice->Value(*choice, "ChrCustomizationReqID");
        const Row* requirement = id && x.requirement ? x.requirement->Find(id) : nullptr;
        if (!requirement || x.requirement->Value(*requirement, "ReqType") != 3) return false;
        const uint32_t classes = x.requirement->Value(*requirement, "ClassMask");
        if (!classes || classes == 0xFFFFFFFFu) return false;
    }
    return true;
}

uint32_t RaceFor(uint32_t chrModel) {
    Index& x = Ready();
    if (!x.ready || !chrModel) return 0;
    uint32_t race = 0;
    for (const auto& entry : x.modelByRaceSex)
        if (entry.second == chrModel) {
            const uint32_t candidate = static_cast<uint32_t>(entry.first >> 32);
            if (!race || candidate < race) race = candidate;
        }
    return race;
}

uint32_t ChrModelFor(uint32_t retailRace, uint32_t sex) {
    Index& x = Ready();
    if (!x.ready) return 0;
    const auto found = x.modelByRaceSex.find(RaceSexKey(retailRace, sex));
    return found == x.modelByRaceSex.end() ? 0 : found->second;
}

namespace {
// Frost (Blizzard's blue) is the table choice itself; the others follow it in this order.
constexpr uint32_t kEyeTints[] = {
    0x4CFF3A,   // Unholy: necrotic green
    0xEB0008,   // Blood: bright arterial red
    0x7400A1,   // Shadow: purple
    0xFF7A00,   // Ember: orange
    0xFFD21F,   // Gold: yellow
    0xE6F2FF,   // Spectral: pale white
};
constexpr uint32_t kEyeTintTag = 0x7E000000u;
constexpr uint32_t kEyeTintCount = sizeof(kEyeTints) / sizeof(kEyeTints[0]);

uint32_t EyeTintId(uint32_t baseChoice, uint32_t tint) { return kEyeTintTag | (baseChoice << 4) | (tint + 1); }

// A choice offered to Death Knights (class 6) alone.
bool DeathKnightOnly(const Index& x, const Row& choice) {
    const uint32_t id = x.choice->Value(choice, "ChrCustomizationReqID");
    const Row* requirement = id && x.requirement ? x.requirement->Find(id) : nullptr;
    return requirement && x.requirement->Value(*requirement, "ClassMask") == (1u << (6 - 1));
}
}

// Only the glowing Death Knight eyes take colours: the choice that shows the eye-glow wisps (group 17).
// Other Death Knight eye choices (the Night Elf blindfold) keep one look.
static bool ShowsEyeGlow(uint32_t chrModel, uint32_t choiceId) {
    std::vector<uint16_t> geosets;
    Geosets(chrModel, { choiceId }, geosets);
    for (const uint16_t geoset : geosets)
        if (geoset >= 1701 && geoset <= 1799) return true;
    return false;
}

bool EyeTint(uint32_t choiceId, uint32_t& baseChoice, uint32_t& rgb) {
    if ((choiceId & 0xFF000000u) != kEyeTintTag) return false;
    const uint32_t tint = (choiceId & 0xF) - 1;
    if (tint >= kEyeTintCount) return false;
    baseChoice = (choiceId & 0x00FFFFF0u) >> 4;
    rgb = kEyeTints[tint];
    return true;
}

void BaseChoices(const std::vector<uint32_t>& choices, std::vector<uint32_t>& base) {
    base = choices;
    uint32_t rgb = 0;
    for (uint32_t& id : base) EyeTint(id, id, rgb);
}

void Options(uint32_t chrModel, uint32_t classId, std::vector<Option>& options) {
    options.clear();
    Index& x = Ready();
    if (!x.ready) return;
    const auto found = x.optionsByModel.find(chrModel);
    if (found == x.optionsByModel.end()) return;
    for (const Row* row : found->second) {
        Option option;
        option.id = row->id;
        option.name = x.option->Text(*row, "Name_lang");
        const auto list = x.choicesByOption.find(row->id);
        std::vector<uint32_t> unlocked;
        if (list != x.choicesByOption.end())
            for (const Row* choice : list->second) {
                if (!CreationAllowed(x, *choice, classId)) continue;
                if (Unlockable(x, *choice)) { unlocked.push_back(choice->id); continue; }
                option.choices.push_back(choice->id);
                // FlashWOW: the Death Knight eye choice's other colours follow it.
                if (classId == 6 && option.name == "Eye Color" && DeathKnightOnly(x, *choice) && choice->id < (1u << 20) &&
                    ShowsEyeGlow(chrModel, choice->id))
                    for (uint32_t tint = 0; tint < kEyeTintCount; ++tint) option.choices.push_back(EyeTintId(choice->id, tint));
            }
        option.choices.insert(option.choices.end(), unlocked.begin(), unlocked.end());
        if (!option.choices.empty()) options.push_back(std::move(option));
    }
}

void RequiredChoices(uint32_t choiceId, std::vector<uint32_t>& needed) {
    needed.clear();
    Index& x = Ready();
    if (!x.ready) return;
    uint32_t rgb = 0;
    EyeTint(choiceId, choiceId, rgb);
    const Row* choice = x.choice->Find(choiceId);
    const uint32_t requirement = choice ? x.choice->Value(*choice, "ChrCustomizationReqID") : 0;
    const auto found = requirement ? x.choicesByRequirement.find(requirement) : x.choicesByRequirement.end();
    if (found != x.choicesByRequirement.end()) needed = found->second;
}

bool RequirementsMet(uint32_t choiceId, const std::vector<uint32_t>& chosen) {
    Index& x = Ready();
    if (!x.ready) return true;
    // A Death Knight eye colour stands for its table choice, on either side.
    uint32_t rgb = 0;
    EyeTint(choiceId, choiceId, rgb);
    std::vector<uint32_t> selected;
    BaseChoices(chosen, selected);
    const Row* choice = x.choice->Find(choiceId);
    const uint32_t requirement = choice ? x.choice->Value(*choice, "ChrCustomizationReqID") : 0;
    const auto needed = requirement ? x.choicesByRequirement.find(requirement) : x.choicesByRequirement.end();
    if (needed == x.choicesByRequirement.end()) return true;
    for (const uint32_t id : needed->second)
        if (std::find(selected.begin(), selected.end(), id) != selected.end()) return true;
    return false;
}

void DefaultChoices(uint32_t chrModel, uint32_t classId, std::vector<uint32_t>& choices) {
    choices.clear();
    std::vector<Option> options;
    Options(chrModel, classId, options);
    for (const Option& option : options) choices.push_back(option.choices.front());
}

void Geosets(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<uint16_t>& geosets) {
    geosets.clear();
    Index& x = Ready();
    if (!x.ready) return;
    for (const uint32_t id : choices) {
        const Row* choice = x.choice->Find(id);
        const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
        if (!option || x.option->Value(*option, "ChrModelID") != chrModel) continue;
        const auto elements = x.elementsByChoice.find(id);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            // A hair style lists one element per hair colour, each waiting for its colour.
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) continue;
            const uint32_t geosetId = x.element->Value(*element, "ChrCustomizationGeosetID");
            const Row* geoset = geosetId ? x.geoset->Find(geosetId) : nullptr;
            if (!geoset) continue;
            const uint32_t value = x.geoset->Value(*geoset, "GeosetType") * 100u + x.geoset->Value(*geoset, "GeosetID");
            if (value <= 0xFFFF) geosets.push_back(static_cast<uint16_t>(value));
        }
    }
}

void SkinnedModels(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<SkinnedModel>& parts) {
    parts.clear();
    Index& x = Ready();
    if (!x.ready || !x.skinnedModel) return;
    for (const uint32_t id : choices) {
        const Row* choice = x.choice->Find(id);
        const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
        if (!option || x.option->Value(*option, "ChrModelID") != chrModel) continue;
        const auto elements = x.elementsByChoice.find(id);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) continue;
            const uint32_t partId = x.element->Value(*element, "ChrCustomizationSkinnedModelID");
            const Row* part = partId ? x.skinnedModel->Find(partId) : nullptr;
            if (!part) continue;
            SkinnedModel model;
            model.choice = id;
            model.fileDataId = x.skinnedModel->Value(*part, "CollectionsFileDataID");
            model.geoset = x.skinnedModel->Value(*part, "GeosetType") * 100u + x.skinnedModel->Value(*part, "GeosetID");
            model.flags = x.skinnedModel->Value(*part, "Flags");
            if (model.fileDataId) parts.push_back(model);
        }
    }
}

void BoneSets(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<BoneSet>& sets) {
    sets.clear();
    Index& x = Ready();
    if (!x.ready || !x.boneSet) return;
    for (const uint32_t id : choices) {
        const Row* choice = x.choice->Find(id);
        const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
        if (!option || x.option->Value(*option, "ChrModelID") != chrModel) continue;
        const auto elements = x.elementsByChoice.find(id);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) continue;
            const uint32_t setId = x.element->Value(*element, "ChrCustomizationBoneSetID");
            const Row* set = setId ? x.boneSet->Find(setId) : nullptr;
            if (!set) continue;
            BoneSet entry;
            entry.boneFileDataId = x.boneSet->Value(*set, "BoneFileDataID");
            entry.modelFileDataId = x.boneSet->Value(*set, "ModelFileDataID");
            if (entry.boneFileDataId) sets.push_back(entry);
        }
    }
}

uint32_t BodyModel(uint32_t chrModel, const std::vector<uint32_t>& choices, uint32_t& defaultFileDataId) {
    defaultFileDataId = 0;
    Index& x = Ready();
    if (!x.ready || !x.modelData) return 0;
    const auto fileOf = [&x](uint32_t creatureModel) -> uint32_t {
        const Row* row = creatureModel ? x.modelData->Find(creatureModel) : nullptr;
        return row ? x.modelData->Value(*row, "FileDataID") : 0;
    };
    const Row* model = x.chrModel ? x.chrModel->Find(chrModel) : nullptr;
    const Row* display = model && x.displayInfo ? x.displayInfo->Find(x.chrModel->Value(*model, "DisplayID")) : nullptr;
    if (display) defaultFileDataId = fileOf(x.displayInfo->Value(*display, "ModelID"));
    if (!x.condModel) return 0;
    for (const uint32_t id : choices) {
        const Row* choice = x.choice->Find(id);
        const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
        if (!option || x.option->Value(*option, "ChrModelID") != chrModel) continue;
        const auto elements = x.elementsByChoice.find(id);
        if (elements == x.elementsByChoice.end()) continue;
        for (const Row* element : elements->second) {
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) continue;
            const uint32_t condId = x.element->Value(*element, "ChrCustomizationCondModelID");
            const Row* cond = condId ? x.condModel->Find(condId) : nullptr;
            const uint32_t file = cond ? fileOf(x.condModel->Value(*cond, "CreatureModelDataID")) : 0;
            if (file) return file;
        }
    }
    return 0;
}

float CustomizeScale(uint32_t chrModel) {
    Index& x = Ready();
    const Row* row = x.ready && x.chrModel && chrModel ? x.chrModel->Find(chrModel) : nullptr;
    if (!row) return 1.0f;
    const uint32_t bits = x.chrModel->Value(*row, "CustomizeScale");
    float scale = 0.0f;
    std::memcpy(&scale, &bits, sizeof(scale));
    return std::isfinite(scale) && scale > 0.1f && scale < 10.0f ? scale : 1.0f;
}

uint32_t LayoutFor(uint32_t chrModel) {
    Index& x = Ready();
    const Row* row = x.ready && x.chrModel ? x.chrModel->Find(chrModel) : nullptr;
    return row ? x.chrModel->Value(*row, "CharComponentTextureLayoutID") : 0;
}

bool LayoutSize(uint32_t layout, uint32_t& width, uint32_t& height) {
    Index& x = Ready();
    const Row* row = x.ready && x.layout ? x.layout->Find(layout) : nullptr;
    if (!row) return false;
    width = x.layout->Value(*row, "Width");
    height = x.layout->Value(*row, "Height");
    return width && height;
}

void Sections(uint32_t layout, std::vector<TextureSection>& sections) {
    sections.clear();
    Index& x = Ready();
    if (!x.ready || !x.section) return;
    const auto found = x.sectionsByLayout.find(layout);
    if (found == x.sectionsByLayout.end()) return;
    for (const Row* row : found->second)
        sections.push_back({x.section->Value(*row, "SectionType"), x.section->Value(*row, "X"), x.section->Value(*row, "Y"),
            x.section->Value(*row, "Width"), x.section->Value(*row, "Height")});
}

namespace {
// TextureFileData lists a material's files by usage; usage 0 is the colour map (Esteria falls back to 2).
uint32_t MaterialFile(Index& x, uint32_t material) {
    const auto found = x.filesByMaterial.find(material);
    if (found == x.filesByMaterial.end() || found->second.empty()) return 0;
    for (const uint32_t wanted : {0u, 2u})
        for (const auto& file : found->second)
            if (file.first == wanted) return file.second;
    return found->second.front().second;
}
}

void TextureLayers(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<TextureLayer>& layers) {
    layers.clear();
    Index& x = Ready();
    if (!x.ready || !x.material || !x.textureLayer) return;
    const uint32_t layout = LayoutFor(chrModel);
    const auto layoutLayers = x.layersByLayout.find(layout);
    if (layoutLayers == x.layersByLayout.end()) return;
    std::vector<uint32_t> painted;    // targets painted so far, by any choice: a fallback never paints one twice
    for (const uint32_t id : choices) {
        const Row* choice = x.choice->Find(id);
        const Row* option = choice ? x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID")) : nullptr;
        if (!option || x.option->Value(*option, "ChrModelID") != chrModel) continue;
        const auto elements = x.elementsByChoice.find(id);
        if (elements == x.elementsByChoice.end()) continue;
        const auto paint = [&](const Row* material, uint32_t lenderSkin = 0) {
            const uint32_t target = x.material->Value(*material, "ChrModelTextureTargetID");
            const uint32_t file = MaterialFile(x, x.material->Value(*material, "MaterialResourcesID"));
            for (const Row* layer : layoutLayers->second) {
                if (x.textureLayer->Value(*layer, "ChrModelTextureTargetID") != target) continue;
                layers.push_back({x.textureLayer->Value(*layer, "TextureType"), x.textureLayer->Value(*layer, "Layer"),
                    x.textureLayer->Value(*layer, "BlendMode"), x.textureLayer->Value(*layer, "TextureSectionTypeBitMask"), file,
                    lenderSkin});
            }
        };
        // The whole-sheet body skin a material paints, if it paints one (0 otherwise).
        const auto wholeSkin = [&](const Row* material) -> uint32_t {
            const uint32_t target = x.material->Value(*material, "ChrModelTextureTargetID");
            for (const Row* layer : layoutLayers->second)
                if (x.textureLayer->Value(*layer, "ChrModelTextureTargetID") == target &&
                    x.textureLayer->Value(*layer, "TextureType") == 1 &&
                    x.textureLayer->Value(*layer, "TextureSectionTypeBitMask") == 0xFFFFFFFFu)
                    return MaterialFile(x, x.material->Value(*material, "MaterialResourcesID"));
            return 0;
        };
        // A material element may wait for a related choice (a face's texture per skin colour, a tattoo
        // colour per tattoo). Demon Hunter blindfolds are textured only alongside the Demon Hunter fel
        // eye colours, which every Demon Hunter has; with Demon Hunter choices open to every class
        // (CreationAllowed) a blindfold can come with ordinary eyes and would draw untextured. So a
        // visible Demon Hunter-only choice whose texture waits only on a Demon Hunter-only Eye Color
        // takes its first such element. Everything else waiting (faces, tattoo colours, the hidden
        // fel-eye effect options) is skipped as before.
        const Row* ownOption = x.option->Find(x.choice->Value(*choice, "ChrCustomizationOptionID"));
        // The Demon Hunter choice of a class-implied option (set only when the look has a visible Demon Hunter
        // choice) is treated the same way: the Void Elf female's blindfold texture lives there.
        const bool impliesFelEyes = DemonHunterOnly(x, id) && ownOption &&
            (!x.option->Text(*ownOption, "Name_lang").empty() || ClassImplied(ownOption->id));
        std::vector<std::pair<uint32_t, const Row*>> waiting;    // target, first material for it
        for (const Row* element : elements->second) {
            const uint32_t materialId = x.element->Value(*element, "ChrCustomizationMaterialID");
            const Row* material = materialId ? x.material->Find(materialId) : nullptr;
            if (!material) continue;
            const uint32_t target = x.material->Value(*material, "ChrModelTextureTargetID");
            const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
            if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) {
                if (impliesFelEyes && DemonHunterOnly(x, needs) && IsEyeColor(x, needs) &&
                    std::find_if(waiting.begin(), waiting.end(), [target](const auto& w) { return w.first == target; }) == waiting.end())
                    waiting.emplace_back(target, material);
                continue;
            }
            painted.push_back(target);
            paint(material);
        }
        for (const auto& w : waiting)
            if (std::find(painted.begin(), painted.end(), w.first) == painted.end()) {
                painted.push_back(w.first);
                paint(w.second);
            }
        // FlashWOW: an unlocked choice drawn for NPCs (the Grimtotem or Mag'har skins, say) paints only its own
        // texture, because an NPC always wears something over the rest. The option's first ordinary choice
        // lends it whatever else it paints and this one does not, so an unlocked skin keeps the underwear.
        if (Unlockable(x, *choice)) {
            const Row* ordinary = nullptr;
            const auto list = x.choicesByOption.find(x.choice->Value(*choice, "ChrCustomizationOptionID"));
            if (list != x.choicesByOption.end())
                for (const Row* other : list->second) {
                    const uint32_t reqId = x.choice->Value(*other, "ChrCustomizationReqID");
                    const Row* req = reqId && x.requirement ? x.requirement->Find(reqId) : nullptr;
                    if (other->id != id && (!req || x.requirement->Value(*req, "ReqType") == kReqClass)) { ordinary = other; break; }
                }
            const auto lent = ordinary ? x.elementsByChoice.find(ordinary->id) : x.elementsByChoice.end();
            // The lender's own body skin, so the compositor can tell its skin from the underwear on what it lends.
            uint32_t lenderSkin = 0;
            if (lent != x.elementsByChoice.end())
                for (const Row* element : lent->second) {
                    const uint32_t materialId = x.element->Value(*element, "ChrCustomizationMaterialID");
                    const Row* material = materialId ? x.material->Find(materialId) : nullptr;
                    if (material && !lenderSkin) lenderSkin = wholeSkin(material);
                }
            if (lent != x.elementsByChoice.end())
                for (const Row* element : lent->second) {
                    const uint32_t materialId = x.element->Value(*element, "ChrCustomizationMaterialID");
                    const Row* material = materialId ? x.material->Find(materialId) : nullptr;
                    if (!material) continue;
                    const uint32_t needs = x.element->Value(*element, "RelatedChrCustomizationChoiceID");
                    if (needs && std::find(choices.begin(), choices.end(), needs) == choices.end()) continue;
                    const uint32_t target = x.material->Value(*material, "ChrModelTextureTargetID");
                    if (std::find(painted.begin(), painted.end(), target) != painted.end()) continue;
                    painted.push_back(target);
                    paint(material, lenderSkin);
                }
        }
    }
    std::stable_sort(layers.begin(), layers.end(), [](const TextureLayer& a, const TextureLayer& b) { return a.layer < b.layer; });
}

void DefaultGeosets(const std::vector<uint16_t>& chosen, std::vector<uint16_t>& defaults) {
    defaults.clear();
    for (const uint16_t base : {2001, 2201, 2301, 3202, 3301, 4601, 5101}) {
        bool picked = false;
        for (const uint16_t geoset : chosen) picked = picked || geoset / 100 == base / 100;
        if (!picked) defaults.push_back(base);
    }
}
}
