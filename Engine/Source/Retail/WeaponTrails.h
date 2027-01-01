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

// A trail with no timing of its own keeps these (Retail's usual).
constexpr uint32_t kDefaultEdgeLifeMs = 200;
constexpr uint32_t kDefaultFadeMs = 150;

struct Window {
    uint8_t hand = kBoth;
    uint32_t delayMs = 0;       // after the animation starts
    uint32_t durationMs = 0;    // recording; 0: the kit's duration (a trails.csv row with a hand only)
    uint32_t edgeLifeMs = 0;    // each edge, from when it was recorded; 0: kDefaultEdgeLifeMs
    uint32_t fadeMs = 0;        // the whole trail, once recording stops; 0: kDefaultFadeMs
};

// The windows a trail records in when this animation plays on this body model (its FileDataID, 0 when not known).
// Retail's: the model's own row, else the row for any model (ModelFileDataID 0). Then ours, Data\Retail\trails.csv
// beside the executable, rows "animation;hand;delay;record;edges;fade" (hand right, left or both; times in ms, the
// four optional): a row with a hand only moves the trail to that hand and keeps the timing (Retail's, or the kit's
// when Retail has none); rows with times replace Retail's for that animation, one window each. False when neither
// has the animation (then the caller keeps its own timing). Both are read once, on first use.
bool Find(uint32_t modelFileDataId, uint32_t animId, std::vector<Window>& windows);
// The FileDataID of a model named "retail/<id>.m2", else 0.
uint32_t ModelFileDataId(const char* modelName);

}

#endif
