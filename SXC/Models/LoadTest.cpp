// FlashWOW's model load test (SXC/Models/LoadTest.h).

#include "SXC/Models/LoadTest.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "Engine/Source/ConsoleBase/IConsole.h"
#include "Engine/Source/Model2/M2Cache.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Log.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#if defined(WOWDECOMP_RETAIL_MODELS)
#include "Engine/Source/Retail/LocalSource.h"
#include "Engine/Source/Retail/RetailModel.h"
#endif

namespace SXC::Models {
namespace {
    using Clock = std::chrono::steady_clock;

    constexpr size_t kInFlight = 8;             // models loading at once
    constexpr size_t kStartsPerFrame = 4;       // new loads begun in one frame
    constexpr double kTimeoutSeconds = 15.0;    // a model or its skin not ready by then is reported as stuck

    enum class Result { Loaded, NotOpened, ModelFailed, SkinStuck, ModelStuck };

    const char* ResultName(Result result) {
        switch (result) {
            case Result::Loaded: return "loaded";
            case Result::NotOpened: return "not opened";
            case Result::ModelFailed: return "model failed";
            case Result::SkinStuck: return "skin not loaded";
            case Result::ModelStuck: return "model not loaded";
        }
        return "?";
    }

    struct Entry {
        std::string name;                       // the client's name, as asked for
        std::string key;                        // lower case, '\' separators, extension dropped: matches messages
        bool retail = false;
        bool native = false;                    // FlashWOW: read by the engine itself ([Models] NativeM2)
        uint32_t fixes = 0;                     // the transitional fixes it still needed (Retail::TransitionalFix)
        CM2Shared* shared = nullptr;
        Clock::time_point started;
        Result result = Result::Loaded;
        double seconds = 0.0;
        // Counts once loaded.
        uint32_t version = 0, bones = 0, sequences = 0, external = 0, vertices = 0, textures = 0, particles = 0,
                 ribbons = 0, skins = 0;
        std::vector<std::string> messages;
    };

    struct Run {
        bool active = false;
        std::string source;
        std::deque<Entry> pending;              // not begun
        std::vector<Entry> loading;
        std::vector<Entry> done;
        std::vector<std::string> unmatched;     // messages naming no model of the run
        Clock::time_point started;
    } s_run;

    std::mutex s_messagesLock;
    std::vector<std::string> s_messages;        // filled by the listener (any thread), drained by the pump

    void Listen(const char* message) {
        std::lock_guard<std::mutex> lock(s_messagesLock);
        if (s_messages.size() < 100000) s_messages.emplace_back(message);
    }

    std::string KeyOf(std::string name) {
        for (char& c : name) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        const size_t dot = name.find_last_of('.');
        const size_t slash = name.find_last_of('\\');
        if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) name.erase(dot);
        return name;
    }

    std::string Lower(std::string text) {
        for (char& c : text) c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }

    // The client's name for a file on disk: its path after the patch folder (*.mpq) it sits in, else after `root`.
    std::string ClientName(const std::filesystem::path& file, const std::filesystem::path& root) {
        std::vector<std::string> parts;
        for (const auto& part : file) parts.push_back(part.string());
        size_t from = parts.size();
        for (size_t i = parts.size(); i-- > 0;) {
            const std::string lower = Lower(parts[i]);
            if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".mpq") == 0) {
                from = i + 1;
                break;
            }
        }
        std::string name;
        if (from < parts.size()) {
            for (size_t i = from; i < parts.size(); ++i) name += (name.empty() ? "" : "\\") + parts[i];
            return name;
        }
        std::error_code error;
        name = std::filesystem::relative(file, root, error).string();
        std::replace(name.begin(), name.end(), '/', '\\');
        return name;
    }

    void Add(const std::string& name) {
        Entry entry;
        entry.name = name;
        entry.key = KeyOf(name);
#if defined(WOWDECOMP_RETAIL_MODELS)
        entry.retail = Retail::Source().Handles(name.c_str());
#endif
        s_run.pending.push_back(std::move(entry));
    }

    // Hands each message to the models whose name it holds (the whole client name, else the file name).
    void DrainMessages() {
        std::vector<std::string> messages;
        {
            std::lock_guard<std::mutex> lock(s_messagesLock);
            messages.swap(s_messages);
        }
        for (const std::string& message : messages) {
            const std::string lower = Lower(message);
            bool matched = false;
            auto offer = [&](std::vector<Entry>& list) {
                for (Entry& entry : list) {
                    if (lower.find(entry.key) == std::string::npos) continue;
                    if (entry.messages.size() < 32) entry.messages.push_back(message);
                    matched = true;
                }
            };
            offer(s_run.loading);
            if (!matched) offer(s_run.done);
            if (!matched) {
                // By file name only (a skin or .anim message names its own file beside the model).
                for (Entry& entry : s_run.loading) {
                    const size_t slash = entry.key.find_last_of('\\');
                    const std::string file = entry.key.substr(slash == std::string::npos ? 0 : slash + 1);
                    if (file.size() < 3 || lower.find(file) == std::string::npos) continue;
                    if (entry.messages.size() < 32) entry.messages.push_back(message);
                    matched = true;
                }
            }
            if (!matched && s_run.unmatched.size() < 1000) s_run.unmatched.push_back(message);
        }
    }

    void Finish(Entry& entry, Result result) {
        entry.result = result;
        entry.seconds = std::chrono::duration<double>(Clock::now() - entry.started).count();
        if (CM2Shared* shared = entry.shared) {
            entry.native = shared->SxcReadNatively();
            entry.fixes = shared->SxcTransitionalFixes();
            if (result == Result::Loaded && shared->m_data) {
                const M2Data& data = *shared->m_data;
                entry.version = data.m_version;
                entry.bones = data.m_bones.m_count;
                entry.sequences = data.m_sequences.m_count;
                for (uint32_t i = 0; i < data.m_sequences.m_count; ++i)
                    if (!(data.m_sequences[i].m_flags & 0x20)) ++entry.external;
                entry.vertices = data.m_vertices.m_count;
                entry.textures = data.m_textures.m_count;
                entry.particles = data.m_particles.m_count;
                entry.ribbons = data.m_ribbons.m_count;
                entry.skins = data.m_numSkinProfiles;
            }
            shared->Release();
            entry.shared = nullptr;
        }
    }

    // How a model was read: "native", "converter" (a retail model the file layer converted), or "" (3.3.5's own).
    const char* PathName(const Entry& entry) {
        return entry.native ? "native" : entry.retail ? "converter" : "";
    }

    std::string FixNames(uint32_t fixes) {
#if defined(WOWDECOMP_RETAIL_MODELS)
        return Retail::TransitionalFixNames(fixes);
#else
        (void)fixes;
        return std::string();
#endif
    }

    std::string Csv(const std::string& text) {
        std::string out = "\"";
        for (char c : text) out += c == '"' ? std::string("\"\"") : std::string(1, c);
        return out + "\"";
    }

    void WriteReport() {
        std::error_code ignored;
        std::filesystem::create_directories("Logs", ignored);
        std::map<std::string, size_t> counts;
        std::map<std::string, size_t> reasons;     // the first message of each failure, by count
        size_t retail = 0, retailLoaded = 0, native = 0, nativeLoaded = 0;
        std::map<uint32_t, size_t> fixCounts;      // by fix, the natively read models that still needed it
        for (const Entry& entry : s_run.done) {
            ++counts[ResultName(entry.result)];
            if (entry.retail) {
                ++retail;
                if (entry.result == Result::Loaded) ++retailLoaded;
            }
            if (entry.native) {
                ++native;
                if (entry.result == Result::Loaded) ++nativeLoaded;
                for (uint32_t bit = 1; bit; bit <<= 1)
                    if (entry.fixes & bit) ++fixCounts[bit];
            }
            if (entry.result != Result::Loaded)
                ++reasons[entry.messages.empty() ? std::string("(no message)") : entry.messages.front()];
        }
        const double seconds = std::chrono::duration<double>(Clock::now() - s_run.started).count();

        std::ofstream log("Logs/M2LoadTest.log", std::ios::trunc);
        log << "Model load test: " << s_run.source << "\n";
        log << s_run.done.size() << " model(s) in " << seconds << " s";
        for (const auto& [name, count] : counts) log << "; " << count << " " << name;
        log << "\n" << retail << " read by the Retail loader, " << retailLoaded << " of them loaded\n";
        // FlashWOW (native M2 reading): which path read them, and the transitional fixes still in use. Each phase
        // should shorten this list; a fix at 0 can be retired.
        log << native << " read natively (" << nativeLoaded << " loaded), " << (retail - native) << " by the converter\n";
        if (native) {
            log << "Transitional fixes the native models still needed:";
            if (fixCounts.empty()) log << " none";
            for (const auto& [bit, count] : fixCounts) log << "\n  " << count << " x " << FixNames(bit);
            log << "\n";
        }
        log << "\n";
        if (!reasons.empty()) {
            std::vector<std::pair<size_t, std::string>> sorted;
            for (const auto& [reason, count] : reasons) sorted.emplace_back(count, reason);
            std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
            log << "Failures by first message:\n";
            for (const auto& [count, reason] : sorted) log << "  " << count << " x " << reason << "\n";
            log << "\n";
        }
        log << "Failures:\n";
        for (const Entry& entry : s_run.done) {
            if (entry.result == Result::Loaded) continue;
            log << "  " << entry.name << " [" << ResultName(entry.result) << (entry.retail ? ", Retail" : "")
                << (*PathName(entry) ? ", " : "") << PathName(entry) << "]\n";
            for (const std::string& message : entry.messages) log << "      " << message << "\n";
        }
        log << "\nLoaded:\n";
        for (const Entry& entry : s_run.done) {
            if (entry.result != Result::Loaded) continue;
            char line[512];
            snprintf(line, sizeof(line),
                     "  %s [v%u%s%s%s] bones %u, sequences %u (%u external), vertices %u, textures %u, particles %u, "
                     "ribbons %u, skins %u, %.2f s\n",
                     entry.name.c_str(), entry.version, entry.retail ? ", Retail" : "", *PathName(entry) ? ", " : "",
                     PathName(entry), entry.bones, entry.sequences,
                     entry.external, entry.vertices, entry.textures, entry.particles, entry.ribbons, entry.skins,
                     entry.seconds);
            log << line;
            if (entry.native) log << "      transitional: " << (entry.fixes ? FixNames(entry.fixes) : std::string("none")) << "\n";
            for (const std::string& message : entry.messages) log << "      " << message << "\n";
        }
        if (!s_run.unmatched.empty()) {
            log << "\nMessages naming no model of the run:\n";
            for (const std::string& message : s_run.unmatched) log << "  " << message << "\n";
        }

        std::ofstream csv("Logs/M2LoadTest.csv", std::ios::trunc);
        csv << "model,result,retail,path,version,bones,sequences,external,vertices,textures,particles,ribbons,skins,"
               "seconds,transitional,first_message\n";
        for (const Entry& entry : s_run.done) {
            csv << Csv(entry.name) << "," << ResultName(entry.result) << "," << (entry.retail ? 1 : 0) << ","
                << PathName(entry) << "," << entry.version << "," << entry.bones << "," << entry.sequences << "," << entry.external << ","
                << entry.vertices << "," << entry.textures << "," << entry.particles << "," << entry.ribbons << ","
                << entry.skins << "," << entry.seconds << "," << Csv(FixNames(entry.fixes)) << ","
                << Csv(entry.messages.empty() ? std::string() : entry.messages.front()) << "\n";
        }

        std::string summary = std::to_string(s_run.done.size()) + " model(s)";
        for (const auto& [name, count] : counts) summary += ", " + std::to_string(count) + " " + name;
        if (native) summary += "; " + std::to_string(native) + " native";
        ConsolePrintf("m2LoadTest: %s (Logs\\M2LoadTest.log, Logs\\M2LoadTest.csv)", summary.c_str());
    }

    void Stop(bool report) {
        for (Entry& entry : s_run.loading) {
            Finish(entry, Result::ModelStuck);
            s_run.done.push_back(std::move(entry));
        }
        s_run.loading.clear();
        DrainMessages();
        M2LogSink() = nullptr;
        if (report) WriteReport();
        s_run = Run();
        std::lock_guard<std::mutex> lock(s_messagesLock);
        s_messages.clear();
    }
}

int32_t CCommand_M2LoadTest(const char*, const char* arguments) {
    std::string argument = arguments ? arguments : "";
    while (!argument.empty() && std::isspace(static_cast<unsigned char>(argument.back()))) argument.pop_back();
    while (!argument.empty() && std::isspace(static_cast<unsigned char>(argument.front()))) argument.erase(0, 1);
    if (argument.size() >= 2 && argument.front() == '"' && argument.back() == '"') argument = argument.substr(1, argument.size() - 2);

    if (argument == "stop") {
        if (!s_run.active) {
            ConsolePrintf("m2LoadTest: nothing running");
            return 1;
        }
        ConsolePrintf("m2LoadTest: stopped; reporting what finished");
        s_run.pending.clear();
        Stop(true);
        return 1;
    }
    if (argument.empty()) {
        ConsolePrintf("Usage: m2LoadTest <list.txt | folder | model.m2>, or m2LoadTest stop");
        return 1;
    }
    if (s_run.active) {
        ConsolePrintf("m2LoadTest: a run is going (%u left); m2LoadTest stop ends it",
                      static_cast<unsigned>(s_run.pending.size() + s_run.loading.size()));
        return 1;
    }

    s_run = Run();
    s_run.source = argument;
    const std::filesystem::path path(argument);
    std::error_code error;
    const std::string lower = Lower(argument);
    const auto endsWith = [&](const char* tail) {
        const size_t n = strlen(tail);
        return lower.size() >= n && lower.compare(lower.size() - n, n, tail) == 0;
    };

    if (std::filesystem::is_directory(path, error)) {
        for (auto it = std::filesystem::recursive_directory_iterator(path, error);
             it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
            if (error) break;
            if (!it->is_regular_file(error)) continue;
            if (Lower(it->path().extension().string()) != ".m2") continue;
            Add(ClientName(it->path(), path));
        }
    } else if (endsWith(".txt")) {
        std::ifstream list(path);
        if (!list) {
            ConsolePrintf("m2LoadTest: can't read %s", argument.c_str());
            return 1;
        }
        std::string line;
        while (std::getline(list, line)) {
            while (!line.empty() && (line.back() == '\r' || std::isspace(static_cast<unsigned char>(line.back())))) line.pop_back();
            size_t start = 0;
            while (start < line.size() && std::isspace(static_cast<unsigned char>(line[start]))) ++start;
            line = line.substr(start);
            if (line.empty() || line[0] == '#') continue;
            const std::filesystem::path file(line);
            Add(std::filesystem::is_regular_file(file, error) ? ClientName(file, file.parent_path()) : line);
        }
    } else {
        Add(std::filesystem::is_regular_file(path, error) ? ClientName(path, path.parent_path()) : argument);
    }

    if (s_run.pending.empty()) {
        ConsolePrintf("m2LoadTest: no models found in %s", argument.c_str());
        s_run = Run();
        return 1;
    }
    {
        std::lock_guard<std::mutex> lock(s_messagesLock);
        s_messages.clear();
    }
    M2LogSink() = &Listen;
    s_run.active = true;
    s_run.started = Clock::now();
    ConsolePrintf("m2LoadTest: %u model(s) from %s; loading in the world", static_cast<unsigned>(s_run.pending.size()),
                  argument.c_str());
    return 1;
}

void LoadTestPump(CM2Scene* scene) {
    if (!s_run.active || !scene || !scene->m_cache) return;

    for (size_t started = 0; started < kStartsPerFrame && s_run.loading.size() < kInFlight && !s_run.pending.empty(); ++started) {
        Entry entry = std::move(s_run.pending.front());
        s_run.pending.pop_front();
        entry.started = Clock::now();
        entry.shared = scene->m_cache->CreateShared(entry.name.c_str(), 0);
        if (!entry.shared) {
            Finish(entry, Result::NotOpened);
            s_run.done.push_back(std::move(entry));
            continue;
        }
        s_run.loading.push_back(std::move(entry));
    }

    DrainMessages();

    // The model is ready with flag 1 (FinishLoading) and its skin with flag 2 (the skin profile); a model whose read
    // ended without flag 1 failed. Anything not ready by the timeout is reported as stuck.
    for (size_t i = 0; i < s_run.loading.size();) {
        Entry& entry = s_run.loading[i];
        CM2Shared* shared = entry.shared;
        const double age = std::chrono::duration<double>(Clock::now() - entry.started).count();
        bool finished = true;
        if ((shared->m_flags & 1) && (shared->m_flags & 2)) Finish(entry, Result::Loaded);
        else if (!(shared->m_flags & 1) && !shared->m_asyncObject) Finish(entry, Result::ModelFailed);
        else if (age > kTimeoutSeconds) Finish(entry, (shared->m_flags & 1) ? Result::SkinStuck : Result::ModelStuck);
        else finished = false;

        if (!finished) {
            ++i;
            continue;
        }
        s_run.done.push_back(std::move(entry));
        s_run.loading.erase(s_run.loading.begin() + static_cast<std::ptrdiff_t>(i));
    }

    if (s_run.pending.empty() && s_run.loading.empty()) Stop(true);
    else if (s_run.done.size() % 250 == 0 && !s_run.done.empty()) {
        static size_t s_lastShown;
        if (s_lastShown != s_run.done.size()) {
            s_lastShown = s_run.done.size();
            ConsolePrintf("m2LoadTest: %u done, %u left", static_cast<unsigned>(s_run.done.size()),
                          static_cast<unsigned>(s_run.pending.size() + s_run.loading.size()));
        }
    }
}

}
