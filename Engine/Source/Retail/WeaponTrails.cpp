#include "Engine/Source/Retail/WeaponTrails.h"

#include "Engine/Source/BlizzardCore/Source/System/Log/Log.h"
#include "Engine/Source/Retail/Db2.h"
#include "Engine/Source/Retail/SourceContext.h"

#include <algorithm>
#include <charconv>
#include <set>
#ifdef _WIN32
#include <windows.h>
#endif

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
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

// A trails.csv row: the hand, and the times when it gives them.
struct Override {
    uint8_t hand = kBoth;
    bool timed = false;
    Window window;
};

struct Store {
    bool tried = false;
    bool loaded = false;
    std::unordered_map<uint32_t, std::vector<Override>> overrides;   // animation -> trails.csv rows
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

std::filesystem::path OverridesPath() {
#ifdef _WIN32
    char exe[MAX_PATH];
    const DWORD length = GetModuleFileNameA(nullptr, exe, sizeof(exe));
    if (length && length < sizeof(exe)) {
        const auto beside = std::filesystem::path(exe).parent_path() / "Data" / "Retail" / "trails.csv";
        std::error_code code;
        if (std::filesystem::exists(beside, code)) return beside;
    }
#endif
    return std::filesystem::path("Data") / "Retail" / "trails.csv";
}

bool HandOf(std::string text, uint8_t& hand) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (text == "right" || text == "main" || text == "mainhand" || text == "0") hand = kRight;
    else if (text == "left" || text == "off" || text == "offhand" || text == "1") hand = kLeft;
    else if (text == "both" || text == "2") hand = kBoth;
    else return false;
    return true;
}

// trails.csv: "animation;hand;delay;record;edges;fade", ';' or ',' between fields; lines that don't start with an
// animation number (a header, '#' notes) are skipped. A row is timed when it gives the record time.
void LoadOverrides(Store& store) {
    const std::filesystem::path path = OverridesPath();
    std::ifstream file(path);
    if (!file) return;
    std::string line;
    uint32_t rows = 0, skipped = 0;
    while (std::getline(file, line)) {
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.erase(hash);
        for (char& c : line) if (c == ';' || c == ',') c = ' ';
        std::istringstream fields(line);
        uint32_t anim = 0;
        std::string handText;
        if (!(fields >> anim)) continue;
        Override row;
        if (!(fields >> handText) || !HandOf(handText, row.hand)) { ++skipped; continue; }
        uint32_t times[4] = {};
        uint32_t given = 0;
        while (given < 4 && (fields >> times[given])) ++given;
        row.window.hand = row.hand;
        if (given >= 2) {
            row.timed = true;
            row.window.delayMs = times[0];
            row.window.durationMs = times[1];
            row.window.edgeLifeMs = given >= 3 ? times[2] : 0;
            row.window.fadeMs = given >= 4 ? times[3] : 0;
        }
        store.overrides[anim].push_back(row);
        ++rows;
    }
    Blizzard::Log::Printf(1, kLog, "%s: %u rows%s\n", path.string().c_str(), static_cast<unsigned>(rows),
        skipped ? " (some skipped: a hand is right, left or both)" : "");
}

Store& Loaded() {
    static Store store;
    if (store.tried) return store;
    store.tried = true;
    LoadOverrides(store);
    Table modelDef, param;
    std::string error;
    if (!modelDef.Load(kModelDef, &error) || !param.Load(kParam, &error)) {
        Blizzard::Log::Printf(1, kLog, "Retail weapon trail timing not loaded (%s); trails keep their own timing\n", error.c_str());
        store.loaded = true;   // trails.csv still applies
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

    // trails.csv: timed rows replace the windows; a row with a hand only moves them (or the kit's timing) to that hand.
    const char* source = "Retail";
    if (const auto ours = store.overrides.find(animId); ours != store.overrides.end()) {
        std::vector<Window> timed;
        for (const Override& row : ours->second)
            if (row.timed) timed.push_back(row.window);
        if (!timed.empty()) {
            std::sort(timed.begin(), timed.end(), [](const Window& a, const Window& b) { return a.delayMs < b.delayMs; });
            windows = std::move(timed);
            source = "trails.csv";
        } else {
            const uint8_t hand = ours->second.front().hand;
            if (windows.empty()) windows.push_back(Window{});   // the kit's timing
            for (Window& window : windows) window.hand = hand;
            source = found != store.windows.end() ? "Retail, hand from trails.csv" : "the kit's, hand from trails.csv";
        }
    }

    // What each swing got, once per model and animation: the windows, or that Retail has none (the kit's own timing).
    if (store.reported.insert({ modelFileDataId, animId }).second) {
        std::string text;
        for (const Window& w : windows) {
            char part[96];
            const char* hand = w.hand == kRight ? "right hand" : w.hand == kLeft ? "left hand" : "both hands";
            if (w.durationMs)
                std::snprintf(part, sizeof(part), " [%s, after %u ms, record %u ms, edges %u ms, fade %u ms]", hand,
                    static_cast<unsigned>(w.delayMs), static_cast<unsigned>(w.durationMs),
                    static_cast<unsigned>(w.edgeLifeMs ? w.edgeLifeMs : kDefaultEdgeLifeMs),
                    static_cast<unsigned>(w.fadeMs ? w.fadeMs : kDefaultFadeMs));
            else
                std::snprintf(part, sizeof(part), " [%s, the kit's duration]", hand);
            text += part;
        }
        if (windows.empty())
            Blizzard::Log::Printf(1, kLog, "Animation %u on model %u: no Retail timing (the kit's own)\n",
                static_cast<unsigned>(animId), static_cast<unsigned>(modelFileDataId));
        else
            Blizzard::Log::Printf(1, kLog, "Animation %u on model %u (%s):%s\n", static_cast<unsigned>(animId),
                static_cast<unsigned>(modelFileDataId), source, text.c_str());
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
