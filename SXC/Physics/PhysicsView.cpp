#include "SXC/Physics/PhysicsView.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "SXC/Api/sxc_world.h"
#include "SXC/ThirdParty/imgui/imgui.h"
#include "SXC/Ui/Ui.h"
#include "SXC/Web/Web.h"
#include "SXC/World/World.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Physics.h"
#include "Engine/Source/Model2/M2PhysicsSim.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "WoW/Source/WorldClient/World.h"

namespace SXC::WorldApi {
    const sxc_world_api* Api();
}

namespace {
    using namespace M2Physics;

    constexpr int kMaxAttachDepth = 4;

    bool g_draw = true;
    bool g_onlySelected = false;
    bool g_worldTriangles = false;
    bool g_shapes = true;
    bool g_joints = true;
    float g_range = 40.0f;
    const CM2Model* g_selected = nullptr;

    struct Found {
        CM2Model* model;
        C3Vector at;
        float distance;
        float worstGap;     // yd: the joint whose two anchors lie furthest apart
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

    // Posed this scene frame: the bone matrices are the current view's (one out of view holds an older view's).
    bool Current(const CM2Model* model) {
        return model && model->m_boneMatrices && model->m_scene && model->m_shared && model->m_shared->m_data &&
            model->m_shared->m_sxcPhysics && model->m_frameStamp == model->m_scene->m_frameStamp;
    }

    // A bone's model-space point in the world: through its bone matrix (view space) and back out of the view.
    C3Vector ToWorld(const CM2Model* model, uint16_t bone, const C3Vector& p) {
        return p * model->m_boneMatrices[bone] * model->m_scene->m_viewInv;
    }

    C3Vector V(const float* f) { return C3Vector(f[0], f[1], f[2]); }
    C3Vector Add(const C3Vector& a, const C3Vector& b) { return C3Vector(a.x + b.x, a.y + b.y, a.z + b.z); }
    float Distance(const C3Vector& a, const C3Vector& b) {
        const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
        return std::sqrt(x * x + y * y + z * z);
    }

    // A point of a body's shape or joint frame: those are given from the body's position, along the model's axes.
    C3Vector BodyPoint(const CM2Model* model, const Body& body, const float* local) {
        return ToWorld(model, body.bone, Add(V(body.position), V(local)));
    }

    // Where each end of a joint lies now: its frame's origin on body a and on body b (or the anchors, for the joints
    // that have points instead of frames). At rest they should coincide.
    bool JointEnds(const CM2Model* model, const Data& d, const Joint& j, C3Vector& a, C3Vector& b) {
        const Body& ba = d.bodies[j.bodyA];
        const Body& bb = d.bodies[j.bodyB];
        const float* la = nullptr;
        const float* lb = nullptr;

        switch (j.type) {
            case JointWeld: la = d.welds[j.index].a.origin; lb = d.welds[j.index].b.origin; break;
            case JointShoulder: la = d.shoulders[j.index].a.origin; lb = d.shoulders[j.index].b.origin; break;
            case JointRevolute: la = d.revolutes[j.index].a.origin; lb = d.revolutes[j.index].b.origin; break;
            case JointPrismatic: la = d.prismatics[j.index].a.origin; lb = d.prismatics[j.index].b.origin; break;
            case JointSpherical: la = d.sphericals[j.index].anchorA; lb = d.sphericals[j.index].anchorB; break;
            case JointDistance: la = d.distances[j.index].anchorA; lb = d.distances[j.index].anchorB; break;
            default: return false;
        }

        a = BodyPoint(model, ba, la);
        b = BodyPoint(model, bb, lb);
        return true;
    }

    float WorstGap(const CM2Model* model) {
        const Data& d = *model->m_shared->m_sxcPhysics;
        float worst = 0.0f;

        for (const Joint& j : d.joints) {
            C3Vector a, b;

            if (JointEnds(model, d, j, a, b)) {
                worst = std::max(worst, Distance(a, b));
            }
        }

        return worst;
    }

    void Collect(CM2Model* model, int depth, const C3Vector& player, std::vector<Found>& out) {
        if (!model || depth > kMaxAttachDepth) {
            return;
        }

        // Once each: the scene's list holds attached models too, and they're reached again through their parent.
        const bool listed = std::any_of(out.begin(), out.end(), [model](const Found& f) { return f.model == model; });

        if (!listed && Current(model)) {
            const C3Vector at = ToWorld(model, 0, C3Vector(0.0f, 0.0f, 0.0f));
            const float distance = Distance(at, player);

            if (distance <= g_range) {
                out.push_back(Found{ model, at, distance, WorstGap(model) });
            }
        }

        for (CM2Model* child = model->m_attachList; child; child = child->m_attachNext) {
            Collect(child, depth + 1, player, out);
        }
    }

    // --- drawing over the world ------------------------------------------------------------------------------------

    struct Screen {
        ImDrawList* draw;
        ImVec2 size;

        bool At(const C3Vector& p, ImVec2& out) const {
            float x, y;

            if (!SXC::WorldApi::ToWindow(p.x, p.y, p.z, x, y)) {
                return false;
            }

            out = ImVec2(x * size.x, y * size.y);
            return true;
        }

        // A world radius at p in pixels (measured straight up from it).
        float Radius(const C3Vector& p, float radius) const {
            ImVec2 a, b;

            if (!At(p, a) || !At(C3Vector(p.x, p.y, p.z + radius), b)) {
                return 0.0f;
            }

            return std::sqrt((a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y));
        }
    };

    ImU32 BodyColour(BodyType type, bool selected) {
        const int alpha = selected ? 230 : 120;

        switch (type) {
            case BodyAnimated: return IM_COL32(80, 160, 255, alpha);
            case BodyDynamic: return IM_COL32(255, 160, 40, alpha);
            default: return IM_COL32(200, 80, 255, alpha);
        }
    }

    // The 2D outline of a hull's projected points (monotone chain).
    void HullOutline(const Screen& s, std::vector<ImVec2>& points, ImU32 colour) {
        if (points.size() < 3) {
            return;
        }

        std::sort(points.begin(), points.end(), [](const ImVec2& a, const ImVec2& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
        auto cross = [](const ImVec2& o, const ImVec2& a, const ImVec2& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
        std::vector<ImVec2> hull(points.size() * 2);
        size_t k = 0;

        for (size_t i = 0; i < points.size(); ++i) {
            while (k >= 2 && cross(hull[k - 2], hull[k - 1], points[i]) <= 0.0f) --k;
            hull[k++] = points[i];
        }

        for (size_t i = points.size() - 1, t = k + 1; i > 0; --i) {
            while (k >= t && cross(hull[k - 2], hull[k - 1], points[i - 1]) <= 0.0f) --k;
            hull[k++] = points[i - 1];
        }

        hull.resize(k > 1 ? k - 1 : k);
        s.draw->AddConvexPolyFilled(hull.data(), int(hull.size()), (colour & 0x00FFFFFF) | (40u << 24));
        s.draw->AddPolyline(hull.data(), int(hull.size()), colour, ImDrawFlags_Closed, 1.0f);
    }

    void DrawModel(const Screen& s, const CM2Model* model, bool selected) {
        const Data& d = *model->m_shared->m_sxcPhysics;

        for (const Body& body : d.bodies) {
            const ImU32 colour = BodyColour(body.type, selected);
            ImVec2 centre;

            if (s.At(ToWorld(model, body.bone, V(body.position)), centre)) {
                s.draw->AddCircleFilled(centre, selected ? 3.5f : 2.5f, colour);
            }

            if (!g_shapes) {
                continue;
            }

            for (uint32_t k = 0; k < body.shapeCount; ++k) {
                const Shape& shape = d.shapes[body.firstShape + k];

                if (shape.type == ShapeCapsule) {
                    const Capsule& c = d.capsules[shape.index];
                    const C3Vector a = BodyPoint(model, body, c.a), b = BodyPoint(model, body, c.b);
                    ImVec2 pa, pb;

                    if (s.At(a, pa) && s.At(b, pb)) {
                        const float ra = s.Radius(a, c.radius), rb = s.Radius(b, c.radius);
                        s.draw->AddLine(pa, pb, colour, std::max(1.0f, std::min(ra, rb) * 2.0f));
                        s.draw->AddCircle(pa, ra, colour, 0, 1.0f);
                        s.draw->AddCircle(pb, rb, colour, 0, 1.0f);
                    }
                } else if (shape.type == ShapeSphere) {
                    const Sphere& sp = d.spheres[shape.index];
                    const C3Vector c = BodyPoint(model, body, sp.center);
                    ImVec2 pc;

                    if (s.At(c, pc)) {
                        s.draw->AddCircle(pc, s.Radius(c, sp.radius), colour, 0, 1.5f);
                    }
                } else if (shape.type == ShapeHull || shape.type == ShapeBox) {
                    std::vector<ImVec2> points;
                    std::vector<C3Vector> corners;

                    if (shape.type == ShapeHull) {
                        const Hull& h = d.hulls[shape.index];

                        for (size_t v = 0; v + 2 < h.vertices.size(); v += 3) {
                            corners.push_back(BodyPoint(model, body, &h.vertices[v]));
                        }
                    } else {
                        const Box& box = d.boxes[shape.index];

                        for (int corner = 0; corner < 8; ++corner) {
                            float local[3];

                            for (int axis = 0; axis < 3; ++axis) {
                                local[axis] = box.frame.origin[axis];

                                for (int e = 0; e < 3; ++e) {
                                    const float sign = (corner >> e) & 1 ? 1.0f : -1.0f;
                                    local[axis] += box.frame.axes[e * 3 + axis] * box.halfExtents[e] * sign;
                                }
                            }

                            corners.push_back(BodyPoint(model, body, local));
                        }
                    }

                    for (const C3Vector& p : corners) {
                        ImVec2 q;

                        if (s.At(p, q)) {
                            points.push_back(q);
                        }
                    }

                    HullOutline(s, points, colour);
                }
            }
        }

        if (!g_joints) {
            return;
        }

        for (const Joint& j : d.joints) {
            C3Vector a, b;
            ImVec2 pa, pb;

            if (!JointEnds(model, d, j, a, b) || !s.At(a, pa) || !s.At(b, pb)) {
                continue;
            }

            const bool apart = Distance(a, b) > 0.01f;
            const ImU32 colour = apart ? IM_COL32(255, 50, 50, 230) : IM_COL32(255, 240, 80, selected ? 230 : 140);
            s.draw->AddLine(pa, pb, colour, 2.0f);
            s.draw->AddLine(ImVec2(pa.x - 4, pa.y), ImVec2(pa.x + 4, pa.y), colour, 1.5f);
            s.draw->AddLine(ImVec2(pa.x, pa.y - 4), ImVec2(pa.x, pa.y + 4), colour, 1.5f);
        }
    }

    // --- tables ----------------------------------------------------------------------------------------------------

    const char* TypeName(BodyType t) { return t == BodyAnimated ? "animated" : t == BodyDynamic ? "dynamic" : "kinematic"; }
    const char* ShapeName(ShapeType t) { return t == ShapeCapsule ? "capsule" : t == ShapeHull ? "hull" : t == ShapeBox ? "box" : "sphere"; }
    const char* JointName(JointType t) {
        switch (t) {
            case JointShoulder: return "shoulder";
            case JointWeld: return "weld";
            case JointRevolute: return "revolute";
            case JointSpherical: return "spherical";
            case JointPrismatic: return "prismatic";
            case JointDistance: return "distance";
        }
        return "?";
    }

    std::string JointValues(const Data& d, const Joint& j) {
        char text[200];

        switch (j.type) {
            case JointShoulder: {
                const Shoulder& v = d.shoulders[j.index];
                std::snprintf(text, sizeof(text), "twist %.0f..%.0f, cone %.0f; motor %.3g (mode %u)%s", v.lowerTwist, v.upperTwist,
                    v.cone, v.motorTorque, v.motorMode, v.motorSpring ? "" : ", no spring");
                if (v.motorSpring) std::snprintf(text + std::strlen(text), sizeof(text) - std::strlen(text), ", %.3g Hz, damping %.3g", v.motorHz, v.motorDamping);
                break;
            }
            case JointWeld: {
                const Weld& v = d.welds[j.index];
                std::snprintf(text, sizeof(text), "angular %.3g Hz, damping %.3g; linear %.3g Hz, damping %.3g; x70 %.3g",
                    v.angularHz, v.angularDamping, v.linearHz, v.linearDamping, v.x70);
                break;
            }
            case JointRevolute: {
                const Revolute& v = d.revolutes[j.index];
                std::snprintf(text, sizeof(text), "%.0f..%.0f; motor %.3g (mode %u)", v.lower, v.upper, v.motorTorque, v.motorMode);
                if (v.motorSpring) std::snprintf(text + std::strlen(text), sizeof(text) - std::strlen(text), ", %.3g Hz, damping %.3g", v.motorHz, v.motorDamping);
                break;
            }
            case JointSpherical:
                std::snprintf(text, sizeof(text), "friction torque %.3g", d.sphericals[j.index].frictionTorque);
                break;
            case JointPrismatic: {
                const Prismatic& v = d.prismatics[j.index];
                std::snprintf(text, sizeof(text), "%.3g..%.3g; motor force %.3g (mode %u)", v.lower, v.upper, v.motorForce, v.motorMode);
                break;
            }
            case JointDistance:
                std::snprintf(text, sizeof(text), "factor %.3g", d.distances[j.index].factor);
                break;
            default:
                text[0] = 0;
        }

        return text;
    }

    void DrawDetails(const CM2Model* model) {
        const Data& d = *model->m_shared->m_sxcPhysics;
        const M2Data* data = model->m_shared->m_data;
        ImGui::TextWrapped("%s", model->m_shared->m_fileName);
        ImGui::TextDisabled("%s", Summary(d).c_str());
        ImGui::TextDisabled("PHYT %s%u", d.hasPhyt ? "" : "(none) ", d.phyt);

        if (d.phyt == 2) {
            M2Physics::Stats stats;
            M2Physics::StatsOf(model, stats);
            ImGui::TextDisabled("vegetation phantom, PHYV%s: max push %.2f yd, push %.2f a frame, relax %.1f, lean %.2f yd at %.1f, "
                "within %.2f yd (min distance %.1f squared); %u bones pushed, %u units near", d.hasPhyv ? "" : " (retail's defaults)",
                d.phyv[0], d.phyv[1], d.phyv[2], d.phyv[3], d.phyv[4], std::sqrt(d.phyv[5]), d.phyv[5], stats.pushedBones, stats.unitsNear);
        }

        if (ImGui::CollapsingHeader("Bodies", ImGuiTreeNodeFlags_DefaultOpen) &&
            ImGui::BeginTable("bodies", 11, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX)) {
            for (const char* h : { "#", "type", "bone", "flags", "shapes", "gravity", "inertia", "lin. damp", "ang. damp", "follow", "hangs off" }) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();

            for (size_t i = 0; i < d.bodies.size(); ++i) {
                const Body& b = d.bodies[i];
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%u", unsigned(i));
                ImGui::TableNextColumn(); ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(BodyColour(b.type, true)), "%s", TypeName(b.type));
                ImGui::TableNextColumn(); ImGui::Text("%u", b.bone);
                ImGui::TableNextColumn(); ImGui::Text("0x%X", b.bone < data->m_bones.m_count ? data->m_bones[b.bone].m_flags : 0u);
                ImGui::TableNextColumn();
                std::string shapes;
                for (uint32_t k = 0; k < b.shapeCount; ++k) { if (k) shapes += ", "; shapes += ShapeName(d.shapes[b.firstShape + k].type); }
                ImGui::TextUnformatted(shapes.empty() ? "-" : shapes.c_str());
                ImGui::TableNextColumn(); ImGui::Text("%.3g", b.gravityScale);
                ImGui::TableNextColumn(); ImGui::Text("%.3g", b.inertiaScale);
                ImGui::TableNextColumn(); ImGui::Text("%.3g", b.linearDamping);
                ImGui::TableNextColumn(); ImGui::Text("%.3g", b.angularDamping);
                ImGui::TableNextColumn(); ImGui::Text("%.3g", b.followFactor);
                ImGui::TableNextColumn(); if (b.attachment & 0x8000) ImGui::TextUnformatted((b.attachment & 0x4000) ? "anchor, root" : "anchor"); else if (b.attachment & 0x4000) ImGui::TextUnformatted("root"); else ImGui::Text("body %u", b.attachment & 0x3FFFu);
            }

            ImGui::EndTable();
        }

        if (ImGui::CollapsingHeader("Joints", ImGuiTreeNodeFlags_DefaultOpen) &&
            ImGui::BeginTable("joints", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_ScrollX)) {
            for (const char* h : { "#", "type", "bodies", "gap (cm)", "values" }) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();

            for (size_t i = 0; i < d.joints.size(); ++i) {
                const Joint& j = d.joints[i];
                C3Vector a, b;
                const float gap = JointEnds(model, d, j, a, b) ? Distance(a, b) * 100.0f / 1.0936f : 0.0f;   // yd to cm
                ImGui::TableNextRow();
                ImGui::TableNextColumn(); ImGui::Text("%u", unsigned(i));
                ImGui::TableNextColumn(); ImGui::TextUnformatted(JointName(j.type));
                ImGui::TableNextColumn(); ImGui::Text("%u - %u", j.bodyA, j.bodyB);
                ImGui::TableNextColumn();
                if (gap > 1.0f) ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%.1f", gap); else ImGui::Text("%.1f", gap);
                ImGui::TableNextColumn(); ImGui::TextUnformatted(JointValues(d, j).c_str());
            }

            ImGui::EndTable();
        }

        if (ImGui::CollapsingHeader("Shapes")) {
            for (size_t i = 0; i < d.shapes.size(); ++i) {
                const Shape& s = d.shapes[i];
                ImGui::Text("%u: %s #%u, friction %.3g, restitution %.3g, density %.4g", unsigned(i), ShapeName(s.type), s.index,
                    s.friction, s.restitution, s.density);
            }
        }
    }
}

namespace {
    // The simulation's controls (M2Physics::Control; session only).
    void DrawSimulation() {
        M2Physics::Controls& c = M2Physics::Control();
        ImGui::SeparatorText("Simulation");
        ImGui::Checkbox("simulate", &c.enabled);
        SXC::Ui::ItemTooltip("Off: the bones keep the animation's pose (the ponytail stands up again).");
        ImGui::SameLine();
        ImGui::Checkbox("pause", &c.paused);
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.paused);

        if (ImGui::Button("step")) {
            ++c.stepRequests;
        }

        ImGui::EndDisabled();
        SXC::Ui::ItemTooltip("While paused: one frame of 1/60 s.");
        ImGui::Checkbox("carry", &c.carry);
        SXC::Ui::ItemTooltip("Retail's carry: the bodies hanging off a parent body (Lorthemar's cape off his pelvis, the ponytail "
            "off his head) move with it rigidly and keep their own velocities. Off: they stay in the world and the joints drag "
            "them along (a running character yanks his cape).");
        ImGui::SameLine();
        ImGui::Checkbox("follow factor", &c.follow);
        SXC::Ui::ItemTooltip("Retail's followFactor: a following body jumps that share of its way at once and sweeps the rest "
            "across the frame (fast motion jumps all of it). Off: it sweeps all of it.");
        ImGui::SameLine();
        ImGui::Checkbox("motor torque cap", &c.motorCap);
        SXC::Ui::ItemTooltip("Retail's maxMotorTorque: a joint's motor pulls back to the pose with at most the file's torque "
            "(Lorthemar's cape hinges: 0.1, next to nothing). Off: the full spring, however heavy the body.");
        ImGui::Checkbox("self-collision", &c.selfCollision);
        SXC::Ui::ItemTooltip("A model's bodies against each other, except a joint's two (as retail). Hulls are fitted as capsules; "
            "pairs already touching in the pose are left out.");
        ImGui::SameLine();
        {
            const char* kinds[] = { "off", "retail (PHYT 0 / 1)", "every loose model" };
            int kind = static_cast<int>(std::min<uint32_t>(c.unitsPush, 2));
            ImGui::SetNextItemWidth(170.0f);
            if (ImGui::Combo("units push", &kind, kinds, 3)) c.unitsPush = static_cast<uint32_t>(kind);
            SXC::Ui::ItemTooltip("Players and creatures as capsules (their collision radius and height) pushing the bodies of "
                "models attached to nothing. Retail does it for PHYT 0 / 1 models only (the lamps); 'every loose model' adds the "
                "mops and scrolls. A push gives at most the unit's own speed (and the push-out more).");
            ImGui::SameLine();
            ImGui::Checkbox("grazing", &c.unitFriction);
            SXC::Ui::ItemTooltip("Friction against units: a body brushed past is dragged a little along the unit's move (by its "
                "shape's friction) instead of only sliding off the capsule.");
        }
        ImGui::SameLine();
        ImGui::Checkbox("world", &c.floors);
        SXC::Ui::ItemTooltip("Simulated bodies collide with the world as the player does: terrain, WMOs and other models' collision "
            "meshes (the model's own left out), pushed out along the surface, no bounce, held by friction. Contacts already there "
            "at rest (a model placed into a wall) keep their depth instead of being pushed out.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("push-out (yd/s)", &c.pushOut, 0.0f, 10.0f, "%.2f");
        SXC::Ui::ItemTooltip("The most speed a contact may give a body; the rest of its push only moves it. Low: a body "
            "pressed into a surface is moved out without being flung.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::SliderFloat("gap limit (yd)", &c.gapLimit, 0.02f, 1.0f, "%.2f");
        SXC::Ui::ItemTooltip("The safety net: a joint pulled further apart than this while the world pushes snaps the model's bodies "
            "back to the pose.");
        int passes = static_cast<int>(c.passes), passesOwn = static_cast<int>(c.passesOwnWorld);
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::SliderInt("passes", &passes, 1, 12)) c.passes = static_cast<uint32_t>(passes);
        SXC::Ui::ItemTooltip("Passes over the joints and contacts per substep (about 1/120 s). More: chains stretch and bounce less; "
            "springs keep their frequency.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        if (ImGui::SliderInt("passes, PHYT 4", &passesOwn, 1, 12)) c.passesOwnWorld = static_cast<uint32_t>(passesOwn);
        SXC::Ui::ItemTooltip("For ragdolls in their own world (PHYT 4: Lorthemar, Rexxar), which retail runs with 12 iterations "
            "instead of 2.");
        ImGui::Checkbox("sleep", &c.sleeping);
        SXC::Ui::ItemTooltip("A model whose bodies stayed put for a number of frames (at rest, or stuck against a floor that keeps "
            "pushing back) stops until an anchor moves, the wind changes, a kick comes or a control changes.");
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.sleeping);
        int stillFrames = static_cast<int>(c.stillFrames);
        ImGui::SetNextItemWidth(100.0f);
        if (ImGui::SliderInt("frames", &stillFrames, 2, 60)) c.stillFrames = static_cast<uint32_t>(stillFrames);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(100.0f);
        ImGui::SliderFloat("still within (yd)", &c.stillDistance, 0.001f, 0.1f, "%.3f");
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("gravity (x 10 yd/s2)", &c.gravity, 0.0f, 3.0f, "%.2f");
        SXC::Ui::ItemTooltip("x retail's gravity, 10 yd/s2.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("range (yd)", &c.range, 0.0f, 400.0f, "%.0f");
        SXC::Ui::ItemTooltip("Past this from the camera a model isn't simulated, its bones animated (retail: 133). 0: everywhere.");
        ImGui::Checkbox("retail damping", &c.retailDamping);
        SXC::Ui::ItemTooltip("Retail's damping: the speed x (1 - frame x damping) each frame (the frame at most 1/30 s), spread "
            "over the substeps - somewhat stronger than Box2D's, more so at low frame rates. Off: Box2D's 1 / (1 + h x damping) per substep.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("linear damping x", &c.drag, 0.0f, 5.0f, "%.2f");
        SXC::Ui::ItemTooltip("x each body's linearDamping (Box2D's, per second), against the air: how strongly it follows our wind "
            "and settles.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("spin damping x", &c.angularDamping, 0.0f, 2.0f, "%.2f");
        SXC::Ui::ItemTooltip("x each body's angularDamping (Box2D's, per second; 5 or 10 on most).");
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("wind x", &c.wind, 0.0f, 5.0f, "%.2f");
        SXC::Ui::ItemTooltip("Our wind (the grass's wind grid, 0..1 and its gusts) x this x the speed beside it.");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(150.0f);
        ImGui::SliderFloat("yd/s at strength 1", &c.windSpeed, 0.0f, 30.0f, "%.1f");
        ImGui::Checkbox("test wind", &c.testWind);
        SXC::Ui::ItemTooltip("A fixed wind instead of the grid's (where the mod sends no grass wind, the grid is off).");
        ImGui::SameLine();
        ImGui::BeginDisabled(!c.testWind);
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("direction", &c.testWindDirection, 0.0f, 360.0f, "%.0f deg");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120.0f);
        ImGui::SliderFloat("speed (yd/s)", &c.testWindSpeed, 0.0f, 30.0f, "%.1f");
        ImGui::EndDisabled();
        ImGui::Separator();
    }
}

namespace SXC::PhysicsView {
    void DrawPanel(void*) {
        SXC::Web::DrawPageLink("physics.html", "Bodies and joints for any model (the physics editor)");
        ImGui::TextWrapped("Models with physics near you (retail's PFDC / PFID, a .phys beside the model, or the physics editor's "
            "rows). Blue: bodies that "
            "follow their bone; orange: simulated bodies; yellow: joints, red where a joint's two ends lie apart.");
        DrawSimulation();
        ImGui::Checkbox("draw in the world", &g_draw);
        ImGui::SameLine();
        ImGui::Checkbox("shapes", &g_shapes);
        ImGui::SameLine();
        ImGui::Checkbox("joints", &g_joints);
        ImGui::SameLine();
        ImGui::Checkbox("only the selected", &g_onlySelected);
        ImGui::SameLine();
        ImGui::Checkbox("world triangles", &g_worldTriangles);
        SXC::Ui::ItemTooltip("The selected model's world: grey the triangles near its simulated bodies, red those a body touched "
            "at rest (allowed that depth, never deeper).");
        ImGui::SetNextItemWidth(200.0f);
        ImGui::SliderFloat("within (yd)", &g_range, 5.0f, 300.0f, "%.0f");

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
        }

        if (g_draw) {
            const Screen screen{ ImGui::GetBackgroundDrawList(ImGui::GetMainViewport()), ImGui::GetMainViewport()->Size };

            for (const Found& f : found) {
                if (!g_onlySelected || f.model == g_selected) {
                    DrawModel(screen, f.model, f.model == g_selected);
                }
            }

            // The selected model's world: the triangles near its bodies (grey), those it touched at rest (red: allowed
            // their depth, never deeper).
            static std::vector<float> corners;
            static std::vector<uint8_t> allowed;

            if (g_worldTriangles && g_selected && M2Physics::WorldTrianglesOf(g_selected, corners, allowed)) {
                for (size_t i = 0; i < allowed.size(); ++i) {
                    ImVec2 p[3];
                    bool visible = true;

                    for (int k = 0; k < 3 && visible; ++k) {
                        const float* c = &corners[i * 9 + k * 3];
                        visible = screen.At(C3Vector(c[0], c[1], c[2]), p[k]);
                    }

                    if (visible) {
                        const ImU32 colour = allowed[i] ? IM_COL32(255, 60, 60, 220) : IM_COL32(200, 200, 200, 110);
                        screen.draw->AddTriangle(p[0], p[1], p[2], colour, allowed[i] ? 2.0f : 1.0f);
                    }
                }
            }
        }

        ImGui::SeparatorText("Near you (in view)");

        if (found.empty()) {
            ImGui::TextDisabled("No model with physics within %.0f yd in view.", g_range);
            return;
        }

        if (ImGui::BeginTable("models", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_SizingFixedFit, ImVec2(0.0f, 0.0f))) {
            for (const char* h : { "model", "yd", "bodies", "joints", "worst gap (cm)" }) ImGui::TableSetupColumn(h);
            ImGui::TableHeadersRow();

            for (const Found& f : found) {
                const Data& d = *f.model->m_shared->m_sxcPhysics;
                const char* name = f.model->m_shared->m_fileNameWithoutPath ? f.model->m_shared->m_fileNameWithoutPath : f.model->m_shared->m_fileName;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(f.model);

                if (ImGui::Selectable(name, f.model == g_selected, ImGuiSelectableFlags_SpanAllColumns)) {
                    g_selected = f.model;
                }

                ImGui::PopID();
                ImGui::TableNextColumn(); ImGui::Text("%.1f", f.distance);
                ImGui::TableNextColumn(); ImGui::Text("%u", unsigned(d.bodies.size()));
                ImGui::TableNextColumn(); ImGui::Text("%u", unsigned(d.joints.size()));
                ImGui::TableNextColumn();
                const float gap = f.worstGap * 100.0f / 1.0936f;
                if (gap > 1.0f) ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "%.1f", gap); else ImGui::Text("%.1f", gap);
            }

            ImGui::EndTable();
        }

        if (g_selected) {
            ImGui::SeparatorText("Selected");
            M2Physics::Stats stats;

            if (M2Physics::StatsOf(g_selected, stats)) {
                if (stats.outOfRange) ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "out of range: not simulated, the bones animated");
                ImGui::TextDisabled("simulation: %s, %u substeps x %u passes last frame, fastest body %.2f yd/s, %u (re)starts, "
                    "fell asleep %u times", stats.asleep ? "asleep" : "awake", stats.substeps, stats.passes, stats.maxSpeed,
                    stats.resets, stats.sleeps);
                ImGui::TextDisabled("world: %u triangles held (gathered %u times), %u contacts there at rest allowed their depth, "
                    "%u snaps back from a stretched joint", stats.worldTriangles, stats.gathers, stats.forgiven, stats.gapResets);
                ImGui::TextDisabled("units: %u near its bodies, %u contacts last frame (all units gathered: %u)", stats.unitsNear,
                    stats.unitHits, unsigned(M2Physics::Units().size()));
                ImGui::TextDisabled("attachment: %u parent%s%s, %u bodies carried%s, %u simulated but not written back",
                    stats.parents, stats.parents == 1 ? "" : "s", stats.defaultParent ? " (the default: the file names none)" : "",
                    stats.carried, stats.root >= 0 ? " by the root's motion" : "", stats.unwritten);
                if (stats.root >= 0) ImGui::TextDisabled("ragdoll root (0x4000): body %d", stats.root);
                if (stats.unsupportedJoints) {
                    ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%u joints of a kind not simulated yet (prismatic, distance)", stats.unsupportedJoints);
                }
            }

            M2Physics::Controls& c = M2Physics::Control();

            if (ImGui::Button("kick it")) {
                c.kickModel = g_selected;
                ++c.kickCount;
            }

            SXC::Ui::ItemTooltip("Its simulated bodies get a push sideways, a new direction each time.");
            ImGui::SameLine();
            ImGui::SetNextItemWidth(120.0f);
            ImGui::SliderFloat("kick (yd/s)", &c.kickSpeed, 0.1f, 10.0f, "%.1f");
            DrawDetails(g_selected);
        }
    }
}
