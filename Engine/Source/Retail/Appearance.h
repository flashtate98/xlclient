#ifndef ENGINE_SOURCE_RETAIL_APPEARANCE_H
#define ENGINE_SOURCE_RETAIL_APPEARANCE_H

#include <cstdint>
#include <string>
#include <vector>

// Retail character appearance from the customization tables (Tables.h). Geoset selection follows the
// Esteria fork's resolver (Engine/Source/Retail/Appearance.cpp there): a choice expands to its
// ChrCustomizationElement rows, an element that names a related choice applies only when that
// choice is taken too, and a ChrCustomizationGeoset row becomes geoset type * 100 + id.
namespace Retail::Appearance
{
    // The ChrModel for a Retail ChrRaces ID and sex (ChrRaceXChrModel), or 0.
    uint32_t ChrModelFor(uint32_t retailRace, uint32_t sex);
    // The lowest Retail ChrRaces ID that uses the ChrModel (ChrRaceXChrModel), or 0.
    uint32_t RaceFor(uint32_t chrModel);
    // FlashWOW: the size Retail's character screens draw a ChrModel at (ChrModel.CustomizeScale: small races
    // drawn larger, large ones smaller, so every race fills a shared scene alike), or 1.
    float CustomizeScale(uint32_t chrModel);

    // A customization option of a model and the choices a new character of the class may take, in
    // OrderIndex order: NPC-only choices, Transmog placeholders and choices whose ChrCustomizationReq
    // names other classes are left out (class 0: any class), except that Demon Hunter choices are open
    // to every class. Options without such choices are left out.
    struct Option {
        uint32_t id = 0;
        std::string name;              // "Skin Color", "Hair Style", ...
        std::vector<uint32_t> choices;
    };
    void Options(uint32_t chrModel, uint32_t classId, std::vector<Option>& options);

    // Whether the choice's requirement is met by the other choices taken: some choices (the newer Human
    // skins, for instance) are offered only alongside particular choices of another option
    // (ChrCustomizationReqChoice). True when the choice asks for none.
    bool RequirementsMet(uint32_t choiceId, const std::vector<uint32_t>& selected);
    // The choices a choice's requirement asks for (one of them must be taken): a Death Knight skin colour asks for
    // a Death Knight face. Empty when it asks for none.
    void RequiredChoices(uint32_t choiceId, std::vector<uint32_t>& needed);

    // Class-implied options: unnamed options whose choices are each offered to a set of classes, never
    // shown in Retail's creator but set from the class (Void Elf's has one choice for Demon Hunters,
    // carrying the blindfold texture of the female and the fel eye area, and one for everyone else).
    // DemonHunterOnly: a choice offered to Demon Hunters (class 12) alone.
    bool ClassImplied(uint32_t optionId);
    bool DemonHunterOnly(uint32_t choiceId);

    // FlashWOW customization panel. OptionDetails: an option's ChrCustomizationCategoryID (the tab it goes
    // under) and OptionType (1: a checkbox). ChoiceDetails: a choice's name (often empty) and, when it has
    // one, its swatch colour (0xRRGGBB; false without). A Death Knight eye tint has no name and its tint.
    bool OptionDetails(uint32_t optionId, uint32_t& category, uint32_t& type);
    bool ChoiceDetails(uint32_t choiceId, std::string& name, uint32_t& rgb);
    // Whether any choice of the option would change the look with these choices taken: an option whose every
    // choice only applies alongside choices not taken (Eye Style, which shows only with certain eye colours)
    // does nothing for now. Options without elements count as showing.
    bool OptionShows(uint32_t optionId, const std::vector<uint32_t>& selected);
    // FlashWOW: whether the option's textures go with the choices taken. False when some of its elements wait
    // on another choice (a face's texture per skin colour) and none waits on one that is taken: the face
    // options of an unlocked NPC skin, which has no face textures of its own.
    bool OptionTextured(uint32_t optionId, const std::vector<uint32_t>& selected);
    // FlashWOW: whether the choice paints a texture with the other choices taken. False when every one of its
    // material elements waits on another choice (RelatedChrCustomizationChoiceID) and none of those is taken:
    // a Tauren horn colour with no texture for the horn style chosen. True when it has no material elements.
    bool ChoiceTextured(uint32_t choiceId, const std::vector<uint32_t>& selected);

    // FlashWOW Death Knight eye colours: the Death Knight eye choice in other colours. They are not in the
    // tables; each is the Death Knight choice's ID packed with a colour index, offered right after it to
    // Death Knights, and drawn as that choice with its glow textures tinted. EyeTint gives the table
    // choice and the colour (0xRRGGBB) for one of them, false for any other ID; BaseChoices maps a list to
    // its table choices.
    bool EyeTint(uint32_t choiceId, uint32_t& baseChoice, uint32_t& rgb);
    void BaseChoices(const std::vector<uint32_t>& choices, std::vector<uint32_t>& base);

    // One choice per option of the model: the first that a new character of the class may take.
    void DefaultChoices(uint32_t chrModel, uint32_t classId, std::vector<uint32_t>& choices);

    // The geosets the choices select on the model, in choice order. Choices of another model are
    // ignored.
    void Geosets(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<uint16_t>& geosets);

    // A separately modelled part a choice adds (Demon Hunter horns and blindfolds, ...): a collection
    // model bound to the body's skeleton, showing one of its geosets (type * 100 + id; type * 100
    // alone hides the collection's group). From ChrCustomizationSkinnedModel.
    struct SkinnedModel {
        uint32_t choice = 0;
        uint32_t fileDataId = 0;
        uint32_t geoset = 0;
        uint32_t flags = 0;
    };
    void SkinnedModels(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<SkinnedModel>& parts);

    // The face shapes the choices pick: .bone files (ChrCustomizationBoneSet), each with the FileDataID
    // of the body model it was made for (Orc males have one per posture model).
    struct BoneSet {
        uint32_t boneFileDataId = 0;
        uint32_t modelFileDataId = 0;
    };
    void BoneSets(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<BoneSet>& sets);

    // The body model the choices call for: the FileDataID of a conditional model (ChrCustomizationCondModel,
    // e.g. the Orc male Upright posture, orcmaleupright.m2), or 0 when the model's own body is used.
    // `defaultFileDataId` receives that own body (ChrModel DisplayID -> CreatureDisplayInfo ->
    // CreatureModelData), 0 if unknown.
    uint32_t BodyModel(uint32_t chrModel, const std::vector<uint32_t>& choices, uint32_t& defaultFileDataId);

    // Anatomy that no customization choice of a race names, shown unless a choice picks that group:
    // feet (20), torso (22), hands (23), head (32), eyes (33), eye overlays (51) and the Dracthyr dragon's
    // wings (46, the only body with that group). From Esteria's RaceGeometry.h, plus the wings.
    void DefaultGeosets(const std::vector<uint16_t>& chosen, std::vector<uint16_t>& defaults);

    // One layer of a composed texture: ChrModelTextureLayer matched to a chosen material.
    struct TextureLayer {
        uint32_t textureType = 0;     // the M2 texture type it paints (1 body skin, 6 hair, ...)
        uint32_t layer = 0;           // paint order
        uint32_t blendMode = 0;       // the character compositor's blend enum
        uint32_t sectionMask = 0;     // body sections it covers (0xFFFFFFFF: the whole texture)
        uint32_t fileDataId = 0;      // the BLP, from TextureFileData
        // FlashWOW: set on a layer an unlocked choice borrows from an ordinary one (see TextureLayers): the
        // lender's own whole-sheet body skin. A borrowed pelvis or chest texture is often the lender's skin
        // with the underwear painted on, without alpha; the compositor keeps only where it differs from this.
        uint32_t lenderSkin = 0;
    };
    struct TextureSection {
        uint32_t sectionType = 0, x = 0, y = 0, width = 0, height = 0;
    };

    // The model's CharComponentTextureLayouts row, its size and its sections.
    uint32_t LayoutFor(uint32_t chrModel);
    bool LayoutSize(uint32_t layout, uint32_t& width, uint32_t& height);
    void Sections(uint32_t layout, std::vector<TextureSection>& sections);

    // The texture layers the choices paint, in paint order (Esteria's AddMaterialLayers): each chosen
    // ChrCustomizationMaterial matches the layout's ChrModelTextureLayer rows of the same target.
    void TextureLayers(uint32_t chrModel, const std::vector<uint32_t>& choices, std::vector<TextureLayer>& layers);
}

#endif
