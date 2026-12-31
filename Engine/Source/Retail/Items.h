#ifndef ENGINE_SOURCE_RETAIL_ITEMS_H
#define ENGINE_SOURCE_RETAIL_ITEMS_H

#include <cstdint>
#include <string>
#include <vector>

// FlashWOW: Retail item displays (ItemDisplayInfo and the tables around it), read from the client's own
// DBFilesClient\*.db2 for the displays a 3.3.5 display is linked to (ItemDisplayInfoRetail.dbc, read by
// RetailCharacter.cpp). Only the rows those displays need are kept: the whole tables are about a million rows.
//
//   ItemDisplayInfo             models (ModelResourcesID -> ModelFileData), their texture (ModelMaterialResourcesID),
//                               geoset groups for the body and for the item's own models, helmet hides
//   ModelFileData               a model resource's files: one per race and sex (ComponentModelFileData)
//   ComponentModelFileData      which race, sex, class and side (shoulders) a model file is for
//   ItemDisplayInfoModelMatRes  the textures of the item's models, by texture type and model
//   ItemDisplayInfoMaterialRes  the textures painted on the body, by section (TextureFileData)
//   ComponentTextureFileData    which race, sex and class a texture file is for
//   HelmetGeosetData            the body's geoset groups a helmet hides, per race
namespace Retail::Items
{
    // A file a model or texture resource offers, and who it is for (0: any race or class; sex 0 male, 1 female,
    // 2 any for models, 3 any for textures; position 0 left, 1 right, -1 either).
    struct File {
        uint32_t fileDataId = 0;
        int32_t race = 0;
        int32_t sex = -1;
        int32_t classId = 0;
        int32_t position = -1;
        bool described = false;    // a ComponentModelFileData / ComponentTextureFileData row was found
    };

    struct Textures {
        uint32_t textureType = 2;   // the model's replaceable texture slot (2: the item's own skin)
        uint32_t modelIndex = 0;    // which of the display's two models
        std::vector<File> files;
    };

    struct Section {
        uint32_t section = 0;       // 0 arm upper, 1 arm lower, 2 hand, 3 torso upper, 4 torso lower, 5 leg upper,
                                    // 6 leg lower, 7 foot (the 3.3.5 sections, in the same order)
        std::vector<File> files;
    };

    struct HelmetHide {
        int32_t race = 0;           // Retail ChrRaces
        int32_t group = 0;          // geoset group hidden (0 the hair: 1-99)
    };

    struct Display {
        uint32_t id = 0;
        uint32_t flags = 0;
        std::vector<File> models[2];
        int32_t modelType[2] = {-1, -1};
        std::vector<Textures> textures;
        std::vector<Section> sections;
        int32_t geosetGroup[6] = {};
        int32_t attachmentGeosetGroup[6] = {};
        std::vector<HelmetHide> helmetHides[2];   // by sex (HelmetGeosetVis)
    };

    struct Status {
        bool loaded = false;
        uint32_t displays = 0;      // asked for and found
        uint32_t missing = 0;       // asked for and not in ItemDisplayInfo.db2
        uint32_t milliseconds = 0;
        std::string error;          // the first table that failed to load
    };

    // Reads the rows these displays need, once: the first call loads, later calls change nothing (the tables
    // are read from the archives, which do not change while the client runs). While a background load runs,
    // waits for it.
    const Status& Load(const std::vector<uint32_t>& displayIds);
    // The same load on a thread of its own, started at client startup so the first character wearing a linked
    // display does not stop the game for it (about 2 s). setup runs first on that thread (its priority). Load,
    // GetStatus, Find and RaceFallback wait for it; it is usually done by the time the login screen is up.
    void LoadInBackground(std::vector<uint32_t> displayIds, void (*setup)() = nullptr);
    // Waits for a background load to end (client shutdown, before the archives close).
    void Shutdown();
    const Status& GetStatus();
    // A loaded display, or null.
    const Display* Find(uint32_t displayId);

    // A race and sex a wearer falls back to.
    struct Fallback {
        int32_t race = 0;
        int32_t sex = 0;
    };

    // ChrRaces' own fallbacks (MaleModelFallbackRaceID / FemaleModelFallbackRaceID and their sexes, and the texture
    // ones): the race and sex whose pieces a race wears when it has none of its own (a female Void Elf wears the
    // female Blood Elf's). False when chrraces.db2 did not load or the race names none.
    bool RaceFallback(int32_t race, int32_t sex, bool texture, Fallback& fallback);

    // The best of a resource's files for a wearer: their race and sex first, then the fallbacks in order, then any
    // race, then the first file. Position -1 takes any side. 0 when there is none.
    uint32_t PickModel(const std::vector<File>& files, int32_t race, int32_t sex, int32_t classId, int32_t position,
                       const std::vector<Fallback>& fallbacks);
    // The same for a texture: the wearer's sex or any, their class or any; ranked by sex, class, then race.
    uint32_t PickTexture(const std::vector<File>& files, int32_t race, int32_t sex, int32_t classId,
                         const std::vector<Fallback>& fallbacks);
}

#endif
