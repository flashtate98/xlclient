// SXC: how NPCs with a CreatureDisplayInfoExtra row look (SXC/Units/NpcLook.h).
#include "SXC/Units/NpcLook.h"

#include "SXC/Settings/Settings.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"

#include <cstring>
#include <mutex>
#include <unordered_map>

namespace SXC::Units {
    bool IgnoreBakedNpcTextures() {
        static SXC::Settings::Bool s_setting("Units", "IgnoreBakedNpcTextures", false, "Ignore baked NPC textures",
                                             "NPCs dressed like players: skin, face and hair from their CreatureDisplayInfoExtra row with "
                                             "their items' textures composited on top, instead of the row's low-resolution baked "
                                             "texture. Rows without a BakeName work too. Costs a texture composite per NPC. Applies to "
                                             "NPCs as they load (out of range and back, or relog).");
        return s_setting.Get();
    }

    bool RetailNpcModels() {
        static SXC::Settings::Bool s_setting("Units", "RetailNpcModels", false, "Retail NPC models",
                                             "NPCs drawn like players of their race: the Retail body with the Retail customization choices "
                                             "of their CreatureDisplayInfoExtra row (NpcCustomization.dbc), their items composited on top, "
                                             "instead of the 3.3.5 model and its baked texture. NPCs without a row keep the old look. "
                                             "Takes effect after a restart.");
        // Read once: a unit's model and its character are built at different times, and both must agree.
        static const bool s_on = s_setting.Get();
        return s_on;
    }

    namespace {
        std::unordered_map<uint32_t, RetailNpcLook> s_looks;
        std::once_flag s_loaded;

        void Load() {
            void* data = nullptr;
            uint32_t size = 0;

            if (!SFile::LoadFile("DBFilesClient\\NpcCustomization.dbc", &data, &size, 0, nullptr) || !data) {
                return;
            }

            const auto* bytes = static_cast<const uint8_t*>(data);
            uint32_t header[5] = {};

            if (size >= 20 && std::memcmp(bytes, "WDBC", 4) == 0) {
                std::memcpy(header, bytes, sizeof(header));
                const uint32_t rows = header[1], fields = header[2], recordSize = header[3];

                if (fields >= 3 && recordSize == fields * 4 && 20ull + static_cast<uint64_t>(rows) * recordSize <= size) {
                    std::vector<uint32_t> record(fields);

                    for (uint32_t i = 0; i < rows; ++i) {
                        std::memcpy(record.data(), bytes + 20 + static_cast<size_t>(i) * recordSize, recordSize);
                        const uint32_t count = record[2] < fields - 3 ? record[2] : fields - 3;
                        RetailNpcLook& look = s_looks[record[0]];
                        look.chrModel = record[1];
                        look.choices.assign(record.begin() + 3, record.begin() + 3 + count);
                    }
                }
            }

            SFile::Unload(data);
        }
    }

    const RetailNpcLook* RetailNpcLookFor(uint32_t extraId) {
        if (!extraId || !RetailNpcModels()) {
            return nullptr;
        }

        std::call_once(s_loaded, Load);
        const auto found = s_looks.find(extraId);
        return found != s_looks.end() && found->second.chrModel ? &found->second : nullptr;
    }
}
