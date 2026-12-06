#include "SXC/Physics/PhysicsWorld.h"

#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2PhysicsSim.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CAaBox.h"
#include "Engine/Source/Tempest/CFacet.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/WorldClient/World.h"

#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/CreatureDisplayInfoRec.h"
#include "WoW/Source/DB/Rec/CreatureModelDataRec.h"

#include <algorithm>
#include <unordered_map>

namespace {
    constexpr uint32_t kSolid = 0x100111;   // the player's collision query (CMovement_C::GetFacetQueryFlags)
    constexpr float kUnitRange = 140.0f;    // yd from the player: past retail's 133 yd physics range from the camera
    const CM2Model* s_ignored = nullptr;    // main thread only

    // Where each unit was last frame, for its velocity.
    struct Seen {
        C3Vector at;
        uint32_t time;
        uint32_t frame;
    };
    std::unordered_map<uint64_t, Seen> s_seen;
    uint32_t s_frame = 0;

    struct Gathering {
        C3Vector player;
        uint32_t time;
    };

    int32_t CollectUnit(WOWGUID guid, void* param) {
        const Gathering& g = *static_cast<const Gathering*>(param);
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));

        if (!unit) {
            return 1;
        }

        const C3Vector at = unit->GetPosition();
        const float dx = at.x - g.player.x, dy = at.y - g.player.y;

        if (dx * dx + dy * dy > kUnitRange * kUnitRange) {
            return 1;
        }

        // Its size as it is now: the current display's collision box (CreatureModelData) x its scale now (the object's x the
        // display's). The movement's box won't do: the client sets it from the native display when it recomputes it (not
        // on a scale change or a morph), and gives most creatures the default player box whatever their size. Mounted, the
        // movement's height (with the mount) when it's taller. The movement's box where the model data has none.
        const CMovement_C& move = unit->m_movementData;
        M2Physics::UnitCapsule u{};
        u.at[0] = at.x; u.at[1] = at.y; u.at[2] = at.z;
        u.radius = move.m_collisionRadius;
        u.height = move.m_collisionHeight;
        const CreatureDisplayInfoRec* display = g_creatureDisplayInfoDB.GetRecord(unit->m_unit->m_unitFieldDisplayid);
        const CreatureModelDataRec* modelData = display ? g_creatureModelDataDB.GetRecord(display->m_modelID) : nullptr;

        if (modelData && modelData->m_collisionWidth > 0.01f && modelData->m_collisionHeight > 0.01f) {
            const float scale = unit->GetScale() * unit->GetModelScale(display, modelData);
            u.radius = modelData->m_collisionWidth * scale * 0.5f;
            const float height = modelData->m_collisionHeight * scale;
            u.height = unit->IsMounted() ? std::max(height, move.m_collisionHeight) : height;
        }

        u.radius = u.radius > 0.05f ? u.radius : 0.3f;
        u.height = u.height > u.radius * 2.0f ? u.height : u.radius * 2.0f;
        u.model = unit->GetObjectModel();

        // Its velocity from its move since last frame (none after a gap or a jump of more than 10 yd: a teleport).
        Seen& seen = s_seen[guid.m_guid];
        const float dt = (g.time - seen.time) / 1000.0f;

        if (seen.frame + 1 == s_frame && dt > 0.0f && dt < 0.5f) {
            const float vx = (at.x - seen.at.x) / dt, vy = (at.y - seen.at.y) / dt, vz = (at.z - seen.at.z) / dt;

            if (vx * vx + vy * vy + vz * vz < (10.0f / dt) * (10.0f / dt)) {
                u.velocity[0] = vx; u.velocity[1] = vy; u.velocity[2] = vz;
            }
        }

        seen = Seen{ at, g.time, s_frame };
        M2Physics::Units().push_back(u);
        return 1;
    }

    // The units around the player as capsules for the simulations (M2Physics::Units), each frame.
    void GatherUnits(const CM2Scene* scene) {
        M2Physics::Units().clear();
        ++s_frame;
        CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();

        if (!player || !M2Physics::Control().unitsPush) {
            return;
        }

        Gathering g{ player->GetPosition(), scene->m_time };
        ClntObjMgrEnumVisibleObjects(&CollectUnit, &g);

        // Units gone for a while forgotten.
        if (s_seen.size() > 512) {
            for (auto it = s_seen.begin(); it != s_seen.end();) {
                it = s_frame - it->second.frame > 60 ? s_seen.erase(it) : std::next(it);
            }
        }
    }
}

namespace SXC::PhysicsWorld {
    const CM2Model* IgnoredModel() {
        return s_ignored;
    }

    void GatherWorld(CM2Scene* scene) {
        // The world's scene only: a character preview's models stand in a scene of their own, not over the map.
        if (!scene || scene != World::s_m2Scene || !M2Physics::Control().enabled) {
            return;
        }

        GatherUnits(scene);

        if (!M2Physics::Control().floors) {
            return;
        }

        static World::FacetData facets;

        for (CM2Model* model = scene->m_animateList; model; model = model->m_animateNext) {
            M2Physics::WorldQuery* query = M2Physics::WorldQueryOf(model);

            if (!query || !query->wanted) {
                continue;
            }

            CAaBox box;
            box.b = C3Vector(query->lo[0], query->lo[1], query->lo[2]);
            box.t = C3Vector(query->hi[0], query->hi[1], query->hi[2]);
            s_ignored = model;
            query->triangles.clear();

            if (World::GetFacets(&box, &facets, kSolid, nullptr)) {
                query->triangles.reserve(facets.facets.Count());

                for (uint32_t i = 0; i < static_cast<uint32_t>(facets.facets.Count()); ++i) {
                    const CFacet& f = facets.facets[i];
                    M2Physics::WorldTriangle t;

                    for (int k = 0; k < 3; ++k) {
                        t.v[k * 3 + 0] = f.v[k].x;
                        t.v[k * 3 + 1] = f.v[k].y;
                        t.v[k * 3 + 2] = f.v[k].z;
                    }

                    t.n[0] = f.plane.n.x;
                    t.n[1] = f.plane.n.y;
                    t.n[2] = f.plane.n.z;
                    query->triangles.push_back(t);
                }
            }

            s_ignored = nullptr;
            query->wanted = false;
            query->ready = true;
        }
    }
}
