#ifndef WOW_SOURCE_OBJECT_OBJECTCLIENT_ALTEREDFORM_H
#define WOW_SOURCE_OBJECT_OBJECTCLIENT_ALTEREDFORM_H

#include <cstdint>

// Not in the original: FlashWOW Two Forms, after Cataclysm's ChrRaces AlteredFormRaceID (which 3.3.5 lacks).
//
// A race with an altered form (Worgen, Dracthyr) is drawn as that form's race (Gilnean, Visage) while the server sets
// kAlteredFormFlag2 in UNIT_FIELD_FLAGS_2 and the unit shows its native display. The form race has its own
// model (its ChrRaces display) and customization tables; the five appearance bytes and the stored Retail
// choices are the active form's, swapped by the server when the form changes. Druid forms, morphs and
// mounts change the display, so they show as usual and the form returns with the native display.
//
// The flag is Cataclysm's UNIT_FLAG2_WORGEN_TRANSFORM, unused in 3.3.5.
constexpr uint32_t kAlteredFormFlag2 = 0x00080000;

// How a form change is animated (Retail's Worgen Two Forms). Into the race's own form, the altered body plays
// toNativeAnim (Retail 486); at toNativeSwapMs (per sex) the body is swapped and the own body plays the same
// animation on from that moment (its part is frozen before it). Into the altered form, the own body plays
// toAlteredAnim (496) and the body is swapped when it ends. A body without the animation (or a race with none: 0)
// takes the quick change: the swap quickSwapMs in (Worgen: a quarter second), under quickEffect (Dracthyr: Retail's Visage change is only
// that, either way).
struct AlteredFormTransition {
    uint32_t toNativeAnim;
    uint32_t toNativeSwapMs[2];     // male, female
    uint32_t toAlteredAnim;         // on the native body; the swap at its end (Cataclysm's 487)
    uint32_t toAlteredEndAnim;      // then on the altered body (Cataclysm's 497)
    int32_t toAlteredQuickSound;    // SoundEntries rows played with a quick change (0: none): to the altered form,
    int32_t toNativeQuickSound;     // and to the native one. The full change sounds from the model ($CSD on 486).
    int32_t quickEffect;            // the quick change's puff: an Effect_C.h SPECIALEFFECT_ (12, or the race's own)
    uint32_t quickSwapMs;           // when the quick change swaps the body, after the puff starts: a change the player
    uint32_t forcedSwapMs;          // asked for (the toggle), and any other (a spell that needs the form, a return)
};

// Cataclysm's CGUnit_C::UpdateAlteredForm: to the Worgen 486 (then 496), to the Gilnean 487 then 497. Retail's Worgen
// models have no 487 (only 486 ToAltered and 496 ToAlteredPostSwap), so, as in Cataclysm when the animation is
// missing, the change back to the Gilnean is a quick one.
inline const AlteredFormTransition* AlteredFormTransitionFor(uint32_t race) {
    // 999724: back to human (worgen_transform_human); 999725: into the Worgen (spell_worgentaint_impact)
    static const AlteredFormTransition kWorgen = { 486, { 3200, 2700 }, 487, 497, 999724, 999725, 12, 250, 250 };
    // Dracthyr: no change animation; the puff is Retail's CFX_Dracthyr_Visage_Red_CastBase (SPECIALEFFECT_DRACTHYRFORM),
    // its sound Retail's ChangeForm_Poof (SoundEntries 999745), both ways. Visage cast: the body swaps a quarter second
    // into it (at once, the swap could show before the puff did); any other change (Wing Buffet, Soar, Chosen
    // Identity, a return after landing) at once, as the spell needs the form
    static const AlteredFormTransition kDracthyr = { 0, { 0, 0 }, 0, 0, 999745, 999745, 14, 250, 0 };
    switch (race) {
        case 16: return &kWorgen;
        case 20:
        case 21: return &kDracthyr;
        default: return nullptr;
    }
}

// Whether a player is in an animated form change and still shows the old body (Unit_C.cpp). Its appearance
// updates wait: they belong to the new body, which is built at the swap.
bool AlteredFormTransitionPending(uint64_t guid);

// The race a race's altered form is drawn as, 0 for a race without one.
inline uint32_t AlteredFormRace(uint32_t race) {
    switch (race) {
        case 16: return 54;     // Worgen -> Gilnean
        case 20:                // Dracthyr (Alliance) -> Visage
        case 21: return 55;     // Dracthyr (Horde) -> Visage
        default: return 0;
    }
}

#endif
