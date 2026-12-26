#include "SXC/Particles/ParticleView.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#if defined(WOWDECOMP_RETAIL_MODELS)
#include "Engine/Source/Retail/LocalSource.h"
#include "Engine/Source/Retail/SourceContext.h"
#endif
#include "SXC/Api/sxc_world.h"
#include "SXC/Conditions/Curves.h"
#include "SXC/Conditions/Place.h"
#include "SXC/Data/Data.h"
#include "SXC/Particles/ParticleOverrides.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"
#include "SXC/Web/Web.h"
#include "SXC/World/World.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    using namespace SXC::ParticleOverrides;

    constexpr int kMaxAttachDepth = 4;

    bool g_draw = true;
    bool g_onlySelected = false;
    float g_range = 40.0f;
    const CM2Model* g_selected = nullptr;
    int g_emitter = -1;
    std::string g_status;

    struct Found {
        CM2Model* model;
        float distance;
    };

    bool Player(C3Vector& out) {
        const sxc_world_api* api = SXC::WorldApi::Api();
        sxc_world_snapshot s{};
        s.struct_size = sizeof(s);
        api->snapshot(&s);

        if (!s.in_world) {
            return false;
        }

        out = C3Vector(s.player_position.x, s.player_position.y, s.player_position.z);
        return true;
    }

    // Posed this scene frame, with emitters.
    bool Current(const CM2Model* model) {
        return model && model->m_boneMatrices && model->m_scene && model->m_shared && model->m_shared->m_data &&
            model->m_particleEmitters && model->m_shared->m_data->m_particles.m_count > 0 &&
            model->m_frameStamp == model->m_scene->m_frameStamp;
    }

    uint32_t EmitterCount(const CM2Model* model) {
        return model->m_shared->m_data->m_particles.m_count;
    }

    C3Vector EmitterAt(const CM2Model* model, uint32_t i) {
        const M2Particle& p = model->m_shared->m_data->m_particles[i];
        return p.m_position * model->m_boneMatrices[p.m_boneIndex] * model->m_scene->m_viewInv;
    }

    float Distance(const C3Vector& a, const C3Vector& b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }

    void Collect(CM2Model* model, int depth, const C3Vector& player, std::vector<Found>& out, float range = g_range) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        // Once each: the scene's list holds attached models too, and they're reached again through their parent.
        const bool listed = std::any_of(out.begin(), out.end(), [model](const Found& f) { return f.model == model; });

        if (!listed && Current(model)) {
            const float distance = Distance(EmitterAt(model, 0), player);

            if (distance <= range) {
                out.push_back(Found{ model, distance });
            }
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            Collect(child, depth + 1, player, out, range);
        }
    }

    const char* NameOf(const CM2Model* model) {
        return model->m_shared->m_fileNameWithoutPath ? model->m_shared->m_fileNameWithoutPath : model->m_shared->m_fileName;
    }

    // The emitter's texture name (empty: given by FileDataID only, or none).
    std::string TextureOf(const CM2Model* model, uint32_t i) {
        const M2Data* data = model->m_shared->m_data;
        uint32_t index = data->m_particles[i].m_textureIndex;

        if (index >= data->m_textures.m_count) {
            index &= 0x1F;   // a retail emitter packs three 5-bit indices
        }

        if (index >= data->m_textures.m_count) {
            return std::string();
        }

        // FlashWOW (native M2 reading): a natively read model keeps its TXID out of the record; the engine's name for it.
        std::string out = model->m_shared->SxcTextureName(index);

        if (out.empty() && data->m_textures[index].m_filename.m_count) {
            const M2Array<char>& name = data->m_textures[index].m_filename;
            out.assign(&name[0], name.m_count);
        }

        if (out.empty()) {
            return std::string();
        }

        while (!out.empty() && out.back() == '\0') {
            out.pop_back();
        }

#if defined(WOWDECOMP_RETAIL_MODELS)
        // A retail texture by FileDataID has a virtual name, "retail/<id>.blp": its path from the listfile (cached).
        const std::string prefix = Retail::SourcePrefix();

        if (out.size() > prefix.size() + 4 && _strnicmp(out.c_str(), prefix.c_str(), prefix.size()) == 0) {
            const std::string digits = out.substr(prefix.size(), out.size() - prefix.size() - 4);

            if (!digits.empty() && digits.find_first_not_of("0123456789") == std::string::npos) {
                static std::unordered_map<uint32_t, std::string> s_paths;
                const uint32_t id = static_cast<uint32_t>(std::strtoul(digits.c_str(), nullptr, 10));
                auto found = s_paths.find(id);

                if (found == s_paths.end()) {
                    std::string path;
                    found = s_paths.emplace(id, Retail::Source().PathOf(id, path) ? path : digits + " (not in the listfile)").first;
                }

                out = found->second;
            }
        }
#endif

        const size_t slash = out.find_last_of("\\/");
        return slash == std::string::npos ? out : out.substr(slash + 1);
    }

    // --- the table ------------------------------------------------------------------------------------------------------

    // The rows of one emitter of one model (indices into the table), or of every emitter (emitter < 0).
    void RowsOf(SXC::Data::Table& table, const std::string& key, int emitter, std::vector<uint32_t>& out) {
        out.clear();
        const int model = IndexOf(ColumnModel), index = IndexOf(ColumnEmitter);

        for (uint32_t i = 0; i < table.RowCount(); i++) {
            const SXC::Data::Row row = table.At(i);

            if (row.Uint(IndexOf(ColumnRole)) == 0 && (emitter < 0 || row.Uint(index) == static_cast<uint32_t>(emitter)) &&
                ModelKey(row.String(model).c_str()) == key) {
                out.push_back(i);
            }
        }
    }

    void RemoveRows(SXC::Data::Table& table, std::vector<uint32_t> rows) {
        std::sort(rows.begin(), rows.end());

        for (auto it = rows.rbegin(); it != rows.rend(); ++it) {
            table.Remove(*it);
        }
    }

    // A new row for a setting, starting from what the emitter does now.
    void AddSetting(SXC::Data::Table& table, const std::string& key, uint32_t emitterIndex, const CParticleEmitter2* e, uint32_t field) {
        SXC::Data::Row row = table.Add();
        row.SetString(IndexOf(ColumnModel), 0, key.c_str());
        row.SetUint(IndexOf(ColumnEmitter), 0, emitterIndex);
        row.SetUint(IndexOf(ColumnField), 0, field);
        float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

        switch (field) {
            case FieldGravity: v[0] = e->m_params.m_gravity; break;
            case FieldGravityVector:   // world axes: the editor's own if it has one, else straight down at the model's strength
                for (int k = 0; k < 3; k++) {
                    v[k] = e->m_sxcOverride.worldGravity ? e->m_sxcOverride.worldGravityDir[k] * e->m_params.m_gravity
                                                         : (k == 2 ? -std::fabs(e->m_params.m_gravity) : 0.0f);
                }
                break;
            case FieldDynamicWind: v[0] = 1.0f; break;
            case FieldEmissionRate: v[0] = e->m_params.m_emissionRate; break;
            case FieldEmissionRateVariation: v[0] = e->m_params.m_emissionRateVariation; break;
            case FieldLife: v[0] = e->m_params.m_life; break;
            case FieldLifeVariation: v[0] = e->m_params.m_lifeVariation; break;
            case FieldSpeed: v[0] = e->m_params.m_speed; break;
            case FieldSpeedVariation: v[0] = e->m_params.m_variation; break;
            case FieldDrag: v[0] = e->m_drag; break;
            case FieldAirWind: v[0] = 1.0f; v[1] = 0.0f; break;   // the wind as it blows, the emitter's own drag
            case FieldCurrent: v[0] = 1.0f; v[1] = 0.0f; break;   // the river as it flows, the emitter's own drag
            case FieldOff: v[0] = 1.0f; break;
            default:
                if (field >= FieldArea && g_selected) {   // the newer fields: every value as the model has it
                    SXC::ParticleOverrides::OwnValues(g_selected, emitterIndex, field, v);
                }
                break;
        }

        for (uint32_t k = 0; k < 4; k++) {
            row.SetFloat(IndexOf(ColumnValue), k, v[k]);
        }
    }

    // --- drawing over the world -----------------------------------------------------------------------------------------

    bool ToScreen(const C3Vector& p, ImVec2& out) {
        float x, y;

        if (!SXC::WorldApi::ToWindow(p.x, p.y, p.z, x, y)) {
            return false;
        }

        const ImVec2 size = ImGui::GetMainViewport()->Size;
        out = ImVec2(x * size.x, y * size.y);
        return true;
    }

    void DrawEmitters(const CM2Model* model, bool selected) {
        ImDrawList* draw = ImGui::GetBackgroundDrawList(ImGui::GetMainViewport());

        for (uint32_t i = 0; i < EmitterCount(model); i++) {
            ImVec2 p;

            if (!ToScreen(EmitterAt(model, i), p)) {
                continue;
            }

            const bool chosen = selected && static_cast<int>(i) == g_emitter;
            const ImU32 colour = chosen ? IM_COL32(255, 230, 60, 255) : selected ? IM_COL32(120, 220, 255, 220) : IM_COL32(120, 220, 255, 110);
            draw->AddCircle(p, chosen ? 9.0f : 6.0f, colour, 0, chosen ? 2.5f : 1.5f);

            if (selected) {
                char text[8];
                std::snprintf(text, sizeof(text), "%u", i);
                draw->AddText(ImVec2(p.x + 8.0f, p.y - 7.0f), colour, text);
            }
        }
    }

    // --- the panel's parts ----------------------------------------------------------------------------------------------

    void DrawTableState(SXC::Data::Table& table) {
        ImGui::TextDisabled("ParticleOverrides: %u rows%s", table.RowCount(), table.HasChanges() ? ", unsaved changes" : "");
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.HasChanges());

        if (ImGui::SmallButton("Save")) {
            std::string error;
            g_status = table.Save(&error) ? "saved" : "not saved: " + error;
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.CanUndo());

        if (ImGui::SmallButton("Undo")) {
            table.Undo();
        }

        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!table.CanRedo());

        if (ImGui::SmallButton("Redo")) {
            table.Redo();
        }

        ImGui::EndDisabled();

        if (!Enabled()) {
            ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "Not applied: the setting Particles / Apply ParticleOverrides is off.");
        }

        if (!g_status.empty()) {
            ImGui::SameLine();
            ImGui::TextDisabled("%s", g_status.c_str());
        }
    }

    void DrawEmitterList(SXC::Data::Table& table, const CM2Model* model, const std::string& key) {
        const M2Data* data = model->m_shared->m_data;
        std::vector<uint32_t> rows;

        if (!ImGui::BeginTable("emitters", 8, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY,
                               ImVec2(0.0f, std::min(240.0f, 26.0f + 21.0f * EmitterCount(model))))) {
            return;
        }

        ImGui::TableSetupScrollFreeze(0, 1);

        for (const char* h : { "#", "texture", "bone", "rate /s", "live", "gravity", "wind", "changed" }) {
            ImGui::TableSetupColumn(h);
        }

        ImGui::TableHeadersRow();

        for (uint32_t i = 0; i < EmitterCount(model); i++) {
            const M2Particle& p = data->m_particles[i];
            const CParticleEmitter2* e = model->m_particleEmitters[i];

            if (!e) {
                continue;
            }

            RowsOf(table, key, static_cast<int>(i), rows);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushID(static_cast<int>(i));
            char label[16];
            std::snprintf(label, sizeof(label), "%u", i);

            if (ImGui::Selectable(label, g_emitter == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns)) {
                g_emitter = static_cast<int>(i);
            }

            ImGui::PopID();
            const std::string texture = TextureOf(model, i);
            ImGui::TableNextColumn(); ImGui::TextUnformatted(texture.empty() ? "(by id)" : texture.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%u", p.m_boneIndex);
            ImGui::TableNextColumn(); ImGui::Text("%.1f", e->m_params.m_emissionRate);
            ImGui::TableNextColumn(); ImGui::Text("%u", static_cast<unsigned>(const_cast<CParticleEmitter2*>(e)->m_liveList.Count()));   // Count() isn't const
            ImGui::TableNextColumn();

            if (e->m_sxcOverride.worldGravity) {
                const float* d = e->m_sxcOverride.worldGravityDir;
                ImGui::Text("%.2f world (%.2f %.2f %.2f)", e->m_params.m_gravity, d[0], d[1], d[2]);
            } else if (e->m_sxcRetail.gravityVector) {
                ImGui::Text("%.2f emitter (%.2f %.2f %.2f)", e->m_params.m_gravity, e->m_sxcRetail.gravityDir[0], e->m_sxcRetail.gravityDir[1], e->m_sxcRetail.gravityDir[2]);
            } else {
                ImGui::Text("%.2f emitter down", e->m_params.m_gravity);
            }

            SXC::Ui::ItemTooltip("emitter: in the space the particles live in (turned with the bone for some emitters); world: the "
                                  "editor's, down is down.");

            ImGui::TableNextColumn();
            const bool dynamic = (e->m_sxcRetail.retail && (e->m_sxcRetail.flags & 0x80000000u)) || e->m_sxcOverride.wind;
            ImGui::TextUnformatted(e->m_sxcOverride.airWind ? "air" : dynamic ? "as retail" : (e->m_windTime > 0.0f ? "static" : "-"));
            ImGui::TableNextColumn();

            if (!rows.empty()) {
                ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%u", static_cast<unsigned>(rows.size()));
            }
        }

        ImGui::EndTable();
    }

    void DrawSettings(SXC::Data::Table& table, const CM2Model* model, const std::string& key) {
        if (g_emitter < 0 || g_emitter >= static_cast<int>(EmitterCount(model)) || !model->m_particleEmitters[g_emitter]) {
            ImGui::TextDisabled("Select an emitter (the list, or its number over the world).");
            return;
        }

        const CParticleEmitter2* e = model->m_particleEmitters[g_emitter];
        std::vector<uint32_t> rows;
        RowsOf(table, key, g_emitter, rows);
        ImGui::SeparatorText("Emitter");
        ImGui::Text("#%d: %s", g_emitter, TextureOf(model, static_cast<uint32_t>(g_emitter)).c_str());
        ImGui::TextDisabled("now: rate %.1f/s, life %.2f s (+-%.2f), speed %.2f (x%.2f), gravity %.2f%s, drag %.2f", e->m_params.m_emissionRate,
                            e->m_params.m_life, e->m_params.m_lifeVariation, e->m_params.m_speed, e->m_params.m_variation, e->m_params.m_gravity,
                            e->m_sxcOverride.worldGravity ? " (world)" : e->m_sxcRetail.gravityVector ? " (emitter, sideways)" : " (emitter, down)", e->m_drag);
        ImGui::TextDisabled("particles live in %s", (e->m_flags & 0x200) ? "the emitter's space (they move with it)" : "the world (or the model's frame)");

        if (const uint32_t role = RoleOf(key, static_cast<uint32_t>(g_emitter))) {
            ImGui::Text("Role: %s", RoleName(role).c_str());
            SXC::Ui::ItemTooltip("The role's lines apply too (its single values under this emitter's own). Roles, curves and "
                                 "all lines: the web page (Client -> Web).");
        }

        const int fieldColumn = IndexOf(ColumnField), valueColumn = IndexOf(ColumnValue), flagsColumn = IndexOf(ColumnFlags);
        std::vector<uint32_t> remove;
        uint32_t present = 0;

        for (uint32_t index : rows) {
            SXC::Data::Row row = table.At(index);
            const FieldInfo* info = InfoOf(row.Uint(fieldColumn));
            ImGui::PushID(static_cast<int>(row.Id()));
            bool on = !(row.Uint(flagsColumn) & kFlagDisabled);

            if (ImGui::Checkbox("##on", &on)) {
                row.SetUint(flagsColumn, 0, on ? row.Uint(flagsColumn) & ~kFlagDisabled : row.Uint(flagsColumn) | kFlagDisabled);
            }

            SXC::Ui::ItemTooltip("Applied; off: kept but not applied (work in progress).");
            ImGui::SameLine();

            const uint32_t kind = row.Uint(IndexOf(ColumnKind));

            if (!info) {
                ImGui::TextDisabled("unknown setting %u", row.Uint(fieldColumn));
            } else {
                present |= kind == KindBase ? 1u << info->id : 0u;
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(info->name);
                SXC::Ui::ItemTooltip("%s", info->tooltip);
                ImGui::SameLine(190.0f);
                ImGui::TextDisabled("%s", KindName(kind));
                ImGui::SameLine(250.0f);

                if (kind == KindCurve) {
                    const std::string curve = SXC::Curves::NameOf(row.Uint(IndexOf(ColumnCurve)));
                    ImGui::Text("%s", curve.empty() ? "(missing curve)" : curve.c_str());
                    SXC::Ui::ItemTooltip("Curves are edited on the web page (Client -> Web).");
                } else {
                    const uint32_t values = kind == KindBase ? std::max(info->values, 1u) : 1u;
                    float v[4];

                    for (uint32_t k = 0; k < 4; k++) {
                        v[k] = row.Float(valueColumn, k);
                    }

                    ImGui::SetNextItemWidth(values == 1 ? 160.0f : 260.0f);
                    const float lo = kind == KindFlat ? 0.0f : info->minimum, hi = kind == KindFlat ? 4.0f : info->maximum;
                    const float speed = (hi - lo) / 400.0f;
                    bool changed = values == 1   ? ImGui::DragFloat("##v", v, speed, lo, hi, "%.3f")
                                   : values == 2 ? ImGui::DragFloat2("##v", v, speed, lo, hi, "%.3f")
                                                 : ImGui::DragFloat3("##v", v, speed, lo, hi, "%.3f");

                    if (changed) {
                        for (uint32_t k = 0; k < values; k++) {
                            row.SetFloat(valueColumn, k, v[k]);
                        }
                    }
                }
            }

            ImGui::SameLine();

            if (ImGui::SmallButton("x")) {
                remove.push_back(index);
            }

            SXC::Ui::ItemTooltip("Delete: the model's own value again.");
            ImGui::PopID();
        }

        if (!remove.empty()) {
            RemoveRows(table, remove);
        }

        // Add a setting: the ones the emitter hasn't got yet.
        uint32_t count = 0;
        const FieldInfo* fields = FieldList(count);
        ImGui::SetNextItemWidth(220.0f);

        if (ImGui::BeginCombo("##add", "add setting...")) {
            for (uint32_t i = 0; i < count; i++) {
                if (present & (1u << fields[i].id)) {
                    continue;
                }

                if (ImGui::Selectable(fields[i].name)) {
                    AddSetting(table, key, static_cast<uint32_t>(g_emitter), e, fields[i].id);
                }

                SXC::Ui::ItemTooltip("%s", fields[i].tooltip);
            }

            ImGui::EndCombo();
        }

        ImGui::SameLine();
        ImGui::BeginDisabled(rows.empty());

        if (ImGui::Button("Restore emitter")) {
            RemoveRows(table, rows);
        }

        SXC::Ui::ItemTooltip("Deletes this emitter's rows: the model's own emitter again.");
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(rows.empty());

        if (ImGui::Button("Restore model")) {
            std::vector<uint32_t> all;
            RowsOf(table, key, -1, all);
            RemoveRows(table, all);
        }

        SXC::Ui::ItemTooltip("Deletes the rows of every emitter of this model.");
        ImGui::EndDisabled();
    }
}

// --- the web page's readouts and commands (kb: web-tools) -------------------------------------------------------------------

namespace {
    bool g_webMarker = false;   // the page selected a model: circle its emitters with the overlay hidden too

    std::string IdOf(const CM2Model* model) {
        char text[24];
        std::snprintf(text, sizeof(text), "%llx", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(model)));
        return text;
    }

    // Every posed model with emitters within `range` of the player, nearest first.
    bool Near(float range, std::vector<Found>& found) {
        C3Vector player;
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !Player(player)) {
            return false;
        }

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            Collect(model, 0, player, found, range);
        }

        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
        return true;
    }

    // The model a page names by id, if it's still in the scene and posed (never a pointer taken on trust).
    CM2Model* ModelById(const std::string& id) {
        const uintptr_t wanted = static_cast<uintptr_t>(std::strtoull(id.c_str(), nullptr, 16));
        std::vector<Found> found;

        if (!wanted || !Near(1e9f, found)) {
            return nullptr;
        }

        for (const Found& f : found) {
            if (reinterpret_cast<uintptr_t>(f.model) == wanted) {
                return f.model;
            }
        }

        return nullptr;
    }

    std::string ModelsReadout(const std::string& arg) {
        const float range = arg.empty() ? 40.0f : std::max(1.0f, static_cast<float>(std::atof(arg.c_str())));
        std::vector<Found> found;

        if (!Near(range, found)) {
            return "{\"inWorld\":false,\"models\":[]}";
        }

        SXC::Data::Table* table = SXC::ParticleOverrides::Table();
        std::vector<uint32_t> rows;
        std::string out = "{\"inWorld\":true,\"selected\":{\"model\":" + SXC::Web::Quote(g_selected ? IdOf(g_selected) : "") +
                          ",\"emitter\":" + std::to_string(g_emitter) + "},\"models\":[";

        for (size_t i = 0; i < found.size(); i++) {
            const CM2Model* m = found[i].model;
            const std::string key = ModelKey(m->m_shared->m_fileName);

            if (table) {
                RowsOf(*table, key, -1, rows);
            }

            out += i ? "," : "";
            out += "{\"id\":" + SXC::Web::Quote(IdOf(m)) + ",\"name\":" + SXC::Web::Quote(NameOf(m)) + ",\"key\":" + SXC::Web::Quote(key);
            out += ",\"distance\":" + SXC::Web::Number(found[i].distance) + ",\"emitters\":" + std::to_string(EmitterCount(m));
            out += ",\"lines\":" + std::to_string(table ? rows.size() : 0) + "}";
        }

        return out + "]}";
    }

    const char* WindMode(const CParticleEmitter2* e) {
        const bool dynamic = (e->m_sxcRetail.retail && (e->m_sxcRetail.flags & 0x80000000u)) || e->m_sxcOverride.wind;
        return e->m_sxcOverride.airWind ? "air" : dynamic ? "as retail" : (e->m_windTime > 0.0f ? "static" : "none");
    }

    std::string EmittersReadout(const std::string& arg) {
        CM2Model* model = ModelById(arg);

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        const std::string key = ModelKey(model->m_shared->m_fileName);
        const M2Data* data = model->m_shared->m_data;
        uint32_t fieldCount = 0, inputCount = 0;
        const FieldInfo* fields = FieldList(fieldCount);
        const SXC::Curves::InputInfo* inputs = SXC::Curves::InputList(inputCount);
        std::string out = "{\"id\":" + SXC::Web::Quote(IdOf(model)) + ",\"name\":" + SXC::Web::Quote(NameOf(model)) + ",\"key\":" + SXC::Web::Quote(key);
        out += ",\"emitters\":[";

        for (uint32_t i = 0; i < EmitterCount(model); i++) {
            const CParticleEmitter2* e = model->m_particleEmitters[i];
            const C3Vector at = EmitterAt(model, i);
            out += i ? "," : "";

            if (!e) {
                out += "null";
                continue;
            }

            out += "{\"index\":" + std::to_string(i) + ",\"texture\":" + SXC::Web::Quote(TextureOf(model, i));
            out += ",\"bone\":" + std::to_string(data->m_particles[i].m_boneIndex);
            out += ",\"live\":" + std::to_string(const_cast<CParticleEmitter2*>(e)->m_liveList.Count());
            out += ",\"wind\":" + SXC::Web::Quote(WindMode(e));
            out += ",\"role\":" + std::to_string(RoleOf(key, i));
            out += ",\"position\":[" + SXC::Web::Number(at.x) + "," + SXC::Web::Number(at.y) + "," + SXC::Web::Number(at.z) + "]";
            // What applies now (after the lines), and the model's own (what applies without them).
            out += ",\"now\":{";
            const float now[] = { 0.0f, 0.0f, e->m_params.m_gravity, e->m_params.m_gravity, e->m_sxcOverride.wind ? e->m_sxcOverride.windScale : 0.0f,
                                  e->m_params.m_emissionRate, e->m_params.m_emissionRateVariation, e->m_params.m_life, e->m_params.m_lifeVariation,
                                  e->m_params.m_speed, e->m_params.m_variation, e->m_drag, e->m_sxcOverride.airWind ? e->m_sxcOverride.airScale : 0.0f,
                                  e->m_sxcOverride.current ? e->m_sxcOverride.currentScale : 0.0f };

            // Every value per field too (`nowAll`, `ownAll`; the editor's units), for the fields with more than one and the
            // newer ones; `now` and `own` keep the first.
            std::string nowAll, ownAll;

            for (uint32_t f = 0; f < fieldCount; f++) {
                const uint32_t id = fields[f].id;
                float nv[4], ov[4];
                SXC::ParticleOverrides::NowValues(model, i, id, nv);
                SXC::ParticleOverrides::OwnValues(model, i, id, ov);
                const bool newer = id >= FieldArea;
                const float nowFirst = newer ? nv[0] : (id < sizeof(now) / sizeof(now[0]) ? now[id] : 0.0f);
                out += f ? "," : "";
                out += "\"" + std::to_string(id) + "\":" + SXC::Web::Number(nowFirst);

                if (newer) {
                    const uint32_t count = fields[f].values ? fields[f].values : 1;
                    nowAll += std::string(nowAll.empty() ? "" : ",") + "\"" + std::to_string(id) + "\":[";
                    ownAll += std::string(ownAll.empty() ? "" : ",") + "\"" + std::to_string(id) + "\":[";

                    for (uint32_t k = 0; k < count; k++) {
                        nowAll += (k ? "," : "") + SXC::Web::Number(nv[k]);
                        ownAll += (k ? "," : "") + SXC::Web::Number(ov[k]);
                    }

                    nowAll += "]";
                    ownAll += "]";
                }
            }

            out += "},\"own\":{";

            for (uint32_t f = 0; f < fieldCount; f++) {
                float ov[4];
                SXC::ParticleOverrides::OwnValues(model, i, fields[f].id, ov);
                out += f ? "," : "";
                out += "\"" + std::to_string(fields[f].id) + "\":" + SXC::Web::Number(ov[0]);
            }

            out += "},\"nowAll\":{" + nowAll + "},\"ownAll\":{" + ownAll;

            // The inputs where the emitter is (the wind differs by spot). Liquid inputs unfiltered: the page applies a
            // curve's filter to them by the place's category.
            SXC::Curves::Spot spot;
            spot.x = at.x;
            spot.y = at.y;
            spot.z = at.z;
            spot.model = model;
            out += "},\"inputs\":{";

            for (uint32_t k = 0; k < inputCount; k++) {
                out += k ? "," : "";
                out += "\"" + std::to_string(inputs[k].id) + "\":" + SXC::Web::Number(SXC::Curves::Read(inputs[k].id, spot, SXC::Curves::LiquidAny));
            }

            const SXC::Conditions::Place& place = SXC::Conditions::PlaceOf(model, at);
            out += "},\"place\":{\"object\":" + std::string(place.object ? "true" : "false") + ",\"interior\":" + (place.interior ? "true" : "false") +
                   ",\"underwaterMap\":" + (place.underwaterMap ? "true" : "false") + ",\"liquid\":" + (place.liquid ? "true" : "false") +
                   ",\"category\":" + std::to_string(place.category) + ",\"liquidType\":" + std::to_string(place.liquidType) +
                   ",\"surface\":" + SXC::Web::Number(place.surface) + "}}";
        }

        return out + "]}";
    }

    // The schema of fields and inputs, for the page to build its menus from the client's own lists.
    std::string SchemaReadout(const std::string&) {
        uint32_t fieldCount = 0, inputCount = 0;
        const FieldInfo* fields = FieldList(fieldCount);
        const SXC::Curves::InputInfo* inputs = SXC::Curves::InputList(inputCount);
        std::string out = "{\"fields\":[";

        for (uint32_t f = 0; f < fieldCount; f++) {
            out += f ? "," : "";
            out += "{\"id\":" + std::to_string(fields[f].id) + ",\"name\":" + SXC::Web::Quote(fields[f].name) + ",\"values\":" +
                   std::to_string(fields[f].values) + ",\"min\":" + SXC::Web::Number(fields[f].minimum) + ",\"max\":" +
                   SXC::Web::Number(fields[f].maximum) + ",\"tooltip\":" + SXC::Web::Quote(fields[f].tooltip) + "}";
        }

        out += "],\"inputs\":[";

        for (uint32_t k = 0; k < inputCount; k++) {
            out += k ? "," : "";
            out += "{\"id\":" + std::to_string(inputs[k].id) + ",\"name\":" + SXC::Web::Quote(inputs[k].name) + ",\"min\":" +
                   SXC::Web::Number(inputs[k].minimum) + ",\"max\":" + SXC::Web::Number(inputs[k].maximum) + ",\"wraps\":" +
                   (inputs[k].wraps ? "true" : "false") + ",\"local\":" + (inputs[k].local ? "true" : "false") + ",\"tooltip\":" +
                   SXC::Web::Quote(inputs[k].tooltip) + ",\"unit\":" + SXC::Web::Quote(inputs[k].unit) + ",\"group\":" +
                   SXC::Web::Quote(inputs[k].group) + ",\"liquid\":" + (inputs[k].liquid ? "true" : "false") + "}";
        }

        // The liquid filter's values (Curves.Liquid) and which LiquidType categories each lets through.
        out += "],\"liquids\":[{\"id\":0,\"name\":\"all water\",\"categories\":[0,1,3]},{\"id\":1,\"name\":\"any\",\"categories\":[0,1,2,3]},"
               "{\"id\":2,\"name\":\"fresh water\",\"categories\":[0]},{\"id\":3,\"name\":\"salt water\",\"categories\":[1]},"
               "{\"id\":4,\"name\":\"magma\",\"categories\":[2]},{\"id\":5,\"name\":\"slime\",\"categories\":[3]}]";
        out += ",\"provider\":" + std::string(SXC::Curves::HasProvider() ? "true" : "false");
        return out + "}";
    }

    // "model:emitter" selects (the Particles panel follows, the emitters are circled over the world); "" clears.
    std::string SelectCommand(const std::string& arg) {
        if (arg.empty()) {
            g_webMarker = false;
            return "{\"ok\":true}";
        }

        const size_t colon = arg.find(':');
        CM2Model* model = ModelById(arg.substr(0, colon));

        if (!model) {
            return "{\"error\":\"the model is gone (out of range, or unloaded)\"}";
        }

        g_selected = model;
        g_emitter = colon == std::string::npos ? -1 : std::atoi(arg.c_str() + colon + 1);
        g_webMarker = true;
        return "{\"ok\":true}";
    }

    bool MarkerActive() {
        if (!g_webMarker || !g_selected) {
            return false;
        }

        // Still in the scene (never draw from a freed model): the check walks the scene list, only while a page selected one.
        if (!ModelById(IdOf(g_selected))) {
            g_webMarker = false;
            return false;
        }

        return true;
    }

    void DrawMarker(void*) {
        if (Current(g_selected)) {
            DrawEmitters(g_selected, true);
        }
    }
}

namespace SXC::ParticleView {
    void Register() {
        SXC::Web::AddReadout("particles.schema", "The particle fields and the curves' inputs.", SchemaReadout);
        SXC::Web::AddReadout("particles.models", "The models with emitters near the player (arg: the range in yd, 40), nearest first.", ModelsReadout);
        SXC::Web::AddReadout("particles.emitters", "A model's emitters (arg: its id): live values, the model's own, the inputs there.", EmittersReadout);
        SXC::Web::AddCommand("particles.select", "Select a model's emitter (arg: \"id:emitter\"; \"\" clears): circled in game.", SelectCommand);
        SXC::Ui::AddMarkers(MarkerActive, DrawMarker);
    }

    static void DrawBody() {
        ImGui::TextWrapped("The models with particles near you; their emitters are circled over the world (the selected model's "
                           "numbered). Change only what you need: each setting you add is a row of ParticleOverrides, deleting it "
                           "restores the model's own.");
        SXC::Data::Table* table = SXC::ParticleOverrides::Table();

        if (!table) {
            ImGui::TextDisabled("The ParticleOverrides table isn't registered.");
            return;
        }

        DrawTableState(*table);
        ImGui::Checkbox("draw in the world", &g_draw);
        ImGui::SameLine();
        ImGui::Checkbox("only the selected", &g_onlySelected);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(200.0f);
        ImGui::SliderFloat("within (yd)##particles", &g_range, 5.0f, 300.0f, "%.0f");

        C3Vector player;
        const CM2Scene* scene = World::s_m2Scene;

        if (!scene || !Player(player)) {
            ImGui::TextDisabled("Not in the world.");
            return;
        }


        std::vector<Found> found;

        for (CM2Model* model = scene->m_modelList; model; model = model->m_sceneNext) {
            Collect(model, 0, player, found);
        }

        std::sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.distance < b.distance; });
        bool selectedFound = false;

        for (const Found& f : found) {
            selectedFound |= f.model == g_selected;
        }

        if (!selectedFound) {
            g_selected = found.empty() ? nullptr : found.front().model;
            g_emitter = -1;
        }

        if (g_draw) {
            for (const Found& f : found) {
                if (!g_onlySelected || f.model == g_selected) {
                    DrawEmitters(f.model, f.model == g_selected);
                }
            }
        }

        ImGui::SeparatorText("Near you (in view)");

        if (found.empty()) {
            ImGui::TextDisabled("No model with particles within %.0f yd in view.", g_range);
            return;
        }

        std::vector<uint32_t> rows;

        if (ImGui::BeginTable("models", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollY,
                              ImVec2(0.0f, std::min(200.0f, 26.0f + 21.0f * found.size())))) {
            ImGui::TableSetupScrollFreeze(0, 1);

            for (const char* h : { "model", "yd", "emitters", "changed" }) {
                ImGui::TableSetupColumn(h);
            }

            ImGui::TableHeadersRow();

            for (const Found& f : found) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(f.model);

                if (ImGui::Selectable(NameOf(f.model), f.model == g_selected, ImGuiSelectableFlags_SpanAllColumns)) {
                    if (g_selected != f.model) {
                        g_emitter = -1;
                    }

                    g_selected = f.model;
                }

                ImGui::PopID();
                ImGui::TableNextColumn(); ImGui::Text("%.1f", f.distance);
                ImGui::TableNextColumn(); ImGui::Text("%u", EmitterCount(f.model));
                ImGui::TableNextColumn();
                RowsOf(*table, ModelKey(f.model->m_shared->m_fileName), -1, rows);

                if (!rows.empty()) {
                    ImGui::TextColored(ImVec4(1.0f, 0.85f, 0.3f, 1.0f), "%u", static_cast<unsigned>(rows.size()));
                }
            }

            ImGui::EndTable();
        }

        if (!g_selected) {
            return;
        }

        const std::string key = ModelKey(g_selected->m_shared->m_fileName);
        ImGui::SeparatorText("Selected");
        ImGui::TextWrapped("%s", g_selected->m_shared->m_fileName);
        DrawEmitterList(*table, g_selected, key);
        DrawSettings(*table, g_selected, key);
    }

    void DrawPanel(void*) {
        SXC::Web::DrawPageLink("particles.html", "Curves, roles and the full editor");
        DrawBody();
    }
}
