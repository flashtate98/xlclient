#pragma once

#include <cstdint>
#include <string>

class CM2Model;
struct sxc_conditions_api;

namespace SXC::Data {
    class Table;
}

// Values from the world (kb: world-conditions, particle-editor): curves. A curve reads one input (the wind at a spot,
// the time of day, the weather where it falls, the liquid a thing is in, the mod's temperatures and moisture) and
// turns it into a factor by its keys - input -> factor, and how to get to the next key (linear, ease, step). Before the
// first key and after the last it holds the end value; the time of day and the season wrap. Two cdbc tables: Curves
// (name, input, liquid filter) and CurveKeys (one row per key). Rows of other tables reference a curve by id; shared on
// purpose (particles first, lights and sounds later).
//
// The client reads what it knows (wind, time, sky light, weather, interiors, liquids, river flow); the rest comes from
// one provider, a mod, through sxc.conditions (SXC/Api/sxc_conditions.h) - neutral values without one.
namespace SXC::Curves {
    // What a curve reads. The ids are stored in the table: never renumber, only append.
    enum Input : uint32_t {
        InputWind = 1,          // the wind's strength at the spot (0..1, more in storms)
        InputGust = 2,          // the gust at the spot (0..1)
        InputTimeOfDay = 3,     // hours, 0..24, on the sky's clock (as the sky shows it here)
        InputSkyLight = 4,      // the world light's brightness, 0..1 (the light bands' diffuse plus ambient)
        InputWeather = 5,       // any weather's intensity where it falls, 0..1 (after the engine's dead zone, x open sky)
        InputRain = 6,          // the same, only while it rains
        InputSnow = 7,
        InputSand = 8,
        // 2026-12-05
        InputOpenSky = 9,           // 0 roofed (interiors, under roofs) .. 1 open sky
        InputAirTemperature = 10,   // degC
        InputGroundTemperature = 11,
        InputGroundMoisture = 12,   // 0..1
        InputHumidity = 13,         // 0..1
        InputFogginess = 14,        // 0..1
        InputSnowDepth = 15,        // yd
        InputSeason = 16,           // months since 1 January, 0..12 (wraps), shifted by the place's seasons
        InputDaylight = 17,         // 0..1
        InputBurn = 18,             // 0..1
        InputFrost = 19,            // 0..1
        InputLiquidDepth = 20,      // yd below the surface of a liquid passing the curve's filter, 0 above or none
        InputFlowSpeed = 21,        // the river's flow, yd/s, in the water or at its surface
        InputCount
    };

    // The curve's liquid filter (Curves.Liquid; stored: append only). 0 is the default: all water.
    enum Liquid : uint32_t {
        LiquidAllWater = 0,     // fresh and salt water (and slime, which behaves like water)
        LiquidAny = 1,
        LiquidFresh = 2,
        LiquidSalt = 3,
        LiquidMagma = 4,
        LiquidSlime = 5,
    };

    enum Ease : uint32_t {
        EaseLinear = 0,
        EaseSmooth = 1,
        EaseStep = 2,           // holds this key's factor until the next key
    };

    struct InputInfo {
        uint32_t id;
        const char* name;
        float minimum, maximum;     // the input's usual range (the editors' graph)
        bool wraps;                 // the time of day, the season
        bool local;                 // differs by spot: read where the thing is
        const char* tooltip;
        const char* unit;           // "", "degC", "yd", "h", ...
        const char* group;          // for the editors' list
        bool liquid;                // takes the liquid filter
    };
    const InputInfo* InputOf(uint32_t id);
    const InputInfo* InputList(uint32_t& count);

    // Where an input is read: a world spot and the model there (its interior and liquid, SXC/Conditions/Place); a null
    // model is asked about at the spot.
    struct Spot {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        const CM2Model* model = nullptr;
    };

    // SXC::Startup: registers the tables.
    void Register();
    Data::Table* CurveTable();
    Data::Table* KeyTable();

    // The input now at a spot; `liquid` is the filter for the liquid inputs.
    float Read(uint32_t input, const Spot& spot, uint32_t liquid = LiquidAllWater);

    // Curve `id`'s factor at a spot; 1 for a missing curve or one without keys. `input` (may be null) receives what it
    // read.
    float Factor(uint32_t id, const Spot& spot, float* input = nullptr);

    // The curve's name ("#id" when it has none, "" for a missing row).
    std::string NameOf(uint32_t id);

    // Whether a mod answers the provider's inputs (the editors grey them out otherwise).
    bool HasProvider();

    // sxc.conditions.
    const sxc_conditions_api* Api();
}
