#ifndef ENGINE_SOURCE_RETAIL_LOCALSOURCE_H
#define ENGINE_SOURCE_RETAIL_LOCALSOURCE_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "Engine/Source/Retail/RetailModel.h"
#include "Engine/Source/Retail/SourceContext.h"

class SFileImpl;

namespace Retail {

// Serves Retail (MD21) models from the client's own archives and loose files.
//
// A model is recognised by its header, whatever its path, so a Retail model exported into a patch
// MPQ at its normal name ("creature/foo/foo.m2") is picked up the moment the engine opens it. Its
// skins, external animations, skeleton and textures are referenced by FileDataID inside the file;
// those are found through a listfile ("<FileDataID>;<path>" rows) and read from the archives too.
// Skins, animations and the model's own skeleton fall back to the conventional names next to the
// model, so only textures and parent skeletons strictly need a listfile entry.
//
// Nothing is converted on disk: each file is prepared in memory when it is opened (RetailModel.cpp).
class LocalSource {
public:
    LocalSource();
    ~LocalSource();
    LocalSource(const LocalSource&) = delete;
    LocalSource& operator=(const LocalSource&) = delete;

    // True for "retail/..." names, for files a loaded Retail model has published, and for any .m2
    // whose header is MD21. Always false while the source itself is reading the archives.
    bool Handles(const char* name);
    bool Exists(const char* name, std::string& error);
    // The prepared (engine-ready) bytes of a handled file.
    bool Read(const char* name, std::vector<uint8_t>& bytes, std::string& error);
    // FlashWOW: a handled file that is served exactly as the archives hold it (a natively read model, its skins and
    // animations, a texture) opens as the archives' own handle, so the background readers (AsyncFileRead) read it, not
    // the main thread at open (SFile::OpenEx). Prepare: the file needs preparing (or reporting): use Read.
    enum class Direct { Opened, Failed, Prepare };
    Direct OpenDirect(const char* name, SFileImpl** file, std::string& error);
    // Prepared size once read, otherwise the size on disk.
    bool Size(const char* name, uint32_t& size);
    // The raw bytes of a file by FileDataID (listfile.csv or the FilePath DB2s, then the archives).
    bool ReadFileDataId(uint32_t id, std::vector<uint8_t>& bytes, std::string& error);
    // The normalised archive path a FileDataID resolves to (listfile.csv or the FilePath DB2s).
    bool PathOf(uint32_t id, std::string& path);
    // Drops the published dependency names once the last CM2Shared using the model goes away.
    void ReleaseModel(const char* name);
    // A prepared model's EXP2 records, one per particle emitter (RetailModel.h, ParticleExtra). False when the
    // model isn't a retail one this source prepared or has no EXP2.
    bool ParticleExtras(const char* name, std::vector<ParticleExtra>& extras);
    // A prepared model's EDGF entries (the edge fade per material, RetailModel.h EdgeFade). False without.
    bool EdgeFades(const char* name, std::vector<EdgeFade>& fades);
    // A prepared model's DBOC entries (the depth-based opacity per material, RetailModel.h DepthOpacity). False without.
    bool DepthOpacities(const char* name, std::vector<DepthOpacity>& entries);
    // SXC: a prepared model's physics, a whole .phys (kb: item-physics): PFDC's payload, or the file its PFID names, read by
    // FileDataID. `from` says which ("PFDC" or "PFID <id>"). False when the model has neither, or the PFID file can't be read
    // (`error` then says why).
    bool Physics(const char* name, std::vector<uint8_t>& bytes, std::string& from, std::string& error);
    // FlashWOW (native M2 reading, characters): a model's .skel (by FileDataID, else next to `modelName`) and its parents
    // (SKPD), each as the file is: the model's own first, then its parent, and so on. The engine reads and combines them
    // itself (CM2Shared::SxcReadNative).
    struct SkeletonFile {
        uint32_t id = 0;
        std::vector<uint8_t> bytes;
    };
    bool SkeletonChain(const char* modelName, uint32_t skeletonId, std::vector<SkeletonFile>& chain, std::string& error);
    // The model file beside a skeleton (its path's .m2 for .skel), as the file is: a parent skeleton's model, whose events
    // the sequences a child inherits take (Retail::InheritEvents).
    bool SkeletonModel(uint32_t skeletonId, std::vector<uint8_t>& bytes, std::string& path, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

LocalSource& Source();
// FlashWOW: [Models] NativeM2 (read once): retail models without a .skel served as they are, for the engine to read.
bool NativeModels();
// FlashWOW: [Models] NativeSkeletons (read once; needs NativeM2): retail models with a .skel served as they are too.
bool NativeSkeletons();

// FlashWOW: true while the source reads the archives itself on this thread (its own lookups: SFile treats them as ordinary
// files). For the profiler's rows.
bool Bypassing();
// FlashWOW: [Models] BackgroundReads (read once): files served as they are open as the archives' handles (OpenDirect).
bool BackgroundReads();

// Reads a whole file through the client's normal lookup order (loose files, then patch MPQs),
// bypassing the Retail model hooks. Used for the Retail DB2 tables.
bool ReadArchiveFile(const char* path, std::vector<uint8_t>& bytes, std::string& error);
inline LocalSource& SourceForPath(const char*) { return Source(); }

}
#endif
