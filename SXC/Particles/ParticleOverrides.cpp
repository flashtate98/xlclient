#include "SXC/Particles/ParticleOverrides.h"

#include <cctype>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "SXC/Conditions/Curves.h"
#include "SXC/Conditions/Place.h"
#include "SXC/Data/Data.h"
#include "SXC/Settings/Settings.h"
#include "SXC/Water/Flow.h"

namespace {
    using namespace SXC::ParticleOverrides;

    constexpr float kCurrentAbove = 1.0f;   // yd above the surface an emitter still counts as at it (the current carries it)

    constexpr FieldInfo kFields[] = {
        { FieldOff, "Off", 1, 0.0f, 1.0f, "How much the emitter is off: 1 emits nothing (its live particles finish), between thins it "
                                          "out. Set = 1 and multiply by a step curve for \"only at night\", or by a smooth one to "
                                          "fade a flame in and out." },
        { FieldGravity, "Gravity", 1, -20.0f, 20.0f, "yd/s2 straight down in the world (negative: up), whatever the emitter's bone "
                                                     "does. As a base it replaces the model's gravity, a retail sideways one too - "
                                                     "the falling leaves' fix. Factors without a base scale the model's own gravity." },
        { FieldGravityVector, "Gravity vector", 3, -20.0f, 20.0f, "Gravity as a vector in the world's axes (x, y, z; z up), its length "
                                                                   "the strength; factors scale the length." },
        { FieldDynamicWind, "Dynamic wind (as retail)", 1, 0.0f, 20.0f, "Our wind pushes the particles as an acceleration - our stand-in "
                                                                         "for retail's dynamic-wind flag, as retail models with the flag "
                                                                         "get it - x this. The model's drag holds them back, so most "
                                                                         "drift only a little. Any emitter, retail or old; factors "
                                                                         "without a base scale a retail emitter's own." },
        { FieldEmissionRate, "Emission rate", 1, 0.0f, 200.0f, "Particles per second, in place of the model's (animated) rate." },
        { FieldEmissionRateVariation, "Emission rate variation", 1, 0.0f, 100.0f, "Per second, either way." },
        { FieldLife, "Life", 1, 0.0f, 30.0f, "Seconds a particle lives." },
        { FieldLifeVariation, "Life variation", 1, 0.0f, 15.0f, "Seconds, either way." },
        { FieldSpeed, "Speed", 1, -20.0f, 20.0f, "yd/s at birth." },
        { FieldSpeedVariation, "Speed variation", 1, 0.0f, 2.0f, "x the speed, either way." },
        { FieldDrag, "Drag", 1, 0.0f, 10.0f, "Per second: how fast a particle loses its speed." },
        { FieldAirWind, "Dynamic wind (air)", 2, 0.0f, 10.0f, "Ours: the particles are carried by the air - their drag pulls them towards "
                                                               "the wind's speed instead of towards rest, so they end up drifting with the "
                                                               "wind, the drag deciding how soon (smoke at once, leaves after a moment). "
                                                               "First: x the wind's speed (1 = as it blows; factors scale it). Second: the "
                                                               "air drag per second, 0 = the emitter's own drag (1 if it has none); higher "
                                                               "= lighter. Wins over Dynamic wind (as retail)." },
        { FieldCurrent, "Current (water)", 2, 0.0f, 10.0f, "Ours: while the emitter is in the water or at its surface, the particles "
                                                           "are carried by the river - their drag pulls them towards the flow's speed "
                                                           "(authored rivers only; still water carries nothing). First: x the flow "
                                                           "(1 = as it flows; factors scale it). Second: the water drag per second, 0 "
                                                           "= the emitter's own drag (1 if it has none). Adds to the air wind." },
        { FieldArea, "Emission area", 2, 0.0f, 20.0f, "Where particles start: width and length in yd (a plane). A sphere emitter reads "
                                                      "them as its inner and outer radius, a spline as where along it to start and end "
                                                      "(0..1). Factors scale both: x0.5 halves the area." },
        { FieldSpread, "Spread", 2, 0.0f, 180.0f, "Degrees: how far from the emitter's direction particles may fly (latitude: 0 a "
                                                  "straight jet, 90 a half sphere, 180 all round) and the longitude (around it). "
                                                  "Factors scale both." },
        { FieldZSource, "Z source", 1, 0.0f, 10.0f, "yd: particles fly away from a point this far below the emitter instead of along "
                                                    "its direction - a fountain's burst. 0 = off." },
        { FieldSpin, "Spin", 2, -720.0f, 720.0f, "Degrees per second a particle turns, and its variation either way. Factors scale both." },
        { FieldInitialSpin, "Initial spin", 2, -180.0f, 180.0f, "Degrees a particle is turned at birth, and its variation either way "
                                                                "(180: any angle). Factors scale both." },
        { FieldSize, "Size", 1, 0.0f, 10.0f, "x the size over the particle's life (the model's track keeps its shape: grow, shrink). "
                                             "A curve on it: smoke puffing bigger in the wind, embers smaller in the rain." },
        { FieldSizeVariation, "Size variation", 2, 0.0f, 2.0f, "x the size per particle, either way (0 = all alike). First: the "
                                                               "width, and the height too; second: the height on its own, "
                                                               "used only by emitters flagged 0x800000." },
        { FieldTailLength, "Tail length", 1, 0.0f, 10.0f, "A tail particle's length (x its speed); only emitters drawn with a tail." },
        { FieldColour, "Colour", 3, 0.0f, 4.0f, "x the colour over the particle's life: red, green, blue (1 = the model's; above 1 "
                                                "brightens until the channel is full). Factors scale all three: a curve dims the "
                                                "flame at dawn." },
        { FieldOpacity, "Opacity", 1, 0.0f, 4.0f, "x the alpha over the particle's life (1 = the model's; 0 = invisible). A curve on "
                                                  "it: fog particles thinning with the heat, thickening with moisture." },
    };

    constexpr float kRadians = 3.14159265f / 180.0f;

    SXC::Data::Table* s_table;
    SXC::Data::Table* s_roles;
    SXC::Data::Table* s_assignments;
    int s_columns[ColumnCount];
    int s_roleName, s_assignModel, s_assignEmitter, s_assignRole;

    SXC::Data::Schema MakeSchema() {
        SXC::Data::Schema s("ParticleOverrides", "DBFilesClient\\ParticleOverrides.cdbc");
        s.Description("The particle editor's lines (Models -> Particles, and the web page): per property of an emitter a base (=), "
                      "a flat multiplier, a min and a max - each once for the emitter and once for its role, the emitter's wins - "
                      "and any number of curve lines, which multiply. Applied = clamp(base x flat x curves, min, max). A line "
                      "belongs to an emitter (Model + Emitter) or, with Role set, to that role.");
        s.Id();
        s.Path("Model").Group("Emitter").Tooltip("The model's path (any case, / or \\; .mdx and .m2 alike). Unused on a role's line.");
        s.Uint("Emitter").Group("Emitter").Tooltip("The emitter's index in the model (the editor's #). Unused on a role's line.");
        SXC::Data::Field& field = s.Enum("Field").Group("Line").Tooltip("Which property the line works on.");

        for (const FieldInfo& f : kFields) {
            field.Value(f.id, f.name);
        }

        s.Uint("Key").Group("Line").Tooltip("For properties with lifetime keys (start, middle, end): which; 0 otherwise.");
        s.Vector("Value", 4).Group("Line").Tooltip("The line's value: a number in the first (a vector in the first three for a "
                                                   "gravity vector's base). Unused on a curve line.");
        s.Uint("Binding").Hidden().Tooltip("Unused: the first cut's bindings (2026-12-03), replaced by curve lines.");
        s.Flags("Flags").Group("Line").Bit(kFlagDisabled, "disabled (kept, not applied)");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        s.Enum("Kind").Group("Line").Default(KindBase)
            .Value(KindBase, "= base")
            .Value(KindFlat, "x flat")
            .Value(KindMin, "min")
            .Value(KindMax, "max")
            .Value(KindCurve, "x curve")
            .Tooltip("base: the value to start from (else the model's own). flat: a plain multiplier. min / max: the bounds applied "
                     "last. curve: x the curve's factor (any number of them).");
        s.ForeignKey("Curve", "Curves").Group("Line").Value(0, "none").Tooltip("A curve line's curve.");
        s.ForeignKey("Role", "ParticleRoles").Group("Emitter").Value(0, "none (the emitter's own)")
            .Tooltip("Set: the line belongs to this role (every emitter with the role gets it); Model and Emitter are unused.");
        return s;
    }

    SXC::Data::Schema RoleSchema() {
        SXC::Data::Schema s("ParticleRoles", "DBFilesClient\\ParticleRoles.cdbc");
        s.Description("Named lists of particle lines (ParticleOverrides rows with Role set) any emitter can take "
                      "(ParticleEmitterRoles) - a shortcut for the same lines on many emitters.");
        s.Id();
        s.String("Name").Tooltip("\"campfire flame\", \"chimney smoke\".");
        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        return s;
    }

    SXC::Data::Schema AssignmentSchema() {
        SXC::Data::Schema s("ParticleEmitterRoles", "DBFilesClient\\ParticleEmitterRoles.cdbc");
        s.Description("Which emitter has which role (ParticleRoles): it gets the role's lines, its own lines on top.");
        s.Id();
        s.Path("Model").Tooltip("The model's path (any case, / or \\; .mdx and .m2 alike).");
        s.Uint("Emitter").Tooltip("The emitter's index in the model.");
        s.ForeignKey("Role", "ParticleRoles").Tooltip("Its role.");
        return s;
    }

    struct Line {
        uint32_t field, kind, curve;
        float value[4];
    };

    // A field's lines resolved for one emitter.
    struct FieldPlan {
        bool hasBase = false, hasFlat = false, hasMin = false, hasMax = false;
        float base[4] = {}, flat = 1.0f, min = 0.0f, max = 0.0f;
        std::vector<uint32_t> curves;
    };

    struct EmitterPlan {
        uint32_t mask = 0;   // fields with any line
        FieldPlan fields[FieldCount];
    };

    struct Resolved {
        const char* fileName = nullptr;   // CM2Shared::m_fileName when resolved (a freed and reused CM2Shared resolves again)
        uint32_t generation = ~0u;
        std::vector<EmitterPlan> emitters;
    };

    std::mutex s_mutex;
    uint32_t s_generation = ~0u;   // of the three tables together
    std::unordered_map<std::string, std::vector<std::pair<uint32_t, Line>>> s_byModel;   // key -> (emitter, line)
    std::unordered_map<uint32_t, std::vector<Line>> s_byRole;
    std::unordered_map<std::string, std::unordered_map<uint32_t, uint32_t>> s_assigned;  // key -> emitter -> role
    std::unordered_map<const CM2Shared*, Resolved> s_resolved;

    uint32_t Generation() {
        return s_table->Generation() * 31u * 31u + s_roles->Generation() * 31u + s_assignments->Generation();
    }

    // Under s_mutex.
    void Rebuild() {
        if (!s_table || Generation() == s_generation) {
            return;
        }

        s_generation = Generation();
        s_byModel.clear();
        s_byRole.clear();
        s_assigned.clear();

        for (uint32_t i = 0; i < s_table->RowCount(); i++) {
            const SXC::Data::Row row = s_table->At(i);

            if ((row.Uint(s_columns[ColumnFlags]) & kFlagDisabled) || !InfoOf(row.Uint(s_columns[ColumnField]))) {
                continue;
            }

            Line line{ row.Uint(s_columns[ColumnField]), row.Uint(s_columns[ColumnKind]), row.Uint(s_columns[ColumnCurve]), {} };

            if (line.kind > KindCurve || (line.kind == KindCurve && !line.curve)) {
                continue;
            }

            for (uint32_t k = 0; k < 4; k++) {
                line.value[k] = row.Float(s_columns[ColumnValue], k);
            }

            if (const uint32_t role = row.Uint(s_columns[ColumnRole])) {
                s_byRole[role].push_back(line);
                continue;
            }

            const std::string key = ModelKey(row.String(s_columns[ColumnModel]).c_str());

            if (!key.empty()) {
                s_byModel[key].emplace_back(row.Uint(s_columns[ColumnEmitter]), line);
            }
        }

        for (uint32_t i = 0; i < s_assignments->RowCount(); i++) {
            const SXC::Data::Row row = s_assignments->At(i);
            const std::string key = ModelKey(row.String(s_assignModel).c_str());

            if (!key.empty() && row.Uint(s_assignRole)) {
                s_assigned[key][row.Uint(s_assignEmitter)] = row.Uint(s_assignRole);
            }
        }
    }

    void AddLine(EmitterPlan& plan, const Line& line) {
        FieldPlan& f = plan.fields[line.field];
        plan.mask |= 1u << line.field;

        switch (line.kind) {
            case KindBase:
                f.hasBase = true;
                for (int k = 0; k < 4; k++) {
                    f.base[k] = line.value[k];
                }
                break;
            case KindFlat: f.hasFlat = true; f.flat = line.value[0]; break;
            case KindMin: f.hasMin = true; f.min = line.value[0]; break;
            case KindMax: f.hasMax = true; f.max = line.value[0]; break;
            case KindCurve: f.curves.push_back(line.curve); break;
            default: break;
        }
    }

    // Under s_mutex: the model's plans by emitter, cached per CM2Shared. The role's lines first, the emitter's own after
    // them, so its single values replace the role's and its curves add to them.
    const Resolved& ResolvedOf(const CM2Shared* shared) {
        Resolved& r = s_resolved[shared];

        if (r.generation != s_generation || r.fileName != shared->m_fileName) {
            r.generation = s_generation;
            r.fileName = shared->m_fileName;
            r.emitters.clear();
            const std::string key = ModelKey(shared->m_fileName);
            const auto assigned = s_assigned.find(key);
            const auto own = s_byModel.find(key);
            const auto plan = [&r](uint32_t emitter) -> EmitterPlan& {
                if (emitter >= r.emitters.size()) {
                    r.emitters.resize(emitter + 1);
                }

                return r.emitters[emitter];
            };

            if (assigned != s_assigned.end()) {
                for (const auto& [emitter, role] : assigned->second) {
                    const auto lines = s_byRole.find(role);

                    if (lines != s_byRole.end()) {
                        for (const Line& line : lines->second) {
                            AddLine(plan(emitter), line);
                        }
                    }
                }
            }

            if (own != s_byModel.end()) {
                for (const auto& [emitter, line] : own->second) {
                    AddLine(plan(emitter), line);
                }
            }
        }

        return r;
    }

    void Save(CParticleEmitter2* e) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        o.gravity = e->m_params.m_gravity;
        o.life = e->m_params.m_life;
        o.lifeVariation = e->m_params.m_lifeVariation;
        o.speed = e->m_params.m_speed;
        o.variation = e->m_params.m_variation;
        o.rateVariation = e->m_params.m_emissionRateVariation;
        o.drag = e->m_drag;
        o.gravityVector = e->m_sxcRetail.gravityVector;

        for (int k = 0; k < 3; k++) {
            o.gravityDir[k] = e->m_sxcRetail.gravityDir[k];
        }

        o.initialSpin = e->m_params.m_initialSpin;
        o.initialSpinVariation = e->m_params.m_initialSpinVariation;
        o.spin = e->m_params.m_spin;
        o.spinVariation = e->m_params.m_spinVariation;
        o.sizeVariation[0] = e->m_params.m_scaleVariationX;
        o.sizeVariation[1] = e->m_params.m_scaleVariationY;
        o.tailLength = e->m_params.m_tailLength;
        o.saved = true;
    }

    // The emission area, spread and z source come from tracks the model may animate: an animated one is written every frame
    // before the lines (so the emitter holds the model's own value now), a static one only at init (so its own value is
    // the track's single key). Same test as CM2Model::AnimateParticleST.
    bool Animated(const M2Track<float>& track, const CM2Model* model) {
        const uint32_t count = track.m_sequenceTimes.m_count;
        return count > 1 || (count == 1 && track.m_sequenceTimes[0].m_count > model->m_uint90);
    }

    float StaticKey(const M2Track<float>& track) {
        return track.m_sequenceKeys.m_count && track.m_sequenceKeys[0].m_count ? track.m_sequenceKeys[0][0] : 0.0f;
    }

    float Own(const M2Track<float>& track, const CM2Model* model, float now) {
        return Animated(track, model) ? now : StaticKey(track);
    }

    // The emitter's area and spread as its type keeps them.
    void GetArea(const CParticleEmitter2* e, float& width, float& length) {
        switch (e->m_emitterType) {
            case CParticleEmitter2::PET_PLANE_EMITTER: {
                const auto* p = static_cast<const CPlaneParticleEmitter*>(e);
                width = p->m_width;
                length = p->m_height;
                return;
            }
            case CParticleEmitter2::PET_SPHERE_EMITTER: {
                const auto* s = static_cast<const CSphereParticleEmitter*>(e);
                width = s->m_minRadius;
                length = s->m_maxRadius;
                return;
            }
            case CParticleEmitter2::PET_SPLINE_EMITTER: {
                const auto* s = static_cast<const CSplineParticleEmitter*>(e);
                width = s->m_start;
                length = s->m_end;
                return;
            }
            default:
                width = length = 0.0f;
        }
    }

    void GetSpread(const CParticleEmitter2* e, float& latitude, float& longitude) {
        switch (e->m_emitterType) {
            case CParticleEmitter2::PET_PLANE_EMITTER: {
                const auto* p = static_cast<const CPlaneParticleEmitter*>(e);
                latitude = p->m_latitude;
                longitude = p->m_longitude;
                return;
            }
            case CParticleEmitter2::PET_SPHERE_EMITTER: {
                const auto* s = static_cast<const CSphereParticleEmitter*>(e);
                latitude = s->m_latitude;
                longitude = s->m_longitude;
                return;
            }
            case CParticleEmitter2::PET_SPLINE_EMITTER: {
                const auto* s = static_cast<const CSplineParticleEmitter*>(e);
                latitude = s->m_latitude;
                longitude = s->m_longitude;
                return;
            }
            default:
                latitude = longitude = 0.0f;
        }
    }

    // The model's own value of a field's components (`out`, up to 4) in the editor's units (degrees for angles).
    void OwnValues(const CParticleEmitter2* e, const CM2Model* model, const M2Particle& data, uint32_t field, float out[4]) {
        const CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        const bool saved = o.saved;
        out[0] = out[1] = out[2] = out[3] = 0.0f;

        switch (field) {
            case FieldArea: {
                float w, l;
                GetArea(e, w, l);
                out[0] = Own(data.m_widthTrack, model, w);
                out[1] = Own(data.m_lengthTrack, model, l);
                break;
            }
            case FieldSpread: {
                float lat, lon;
                GetSpread(e, lat, lon);
                out[0] = Own(data.m_latitudeTrack, model, lat) / kRadians;
                out[1] = Own(data.m_longitudeTrack, model, lon) / kRadians;
                break;
            }
            case FieldZSource: {
                // FlashWOW (native M2 reading): with an EXP2 record its zSource is the emitter's (the track holds retail's
                // placeholder, 255; CM2Model::InitializeLoaded).
                const size_t index = static_cast<size_t>(&data - model->m_shared->m_data->m_particles.Data());
                const auto& extras = model->m_shared->m_sxcParticles;
                out[0] = index < extras.size() && extras[index].exp2 ? extras[index].zSource : Own(data.m_zsourceTrack, model, e->m_params.m_zsource);
                break;
            }
            case FieldSpin:
                out[0] = (saved ? o.spin : e->m_params.m_spin) / kRadians;
                out[1] = (saved ? o.spinVariation : e->m_params.m_spinVariation) / kRadians;
                break;
            case FieldInitialSpin:
                out[0] = (saved ? o.initialSpin : e->m_params.m_initialSpin) / kRadians;
                out[1] = (saved ? o.initialSpinVariation : e->m_params.m_initialSpinVariation) / kRadians;
                break;
            case FieldSize: out[0] = 1.0f; break;
            case FieldSizeVariation:
                out[0] = saved ? o.sizeVariation[0] : e->m_params.m_scaleVariationX;
                out[1] = saved ? o.sizeVariation[1] : e->m_params.m_scaleVariationY;
                break;
            case FieldTailLength: out[0] = saved ? o.tailLength : e->m_params.m_tailLength; break;
            case FieldColour: out[0] = out[1] = out[2] = 1.0f; break;
            case FieldOpacity: out[0] = 1.0f; break;
            default: break;
        }
    }

    // Writes a field's components (editor units) into the emitter.
    void Write(CParticleEmitter2* e, uint32_t field, const float v[4]) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;

        switch (field) {
            case FieldArea: e->SetWidth(v[0]); e->SetHeight(v[1]); break;
            case FieldSpread: e->SetLatitude(v[0] * kRadians); e->SetLongitude(v[1] * kRadians); break;
            case FieldZSource: e->SetZsource(v[0]); break;
            case FieldSpin: e->m_params.m_spin = v[0] * kRadians; e->m_params.m_spinVariation = v[1] * kRadians; break;
            case FieldInitialSpin: e->m_params.m_initialSpin = v[0] * kRadians; e->m_params.m_initialSpinVariation = v[1] * kRadians; break;
            case FieldSize: o.size = v[0] < 0.0f ? 0.0f : v[0]; break;
            case FieldSizeVariation: e->m_params.m_scaleVariationX = v[0]; e->m_params.m_scaleVariationY = v[1]; break;
            case FieldTailLength: e->m_params.m_tailLength = v[0]; break;
            case FieldColour:
                for (int k = 0; k < 3; k++) {
                    o.colour[k] = v[k] < 0.0f ? 0.0f : v[k];
                }
                break;
            case FieldOpacity: o.opacity = v[0] < 0.0f ? 0.0f : v[0]; break;
            default: break;
        }
    }

    bool IsComponentField(uint32_t field) {
        return field >= FieldArea && field <= FieldOpacity;
    }

    // The model's own gravity back: strength and direction (a retail sideways one too).
    void OwnGravity(CParticleEmitter2* e) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        o.worldGravity = false;
        e->m_params.m_gravity = o.gravity;
        e->m_sxcRetail.gravityVector = o.gravityVector;

        for (int k = 0; k < 3; k++) {
            e->m_sxcRetail.gravityDir[k] = o.gravityDir[k];
        }
    }

    // The model's own value back for a field that lost its lines (the emission rate needs nothing: the model sets it every
    // frame).
    void Restore(CParticleEmitter2* e, const CM2Model* model, const M2Particle& data, uint32_t field) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;

        if (IsComponentField(field)) {
            float own[4];
            OwnValues(e, model, data, field, own);
            Write(e, field, own);
            return;
        }

        switch (field) {
            case FieldGravity:
            case FieldGravityVector:
                OwnGravity(e);
                break;
            case FieldDynamicWind:
            case FieldAirWind:
                if (field == FieldDynamicWind) {
                    o.wind = false;
                    o.windScale = 1.0f;
                } else {
                    o.airWind = false;
                    o.airScale = 1.0f;
                    o.airDrag = 0.0f;
                }

                e->m_windVectorX = data.m_windVector.x;
                e->m_windVectorY = data.m_windVector.y;
                e->m_windVectorZ = data.m_windVector.z;
                e->m_windTime = data.m_windTime;
                break;
            case FieldCurrent:
                o.current = false;
                o.currentScale = 1.0f;
                o.currentDrag = 0.0f;
                o.flow[0] = o.flow[1] = o.flow[2] = 0.0f;
                break;
            case FieldEmissionRateVariation: e->m_params.m_emissionRateVariation = o.rateVariation; break;
            case FieldLife: e->m_params.m_life = o.life; break;
            case FieldLifeVariation: e->m_params.m_lifeVariation = o.lifeVariation; break;
            case FieldSpeed: e->m_params.m_speed = o.speed; break;
            case FieldSpeedVariation: e->m_params.m_variation = o.variation; break;
            case FieldDrag: e->m_drag = o.drag; break;
            default: break;
        }
    }

    float Clamp(const FieldPlan& f, float v) {
        if (f.hasMin && v < f.min) {
            v = f.min;
        }

        if (f.hasMax && v > f.max) {
            v = f.max;
        }

        return v;
    }

    // Applies one field; false when nothing applies (a field whose lines need a base it hasn't got), so its own value is
    // restored.
    bool Set(CParticleEmitter2* e, const CM2Model* model, const M2Particle& data, uint32_t field, const FieldPlan& f, float factor) {
        CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        const auto value = [&](float own) { return Clamp(f, (f.hasBase ? f.base[0] : own) * factor); };

        // The newer fields: each component = clamp((base or own) x factor), the factor on all of them.
        if (IsComponentField(field)) {
            const FieldInfo* info = InfoOf(field);
            float own[4], v[4];
            OwnValues(e, model, data, field, own);

            for (uint32_t k = 0; k < 4; k++) {
                v[k] = k < info->values ? Clamp(f, (f.hasBase ? f.base[k] : own[k]) * factor) : own[k];
            }

            Write(e, field, v);
            return true;
        }

        switch (field) {
            case FieldOff: {
                float t = Clamp(f, (f.hasBase ? f.base[0] : 0.0f) * factor);
                t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
                e->SetEmissionRate(e->m_params.m_emissionRate * (1.0f - t));
                return true;
            }
            // Gravity in the world's axes: CParticleEmitter2::Update turns the direction into the particles' space.
            case FieldGravity:
                if (f.hasBase) {
                    o.worldGravity = true;
                    o.worldGravityDir[0] = 0.0f;
                    o.worldGravityDir[1] = 0.0f;
                    o.worldGravityDir[2] = -1.0f;
                    e->m_params.m_gravity = Clamp(f, f.base[0] * factor);
                } else {
                    OwnGravity(e);
                    e->m_params.m_gravity = Clamp(f, o.gravity * factor);
                }

                return true;
            case FieldGravityVector: {
                if (!f.hasBase) {
                    OwnGravity(e);
                    e->m_params.m_gravity = Clamp(f, o.gravity * factor);
                    return true;
                }

                const float length = std::sqrt(f.base[0] * f.base[0] + f.base[1] * f.base[1] + f.base[2] * f.base[2]);
                o.worldGravity = true;

                for (int k = 0; k < 3; k++) {
                    o.worldGravityDir[k] = length > 1e-6f ? f.base[k] / length : (k == 2 ? -1.0f : 0.0f);
                }

                e->m_params.m_gravity = Clamp(f, length * factor);
                return true;
            }
            case FieldDynamicWind: {
                const bool retailWind = e->m_sxcRetail.retail && (e->m_sxcRetail.flags & 0x80000000u);

                if (!f.hasBase && !retailWind) {
                    return false;
                }

                o.wind = true;
                o.windScale = value(1.0f);
                return true;
            }
            case FieldEmissionRate: e->SetEmissionRate(value(e->m_params.m_emissionRate)); return true;
            case FieldEmissionRateVariation: e->m_params.m_emissionRateVariation = value(o.rateVariation); return true;
            case FieldLife: e->m_params.m_life = value(o.life); return true;
            case FieldLifeVariation: e->m_params.m_lifeVariation = value(o.lifeVariation); return true;
            case FieldSpeed: e->m_params.m_speed = value(o.speed); return true;
            case FieldSpeedVariation: e->m_params.m_variation = value(o.variation); return true;
            case FieldDrag: e->m_drag = value(o.drag); return true;
            case FieldAirWind:
                if (!f.hasBase) {
                    return false;
                }

                o.airWind = true;
                o.airScale = Clamp(f, f.base[0] * factor);
                o.airDrag = f.base[1];
                return true;
            case FieldCurrent:
                if (!f.hasBase) {
                    return false;
                }

                o.current = true;
                o.currentScale = Clamp(f, f.base[0] * factor);
                o.currentDrag = f.base[1];
                return true;   // the flow itself: Apply, where the emitter's place is known
            default:
                return false;
        }
    }
}

namespace SXC::ParticleOverrides {
    const FieldInfo* InfoOf(uint32_t id) {
        for (const FieldInfo& f : kFields) {
            if (f.id == id) {
                return &f;
            }
        }

        return nullptr;
    }

    const FieldInfo* FieldList(uint32_t& count) {
        count = static_cast<uint32_t>(sizeof(kFields) / sizeof(kFields[0]));
        return kFields;
    }

    const char* KindName(uint32_t kind) {
        switch (kind) {
            case KindBase: return "=";
            case KindFlat: return "x";
            case KindMin: return "min";
            case KindMax: return "max";
            case KindCurve: return "x curve";
            default: return "?";
        }
    }

    int IndexOf(Column column) {
        return s_columns[column];
    }

    Data::Table* Table() {
        return s_table;
    }

    Data::Table* RoleTable() {
        return s_roles;
    }

    Data::Table* AssignmentTable() {
        return s_assignments;
    }

    bool Enabled() {
        static Settings::Bool s_setting("Particles", "Overrides", true, "Apply ParticleOverrides",
                                        "The particle editor's lines over the models' own; off: every emitter as its model has it.");
        return s_setting.Get();
    }

    void Register() {
        Enabled();

        if (s_table) {
            return;
        }

        s_table = Data::Register(MakeSchema());
        s_roles = Data::Register(RoleSchema());
        s_assignments = Data::Register(AssignmentSchema());
        const Data::Schema& schema = s_table->GetSchema();
        const char* names[ColumnCount] = { "Model", "Emitter", "Field", "Key", "Value", "Binding", "Flags", "Kind", "Curve", "Role" };

        for (int i = 0; i < ColumnCount; i++) {
            s_columns[i] = schema.IndexOf(names[i]);
        }

        s_roleName = s_roles->GetSchema().IndexOf("Name");
        s_assignModel = s_assignments->GetSchema().IndexOf("Model");
        s_assignEmitter = s_assignments->GetSchema().IndexOf("Emitter");
        s_assignRole = s_assignments->GetSchema().IndexOf("Role");
    }

    std::string ModelKey(const char* fileName) {
        std::string key = fileName ? fileName : "";

        for (char& c : key) {
            c = c == '/' ? '\\' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }

        if (key.size() > 4 && key.compare(key.size() - 4, 4, ".mdx") == 0) {
            key.replace(key.size() - 4, 4, ".m2");
        }

        return key;
    }

    uint32_t RoleOf(const std::string& key, uint32_t emitter) {
        if (!s_assignments) {
            return 0;
        }

        for (uint32_t i = 0; i < s_assignments->RowCount(); i++) {
            const Data::Row row = s_assignments->At(i);

            if (row.Uint(s_assignEmitter) == emitter && ModelKey(row.String(s_assignModel).c_str()) == key) {
                return row.Uint(s_assignRole);
            }
        }

        return 0;
    }

    std::string RoleName(uint32_t role) {
        if (!s_roles || !role) {
            return std::string();
        }

        const Data::Row row = s_roles->Find(role);

        if (!row) {
            return std::string();
        }

        const std::string& name = row.String(s_roleName);
        return name.empty() ? "#" + std::to_string(role) : name;
    }

    float OwnValue(const CParticleEmitter2* e, uint32_t field) {
        const CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;
        const bool saved = o.saved;

        switch (field) {
            case FieldOff: return 0.0f;
            case FieldGravity:
            case FieldGravityVector: return saved ? o.gravity : e->m_params.m_gravity;
            case FieldDynamicWind: return (e->m_sxcRetail.retail && (e->m_sxcRetail.flags & 0x80000000u)) ? 1.0f : 0.0f;
            case FieldEmissionRate: return e->m_params.m_emissionRate;   // this frame's, after lines: the model's own isn't kept
            case FieldEmissionRateVariation: return saved ? o.rateVariation : e->m_params.m_emissionRateVariation;
            case FieldLife: return saved ? o.life : e->m_params.m_life;
            case FieldLifeVariation: return saved ? o.lifeVariation : e->m_params.m_lifeVariation;
            case FieldSpeed: return saved ? o.speed : e->m_params.m_speed;
            case FieldSpeedVariation: return saved ? o.variation : e->m_params.m_variation;
            case FieldDrag: return saved ? o.drag : e->m_drag;
            case FieldAirWind: return 0.0f;
            default: return 0.0f;
        }
    }

    void OwnValues(const CM2Model* model, uint32_t index, uint32_t field, float out[4]) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        const CParticleEmitter2* e = model && index < model->m_shared->m_data->m_particles.m_count ? model->m_particleEmitters[index] : nullptr;

        if (!e) {
            return;
        }

        if (IsComponentField(field)) {
            ::OwnValues(e, model, model->m_shared->m_data->m_particles[index], field, out);
        } else {
            out[0] = OwnValue(e, field);
        }
    }

    void NowValues(const CM2Model* model, uint32_t index, uint32_t field, float out[4]) {
        out[0] = out[1] = out[2] = out[3] = 0.0f;
        const CParticleEmitter2* e = model && index < model->m_shared->m_data->m_particles.m_count ? model->m_particleEmitters[index] : nullptr;

        if (!e) {
            return;
        }

        const CParticleEmitter2::SxcOverride& o = e->m_sxcOverride;

        switch (field) {
            case FieldArea: GetArea(e, out[0], out[1]); break;
            case FieldSpread: GetSpread(e, out[0], out[1]); out[0] /= kRadians; out[1] /= kRadians; break;
            case FieldZSource: out[0] = e->m_params.m_zsource; break;
            case FieldSpin: out[0] = e->m_params.m_spin / kRadians; out[1] = e->m_params.m_spinVariation / kRadians; break;
            case FieldInitialSpin: out[0] = e->m_params.m_initialSpin / kRadians; out[1] = e->m_params.m_initialSpinVariation / kRadians; break;
            case FieldSize: out[0] = o.size; break;
            case FieldSizeVariation: out[0] = e->m_params.m_scaleVariationX; out[1] = e->m_params.m_scaleVariationY; break;
            case FieldTailLength: out[0] = e->m_params.m_tailLength; break;
            case FieldColour: out[0] = o.colour[0]; out[1] = o.colour[1]; out[2] = o.colour[2]; break;
            case FieldOpacity: out[0] = o.opacity; break;
            default: break;
        }
    }

    void Apply(const CM2Model* model, uint32_t index, const M2Particle& data, CParticleEmitter2* emitter, const C44Matrix& transform) {
        if (!emitter || !model->m_shared) {
            return;
        }

        CParticleEmitter2::SxcOverride& o = emitter->m_sxcOverride;

        if (s_table && Enabled()) {
            std::lock_guard<std::mutex> lock(s_mutex);
            Rebuild();
            const Resolved& r = ResolvedOf(model->m_shared);
            const EmitterPlan* plan = index < r.emitters.size() && r.emitters[index].mask ? &r.emitters[index] : nullptr;

            if (plan) {
                if (!o.saved) {
                    Save(emitter);
                }

                uint32_t applied = 0;
                Curves::Spot spot;
                spot.x = transform.d0;
                spot.y = transform.d1;
                spot.z = transform.d2;
                spot.model = model;

                // "Off" last: it thins out whatever rate the other fields left.
                for (int pass = 0; pass < 2; pass++) {
                    for (uint32_t field = 1; field < FieldCount; field++) {
                        if (!(plan->mask & (1u << field)) || (field == FieldOff) != (pass == 1)) {
                            continue;
                        }

                        const FieldPlan& f = plan->fields[field];
                        float factor = f.hasFlat ? f.flat : 1.0f;

                        for (const uint32_t curve : f.curves) {
                            factor *= Curves::Factor(curve, spot);
                        }

                        if (Set(emitter, model, data, field, f, factor)) {
                            applied |= 1u << field;
                        }
                    }
                }

                for (uint32_t field = 1; field < FieldCount; field++) {
                    if ((o.applied & ~applied) & (1u << field)) {
                        Restore(emitter, model, data, field);
                    }
                }

                // The current: the river's flow (world axes) where the emitter is in the water or at its surface;
                // CParticleEmitter2::Update turns it into the particles' space.
                if (applied & (1u << FieldCurrent)) {
                    const Conditions::Place& place = Conditions::PlaceOf(model, C3Vector(spot.x, spot.y, spot.z));
                    float fx = 0.0f, fy = 0.0f, weight = 0.0f;
                    const bool wet = place.liquid && !place.underwaterMap && spot.z <= place.surface + kCurrentAbove;

                    if (wet && SXC::Water::FlowAt(spot.x, spot.y, fx, fy, weight)) {
                        o.flow[0] = fx * o.currentScale;
                        o.flow[1] = fy * o.currentScale;
                    } else {
                        o.flow[0] = o.flow[1] = 0.0f;
                    }

                    o.flow[2] = 0.0f;
                }

                o.applied = applied;
                return;
            }
        }

        if (o.applied) {
            for (uint32_t field = 1; field < FieldCount; field++) {
                if (o.applied & (1u << field)) {
                    Restore(emitter, model, data, field);
                }
            }

            o.applied = 0;
        }
    }
}
