/*
 * sxc.conditions: values from the world for the client's curves (SXC/Conditions, kb: world-conditions,
 * particle-editor). The client reads what it knows itself (wind, time of day, sky light, weather, liquids,
 * interiors); one provider (a mod) answers the rest - open sky, temperatures, moisture, snow, season - at a
 * world position. Without a provider those inputs read their neutral value.
 *
 * The client asks on the main thread, while models animate (per emitter and frame): answer from caches, a
 * ray within a budget at most.
 */

#ifndef SXC_API_CONDITIONS_H
#define SXC_API_CONDITIONS_H

#include "SXC/Api/sxc.h"

#define SXC_CONDITIONS_SERVICE         "sxc.conditions"
#define SXC_CONDITIONS_SERVICE_VERSION 1

#ifdef __cplusplus
extern "C" {
#endif

/// What the provider is asked for. Stored nowhere: the client maps its own (stored) input ids onto these.
#define SXC_CONDITION_OPEN_SKY           1u  ///< 0 roofed over .. 1 open sky, at an exterior spot (the client answers interiors)
#define SXC_CONDITION_AIR_TEMPERATURE    2u  ///< degC, the place's climate
#define SXC_CONDITION_GROUND_TEMPERATURE 3u  ///< degC, the ground (air moved by lava, hot ground, emitters)
#define SXC_CONDITION_GROUND_MOISTURE    4u  ///< 0 bone dry .. 1 soaked
#define SXC_CONDITION_HUMIDITY           5u  ///< the air's, 0 .. 1
#define SXC_CONDITION_FOGGINESS          6u  ///< how foggy the place is by nature, 0 .. 1
#define SXC_CONDITION_SNOW_DEPTH         7u  ///< yd of snow lying there (fallen + painted)
#define SXC_CONDITION_SEASON             8u  ///< months since 1 January on the place's clock, shifted by its seasons, 0 .. 12
#define SXC_CONDITION_DAYLIGHT           9u  ///< the sun, 0 at night .. 1 by day
#define SXC_CONDITION_BURN               10u ///< the ground's burn mark, 0 .. 1
#define SXC_CONDITION_FROST              11u ///< the ground's frost mark, 0 .. 1

/// sxc_condition_query::flags
#define SXC_CONDITION_FLAG_INTERIOR 0x1u ///< the thing is in a WMO interior group

typedef struct sxc_condition_query
{
    uint32_t struct_size;
    uint32_t input;      ///< SXC_CONDITION_*
    wxl_vec3 position;   ///< world yd
    uint32_t flags;      ///< SXC_CONDITION_FLAG_*
} sxc_condition_query;

/// The provider: true with *out set, or false when it doesn't know (outside its grids, the mod off) - the
/// client then uses the input's neutral value.
typedef wxl_bool(WXL_CALL* sxc_condition_fn)(void* user, const sxc_condition_query* query, float* out);

typedef struct sxc_conditions_api
{
    uint32_t struct_size;

    /// The provider; NULL removes it. One at a time: a second one replaces the first.
    void(WXL_CALL* set_provider)(sxc_condition_fn fn, void* user);
} sxc_conditions_api;

#ifdef __cplusplus
}
#endif

#endif
