#include "SXC/Conditions/Place.h"

#include <chrono>
#include <cmath>
#include <unordered_map>
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "SXC/Water/Liquid.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/LiquidTypeRec.h"
#include "WoW/Source/DB/Rec/MapRec.h"
#include "WoW/Source/WorldClient/CMapBaseObjLink.h"
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/WorldClient/MapLoad.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"
#include "WoW/Source/WorldClient/Types.h"

namespace {
    using SXC::Conditions::Place;

    constexpr int64_t kRefreshMs = 250;     // a place is looked up again after this
    constexpr int64_t kForgetMs = 5000;     // entries unused this long are dropped
    constexpr float kMovedFar = 1.0f;       // yd: a model that moved this far is looked up again at once

    struct Entry {
        Place place;
        int64_t at = 0, used = 0;
        float x = 0.0f, y = 0.0f, z = 0.0f;
    };

    std::unordered_map<const CM2Model*, Entry> s_cache;
    int64_t s_lastSweep = 0;

    int64_t NowMs() {
        return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    int32_t CategoryOf(uint32_t liquidType) {
        const LiquidTypeRec* rec = g_liquidTypeDB.GetRecord(static_cast<int32_t>(liquidType));
        return rec ? rec->m_soundBank : -1;   // the Type column (named SoundBank in the decomp)
    }

    bool UnderwaterMap() {
        const MapRec* map = g_mapDB.GetRecord(s_mapId);
        return map && (map->m_flags & 0x4000);
    }

    // The world object behind a model: the root of its attach chain, if the world placed it (doodads, game objects
    // and units get CMapStaticEntity::ModelLightingCallback with themselves as the argument).
    CMapStaticEntity* ObjectOf(const CM2Model* model) {
        const CM2Model* root = model;

        for (int guard = 0; root->m_attachParent && guard < 16; guard++) {
            root = root->m_attachParent;
        }

        return root->m_lightingCallback == &CMapStaticEntity::ModelLightingCallback ? static_cast<CMapStaticEntity*>(root->m_lightingArg) : nullptr;
    }

    // An interior group's own liquid at a world point, from the groups the object is linked to.
    bool InteriorLiquid(CMapStaticEntity* object, const C3Vector& at, float& surface, uint32_t& liquidType) {
        for (CMapBaseObjLink* link = object->m_parentLinkList.Head(); link; link = object->m_parentLinkList.Next(link)) {
            CMapBaseObj* parent = link->m_ref;

            if (!(parent->m_type & CMapBaseObj::Type_MapObjDefGroup)) {
                continue;
            }

            CMapObjDefGroup* defGroup = static_cast<CMapObjDefGroup*>(parent);
            CMapBaseObjLink* defLink = defGroup->m_parentLinkList.Head();
            CMapObjDef* def = defLink ? static_cast<CMapObjDef*>(defLink->m_ref) : nullptr;
            CMapObjGroup* group = def && def->m_owner ? def->m_owner->GetGroup(static_cast<int32_t>(defGroup->m_groupNum), 0) : nullptr;

            // Interior as CMap::ClassifyStaticEntityLink has it: neither exterior (0x8) nor exterior-lit (0x40).
            if (!group || (group->m_flags & 0x48)) {
                continue;
            }

            const C3Vector local = at * def->m_invMat;
            int32_t type = 0;
            float level = 0.0f;

            if (!group->QueryLiquid(local, &type, &level)) {
                continue;
            }

            // A liquid without a surface fills the group to its top.
            const float top = level > 1.0e30f ? group->m_bbox.t.z : level;
            surface = (C3Vector(local.x, local.y, top) * def->m_mat).z;
            liquidType = static_cast<uint32_t>(type);
            return true;
        }

        return false;
    }

    Place Look(const CM2Model* model, const C3Vector& at) {
        Place p;
        CMapStaticEntity* object = model ? ObjectOf(model) : nullptr;
        C3Vector where = at;

        if (object) {
            p.object = true;
            p.interior = (object->m_flags & MAPOBJ_FLAG_INTERIOR) != 0;
            where = object->m_position;
        }

        float surface = 0.0f;
        uint32_t type = 0;

        if (p.interior) {
            p.liquid = InteriorLiquid(object, where, surface, type);
        } else if (UnderwaterMap()) {
            p.underwaterMap = true;
            p.liquid = true;
            p.category = 1;
            return p;
        } else {
            // Exterior groups' own liquid where the point is below it, else the terrain's (SXC::Water::LiquidAt is
            // CMap::QueryLiquidStatus with the terrain probed from below, so the surface is found from above it too).
            p.liquid = SXC::Water::LiquidAt(where, surface, type);
        }

        if (p.liquid) {
            p.surface = surface;
            p.liquidType = type;
            p.category = CategoryOf(type);
        }

        return p;
    }
}

namespace SXC::Conditions {
    const Place& PlaceOf(const CM2Model* model, const C3Vector& at) {
        static Place s_none;

        if (!model) {
            s_none = Look(nullptr, at);
            return s_none;
        }

        const int64_t now = NowMs();

        if (now - s_lastSweep > kForgetMs) {
            s_lastSweep = now;

            for (auto it = s_cache.begin(); it != s_cache.end();) {
                it = now - it->second.used > kForgetMs ? s_cache.erase(it) : std::next(it);
            }
        }

        Entry& e = s_cache[model];
        e.used = now;
        const float dx = at.x - e.x, dy = at.y - e.y, dz = at.z - e.z;

        if (!e.at || now - e.at > kRefreshMs || dx * dx + dy * dy + dz * dz > kMovedFar * kMovedFar) {
            e.place = Look(model, at);
            e.at = now;
            e.x = at.x;
            e.y = at.y;
            e.z = at.z;
        }

        return e.place;
    }

    float DepthOf(const Place& place, float z) {
        if (place.underwaterMap) {
            return kUnderwaterMapDepth;
        }

        return place.liquid && place.surface > z ? place.surface - z : 0.0f;
    }
}
