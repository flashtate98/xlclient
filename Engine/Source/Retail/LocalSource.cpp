#include "Engine/Source/Retail/LocalSource.h"
#include "Engine/Source/Retail/RetailModel.h"
#include "Engine/Source/Retail/RetailWmo.h"
#include <cctype>
#include <cstdarg>
#include "Engine/Source/Model2/M2Log.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/BlizzardCore/Source/System/Log/Log.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#endif
#include "SXC/Profiler/Profiler.h"  // SXC: the frame profiler's loading rows
#include "SXC/Settings/Settings.h"  // FlashWOW: [Models] NativeM2

namespace Retail {
namespace {

constexpr uint32_t kMaxFileSize = 128 * 1024 * 1024;
constexpr const char* kLog = "Logs/RetailModels.log";

// A line of RetailModels.log, also handed to the model load listener (M2LogSink: FlashWOW's load test).
void LogLine(const char* format, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);
    Blizzard::Log::Printf(1, kLog, "%s", buffer);
    if (M2LogSinkFn sink = M2LogSink()) {
        size_t length = strlen(buffer);
        while (length && (buffer[length - 1] == '\n' || buffer[length - 1] == '\r')) buffer[--length] = '\0';
        sink(buffer);
    }
}

// Set while this source reads the archives itself, so the SFile hooks treat those reads as
// ordinary files instead of calling back in here.
thread_local int t_bypass = 0;

struct Bypass {
    Bypass() { ++t_bypass; }
    ~Bypass() { --t_bypass; }
};

std::string Normalize(const char* name) {
    std::string key(name ? name : "");
    for (auto& c : key) {
        if (c == '\\') c = '/';
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    }
    return key;
}

std::string ArchivePath(std::string path) {
    for (auto& c : path) if (c == '/') c = '\\';
    return path;
}

std::string Extension(const std::string& key) {
    const auto slash = key.find_last_of('/');
    const auto dot = key.find_last_of('.');
    return dot == std::string::npos || (slash != std::string::npos && dot < slash) ? "" : key.substr(dot);
}

std::string Stem(const std::string& key) {
    const auto ext = Extension(key);
    return key.substr(0, key.size() - ext.size());
}

// A WMO group's conventional name: <root>_NNN.wmo.
// A retail WMO's lower detail of a group: <root>_NNN_lodN.wmo.
bool IsWmoLodGroupName(const std::string& key) {
    if (key.size() < 14 || key.compare(key.size() - 4, 4, ".wmo")) return false;
    const size_t l = key.size() - 9;   // "_lodN.wmo"
    return key.compare(l, 4, "_lod") == 0 && std::isdigit(uint8_t(key[l + 4])) && key[l - 4] == '_' && std::isdigit(uint8_t(key[l - 3])) &&
           std::isdigit(uint8_t(key[l - 2])) && std::isdigit(uint8_t(key[l - 1]));
}

bool IsWmoGroupName(const std::string& key) {
    if (IsWmoLodGroupName(key)) return true;
    if (key.size() < 9 || key.compare(key.size() - 4, 4, ".wmo")) return false;
    const size_t u = key.size() - 8;
    return key[u] == '_' && std::isdigit(uint8_t(key[u + 1])) && std::isdigit(uint8_t(key[u + 2])) && std::isdigit(uint8_t(key[u + 3]));
}

bool Number(const std::string& text, uint32_t& value) {
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
    return !text.empty() && parsed.ec == std::errc() && parsed.ptr == text.data() + text.size() && value;
}

bool Fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

// Reads a whole file through the client's normal lookup order (loose files, then patch MPQs).
bool RawRead(const std::string& path, std::vector<uint8_t>& bytes, std::string& error) {
    bytes.clear();
    Bypass bypass;
    SFileImpl* file = nullptr;
    if (!SFile::OpenEx(nullptr, ArchivePath(path).c_str(), 0, &file) || !file)
        return Fail(error, "cannot open " + path);
    uint32_t high = 0;
    const uint32_t size = SFileGetFileSize(file, &high);
    if (high || size > kMaxFileSize) {
        SFileCloseFile(file);
        return Fail(error, path + " is larger than 128 MiB");
    }
    bytes.resize(size);
    uint32_t read = 0;
    const bool ok = !size || (SFileReadFile(file, bytes.data(), size, &read, nullptr, 0) && read == size);
    SFileCloseFile(file);
    if (!ok) {
        bytes.clear();
        return Fail(error, "cannot read " + path);
    }
    return true;
}

// FlashWOW: opens a file through the client's normal lookup order and leaves it open (the archives' own handle), with
// its size. Null when it can't be opened or is too large.
SFileImpl* RawOpen(const std::string& path, uint32_t& size) {
    Bypass bypass;
    SFileImpl* file = nullptr;
    if (!SFile::OpenEx(nullptr, ArchivePath(path).c_str(), 0, &file) || !file) return nullptr;
    uint32_t high = 0;
    size = SFileGetFileSize(file, &high);
    if (high || size > kMaxFileSize) {
        SFileCloseFile(file);
        return nullptr;
    }
    return file;
}

bool RawReadAt(SFileImpl* file, uint32_t at, void* into, uint32_t count) {
    if (SFile::SetFilePointer(file, static_cast<int32_t>(at), nullptr, 0) != static_cast<int32_t>(at)) return false;
    uint32_t read = 0;
    return !count || (SFileReadFile(file, into, count, &read, nullptr, 0) && read == count);
}

// A model's chunks as Retail::InspectModel reads them, with a few small reads instead of the whole file: MD21 cut to its
// MD20 header, the inspected chunks as they are, the rest left out. False for anything but a chunked (MD21) file.
bool RawModelChunks(SFileImpl* file, uint32_t size, std::vector<uint8_t>& out) {
    out.clear();
    for (uint32_t p = 0; p < size;) {
        uint32_t header[2];
        if (size - p < 8 || !RawReadAt(file, p, header, 8)) return false;
        const uint32_t tag = header[0], length = header[1];
        p += 8;
        if ((p == 8 && tag != 0x3132444d) || length > size - p) return false;
        const uint32_t keep = tag == 0x3132444d ? std::min<uint32_t>(length, kInspectedBodyBytes) : InspectedChunk(tag) ? length : 0;
        if (keep || tag == 0x3132444d) {
            const size_t at = out.size();
            out.resize(at + 8 + keep);
            std::memcpy(out.data() + at, &tag, 4);
            std::memcpy(out.data() + at + 4, &keep, 4);
            if (!RawReadAt(file, p, out.data() + at + 8, keep)) return false;
        }
        p += length;
    }
    return !out.empty();
}

// Reads only the first four bytes, without pulling the whole file into memory.
bool RawMagic(const std::string& path, uint32_t& magic, uint32_t& size) {
    Bypass bypass;
    SFileImpl* file = nullptr;
    if (!SFile::OpenEx(nullptr, ArchivePath(path).c_str(), 0, &file) || !file) return false;
    uint32_t high = 0;
    size = SFileGetFileSize(file, &high);
    uint32_t read = 0;
    magic = 0;
    const bool ok = !high && size >= 4 && SFileReadFile(file, &magic, 4, &read, nullptr, 0) && read == 4;
    SFileCloseFile(file);
    return ok;
}

bool RawExists(const std::string& path) {
    Bypass bypass;
    return SFile::FileExistsEx(ArchivePath(path).c_str(), 0) != 0;
}

// FileDataID -> path tables shipped as DB2 (TextureFilePath.db2 / ModelFilePath.db2, the ones
// WarcraftXL's wxl-db2 reads). WDC1 layout with one ID and one string field. The whole file stays
// in memory and is searched in place; only the looked-up path becomes a std::string.
struct PathTable {
    std::vector<uint8_t> bytes;
    size_t records = 0, recordSize = 0, idOffset = 0, pathOffset = 0, strings = 0, stringSize = 0, idList = 0;
    uint32_t count = 0;
    bool useIdList = false;
    std::vector<std::pair<uint32_t, uint32_t>> sorted; // (id, record), only when the file is unsorted

    uint32_t U32(size_t at) const {
        uint32_t v;
        std::memcpy(&v, bytes.data() + at, 4);
        return v;
    }

    uint32_t IdAt(uint32_t i) const {
        return useIdList ? U32(idList + size_t(i) * 4) : U32(records + size_t(i) * recordSize + idOffset);
    }

    bool Parse(std::string& error) {
        const size_t header = 84;
        if (bytes.size() < header || std::memcmp(bytes.data(), "WDC1", 4) != 0)
            return Fail(error, "not a WDC1 table");
        count = U32(4);
        const uint32_t fields = U32(8), size = U32(12), stringTable = U32(16), copyTable = U32(40);
        uint16_t flags, idIndex;
        std::memcpy(&flags, bytes.data() + 44, 2);
        std::memcpy(&idIndex, bytes.data() + 46, 2);
        const uint32_t idListSize = U32(64);
        if (fields < 1 || fields > 2 || size < 4 || (flags & 1) || copyTable)
            return Fail(error, "unsupported layout (expected an ID and a path, no offset map or copy table)");
        const size_t structures = header;
        records = structures + size_t(fields) * 4;
        recordSize = size;
        strings = records + size_t(count) * size;
        stringSize = stringTable;
        if (strings + stringSize > bytes.size()) return Fail(error, "truncated");
        useIdList = idListSize != 0;
        if (useIdList) {
            // IDs live in a list after the string table; the record holds only the path.
            idList = strings + stringSize;
            if (idListSize != count * 4 || idList + idListSize > bytes.size()) return Fail(error, "bad ID list");
            pathOffset = 0;
        } else {
            if (fields != 2 || idIndex > 1) return Fail(error, "expected an inline ID field");
            uint16_t offsets[2];
            std::memcpy(&offsets[0], bytes.data() + structures + 2, 2);
            std::memcpy(&offsets[1], bytes.data() + structures + 6, 2);
            idOffset = offsets[idIndex];
            pathOffset = offsets[idIndex ? 0 : 1];
            if (idOffset + 4 > size || pathOffset + 4 > size) return Fail(error, "bad field offsets");
        }
        bool ordered = true;
        for (uint32_t i = 1; i < count && ordered; ++i) ordered = IdAt(i - 1) < IdAt(i);
        if (!ordered) {
            sorted.reserve(count);
            for (uint32_t i = 0; i < count; ++i) sorted.emplace_back(IdAt(i), i);
            std::sort(sorted.begin(), sorted.end());
        }
        return true;
    }

    bool Find(uint32_t id, std::string& out) const {
        if (!count) return false;
        uint32_t record = 0;
        if (sorted.empty()) {
            uint32_t lo = 0, hi = count;
            while (lo < hi) {
                const uint32_t mid = lo + (hi - lo) / 2;
                if (IdAt(mid) < id) lo = mid + 1; else hi = mid;
            }
            if (lo == count || IdAt(lo) != id) return false;
            record = lo;
        } else {
            const auto it = std::lower_bound(sorted.begin(), sorted.end(), std::make_pair(id, 0u));
            if (it == sorted.end() || it->first != id) return false;
            record = it->second;
        }
        const uint32_t offset = U32(records + size_t(record) * recordSize + pathOffset);
        if (offset >= stringSize) return false;
        const char* text = reinterpret_cast<const char*>(bytes.data() + strings + offset);
        const size_t length = strnlen(text, stringSize - offset);
        if (!length || length == stringSize - offset) return false;
        out = Normalize(std::string(text, length).c_str());
        return true;
    }
};

struct Model {
    std::vector<uint8_t> bytes;
    ModelFiles files;
};

// What a handled name points at: a FileDataID (resolved through the listfile), a fallback path
// in the archives, or both. Skins and animations also remember the model they belong to.
struct Reference {
    uint32_t id = 0;
    std::string path;
    std::shared_ptr<Model> owner;
    uint16_t animation = 0;
    uint16_t variation = 0;
};

}

struct LocalSource::Impl {
    std::mutex mutex;
    std::once_flag tablesLoaded;
    std::unordered_map<uint32_t, std::string> listfile;      // optional CSV, wins over the DB2 tables
    std::unordered_map<std::string, uint32_t> aliases;       // listfile-custom.csv: further names of a FileDataID
    std::set<std::string> reportedAliases;                   // logged once each
    PathTable texturePaths, modelPaths;
    std::unordered_map<std::string, bool> modelKinds;        // .m2 name -> header is MD21
    std::unordered_map<std::string, bool> wmoKinds;          // .wmo root name -> a retail root (RetailWmo.h)
    std::map<std::string, Reference> dependencies;           // published skin/anim names
    std::map<std::string, std::pair<std::shared_ptr<Model>, size_t>> models;
    std::map<std::string, uint32_t> preparedSizes;
    std::set<std::string> reportedMissing;                   // logged once each
    std::set<std::string> texturesLookedAt;                  // FlashWOW: "<model folder>|<FileDataID>", PublishUnnamedTextures
    std::set<std::string> besideLookedAt;                    // FlashWOW: "<model>|<FileDataID>", PublishFilesBeside

    static std::filesystem::path ListfilePath() {
        if (const char* env = std::getenv("WOW_RETAIL_LISTFILE"); env && *env) return env;
#ifdef _WIN32
        char exe[MAX_PATH];
        const DWORD length = GetModuleFileNameA(nullptr, exe, sizeof(exe));
        if (length && length < sizeof(exe)) {
            const auto beside = std::filesystem::path(exe).parent_path() / "Data" / "Retail" / "listfile.csv";
            std::error_code code;
            if (std::filesystem::exists(beside, code)) return beside;
        }
#endif
        return std::filesystem::path("Data") / "Retail" / "listfile.csv";
    }

    // Loads the FileDataID tables once, without the mutex (the DB2s come from the archives).
    void EnsureTables() {
        std::call_once(tablesLoaded, [this] {
            LoadListfile();
            size_t rows = 0;
            for (auto* table : {&texturePaths, &modelPaths}) {
                const char* name = table == &texturePaths ? "DBFilesClient/TextureFilePath.db2" : "DBFilesClient/ModelFilePath.db2";
                std::string error;
                if (!RawRead(name, table->bytes, error)) continue;
                if (!table->Parse(error)) {
                    LogLine("%s: %s; ignored\n", name, error.c_str());
                    table->bytes.clear();
                    table->count = 0;
                    continue;
                }
                LogLine("%s: %u paths\n", name, table->count);
                rows += table->count;
            }
            LoadCustomListfile();
            if (listfile.empty() && !rows)
                LogLine("No listfile.csv and no TextureFilePath/ModelFilePath.db2: textures and parent skeletons cannot be resolved\n");
        });
    }

    // Calls row(id, name) for each "id;path" line of a listfile; false when the file isn't there.
    template <typename Row> static bool ReadListfile(const std::filesystem::path& path, Row row) {
        std::ifstream input(path);
        if (!input) return false;
        std::string line;
        while (std::getline(input, line)) {
            const auto separator = line.find(';');
            if (separator == std::string::npos) continue;
            uint32_t id = 0;
            if (!Number(line.substr(0, separator), id)) continue;
            auto name = line.substr(separator + 1);
            while (!name.empty() && (name.back() == '\r' || name.back() == ' ' || name.back() == '\t')) name.pop_back();
            if (!name.empty()) row(id, Normalize(name.c_str()));
        }
        return true;
    }

    void LoadListfile() {
        const auto path = ListfilePath();
        size_t rows = 0;
        if (!ReadListfile(path, [&](uint32_t id, std::string name) { listfile[id] = std::move(name); ++rows; })) return;
        LogLine("Listfile %s: %u entries\n", path.string().c_str(), static_cast<unsigned>(rows));
    }

    // listfile-custom.csv beside listfile.csv: ours, kept apart so a new community listfile can be dropped in
    // without losing it. Same "id;path" lines, read after the other tables: a line for an id that has no name
    // names it; a line for an id that has one is an alias, another name for that file (a name an ADT still
    // uses from an older listfile). The order of the lines is the order they're read in, every time.
    void LoadCustomListfile() {
        const auto path = ListfilePath().parent_path() / "listfile-custom.csv";
        size_t names = 0, added = 0;
        const bool found = ReadListfile(path, [&](uint32_t id, std::string name) {
            std::string current;
            if (!NameOf(id, current)) {
                listfile[id] = std::move(name);
                ++names;
            } else if (current != name) {
                aliases.emplace(std::move(name), id);
                ++added;
            }
        });
        if (found) LogLine("Listfile %s: %u names, %u aliases\n", path.string().c_str(),
            static_cast<unsigned>(names), static_cast<unsigned>(added));
    }

    // The name of a FileDataID: the listfiles, else the FilePath DB2s. Only looks up paths.
    bool NameOf(uint32_t id, std::string& name) {
        const auto found = listfile.find(id);
        if (found != listfile.end()) {
            name = found->second;
            return true;
        }
        return texturePaths.Find(id, name) || modelPaths.Find(id, name);
    }

    // Called with the mutex held. The FileDataID the listfile names `key` by (a scan: asked only for a model with a texture
    // the listfile can't name, below), else 0.
    uint32_t IdOfName(const std::string& key) {
        for (const auto& entry : listfile) {
            if (entry.second == key) return entry.first;
        }
        return 0;
    }

    // FlashWOW: a model's textures, found where wow.export saves them when they aren't where their name says. wow.export
    // writes a model's textures beside it as <name>_<id>.blp (8fx_dirt_bits_5423366.blp beside the Earthen totems), and
    // lists them in <model>.manifest.json. A texture whose FileDataID no listfile names (new files, not yet named by the
    // community) is looked for as <model's FileDataID>_<id>.blp, <model name>_<id>.blp, <id>.blp, then by the manifest; one
    // the listfile names but that isn't at that name (the export kept the suffix: Earthen totems' smoke, dirt and rocks
    // drew as the green missing texture), as <its name>_<id>.blp beside the model, then by the manifest. Each one found is
    // published under its virtual name (retail/<id>.blp), for the converter's names and the engine's alike, and logged
    // once. Each FileDataID is looked at once a session. Without one it stays missing (drawn green), as before.
    void PublishUnnamedTextures(const std::string& key, const ModelFiles& files) {
        struct Wanted {
            uint32_t id;
            std::string name;   // the listfile's, or empty
        };
        std::vector<Wanted> wanted;
        uint32_t model = 0;
        const auto slash = key.find_last_of('/');
        const auto folder = slash == std::string::npos ? std::string() : key.substr(0, slash + 1);
        {
            std::lock_guard<std::mutex> lock(mutex);
            for (uint32_t id : files.textures) {
                if (!id || dependencies.count(FileName(id, ".blp")) || !texturesLookedAt.insert(folder + "|" + std::to_string(id)).second) continue;
                Wanted entry{id, std::string()};
                NameOf(id, entry.name);
                wanted.push_back(std::move(entry));
            }
            if (wanted.empty()) return;
            if (!AliasOf(key, model)) model = IdOfName(key);
        }
        bool manifestRead = false;
        std::map<uint32_t, std::string> manifest;
        for (const auto& texture : wanted) {
            // Where its name says: nothing to do.
            if (!texture.name.empty() && RawExists(texture.name)) continue;
            const auto digits = std::to_string(texture.id);
            std::vector<std::string> candidates;
            if (texture.name.empty()) {
                if (model) candidates.push_back(folder + std::to_string(model) + "_" + digits + ".blp");
                candidates.push_back(Stem(key) + "_" + digits + ".blp");
                candidates.push_back(folder + digits + ".blp");
            } else {
                const auto base = texture.name.substr(texture.name.find_last_of('/') + 1);
                candidates.push_back(folder + Stem(base) + "_" + digits + ".blp");
            }
            if (!manifestRead) {
                manifestRead = true;
                std::vector<uint8_t> json;
                std::string ignored;
                if (RawRead(Stem(key) + ".manifest.json", json, ignored)) manifest = ManifestTextures(json, folder);
            }
            const auto listed = manifest.find(texture.id);
            if (listed != manifest.end() && std::find(candidates.begin(), candidates.end(), listed->second) == candidates.end())
                candidates.push_back(listed->second);
            bool found = false;
            for (const auto& path : candidates) {
                if (!RawExists(path)) continue;
                Reference file;
                file.id = texture.id;
                file.path = path;
                std::lock_guard<std::mutex> lock(mutex);
                dependencies[FileName(texture.id, ".blp")] = file;
                if (texture.name.empty()) LogLine("%s: texture FileDataID %u has no listfile name; read as %s\n", key.c_str(), texture.id, path.c_str());
                else LogLine("%s: texture FileDataID %u is not at %s; read as %s\n", key.c_str(), texture.id, texture.name.c_str(), path.c_str());
                found = true;
                break;
            }
            if (!found && texture.name.empty()) {
                LogLine("%s: texture FileDataID %u has no listfile name, and none of its wow.export names is beside the model (%s)\n",
                    key.c_str(), texture.id, candidates.front().c_str());
            } else if (!found) {
                LogLine("%s: texture FileDataID %u is not at %s, nor at its wow.export name beside the model (%s)\n", key.c_str(),
                    texture.id, texture.name.c_str(), candidates.front().c_str());
            }
        }
    }

    // FlashWOW: a natively read model asks for its skins and animations by FileDataID (retail/<id>.skin, .anim), read at
    // the listfile's path. A model moved out of its retail folder (the camp's campfire and pack, in Spells\) has them
    // beside it instead, by wow.export's names: <model>00.skin, and <model><animation>-<variation>.anim (0060-00). Each one
    // not at its listfile path is read from there when it's beside the model; anything else is left to fail as before.
    void PublishFilesBeside(const std::string& key, const ModelFiles& files) {
        struct Wanted {
            uint32_t id;
            const char* extension;
            std::string name;     // the listfile's, or empty
            std::string beside;   // wow.export's name beside the model
        };
        std::vector<Wanted> wanted;
        const auto stem = Stem(key);
        char suffix[32];
        {
            std::lock_guard<std::mutex> lock(mutex);
            const auto want = [&](uint32_t id, const char* extension, const char* name) {
                if (!id || dependencies.count(FileName(id, extension)) || !besideLookedAt.insert(key + "|" + std::to_string(id)).second)
                    return;
                Wanted entry{id, extension, std::string(), stem + name + extension};
                NameOf(id, entry.name);
                wanted.push_back(std::move(entry));
            };
            for (size_t i = 0; i < files.skins.size(); ++i) {
                snprintf(suffix, sizeof(suffix), "%02u", static_cast<unsigned>(i));
                want(files.skins[i], ".skin", suffix);
            }
            for (const auto& animation : files.animations) {
                snprintf(suffix, sizeof(suffix), "%04u-%02u", static_cast<unsigned>(animation.id), static_cast<unsigned>(animation.variation));
                want(animation.fileId, ".anim", suffix);
            }
        }
        for (const auto& file : wanted) {
            if ((!file.name.empty() && RawExists(file.name)) || file.beside == file.name || !RawExists(file.beside)) continue;
            Reference beside;
            beside.id = file.id;
            beside.path = file.beside;
            std::lock_guard<std::mutex> lock(mutex);
            dependencies[FileName(file.id, file.extension)] = beside;
            LogLine("%s: FileDataID %u is not at %s; read as %s\n", key.c_str(), file.id,
                file.name.empty() ? "its listfile path (it has none)" : file.name.c_str(), file.beside.c_str());
        }
    }

    // wow.export's <model>.manifest.json: its "textures", each {"file": "<path from the model's folder>", "fileDataID": <id>},
    // as archive keys (lowercase, '/', "..\" resolved against `folder`). A small scan, not a JSON parser: what it can't
    // read it leaves out.
    static std::map<uint32_t, std::string> ManifestTextures(const std::vector<uint8_t>& bytes, const std::string& folder) {
        std::map<uint32_t, std::string> out;
        const std::string text(bytes.begin(), bytes.end());
        const auto list = text.find("\"textures\"");
        if (list == std::string::npos) return out;
        const auto end = text.find(']', list);
        // One string value after `field` in [from, to): its characters, "\\" read as one backslash.
        auto stringAfter = [&](const char* field, size_t from, size_t to, std::string& value) {
            auto at = text.find(field, from);
            if (at == std::string::npos || at >= to) return false;
            at = text.find('"', text.find(':', at) + 1);
            if (at == std::string::npos || at >= to) return false;
            value.clear();
            for (size_t i = at + 1; i < to; ++i) {
                if (text[i] == '\\' && i + 1 < to) { value += text[++i]; continue; }
                if (text[i] == '"') return true;
                value += text[i];
            }
            return false;
        };
        for (size_t open = text.find('{', list); open != std::string::npos && open < end; open = text.find('{', open + 1)) {
            const auto close = text.find('}', open);
            if (close == std::string::npos || close > end) break;
            std::string file;
            const auto idAt = text.find("\"fileDataID\"", open);
            if (!stringAfter("\"file\"", open, close, file) || idAt == std::string::npos || idAt > close) continue;
            const auto digits = text.find_first_of("0123456789", text.find(':', idAt));
            if (digits == std::string::npos || digits > close) continue;
            uint32_t id = 0;
            const auto parsed = std::from_chars(text.data() + digits, text.data() + close, id);
            if (parsed.ec != std::errc() || !id) continue;
            // The path from the model's folder, "..\" stepping out of it.
            std::string path = folder;
            for (auto& c : file) c = c == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            size_t at = 0;
            while (file.compare(at, 3, "../") == 0) {
                at += 3;
                if (!path.empty()) path.pop_back();
                const auto up = path.find_last_of('/');
                path = up == std::string::npos ? std::string() : path.substr(0, up + 1);
            }
            out[id] = path + file.substr(at);
        }
        return out;
    }

    // Called with the mutex held. Another name for a FileDataID: a line of listfile-custom.csv, or the name an
    // older community listfile gave a file it couldn't name, <name>_<FileDataID>.<ext>, as ADTs ported back
    // then still say (models and WMO roots, six digits or more, the id's name having the same extension).
    // The id's current name is then read first, the asked name after it. Logged once per name.
    bool AliasOf(const std::string& key, uint32_t& id) {
        const char* from = "listfile-custom.csv";
        const auto alias = aliases.find(key);
        std::string name;
        if (alias != aliases.end()) {
            id = alias->second;
            NameOf(id, name);
        } else {
            const auto ext = Extension(key);
            if ((ext != ".m2" && ext != ".wmo") || IsWmoGroupName(key)) return false;
            const auto stem = Stem(key);
            const auto underscore = stem.find_last_of('_');
            if (underscore == std::string::npos || stem.size() - underscore - 1 < 6) return false;
            if (!Number(stem.substr(underscore + 1), id) || !NameOf(id, name) || name == key || Extension(name) != ext) return false;
            from = "its name";
        }
        if (reportedAliases.insert(key).second)
            LogLine("%s: another name for FileDataID %u (%s), from %s\n", key.c_str(), id, name.c_str(), from);
        return true;
    }

    // Called with the mutex held.
    bool Resolve(const std::string& key, Reference& ref, std::string& error) {
        const auto dep = dependencies.find(key);
        if (dep != dependencies.end()) {
            ref = dep->second;
            return true;
        }
        if (IsVirtualPath(key.c_str())) {
            const auto internal = key.substr(std::strlen(SourcePrefix()));
            const auto stem = internal.substr(0, internal.find('.'));
            if (Number(stem, ref.id)) return true;
            if (stem.find_first_not_of("0123456789") == std::string::npos) return Fail(error, "invalid FileDataID in " + key);
            ref.path = internal; // An embedded filename from an older model: read it as is.
            return true;
        }
        ref.path = key; // A Retail model opened by its normal path, or by an alias of its FileDataID.
        AliasOf(key, ref.id);
        return true;
    }

    // Called with the mutex held; only looks up paths.
    std::vector<std::string> Candidates(const Reference& ref) {
        std::vector<std::string> paths;
        std::string path;
        if (ref.id && NameOf(ref.id, path)) paths.push_back(path);
        if (!ref.path.empty() && std::find(paths.begin(), paths.end(), ref.path) == paths.end()) paths.push_back(ref.path);
        return paths;
    }

    std::vector<std::string> CandidatesLocked(const Reference& ref) {
        std::lock_guard<std::mutex> lock(mutex);
        return Candidates(ref);
    }

    // Called without the mutex: reads the archives.
    bool Fetch(const Reference& ref, std::vector<uint8_t>& bytes, std::string& error) {
        EnsureTables();
        const auto paths = CandidatesLocked(ref);
        if (paths.empty()) return Fail(error, "FileDataID " + std::to_string(ref.id) + " has no path in listfile.csv or the FilePath DB2s");
        std::string last;
        for (const auto& path : paths) {
            if (RawRead(path, bytes, last)) return true;
        }
        return Fail(error, ref.id ? "FileDataID " + std::to_string(ref.id) + ": " + last : last);
    }

    // The parent FileDataID of a skeleton (its SKPD chunk), 0 for none.
    static uint32_t SkeletonParent(const std::vector<uint8_t>& bytes) {
        const auto word = [&](size_t at) {
            return uint32_t(bytes[at]) | (uint32_t(bytes[at + 1]) << 8) | (uint32_t(bytes[at + 2]) << 16) | (uint32_t(bytes[at + 3]) << 24);
        };
        for (size_t p = 0; p + 8 <= bytes.size();) {
            const uint32_t tag = word(p), size = word(p + 4);
            p += 8;
            if (size > bytes.size() - p) return 0;
            if (tag == 0x44504b53 && size >= 12) return word(p + 8);
            p += size;
        }
        return 0;
    }

    // Called without the mutex. Gives a model whose skeleton has a parent the parent model's event times for
    // the sequences it inherits (Retail::InheritEvents). The parent model is the parent skeleton's file with
    // .m2 for .skel. Logged once per model; nothing changes when anything is missing.
    // FlashWOW: the timelines filled (0 for none).
    uint32_t InheritParentEvents(const std::string& key, uint32_t skeletonId, std::vector<uint8_t>& prepared) {
        Reference skel;
        skel.id = skeletonId;
        std::vector<uint8_t> raw, parentSkeleton, parentModel;
        std::string error;
        if (!Fetch(skel, raw, error)) return 0;
        const uint32_t parent = SkeletonParent(raw);
        if (!parent) return 0;
        Reference up;
        up.id = parent;
        const auto paths = CandidatesLocked(up);
        std::vector<uint32_t> chain;
        uint32_t filled = 0;
        std::string modelPath;
        if (!paths.empty() && paths.front().size() > 5) modelPath = paths.front().substr(0, paths.front().size() - 5) + ".m2";
        Reference parentRef;
        parentRef.path = modelPath;
        const bool ok = !modelPath.empty() && LoadSkeleton(up, parentSkeleton, error, chain) &&
            Fetch(parentRef, parentModel, error) && Retail::InheritEvents(prepared, parentModel, parentSkeleton, filled, error);
        if (ok) LogLine("%s: %u inherited event timelines from %s\n", key.c_str(), filled, modelPath.c_str());
        else LogLine("%s: inherited events not added (%s): %s\n", key.c_str(),
            modelPath.empty() ? "parent skeleton has no path" : modelPath.c_str(), error.c_str());
        return ok ? filled : 0;
    }

    // Called without the mutex. Follows SKPD parents (by FileDataID) and merges them in.
    bool LoadSkeleton(const Reference& ref, std::vector<uint8_t>& bytes, std::string& error, std::vector<uint32_t>& chain) {
        if (chain.size() >= 8 || (ref.id && std::find(chain.begin(), chain.end(), ref.id) != chain.end()))
            return Fail(error, "skeleton parent cycle or depth limit");
        chain.push_back(ref.id);
        if (!Fetch(ref, bytes, error)) return false;
        const auto word = [&](size_t at) {
            return uint32_t(bytes[at]) | (uint32_t(bytes[at + 1]) << 8) | (uint32_t(bytes[at + 2]) << 16) | (uint32_t(bytes[at + 3]) << 24);
        };
        uint32_t parent = 0;
        bool found = false;
        for (size_t p = 0; p < bytes.size();) {
            if (bytes.size() - p < 8) return Fail(error, "truncated skeleton chunk header");
            const uint32_t tag = word(p), size = word(p + 4);
            p += 8;
            if (size > bytes.size() - p) return Fail(error, "skeleton chunk exceeds file size");
            if (tag == 0x44504b53) { // SKPD: the parent FileDataID is payload word 2.
                if (found || size < 12) return Fail(error, "invalid or duplicate skeleton parent chunk");
                parent = word(p + 8);
                found = true;
            }
            p += size;
        }
        if (parent) {
            std::vector<uint8_t> ancestor, merged;
            Reference up;
            up.id = parent;
            if (!LoadSkeleton(up, ancestor, error, chain) || !MergeSkeleton(bytes, ancestor, merged, error)) return false;
            bytes.swap(merged);
        }
        chain.pop_back();
        return true;
    }
};

bool ReadArchiveFile(const char* path, std::vector<uint8_t>& bytes, std::string& error) {
    return RawRead(path ? path : "", bytes, error);
}

LocalSource::LocalSource() : m_impl(new Impl) {}
LocalSource::~LocalSource() = default;

bool LocalSource::Handles(const char* name) {
    if (t_bypass || !name || !*name) return false;
    const auto key = Normalize(name);
    if (IsVirtualPath(key.c_str())) return true;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        if (m_impl->dependencies.count(key) || m_impl->models.count(key)) return true;
        if (Extension(key) == ".wmo") {
            // A group is handled once its retail root registered it; only roots are looked at.
            if (IsWmoGroupName(key)) return false;
            const auto kind = m_impl->wmoKinds.find(key);
            if (kind != m_impl->wmoKinds.end()) return kind->second;
        } else if (Extension(key) != ".m2") {
            return false;
        } else {
            const auto kind = m_impl->modelKinds.find(key);
            if (kind != m_impl->modelKinds.end()) return kind->second;
        }
    }
    // SXC: a profiler row for the first-sight check
    static const int s_rowFirstSight = SXC::Profiler::Register("loading: retail files: first sight (kind checked)", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcFirstSight(s_rowFirstSight);
    // First sight of this name: the file it reads (an alias reads its FileDataID's file first) is looked at
    // outside the lock, since that reads the archives.
    m_impl->EnsureTables();
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        Reference ref;
        std::string error;
        if (m_impl->Resolve(key, ref, error)) paths = m_impl->Candidates(ref);
    }
    if (Extension(key) == ".wmo") {
        // A root (roots are small): look for retail's GFID.
        std::vector<uint8_t> raw;
        std::string error;
        bool retail = false;
        for (const auto& path : paths) {
            if (!RawRead(path, raw, error)) continue;
            retail = IsRetailWmoRoot(raw);
            break;
        }
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        m_impl->wmoKinds[key] = retail;
        return retail;
    }
    uint32_t magic = 0, size = 0;
    bool retail = false;
    for (const auto& path : paths) {
        if (!RawMagic(path, magic, size)) continue;
        retail = magic == 0x3132444d; // "MD21"
        break;
    }
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->modelKinds[key] = retail;
    return retail;
}

bool LocalSource::Exists(const char* name, std::string& error) {
    error.clear();
    m_impl->EnsureTables();
    const auto key = Normalize(name);
    Reference ref;
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        if (m_impl->preparedSizes.count(key)) return true;
        // A retail root's group always exists: a missing file is served as an empty group (Read), since a
        // WMO file that fails to open is fatal (CMap::SafeOpen). Not a lower detail: the client asks first and
        // draws the full group where one is missing (CMapObj::SxcLodGroup).
        if (IsWmoGroupName(key) && !IsWmoLodGroupName(key) && m_impl->dependencies.count(key)) return true;
        if (!m_impl->Resolve(key, ref, error)) return false;
        paths = m_impl->Candidates(ref);
    }
    for (const auto& path : paths) if (RawExists(path)) return true;

    // The engine checks existence before it opens, so a missing reference would otherwise fail
    // silently (a missing texture draws green). Name it in the log once.
    if (ref.id && paths.size() <= 1 && (paths.empty() || paths[0] == ref.path)) {
        error = "FileDataID " + std::to_string(ref.id) + " has no path in listfile.csv or the FilePath DB2s";
    } else {
        error = "not found in the archives";
        for (const auto& path : paths) error += " | " + path;
    }

    std::lock_guard<std::mutex> lock(m_impl->mutex);
    if (m_impl->reportedMissing.insert(key).second) {
        LogLine("%s: %s\n", key.c_str(), error.c_str());
    }
    return false;
}

bool LocalSource::Size(const char* name, uint32_t& size) {
    m_impl->EnsureTables();
    const auto key = Normalize(name);
    Reference ref;
    std::vector<std::string> paths;
    std::string error;
    {
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        const auto prepared = m_impl->preparedSizes.find(key);
        if (prepared != m_impl->preparedSizes.end()) {
            size = prepared->second;
            return true;
        }
        if (!m_impl->Resolve(key, ref, error)) return false;
        paths = m_impl->Candidates(ref);
    }
    for (const auto& path : paths) {
        uint32_t magic = 0;
        if (RawMagic(path, magic, size)) return true;
    }
    return false;
}

// FlashWOW (native M2 reading, phase 2): with it on, a retail model without a .skel is served as the file is (MD21) and
// the engine reads it (Retail::ReadNativeModel, CM2Shared::SxcReadNative): its skins and animations it asks for by
// FileDataID (retail/<id>.skin, .anim), which are served as they are too. Models with a .skel (characters) still go
// through the converter (phase 3). Read once, at the first model: a restart applies a change.
bool NativeModels() {
    static SXC::Settings::Bool s_setting("Models", "NativeM2", false, "Native M2 reading (retail models, test)",
        "Retail models without a skeleton file are read by the engine itself instead of converted at load. Needs a restart.");
    static const bool s_native = s_setting.Get();
    return s_native;
}

// FlashWOW (native M2 reading, characters): with NativeM2 also on, a retail model with a .skel is served as it is too,
// and the engine reads it with its skeleton (LocalSource::Skeleton, Retail::ReadNativeModel). Off: such models go through
// the converter, as before. Read once, at the first model: a restart applies a change.
bool NativeSkeletons() {
    static SXC::Settings::Bool s_setting("Models", "NativeSkeletons", true, "Native skeleton reading (characters, test)",
        "With native M2 reading on, retail models with a skeleton file (characters) are read by the engine too instead of "
        "converted at load. Needs a restart.");
    static const bool s_native = NativeModels() && s_setting.Get();
    return s_native;
}

// FlashWOW: with it on, a retail file served as it is (a natively read model, its skins and animations, a texture) opens
// as the archives' own handle, and the background readers read it (LocalSource::OpenDirect); off, it's read whole at open,
// on the main thread, as before. Read once: a restart applies a change.
bool Bypassing() {
    return t_bypass > 0;
}

bool BackgroundReads() {
    static SXC::Settings::Bool s_setting("Models", "BackgroundReads", true, "Background reading (retail files)",
        "Retail files served as they are (natively read models, their skins and animations, textures) are read by the "
        "background loaders instead of on the main thread when they open. Needs a restart.");
    static const bool s_on = s_setting.Get();
    return s_on;
}

bool LocalSource::SkeletonChain(const char* modelName, uint32_t skeletonId, std::vector<SkeletonFile>& chain,
    std::string& error) {
    error.clear();
    chain.clear();
    auto& s = *m_impl;
    const auto key = Normalize(modelName ? modelName : "");
    Reference ref;
    ref.id = skeletonId;
    if (!IsVirtualPath(key.c_str())) ref.path = Stem(key) + ".skel";

    while (true) {
        SkeletonFile file;
        file.id = ref.id;
        if (!s.Fetch(ref, file.bytes, error)) return false;
        const uint32_t parent = s.SkeletonParent(file.bytes);
        chain.push_back(std::move(file));
        if (!parent) return true;
        for (const auto& seen : chain) {
            if (seen.id == parent) return Fail(error, "skeleton parent cycle");
        }
        if (chain.size() >= 8) return Fail(error, "skeleton parent depth limit");
        ref = Reference();
        ref.id = parent;
    }
}

bool LocalSource::SkeletonModel(uint32_t skeletonId, std::vector<uint8_t>& bytes, std::string& path, std::string& error) {
    error.clear();
    bytes.clear();
    std::string skeleton;
    if (!PathOf(skeletonId, skeleton) || skeleton.size() <= 5) return Fail(error, "the skeleton has no path");
    path = skeleton.substr(0, skeleton.size() - 5) + ".m2";
    Reference ref;
    ref.path = path;
    return m_impl->Fetch(ref, bytes, error);
}

LocalSource::Direct LocalSource::OpenDirect(const char* name, SFileImpl** file, std::string& error) {
    // SXC: a profiler row (main thread only; nothing while the profiler is off)
    static const int s_row = SXC::Profiler::Register("loading: retail files opened as they are", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRow(s_row);
    *file = nullptr;
    error.clear();
    if (!BackgroundReads()) return Direct::Prepare;
    const auto key = Normalize(name);
    const auto ext = Extension(key);
    const bool model = ext == ".m2" || ext == ".mdx";
    if (!model && ext != ".skin" && ext != ".anim" && ext != ".blp") return Direct::Prepare;
    auto& s = *m_impl;
    s.EnsureTables();
    Reference ref;
    std::vector<std::string> paths;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.Resolve(key, ref, error)) return Direct::Failed;
        // A converted model's skins and animations are prepared against it (Read).
        if (ref.owner) return Direct::Prepare;
        paths = s.Candidates(ref);
    }
    // Asked for by a natively read model, by FileDataID; anything else Read prepares or refuses.
    if ((ext == ".skin" || ext == ".anim") && !(ref.id && NativeModels())) return Direct::Prepare;

    for (const auto& path : paths) {
        uint32_t size = 0;
        SFileImpl* opened = RawOpen(path, size);
        if (!opened) continue;
        bool direct = true;
        if (ext == ".blp") {
            uint8_t magic[8];
            direct = size >= 148 && RawReadAt(opened, 0, magic, 8) && std::memcmp(magic, "BLP2\1\0\0\0", 8) == 0;
        } else if (model) {
            // Native, as Read decides: the model's small chunks say whether it has a .skel.
            std::vector<uint8_t> chunks;
            ModelFiles inspected;
            std::string why;
            direct = RawModelChunks(opened, size, chunks) && InspectModel(chunks, inspected, why) &&
                (!inspected.skeleton ? NativeModels() : NativeSkeletons());
            if (direct) {
                s.PublishUnnamedTextures(key, inspected);
                s.PublishFilesBeside(key, inspected);
            }
        }
        direct = direct && RawReadAt(opened, 0, nullptr, 0);   // back to the start
        if (!direct) {
            SFileCloseFile(opened);
            return Direct::Prepare;   // Read reads it whole, and prepares or reports it
        }
        {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.preparedSizes[key] = size;
        }
        *file = opened;
        return Direct::Opened;
    }
    return Direct::Prepare;   // not found: Read looks in the same places and reports it
}

bool LocalSource::Read(const char* name, std::vector<uint8_t>& bytes, std::string& error) {
    // SXC: a profiler row (main thread only; nothing while the profiler is off)
    static const int s_row = SXC::Profiler::Register("loading: retail files read, converted", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRow(s_row);
    error.clear();
    bytes.clear();
    const auto key = Normalize(name);
    auto& s = *m_impl;
    Reference ref;
    {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.Resolve(key, ref, error)) return false;
    }
    const auto ext = Extension(key);
    if (!s.Fetch(ref, bytes, error)) {
        if (ext != ".wmo" || !IsWmoGroupName(key) || IsWmoLodGroupName(key)) return false;
        LogLine("%s: a group its root lists is missing (%s); drawn empty\n", key.c_str(), error.c_str());
        EmptyWmoGroup(bytes);
        std::lock_guard<std::mutex> lock(s.mutex);
        s.preparedSizes[key] = static_cast<uint32_t>(bytes.size());
        return true;
    }

    bool success = true;
    ModelFiles inspected;
    const bool inspectedOk = (ext == ".m2" || ext == ".mdx") && InspectModel(bytes, inspected, error);
    if (inspectedOk) s.PublishUnnamedTextures(key, inspected);
    if (inspectedOk && (!inspected.skeleton ? NativeModels() : NativeSkeletons())) {
        // Native: as it is (above). Nothing published but the files beside a moved model: the engine names the model's
        // files by their FileDataIDs, and fetches a skeleton itself (LocalSource::Skeleton).
        s.PublishFilesBeside(key, inspected);
    } else if (ext == ".m2" || ext == ".mdx") {
        auto model = std::make_shared<Model>();
        const auto base = Stem(key);
        // A shared skeleton lives in its own file; fetch it (and its parents) before preparing.
        std::vector<uint8_t> skeleton;
        if (inspectedOk && inspected.skeleton) {
            Reference skel;
            skel.id = inspected.skeleton;
            if (!IsVirtualPath(key.c_str())) skel.path = base + ".skel";
            std::vector<uint32_t> chain;
            success = s.LoadSkeleton(skel, skeleton, error, chain);
        }
        success = success && PrepareModel(bytes, model->bytes, model->files, error, skeleton.empty() ? nullptr : &skeleton);
        // A skeleton with a parent (Void Elf on Blood Elf) inherits sequences whose events (sheathe, footsteps)
        // only the parent model lists; borrow them, or weapons never move to their sheaths.
        if (success && inspected.skeleton) s.InheritParentEvents(key, inspected.skeleton, model->bytes);

        std::map<std::string, Reference> pending;
        const bool normalPath = !IsVirtualPath(key.c_str());
        // Check every advertised profile before exposing the model to the renderer.
        for (size_t i = 0; success && i < model->files.skins.size(); ++i) {
            if (i >= 4 || i >= (model->bytes.size() > 0x44 ? model->bytes[0x44] : 0)) break;
            char suffix[16];
            std::snprintf(suffix, sizeof(suffix), "%02u.skin", static_cast<unsigned>(i));
            Reference skin;
            skin.id = model->files.skins[i];
            skin.owner = model;
            if (normalPath) skin.path = base + suffix;
            std::vector<uint8_t> raw;
            // Lenient materials: a multi-texture Retail shader the legacy renderer lacks is drawn with its
            // first texture instead of refusing the whole model (see PrepareSkin).
            success = s.Fetch(skin, raw, error) && PrepareSkin(raw, model->bytes, error, true);
            pending.emplace(base + suffix, std::move(skin));
        }
        for (const auto& anim : model->files.animations) {
            if (!anim.fileId) continue;
            char suffix[32];
            std::snprintf(suffix, sizeof(suffix), "%04u-%02u.anim", anim.id, anim.variation);
            Reference file;
            file.id = anim.fileId;
            file.owner = model;
            file.animation = anim.id;
            file.variation = anim.variation;
            if (normalPath) file.path = base + suffix;
            const auto added = pending.emplace(base + suffix, file);
            if (!added.second && added.first->second.id != anim.fileId) success = Fail(error, "conflicting AFID entries");
        }
        if (success) {
            std::lock_guard<std::mutex> lock(s.mutex);
            // The same name always denotes the same file; keep the first prepared copy.
            auto& owner = s.models[key];
            if (!owner.first) owner.first = model;
            ++owner.second;
            for (auto& dep : pending) {
                dep.second.owner = owner.first;
                s.dependencies[dep.first] = dep.second;
            }
            bytes = owner.first->bytes;
        }
    } else if (ext == ".skin") {
        // Without an owner: asked for by its FileDataID by a natively read model, which prepares it itself
        // (CM2Shared::FinishLoadingSkinProfile).
        if (ref.owner) success = PrepareSkin(bytes, ref.owner->bytes, error, true);
        else if (!ref.id || !NativeModels()) success = Fail(error, "open the Retail model before its skin");
    } else if (ext == ".anim") {
        // Likewise (CM2Shared::FinishLoadingLowPrioritySequence validates it, and reads AFM2 / AFSB / AFSA in place).
        if (ref.owner) {
            success = StripAnimationChunk(bytes, error) &&
                ValidateAnimation(bytes, ref.owner->bytes, ref.animation, ref.variation, error);
        } else if (!ref.id || !NativeModels()) {
            success = Fail(error, "open the Retail model before its animation");
        }
    } else if (ext == ".wmo" && IsWmoGroupName(key)) {
        // A WMO that can't be prepared is served as it is, as 3.3.5 would have read it: a failed open is fatal
        // for a WMO (CMap::SafeOpen), and the stock reader got through many damaged retroports.
        WmoGroup group;
        if (PrepareWmoGroup(bytes, group, error)) {
            for (const auto& note : group.notes) LogLine("%s: %s\n", key.c_str(), note.c_str());
            bytes.swap(group.bytes);
        } else {
            LogLine("%s: not prepared, served as it is: %s\n", key.c_str(), error.c_str());
        }
    } else if (ext == ".wmo") {
        // A retail root: rebuilt in 3.3.5's order, and its groups published under their conventional names
        // (<root>_NNN.wmo), found by their FileDataIDs (GFID) first. Served as it is when that fails (above).
        WmoRoot root;
        success = PrepareWmoRoot(bytes, [this](uint32_t id, std::string& path) { return PathOf(id, path); }, root, error);
        if (!success) {
            LogLine("%s: not prepared, served as it is: %s\n", key.c_str(), error.c_str());
            success = true;
        } else {
            for (const auto& note : root.notes) LogLine("%s: %s\n", key.c_str(), note.c_str());
            const auto base = Stem(key);
            std::lock_guard<std::mutex> lock(s.mutex);
            for (size_t i = 0; i < root.groupFiles.size(); ++i) {
                char suffix[16];
                std::snprintf(suffix, sizeof(suffix), "_%03u.wmo", static_cast<unsigned>(i));
                Reference file;
                file.id = root.groupFiles[i];
                file.path = base + suffix;
                s.dependencies[base + suffix] = file;
            }
            // Its lower details (<root>_NNN_lodN.wmo), by their FileDataIDs too.
            for (size_t level = 0; level < root.lodGroupFiles.size(); ++level) {
                for (size_t i = 0; i < root.lodGroupFiles[level].size(); ++i) {
                    char suffix[24];
                    std::snprintf(suffix, sizeof(suffix), "_%03u_lod%u.wmo", static_cast<unsigned>(i), static_cast<unsigned>(level + 1));
                    Reference file;
                    file.id = root.lodGroupFiles[level][i];
                    file.path = base + suffix;
                    s.dependencies[base + suffix] = file;
                }
            }
            bytes.swap(root.bytes);
        }
    } else if (ext == ".blp") {
        // BLP2 format version 1 is the client's native texture format.
        success = bytes.size() >= 148 && std::memcmp(bytes.data(), "BLP2\1\0\0\0", 8) == 0;
        if (!success) error = "texture is not a supported BLP2 file";
    } else {
        success = Fail(error, "Retail models reference only M2, SKIN, ANIM, BLP and WMO files");
    }

    if (!success) {
        bytes.clear();
        LogLine("%s: %s\n", key.c_str(), error.c_str());
        return false;
    }
    std::lock_guard<std::mutex> lock(s.mutex);
    s.preparedSizes[key] = static_cast<uint32_t>(bytes.size());
    return true;
}

bool LocalSource::ReadFileDataId(uint32_t id, std::vector<uint8_t>& bytes, std::string& error) {
    Reference ref;
    ref.id = id;
    return id && m_impl->Fetch(ref, bytes, error);
}

bool LocalSource::PathOf(uint32_t id, std::string& path) {
    path.clear();
    if (!id) return false;
    m_impl->EnsureTables();
    Reference ref;
    ref.id = id;
    const auto paths = m_impl->CandidatesLocked(ref);
    if (paths.empty()) return false;
    path = paths.front();
    return true;
}

void LocalSource::ReleaseModel(const char* name) {
    const auto key = Normalize(name);
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto model = m_impl->models.find(key);
    if (model == m_impl->models.end() || --model->second.second) return;
    for (auto it = m_impl->dependencies.begin(); it != m_impl->dependencies.end();) {
        if (it->second.owner == model->second.first) {
            m_impl->preparedSizes.erase(it->first);
            it = m_impl->dependencies.erase(it);
        } else {
            ++it;
        }
    }
    m_impl->preparedSizes.erase(key);
    m_impl->models.erase(model);
}

bool LocalSource::ParticleExtras(const char* name, std::vector<ParticleExtra>& extras) {
    extras.clear();
    const auto key = Normalize(name);
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto model = m_impl->models.find(key);
    if (model == m_impl->models.end() || !model->second.first) return false;
    extras = model->second.first->files.particles;
    return !extras.empty();
}

bool LocalSource::EdgeFades(const char* name, std::vector<EdgeFade>& fades) {
    fades.clear();
    const auto key = Normalize(name);
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto model = m_impl->models.find(key);
    if (model == m_impl->models.end() || !model->second.first) return false;
    fades = model->second.first->files.edgeFades;
    return !fades.empty();
}

bool LocalSource::DepthOpacities(const char* name, std::vector<DepthOpacity>& entries) {
    entries.clear();
    const auto key = Normalize(name);
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    const auto model = m_impl->models.find(key);
    if (model == m_impl->models.end() || !model->second.first) return false;
    entries = model->second.first->files.depthOpacities;
    return !entries.empty();
}

bool LocalSource::Physics(const char* name, std::vector<uint8_t>& bytes, std::string& from, std::string& error) {
    bytes.clear();
    from.clear();
    error.clear();
    uint32_t file = 0;
    {
        const auto key = Normalize(name);
        std::lock_guard<std::mutex> lock(m_impl->mutex);
        const auto model = m_impl->models.find(key);
        if (model == m_impl->models.end() || !model->second.first) return false;
        const ModelFiles& files = model->second.first->files;
        if (!files.physics.empty()) {
            bytes = files.physics;
            from = "PFDC";
            return true;
        }
        file = files.physicsFile;
    }
    if (!file) return false;
    from = "PFID " + std::to_string(file);
    return ReadFileDataId(file, bytes, error);  // outside the lock: the read takes it itself
}

LocalSource& Source() {
    static LocalSource source;
    return source;
}

}
