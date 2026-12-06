#include "MapObjRead.h"
#include "Engine/Source/Tempest/NTempest.h"
#include "Engine/Source/Tempest/C3Ray.h"
#include "WoW/Common/AaBsp.h"
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/ShaderEffect/ShaderEffect.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include "WoW/Source/WorldClient/Types.h"
#include "WoW/Source/WorldClient/DayNight.h"
#include "Engine/Source/Services/AsyncFile.h"
#include "SXC/Log.h"  // SXC: retail shaders mapped to ours
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"
#include "WoW/Source/DB/DBClient/DBClient.h"  // SXC: retail liquid types checked against LiquidType.dbc
#include "SXC/Wmo/Wmo.h"                       // SXC: our WMO shader's extra vertex data
#include "Engine/Source/Services/Texture.h"   // SXC: 21's black stand-in (TextureCreateSolid)
#include "WarcraftXL/Seams.h"
#include "SXC/Profiler/Profiler.h"  // SXC: the frame profiler's loading rows

// STATIC: 0x00ADFC4C
TSList<CMapObj, TSGetExplicitLink<CMapObj> > CMapObj::s_asyncLoadQueue = TSExplicitList<CMapObj, offsetof(CMapObj, m_asyncLoadLink)>();

// STATIC: 0x00ADFC58
TSList<CMapObjGroup, TSGetExplicitLink<CMapObjGroup> > CMapObj::s_loadedGroups = TSExplicitList<CMapObjGroup, offsetof(CMapObjGroup, m_asyncLoadLink)>();

// VERIFY: 477d94a9 manual
// OFFSET: 0x007D72D0
void CMapObj::CreateMaterials() {
    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_materialsCount); i++) {
        this->m_materialList[i].Textures()[0] = nullptr;
        this->m_materialList[i].Textures()[1] = nullptr;
    }
}

// VERIFY: 12bdf795 manual
// OFFSET: 0x007D7380
void CMapObjGroup::FixColorVertexAlpha() {
    uint32_t firstExterior = this->m_transparencyBatchesCount ? this->m_batchList[this->m_transparencyBatchesCount - 1].m_vertexEnd + 1 : 0;

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_colorVertexListSize); i++) {
        CImVector& color = this->m_colorVertexList[i];

        if (i >= firstExterior) {
            uint32_t alpha = color.a;
            uint32_t r = (color.r + ((alpha * color.r) >> 6)) >> 1;
            uint32_t g = (color.g + ((alpha * color.g) >> 6)) >> 1;
            uint32_t b = (color.b + ((alpha * color.b) >> 6)) >> 1;
            color.r = r > 0xFF ? 0xFF : r;
            color.g = g > 0xFF ? 0xFF : g;
            color.b = b > 0xFF ? 0xFF : b;
            color.a = 0xFF;
        } else {
            color.r >>= 1;
            color.g >>= 1;
            color.b >>= 1;
        }
    }
}

// VERIFY: cd3ffadf manual
// OFFSET: 0x007D7470
void CMapObj::Load() {
    if (wxl::seam::Listening(WXL_EV_MapObjectLoad)) {
        wxl::seam::MapObj::Load::Before(this);
    }

    SIffChunk* chunk = reinterpret_cast<SIffChunk*>(static_cast<uint8_t*>(this->m_pWmoData) + 12);
    this->m_header = reinterpret_cast<SMOHeader*>(&chunk->m_data);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_textureNameList = reinterpret_cast<char*>(&chunk->m_data);
    this->m_texturesSize = chunk->m_size;

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_materialList = reinterpret_cast<SMOMaterial*>(&chunk->m_data);
    this->m_materialsCount = chunk->m_size / sizeof(SMOMaterial);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_groupNameList = reinterpret_cast<char*>(&chunk->m_data);
    this->m_groupNameSize = chunk->m_size;

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_groupInfo = reinterpret_cast<SMOGroupInfo*>(&chunk->m_data);
    this->m_groupInfoCount = chunk->m_size / sizeof(SMOGroupInfo);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_skybox = reinterpret_cast<char*>(&chunk->m_data);

    if (!this->m_skybox[0]) {
        this->m_skybox = nullptr;
    }

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);

    if (!this->m_skybox) {
        for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_groupInfoCount); i++) {
            this->m_groupInfo[i].m_flags &= ~0x40000;
        }
    }

    this->m_portalVertexList = reinterpret_cast<C3Vector*>(&chunk->m_data);
    this->m_planeVertCount = chunk->m_size / sizeof(C3Vector);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_portalList = reinterpret_cast<SMOPortal*>(&chunk->m_data);
    this->m_portalsCount = chunk->m_size / sizeof(SMOPortal);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);

    for (int32_t i = 0; i < this->m_portalsCount; i++) {
        if (std::isnan(static_cast<double>(this->m_portalList[i].m_plane.d))) {
            this->m_portalList[i].m_plane.n.x = 0.0f;
            this->m_portalList[i].m_plane.n.y = 0.0f;
            this->m_portalList[i].m_plane.n.z = 1.0f;
            this->m_portalList[i].m_plane.d = 800000.0f;
        }
    }

    this->m_portalRefList = reinterpret_cast<SMOPortalRef*>(&chunk->m_data);
    this->m_portalRefCount = chunk->m_size / sizeof(SMOPortalRef);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_visBlockVertList = reinterpret_cast<C3Vector*>(&chunk->m_data);
    this->m_visBlockVertCount = chunk->m_size / sizeof(C3Vector);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_visBlockList = reinterpret_cast<SMOVisibleBlock*>(&chunk->m_data);
    this->m_visBlockCount = chunk->m_size / sizeof(SMOVisibleBlock);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_lightList = reinterpret_cast<SMOLight*>(&chunk->m_data);
    this->m_ligtsCount = chunk->m_size / sizeof(SMOLight);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_doodadSetList = reinterpret_cast<SMODoodadSet*>(&chunk->m_data);
    this->m_doodadSetCount = chunk->m_size / sizeof(SMODoodadSet);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_doodadNameList = reinterpret_cast<char*>(&chunk->m_data);
    this->m_doodadNameSize = chunk->m_size;

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_doodadDefList = reinterpret_cast<SMODoodadDef*>(&chunk->m_data);
    this->m_doodadDefCount = chunk->m_size / sizeof(SMODoodadDef);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_fogList = reinterpret_cast<SMOFog*>(&chunk->m_data);
    this->m_fogsCount = chunk->m_size / sizeof(SMOFog);

    uint8_t* end = static_cast<uint8_t*>(this->m_pWmoData) + this->m_wmoFileSize;
    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);

    if (reinterpret_cast<uint8_t*>(chunk) < end && chunk->m_token == 0x4D435650) {
        this->m_convexVolumePlanes = reinterpret_cast<C4Plane*>(&chunk->m_data);
        this->m_convexVolumePlaneCount = chunk->m_size / sizeof(C4Plane);
    }
}

// SXC: the further texture names of retail's shaders 22 and 23 (Retail::PrepareWmoRoot's SXMT, after everything
// 3.3.5 reads): six offsets into MOTX per material, color_3, flags_3 and runTimeData[0..3], 0 for none.
static const uint32_t* ExtraTextureNames(const CMapObj* mapObj, uint32_t material) {
    const uint8_t* at = static_cast<const uint8_t*>(mapObj->m_pWmoData);
    const uint8_t* end = at + mapObj->m_wmoFileSize;

    while (at + 8 <= end) {
        const SIffChunk* chunk = reinterpret_cast<const SIffChunk*>(at);

        if (chunk->m_token == 0x53584D54) {   // 'SXMT'
            return (material + 1) * 24 <= chunk->m_size ? reinterpret_cast<const uint32_t*>(&chunk->m_data) + material * 6 : nullptr;
        }

        at += 8 + chunk->m_size;
    }

    return nullptr;
}

// VERIFY: 4e3ee2fd auto
// OFFSET: 0x007D7710
void CMapObj::CreateMaterial(uint16_t texture) {
    SMOMaterial& material = this->m_materialList[texture];

    if (material.Textures()[0]) {
        return;
    }

    const char* texture1 = &this->m_textureNameList[material.m_texture1];
    const char* texture2 = &this->m_textureNameList[material.m_texture2];
    const uint32_t fileShader = material.m_shader;   // SXC: for the Ray panel (MapObjCata::Note)
    const char* fallback = nullptr;

    // SXC: Dragonflight's 23 leaves texture_1 empty or a stand-in; drawn by a fallback, its first layer
    // (texture_2) shows instead of the missing-texture green.
    if (fileShader == 23 && !*texture1) {
        texture1 = texture2;
    }

    if (!*texture1) {
        texture1 = "createcrappygreentexture.blp";
    }

    if (!CShaderEffect::s_enableShaders) {
        texture2 = "";
    }

    // SXC: Cataclysm's unified shaders 7-13 draw with its own effects (MapObjCata) in a unified WMO when they
    // are deployed; as Cataclysm does, a material missing a texture its shader samples becomes opaque (4).
    const char* texture3 = &this->m_textureNameList[material.m_texture3];

    // SXC: retail's 22 and 23 take further textures (color_3, flags_3, runTimeData[0..3]; Retail's SXMT), kept
    // beside the material for our WMO shader's stages 8-13 (MapObjCata::SetExtraTextures).
    if (fileShader == 22 || fileShader == 23) {
        if (const uint32_t* extra = ExtraTextureNames(this, texture)) {
            CTexture* extras[6] = {};
            bool any = false;
            for (int k = 0; k < 6; k++) {
                const char* name = &this->m_textureNameList[extra[k]];
                extras[k] = extra[k] && *name ? CMap::LoadTexture(name) : nullptr;
                any = any || extras[k];
            }
            if (any) MapObjCata::SetExtraTextures(material, extras);
        }
    }

    bool cata = (this->m_header->m_flags & 0x2) && MapObjCata::Drawn(material.m_shader);

    if (cata) {
        const char* names[3] = { texture1, texture2, texture3 };

        for (uint32_t i = 0; i < MapObjCata::TextureCount(material.m_shader); i++) {
            if (!*names[i]) {
                material.m_shader = 4;
                cata = false;
                fallback = "a texture its shader samples is missing: opaque (4), as Cataclysm does";
                break;
            }
        }
    }

    // SXC: retail WMOs (Cataclysm on) use shaders past 3.3.5's seven (CMapObj::s_unifiedShaders), which the draw
    // indexed unchecked: a garbage effect and a crash (Seyri, 2026-10-31, the Abyssal Breach). Where Cataclysm's
    // effect can't draw one, it takes the nearest of ours: two-layer ones the composite (6), env-metal ones
    // env-metal (5), the rest diffuse.
    if (material.m_shader >= 7 && !cata) {
        static const uint8_t kRetail[] = {
            5,  // 7 TwoLayerEnvMetal
            6,  // 8 TwoLayerTerrain
            0,  // 9 DiffuseEmissive
            0,  // 10 waterWindow
            5,  // 11 MaskedEnvMetal
            5,  // 12 EnvMetalEmissive
            6,  // 13 TwoLayerDiffuseOpaque
            0,  // 14 submarineWindow
            6,  // 15 TwoLayerDiffuseEmissive
            0,  // 16 DiffuseTerrain
            5,  // 17 AdditiveMaskedEnvMetal
            6,  // 18 TwoLayerDiffuseMod2x
            6,  // 19 TwoLayerDiffuseMod2xNA
            6,  // 20 TwoLayerDiffuseAlpha
            0,  // 21 Lod
            0,  // 22 Parallax: the window alone
        };
        const uint32_t retail = material.m_shader - 7;
        const uint32_t ours = retail < sizeof kRetail ? kRetail[retail] : 0;
        char key[300];
        SStrPrintf(key, sizeof key, "wmo-shader %s %u", this->m_wmoName, material.m_shader);
        // Our WMO shader draws most of these from the file's id (MapObjCata's note); the stock records' stand-in is only
        // for Wmo/OurShader off (the log said "we don't have it yet" for those too, 2026-11-30).
        fallback = SXC::Wmo::Covers(material.m_shader) && (this->m_header->m_flags & 0x2) ?"our WMO shader draws it; this stand-in only with Wmo/OurShader off"
            : material.m_shader == 10 || material.m_shader >= 14 ? "we don't have it yet"
            : !(this->m_header->m_flags & 0x2) ? "Cataclysm's shaders draw in unified WMOs only"
            : "Cataclysm's WMO effects aren't deployed (Tools/VulkanShaders --cata)";
        SXC::LogOnce(key, "WMO %s: material shader %u (retail) drawn as %u: %s", this->m_wmoName, material.m_shader, ours, fallback);
        material.m_shader = ours;
    }

    switch (material.m_shader) {
        case 3:
        case 5:
        case 6:
            if (*texture2) {
                break;
            }

            material.m_shader = 4;
            texture2 = nullptr;
            fallback = fallback ? fallback : "no second texture: opaque (4), as 3.3.5 does";
            break;

        case 0:
        case 1:
        case 2:
        case 4:
            // SXC: retail's Parallax (22) and Dragonflight's 23, drawn as 0 on the translated path, keep their
            // second texture (the glass's shine; 23's first layer) for our WMO shader; 0 doesn't sample it. So does
            // 21 (Lod: the lower detail's baked light, <group>_lodN_l.blp).
            if (fileShader != 22 && fileShader != 23 && !(fileShader == 21 && *texture2)) {
                texture2 = nullptr;
            }
            break;

        default:
            break;
    }

    // SXC: TwoLayerTerrain's second texture is the named one's specular (<name>_s.blp), as Cataclysm loads it.
    char specular[260];

    if (cata && material.m_shader == 8) {
        SStrCopy(specular, texture2, sizeof specular);
        if (char* dot = strrchr(specular, '.')) {
            SStrCopy(dot, "_s.blp", sizeof specular - (dot - specular));
        }
        texture2 = specular;
    }

    material.Textures()[0] = CMap::LoadTexture(texture1);

    if (texture2) {
        material.Textures()[1] = CMap::LoadTexture(texture2);
    } else if (fileShader == 21) {
        // SXC: 21 without its baked light (an exterior's lower detail, lit by the sun alone): a black one, as our WMO
        // shader adds the second texture to the ambient and an empty slot is bound white.
        CImVector black;
        black.r = black.g = black.b = 0;
        black.a = 0xFF;
        material.Textures()[1] = TextureCreateSolid(black);
    } else {
        material.Textures()[1] = nullptr;
    }

    // SXC: the third texture of Cataclysm's three-texture shaders, kept beside the material (MapObjCata).
    if (cata && MapObjCata::TextureCount(material.m_shader) > 2) {
        MapObjCata::SetThirdTexture(material, CMap::LoadTexture(texture3));
    } else if ((fileShader == 18 || fileShader == 20 || fileShader == 23) && *texture3) {
        // SXC: retail's 18 and 20 read a third texture too (through the third UV set), 23 its second layer; our
        // WMO shader draws them.
        MapObjCata::SetThirdTexture(material, CMap::LoadTexture(texture3));
    }

    MapObjCata::SetNote(material, fileShader, fallback);
}

// VERIFY: 03cc8920 manual
// OFFSET: 0x007D78C0
CMapObjGroup* CMapObj::AttenTransVerts(CMapObjGroup* group) {
    group->m_unkLoadedFlag |= 0x2;

    if (!group->m_transparencyBatchesCount) {
        return group;
    }

    uint32_t vertexEnd = group->m_batchList[group->m_transparencyBatchesCount - 1].m_vertexEnd;

    for (uint32_t i = 0; i <= vertexEnd; i++) {
        C3Vector& vert = group->m_vertexList[i];
        CImVector& color = group->m_colorVertexList[i];
        float atten = 0.0f;

        if (group->m_portalCount) {
            uint32_t p;

            for (p = 0; p < static_cast<uint32_t>(group->m_portalCount); p++) {
                SMOPortalRef& ref = this->m_portalRefList[p + group->m_portalStart];
                SMOPortal& portal = this->m_portalList[ref.m_portalIndex];
                C3Vector onPlane = vert;
                float side = portal.m_plane.n.z * vert.z + portal.m_plane.n.y * vert.y + portal.m_plane.n.x * vert.x + portal.m_plane.d;

                if (side > 0.001f) {
                    C3Vector end(vert.x - portal.m_plane.n.x, vert.y - portal.m_plane.n.y, vert.z - portal.m_plane.n.z);
                    NTempest::Intersect(C3Ray::FromStartEnd(vert, end, false), portal.m_plane, nullptr, &onPlane, 0.01f);
                } else if (side < -0.001f) {
                    C3Vector end(portal.m_plane.n.x + vert.x, portal.m_plane.n.y + vert.y, portal.m_plane.n.z + vert.z);
                    NTempest::Intersect(C3Ray::FromStartEnd(vert, end, false), portal.m_plane, nullptr, &onPlane, 0.01f);
                }

                C3Vector* portalVerts = &this->m_portalVertexList[portal.m_startVertex];
                float dist;

                if (NTempest::Intersect(onPlane, portalVerts, portal.m_count, portal.m_plane.n.MajorAxis())) {
                    dist = portal.m_plane.n.z * vert.z + portal.m_plane.n.y * vert.y + portal.m_plane.n.x * vert.x + portal.m_plane.d;

                    if (ref.m_side != 1) {
                        dist = dist * -1.0f;
                    }
                } else {
                    dist = NTempest::DistanceFromPolygonEdge(vert, portalVerts, portal.m_count);
                }

                if (this->m_groupInfo[ref.m_groupIndex].m_flags & 0x48) {
                    if (dist < 0.0f) {
                        dist = 0.0f;
                    }

                    float weight = 1.0f - dist * 0.15f;

                    if (weight > 0.001f) {
                        atten = weight + atten;
                    }
                } else if (dist > -1.0f && dist < 1.0f) {
                    atten = 0.0f;
                    break;
                }
            }

            if (p == static_cast<uint32_t>(group->m_portalCount)) {
                if (atten <= 0.001f) {
                    atten = 0.0f;
                } else if (atten > 1.0f) {
                    atten = 1.0f;
                }
            }
        }

        color.r = static_cast<uint8_t>(atten * (127.0f - color.r) + color.r);
        color.g = static_cast<uint8_t>(color.g + (127.0f - color.g) * atten);
        color.b = static_cast<uint8_t>(color.b + (127.0f - color.b) * atten);
        color.a = static_cast<uint8_t>(atten * 255.0f);
    }

    return group;
}

// VERIFY: 5789fe57 manual
// OFFSET: 0x007D7C30
void CMapObjGroup::CreateOptionalDataPointers(SIffChunk* dataChunk) {
    SIffChunk* chunk = dataChunk;
    uint32_t flags = this->m_flags;

    if (flags & 0x200) {
        this->m_lightRefList = reinterpret_cast<uint16_t*>(&chunk->m_data);
        this->m_lightRefListCount = chunk->m_size >> 1;
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    }

    if (flags & 0x800) {
        this->m_doodadRefList = reinterpret_cast<uint16_t*>(&chunk->m_data);
        this->m_doodadRefListCount = chunk->m_size >> 1;
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    }

    if (flags & 0x1) {
        uint32_t nodeSize = chunk->m_size;
        CAaBspNode* nodes = reinterpret_cast<CAaBspNode*>(&chunk->m_data);
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + nodeSize);
        uint32_t faceSize = chunk->m_size;
        uint16_t* faces = reinterpret_cast<uint16_t*>(&chunk->m_data);
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + faceSize);
        this->m_cAaBspNodePtr1.Set(nodes, nodeSize >> 4, faces, faceSize >> 1, this->m_bbox);
    }

    if (this->m_flags & 0x400) {
        for (uint32_t i = 0; i < 4; i++) {
            chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
        }
    }

    if (this->m_flags & 0x4) {
        CMapObj* parent = this->m_parent;
        this->m_colorVertexList = reinterpret_cast<CImVector*>(&chunk->m_data);
        this->m_colorVertexListSize = chunk->m_size >> 2;
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);

        if (!(parent->m_header->m_flags & 0x8)) {
            this->FixColorVertexAlpha();
        }
    }

    if (this->m_flags & 0x1000) {
        uint32_t* header = reinterpret_cast<uint32_t*>(&chunk->m_data);
        this->m_liquidVerts.x = header[0];
        this->m_liquidVerts.y = header[1];
        this->m_liquidTiles.x = header[2];
        this->m_liquidTiles.y = header[3];
        this->m_liquidCorner = *reinterpret_cast<C3Vector*>(&header[4]);

        uint16_t materialId = *reinterpret_cast<uint16_t*>(&header[7]);
        uint8_t* data = reinterpret_cast<uint8_t*>(&header[7]) + 2;
        this->m_liquidVertexList = reinterpret_cast<SMOLiquidVert*>(data);
        data += 8 * this->m_liquidVerts.x * this->m_liquidVerts.y;
        this->m_liquidTileList = reinterpret_cast<SMOLTile*>(data);
        data += this->m_liquidTiles.x * this->m_liquidTiles.y;
        chunk = reinterpret_cast<SIffChunk*>(data);
        this->m_liquidMaterialId = materialId;

        if (!this->m_liquidType) {
            this->m_liquidType = this->GetLiquidType(this->FindLiquidType());
        }

        CMapObjGroup::AllocVertArray(&this->m_liquidVertArray, this->m_liquidVerts.x * this->m_liquidVerts.y);
        this->GenLiquidVerts();
    }

    if (this->m_flags & 0x20000) {
        this->m_stripIndices = reinterpret_cast<uint16_t*>(&chunk->m_data);
        this->m_stripIndexCount = chunk->m_size >> 1;
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size + 8);
        this->m_stripBatches = reinterpret_cast<uint8_t*>(chunk);

        if (CMap::s_enableTriangleStrips) {
            for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_batchListCount); i++) {
                this->m_batchList[i].m_indexStart = *reinterpret_cast<uint32_t*>(&this->m_stripBatches[8 * i]);
                this->m_batchList[i].m_indexCount = *reinterpret_cast<uint16_t*>(&this->m_stripBatches[8 * i + 4]);
            }
        }
    }

    flags = this->m_flags;

    if (flags & 0x2000000) {
        this->m_textureVertexList2 = reinterpret_cast<C2Vector*>(&chunk->m_data);
        this->m_textureVertexList2Count = chunk->m_size >> 3;
        chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    }

    if (flags & 0x1000000) {
        this->m_colorVertexListExtra = reinterpret_cast<CImVector*>(&chunk->m_data);
        this->m_colorVertexListExtraSize = chunk->m_size >> 2;
    }
}

// VERIFY: 182a9a50 manual
// OFFSET: 0x007D7F50
void CMapObjGroup::CreateDataPointers(SIffChunk* dataChunk) {
    SIffChunk* chunk = dataChunk;

    // SXC: faces as SMOPoly (16-bit flags and material id): retail's MPY2 (Retail::PrepareWmoGroup keeps it) is that
    // layout and used in place; a 3.3.5 MOPY is widened into an array we own, its 0xFF (no material) as 0xFFFF.
    delete[] this->m_sxcPolys;
    this->m_sxcPolys = nullptr;

    if (chunk->m_token == 0x4D505932) {   // 'MPY2'
        this->m_polyList = reinterpret_cast<SMOPoly*>(&chunk->m_data);
        this->m_polyListSize = chunk->m_size >> 2;
    } else {
        const uint8_t* mopy = reinterpret_cast<const uint8_t*>(&chunk->m_data);
        const uint32_t count = chunk->m_size >> 1;
        this->m_sxcPolys = new SMOPoly[count ? count : 1];

        for (uint32_t i = 0; i < count; i++) {
            this->m_sxcPolys[i].m_flags = mopy[2 * i];
            this->m_sxcPolys[i].m_flagsHigh = 0;
            this->m_sxcPolys[i].m_materialId = mopy[2 * i + 1] == 0xFF ? SMOPoly::kNoMaterial : mopy[2 * i + 1];
        }

        this->m_polyList = this->m_sxcPolys;
        this->m_polyListSize = count;
    }

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_indices = reinterpret_cast<uint16_t*>(&chunk->m_data);
    this->m_indicesCount = chunk->m_size >> 1;

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_vertexList = reinterpret_cast<C3Vector*>(&chunk->m_data);
    this->m_vertexListCount = chunk->m_size / sizeof(C3Vector);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_normalList = reinterpret_cast<C3Vector*>(&chunk->m_data);
    this->m_normalListCount = chunk->m_size / sizeof(C3Vector);

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);
    this->m_textureVertexList = reinterpret_cast<C2Vector*>(&chunk->m_data);
    this->m_textureVertexListCount = chunk->m_size >> 3;

    chunk = reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size);

    // SXC: batches copied into SMOBatch (a 16-bit material). A batch with flag 0x2 has its material at bytes 10-11,
    // where 3.3.5 keeps the box's top z: its box comes from its vertices, as Retail::PrepareWmoGroup computes the others.
    // Only for a material past 255 in the root's list (SMOBatchFile::LargeMaterial): a 3.3.5 file's stray flag keeps
    // its box and its own material byte.
    {
        const SMOBatchFile* file = reinterpret_cast<const SMOBatchFile*>(&chunk->m_data);
        const uint32_t count = chunk->m_size / sizeof(SMOBatchFile);
        const uint32_t materials = static_cast<uint32_t>(this->m_parent->m_materialsCount);
        delete[] this->m_sxcBatches;
        this->m_sxcBatches = new SMOBatch[count ? count : 1];

        for (uint32_t i = 0; i < count; i++) {
            const SMOBatchFile& in = file[i];
            SMOBatch& out = this->m_sxcBatches[i];
            int16_t box[6] = { in.m_box[0], in.m_box[1], in.m_box[2], in.m_box[3], in.m_box[4], in.m_box[5] };

            if (in.StrayLargeFlag(materials)) {
                char key[300];
                SStrPrintf(key, sizeof key, "wmo-stray-large %s", this->m_parent->m_wmoName);
                SXC::LogOnce(key, "WMO %s: a batch has flag 0x2 (retail's large material) without a material past 255 (bytes 10-11: %u, "
                             "%u materials); a 3.3.5 file: its own material %u is used", this->m_parent->m_wmoName,
                             static_cast<uint16_t>(in.m_box[5]), materials, in.m_material);
            }

            if (in.LargeMaterial(materials)) {
                float lo[3] = { INFINITY, INFINITY, INFINITY };
                float hi[3] = { -INFINITY, -INFINITY, -INFINITY };

                for (uint32_t v = in.m_vertexStart; v <= in.m_vertexEnd && v < static_cast<uint32_t>(this->m_vertexListCount); v++) {
                    const C3Vector& p = this->m_vertexList[v];
                    lo[0] = std::min(lo[0], p.x); lo[1] = std::min(lo[1], p.y); lo[2] = std::min(lo[2], p.z);
                    hi[0] = std::max(hi[0], p.x); hi[1] = std::max(hi[1], p.y); hi[2] = std::max(hi[2], p.z);
                }

                for (int k = 0; k < 3; k++) {
                    const bool any = lo[k] <= hi[k];
                    box[k] = static_cast<int16_t>(any ? std::max(-32768.0f, std::floor(lo[k])) : 0.0f);
                    box[k + 3] = static_cast<int16_t>(any ? std::min(32767.0f, std::ceil(hi[k])) : 0.0f);
                }
            }

            out.m_bx = box[0]; out.m_by = box[1]; out.m_bz = box[2];
            out.m_tx = box[3]; out.m_ty = box[4]; out.m_tz = box[5];
            out.m_indexStart = in.m_indexStart;
            out.m_indexCount = in.m_indexCount;
            out.m_vertexStart = in.m_vertexStart;
            out.m_vertexEnd = in.m_vertexEnd;
            out.m_flags = in.m_flags & ~SMOBatchFile::kLargeMaterial;
            out.m_material = in.Material(materials);
        }

        this->m_batchList = this->m_sxcBatches;
        this->m_batchListCount = count;
    }

    this->CreateOptionalDataPointers(reinterpret_cast<SIffChunk*>(reinterpret_cast<uint8_t*>(&chunk->m_data) + chunk->m_size));
}

// VERIFY: aea1ef5e manual
// OFFSET: 0x007D8050
void CMapObj::PostloadCallback(void* arg) {
    CMapObj* mapObj = static_cast<CMapObj*>(arg);

    AsyncFileReadDestroyObject(mapObj->m_asyncObject);
    mapObj->m_asyncObject = nullptr;
    mapObj->m_asyncLoadLink.Unlink();
    mapObj->Load();
    mapObj->CreateMaterials();
    mapObj->m_argbColor = *reinterpret_cast<CImVector*>(&mapObj->m_header->m_ambColor);
    mapObj->m_bbox = mapObj->m_header->m_boundingBox;
    mapObj->m_mapObjGroupCount = mapObj->m_groupInfoCount;

    for (uint32_t i = 0; i < static_cast<uint32_t>(mapObj->m_groupInfoCount); i++) {
        mapObj->m_mapObjGroupArray[i] = CMap::AllocMapObjGroup();
    }

    mapObj->m_isGroupLoaded = 1;
}

// VERIFY: 737e6a62 manual
// OFFSET: 0x007D80C0
bool CMapObj::Read(char* fileName) {
    SStrCopy(this->m_wmoName, fileName, STORM_MAX_STR);

    SFileImpl* file = nullptr;

    if (CMap::SafeOpen(fileName, &file)) {
        SStrCopy(this->m_wmoName, fileName, STORM_MAX_STR);
    } else {
        CMap::SafeOpen("world\\wmo\\Dungeon\\test\\missingwmo.wmo", &file);
        SStrCopy(this->m_wmoName, "world\\wmo\\Dungeon\\test\\missingwmo.wmo", STORM_MAX_STR);
    }

    this->m_wmoFileSize = SFileGetFileSize(file, nullptr);
    this->m_pWmoData = SMemAlloc(this->m_wmoFileSize, __FILE__, __LINE__, 0);

    this->m_asyncObject = AsyncFileReadAllocObject();
    this->m_asyncObject->m_file = file;
    this->m_asyncObject->m_userArg = this;
    this->m_asyncObject->m_buffer = this->m_pWmoData;
    this->m_asyncObject->m_size = this->m_wmoFileSize;
    this->m_asyncObject->m_userPostloadCallback = reinterpret_cast<void*>(CMapObj::PostloadCallback);
    this->m_asyncObject->m_priority = 124;
    AsyncFileReadObject(this->m_asyncObject, 0);

    CMapObj::s_asyncLoadQueue.LinkToTail(this);

    return true;
}

// VERIFY: a3a005c2 manual
// OFFSET: 0x007D81C0
void CMapObjGroup::HandleAntiportal() {
    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_polyListSize); i++) {
        C3Vector* verts[3];
        verts[0] = &this->m_vertexList[this->m_indices[3 * i]];
        verts[1] = &this->m_vertexList[this->m_indices[3 * i + 1]];
        verts[2] = &this->m_vertexList[this->m_indices[3 * i + 2]];

        float height = (verts[1]->z + verts[2]->z + verts[0]->z) * 0.33333334f;
        uint32_t above[3];
        uint32_t count = 0;

        if (height < verts[0]->z) {
            above[count++] = 0;
        }

        if (height < verts[1]->z) {
            above[count++] = 1;
        }

        if (height < verts[2]->z) {
            above[count++] = 2;
        }

        if (count >= 2) {
            CMapObjOccluder* occluder = CMapObj::AllocOccluder();
            occluder->m_start = *verts[above[0]];
            occluder->m_end = *verts[above[1]];
            this->m_occluderList.LinkToTail(occluder);
        }
    }

    this->m_extBatchCount = 0;
    this->m_intBatchCount = 0;
}

// VERIFY: 579978be manual
// OFFSET: 0x007D82E0
void CMapObjGroup::Create() {
    // SXC: a profiler row (main thread only; nothing while the profiler is off)
    static const int s_row = SXC::Profiler::Register("loading: WMO groups created", SXC::Profiler::kCpuOnly);
    SXC::Profiler::Scope sxcRow(s_row);
    if (wxl::seam::Listening(WXL_EV_MapObjectGroupLoad)) {
        wxl::seam::MapObj::CreateGroup::Before(this);
    }

    SMOGroupHeader* header = reinterpret_cast<SMOGroupHeader*>(static_cast<uint8_t*>(this->m_filePtr) + 20);
    this->m_parent->m_mapObjGroupList.LinkToTail(this);

    CMapObj* parent = this->m_parent;
    this->m_groupName = &parent->m_groupNameList[header->m_groupName];
    this->m_flags = header->m_flags;

    if (!parent->m_skybox) {
        this->m_flags &= ~0x40000;
    }

    this->m_bbox = header->m_boundingBox;
    this->m_portalStart = header->m_portalStart;
    this->m_portalCount = header->m_portalCount;
    this->m_transparencyBatchesCount = header->m_transBatchCount;
    this->m_intBatchCount = header->m_intBatchCount;
    this->m_extBatchCount = header->m_extBatchCount;
    memcpy(this->m_fogs, header->m_fogIds, sizeof(this->m_fogs));
    this->m_wmoGroupId = header->m_uniqueID;

    // SXC: retail's split groups (zero in 3.3.5's files)
    this->m_sxcFlags2 = header->m_flags2;
    this->m_sxcSplitIndex = (header->m_flags2 & (kSplitParent | kSplitChild)) ? header->m_splitGroupIndex : -1;
    this->m_sxcNextSplitChild = (header->m_flags2 & kSplitChild) && header->m_nextSplitChild != 0xFFFF ? header->m_nextSplitChild : -1;

    if (parent->m_header->m_flags & 0x4) {
        this->m_liquidType = this->GetLiquidType(header->m_groupLiquid);
    } else {
        this->m_liquidType = this->GetLiquidType(header->m_groupLiquid == 15 ? 0 : header->m_groupLiquid + 1);
    }

    // SXC: a retail WMO names liquid types past 3.3.5's LiquidType.dbc (with MOHD 0x4 the id as it is), and the
    // liquid code reads the record unchecked (CMapObjGroup::QueryLiquid crashed in Kul Tiras, 2026-11-19). An
    // id the table lacks is dropped: the liquid's tiles then give the basic kind (WMO water, ocean, magma,
    // slime: CreateOptionalDataPointers), as for a 3.3.5 WMO. TODO(modern-wmos): retail's liquid types.
    if (this->m_liquidType && !g_liquidTypeDB.GetRecord(this->m_liquidType)) {
        char key[300];
        SStrPrintf(key, sizeof key, "wmo-liquid %s %d", parent->m_wmoName, this->m_liquidType);
        SXC::LogOnce(key, "WMO %s: liquid type %d isn't in LiquidType.dbc; its tiles' basic kind stands in", parent->m_wmoName, this->m_liquidType);
        this->m_liquidType = 0;
    }

    this->CreateDataPointers(reinterpret_cast<SIffChunk*>(header + 1));

    // SXC: our WMO shader's extra vertex data, after everything 3.3.5 reads (Retail::PrepareWmoGroup: SXT3 and
    // SXT4 the third and fourth UV sets, SXC2 Dragonflight's MOC2), handed to SXC::Wmo (kb: our-shaders).
    {
        const uint8_t* file = static_cast<const uint8_t*>(this->m_filePtr);
        const uint8_t* end = file + 20 + *reinterpret_cast<const uint32_t*>(file + 16);
        end = end < file + this->m_fileSize ? end : file + this->m_fileSize;
        const uint8_t* at = reinterpret_cast<const uint8_t*>(header + 1);
        const float* uv3 = nullptr;
        const float* uv4 = nullptr;
        const uint32_t* weights = nullptr;
        uint32_t uv3Count = 0, uv4Count = 0, weightCount = 0;
        this->m_sxcQueryTypes = nullptr;
        this->m_sxcQueryCount = 0;
        this->m_sxcShadowBatches = nullptr;
        this->m_sxcShadowBatchCount = 0;
        this->m_sxcHasAmbient = false;
        this->m_sxcSphereRefs = nullptr;
        this->m_sxcSphereRefCount = 0;
        this->m_sxcBoxRefs = nullptr;
        this->m_sxcBoxRefCount = 0;

        while (at + 8 <= end) {
            const uint32_t token = *reinterpret_cast<const uint32_t*>(at);
            const uint32_t size = *reinterpret_cast<const uint32_t*>(at + 4);

            if (size > static_cast<size_t>(end - at - 8)) {
                break;
            }

            if (token == 0x53585433) {   // 'SXT3'
                uv3 = reinterpret_cast<const float*>(at + 8);
                uv3Count = size / 8;
            } else if (token == 0x53585434) {   // 'SXT4'
                uv4 = reinterpret_cast<const float*>(at + 8);
                uv4Count = size / 8;
            } else if (token == 0x53584332) {   // 'SXC2'
                weights = reinterpret_cast<const uint32_t*>(at + 8);
                weightCount = size / 4;
            } else if (token == 0x53585147 && size >= 8) {   // 'SXQG': query faces' start, their ground types
                this->m_sxcQueryStart = *reinterpret_cast<const uint32_t*>(at + 8);
                this->m_sxcQueryTypes = reinterpret_cast<const uint32_t*>(at + 12);
                this->m_sxcQueryCount = (size - 4) / 4;
            } else if (token == 0x53585342 && size >= 12) {   // 'SXSB': shadow batches (MOBS)
                this->m_sxcShadowBatches = reinterpret_cast<const SxcShadowBatch*>(at + 8);
                this->m_sxcShadowBatchCount = size / 12;
            } else if (token == 0x5358414C && size >= 4) {   // 'SXAL': the group's own ambient (MDAL)
                std::memcpy(&this->m_sxcAmbient, at + 8, 4);
                this->m_sxcHasAmbient = true;
            } else if (token == 0x53584152) {   // 'SXAR': the ambient spheres it lies in (MAVR)
                this->m_sxcSphereRefs = reinterpret_cast<const uint16_t*>(at + 8);
                this->m_sxcSphereRefCount = size / 2;
            } else if (token == 0x53584252) {   // 'SXBR': the ambient boxes it lies in (MBVR)
                this->m_sxcBoxRefs = reinterpret_cast<const uint16_t*>(at + 8);
                this->m_sxcBoxRefCount = size / 2;
            }

            at += 8 + size;
        }

        SXC::Wmo::SetGroupExtra(this, static_cast<uint32_t>(this->m_vertexListCount), uv3, uv3Count, uv4, uv4Count, weights, weightCount);
    }

    CMapObj* mapObj = this->m_parent;

    for (uint32_t i = 0; i < static_cast<uint32_t>(this->m_batchListCount); i++) {
        // SXC: a batch's material past the root's list (a broken file) drawn with the first, named once, not read past it.
        uint16_t& material = this->m_batchList[i].m_material;

        if (material >= static_cast<uint32_t>(mapObj->m_materialsCount)) {
            char key[300];
            SStrPrintf(key, sizeof key, "wmo-bad-material %s", mapObj->m_wmoName);
            SXC::LogOnce(key, "WMO %s: a batch's material %u is past the root's %d; drawn with material 0", mapObj->m_wmoName, material,
                         mapObj->m_materialsCount);
            material = 0;
        }

        mapObj->CreateMaterial(material);
    }

    this->m_unkLoadedFlag = (this->m_unkLoadedFlag & ~0x2) | 0x1;

    if (mapObj->m_header->m_flags & 0x1) {
        this->m_unkLoadedFlag |= 0x2;
    }

    // SXC: retail marks an antiportal with group flag 0x4000000 (3.3.5 knows it only by the group's name, and
    // the flag is unused there).
    if (!SStrCmp(this->m_groupName, "antiportal", STORM_MAX_STR) || (this->m_flags & 0x4000000)) {
        this->HandleAntiportal();
    }

    this->m_unkLoadedFlag |= 0x4;

    uint32_t batchCount = this->m_batchListCount;

    if (!batchCount) {
        return;
    }

    this->m_indexMin = 0xFFFFFFFF;
    this->m_indexMax = 0;
    this->m_vertexMin = 0xFFFF;
    this->m_vertexMax = 0;

    for (uint32_t i = 0; i < batchCount; i++) {
        SMOBatch& batch = this->m_batchList[i];

        if (mapObj->m_materialList[batch.m_material].m_blendMode) {
            this->m_unkLoadedFlag &= ~0x4;
            break;
        }

        uint32_t indexEnd = batch.m_indexCount + batch.m_indexStart - 1;

        if (this->m_vertexMax < batch.m_vertexEnd) {
            this->m_vertexMax = batch.m_vertexEnd;
        }

        if (this->m_vertexMin > batch.m_vertexStart) {
            this->m_vertexMin = batch.m_vertexStart;
        }

        if (this->m_indexMin > batch.m_indexStart) {
            this->m_indexMin = batch.m_indexStart;
        }

        if (this->m_indexMax < indexEnd) {
            this->m_indexMax = indexEnd;
        }
    }

    for (uint32_t i = 0; i < batchCount; i++) {
        // SXC: Cataclysm's two-layer shaders read the second colour and UV set too (6 alone in the original)
        if (MapObjCata::SecondVertexSet(mapObj->m_materialList[this->m_batchList[i].m_material].m_shader)) {
            this->m_unkLoadedFlag |= 0x8;
            return;
        }
    }
}

// VERIFY: 2026a068 auto
// OFFSET: 0x007D8570
void CMapObjGroup::AsyncPostloadCallback(void* arg) {
    CMapObjGroup* group = static_cast<CMapObjGroup*>(arg);
    AsyncFileReadDestroyObject(group->m_asyncObjPtr);
    group->m_asyncObjPtr = nullptr;
    group->m_asyncLoadLink.Unlink();
    group->Create();
}

// VERIFY: 1fdd96d9 manual
// OFFSET: 0x007D85E0
void CMapObj::ReadGroup(uint32_t index, bool preLoad) {
    CMapObjGroup* group = this->m_mapObjGroupArray[index];

    char fileName[256];
    strcpy(fileName, this->m_wmoName);
    SStrPrintf(strrchr(fileName, '.'), sizeof(fileName), "_%03d", index);
    strcat(fileName, ".wmo");

    SFileImpl* file = nullptr;
    CMap::SafeOpen(fileName, &file);

    group->m_fileSize = SFileGetFileSize(file, nullptr);
    group->m_filePtr = SMemAlloc(group->m_fileSize, __FILE__, __LINE__, 0);
    group->m_parent = this;

    if (preLoad) {
        CMap::SafeRead(fileName, file, group->m_filePtr, group->m_fileSize);
        group->Create();
        SFileCloseFile(file);
        return;
    }

    CAsyncObject* object = AsyncFileReadAllocObject();
    object->m_file = file;
    object->m_buffer = group->m_filePtr;
    object->m_size = group->m_fileSize;
    object->m_userArg = group;
    object->m_userPostloadCallback = reinterpret_cast<void*>(CMapObjGroup::AsyncPostloadCallback);
    group->m_asyncObjPtr = object;
    AsyncFileReadObject(object, 0);

    CMapObj::s_loadedGroups.LinkToTail(group);
}
