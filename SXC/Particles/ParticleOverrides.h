#pragma once

#include <cstdint>
#include <string>

class C44Matrix;
class CM2Model;
class CParticleEmitter2;
class M2Particle;

namespace SXC::Data {
    class Table;
}

// The particle editor's lines (kb: particle-editor) and their application each frame.
//
// Per property ("field") of an emitter there are four single values - base (=), flat (x), min, max - each set at most
// once by the emitter's role and once by the emitter itself (the emitter's wins), and any number of curve lines (x a
// curve, SXC/Conditions/Curves), which multiply. Applied = clamp(base x flat x curves, min, max); without a base, the
// model's own value. A model without lines is untouched; deleting a line restores the model's own value.
//
// Tables: ParticleOverrides (the lines: an emitter's by model + emitter, or a role's by Role), ParticleRoles (named
// lists of lines), ParticleEmitterRoles (which emitter has which role).
namespace SXC::ParticleOverrides {
    // The settings a line can change. The ids are stored in the table: never renumber, only append.
    enum Field : uint32_t {
        FieldOff = 1,               // how much the emitter is off, 0..1 (1 = emits nothing; between: thinned out)
        FieldGravity = 2,           // yd/s2 straight down in the world (a base); factors alone scale the model's gravity
        FieldGravityVector = 3,     // a gravity vector in the world's axes (a base); factors scale its length
        FieldDynamicWind = 4,       // "as retail": our wind as an acceleration (retail's dynamic-wind flag's stand-in), x the value
        FieldEmissionRate = 5,      // particles per second
        FieldEmissionRateVariation = 6,
        FieldLife = 7,              // seconds
        FieldLifeVariation = 8,
        FieldSpeed = 9,             // yd/s at birth
        FieldSpeedVariation = 10,   // x speed, either way
        FieldDrag = 11,             // per second
        FieldAirWind = 12,          // drag towards the wind's velocity: value 0 x the wind, value 1 the air drag (0: the drag's)
        FieldCurrent = 13,          // drag towards the river's flow while the emitter is in the water or at its surface: value 0
                                    // x the flow, value 1 the water drag (0: the drag's)
        FieldArea = 14,             // where particles start: width, length (a sphere's inner and outer radius, a spline's start
                                    // and end along it, 0..1); factors scale both
        FieldSpread = 15,           // latitude, longitude in degrees (the editor's; radians in the emitter); factors scale both
        FieldZSource = 16,          // particles fly away from a point this far below the emitter (0: along its direction)
        FieldSpin = 17,             // degrees per second, and its variation either way; factors scale both
        FieldInitialSpin = 18,      // degrees at birth, and its variation either way; factors scale both
        FieldSize = 19,             // x the size over the particle's life (the model's track)
        FieldSizeVariation = 20,    // x, y: x the size, either way, per particle
        FieldTailLength = 21,       // a tail particle's length, x its speed
        FieldColour = 22,           // x the colour over the particle's life: r, g, b; factors scale all three
        FieldOpacity = 23,          // x the alpha over the particle's life
        FieldCount
    };

    // What a line is. Stored: never renumber. Rows from before kinds existed read 0, a base - as they were.
    enum Kind : uint32_t {
        KindBase = 0,
        KindFlat = 1,
        KindMin = 2,
        KindMax = 3,
        KindCurve = 4,
    };

    struct FieldInfo {
        uint32_t id;
        const char* name;
        uint32_t values;            // how many of the four values a base reads (0: none)
        float minimum, maximum;     // the editor's slider range
        const char* tooltip;
    };
    // Null for an unknown id.
    const FieldInfo* InfoOf(uint32_t id);
    const FieldInfo* FieldList(uint32_t& count);
    const char* KindName(uint32_t kind);   // "=", "x", "min", "max", "curve"

    // The ParticleOverrides columns.
    enum Column { ColumnModel, ColumnEmitter, ColumnField, ColumnKey, ColumnValue, ColumnBinding, ColumnFlags, ColumnKind, ColumnCurve, ColumnRole, ColumnCount };
    int IndexOf(Column column);
    constexpr uint32_t kFlagDisabled = 0x1;

    // SXC::Startup: registers the tables and the setting.
    void Register();
    Data::Table* Table();
    Data::Table* RoleTable();
    Data::Table* AssignmentTable();
    // Whether lines are applied at all (the setting; off: every emitter as its model has it).
    bool Enabled();

    // The key a model's rows carry: its path in lower case with '\', .mdx as .m2.
    std::string ModelKey(const char* fileName);

    // The role emitter `emitter` of the model `key` has (0: none).
    uint32_t RoleOf(const std::string& key, uint32_t emitter);
    // The role's name ("#id" without one, "" for a missing row).
    std::string RoleName(uint32_t role);

    // The model's own value of a field (what applies without lines): the emitter's saved value once lines touched it,
    // its current one otherwise. A field's first value; gravity as its strength.
    float OwnValue(const CParticleEmitter2* emitter, uint32_t field);

    // Every value of a field (up to 4, the editor's units: degrees for angles) for emitter `index` of `model`: the model's
    // own (what applies without lines; an animated track's value this frame), and what applies now. For the fields from
    // Emission area on; the older ones fill out[0] from OwnValue and leave `now` to the caller (out[] zero).
    void OwnValues(const CM2Model* model, uint32_t index, uint32_t field, float out[4]);
    void NowValues(const CM2Model* model, uint32_t index, uint32_t field, float out[4]);

    // CM2Model::AnimateParticleST, after the tracks set the emitter's values and before Update: this frame's lines on
    // emitter `index`, and the model's own values back for the fields that lost theirs. `transform`: the emitter's in
    // the world (where its curves read the wind).
    void Apply(const CM2Model* model, uint32_t index, const M2Particle& data, CParticleEmitter2* emitter, const C44Matrix& transform);
}
