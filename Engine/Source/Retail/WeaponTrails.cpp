#include "Engine/Source/Retail/WeaponTrails.h"

#include "Engine/Source/BlizzardCore/Source/System/Log/Log.h"
#include "Engine/Source/Retail/Db2.h"
#include "Engine/Source/Retail/SourceContext.h"

#include <algorithm>
#include <charconv>
#include <set>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <unordered_map>

namespace Retail::WeaponTrails {

namespace {

constexpr const char* kLog = "Logs/WeaponTrails.log";

using Retail::Db2::Definition;
using Retail::Db2::Field;
using Retail::Db2::Table;

// Field names after the community definitions (WoWDBDefs) where they agree with the values; the row's parent is the
// AnimationData ID (ModelDef) or the WeaponTrail ID (Param).
constexpr Field kModelDefFields[] = { { "LowDefModelFileID" }, { "WeaponTrailID" } };
constexpr Definition kModelDef{
    "weapontrailmodeldef", "DBFilesClient\\weapontrailmodeldef.db2", 0x0E7C9A0Cu, kModelDefFields,
};
// Duration, FadeOutTime, EdgeLifeSpan and InitialDelay are seconds (floats); SmoothSampleAngle is 60 everywhere.
constexpr Field kParamFields[] = {
    { "Hand" }, { "Duration" }, { "FadeOutTime" }, { "EdgeLifeSpan" }, { "InitialDelay" }, { "SmoothSampleAngle" },
    { "OverrideAttachTop" }, { "OverrideAttachBot" }, { "Flags" },
};
constexpr Definition kParam{
    "weapontrailparam", "DBFilesClient\\weapontrailparam.db2", 0x17D0C0A3u, kParamFields,
};

struct Store {
    bool tried = false;
    bool loaded = false;
    std::map<std::pair<uint32_t, uint32_t>, uint32_t> trails;     // (model, animation) -> trail
    std::unordered_map<uint32_t, std::vector<Window>> windows;   // trail -> its windows
    std::set<std::pair<uint32_t, uint32_t>> reported;              // (model, animation) logged once
};

float Float(uint32_t bits) {
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return std::isfinite(value) && value > 0.0f ? value : 0.0f;
}

uint32_t Ms(uint32_t bits) {
    return static_cast<uint32_t>(std::lround(Float(bits) * 1000.0f));
}

Store& Loaded() {
    static Store store;
    if (store.tried) return store;
    store.tried = true;
    Table modelDef, param;
    std::string error;
    if (!modelDef.Load(kModelDef, &error) || !param.Load(kParam, &error)) {
        Blizzard::Log::Printf(1, kLog, "Retail weapon trail timing not loaded (%s); trails keep their own timing\n", error.c_str());
        return store;
    }
    for (const auto& row : modelDef.Rows())
        store.trails[{ modelDef.Value(row, "LowDefModelFileID"), row.parentId }] = modelDef.Value(row, "WeaponTrailID");
    for (const auto& row : param.Rows()) {
        Window window;
        const uint32_t hand = param.Value(row, "Hand");
        window.hand = static_cast<uint8_t>(hand <= kBoth ? hand : kBoth);
        window.durationMs = Ms(param.Value(row, "Duration"));
        window.fadeMs = Ms(param.Value(row, "FadeOutTime"));
        window.edgeLifeMs = Ms(param.Value(row, "EdgeLifeSpan"));
        window.delayMs = Ms(param.Value(row, "InitialDelay"));
        if (window.durationMs) store.windows[row.parentId].push_back(window);
    }
    for (auto& [trail, list] : store.windows)
        std::sort(list.begin(), list.end(), [](const Window& a, const Window& b) { return a.delayMs < b.delayMs; });
    store.loaded = true;
    Blizzard::Log::Printf(1, kLog, "Retail weapon trail timing: %u swings, %u trails with windows\n",
        static_cast<unsigned>(store.trails.size()), static_cast<unsigned>(store.windows.size()));
    return store;
}

}

bool Find(uint32_t modelFileDataId, uint32_t animId, std::vector<Window>& windows) {
    windows.clear();
    Store& store = Loaded();
    if (!store.loaded || !animId) return false;
    auto trail = store.trails.end();
    if (modelFileDataId) trail = store.trails.find({ modelFileDataId, animId });
    if (trail == store.trails.end()) trail = store.trails.find({ 0u, animId });
    const auto found = trail == store.trails.end() ? store.windows.end() : store.windows.find(trail->second);
    if (found != store.windows.end()) windows = found->second;

    // What each swing got, once per model and animation: the windows, or that Retail has none (the kit's own timing).
    if (store.reported.insert({ modelFileDataId, animId }).second) {
        std::string text;
        for (const Window& w : windows) {
            char part[96];
            std::snprintf(part, sizeof(part), " [%s, after %u ms, record %u ms, edges %u ms, fade %u ms]",
                w.hand == kRight ? "right hand" : w.hand == kLeft ? "left hand" : "both hands", static_cast<unsigned>(w.delayMs),
                static_cast<unsigned>(w.durationMs), static_cast<unsigned>(w.edgeLifeMs), static_cast<unsigned>(w.fadeMs));
            text += part;
        }
        if (windows.empty())
            Blizzard::Log::Printf(1, kLog, "Animation %u on model %u: no Retail timing (the kit's own)\n",
                static_cast<unsigned>(animId), static_cast<unsigned>(modelFileDataId));
        else
            Blizzard::Log::Printf(1, kLog, "Animation %u on model %u: trail %u%s\n", static_cast<unsigned>(animId),
                static_cast<unsigned>(modelFileDataId), static_cast<unsigned>(trail->second), text.c_str());
    }
    return !windows.empty();
}

uint32_t ModelFileDataId(const char* modelName) {
    const char* prefix = Retail::SourcePrefix();
    const size_t length = std::strlen(prefix);
    if (!modelName) return 0;
    for (size_t i = 0; i < length; ++i) {
        const char c = modelName[i];
        if (!c || (std::tolower(static_cast<unsigned char>(c)) != prefix[i] && !(prefix[i] == '/' && c == '\\'))) return 0;
    }
    uint32_t id = 0;
    const char* digits = modelName + length;
    const auto result = std::from_chars(digits, digits + std::strlen(digits), id);
    return result.ec == std::errc() ? id : 0;
}

}
