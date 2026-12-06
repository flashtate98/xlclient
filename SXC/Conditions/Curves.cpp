#include "SXC/Conditions/Curves.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Tempest/C3Vector.h"
#include "SXC/Api/sxc_conditions.h"
#include "SXC/Conditions/Place.h"
#include "SXC/Data/Data.h"
#include "SXC/Grass/Grass.h"
#include "SXC/Water/Flow.h"
#include "SXC/Web/Web.h"
#include "WoW/Source/WorldClient/DayNight__DNInfo.h"
#include "WoW/Source/WorldClient/MapWeather.h"
#include "WoW/Source/WorldClient/World.h"

namespace {
    using namespace SXC::Curves;

    constexpr float kWeatherKnee = 0.25f;   // the engine's dead zone (SXC/World)
    constexpr float kFlowAbove = 1.0f;      // yd above the surface the flow still counts (a splash, foam)

    constexpr const char* kWorld = "World";
    constexpr const char* kWeatherGroup = "Weather";
    constexpr const char* kGround = "Ground";
    constexpr const char* kWater = "Water";
    constexpr const char* kTime = "Time";

    constexpr InputInfo kInputs[] = {
        { InputWind, "Wind", 0.0f, 2.0f, false, true, "The wind's strength where the thing is: 0 calm, 1 a strong wind, more in "
                                                      "storms (our wind, sheltered under roofs and in lees). 0 where the mod sends "
                                                      "no wind.", "", kWeatherGroup, false },
        { InputGust, "Gust", 0.0f, 1.0f, false, true, "The gust passing where the thing is, 0..1.", "", kWeatherGroup, false },
        { InputTimeOfDay, "Time of day", 0.0f, 24.0f, true, false, "Hours, 0..24, on the sky's clock - the time the sky shows here "
                                                                   "(pinned or shifted per place). Wraps: after the last key the "
                                                                   "curve runs on to the first.", "h", kTime, false },
        { InputSkyLight, "Sky light", 0.0f, 1.0f, false, false, "How bright the world light is, 0..1 (the light bands' diffuse and "
                                                                "ambient): follows the zone's light, so a dark zone counts as night "
                                                                "by day too.", "", kTime, false },
        { InputWeather, "Weather", 0.0f, 1.0f, false, true, "Any weather's intensity where it falls, 0..1 (0 below the engine's dead "
                                                            "zone): x open sky, so none indoors or under a roof.", "", kWeatherGroup, false },
        { InputRain, "Rain", 0.0f, 1.0f, false, true, "The rain where it falls, 0..1 (x open sky), 0 in other weather.", "", kWeatherGroup, false },
        { InputSnow, "Snow", 0.0f, 1.0f, false, true, "The snowfall where it falls, 0..1 (x open sky), 0 in other weather.", "", kWeatherGroup, false },
        { InputSand, "Sand", 0.0f, 1.0f, false, true, "The sandstorm where it blows, 0..1 (x open sky), 0 in other weather.", "", kWeatherGroup, false },
        { InputOpenSky, "Open sky", 0.0f, 1.0f, false, true, "0 roofed over (inside a WMO interior, under a roof) .. 1 open sky. "
                                                             "Interiors from the client, roofs from the mod's shelter ray (1 "
                                                             "without the mod).", "", kWorld, false },
        { InputAirTemperature, "Air temperature", -20.0f, 40.0f, false, true, "degC, the place's climate through the day and year "
                                                                              "(15 without the mod).", "degC", kWorld, false },
        { InputGroundTemperature, "Ground temperature", -20.0f, 80.0f, false, true, "degC at the ground: the air, warmed near lava, "
                                                                                    "hot ground and heat emitters (on the grid "
                                                                                    "around you; the air beyond it).", "degC", kGround, false },
        { InputGroundMoisture, "Ground moisture", 0.0f, 1.0f, false, true, "0 bone dry .. 1 soaked (the grid around you; the "
                                                                           "zone's beyond it).", "", kGround, false },
        { InputHumidity, "Humidity", 0.0f, 1.0f, false, true, "The air's humidity, 0..1 (the place's climate).", "", kWorld, false },
        { InputFogginess, "Fogginess", 0.0f, 1.0f, false, true, "How foggy the place's climate is, 0..1: its setting, blended across borders - not the fog there now.", "", kWorld, false },
        { InputSnowDepth, "Snow depth", 0.0f, 1.0f, false, true, "Yards of snow lying there, fallen and painted.", "yd", kGround, false },
        { InputSeason, "Season", 0.0f, 12.0f, true, true, "Months since 1 January on the place's clock (0 = 1 Jan, 6 = 1 Jul), "
                                                          "shifted where the place's seasons are. Wraps like the time of day.", "months", kTime, false },
        { InputDaylight, "Daylight", 0.0f, 1.0f, false, false, "The sun: 0 at night .. 1 by day (the sky light without the "
                                                               "mod).", "", kTime, false },
        { InputBurn, "Burn mark", 0.0f, 1.0f, false, true, "How burnt the ground is, 0..1.", "", kGround, false },
        { InputFrost, "Frost mark", 0.0f, 1.0f, false, true, "How frozen the ground is, 0..1.", "", kGround, false },
        { InputLiquidDepth, "Liquid depth", 0.0f, 10.0f, false, true, "Yards below the surface of a liquid the curve's filter "
                                                                      "lets through, 0 above it or out of it. The thing's own "
                                                                      "liquid: in a WMO interior only that interior's water.", "yd", kWater, true },
        { InputFlowSpeed, "Flow speed", 0.0f, 5.0f, false, true, "The river's flow, yd/s, in the water or just above its surface "
                                                                 "(authored rivers only).", "yd/s", kWater, false },
    };

    struct Key {
        float at, factor;
        uint32_t ease;
    };

    struct Curve {
        uint32_t input = 0;
        uint32_t liquid = LiquidAllWater;
        std::vector<Key> keys;   // sorted by `at`
    };

    SXC::Data::Table* s_curves;
    SXC::Data::Table* s_keys;
    int s_name, s_input, s_liquid, s_keyCurve, s_keyAt, s_keyFactor, s_keyEase;

    sxc_condition_fn s_provider = nullptr;
    void* s_providerUser = nullptr;

    std::mutex s_mutex;
    uint32_t s_curveGeneration = ~0u, s_keyGeneration = ~0u;
    std::unordered_map<uint32_t, Curve> s_cache;

    SXC::Data::Schema CurveSchema() {
        SXC::Data::Schema s("Curves", "DBFilesClient\\Curves.cdbc");
        s.Description("Values from the world: a curve reads one input (wind, time of day, sky light, weather) and turns it into a "
                      "factor by its keys (CurveKeys). Particle lines multiply a property by a curve; lights and sounds later.");
        s.Id();
        s.String("Name").Tooltip("For the editors (\"fade in rain\", \"at night\").");
        SXC::Data::Field& input = s.Enum("Input").Default(InputRain).Tooltip("What the curve reads.");

        for (const InputInfo& i : kInputs) {
            input.Value(i.id, i.name);
        }

        s.Text("Comment").Tooltip("Free text for the editor; never read.");
        // Appended 2026-12-05.
        s.Enum("Liquid").Default(LiquidAllWater)
            .Value(LiquidAllWater, "all water").Value(LiquidAny, "any").Value(LiquidFresh, "fresh water")
            .Value(LiquidSalt, "salt water").Value(LiquidMagma, "magma").Value(LiquidSlime, "slime")
            .Tooltip("For the liquid inputs: which liquids count (LiquidType's Type). All water: fresh, salt and slime.");
        return s;
    }

    SXC::Data::Schema KeySchema() {
        SXC::Data::Schema s("CurveKeys", "DBFilesClient\\CurveKeys.cdbc");
        s.Description("A curve's keys, one row each: at this input the curve gives this factor; Ease says how it gets to the next "
                      "key. Before the first key and after the last the curve holds the end factor; the time of day wraps.");
        s.Id();
        s.ForeignKey("Curve", "Curves").Tooltip("The curve the key belongs to.");
        s.Float("At").Tooltip("The input (hours for the time of day).");
        s.Float("Factor").Default(1).Tooltip("The curve's factor there (1 = unchanged).");
        s.Enum("Ease").Value(EaseLinear, "linear").Value(EaseSmooth, "ease").Value(EaseStep, "step")
            .Tooltip("To the next key: straight, eased at both ends, or holding this factor until the next key.");
        return s;
    }

    // Under s_mutex.
    void Rebuild() {
        if (!s_curves || !s_keys || (s_curves->Generation() == s_curveGeneration && s_keys->Generation() == s_keyGeneration)) {
            return;
        }

        s_curveGeneration = s_curves->Generation();
        s_keyGeneration = s_keys->Generation();
        s_cache.clear();

        for (uint32_t i = 0; i < s_curves->RowCount(); i++) {
            const SXC::Data::Row row = s_curves->At(i);
            Curve& c = s_cache[row.Id()];
            c.input = row.Uint(s_input);
            c.liquid = row.Uint(s_liquid);
        }

        for (uint32_t i = 0; i < s_keys->RowCount(); i++) {
            const SXC::Data::Row row = s_keys->At(i);
            const auto found = s_cache.find(row.Uint(s_keyCurve));

            if (found != s_cache.end() && std::isfinite(row.Float(s_keyAt)) && std::isfinite(row.Float(s_keyFactor))) {
                found->second.keys.push_back(Key{ row.Float(s_keyAt), row.Float(s_keyFactor), row.Uint(s_keyEase) });
            }
        }

        for (auto& [id, curve] : s_cache) {
            std::stable_sort(curve.keys.begin(), curve.keys.end(), [](const Key& a, const Key& b) { return a.at < b.at; });
        }
    }

    float Luminance(const CImVector& c) {
        return (0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b) / 255.0f;
    }

    float Segment(const Key& a, float bAt, float bFactor, float x) {
        const float span = bAt - a.at;
        float t = span > 0.0f ? (x - a.at) / span : 1.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);

        if (a.ease == EaseStep) {
            t = t < 1.0f ? 0.0f : 1.0f;
        } else if (a.ease == EaseSmooth) {
            t = t * t * (3.0f - 2.0f * t);
        }

        return a.factor + (bFactor - a.factor) * t;
    }

    float Evaluate(const Curve& c, float x) {
        const std::vector<Key>& k = c.keys;

        if (k.empty()) {
            return 1.0f;
        }

        if (k.size() == 1) {
            return k[0].factor;
        }

        const InputInfo* info = InputOf(c.input);

        if (info && info->wraps) {
            const float period = info->maximum - info->minimum;

            for (size_t i = 0; i + 1 < k.size(); i++) {
                if (x >= k[i].at && x <= k[i + 1].at) {
                    return Segment(k[i], k[i + 1].at, k[i + 1].factor, x);
                }
            }

            // Between the last key and the first, across the wrap.
            return Segment(k.back(), k.front().at + period, k.front().factor, x < k.front().at ? x + period : x);
        }

        if (x <= k.front().at) {
            return k.front().factor;
        }

        if (x >= k.back().at) {
            return k.back().factor;
        }

        for (size_t i = 0; i + 1 < k.size(); i++) {
            if (x <= k[i + 1].at) {
                return Segment(k[i], k[i + 1].at, k[i + 1].factor, x);
            }
        }

        return 1.0f;
    }

    const SXC::Conditions::Place& PlaceAt(const Spot& spot) {
        return SXC::Conditions::PlaceOf(spot.model, C3Vector(spot.x, spot.y, spot.z));
    }

    // The provider's answer, or `fallback`.
    float Ask(uint32_t what, const Spot& spot, bool interior, float fallback) {
        if (!s_provider) {
            return fallback;
        }

        sxc_condition_query q = {};
        q.struct_size = sizeof(q);
        q.input = what;
        q.position = wxl_vec3{ spot.x, spot.y, spot.z };
        q.flags = interior ? SXC_CONDITION_FLAG_INTERIOR : 0u;
        float out = fallback;
        return s_provider(s_providerUser, &q, &out) && std::isfinite(out) ? out : fallback;
    }

    float OpenSky(const Spot& spot) {
        const SXC::Conditions::Place& place = PlaceAt(spot);
        return place.interior ? 0.0f : std::min(std::max(Ask(SXC_CONDITION_OPEN_SKY, spot, false, 1.0f), 0.0f), 1.0f);
    }

    bool LiquidPasses(int32_t category, uint32_t filter) {
        switch (filter) {
            case LiquidAny: return category >= 0;
            case LiquidFresh: return category == 0;
            case LiquidSalt: return category == 1;
            case LiquidMagma: return category == 2;
            case LiquidSlime: return category == 3;
            default: return category == 0 || category == 1 || category == 3;   // all water
        }
    }

    float SkyLight() {
        return 0.5f * (Luminance(DayNight::g_dnInfo.m_bands.m_diffuse) + Luminance(DayNight::g_dnInfo.m_bands.m_ambient));
    }

    void WXL_CALL ApiSetProvider(sxc_condition_fn fn, void* user) {
        s_provider = fn;
        s_providerUser = fn ? user : nullptr;
    }

    const sxc_conditions_api s_api = { sizeof(sxc_conditions_api), ApiSetProvider };
}

namespace SXC::Curves {
    const InputInfo* InputOf(uint32_t id) {
        for (const InputInfo& i : kInputs) {
            if (i.id == id) {
                return &i;
            }
        }

        return nullptr;
    }

    const InputInfo* InputList(uint32_t& count) {
        count = static_cast<uint32_t>(sizeof(kInputs) / sizeof(kInputs[0]));
        return kInputs;
    }

    std::string InputsReadout(const std::string&) {
        std::string out = "{\"inputs\":[";
        uint32_t count = 0;
        const InputInfo* list = InputList(count);

        for (uint32_t k = 0; k < count; k++) {
            const InputInfo& i = list[k];
            out += k ? "," : "";
            out += "{\"id\":" + std::to_string(i.id) + ",\"name\":" + SXC::Web::Quote(i.name) + ",\"min\":" + SXC::Web::Number(i.minimum) +
                   ",\"max\":" + SXC::Web::Number(i.maximum) + ",\"wraps\":" + (i.wraps ? "true" : "false") + ",\"local\":" +
                   (i.local ? "true" : "false") + ",\"tooltip\":" + SXC::Web::Quote(i.tooltip) + ",\"unit\":" + SXC::Web::Quote(i.unit) +
                   ",\"group\":" + SXC::Web::Quote(i.group) + ",\"liquid\":" + (i.liquid ? "true" : "false") + "}";
        }

        // The liquid filter's values (Curves.Liquid) and which LiquidType categories each lets through.
        out += "],\"liquids\":[{\"id\":0,\"name\":\"all water\",\"categories\":[0,1,3]},{\"id\":1,\"name\":\"any\",\"categories\":[0,1,2,3]},"
               "{\"id\":2,\"name\":\"fresh water\",\"categories\":[0]},{\"id\":3,\"name\":\"salt water\",\"categories\":[1]},"
               "{\"id\":4,\"name\":\"magma\",\"categories\":[2]},{\"id\":5,\"name\":\"slime\",\"categories\":[3]}]";
        return out + ",\"provider\":" + (HasProvider() ? "true" : "false") + "}";
    }

    std::string AtReadout(const std::string& arg) {
        Spot spot;

        if (std::sscanf(arg.c_str(), "%f,%f,%f", &spot.x, &spot.y, &spot.z) != 3) {
            return "{\"error\":\"arg: x,y,z\"}";
        }

        std::string out = "{\"inputs\":{";
        uint32_t count = 0;
        const InputInfo* list = InputList(count);

        for (uint32_t k = 0; k < count; k++) {
            out += (k ? ",\"" : "\"") + std::to_string(list[k].id) + "\":" + SXC::Web::Number(Read(list[k].id, spot, LiquidAny));
        }

        return out + "}}";
    }

    void Register() {
        if (s_curves) {
            return;
        }

        s_curves = Data::Register(CurveSchema());
        s_keys = Data::Register(KeySchema());
        s_name = s_curves->GetSchema().IndexOf("Name");
        s_input = s_curves->GetSchema().IndexOf("Input");
        s_liquid = s_curves->GetSchema().IndexOf("Liquid");
        s_keyCurve = s_keys->GetSchema().IndexOf("Curve");
        s_keyAt = s_keys->GetSchema().IndexOf("At");
        s_keyFactor = s_keys->GetSchema().IndexOf("Factor");
        s_keyEase = s_keys->GetSchema().IndexOf("Ease");

        // For the web pages' curve editor (kb: web-ui): any page with curves reads the inputs from here.
        SXC::Web::AddReadout("curves.inputs", "The curves' inputs (range, unit, group, wraps, local, liquid), the liquid filters, "
                                              "whether a mod provides its inputs.", InputsReadout);
        SXC::Web::AddReadout("curves.at", "Every input at a world spot (arg: \"x,y,z\"; liquid inputs unfiltered).", AtReadout);
    }

    Data::Table* CurveTable() {
        return s_curves;
    }

    Data::Table* KeyTable() {
        return s_keys;
    }

    float Read(uint32_t input, const Spot& spot, uint32_t liquid) {
        switch (input) {
            case InputWind:
            case InputGust: {
                float wx = 0.0f, wy = 0.0f, gust = 0.0f;

                if (!SXC::Grass::WindAt(spot.x, spot.y, wx, wy, gust)) {
                    return 0.0f;
                }

                return input == InputWind ? std::sqrt(wx * wx + wy * wy) : gust;
            }
            case InputTimeOfDay:
                return DayNight::g_dnInfo.m_dayProgression * 24.0f;
            case InputSkyLight:
                return SkyLight();
            case InputWeather:
            case InputRain:
            case InputSnow:
            case InputSand: {
                const Weather* weather = ::World::s_weather;

                if (!weather || weather->m_intensity <= kWeatherKnee) {
                    return 0.0f;
                }

                const uint32_t type = weather->GetType();

                if (type == 0 || (input == InputRain && type != 1) || (input == InputSnow && type != 2) || (input == InputSand && type != 3)) {
                    return 0.0f;
                }

                // Where it falls: none indoors or under a roof.
                return std::min((weather->m_intensity - kWeatherKnee) / (1.0f - kWeatherKnee), 1.0f) * OpenSky(spot);
            }
            case InputOpenSky:
                return OpenSky(spot);
            case InputAirTemperature:
                return Ask(SXC_CONDITION_AIR_TEMPERATURE, spot, PlaceAt(spot).interior, 15.0f);
            case InputGroundTemperature: {
                const bool interior = PlaceAt(spot).interior;
                const float air = Ask(SXC_CONDITION_AIR_TEMPERATURE, spot, interior, 15.0f);
                return Ask(SXC_CONDITION_GROUND_TEMPERATURE, spot, interior, air);
            }
            case InputGroundMoisture:
                return Ask(SXC_CONDITION_GROUND_MOISTURE, spot, PlaceAt(spot).interior, 0.0f);
            case InputHumidity:
                return Ask(SXC_CONDITION_HUMIDITY, spot, PlaceAt(spot).interior, 0.5f);
            case InputFogginess:
                return Ask(SXC_CONDITION_FOGGINESS, spot, PlaceAt(spot).interior, 0.0f);
            case InputSnowDepth:
                return Ask(SXC_CONDITION_SNOW_DEPTH, spot, PlaceAt(spot).interior, 0.0f);
            case InputSeason:
                return Ask(SXC_CONDITION_SEASON, spot, false, 0.0f);
            case InputDaylight:
                return Ask(SXC_CONDITION_DAYLIGHT, spot, false, SkyLight());
            case InputBurn:
                return Ask(SXC_CONDITION_BURN, spot, false, 0.0f);
            case InputFrost:
                return Ask(SXC_CONDITION_FROST, spot, false, 0.0f);
            case InputLiquidDepth: {
                const SXC::Conditions::Place& place = PlaceAt(spot);
                return LiquidPasses(place.category, liquid) ? SXC::Conditions::DepthOf(place, spot.z) : 0.0f;
            }
            case InputFlowSpeed: {
                const SXC::Conditions::Place& place = PlaceAt(spot);
                float fx = 0.0f, fy = 0.0f, weight = 0.0f;

                if (!place.liquid || place.underwaterMap || spot.z > place.surface + kFlowAbove || !SXC::Water::FlowAt(spot.x, spot.y, fx, fy, weight)) {
                    return 0.0f;
                }

                return std::sqrt(fx * fx + fy * fy);
            }
            default:
                return 0.0f;
        }
    }

    float Factor(uint32_t id, const Spot& spot, float* input) {
        if (!s_curves || !id) {
            return 1.0f;
        }

        std::lock_guard<std::mutex> lock(s_mutex);
        Rebuild();
        const auto found = s_cache.find(id);

        if (found == s_cache.end()) {
            return 1.0f;
        }

        const float in = Read(found->second.input, spot, found->second.liquid);

        if (input) {
            *input = in;
        }

        return Evaluate(found->second, in);
    }

    std::string NameOf(uint32_t id) {
        if (!s_curves || !id) {
            return std::string();
        }

        const Data::Row row = s_curves->Find(id);

        if (!row) {
            return std::string();
        }

        const std::string& name = row.String(s_name);
        return name.empty() ? "#" + std::to_string(id) : name;
    }

    bool HasProvider() {
        return s_provider != nullptr;
    }

    const sxc_conditions_api* Api() {
        return &s_api;
    }
}
