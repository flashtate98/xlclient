#ifndef ENGINE_SOURCE_BLIZZARDCORE_SOURCE_PACKAGES_MOPAQ_SFILEKINDS_H
#define ENGINE_SOURCE_BLIZZARDCORE_SOURCE_PACKAGES_MOPAQ_SFILEKINDS_H

#include <cctype>
#include <cstdio>
#include <cstring>

#include "SXC/Profiler/Profiler.h"

// FlashWOW: the kinds of file the profiler's file rows are split by (opens, loose-file checks on disk), by extension.
namespace Blizzard::Mopaq::Kinds {
    enum Kind : int { kModels, kTextures, kMaps, kSounds, kInterface, kDatabases, kOther, kCount };

    inline const char* Name(int kind) {
        static const char* const kNames[kCount] = {"models", "textures", "maps", "sounds", "interface", "databases", "other"};
        return kind >= 0 && kind < kCount ? kNames[kind] : "other";
    }

    inline Kind Of(const char* name) {
        if (!name) return kOther;
        const char* dot = std::strrchr(name, '.');
        if (!dot || std::strchr(dot, '\\') || std::strchr(dot, '/')) return kOther;
        char ext[8] = {};
        for (size_t i = 0; i + 1 < sizeof(ext) && dot[i + 1]; ++i) {
            ext[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(dot[i + 1])));
        }
        if (dot[std::strlen(ext) + 1]) return kOther;   // longer than any we know
        struct Entry { const char* ext; Kind kind; };
        static const Entry kEntries[] = {
            {"m2", kModels}, {"mdx", kModels}, {"skin", kModels}, {"anim", kModels}, {"skel", kModels}, {"phys", kModels},
            {"bone", kModels}, {"blp", kTextures}, {"tex", kTextures}, {"adt", kMaps}, {"wdt", kMaps}, {"wdl", kMaps},
            {"wmo", kMaps}, {"wav", kSounds}, {"mp3", kSounds}, {"ogg", kSounds}, {"lua", kInterface}, {"xml", kInterface},
            {"toc", kInterface}, {"ttf", kInterface}, {"dbc", kDatabases}, {"db2", kDatabases},
        };
        for (const Entry& e : kEntries) {
            if (std::strcmp(ext, e.ext) == 0) return e.kind;
        }
        return kOther;
    }

    // The profiler rows "<prefix>: <kind>", registered once per prefix (the caller keeps the array in a static).
    struct Rows {
        int row[kCount];
        explicit Rows(const char* prefix) {
            for (int k = 0; k < kCount; ++k) {
                char name[128];
                std::snprintf(name, sizeof(name), "%s: %s", prefix, Name(k));
                row[k] = SXC::Profiler::Register(name, SXC::Profiler::kCpuOnly);
            }
        }
        int For(const char* file) const { return row[Of(file)]; }
    };
}

#endif
