#ifndef ENGINE_SOURCE_RETAIL_WEAPONTRAILS_H
#define ENGINE_SOURCE_RETAIL_WEAPONTRAILS_H

#include <cstdint>
#include <vector>

// FlashWOW: Retail's weapon trail timing (WeaponTrailModelDef and WeaponTrailParam, read from patch-z's
// DBFilesClient). A swing animation on a body model names a trail; the trail's rows say which hand draws it, when
// recording starts after the animation does, how long it records, how long each recorded edge lives and how long the
// whole trail takes to fade once recording stops. A swing may record several times (a flurry of cuts, one row each).
namespace Retail::WeaponTrails {

enum Hand : uint8_t { kRight = 0, kLeft = 1, kBoth = 2 };

struct Window {
    uint8_t hand = kBoth;
    uint32_t delayMs = 0;       // after the animation starts
    uint32_t durationMs = 0;    // recording
    uint32_t edgeLifeMs = 0;    // each edge, from when it was recorded
    uint32_t fadeMs = 0;        // the whole trail, once recording stops
};

// The windows Retail records a trail in when this animation plays on this body model (its FileDataID, 0 when not
// known): the model's own row, else the row for any model (ModelFileDataID 0). False when Retail has none, or the
// tables aren't there (then the caller keeps its own timing). Read once, on first use.
bool Find(uint32_t modelFileDataId, uint32_t animId, std::vector<Window>& windows);
// The FileDataID of a model named "retail/<id>.m2", else 0.
uint32_t ModelFileDataId(const char* modelName);

}

#endif
