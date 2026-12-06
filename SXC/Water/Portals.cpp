// The water and the liquid windows (SXC/Water/Portals.h).
#include "SXC/Water/Portals.h"
#include "SXC/Water/Water.h"

#include <cstring>
#include "Engine/Source/Tempest/C3Vector.h"
#include "SXC/Api/sxc_world.h"
#include "SXC/Log.h"
#include "SXC/Settings/Settings.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"
#include "WoW/Source/WorldClient/MapObjGroup.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    uint64_t s_frame = 0;          // Begin's count
    uint64_t s_filled = ~0ull;     // the frame Fill last worked out
    SXC::Water::Portals::State s_state;
    float s_info[4] = {};
    float s_box[3][4] = {};        // the camera's hull: world to its WMO's box as a unit cube (rows)
    const CMapObj* s_checked = nullptr;   // the WMO last asked whether it has liquid windows
    bool s_checkedHas = false;

    constexpr const char* kDryLabel = "No world water inside hulls with liquid windows";
    constexpr const char* kDryTip = "WMOs with liquid windows (shaders 10 and 14: submarines, sunken domes) keep the water out: the "
                                    "world's water is drawn only beyond their glass (or, where no glass is in view, outside their "
                                    "box), never in their rooms, seen from inside or through a window from outside. Their own WMO "
                                    "water (a moonpool) stays.";

    SXC::Settings::Bool& DryHulls() {
        static SXC::Settings::Bool s_setting("Liquid", "DryHulls", true, kDryLabel, kDryTip);
        return s_setting;
    }

    // Whether the camera is in one of the viewer's groups' own water.
    bool InOwnWater(const CMapObjDef* def, const TSGrowableArray<uint32_t>& groups) {
        const C3Vector local = CWorldScene::s_activeWorldView * def->m_invMat;

        for (uint32_t i = 0; i < groups.m_count; i++) {
            CMapObjGroup* group = def->m_owner->GetGroup(groups.m_data[i], 0);
            int32_t type = 0;
            float level = 0.0f;

            if (group && group->QueryLiquid(local, &type, &level) && type > 0) {
                return true;
            }
        }

        return false;
    }

    // World to the placement's WMO box as a unit cube (as SXC::Wmo::SetWindowHull).
    void BoxRows(const CMapObjDef* def, float rows[3][4]) {
        const float* m = &def->m_invMat.a0;
        const CAaBox& box = def->m_owner->m_bbox;
        const float lo[3] = { box.b.x, box.b.y, box.b.z };
        const float hi[3] = { box.t.x, box.t.y, box.t.z };

        for (int k = 0; k < 3; k++) {
            const float extent = hi[k] - lo[k];
            const float inv = extent > 1e-3f ? 1.0f / extent : 0.0f;
            rows[k][0] = m[k] * inv;
            rows[k][1] = m[4 + k] * inv;
            rows[k][2] = m[8 + k] * inv;
            rows[k][3] = (m[12 + k] - lo[k]) * inv;
        }
    }

    void Work() {
        using SXC::Water::Portals::State;
        State st;

        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot snap{};
        snap.struct_size = sizeof(snap);
        api->snapshot(&snap);
        const MapRec* map = snap.in_world ? g_mapDB.GetRecord(snap.map_id) : nullptr;
        st.underwaterMap = map && (map->m_flags & 0x4000);

        // The camera's WMO (a transport's first): does it have liquid windows, and is the camera in its own water
        // (every group the camera is in, not only the first as the client's view asks)?
        const bool moved = CWorldScene::s_viewerMovedMapObjDef != nullptr;
        const CMapObjDef* viewer = moved ? CWorldScene::s_viewerMovedMapObjDef : CWorldScene::s_viewerMapObjDef;

        if (viewer && viewer->m_owner) {
            if (viewer->m_owner != s_checked) {
                s_checked = viewer->m_owner;
                s_checkedHas = MapObjCata::HasLiquidWindows(viewer->m_owner);
            }

            st.hull = s_checkedHas;
            st.inOwnWater = st.hull && InOwnWater(viewer, moved ? CWorldScene::s_viewerMovedMapObjGroups : CWorldScene::s_viewerMapObjGroups);
        }

        st.dry = st.hull && !st.inOwnWater;

        if (st.dry != s_state.dry) {
            SXC::Log(st.dry ? "Water: inside a hull with liquid windows (%s): no world water in its rooms" : "Water: out of the hull with liquid windows%s",
                     st.dry ? viewer->m_owner->m_wmoName : "");
        }

        std::memset(s_box, 0, sizeof s_box);

        if (st.dry) {
            BoxRows(viewer, s_box);
        }

        const bool on = DryHulls().Get();
        s_info[0] = st.dry && on ? 1.0f : 0.0f;
        s_info[1] = 0.0f;
        s_info[2] = (st.underwaterMap ? 1.0f : 0.0f) + (on ? 2.0f : 0.0f);
        s_info[3] = 0.0f;   // the device sets w: the glass drawn this frame
        s_state = st;
    }
}

namespace SXC::Water::Portals {
    void Begin() {
        s_frame++;
    }

    const State& Last() {
        return s_state;
    }

    bool CameraInDryHull() {
        return s_state.dry && DryHulls().Get();
    }

    void Fill(Waves& waves) {
        if (s_filled != s_frame) {
            s_filled = s_frame;
            Work();
        }

        std::memcpy(waves.portalInfo, s_info, sizeof waves.portalInfo);
        std::memcpy(waves.hullBox, s_box, sizeof waves.hullBox);
    }

    void DrawPanel() {
        bool on = DryHulls().Get();

        if (ImGui::Checkbox(kDryLabel, &on)) {
            DryHulls().Set(on);
        }

        ImGui::SetItemTooltip("%s", kDryTip);
        const State& st = s_state;

        if (!st.hull) {
            ImGui::Text("The camera isn't inside a WMO with liquid windows");
        } else {
            ImGui::Text("Inside a WMO with liquid windows, %s", st.inOwnWater ? "in its own water" : "dry: no world water in its rooms");
        }

        if (st.underwaterMap) {
            ImGui::TextDisabled("Map.dbc Underwater Map (Flags 0x4000): every exterior counts as under water");
        }
    }
}
