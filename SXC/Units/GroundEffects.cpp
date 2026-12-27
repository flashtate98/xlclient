// FlashWOW: spell effects on the ground (SXC/Units/GroundEffects.h).

#include "SXC/Units/GroundEffects.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "SXC/Settings/Settings.h"
#include "WoW/Source/DB/Rec/SpellVisualKitModelAttachRec.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::GroundEffects {
namespace {
    std::unordered_map<uint32_t, uint32_t> s_flags;
    std::once_flag s_loaded;

    void Load() {
        void* data = nullptr;
        uint32_t size = 0;

        if (!SFile::LoadFile("DBFilesClient\\SpellVisualKitModelAttachFlags.dbc", &data, &size, 0, nullptr) || !data) {
            return;
        }

        const auto* bytes = static_cast<const uint8_t*>(data);
        uint32_t header[5] = {};

        if (size >= 20 && std::memcmp(bytes, "WDBC", 4) == 0) {
            std::memcpy(header, bytes, sizeof(header));
            const uint32_t rows = header[1], fields = header[2], recordSize = header[3];

            if (fields >= 2 && recordSize == fields * 4 && 20ull + static_cast<uint64_t>(rows) * recordSize <= size) {
                for (uint32_t i = 0; i < rows; ++i) {
                    uint32_t record[2];
                    std::memcpy(record, bytes + 20 + static_cast<size_t>(i) * recordSize, sizeof(record));
                    s_flags[record[0]] = record[1];
                }
            }
        }

        SFile::Unload(data);
    }

    // The floor's height under (x, y), tracing from `top` down to `bottom`; false without one. The flags missiles use to
    // follow the ground (Missile_C: terrain, map objects, doodads).
    bool FloorAt(float x, float y, float top, float bottom, float& z) {
        C3Vector start(x, y, top);
        C3Vector end(x, y, bottom);
        C3Vector hit(0.0f, 0.0f, 0.0f);
        float t = 1.0f;

        if (!World::Intersect(start, end, &hit, &t, 0x111, nullptr)) {
            return false;
        }

        z = hit.z;
        return true;
    }
}

bool Enabled() {
    static SXC::Settings::Bool s_setting("Spells", "GroundEffects", true, "Spell effects on the ground",
        "Retail spell effects marked to lie on the ground (SpellVisualKitModelAttachFlags.dbc, flag 0x20: Thunder Blast's cracks) "
        "are placed on the floor under the caster, and their flat parts painted onto the ground so they follow its slopes and "
        "bumps, instead of a flat sheet at the caster's feet (in the air mid-jump, cut by a slope).");
    return s_setting.Get();
}

uint32_t AttachFlags(uint32_t attachId) {
    std::call_once(s_loaded, Load);
    const auto found = s_flags.find(attachId);
    return found != s_flags.end() ? found->second : 0u;
}

bool OnGround(const SpellVisualKitModelAttachRec* attach) {
    return attach && Enabled() && (AttachFlags(static_cast<uint32_t>(attach->m_id)) & kOnGround);
}

bool Place(C3Vector& position) {
    float ground = 0.0f;

    // From a little above the feet (a unit standing in a building doesn't find the floor above it), 50 yd down (mid-jump,
    // off a ledge).
    if (!FloorAt(position.x, position.y, position.z + 0.75f, position.z - 50.0f, ground)) {
        return false;
    }

    position.z = ground;
    return true;
}

float ProjectionReach(float halfWidth) {
    return halfWidth < 2.0f ? 2.0f : (halfWidth > 12.0f ? 12.0f : halfWidth);
}
}
