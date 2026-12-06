#include "SXC/Ui/RayTool.h"

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "SXC/Api/sxc_world.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/World/World.h"
#include "SXC/Wmo/Wmo.h"
#include "SXC/Ui/OcclusionView.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"
#include "WoW/Source/WorldClient/Types.h"
#include "WoW/Source/WorldClient/World.h"
#include "Engine/Source/Gx/CGxTex.h"
#include "Engine/Source/Services/Texture.h"
#include <algorithm>

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    constexpr float kReach = 3000.0f;            // how far the ray looks
    constexpr uint32_t kSolid = 0x100171;        // the camera's collision mask: terrain, WMOs, doodads with collision
    constexpr uint32_t kWater = 0x120171;        // the same, stopping at the water's surface
    constexpr float kTile = 533.33333f;          // an ADT tile, yd
    constexpr float kChunk = kTile / 16.0f;
    constexpr size_t kMaxPins = 8;

    struct Pick {
        bool valid = false;
        float pos[3] = {};
        float fromCamera = 0.0f;   // along the ray
        std::string what;          // what was hit
        bool water = false;        // the water's surface came first
        float waterDepth = 0.0f;   // from that surface down the ray to the ground behind it
        std::vector<std::string> surface;   // a WMO's surface: triangle, material, shader, textures, colours
    };

    struct Pin {
        Pick pick;
        int number = 0;
    };

    bool g_live = true;        // read what lies under the mouse every frame
    bool g_armed = false;      // the next left click in the world pins a spot
    bool g_keepArmed = false;
    float g_ring = 0.0f;       // a ring around the character at this radius (0: none)
    Pick g_hover;
    std::vector<Pin> g_pins;
    int g_nextNumber = 1;

    float Length(float x, float y, float z) {
        return std::sqrt(x * x + y * y + z * z);
    }

    bool Player(float out[3]) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);

        if (!s.in_world) {
            return false;
        }

        out[0] = s.player_position.x, out[1] = s.player_position.y, out[2] = s.player_position.z;
        return true;
    }

    std::string Describe(const World::HitTestDebug& debug, const float pos[3]) {
        char text[256];

        if (debug.m_numModels > 0 && debug.m_models[0].m_name) {
            const World::HitTestDebug::Model& m = debug.m_models[0];

            if (debug.m_type == 4) {
                std::snprintf(text, sizeof(text), "WMO %s, group %u%s%s", m.m_name, m.m_groupNum, m.m_groupName ? " " : "", m.m_groupName ? m.m_groupName : "");
            } else {
                std::snprintf(text, sizeof(text), "%s %s", debug.m_type == 1 ? "doodad" : "model", m.m_name);
            }

            return text;
        }

        // ADT tiles are named map_X_Y with X from the world's y.
        const int tileX = static_cast<int>(std::floor(32.0f - pos[1] / kTile));
        const int tileY = static_cast<int>(std::floor(32.0f - pos[0] / kTile));
        const int chunkX = static_cast<int>(std::floor((32.0f * kTile - pos[1]) / kChunk)) % 16;
        const int chunkY = static_cast<int>(std::floor((32.0f * kTile - pos[0]) / kChunk)) % 16;
        std::snprintf(text, sizeof(text), "terrain, tile %d_%d, chunk %d,%d", tileX, tileY, chunkX, chunkY);
        return text;
    }

    // Retail's WMO shaders by id (wowdev's WMO page, MOMT), for the surface readout.
    const char* WmoShaderName(uint32_t shader) {
        static const char* const kNames[] = {
            "Diffuse", "Specular", "Metal", "Env", "Opaque", "EnvMetal", "TwoLayerDiffuse", "TwoLayerEnvMetal",
            "TwoLayerTerrain", "DiffuseEmissive", "waterWindow", "MaskedEnvMetal", "EnvMetalEmissive",
            "TwoLayerDiffuseOpaque", "submarineWindow", "TwoLayerDiffuseEmissive", "DiffuseTerrain",
            "AdditiveMaskedEnvMetal", "TwoLayerDiffuseMod2x", "TwoLayerDiffuseMod2xNA", "TwoLayerDiffuseAlpha", "Lod",
            "Parallax", "UnkDFShader",
        };
        return shader < sizeof(kNames) / sizeof(kNames[0]) ? kNames[shader] : "?";
    }

    void Line(std::vector<std::string>& out, const char* format, ...) {
        char text[512];
        va_list args;
        va_start(args, format);
        std::vsnprintf(text, sizeof(text), format, args);
        va_end(args);
        out.emplace_back(text);
    }

    // Whether the segment p + (q - p) t, t in [0, 1], passes through the box (slabs).
    bool SegmentInBox(const float p[3], const float q[3], const CAaBox& box) {
        const float lo[3] = { box.b.x, box.b.y, box.b.z }, hi[3] = { box.t.x, box.t.y, box.t.z };
        float t0 = 0.0f, t1 = 1.0f;

        for (int a = 0; a < 3; a++) {
            const float d = q[a] - p[a];

            if (std::fabs(d) < 1e-9f) {
                if (p[a] < lo[a] || p[a] > hi[a]) return false;
                continue;
            }

            float ta = (lo[a] - p[a]) / d, tb = (hi[a] - p[a]) / d;
            if (ta > tb) std::swap(ta, tb);
            t0 = ta > t0 ? ta : t0;
            t1 = tb < t1 ? tb : t1;
            if (t0 > t1) return false;
        }

        return true;
    }

    // Where the segment meets the triangle (both sides), as t along it; Moeller-Trumbore.
    bool SegmentTriangle(const float p[3], const float d[3], const C3Vector& a, const C3Vector& b, const C3Vector& c, float& t) {
        const float e1[3] = { b.x - a.x, b.y - a.y, b.z - a.z }, e2[3] = { c.x - a.x, c.y - a.y, c.z - a.z };
        const float h[3] = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
        const float det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];

        if (std::fabs(det) < 1e-12f) return false;

        const float inv = 1.0f / det;
        const float s[3] = { p[0] - a.x, p[1] - a.y, p[2] - a.z };
        const float u = inv * (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]);
        if (u < 0.0f || u > 1.0f) return false;

        const float qv[3] = { s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0] };
        const float v = inv * (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]);
        if (v < 0.0f || u + v > 1.0f) return false;

        t = inv * (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]);
        return t >= 0.0f && t <= 1.0f;
    }

    bool g_drawnFaces = true;   // read the WMO's drawn triangles, not the collision ones (material 255: collision only)

    // The WMO triangle the ray meets, and what draws it. The camera's mask meets collidable faces only, often a
    // collision-only hull (material 255) in front of what's drawn: with g_drawnFaces the WMO it found is then
    // searched along the same ray for the nearest drawn triangle (loaded groups, in the WMO's own space).
    // `drawnAt`: where along the ray that triangle lies (0..1), when one was found.
    std::vector<std::string> DescribeSurface(const C3Vector& start, const C3Vector& end, float& drawnAt) {
        std::vector<std::string> out;
        C3Vector s = start, e = end;
        float t = 1.0f;
        uint16_t hitFace = 0xFFFF;
        CMapObj* mapObj = nullptr;
        CMapObjDef* def = nullptr;
        CMapObjDefGroup* defGroup = nullptr;
        drawnAt = -1.0f;

        if (!CMap::VectorIntersect(&s, &e, kSolid, 0x100, &t, &hitFace, &mapObj, &def, &defGroup) || !mapObj || !defGroup || hitFace == 0xFFFF) {
            return out;
        }

        uint32_t groupNum = defGroup->m_groupNum;
        uint32_t face = hitFace;
        bool drawn = false;

        if (g_drawnFaces && def && mapObj->m_header) {
            const C3Vector ls = start * def->m_invMat, le = end * def->m_invMat;
            const float p[3] = { ls.x, ls.y, ls.z }, q[3] = { le.x, le.y, le.z };
            const float d[3] = { q[0] - p[0], q[1] - p[1], q[2] - p[2] };
            float best = 2.0f;
            const uint32_t groups = mapObj->m_header->m_nGroups < 512 ? mapObj->m_header->m_nGroups : 512;

            for (uint32_t g = 0; g < groups; g++) {
                const CMapObjGroup* group = mapObj->m_mapObjGroupArray[g];

                if (!group || !group->m_polyList || !group->m_indices || !group->m_vertexList || !SegmentInBox(p, q, group->m_bbox)) {
                    continue;
                }

                const uint32_t faces = static_cast<uint32_t>(group->m_polyListSize);

                for (uint32_t f = 0; f < faces && 3 * f + 2 < static_cast<uint32_t>(group->m_indicesCount); f++) {
                    if (group->m_polyList[f].m_materialId == SMOPoly::kNoMaterial) continue;

                    const uint16_t* i = &group->m_indices[3 * f];
                    const uint32_t n = static_cast<uint32_t>(group->m_vertexListCount);
                    if (i[0] >= n || i[1] >= n || i[2] >= n) continue;

                    float ft;
                    if (SegmentTriangle(p, d, group->m_vertexList[i[0]], group->m_vertexList[i[1]], group->m_vertexList[i[2]], ft) && ft < best) {
                        best = ft, groupNum = g, face = f, drawn = true;
                    }
                }
            }

            if (drawn) drawnAt = best;
        }

        CMapObjGroup* group = groupNum < 512 ? mapObj->m_mapObjGroupArray[groupNum] : nullptr;

        if (!group || !group->m_polyList || face >= static_cast<uint32_t>(group->m_polyListSize)) {
            return out;
        }

        const uint32_t headerFlags = mapObj->m_header ? mapObj->m_header->m_flags : 0;
        const bool unified = (headerFlags & 0x2) != 0;
        Line(out, "%s", mapObj->m_wmoName);
        Line(out, "root flags 0x%02x (%s)", headerFlags, unified ? "unified" : "classic");
        Line(out, "group %u %s, flags 0x%08x (%s)", groupNum, group->m_groupName ? group->m_groupName : "",
            static_cast<uint32_t>(group->m_flags), (group->m_flags & 0x2000) ? "interior" : (group->m_flags & 0x8) ? "exterior" : "neither");

        // The ambient its interior lights with: the WMO's (MOHD), or the group's own (MDAL) where it has one.
        const CImVector& rootAmbient = mapObj->m_argbColor;

        if (group->m_sxcHasAmbient) {
            const CImVector& own = group->m_sxcAmbient;
            Line(out, "ambient: the group's own %u,%u,%u (MDAL; the WMO's %u,%u,%u)%s", own.r, own.g, own.b, rootAmbient.r, rootAmbient.g,
                rootAmbient.b, SXC::Wmo::GroupAmbient() == 0 ? " - off, the WMO's used" :
                SXC::Wmo::GroupAmbient() == 2 ? " - for doodads and units only, the walls use the WMO's" : "");
        } else {
            Line(out, "ambient: the WMO's %u,%u,%u (MOHD)", rootAmbient.r, rootAmbient.g, rootAmbient.b);
        }

        const SMOPoly& poly = group->m_polyList[face];
        Line(out, "triangle %u (%s), face flags 0x%04x, material %u of %d", face,
            drawn ? "the nearest drawn one" : g_drawnFaces ? "collision; no drawn one on the ray" : "collision",
            poly.m_flags | (poly.m_flagsHigh << 8), poly.m_materialId, mapObj->m_materialsCount);

        // A retail query face (flag 0x100): its own ground type (MOQG), what footsteps play over it.
        if ((poly.m_flagsHigh & 0x1) && group->m_sxcQueryTypes && face >= group->m_sxcQueryStart && face - group->m_sxcQueryStart < group->m_sxcQueryCount) {
            Line(out, "query face: ground type %u (TerrainType)", group->m_sxcQueryTypes[face - group->m_sxcQueryStart]);
        }

        const uint32_t index = static_cast<uint32_t>(face) * 3;

        for (int32_t i = 0; i < group->m_batchListCount; i++) {
            const SMOBatch& batch = group->m_batchList[i];

            if (index >= batch.m_indexStart && index < batch.m_indexStart + batch.m_indexCount) {
                const char* kind = i < group->m_transparencyBatchesCount ? "transition"
                    : i < group->m_transparencyBatchesCount + group->m_intBatchCount ? "interior" : "exterior";
                Line(out, "batch %d (%s), vertices %u-%u, material %u", i, kind, batch.m_vertexStart, batch.m_vertexEnd, batch.m_material);
                break;
            }
        }

        // Retail's shadow batches (MOBS): which one casts this triangle into the sun's shadow, if any.
        if (group->m_sxcShadowBatchCount) {
            int32_t casting = -1;

            for (uint32_t i = 0; i < group->m_sxcShadowBatchCount; i++) {
                const CMapObjGroup::SxcShadowBatch& shadow = group->m_sxcShadowBatches[i];

                if (index >= shadow.indexStart && index < shadow.indexStart + shadow.indexCount) {
                    casting = static_cast<int32_t>(i);
                    break;
                }
            }

            const SMOMaterial* material = poly.m_materialId < mapObj->m_materialsCount ? &mapObj->m_materialList[poly.m_materialId] : nullptr;

            if (casting >= 0) {
                Line(out, "shadow batch %d of %u (MOBS), material %u", casting, group->m_sxcShadowBatchCount, group->m_sxcShadowBatches[casting].material);
            } else if (material && material->m_blendMode == 2 && !(material->m_flags & 0x100)) {
                Line(out, "in no shadow batch of %u (MOBS); blended: casts through the alpha key's test", group->m_sxcShadowBatchCount);
            } else {
                Line(out, "in no shadow batch of %u (MOBS): casts no sun shadow", group->m_sxcShadowBatchCount);
            }
        }

        if (poly.m_materialId < mapObj->m_materialsCount) {
            SMOMaterial& material = mapObj->m_materialList[poly.m_materialId];
            const MapObjCata::ShaderNote note = MapObjCata::Note(material);
            const uint32_t fileShader = note.known ? note.retail : material.m_shader;
            Line(out, "shader in the file: %u %s", fileShader, WmoShaderName(fileShader));

            const uint32_t ours = MapObjCata::OurShaderId(material, material.m_shader);

            if (unified && SXC::Wmo::OurShader() && SXC::Wmo::Covers(ours)) {
                Line(out, "drawn with: our WMO shader, id %u %s", ours, WmoShaderName(ours));
            } else if (unified && MapObjCata::Drawn(material.m_shader)) {
                Line(out, "drawn with: Cataclysm's effect %u (MapObjU%s)", material.m_shader, WmoShaderName(material.m_shader));
            } else {
                Line(out, "drawn with: 3.3.5's %s effect %u %s", unified ? "unified" : "classic", material.m_shader, WmoShaderName(material.m_shader));
            }

            if (note.reason && ours == material.m_shader) {
                Line(out, "  why: %s", note.reason);
            }

            Line(out, "blend mode %u, flags 0x%x, flags2 0x%x", material.m_blendMode, material.m_flags, material.m_flags2);
            const uint32_t offsets[3] = { material.m_texture1, material.m_texture2, material.m_texture3 };

            for (uint32_t k = 0; k < 3; k++) {
                if (mapObj->m_textureNameList && offsets[k] < static_cast<uint32_t>(mapObj->m_texturesSize) && mapObj->m_textureNameList[offsets[k]]) {
                    Line(out, "texture %u: %s", k + 1, &mapObj->m_textureNameList[offsets[k]]);
                }
            }
        }

        // The corners: vertex colour (MOCV, as the client fixed it), the blend set's alpha, the UV sets.
        for (uint32_t k = 0; k < 3; k++) {
            const uint16_t v = group->m_indices[index + k];
            char colour[48] = "-", blend[16] = "-", uv2[32] = "";

            if (group->m_colorVertexList && v < group->m_colorVertexListSize) {
                const CImVector& c = group->m_colorVertexList[v];
                std::snprintf(colour, sizeof(colour), "%u,%u,%u a%u", c.r, c.g, c.b, c.a);
            }

            if (group->m_colorVertexListExtra && v < group->m_colorVertexListExtraSize) {
                std::snprintf(blend, sizeof(blend), "%u", group->m_colorVertexListExtra[v].a);
            }

            if (group->m_textureVertexList2 && v < group->m_textureVertexList2Count) {
                std::snprintf(uv2, sizeof(uv2), " / %.2f,%.2f", group->m_textureVertexList2[v].x, group->m_textureVertexList2[v].y);
            }

            const C2Vector uv = v < group->m_textureVertexListCount ? group->m_textureVertexList[v] : C2Vector(0.0f, 0.0f);
            Line(out, "corner %u (vertex %u): MOCV %s, blend alpha %s, uv %.2f,%.2f%s", k, v, colour, blend, uv.x, uv.y, uv2);
        }

        // Retail's lower details (CMapObj::SxcLodGroup): the level the group draws at from the camera, and that lower
        // detail's batches, their materials and the textures bound (the GPU texture's size and kind). Everything above
        // is the full group's: collision stays its own.
        if (def && mapObj->m_header && (mapObj->m_header->m_flags & 0x10) && groupNum < static_cast<uint32_t>(mapObj->m_groupInfoCount)) {
            const C3Vector cam = start * def->m_invMat;
            // The box the level is chosen by (World.cpp's SxcLodDistance): the group's, or the whole WMO's.
            const CAaBox& box = SXC::Wmo::LodPerGroup() ? mapObj->m_groupInfo[groupNum].m_boundingBox : mapObj->m_bbox;
            const float dx = std::max({ box.b.x - cam.x, 0.0f, cam.x - box.t.x });
            const float dy = std::max({ box.b.y - cam.y, 0.0f, cam.y - box.t.y });
            const float dz = std::max({ box.b.z - cam.z, 0.0f, cam.z - box.t.z });
            const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
            const uint32_t numLod = mapObj->m_header->m_numLod;
            const uint32_t level = SXC::Wmo::LodLevel(distance, numLod);
            CMapObjGroup* lod = mapObj->SxcLodGroup(static_cast<int32_t>(groupNum), distance);
            Line(out, "lower detail: level %u (numLod %u) at %.0f yd%s", level, numLod, distance,
                 level && lod == group ? ": not loaded or missing, the full group draws" : "");

            for (int32_t i = 0; lod && lod != group && i < lod->m_batchListCount; i++) {
                const SMOBatch& batch = lod->m_batchList[i];
                Line(out, "  lod batch %d: indices %u+%u, vertices %u-%u, material %u", i, batch.m_indexStart, batch.m_indexCount,
                     batch.m_vertexStart, batch.m_vertexEnd, batch.m_material);

                if (batch.m_material >= mapObj->m_materialsCount) {
                    continue;
                }

                SMOMaterial& material = mapObj->m_materialList[batch.m_material];
                const MapObjCata::ShaderNote note = MapObjCata::Note(material);
                Line(out, "    shader %u (drawn %u), blend %u, flags 0x%x", note.known ? note.retail : material.m_shader,
                     MapObjCata::OurShaderId(material, material.m_shader), material.m_blendMode, material.m_flags);

                for (uint32_t k = 0; k < 2; k++) {
                    CTexture* texture = material.Textures()[k];
                    CGxTex* gx = texture ? TextureGetGxTex(texture, 0, nullptr) : nullptr;
                    Line(out, "    texture %u: %s; GPU %ux%u, target %d, format %d", k + 1, texture ? texture->m_filename : "-",
                         gx ? gx->m_width : 0, gx ? gx->m_height : 0, gx ? static_cast<int>(gx->m_target) : -1,
                         gx ? static_cast<int>(gx->m_format) : -1);
                }
            }

            if (lod && lod != group) {
                Line(out, "  lod group: %d vertices, %d indices, %s", lod->m_vertexListCount, lod->m_indicesCount,
                     lod->m_colorVertexList ? "vertex colours" : "no vertex colours");
            }
        }

        return out;
    }

    // What the ray from the camera through a window point meets first.
    Pick Cast(float windowX, float windowY) {
        Pick pick;
        float o[3], d[3];

        if (!SXC::WorldApi::FromWindow(windowX, windowY, o, d)) {
            return pick;
        }

        const C3Vector start(o[0], o[1], o[2]);
        const C3Vector end(o[0] + d[0] * kReach, o[1] + d[1] * kReach, o[2] + d[2] * kReach);
        World::HitTestDebug debug{};
        C3Vector hit;
        float solid = 1.0f;

        if (!World::Intersect(start, end, &hit, &solid, kSolid, &debug)) {
            return pick;
        }

        C3Vector wet;
        float water = 1.0f;
        pick.water = World::Intersect(start, end, &wet, &water, kWater, nullptr) && water < solid - 1e-5f;
        pick.valid = true;
        pick.pos[0] = pick.water ? wet.x : hit.x;
        pick.pos[1] = pick.water ? wet.y : hit.y;
        pick.pos[2] = pick.water ? wet.z : hit.z;
        pick.fromCamera = (pick.water ? water : solid) * kReach;
        pick.waterDepth = pick.water ? (solid - water) * kReach : 0.0f;
        pick.what = pick.water ? "water surface; behind it " + Describe(debug, &hit.x) : Describe(debug, &hit.x);

        if (!pick.water && debug.m_type == 4) {
            float drawnAt;
            pick.surface = DescribeSurface(start, end, drawnAt);

            // The marker and the distances on the drawn surface the readout describes.
            if (drawnAt >= 0.0f) {
                pick.pos[0] = start.x + (end.x - start.x) * drawnAt;
                pick.pos[1] = start.y + (end.y - start.y) * drawnAt;
                pick.pos[2] = start.z + (end.z - start.z) * drawnAt;
                pick.fromCamera = drawnAt * kReach;
            }
        }

        return pick;
    }

    void Readout(const Pick& pick, const float player[3], bool hasPlayer) {
        ImGui::TextWrapped("%s", pick.what.c_str());
        ImGui::Text("at %.1f, %.1f, %.1f", pick.pos[0], pick.pos[1], pick.pos[2]);
        ImGui::Text("camera  %.1f yd", pick.fromCamera);

        if (hasPlayer) {
            const float dx = pick.pos[0] - player[0], dy = pick.pos[1] - player[1], dz = pick.pos[2] - player[2];
            ImGui::Text("you     %.1f yd (%.1f flat, %+.1f up)", Length(dx, dy, dz), std::sqrt(dx * dx + dy * dy), dz);
        }

        if (pick.water) {
            ImGui::Text("water to the ground behind: %.1f yd along the ray", pick.waterDepth);
        }

        if (!pick.surface.empty()) {
            ImGui::PushID(&pick);
            ImGui::SeparatorText("WMO surface");
            ImGui::SameLine();

            if (ImGui::SmallButton("Copy")) {
                std::string text;
                for (const std::string& line : pick.surface) text += line + "\n";
                ImGui::SetClipboardText(text.c_str());
            }

            ImGui::SetItemTooltip("The surface readout as text, to paste into a bug report or a chat.");

            for (const std::string& line : pick.surface) {
                ImGui::TextUnformatted(line.c_str());
            }

            ImGui::PopID();
        }
    }

    // A marker over the world: a dot and a label.
    void Mark(ImDrawList* draw, const float pos[3], ImU32 colour, const char* label) {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        float x, y;

        if (!SXC::WorldApi::ToWindow(pos[0], pos[1], pos[2], x, y)) {
            return;
        }

        const ImVec2 at(x * size.x, y * size.y);
        draw->AddCircleFilled(at, 4.0f, colour);
        draw->AddCircle(at, 5.0f, IM_COL32(0, 0, 0, 200), 0, 1.5f);

        if (label && *label) {
            draw->AddText(ImVec2(at.x + 8.0f, at.y - 7.0f), IM_COL32(0, 0, 0, 220), label);
            draw->AddText(ImVec2(at.x + 7.0f, at.y - 8.0f), colour, label);
        }
    }

    // WMO faces by their flags (all 16 bits: MOPY's 8 and retail MPY2's high byte), drawn hot pink over the world and
    // through walls: to find what retail's unknown face flags (0x100 on invisible collision faces in the goblin WMOs,
    // kb: modern-wmos) mark. Loaded groups of the placed WMOs within the radius, each group's matching faces cached.
    bool g_flagFaces = false;
    uint32_t g_flagMask = 0x100;
    float g_flagRadius = 150.0f;
    constexpr uint32_t kMaxFlagFaces = 30000;   // per frame: ImGui's lists, not the GPU's

    struct FlagCache {
        const SMOPoly* polys = nullptr;
        int32_t count = 0;
        uint32_t mask = 0;
        std::vector<uint32_t> faces;
    };

    std::unordered_map<const CMapObjGroup*, FlagCache> g_flagCache;

    const std::vector<uint32_t>& FlaggedFaces(const CMapObjGroup* group) {
        FlagCache& c = g_flagCache[group];

        if (c.polys != group->m_polyList || c.count != group->m_polyListSize || c.mask != g_flagMask) {
            c.polys = group->m_polyList;
            c.count = group->m_polyListSize;
            c.mask = g_flagMask;
            c.faces.clear();

            for (int32_t f = 0; f < group->m_polyListSize && 3 * f + 2 < group->m_indicesCount; f++) {
                const SMOPoly& poly = group->m_polyList[f];

                if ((poly.m_flags | (poly.m_flagsHigh << 8)) & g_flagMask) {
                    c.faces.push_back(static_cast<uint32_t>(f));
                }
            }
        }

        return c.faces;
    }

    // Returns the faces drawn; `found` the matching faces within the radius (more than drawn past the cap).
    uint32_t FlagFaces(ImDrawList* draw, const float centre[3], uint32_t& found) {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float r2 = g_flagRadius * g_flagRadius;
        uint32_t drawn = 0;
        found = 0;

        if (g_flagCache.size() > 4096) {
            g_flagCache.clear();
        }

        for (CMapObjDef* def = CMap::mapObjDefHash.m_fulllist.Head(); def; def = CMap::mapObjDefHash.m_fulllist.Next(def)) {
            CMapObj* obj = def->m_owner;
            const CAaBox& box = def->m_bbox;
            const float dx = std::max({ box.b.x - centre[0], 0.0f, centre[0] - box.t.x });
            const float dy = std::max({ box.b.y - centre[1], 0.0f, centre[1] - box.t.y });
            const float dz = std::max({ box.b.z - centre[2], 0.0f, centre[2] - box.t.z });

            if (!obj || !obj->m_isGroupLoaded || dx * dx + dy * dy + dz * dz > r2) {
                continue;
            }

            for (int32_t g = 0; g < static_cast<int32_t>(obj->m_mapObjGroupCount); g++) {
                const CMapObjGroup* group = obj->m_mapObjGroupArray[g];

                if (!group || !(group->m_unkLoadedFlag & 1) || !group->m_polyList || !group->m_indices || !group->m_vertexList) {
                    continue;
                }

                for (uint32_t f : FlaggedFaces(group)) {
                    const uint16_t* i = &group->m_indices[3 * f];
                    const int32_t n = group->m_vertexListCount;

                    if (i[0] >= n || i[1] >= n || i[2] >= n) {
                        continue;
                    }

                    const C3Vector a = group->m_vertexList[i[0]] * def->m_mat;
                    const C3Vector b = group->m_vertexList[i[1]] * def->m_mat;
                    const C3Vector c = group->m_vertexList[i[2]] * def->m_mat;
                    const float mx = (a.x + b.x + c.x) / 3.0f - centre[0], my = (a.y + b.y + c.y) / 3.0f - centre[1], mz = (a.z + b.z + c.z) / 3.0f - centre[2];

                    if (mx * mx + my * my + mz * mz > r2) {
                        continue;
                    }

                    found++;
                    float ax, ay, bx, by, cx, cy;

                    if (drawn >= kMaxFlagFaces || !SXC::WorldApi::ToWindow(a.x, a.y, a.z, ax, ay) ||
                        !SXC::WorldApi::ToWindow(b.x, b.y, b.z, bx, by) || !SXC::WorldApi::ToWindow(c.x, c.y, c.z, cx, cy)) {
                        continue;
                    }

                    const ImVec2 pa(ax * size.x, ay * size.y), pb(bx * size.x, by * size.y), pc(cx * size.x, cy * size.y);
                    draw->AddTriangleFilled(pa, pb, pc, IM_COL32(255, 20, 147, 60));
                    draw->AddTriangle(pa, pb, pc, IM_COL32(255, 20, 147, 200), 1.0f);
                    drawn++;
                }
            }
        }

        return drawn;
    }

    // A group's name only when that group is loaded: CMapObj::GetGroupName reads the group unchecked, and while a
    // teleport loads the overlay still draws, with the old WMO's groups gone (crash in Crestfall, 2026-11-27).
    const char* LoadedGroupName(const CMapObj* obj, uint32_t index) {
        if (!obj || !obj->m_isGroupLoaded || index >= static_cast<uint32_t>(std::min(obj->m_groupInfoCount, 512))) {
            return nullptr;
        }

        const CMapObjGroup* group = obj->m_mapObjGroupArray[index];
        return group && (group->m_unkLoadedFlag & 1) ? group->m_groupName : nullptr;
    }

    // Whether a placement is still in the map's list (the viewer's placement outlives its unloading by a frame or more).
    bool StillPlaced(const CMapObjDef* wanted) {
        for (CMapObjDef* def = CMap::mapObjDefHash.m_fulllist.Head(); def; def = CMap::mapObjDefHash.m_fulllist.Next(def)) {
            if (def == wanted) {
                return true;
            }
        }

        return false;
    }

    // WMO portals (MOPT/MOPR) as surfaces over the world: each portal once, from the side the camera is on, coloured by
    // the group it leads into - pink an exterior group, yellow an interior one - with the target group's number and name
    // when near. Loaded groups of the placed WMOs within the radius. 3.3.5's walk looks through a portal only from the
    // side its ref faces (CMapObj::RenderThruPortals), as drawn here.
    bool g_portals = false;
    bool g_portalLabels = true;
    float g_portalRadius = 200.0f;

    uint32_t PortalsDraw(ImDrawList* draw, const float centre[3]) {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float r2 = g_portalRadius * g_portalRadius;
        const C3Vector cam = CWorldScene::s_activeWorldView;
        uint32_t drawn = 0;

        for (CMapObjDef* def = CMap::mapObjDefHash.m_fulllist.Head(); def; def = CMap::mapObjDefHash.m_fulllist.Next(def)) {
            CMapObj* obj = def->m_owner;
            const CAaBox& box = def->m_bbox;
            const float dx = std::max({ box.b.x - centre[0], 0.0f, centre[0] - box.t.x });
            const float dy = std::max({ box.b.y - centre[1], 0.0f, centre[1] - box.t.y });
            const float dz = std::max({ box.b.z - centre[2], 0.0f, centre[2] - box.t.z });

            if (!obj || !obj->m_isGroupLoaded || !obj->m_portalList || !obj->m_portalRefList || !obj->m_portalVertexList ||
                dx * dx + dy * dy + dz * dz > r2) {
                continue;
            }

            const C3Vector camLocal = cam * def->m_invMat;

            for (int32_t g = 0; g < std::min(obj->m_groupInfoCount, 512); g++) {
                const CMapObjGroup* group = obj->m_mapObjGroupArray[g];

                if (!group || !(group->m_unkLoadedFlag & 1) || !group->m_portalCount) {
                    continue;
                }

                for (uint32_t r = 0; r < static_cast<uint32_t>(group->m_portalCount); r++) {
                    const uint32_t refIndex = static_cast<uint32_t>(group->m_portalStart) + r;

                    if (refIndex >= static_cast<uint32_t>(obj->m_portalRefCount)) {
                        break;
                    }

                    const SMOPortalRef& ref = obj->m_portalRefList[refIndex];

                    if (ref.m_portalIndex >= obj->m_portalsCount || ref.m_groupIndex == 0xFFFF || ref.m_groupIndex >= obj->m_groupInfoCount) {
                        continue;
                    }

                    const SMOPortal& portal = obj->m_portalList[ref.m_portalIndex];
                    float side = portal.m_plane.n.x * camLocal.x + portal.m_plane.n.y * camLocal.y + portal.m_plane.n.z * camLocal.z + portal.m_plane.d;

                    if (ref.m_side < 0) {
                        side = -side;
                    }

                    if (side < 0.0f || portal.m_count < 3) {
                        continue;
                    }

                    ImVec2 points[16];
                    C3Vector mid(0.0f, 0.0f, 0.0f);
                    const uint32_t n = std::min<uint32_t>(portal.m_count, 16);
                    bool onScreen = true;

                    for (uint32_t k = 0; k < n && onScreen; k++) {
                        const C3Vector p = obj->m_portalVertexList[portal.m_startVertex + k] * def->m_mat;
                        float x, y;
                        onScreen = SXC::WorldApi::ToWindow(p.x, p.y, p.z, x, y);
                        points[k] = ImVec2(x * size.x, y * size.y);
                        mid = C3Vector(mid.x + p.x / n, mid.y + p.y / n, mid.z + p.z / n);
                    }

                    const float mx = mid.x - centre[0], my = mid.y - centre[1], mz = mid.z - centre[2];

                    if (!onScreen || mx * mx + my * my + mz * mz > r2) {
                        continue;
                    }

                    const bool exterior = (obj->GetGroupFlags(ref.m_groupIndex) & 0x8) != 0;
                    const ImU32 colour = exterior ? IM_COL32(255, 60, 200, 255) : IM_COL32(255, 220, 40, 255);
                    draw->AddConvexPolyFilled(points, static_cast<int>(n), (colour & 0x00FFFFFF) | 0x40000000);
                    draw->AddPolyline(points, static_cast<int>(n), colour, ImDrawFlags_Closed, 2.0f);
                    drawn++;

                    float lx, ly;

                    if (g_portalLabels && mx * mx + my * my + mz * mz < 80.0f * 80.0f && SXC::WorldApi::ToWindow(mid.x, mid.y, mid.z, lx, ly)) {
                        const char* name = LoadedGroupName(obj, ref.m_groupIndex);
                        char label[160];
                        std::snprintf(label, sizeof label, "portal %u: %d -> %u %s", ref.m_portalIndex, g, ref.m_groupIndex, name ? name : "");
                        const ImVec2 at(lx * size.x, ly * size.y);
                        draw->AddText(ImVec2(at.x + 1.0f, at.y + 1.0f), IM_COL32(0, 0, 0, 220), label);
                        draw->AddText(at, colour, label);
                    }
                }
            }
        }

        return drawn;
    }

    // 3.3.5's occlusion, last frame (SXC/Ui/OcclusionView): the edges that fed the clip buffer and what it culled. Red: a
    // terrain chunk's far edge that hid what's behind it; dim yellow: one that hid nothing more; green: a chunk with holes
    // (opens its columns); cyan: occluder lines (antiportals' top edges, the world occluders), bright where they hid.
    // Orange circles: what the buffer culled (models, groups, chunks, liquids).
    float g_occlusionRadius = 400.0f;
    bool g_occlusionCulled = true;

    void OcclusionDraw(ImDrawList* draw, const float centre[3], uint32_t counts[4]) {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        const float r2 = g_occlusionRadius * g_occlusionRadius;
        auto near = [&](const C3Vector& p) {
            const float dx = p.x - centre[0], dy = p.y - centre[1], dz = p.z - centre[2];
            return dx * dx + dy * dy + dz * dz <= r2;
        };

        for (const SXC::OcclusionView::Segment& s : SXC::OcclusionView::Segments()) {
            if (!near(s.a) && !near(s.b)) {
                continue;
            }

            float ax, ay, bx, by;

            if (!SXC::WorldApi::ToWindow(s.a.x, s.a.y, s.a.z, ax, ay) || !SXC::WorldApi::ToWindow(s.b.x, s.b.y, s.b.z, bx, by)) {
                continue;
            }

            ImU32 colour;
            float width = 1.0f;

            if (s.kind == SXC::OcclusionView::kTerrainHoles) {
                colour = IM_COL32(60, 230, 90, 200);
                counts[1]++;
            } else if (s.kind == SXC::OcclusionView::kOccluder) {
                colour = s.raised ? IM_COL32(40, 230, 255, 255) : IM_COL32(40, 230, 255, 110);
                width = s.raised ? 3.0f : 1.5f;
                counts[2]++;
            } else {
                colour = s.raised ? IM_COL32(255, 40, 40, 255) : IM_COL32(255, 220, 60, 90);
                width = s.raised ? 3.0f : 1.0f;
                counts[0] += s.raised ? 1 : 0;
            }

            draw->AddLine(ImVec2(ax * size.x, ay * size.y), ImVec2(bx * size.x, by * size.y), colour, width);
        }

        for (const SXC::OcclusionView::Culled& c : SXC::OcclusionView::CulledThings()) {
            counts[3]++;
            float x, y;

            if (!g_occlusionCulled || !near(c.centre) || !SXC::WorldApi::ToWindow(c.centre.x, c.centre.y, c.centre.z, x, y)) {
                continue;
            }

            draw->AddCircle(ImVec2(x * size.x, y * size.y), c.box ? 7.0f : 4.0f, IM_COL32(255, 150, 30, 230), 0, 2.0f);
        }
    }

    // A circle on the ground around the character, drawn segment by segment where both ends show.
    void Ring(ImDrawList* draw, const float centre[3], float radius) {
        const ImVec2 size = ImGui::GetIO().DisplaySize;
        constexpr int kSegments = 96;
        ImVec2 last;
        bool lastShown = false;

        for (int i = 0; i <= kSegments; i++) {
            const float a = static_cast<float>(i) / kSegments * 6.2831853f;
            const float px = centre[0] + std::cos(a) * radius, py = centre[1] + std::sin(a) * radius;
            float pz = centre[2];
            SXC::WorldApi::GroundHeight(px, py, pz);
            float x, y;
            const bool shown = SXC::WorldApi::ToWindow(px, py, pz + 0.2f, x, y);
            const ImVec2 at(x * size.x, y * size.y);

            if (shown && lastShown) {
                draw->AddLine(last, at, IM_COL32(255, 200, 60, 220), 2.0f);
            }

            last = at;
            lastShown = shown;
        }
    }
}

namespace SXC::RayTool {
    void DrawPanel(void* user) {
        ImGuiIO& io = ImGui::GetIO();
        float player[3] = {};
        const bool hasPlayer = Player(player);
        // WantCaptureMouse also holds while a popup is open (a combo's list): the readout must not follow the mouse
        // over the world behind an open list - its lines move the list, and the two chased each other every frame.
        const bool overUi = io.WantCaptureMouse || ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || ImGui::IsAnyItemActive() ||
                            ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
        const ImVec2 mouse = io.MousePos;
        const bool mouseInWindow = mouse.x >= 0.0f && mouse.y >= 0.0f && io.DisplaySize.x > 0.0f && io.DisplaySize.y > 0.0f;

        ImGui::Checkbox("Live under the mouse", &g_live);
        ImGui::SetItemTooltip("Read what lies under the mouse every frame (one ray, %.0f yd).", kReach);
        ImGui::SameLine();

        if (ImGui::Button(g_armed ? "Click a spot... (Esc)" : "Pin a spot")) {
            g_armed = !g_armed;
        }

        ImGui::SetItemTooltip("The next left click in the world pins the spot; its distances follow you as you move.");
        ImGui::SameLine();
        ImGui::Checkbox("Keep pinning", &g_keepArmed);
        ImGui::Checkbox("WMOs: drawn triangles", &g_drawnFaces);
        ImGui::SetItemTooltip("On a WMO, read the nearest drawn triangle along the ray instead of the collision face the ray "
            "stops at (often an invisible collision hull, material 255). Off: the collision face, as before.");
        ImGui::SameLine();

        static uint32_t s_relit = 0xFFFFFFFF;
        if (ImGui::Button("Relight WMO doodads")) {
            s_relit = CMapObj::SxcRelightDoodads();
        }

        ImGui::SetItemTooltip("Light every placed WMO's interior doodads again with the current settings (doodad light, group "
            "ambient, ambient volumes) - the doodads' light is otherwise worked out only as a WMO loads.");
        if (s_relit != 0xFFFFFFFF) {
            ImGui::SameLine();
            ImGui::TextDisabled("%u relit", s_relit);
        }

        if (g_armed && ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            g_armed = false;
        }

        const bool overWorld = !overUi && mouseInWindow;
        g_hover = Pick();

        if (overWorld && (g_live || g_armed)) {
            g_hover = Cast(mouse.x / io.DisplaySize.x, mouse.y / io.DisplaySize.y);
        }

        // While armed, the world's left click is ours: the game doesn't target or turn.
        if (g_armed && overWorld) {
            ImGui::SetNextFrameWantCaptureMouse(true);

            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && g_hover.valid) {
                if (g_pins.size() >= kMaxPins) {
                    g_pins.erase(g_pins.begin());
                }

                g_pins.push_back(Pin{ g_hover, g_nextNumber++ });
                g_armed = g_keepArmed;
            }
        }

        ImGui::SeparatorText("Under the mouse");

        if (g_hover.valid) {
            Readout(g_hover, player, hasPlayer);
        } else {
            ImGui::TextDisabled(overWorld ? "nothing within %.0f yd" : "(the mouse is over the overlay)", kReach);
        }

        ImGui::SeparatorText("Ring around you");
        ImGui::SetNextItemWidth(200.0f);
        ImGui::SliderFloat("radius (yd)", &g_ring, 0.0f, 500.0f, g_ring > 0.0f ? "%.0f" : "off");
        ImGui::SetItemTooltip("A circle on the ground around the character, to see where a reach ends. Ctrl+click to type a value.");

        ImGui::SeparatorText("WMO faces by flag");
        ImGui::Checkbox("show (hot pink)", &g_flagFaces);
        ImGui::SetItemTooltip("Every WMO triangle within the radius whose face flags meet the mask, drawn over the world and "
            "through walls. 0x100: retail's unknown flag on invisible collision faces (goblin WMOs). MOPY's own: 0x01 "
            "transition, 0x02 no camera collision, 0x04 detail, 0x08 collision, 0x10 hint, 0x20 render, 0x40 cull objects.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70.0f);
        ImGui::InputScalar("mask", ImGuiDataType_U32, &g_flagMask, nullptr, nullptr, "%04X", ImGuiInputTextFlags_CharsHexadecimal);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("within (yd)", &g_flagRadius, 10.0f, 1000.0f, "%.0f");
        uint32_t flagFound = 0, flagDrawn = 0;
        ImDrawList* world = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());

        if (g_flagFaces && hasPlayer) {
            flagDrawn = FlagFaces(world, player, flagFound);
            ImGui::TextDisabled("%u faces within %.0f yd, %u on screen%s", flagFound, g_flagRadius, flagDrawn,
                                flagDrawn >= kMaxFlagFaces ? " (capped)" : "");
        }

        ImGui::SeparatorText("Occlusion (3.3.5's terrain culling)");
        bool recording = SXC::OcclusionView::Recording();

        if (ImGui::Checkbox("show what culls", &recording)) {
            SXC::OcclusionView::SetRecording(recording);
        }

        ImGui::SetItemTooltip("3.3.5 hides what lies behind and below a screen-space horizon raised by the terrain chunks' far "
            "edges and the occluder lines. Red: a terrain edge that hid something; dim yellow: one that hid nothing more; green: "
            "a chunk with holes (opens its span); cyan: occluder lines (antiportals, the world occluders). Orange circles: "
            "what got culled.");
        ImGui::SameLine();
        bool culling = (CWorld::enables & Enable_Culling) != 0;

        if (ImGui::Checkbox("terrain culling on", &culling)) {
            CWorld::enables = culling ? (CWorld::enables | Enable_Culling) : (CWorld::enables & ~Enable_Culling);
        }

        ImGui::SetItemTooltip("The console's showCull: off draws everything the frustum and portals leave.");

        // Where 3.3.5 thinks the camera is (CWorldScene::LocateViewer3: the first WMO face straight below it). Inside an
        // interior group, the outside is only drawn through that group's portals.
        if (CMapObjDef* viewer = CWorldScene::s_viewerMapObjDef; viewer && CWorldScene::s_viewerMapObjGroups.m_count && StillPlaced(viewer) && viewer->m_owner) {
            CMapObj* mapObj = viewer->m_owner;
            const uint32_t groupNum = CWorldScene::s_viewerMapObjGroups.m_data[0];
            const char* groupName = LoadedGroupName(mapObj, groupNum);
            const char* file = std::strrchr(mapObj->m_wmoName, '\\');
            ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "camera counts as inside %s, group %u%s%s%s", file ? file + 1 : mapObj->m_wmoName,
                               groupNum, groupName ? " (" : "", groupName ? groupName : "", groupName ? ")" : "");
            ImGui::SetItemTooltip("3.3.5 places the camera in the WMO group whose face lies first straight below it. In an interior "
                "group the outside is drawn only through that group's portals.");

            // The WMO's doodad sets: show one beside set 0, to look through them.
            if (mapObj->m_isGroupLoaded && mapObj->m_doodadSetList && mapObj->m_doodadSetCount > 1) {
                const auto setName = [&](uint32_t i) {
                    char text[64];
                    const SMODoodadSet& set = mapObj->m_doodadSetList[i];
                    std::snprintf(text, sizeof(text), "%u %.20s (%u)", i, set.m_name, set.m_count);
                    return std::string(text);
                };

                const uint32_t current = static_cast<uint32_t>(viewer->m_doodadSet) < mapObj->m_doodadSetCount ? static_cast<uint32_t>(viewer->m_doodadSet) : 0;
                ImGui::SetNextItemWidth(260.0f);

                if (ImGui::BeginCombo("doodad set", setName(current).c_str())) {
                    for (uint32_t i = 0; i < mapObj->m_doodadSetCount; i++) {
                        if (ImGui::Selectable(setName(i).c_str(), i == current) && i != current) {
                            CMapObj::SxcShowDoodadSet(viewer, i);
                        }
                    }

                    ImGui::EndCombo();
                }

                ImGui::SetItemTooltip("This WMO's doodad sets. Set 0 (the global doodads) always draws; the chosen set draws beside "
                    "it. Others are hidden, not freed; a set is made the first time it's chosen. Back to normal when the WMO "
                    "reloads.");
            }
        } else {
            ImGui::TextDisabled("camera counts as outside");
        }

        if (recording) {
            ImGui::Checkbox("mark what got culled", &g_occlusionCulled);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("draw within (yd)", &g_occlusionRadius, 20.0f, 2000.0f, "%.0f");
            uint32_t counts[4] = {};

            if (hasPlayer) {
                OcclusionDraw(world, player, counts);
            }

            ImGui::TextDisabled("%u hiding terrain edges, %u hole edges, %u occluder edges near you; %u things culled",
                                counts[0], counts[1], counts[2], counts[3]);

            // The portal fills: screen areas written with depth after terrain and WMOs, so the sky, units, M2s and
            // water drawn later can't show there. Magenta: the screen outside the portals the outside is seen through;
            // blue: portals into rooms seen from outside.
            const ImGuiViewport* vp = ImGui::GetMainViewport();
            uint32_t fills[2] = {};

            for (const SXC::OcclusionView::Fill& f : SXC::OcclusionView::Fills()) {
                const ImVec2 a(vp->Pos.x + f.minX * vp->Size.x, vp->Pos.y + (1.0f - f.maxY) * vp->Size.y);
                const ImVec2 b(vp->Pos.x + f.maxX * vp->Size.x, vp->Pos.y + (1.0f - f.minY) * vp->Size.y);
                const ImU32 colour = f.exterior ? IM_COL32(255, 60, 255, 220) : IM_COL32(80, 140, 255, 220);
                world->AddRectFilled(a, b, (colour & 0x00FFFFFF) | 0x30000000);
                world->AddRect(a, b, colour, 0.0f, 0, 2.0f);
                fills[f.exterior ? 1 : 0]++;
            }

            ImGui::TextDisabled("portal fills: %u outside the portals (magenta), %u into rooms (blue)", fills[1], fills[0]);

            static const char* const kVerdicts[] = { "not tested (linked to nothing visited this frame)", "drawn (terrain's list)",
                "culled by the view frustum", "culled by an occlusion volume", "culled by the clip buffer",
                "drawn (a WMO group's portal frustums)", "culled by a WMO group's portal frustums" };
            const uint32_t verdict = SXC::OcclusionView::PlayerVerdict();
            ImGui::Text("your character: %s", verdict < 7 ? kVerdicts[verdict] : "?");
        }

        ImGui::Checkbox("show portals", &g_portals);
        ImGui::SetItemTooltip("Every WMO portal near you as a surface, seen from the side the camera is on and coloured by the "
            "group it leads into: pink an exterior group, yellow an interior one. Labels near you: portal index, from group -> "
            "to group and its name.");

        if (g_portals) {
            ImGui::SameLine();
            ImGui::Checkbox("labels", &g_portalLabels);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("within (yd)##portals", &g_portalRadius, 20.0f, 1000.0f, "%.0f");

            if (hasPlayer) {
                ImGui::TextDisabled("%u portal faces drawn", PortalsDraw(world, player));
            }
        }

        bool skipFills = SXC::OcclusionView::SkipFills();

        if (ImGui::Checkbox("skip portal fills", &skipFills)) {
            SXC::OcclusionView::SetSkipFills(skipFills);
        }

        ImGui::SetItemTooltip("Debug: 3.3.5 writes fog-coloured screen areas with depth after the terrain and WMOs (where the "
            "outside is hidden behind portals); the sky, units, M2s and water drawn later can't show there. Skipping them shows "
            "whether they hide something they shouldn't.");

        ImGui::SeparatorText("Pinned");

        if (g_pins.empty()) {
            ImGui::TextDisabled("none");
        } else if (ImGui::SmallButton("Clear")) {
            g_pins.clear();
        }

        int remove = -1;

        for (size_t i = 0; i < g_pins.size(); i++) {
            const Pin& pin = g_pins[i];
            ImGui::PushID(pin.number);
            const float dx = pin.pick.pos[0] - player[0], dy = pin.pick.pos[1] - player[1], dz = pin.pick.pos[2] - player[2];
            const bool open = ImGui::TreeNode("pin", "#%d  %.1f yd from you (%.1f flat)", pin.number, Length(dx, dy, dz), std::sqrt(dx * dx + dy * dy));
            ImGui::SameLine();

            if (ImGui::SmallButton("x")) {
                remove = static_cast<int>(i);
            }

            if (open) {
                Readout(pin.pick, player, hasPlayer);
                ImGui::TreePop();
            }

            ImGui::PopID();
        }

        if (remove >= 0) {
            g_pins.erase(g_pins.begin() + remove);
        }

        // Over the world.
        ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());

        if (hasPlayer && g_ring > 0.0f) {
            Ring(draw, player, g_ring);
        }

        for (const Pin& pin : g_pins) {
            char label[64];
            const float dx = pin.pick.pos[0] - player[0], dy = pin.pick.pos[1] - player[1], dz = pin.pick.pos[2] - player[2];
            std::snprintf(label, sizeof(label), "#%d %.0f yd", pin.number, hasPlayer ? Length(dx, dy, dz) : pin.pick.fromCamera);
            Mark(draw, pin.pick.pos, IM_COL32(120, 220, 255, 255), label);
        }

        if (g_hover.valid) {
            char label[64];
            std::snprintf(label, sizeof(label), "%.1f yd", g_hover.fromCamera);
            Mark(draw, g_hover.pos, g_armed ? IM_COL32(255, 120, 120, 255) : IM_COL32(255, 255, 255, 230), label);
        }
    }
}
