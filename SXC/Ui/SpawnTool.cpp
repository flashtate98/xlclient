#include "SXC/Ui/SpawnTool.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include "SXC/Api/sxc_world.h"
#include "SXC/Log.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"
#include "SXC/World/World.h"
#if defined(WOWDECOMP_RETAIL_MODELS)
#include "Engine/Source/Retail/LocalSource.h"
#endif
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/WorldClient/MapObj.h"
#include "WoW/Source/WorldClient/MapObjDef.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    struct Spawned {
        CMapBaseObj* object = nullptr;
        std::string path;
        C3Vector position;
        float facing = 0.0f;
        bool snap = true;
        int16_t doodadSet = 0;   // drawn beside set 0 (the WMO's global doodads, always drawn)
    };

    std::vector<Spawned> g_spawned;
    int32_t g_map = -1;              // the map they were spawned on
    char g_input[512] = "";
    float g_turn = 0.0f;             // degrees added to the character's facing
    float g_lift = 0.0f;             // yd above the character's feet
    bool g_snap = true;
    std::string g_status;

    // A path as typed, or a FileDataID's path (the listfile or the FilePath DB2s, as the retail models resolve them).
    bool Resolve(const char* input, std::string& path, std::string& error) {
        std::string text(input);

        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.pop_back();
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.erase(text.begin());

        if (text.empty()) {
            error = "type a path or a FileDataID";
            return false;
        }

        bool digits = true;

        for (char c : text) {
            digits = digits && std::isdigit(static_cast<unsigned char>(c));
        }

        if (!digits) {
            for (char& c : text) {
                if (c == '/') c = '\\';
            }

            path = text;
            return true;
        }

#if defined(WOWDECOMP_RETAIL_MODELS)
        if (!Retail::Source().PathOf(static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 10)), path)) {
            error = "FileDataID " + text + " isn't in the listfile or the FilePath tables";
            return false;
        }

        for (char& c : path) {
            if (c == '/') c = '\\';
        }

        return true;
#else
        error = "FileDataIDs need the retail model support (WOWDECOMP_RETAIL_MODELS)";
        return false;
#endif
    }

    bool IsWmo(const Spawned& sp) {
        return sp.object && (sp.object->m_type & CMapBaseObj::Type_MapObjDef);
    }

    // As a game object's model (CGGameObject_C's): a WMO waits for its root; snapped into the chunks it covers. A doodad
    // set past 0 goes in as the game objects' set override (CMapObj::CreateRefs draws set 0, the def's set and those).
    // An M2 becomes a doodad.
    CMapBaseObj* Create(const Spawned& sp) {
        const int16_t sets[1] = { sp.doodadSet };
        return CWorld::ObjectCreate(sp.path.c_str(), sp.position, sp.facing, 1, sp.snap ? 1 : 0, 0, sp.doodadSet > 0 ? 1 : 0,
                                    sets, nullptr, 0);
    }

    // The WMO's doodad sets by name, for the list's set choice; changing it creates the WMO again with that set (the
    // doodads are made as its groups are).
    void DoodadSetChoice(Spawned& sp) {
        if (!IsWmo(sp)) {
            return;
        }

        const CMapObjDef* def = static_cast<const CMapObjDef*>(sp.object);
        const CMapObj* obj = def ? def->m_owner : nullptr;

        if (!obj || !obj->m_isGroupLoaded || !obj->m_doodadSetList || obj->m_doodadSetCount < 2) {
            return;
        }

        const auto name = [&](uint32_t i) {
            char text[64];
            const SMODoodadSet& set = obj->m_doodadSetList[i];
            std::snprintf(text, sizeof(text), "%u %.20s (%u)", i, set.m_name, set.m_count);
            return std::string(text);
        };

        const uint32_t current = static_cast<uint32_t>(sp.doodadSet) < obj->m_doodadSetCount ? static_cast<uint32_t>(sp.doodadSet) : 0;
        ImGui::SameLine();
        ImGui::SetNextItemWidth(220.0f);

        if (ImGui::BeginCombo("doodads", name(current).c_str())) {
            for (uint32_t i = 0; i < obj->m_doodadSetCount; i++) {
                if (ImGui::Selectable(name(i).c_str(), i == current) && i != current) {
                    CWorld::ObjectDestroy(sp.object);
                    sp.doodadSet = static_cast<int16_t>(i);
                    sp.object = Create(sp);
                    g_status = sp.object ? sp.path + ": doodad set " + name(i) : sp.path + ": not created again";
                }
            }

            ImGui::EndCombo();
        }

        SXC::Ui::ItemTooltip("Set 0 (the WMO's global doodads) always draws; the chosen set draws beside it. Changing it "
            "places the WMO again.");
    }

    void Spawn() {
        CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);

        if (!player || !s.in_world) {
            g_status = "not in the world";
            return;
        }

        std::string path, error;

        if (!Resolve(g_input, path, error)) {
            g_status = error;
            return;
        }

        // A WMO's root, or a model (CWorld::ObjectCreate makes it a doodad, as a game object's M2).
        const char* dot = std::strrchr(path.c_str(), '.');

        if (!dot || (_stricmp(dot, ".wmo") != 0 && _stricmp(dot, ".m2") != 0 && _stricmp(dot, ".mdx") != 0)) {
            g_status = path + ": not a .wmo (the root, not a group) or an .m2";
            return;
        }

        if (g_map != s.map_id) {
            SXC::SpawnTool::ReleaseAll();   // (World::UnloadMap released them already)
            g_map = s.map_id;
        }

        C3Vector position = player->GetPosition();
        position.z += g_lift;
        const float facing = player->GetFacing() + g_turn * 3.14159265f / 180.0f;
        Spawned sp{ nullptr, path, position, facing, g_snap, 0 };
        sp.object = Create(sp);

        if (!sp.object) {
            g_status = path + ": not created";
            return;
        }

        g_spawned.push_back(sp);
        char text[256];
        std::snprintf(text, sizeof(text), "spawned at %.1f, %.1f, %.1f facing %.0f deg", position.x, position.y, position.z, facing * 180.0f / 3.14159265f);
        g_status = text;
        SXC::Log("spawn: %s at %.2f %.2f %.2f, facing %.3f (map %d)", path.c_str(), position.x, position.y, position.z, facing, s.map_id);
    }
}

namespace SXC::SpawnTool {
    void ReleaseAll() {
        for (Spawned& sp : g_spawned) {
            if (sp.object) {
                CWorld::ObjectDestroy(sp.object);
            }
        }

        g_spawned.clear();
    }

    void DrawPanel(void* user) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);


        ImGui::TextWrapped("A WMO or a model (M2, retail or old) at your feet, facing where you face, until you remove it (or "
            "change maps). Path as in the archives (world\\wmo\\...\\name.wmo, the root; world\\...\\name.m2) or a FileDataID.");
        ImGui::SetNextItemWidth(-1.0f);

        if (ImGui::InputTextWithHint("##wmo", "world\\...\\name.wmo or name.m2, or a FileDataID", g_input, sizeof(g_input), ImGuiInputTextFlags_EnterReturnsTrue)) {
            Spawn();
        }

        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat("turn (deg)", &g_turn, 1.0f, -180.0f, 180.0f, "%.0f");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::DragFloat("lift (yd)", &g_lift, 0.1f, -50.0f, 50.0f, "%.1f");
        ImGui::SameLine();
        ImGui::Checkbox("snap to chunks", &g_snap);
        SXC::Ui::ItemTooltip("Linked into the terrain chunks it covers, as game objects' WMOs are (how the client finds it for "
            "drawing and culling). Off: only the global list.");

        if (ImGui::Button("Spawn here")) {
            Spawn();
        }

        ImGui::SameLine();
        ImGui::BeginDisabled(g_spawned.empty());

        if (ImGui::Button("Remove all")) {
            ReleaseAll();
            g_status = "removed";
        }

        ImGui::EndDisabled();

        if (!g_status.empty()) {
            ImGui::TextWrapped("%s", g_status.c_str());
        }

        for (size_t i = 0; i < g_spawned.size(); i++) {
            Spawned& sp = g_spawned[i];
            ImGui::PushID(static_cast<int>(i));

            // (none: placing it again with another doodad set failed)
            if (!sp.object || ImGui::SmallButton("x")) {
                if (sp.object) {
                    CWorld::ObjectDestroy(sp.object);
                }

                g_spawned.erase(g_spawned.begin() + static_cast<std::ptrdiff_t>(i));
                ImGui::PopID();
                break;
            }

            ImGui::SameLine();

            if (IsWmo(sp)) {
                const CMapObjDef* def = static_cast<const CMapObjDef*>(sp.object);
                const CMapObj* obj = def->m_owner;
                ImGui::Text("%s  (%.0f, %.0f, %.0f)  %s", sp.path.c_str(), sp.position.x, sp.position.y, sp.position.z,
                    obj && obj->m_isGroupLoaded ? "loaded" : "loading...");
            } else {
                ImGui::Text("%s  (%.0f, %.0f, %.0f)  model", sp.path.c_str(), sp.position.x, sp.position.y, sp.position.z);
            }

            DoodadSetChoice(sp);
            ImGui::PopID();
        }
    }
}
