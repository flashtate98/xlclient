#include "Engine/Source/Retail/Items.h"
#include "Engine/Source/Retail/Db2.h"
#include "Engine/Source/Retail/Tables.h"
#include "Engine/Source/BlizzardCore/Source/System/Log/Log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace Retail::Items
{
namespace
{
    using namespace Retail::Db2;

    constexpr const char* kLog = "Logs/RetailItems.log";

    // The layouts of the 11.x / 12.x files (their layout hashes); a file of another layout is refused and logged.
    // Field names follow the community definitions (WoWDBDefs); only the named ones are read.
    constexpr Field kItemDisplayInfoFields[] = {
        { "ItemVisual" }, { "ParticleColorID" }, { "ItemRangedDisplayInfoID" }, { "OverrideSwooshSoundKitID" },
        { "SheatheTransformMatrixID" }, { "StateSpellVisualKitID" }, { "SheathedSpellVisualKitID" },
        { "UnsheathedSpellVisualKitID" }, { "Field_8" }, { "Flags" }, { "ModelResourcesID", 2 },
        { "ModelMaterialResourcesID", 2 }, { "ModelType", 2 }, { "GeosetGroup", 6 }, { "AttachmentGeosetGroup", 6 },
        { "HelmetGeosetVis", 2 },
    };
    constexpr Definition kItemDisplayInfo{
        "itemdisplayinfo", "DBFilesClient\\itemdisplayinfo.db2", 0x9F3AB8A9u, kItemDisplayInfoFields,
    };

    // The row id is the FileDataID (field 1, inline).
    constexpr Field kModelFileDataFields[] = {
        { "GeoBox", 6 }, { "FileDataID" }, { "Flags" }, { "LodCount" }, { "ModelResourcesID" },
    };
    constexpr Definition kModelFileData{
        "modelfiledata", "DBFilesClient\\modelfiledata.db2", 0x2AE4E788u, kModelFileDataFields,
    };

    // The row id is the model's FileDataID.
    constexpr Field kComponentModelFileDataFields[] = {
        { "GenderIndex" }, { "ClassID" }, { "RaceID" }, { "PositionIndex" },
    };
    constexpr Definition kComponentModelFileData{
        "componentmodelfiledata", "DBFilesClient\\componentmodelfiledata.db2", 0xAD90D87Au,
        kComponentModelFileDataFields,
    };

    // The row id is the texture's FileDataID.
    constexpr Field kComponentTextureFileDataFields[] = {
        { "GenderIndex" }, { "ClassID" }, { "RaceID" },
    };
    constexpr Definition kComponentTextureFileData{
        "componenttexturefiledata", "DBFilesClient\\componenttexturefiledata.db2", 0xB32B030Au,
        kComponentTextureFileDataFields,
    };

    // Parent: the ItemDisplayInfo row.
    constexpr Field kItemDisplayInfoMaterialResFields[] = {
        { "ComponentSection" }, { "MaterialResourcesID" },
    };
    constexpr Definition kItemDisplayInfoMaterialRes{
        "itemdisplayinfomaterialres", "DBFilesClient\\itemdisplayinfomaterialres.db2", 0xAA462C0Eu,
        kItemDisplayInfoMaterialResFields,
    };

    // Parent: the ItemDisplayInfo row.
    constexpr Field kItemDisplayInfoModelMatResFields[] = {
        { "MaterialResourcesID" }, { "TextureType" }, { "ModelIndex" },
    };
    constexpr Definition kItemDisplayInfoModelMatRes{
        "itemdisplayinfomodelmatres", "DBFilesClient\\itemdisplayinfomodelmatres.db2", 0x52510D63u,
        kItemDisplayInfoModelMatResFields,
    };

    // Parent: the HelmetGeosetVisData row (ItemDisplayInfo.HelmetGeosetVis).
    constexpr Field kHelmetGeosetDataFields[] = {
        { "RaceID" }, { "HideGeosetGroup" }, { "RaceBitSelection" }, { "ChrModelID" },
    };
    constexpr Definition kHelmetGeosetData{
        "helmetgeosetdata", "DBFilesClient\\helmetgeosetdata.db2", 0x103B3B37u, kHelmetGeosetDataFields,
    };

    // ChrRaces (12.x layout): only the fallbacks are read. Not required: without it the ChrModel fallbacks still apply.
    constexpr Field kChrRacesFields[] = {
        { "ClientPrefix", 1, true }, { "ClientFileString", 1, true }, { "Name_lang", 1, true },
        { "Name_female_lang", 1, true }, { "Name_lowercase_lang", 1, true }, { "Name_female_lowercase_lang", 1, true },
        { "Lore_name_lang", 1, true }, { "Lore_name_female_lang", 1, true }, { "Lore_name_lower_lang", 1, true },
        { "Lore_name_lower_female_lang", 1, true }, { "LoreDescription_lang", 1, true }, { "Short_name_lang", 1, true },
        { "Short_name_female_lang", 1, true }, { "Short_name_lower_lang", 1, true }, { "Short_name_lower_female_lang", 1, true },
        { "Flags" }, { "FactionID" }, { "CinematicSequenceID" }, { "ResSicknessSpellID" }, { "SplashSoundID" },
        { "CreateScreenFileDataID" }, { "SelectScreenFileDataID" }, { "LowResScreenFileDataID" },
        { "AlteredFormStartVisualKitID", 3 }, { "AlteredFormFinishVisualKitID", 3 }, { "HeritageArmorAchievementID" },
        { "StartingLevel" }, { "UiDisplayOrder" }, { "PlayableRaceBit" }, { "TransmogrifyDisabledSlotMask" },
        { "AlteredFormCustomizeOffsetFallback", 3 }, { "AlteredFormCustomizeRotationFallback" },
        { "Field_9_1_0_38312_030", 3 }, { "Field_9_1_0_38312_031", 3 }, { "BaseLanguage" }, { "CreatureType" },
        { "Alliance" }, { "Race_related" }, { "UnalteredVisualRaceID" }, { "DefaultClassID" }, { "NeutralRaceID" },
        { "MaleModelFallbackRaceID" }, { "MaleModelFallbackSex" }, { "FemaleModelFallbackRaceID" },
        { "FemaleModelFallbackSex" }, { "MaleTextureFallbackRaceID" }, { "MaleTextureFallbackSex" },
        { "FemaleTextureFallbackRaceID" }, { "FemaleTextureFallbackSex" }, { "HelmetAnimScalingRaceID" },
        { "UnalteredVisualCustomizationRaceID" },
    };
    constexpr Definition kChrRaces{
        "chrraces", "DBFilesClient\\chrraces.db2", 0x4F44C796u, kChrRacesFields,
    };

    struct RaceFallbacks {
        Fallback model[2], texture[2];    // by sex
    };

    // The tables are built once, on whichever thread asks first (or the background loader); the others wait.
    // Nothing changes them afterwards, so readers after kBuilt need no lock.
    enum Phase : int { kNotStarted, kBuilding, kBuilt };

    struct Store {
        Status status;
        std::unordered_map<uint32_t, Display> displays;
        std::unordered_map<int32_t, RaceFallbacks> races;

        std::atomic<int> phase{kNotStarted};
        std::mutex mutex;
        std::condition_variable built;
        std::thread* loader = nullptr;   // the background load; never destroyed while it may run
    };

    Store& State() {
        static Store store;
        return store;
    }

    int32_t Signed(uint32_t value) { return static_cast<int32_t>(value); }

    bool LoadTable(Table& table, const Definition& definition, Status& status) {
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        if (!table.Load(definition, &error)) {
            Blizzard::Log::Printf(1, kLog, "%-28s FAILED: %s\n", std::string(definition.name).c_str(), error.c_str());
            if (status.error.empty()) status.error = std::string(definition.name) + ": " + error;
            return false;
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Blizzard::Log::Printf(1, kLog, "%-28s %7u rows  %5u ms\n", std::string(definition.name).c_str(),
            static_cast<unsigned>(table.Rows().size()), static_cast<unsigned>(ms));
        return true;
    }

    void Build(Store& s, const std::vector<uint32_t>& wanted) {
        const auto start = std::chrono::steady_clock::now();
        Status& status = s.status;

        std::unordered_set<uint32_t> want(wanted.begin(), wanted.end());
        std::unordered_map<uint32_t, std::vector<std::pair<uint32_t, uint32_t>>> modelResources;   // resource -> (display, model index)
        std::unordered_set<uint32_t> materials;
        std::unordered_set<uint32_t> helmetVis;

        // ItemDisplayInfo: the displays asked for.
        {
            Table table;
            if (!LoadTable(table, kItemDisplayInfo, status)) return;
            for (const auto& row : table.Rows()) {
                if (!want.count(row.id)) continue;
                Display& d = s.displays[row.id];
                d.id = row.id;
                d.flags = table.Value(row, "Flags");
                for (uint32_t i = 0; i < 2; ++i) {
                    const uint32_t resource = table.Value(row, "ModelResourcesID", i);
                    if (resource) modelResources[resource].emplace_back(row.id, i);
                    d.modelType[i] = Signed(table.Value(row, "ModelType", i));
                    const uint32_t material = table.Value(row, "ModelMaterialResourcesID", i);
                    if (material) {
                        // The model's own skin when ItemDisplayInfoModelMatRes names none (replaced below if it does).
                        Textures t;
                        t.textureType = 2;
                        t.modelIndex = i;
                        t.files.push_back(File{ material });    // a material id for now; files below
                        d.textures.push_back(t);
                        materials.insert(material);
                    }
                }
                for (uint32_t i = 0; i < 6; ++i) {
                    d.geosetGroup[i] = Signed(table.Value(row, "GeosetGroup", i));
                    d.attachmentGeosetGroup[i] = Signed(table.Value(row, "AttachmentGeosetGroup", i));
                }
                for (uint32_t i = 0; i < 2; ++i) {
                    const uint32_t vis = table.Value(row, "HelmetGeosetVis", i);
                    // The visibility row id is kept in the first hide until the hides are read.
                    if (vis) { d.helmetHides[i].push_back(HelmetHide{ Signed(vis), -1 }); helmetVis.insert(vis); }
                }
            }
        }
        for (const uint32_t id : wanted)
            if (!s.displays.count(id)) {
                ++status.missing;
                Blizzard::Log::Printf(1, kLog, "Display %u is not in ItemDisplayInfo.db2\n", static_cast<unsigned>(id));
            }

        // ItemDisplayInfoModelMatRes: the models' textures by type. Where a display has rows, they replace the
        // ModelMaterialResourcesID skins (they include them).
        {
            Table table;
            if (LoadTable(table, kItemDisplayInfoModelMatRes, status)) {
                std::unordered_map<uint32_t, std::vector<Textures>> byDisplay;
                for (const auto& row : table.Rows()) {
                    if (!s.displays.count(row.parentId)) continue;
                    Textures t;
                    const uint32_t material = table.Value(row, "MaterialResourcesID");
                    t.textureType = table.Value(row, "TextureType");
                    t.modelIndex = table.Value(row, "ModelIndex");
                    t.files.push_back(File{ material });
                    materials.insert(material);
                    byDisplay[row.parentId].push_back(t);
                }
                for (auto& [id, textures] : byDisplay) s.displays[id].textures = std::move(textures);
            }
        }

        // ItemDisplayInfoMaterialRes: the body's sections.
        {
            Table table;
            if (LoadTable(table, kItemDisplayInfoMaterialRes, status)) {
                for (const auto& row : table.Rows()) {
                    const auto found = s.displays.find(row.parentId);
                    if (found == s.displays.end()) continue;
                    Section section;
                    section.section = table.Value(row, "ComponentSection");
                    const uint32_t material = table.Value(row, "MaterialResourcesID");
                    section.files.push_back(File{ material });
                    materials.insert(material);
                    found->second.sections.push_back(section);
                }
            }
        }

        // ModelFileData: each resource's files.
        std::unordered_map<uint32_t, std::vector<uint32_t>> resourceFiles;
        std::unordered_set<uint32_t> modelFiles;
        {
            Table table;
            if (LoadTable(table, kModelFileData, status)) {
                for (const auto& row : table.Rows()) {
                    const uint32_t resource = table.Value(row, "ModelResourcesID");
                    if (!modelResources.count(resource)) continue;
                    const uint32_t file = table.Value(row, "FileDataID");
                    resourceFiles[resource].push_back(file ? file : row.id);
                    modelFiles.insert(file ? file : row.id);
                }
            }
        }

        // TextureFileData (the customization tables already hold it): each material's files.
        std::unordered_map<uint32_t, std::vector<uint32_t>> materialFiles;
        std::unordered_set<uint32_t> textureFiles;
        if (const Table* table = tables::Get("texturefiledata")) {
            for (const auto& row : table->Rows()) {
                const uint32_t material = table->Value(row, "MaterialResourcesID");
                if (!materials.count(material)) continue;
                const uint32_t file = table->Value(row, "ID");
                materialFiles[material].push_back(file ? file : row.id);
                textureFiles.insert(file ? file : row.id);
            }
        } else if (status.error.empty()) {
            status.error = "texturefiledata: not loaded (see Logs/RetailTables.log)";
        }

        // ComponentModelFileData / ComponentTextureFileData: who each file is for.
        std::unordered_map<uint32_t, File> modelInfo, textureInfo;
        {
            Table table;
            if (LoadTable(table, kComponentModelFileData, status)) {
                for (const auto& row : table.Rows()) {
                    if (!modelFiles.count(row.id)) continue;
                    File f;
                    f.fileDataId = row.id;
                    f.sex = Signed(table.Value(row, "GenderIndex"));
                    f.classId = Signed(table.Value(row, "ClassID"));
                    f.race = Signed(table.Value(row, "RaceID"));
                    f.position = Signed(table.Value(row, "PositionIndex"));
                    f.described = true;
                    modelInfo[row.id] = f;
                }
            }
        }
        {
            Table table;
            if (LoadTable(table, kComponentTextureFileData, status)) {
                for (const auto& row : table.Rows()) {
                    if (!textureFiles.count(row.id)) continue;
                    File f;
                    f.fileDataId = row.id;
                    f.sex = Signed(table.Value(row, "GenderIndex"));
                    f.classId = Signed(table.Value(row, "ClassID"));
                    f.race = Signed(table.Value(row, "RaceID"));
                    f.described = true;
                    textureInfo[row.id] = f;
                }
            }
        }
        const auto Files = [](const std::vector<uint32_t>* ids, const std::unordered_map<uint32_t, File>& info) {
            std::vector<File> out;
            if (!ids) return out;
            for (const uint32_t id : *ids) {
                const auto found = info.find(id);
                if (found != info.end()) out.push_back(found->second);
                else { File f; f.fileDataId = id; out.push_back(f); }
            }
            return out;
        };
        const auto Of = [](const auto& map, uint32_t key) -> const std::vector<uint32_t>* {
            const auto found = map.find(key);
            return found == map.end() ? nullptr : &found->second;
        };
        for (const auto& [resource, users] : modelResources)
            for (const auto& [display, index] : users)
                s.displays[display].models[index] = Files(Of(resourceFiles, resource), modelInfo);
        for (auto& [id, d] : s.displays) {
            for (auto& t : d.textures) t.files = Files(Of(materialFiles, t.files.front().fileDataId), textureInfo);
            for (auto& section : d.sections) section.files = Files(Of(materialFiles, section.files.front().fileDataId), textureInfo);
        }

        // HelmetGeosetData: the groups each helmet hides, per race.
        {
            std::unordered_map<uint32_t, std::vector<HelmetHide>> byVis;
            Table table;
            if (!helmetVis.empty() && LoadTable(table, kHelmetGeosetData, status)) {
                for (const auto& row : table.Rows()) {
                    if (!helmetVis.count(row.parentId)) continue;
                    byVis[row.parentId].push_back(HelmetHide{ Signed(table.Value(row, "RaceID")),
                                                              Signed(table.Value(row, "HideGeosetGroup")) });
                }
            }
            for (auto& [id, d] : s.displays)
                for (auto& hides : d.helmetHides) {
                    if (hides.empty()) continue;
                    const uint32_t vis = static_cast<uint32_t>(hides.front().race);
                    const auto found = byVis.find(vis);
                    hides = found == byVis.end() ? std::vector<HelmetHide>{} : found->second;
                }
        }

        // ChrRaces: each race's fallbacks (small; kept whole).
        {
            Table table;
            Status ignored;
            if (LoadTable(table, kChrRaces, ignored)) {
                for (const auto& row : table.Rows()) {
                    RaceFallbacks f;
                    const auto Pair = [&](const char* race, const char* sex) {
                        return Fallback{ static_cast<int32_t>(static_cast<int8_t>(table.Value(row, race))),
                                         static_cast<int32_t>(static_cast<int8_t>(table.Value(row, sex))) };
                    };
                    f.model[0] = Pair("MaleModelFallbackRaceID", "MaleModelFallbackSex");
                    f.model[1] = Pair("FemaleModelFallbackRaceID", "FemaleModelFallbackSex");
                    f.texture[0] = Pair("MaleTextureFallbackRaceID", "MaleTextureFallbackSex");
                    f.texture[1] = Pair("FemaleTextureFallbackRaceID", "FemaleTextureFallbackSex");
                    s.races[static_cast<int32_t>(row.id)] = f;
                }
            }
        }

        status.displays = static_cast<uint32_t>(s.displays.size());
        status.loaded = status.error.empty();
        status.milliseconds = static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count());
        Blizzard::Log::Printf(1, kLog, "%u of %u displays loaded in %u ms%s%s\n", static_cast<unsigned>(status.displays),
            static_cast<unsigned>(wanted.size()), static_cast<unsigned>(status.milliseconds),
            status.error.empty() ? "" : "; first error: ", status.error.c_str());
        for (const auto& [id, d] : s.displays) {
            Blizzard::Log::Printf(1, kLog, "  display %u: models %u/%u (type %d/%d), textures %u, sections %u, groups %d %d %d %d %d %d, "
                "attachment groups %d %d %d %d %d %d, helmet hides %u/%u\n", static_cast<unsigned>(id),
                static_cast<unsigned>(d.models[0].size()), static_cast<unsigned>(d.models[1].size()), d.modelType[0], d.modelType[1],
                static_cast<unsigned>(d.textures.size()), static_cast<unsigned>(d.sections.size()),
                d.geosetGroup[0], d.geosetGroup[1], d.geosetGroup[2], d.geosetGroup[3], d.geosetGroup[4], d.geosetGroup[5],
                d.attachmentGeosetGroup[0], d.attachmentGeosetGroup[1], d.attachmentGeosetGroup[2],
                d.attachmentGeosetGroup[3], d.attachmentGeosetGroup[4], d.attachmentGeosetGroup[5],
                static_cast<unsigned>(d.helmetHides[0].size()), static_cast<unsigned>(d.helmetHides[1].size()));
        }
    }

    // Model files: GenderIndex 2 is either sex.
    bool SexFits(const File& f, int32_t sex, int32_t any) { return f.sex == sex || f.sex == any; }

    // Builds the store (called by the one thread that moved the phase to kBuilding) and wakes the waiters.
    void BuildAndPublish(Store& s, const std::vector<uint32_t>& wanted) {
        if (!wanted.empty()) Build(s, wanted);
        else s.status.loaded = true;
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.phase.store(kBuilt, std::memory_order_release);
        }
        s.built.notify_all();
    }

    // Waits while another thread builds. Logs a wait the game felt (the background load not done in time).
    void WaitWhileBuilding(Store& s) {
        if (s.phase.load(std::memory_order_acquire) != kBuilding) return;
        const auto start = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(s.mutex);
        s.built.wait(lock, [&] { return s.phase.load(std::memory_order_acquire) == kBuilt; });
        lock.unlock();
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        Blizzard::Log::Printf(1, kLog, "Waited %u ms for the background load\n", static_cast<unsigned>(ms));
    }

    // The store, built: what the readers use.
    Store& Ready() {
        Store& s = State();
        WaitWhileBuilding(s);
        return s;
    }
}

const Status& Load(const std::vector<uint32_t>& displayIds) {
    Store& s = State();
    int expected = kNotStarted;
    if (s.phase.compare_exchange_strong(expected, kBuilding, std::memory_order_acq_rel))
        BuildAndPublish(s, displayIds);
    else
        WaitWhileBuilding(s);
    return s.status;
}

void LoadInBackground(std::vector<uint32_t> displayIds, void (*setup)()) {
    Store& s = State();
    int expected = kNotStarted;
    if (!s.phase.compare_exchange_strong(expected, kBuilding, std::memory_order_acq_rel)) return;
    Blizzard::Log::Printf(1, kLog, "Loading %u displays in the background\n", static_cast<unsigned>(displayIds.size()));
    s.loader = new std::thread([&s, ids = std::move(displayIds), setup] {
        if (setup) setup();
        BuildAndPublish(s, ids);
    });
}

void Shutdown() {
    Store& s = State();
    if (!s.loader) return;
    if (s.loader->joinable()) s.loader->join();
    delete s.loader;
    s.loader = nullptr;
}

const Status& GetStatus() {
    return Ready().status;
}

const Display* Find(uint32_t displayId) {
    Store& s = Ready();
    const auto found = s.displays.find(displayId);
    return found == s.displays.end() ? nullptr : &found->second;
}

bool RaceFallback(int32_t race, int32_t sex, bool texture, Fallback& fallback) {
    const Store& s = Ready();
    const auto found = s.races.find(race);
    if (found == s.races.end() || sex < 0 || sex > 1) return false;
    fallback = texture ? found->second.texture[sex] : found->second.model[sex];
    return fallback.race > 0;
}

uint32_t PickModel(const std::vector<File>& files, int32_t race, int32_t sex, int32_t classId, int32_t position,
                   const std::vector<Fallback>& fallbacks) {
    std::vector<const File*> candidates;
    for (const File& f : files) {
        if (position >= 0 && f.described && f.position >= 0 && f.position != position) continue;
        if (f.described && f.classId && classId && f.classId != classId) continue;
        candidates.push_back(&f);
    }
    if (candidates.empty()) return 0;
    if (candidates.size() == 1) return candidates.front()->fileDataId;
    const auto ForRace = [&](int32_t wantedRace, int32_t wantedSex) -> uint32_t {
        for (const File* f : candidates) if (f->described && f->race == wantedRace && f->sex == wantedSex) return f->fileDataId;
        for (const File* f : candidates) if (f->described && f->race == wantedRace && SexFits(*f, wantedSex, 2)) return f->fileDataId;
        return 0;
    };
    if (const uint32_t id = ForRace(race, sex)) return id;
    for (const Fallback& fallback : fallbacks)
        if (const uint32_t id = ForRace(fallback.race, fallback.sex)) return id;
    if (const uint32_t id = ForRace(0, sex)) return id;
    for (const File* f : candidates) if (!f->described) return f->fileDataId;
    return candidates.front()->fileDataId;
}

uint32_t PickTexture(const std::vector<File>& files, int32_t race, int32_t sex, int32_t classId,
                     const std::vector<Fallback>& fallbacks) {
    if (files.empty()) return 0;
    if (files.size() == 1) return files.front().fileDataId;
    std::vector<const File*> tagged;
    for (const File& f : files)
        if (f.described && SexFits(f, sex, 3) && (!f.classId || f.classId == classId)) tagged.push_back(&f);
    if (tagged.empty()) {
        for (const File& f : files) if (!f.described) return f.fileDataId;
        return 0;
    }
    const auto RaceRank = [&](int32_t r) {
        if (r == race) return 0;
        for (size_t i = 0; i < fallbacks.size(); ++i) if (fallbacks[i].race == r) return 1 + static_cast<int>(i);
        return r == 0 ? 100 : 1000;
    };
    std::stable_sort(tagged.begin(), tagged.end(), [&](const File* a, const File* b) {
        const int sa = a->sex == sex ? 0 : 1, sb = b->sex == sex ? 0 : 1;
        if (sa != sb) return sa < sb;
        const int ca = classId && a->classId == classId ? 0 : 1, cb = classId && b->classId == classId ? 0 : 1;
        if (ca != cb) return ca < cb;
        return RaceRank(a->race) < RaceRank(b->race);
    });
    return tagged.front()->fileDataId;
}
}
