#include "Engine/Source/Retail/RetailWmo.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <set>

namespace Retail {
namespace {

// A chunk tag as the file stores it (bytes reversed: "MVER" is written "REVM").
constexpr uint32_t Tag(const char (&name)[5]) {
    return (uint32_t(uint8_t(name[0])) << 24) | (uint32_t(uint8_t(name[1])) << 16) | (uint32_t(uint8_t(name[2])) << 8) | uint32_t(uint8_t(name[3]));
}

std::string TagName(uint32_t tag) {
    return std::string{char(tag >> 24), char(tag >> 16), char(tag >> 8), char(tag)};
}

struct Chunk {
    uint32_t tag;
    const uint8_t* data;
    uint32_t size;
};

bool Fail(std::string& error, const std::string& message) {
    error = message;
    return false;
}

uint32_t U32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint16_t U16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }
void Put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void Put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }

// With `notes`, a chunk whose size runs past the end is cut at the end, as 3.3.5's positional reader in
// effect does (a retroported group whose MOGP size was 96 bytes too large loaded in 3.3.5, 2026-11-18).
bool Walk(const uint8_t* data, size_t size, std::vector<Chunk>& chunks, std::string& error, std::vector<std::string>* notes = nullptr) {
    for (size_t p = 0; p < size;) {
        if (size - p < 8) {
            if (notes && !chunks.empty()) {
                notes->push_back(std::to_string(size - p) + " stray bytes at the end ignored");
                return true;
            }
            return Fail(error, "truncated chunk header at " + std::to_string(p));
        }
        const uint32_t tag = U32(data + p);
        uint32_t length = U32(data + p + 4);
        p += 8;
        if (length > size - p) {
            if (!notes) return Fail(error, TagName(tag) + " runs past the end of the file");
            notes->push_back(TagName(tag) + " says " + std::to_string(length) + " bytes, " + std::to_string(size - p) + " are there; cut at the end");
            length = uint32_t(size - p);
        }
        chunks.push_back({tag, data + p, length});
        p += length;
    }
    return true;
}

const Chunk* Find(const std::vector<Chunk>& chunks, uint32_t tag, size_t nth = 0) {
    for (const auto& chunk : chunks) {
        if (chunk.tag == tag && nth-- == 0) return &chunk;
    }
    return nullptr;
}

struct Writer {
    std::vector<uint8_t>& out;

    size_t Begin(uint32_t tag) {
        const size_t at = out.size();
        out.resize(at + 8);
        Put32(out.data() + at, tag);
        return at;
    }
    void End(size_t at) { Put32(out.data() + at + 4, uint32_t(out.size() - at - 8)); }
    void Bytes(const void* data, size_t size) {
        const auto* p = static_cast<const uint8_t*>(data);
        out.insert(out.end(), p, p + size);
    }
    void Chunk(uint32_t tag, const void* data, size_t size) {
        const size_t at = Begin(tag);
        Bytes(data, size);
        End(at);
    }
    void Chunk(uint32_t tag, const std::vector<uint8_t>& data) { Chunk(tag, data.data(), data.size()); }
    void Copy(const Retail::Chunk* chunk, uint32_t tag) { chunk ? Chunk(tag, chunk->data, chunk->size) : Chunk(tag, nullptr, 0); }
};

// A string table as 3.3.5 reads it: offset 0 is an empty name (a material's "no texture"), each name
// null-terminated and padded to 4 bytes.
struct NameTable {
    std::vector<uint8_t> bytes = std::vector<uint8_t>(4, 0);
    std::map<std::string, uint32_t> offsets;

    uint32_t Add(const std::string& name) {
        if (name.empty()) return 0;
        const auto found = offsets.find(name);
        if (found != offsets.end()) return found->second;
        const uint32_t at = uint32_t(bytes.size());
        bytes.insert(bytes.end(), name.begin(), name.end());
        bytes.push_back(0);
        while (bytes.size() % 4) bytes.push_back(0);
        offsets[name] = at;
        return at;
    }
};

std::string ArchiveName(std::string path) {
    for (auto& c : path) if (c == '/') c = '\\';
    return path;
}

// Chunks of retail roots and groups 3.3.5 has no use for yet, named so the log says what isn't drawn.
// (MNLD, the dynamic lights, goes on to our point lights; MNLR, a group's references into it, isn't needed.)
// TODO(modern-wmos): MNLR's use (which group a light lights), MOLV,
// MFED, MGI2 (lower-detail counts, a density: nothing to use), MDDL, MOMX, MOPE, MPVD/MBVD and their group refs,
// MOLP/MOLS/MLSS/MLSP/MLSK (light points and shadows), MOTA, MFVR, MOP2.
const std::set<uint32_t> kRootCarried = {Tag("MVER"), Tag("MOHD"), Tag("MOTX"), Tag("MOMT"), Tag("MOGN"), Tag("MOGI"), Tag("MOSB"),
    Tag("MOSI"), Tag("MOPV"), Tag("MOPT"), Tag("MOPR"), Tag("MOVV"), Tag("MOVB"), Tag("MOLT"), Tag("MODS"), Tag("MODN"), Tag("MODI"),
    Tag("MODD"), Tag("MFOG"), Tag("MCVP"), Tag("GFID"), Tag("MNLD"), Tag("MOUV"), Tag("MDDI"), Tag("MAVG"), Tag("MAVD"),
    Tag("MBVD")};
const std::set<uint32_t> kGroupCarried = {Tag("MOPY"), Tag("MPY2"), Tag("MOVI"), Tag("MOVX"), Tag("MOVT"), Tag("MONR"), Tag("MOTV"),
    Tag("MOBA"), Tag("MOLR"), Tag("MODR"), Tag("MOBN"), Tag("MOBR"), Tag("MOCV"), Tag("MLIQ"), Tag("MORI"), Tag("MORB"), Tag("MOGX"),
    Tag("MOQG"), Tag("MOBS"), Tag("MDAL"), Tag("MAVR"), Tag("MBVR")};

void NoteLeftOut(const std::vector<Chunk>& chunks, const std::set<uint32_t>& carried, std::vector<std::string>& notes) {
    std::set<std::string> left;
    for (const auto& chunk : chunks) if (!carried.count(chunk.tag)) left.insert(TagName(chunk.tag));
    if (left.empty()) return;
    std::string list;
    for (const auto& name : left) list += (list.empty() ? "" : " ") + name;
    notes.push_back("not read yet: " + list);
}

// Group flags and the optional chunks they announce, in the order 3.3.5 reads them
// (CMapObjGroup::CreateOptionalDataPointers).
constexpr uint32_t kHasLights = 0x200, kHasDoodads = 0x800, kHasBsp = 0x1, kHasMpb = 0x400, kHasColors = 0x4, kHasLiquid = 0x1000,
    kHasStrips = 0x20000, kHasColors2 = 0x1000000, kHasUv2 = 0x2000000, kHasUv3 = 0x40000000;

}

bool IsRetailWmoRoot(const std::vector<uint8_t>& bytes) {
    std::vector<Chunk> chunks;
    std::string error;
    std::vector<std::string> notes;
    return Walk(bytes.data(), bytes.size(), chunks, error, &notes) && Find(chunks, Tag("MOHD")) && Find(chunks, Tag("GFID"));
}

bool PrepareWmoRoot(const std::vector<uint8_t>& raw, const PathOfFileDataId& pathOf, WmoRoot& root, std::string& error) {
    std::vector<Chunk> chunks;
    if (!Walk(raw.data(), raw.size(), chunks, error, &root.notes)) return false;
    const Chunk* mohd = Find(chunks, Tag("MOHD"));
    const Chunk* momt = Find(chunks, Tag("MOMT"));
    const Chunk* mogi = Find(chunks, Tag("MOGI"));
    if (!mohd || mohd->size < 64) return Fail(error, "no MOHD");
    if (!momt || momt->size % 64) return Fail(error, "no MOMT, or not 64-byte materials");
    if (!mogi || mogi->size % 32) return Fail(error, "no MOGI, or not 32-byte group infos");
    NoteLeftOut(chunks, kRootCarried, root.notes);

    const auto resolve = [&](uint32_t id, const char* what) -> std::string {
        if (!id) return {};
        std::string path;
        if (pathOf(id, path) && !path.empty()) return ArchiveName(path);
        root.notes.push_back(std::string(what) + " FileDataID " + std::to_string(id) + " has no path in the listfile");
        return {};
    };

    // Materials: since Legion the three texture fields are FileDataIDs and there is no MOTX. 3.3.5 wants
    // offsets into a name table.
    // Shaders 22 (Parallax) and 23 take further textures from fields that are a colour, flags and run-time
    // words elsewhere (color_3, flags_3, runTimeData[0..3]); 3.3.5 keeps its texture pointers in the run-time
    // words. Their names go into the same table, their offsets into SXMT (six per material, 0 for none) after
    // everything 3.3.5 reads (CMapObj::CreateMaterial).
    std::vector<uint8_t> materials(momt->data, momt->data + momt->size);
    std::vector<uint8_t> textureNames;
    std::vector<uint32_t> extraNames(materials.size() / 64 * 6, 0);
    bool anyExtra = false;
    if (const Chunk* motx = Find(chunks, Tag("MOTX"))) {
        textureNames.assign(motx->data, motx->data + motx->size);
    } else {
        NameTable names;
        for (size_t m = 0; m < materials.size(); m += 64) {
            for (size_t field : {size_t(0x0C), size_t(0x18), size_t(0x24)}) {
                Put32(materials.data() + m + field, names.Add(resolve(U32(materials.data() + m + field), "texture")));
            }
            const uint32_t shader = U32(materials.data() + m + 0x04);
            if (shader != 22 && shader != 23) continue;
            for (size_t k = 0; k < 6; k++) {
                const uint32_t id = U32(materials.data() + m + 0x28 + 4 * k);
                if (!id) continue;
                const std::string name = resolve(id, "texture");
                if (name.empty()) continue;
                extraNames[m / 64 * 6 + k] = names.Add(name);
                anyExtra = true;
            }
        }
        textureNames = std::move(names.bytes);
    }

    // Doodads: retail names them by FileDataID (MODI), and MODD's name field is an index into it.
    std::vector<uint8_t> doodadNames, doodadDefs;
    const Chunk* modd = Find(chunks, Tag("MODD"));
    if (modd) doodadDefs.assign(modd->data, modd->data + modd->size);
    if (const Chunk* modn = Find(chunks, Tag("MODN"))) {
        doodadNames.assign(modn->data, modn->data + modn->size);
    } else if (const Chunk* modi = Find(chunks, Tag("MODI"))) {
        NameTable names;
        std::vector<uint32_t> offsets;
        for (size_t i = 0; i + 4 <= modi->size; i += 4) offsets.push_back(names.Add(resolve(U32(modi->data + i), "doodad")));
        for (size_t d = 0; d + 40 <= doodadDefs.size(); d += 40) {
            const uint32_t word = U32(doodadDefs.data() + d), index = word & 0xFFFFFF;
            Put32(doodadDefs.data() + d, (word & 0xFF000000) | (index < offsets.size() ? offsets[index] : 0));
        }
        doodadNames = std::move(names.bytes);
    } else {
        doodadNames.assign(4, 0);
    }

    // The skybox: a name (MOSB), or since Legion a FileDataID (MOSI).
    std::vector<uint8_t> skybox(4, 0);
    if (const Chunk* mosb = Find(chunks, Tag("MOSB"))) {
        skybox.assign(mosb->data, mosb->data + mosb->size);
    } else if (const Chunk* mosi = Find(chunks, Tag("MOSI")); mosi && mosi->size >= 4) {
        const std::string name = resolve(U32(mosi->data), "skybox");
        skybox.assign(name.begin(), name.end());
        skybox.push_back(0);
        while (skybox.size() % 4) skybox.push_back(0);
    }

    if (const Chunk* gfid = Find(chunks, Tag("GFID"))) {
        // One entry per group, per LOD set after the first; the first set is the groups 3.3.5 draws. The sets: one
        // without MOHD's flag 0x10 (lod), else numLod (the base counted), 3 where it's 0 (wowdev).
        const size_t groups = mogi->size / 32;
        for (size_t i = 0; i < groups && (i + 1) * 4 <= gfid->size; i++) root.groupFiles.push_back(U32(gfid->data + i * 4));
        const uint16_t mohdFlags = U16(mohd->data + 0x3C), numLod = U16(mohd->data + 0x3E);
        const size_t sets = (mohdFlags & 0x10) ? (numLod ? numLod : 3) : 1;
        for (size_t level = 1; level < sets && (level + 1) * groups * 4 <= gfid->size; level++) {
            std::vector<uint32_t> ids;
            for (size_t i = 0; i < groups; i++) ids.push_back(U32(gfid->data + (level * groups + i) * 4));
            root.lodGroupFiles.push_back(std::move(ids));
        }
    }

    Writer w{root.bytes};
    root.bytes.clear();
    const uint32_t version = 17;
    w.Chunk(Tag("MVER"), &version, 4);
    w.Copy(mohd, Tag("MOHD"));
    w.Chunk(Tag("MOTX"), textureNames);
    w.Chunk(Tag("MOMT"), materials);
    w.Copy(Find(chunks, Tag("MOGN")), Tag("MOGN"));
    w.Copy(mogi, Tag("MOGI"));
    w.Chunk(Tag("MOSB"), skybox);
    w.Copy(Find(chunks, Tag("MOPV")), Tag("MOPV"));
    w.Copy(Find(chunks, Tag("MOPT")), Tag("MOPT"));
    w.Copy(Find(chunks, Tag("MOPR")), Tag("MOPR"));
    w.Copy(Find(chunks, Tag("MOVV")), Tag("MOVV"));
    w.Copy(Find(chunks, Tag("MOVB")), Tag("MOVB"));
    w.Copy(Find(chunks, Tag("MOLT")), Tag("MOLT"));
    w.Copy(Find(chunks, Tag("MODS")), Tag("MODS"));
    w.Chunk(Tag("MODN"), doodadNames);
    w.Chunk(Tag("MODD"), doodadDefs);
    w.Copy(Find(chunks, Tag("MFOG")), Tag("MFOG"));
    if (const Chunk* mcvp = Find(chunks, Tag("MCVP"))) w.Copy(mcvp, Tag("MCVP"));
    if (anyExtra) w.Chunk(Tag("SXMT"), extraNames.data(), extraNames.size() * 4);
    // The dynamic lights (MNLD), as they are, for our point lights (SXC/Lights' VisitWmos). MNLR (the groups'
    // references) isn't needed: each light is placed by its own position.
    if (const Chunk* mnld = Find(chunks, Tag("MNLD"))) w.Copy(mnld, Tag("MNLD"));
    // The materials' UV animation (MOUV: per material two UV speeds, the first and second set, per second), for our WMO
    // shader (CMapObj's SxcUvScroll; the casino's roulette floor glow, conveyor belts).
    if (const Chunk* mouv = Find(chunks, Tag("MOUV"))) w.Copy(mouv, Tag("MOUV"));
    // The doodads' colour brightness (MDDI: a float per MODD entry), for CMapObj's retail doodad light. Only with data:
    // its presence says the doodad colours hold just the local light (an empty one, as in 106 roots, says nothing).
    if (const Chunk* mddi = Find(chunks, Tag("MDDI")); mddi && mddi->size) w.Copy(mddi, Tag("MDDI"));
    // The ambient volumes (kb: modern-wmos 5): the WMO-wide one (MAVG), spheres (MAVD), boxes (MBVD), for CMapObj's
    // retail doodad light. Most are empty (all black) and read as none.
    for (const uint32_t tag : {Tag("MAVG"), Tag("MAVD"), Tag("MBVD")}) {
        if (const Chunk* volumes = Find(chunks, tag); volumes && volumes->size) w.Copy(volumes, tag);
    }
    // A marker: this root was retail's, for the rules that differ (CMapObj::SxcRetail: antiportals). By the root, not the
    // groups' MPY2: antiportal groups keep a MOPY.
    w.Chunk(Tag("SXRT"), nullptr, 0);
    return true;
}

void EmptyWmoGroup(std::vector<uint8_t>& bytes) {
    bytes.clear();
    Writer out{bytes};
    const uint32_t version = 17;
    out.Chunk(Tag("MVER"), &version, 4);
    const size_t at = out.Begin(Tag("MOGP"));
    const std::vector<uint8_t> header(0x44, 0);
    out.Bytes(header.data(), header.size());
    for (const uint32_t tag : {Tag("MOPY"), Tag("MOVI"), Tag("MOVT"), Tag("MONR"), Tag("MOTV"), Tag("MOBA")}) out.Chunk(tag, nullptr, 0);
    out.End(at);
}

bool PrepareWmoGroup(const std::vector<uint8_t>& raw, WmoGroup& group, std::string& error) {
    std::vector<Chunk> top;
    if (!Walk(raw.data(), raw.size(), top, error, &group.notes)) return false;
    const Chunk* mogp = Find(top, Tag("MOGP"));
    if (!mogp || mogp->size < 0x44) return Fail(error, "no MOGP");
    std::vector<Chunk> chunks;
    if (!Walk(mogp->data + 0x44, mogp->size - 0x44, chunks, error, &group.notes)) return false;
    NoteLeftOut(chunks, kGroupCarried, group.notes);

    std::vector<uint8_t> header(mogp->data, mogp->data + 0x44);
    uint32_t flags = U32(header.data() + 8);

    // Faces: MOPY (8-bit flags and material ids) or MPY2 (since Dragonflight, 16 bits each), written as they are: the
    // client reads either (CMapObjGroup::CreateDataPointers, SMOPoly). TODO(modern-wmos): MPY2's flags past 0xFF.
    std::vector<uint8_t> faces;
    uint32_t facesTag = Tag("MOPY");
    size_t faceSize = 2;
    if (const Chunk* mopy = Find(chunks, Tag("MOPY"))) {
        faces.assign(mopy->data, mopy->data + mopy->size);
    } else if (const Chunk* mpy2 = Find(chunks, Tag("MPY2"))) {
        faces.assign(mpy2->data, mpy2->data + mpy2->size);
        facesTag = Tag("MPY2");
        faceSize = 4;
    }
    // Neither: a group without geometry (only portals, MOPL: written with empty geometry chunks), or a lower detail
    // (below, once the indices are read).

    // Indices: MOVX (32-bit) where a group has more than 65,536 vertices; 3.3.5 indexes with 16 bits.
    std::vector<uint8_t> indices;
    if (const Chunk* movi = Find(chunks, Tag("MOVI"))) {
        indices.assign(movi->data, movi->data + movi->size);
    } else if (const Chunk* movx = Find(chunks, Tag("MOVX"))) {
        for (size_t i = 0; i + 4 <= movx->size; i += 4) {
            const uint32_t index = U32(movx->data + i);
            if (index > 0xFFFF) return Fail(error, "an index past 65,535 (MOVX); 3.3.5 groups index with 16 bits");
            indices.push_back(uint8_t(index));
            indices.push_back(uint8_t(index >> 8));
        }
    }

    // A lower detail (<root>_NNN_lodN.wmo) has triangles but no faces (no collision of its own): one face per
    // triangle, its batch's material, no flags (3.3.5 draws by batch; the faces are for collision and picking).
    // MPY2, since a lower detail's materials sit at the end of the root's list, past 255 in a large WMO (the
    // seawall's 510).
    if (faces.empty() && !indices.empty()) {
        facesTag = Tag("MPY2");
        faceSize = 4;
        faces.assign(indices.size() / 6 * 4, 0);
        if (const Chunk* moba = Find(chunks, Tag("MOBA"))) {
            for (size_t b = 0; b + 24 <= moba->size; b += 24) {
                const uint8_t* batch = moba->data + b;
                const uint32_t first = U32(batch + 12) / 3, count = U16(batch + 16) / 3;
                const uint16_t material = (batch[22] & 0x2) ? U16(batch + 10) : batch[23];
                for (uint32_t t = first; t < first + count && t * 4 + 3 < faces.size(); t++) {
                    Put16(faces.data() + t * 4 + 2, material);
                }
            }
        }
        group.notes.push_back("no faces (a lower detail): one per triangle, from its batches");
    } else if (faces.empty()) {
        group.notes.push_back("no faces (a group without geometry)");
    }

    const Chunk* movt = Find(chunks, Tag("MOVT"));
    if (movt && movt->size % 12) return Fail(error, "MOVT is not 12-byte vertices");
    const size_t vertexCount = movt ? movt->size / 12 : 0;
    if (faces.size() / faceSize != indices.size() / 6) return Fail(error, std::to_string(faces.size() / faceSize) + " faces for " + std::to_string(indices.size() / 6) + " triangles");
    if (vertexCount > 0x10000) return Fail(error, std::to_string(vertexCount) + " vertices; 3.3.5 groups index with 16 bits");

    // Batches: since Legion the first 10 bytes are no bounding box and a material past 255 sits at byte 10
    // (batch flag 0x2). 3.3.5 culls batches by their box: computed from the batch's vertices. A material past 255
    // stays at byte 10 with the flag, over the box's top z, which the client then computes itself
    // (CMapObjGroup::CreateDataPointers, SMOBatchFile).
    std::vector<uint8_t> batches;
    if (const Chunk* moba = Find(chunks, Tag("MOBA"))) batches.assign(moba->data, moba->data + moba->size);
    for (size_t b = 0; b + 24 <= batches.size(); b += 24) {
        uint8_t* batch = batches.data() + b;
        const uint16_t first = U16(batch + 18), last = U16(batch + 20);
        float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
        for (size_t v = first; v <= last && v < vertexCount; v++) {
            for (int k = 0; k < 3; k++) {
                float c;
                std::memcpy(&c, movt->data + v * 12 + k * 4, 4);
                lo[k] = std::min(lo[k], c);
                hi[k] = std::max(hi[k], c);
            }
        }
        const uint8_t batchFlags = batch[22];
        const uint16_t material = (batchFlags & 0x2) ? U16(batch + 10) : batch[23];
        for (int k = 0; k < 3; k++) {
            const bool any = lo[k] <= hi[k];
            Put16(batch + k * 2, uint16_t(int16_t(any ? std::max(-32768.0f, std::floor(lo[k])) : 0)));
            Put16(batch + 6 + k * 2, uint16_t(int16_t(any ? std::min(32767.0f, std::ceil(hi[k])) : 0)));
        }
        if (material > 0xFF) {
            Put16(batch + 10, material);
            batch[23] = 0;
            batch[22] = batchFlags | 0x2;
        } else {
            batch[23] = uint8_t(material);
            batch[22] = batchFlags & ~0x2;
        }
    }

    // The optional chunks, written only where both the flag and the chunk are there (3.3.5 reads by flag).
    const auto keep = [&](uint32_t flag, bool present) { if (!present) flags &= ~flag; return present && (flags & flag); };
    flags &= ~kHasMpb;   // MPBV/MPBP/MPBI/MPBG: not in retail files
    if (flags & kHasUv3) {
        flags &= ~kHasUv3;
        group.notes.push_back("a third UV set (TODO: shaders that read it)");
    }

    std::vector<uint8_t> body;
    Writer w{body};
    w.Chunk(facesTag, faces);
    w.Chunk(Tag("MOVI"), indices);
    w.Copy(movt, Tag("MOVT"));
    w.Copy(Find(chunks, Tag("MONR")), Tag("MONR"));
    w.Copy(Find(chunks, Tag("MOTV")), Tag("MOTV"));
    w.Chunk(Tag("MOBA"), batches);
    if (keep(kHasLights, Find(chunks, Tag("MOLR")) != nullptr)) w.Copy(Find(chunks, Tag("MOLR")), Tag("MOLR"));
    if (keep(kHasDoodads, Find(chunks, Tag("MODR")) != nullptr)) w.Copy(Find(chunks, Tag("MODR")), Tag("MODR"));
    if (keep(kHasBsp, Find(chunks, Tag("MOBN")) && Find(chunks, Tag("MOBR")))) {
        w.Copy(Find(chunks, Tag("MOBN")), Tag("MOBN"));
        w.Copy(Find(chunks, Tag("MOBR")), Tag("MOBR"));
    }
    // Vertex colours: with flag 0x1000000 but not 0x4 a group's only MOCV is the second set (whose alpha blends
    // the two-layer shaders' textures); 3.3.5 reads that case too (base colour, second set).
    const Chunk* colors = Find(chunks, Tag("MOCV"));
    const Chunk* colors2 = Find(chunks, Tag("MOCV"), 1);
    if (!(flags & kHasColors) && (flags & kHasColors2)) {
        colors2 = colors;
        colors = nullptr;
    }
    if (keep(kHasColors, colors != nullptr)) w.Copy(colors, Tag("MOCV"));
    if (keep(kHasLiquid, Find(chunks, Tag("MLIQ")) != nullptr)) w.Copy(Find(chunks, Tag("MLIQ")), Tag("MLIQ"));
    if (keep(kHasStrips, Find(chunks, Tag("MORI")) && Find(chunks, Tag("MORB")))) {
        w.Copy(Find(chunks, Tag("MORI")), Tag("MORI"));
        w.Copy(Find(chunks, Tag("MORB")), Tag("MORB"));
    }
    // The second UV set by the chunk, not the flag: retail groups carry their MOTVs without flags 0x2000000 /
    // 0x40000000 (the casino's group 27, flags 0x83002805, has four), and 3.3.5 reads the second by the flag.
    if (Find(chunks, Tag("MOTV"), 1)) flags |= kHasUv2;
    if (keep(kHasUv2, Find(chunks, Tag("MOTV"), 1) != nullptr)) w.Copy(Find(chunks, Tag("MOTV"), 1), Tag("MOTV"));
    if (keep(kHasColors2, colors2 != nullptr)) w.Copy(colors2, Tag("MOCV"));

    // Our WMO shader's extra vertex data (kb: our-shaders), after everything 3.3.5 reads: it walks the
    // optional chunks by flag and stops, so these are never seen there. The third UV set (shaders 18, 20,
    // 23) as SXT3, the fourth (23's fourth layer) as SXT4, Dragonflight's MOC2 (23's weights) as SXC2;
    // CMapObjGroup::Create hands them to SXC::Wmo.
    // (By the chunk alone: with the flag only, 23's third layer had no UVs and drew one texel, a flat grey.)
    if (const Chunk* motv3 = Find(chunks, Tag("MOTV"), 2)) w.Copy(motv3, Tag("SXT3"));
    if (const Chunk* motv4 = Find(chunks, Tag("MOTV"), 3)) w.Copy(motv4, Tag("SXT4"));
    if (const Chunk* moc2 = Find(chunks, Tag("MOC2"))) w.Copy(moc2, Tag("SXC2"));
    // Query faces (Dragonflight on): an invisible skin of faces with MPY2 flag 0x100, a block from MOGX's first value
    // on, each with its ground type in MOQG (face - start). As SXQG: the start, then the ground types; the footstep
    // lookup reads them (CMapObjDef::SxcQueryGroundType).
    const Chunk* mogx = Find(chunks, Tag("MOGX"));
    const Chunk* moqg = Find(chunks, Tag("MOQG"));
    if (mogx && mogx->size >= 4 && moqg && moqg->size >= 4) {
        std::vector<uint8_t> query(mogx->data, mogx->data + 4);
        query.insert(query.end(), moqg->data, moqg->data + (moqg->size & ~size_t(3)));
        w.Chunk(Tag("SXQG"), query);
    }
    // Shadow batches (MOBS, 24 bytes as MOBA): the group's opaque batches merged into one draw (the first one's
    // material, split past 65,535 indices), each alpha-keyed batch kept with its own material for the alpha test,
    // alpha-blended batches and materials with flag 0x100 left out [confirmed over patch-V's 1,927 groups that carry
    // it, 2026-11-27]. Same indices as MOBA. As SXSB, 12 bytes each: index start (32), count, first and last vertex,
    // material (16 each; the large-material flag resolved); the sun's shadow draws them (RenderMapObjGroupsShadowMap).
    if (const Chunk* mobs = Find(chunks, Tag("MOBS"))) {
        std::vector<uint8_t> shadow;
        uint32_t dropped = 0;
        for (size_t b = 0; b + 24 <= mobs->size; b += 24) {
            const uint8_t* e = mobs->data + b;
            const uint32_t start = U32(e + 12);
            const uint16_t count = U16(e + 16), first = U16(e + 18), last = U16(e + 20);
            const uint16_t material = (e[22] & 0x2) ? U16(e + 10) : e[23];
            if (!count || uint64_t(start) + count > indices.size() / 2 || first > last || last >= vertexCount) {
                ++dropped;
                continue;
            }
            const size_t at = shadow.size();
            shadow.resize(at + 12);
            Put32(shadow.data() + at, start);
            Put16(shadow.data() + at + 4, count);
            Put16(shadow.data() + at + 6, first);
            Put16(shadow.data() + at + 8, last);
            Put16(shadow.data() + at + 10, material);
        }
        if (dropped) group.notes.push_back(std::to_string(dropped) + " shadow batches (MOBS) outside the group's indices or vertices, dropped");
        if (!shadow.empty()) w.Chunk(Tag("SXSB"), shadow);
    }
    // The group's own ambient colour (MDAL, BGRA as MOHD's), in place of the root's for this group; alpha 255 reads as
    // "the root's" (Seyri's reading). In patch-V [confirmed, 2026-11-28] 699 of 714 are white with alpha 255 (likely
    // the exporter's default; a white ambient would wash every room out), the 15 set ones (caves, mines, the Kul Tiras
    // ship, the garrison inn) alpha 0 - one equal to its root's colour, so a replacement, not a multiplier - and no
    // flag of their own (flags2 0). As SXAL, the set ones only.
    if (const Chunk* mdal = Find(chunks, Tag("MDAL")); mdal && mdal->size >= 4 && mdal->data[3] != 0xFF) {
        w.Chunk(Tag("SXAL"), mdal->data, 4);
    }
    // The ambient volumes this group lies in (u16 indices into the root's MAVD / MBVD), as SXAR / SXBR.
    if (const Chunk* mavr = Find(chunks, Tag("MAVR")); mavr && mavr->size >= 2) w.Copy(mavr, Tag("SXAR"));
    if (const Chunk* mbvr = Find(chunks, Tag("MBVR")); mbvr && mbvr->size >= 2) w.Copy(mbvr, Tag("SXBR"));
    Put32(header.data() + 8, flags);

    group.bytes.clear();
    Writer out{group.bytes};
    const uint32_t version = 17;
    out.Chunk(Tag("MVER"), &version, 4);
    const size_t at = out.Begin(Tag("MOGP"));
    out.Bytes(header.data(), header.size());
    out.Bytes(body.data(), body.size());
    out.End(at);
    return true;
}

}
