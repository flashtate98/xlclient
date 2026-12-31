#ifndef WOW_COMMON_COMPONENTCORE_RETAILCHARACTER_H
#define WOW_COMMON_COMPONENTCORE_RETAILCHARACTER_H

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

class CCharacterComponent;
class CM2Model;

// Not in the original: characters whose body is a Retail (MD21) model take their geosets from the
// Retail customization tables instead of the 3.3.5 hair and facial-hair rules.
//
// The client race is mapped to a Retail ChrRaces ID (1-11 are the same in both; others come from
// Data\Retail\races.csv, rows "clientRace;retailRace"), then to its ChrModel for the character's sex.
// The 3.3.5 skin, face, hair style, hair colour and facial hair values pick the Nth choice of the
// matching Retail options; every other option uses its default choice until full Retail choices are
// stored per character. The skin, hair, eye
// and other textures are composed from the choices' materials (Compose.h).
//
// Called from CCharacterComponent::GeosRenderPrep after the stock reset. Returns false, changing
// nothing, for stock models and unmapped races.
bool RetailCharacterGeometry(CCharacterComponent* character);

// Called after the stock pass has shown its one geoset per group (only when RetailCharacterGeometry
// returned true). Group 17 is the 3.3.5 eye-glow slot; on Retail bodies 1701-1705 are eye-area
// effect meshes (masks, glows) that the stock facial-hair and Death Knight rules would switch on.
void RetailCharacterAfterStockGeometry(CCharacterComponent* character);

// Binds the composed non-body textures (hair, eyes, ...) for the character's current values. Called in
// place of the 3.3.5 hair and extra-skin texture replacement, which a hair colour change triggers
// without a geometry pass. Returns false, changing nothing, for stock bodies.
bool RetailCharacterTextures(CCharacterComponent* character);

// Binds the composed Retail skin sheet (texture type 1) with the equipped items' 3.3.5 section
// textures stretched over the matching Retail sections. Called after the stock section pass, before
// its temporary item textures are released. Does nothing for stock bodies.
void RetailCharacterBody(CCharacterComponent* character);

// Places an installed 3.3.5 helmet on a Retail body. Stock helmet meshes are built around the 3.3.5
// body's helmet socket; a Retail skeleton puts socket 11 somewhere else relative to the head, so the
// helmet sinks into the neck. The helmet keeps the offset from the head it had on the 3.3.5 model of
// the race (Retail::HelmetTranslation). Called after the helmet is linked and after each section
// pass; does nothing for stock bodies or Retail helmets.
void RetailCharacterFitHelmet(CCharacterComponent* character);

// Bodies that wear no helmet model (the Dracthyr dragon, as on Retail; its Visage wears them).
bool RetailCharacterWearsNoHelmet(const CCharacterComponent* character);

// FlashWOW: 3.3.5 item displays worn on Retail bodies as the Retail displays DBFilesClient\ItemDisplayInfoRetail.dbc links
// them to (Engine/Source/Retail/Items.h): their models, geosets, body textures and helmet hides.
// The body's geosets for the worn Retail displays: at the end of the geometry pass, after the stock item geosets.
void RetailCharacterAfterItemGeometry(CCharacterComponent* character);
// Whether the slot's item is worn as a Retail display (the stock helmet and shoulder models are then not made).
bool RetailCharacterWearsRetailItem(const CCharacterComponent* character, uint32_t slot);
// Whether the stock geoset pass is to read no geoset groups from this display (a Retail display on a Retail body).
bool RetailCharacterIgnoresItemGeosets(const CCharacterComponent* character, uint32_t displayId);
// Whether a linked display's 3.3.5 files are read from the base MPQs for this character ("Original\\" paths): a race with
// no Retail body (Naga, Broken) keeps the 3.3.5 look, in Blizzard's own files rather than the patch folders' retroports.
bool RetailCharacterReadsOriginalFiles(const CCharacterComponent* character, uint32_t displayId);

// Live helmet tuning: replaces the helmets.csv row for the character's race and sex for this session and
// refits its helmet now. Returns the row ("race;sex;scale;x;y;z") to paste into helmets.csv to keep it.
std::string RetailCharacterTuneHelmet(CCharacterComponent* character, float scale, float x, float y, float z);

// The Retail options of a character that the 3.3.5 selectors do not drive (Eyebrows, Ears, Eye Color,
// ...), in OrderIndex order, with the choices its class and other choices allow. False for stock bodies.
struct RetailCustomizationOption {
    std::string name;
    uint32_t index;   // the choice taken, 0-based
    uint32_t count;   // the choices offered
};
bool RetailCustomizationOptions(const CCharacterComponent* character, std::vector<RetailCustomizationOption>& options);

// FlashWOW console command retailBotLooks: writes the choices each race, sex and class may take as SQL rows for
// mod-retail-customization's playerbot looks (Logs\retail_customization_bot_pool.sql).
int32_t CCommand_RetailBotLooks(const char* command, const char* arguments);

// FlashWOW customization panel: every option the player can change, the five the 3.3.5 selectors drive
// included, in OrderIndex order. `row` is the option's index for RetailCustomizationCycle (-1 for a driven
// one); `stock` is the 3.3.5 selector that drives it (CHAR_CUSTOMIZATION_TYPE; -1 for a row). False for stock
// bodies.
struct RetailPanelOption {
    uint32_t id = 0;
    std::string name;
    uint32_t category = 0;           // ChrCustomizationCategoryID
    uint32_t type = 0;               // OptionType; 1 is a checkbox
    uint32_t index = 0;              // the choice taken, 0-based
    int32_t row = -1;
    int32_t stock = -1;
    std::vector<uint32_t> choices;   // offered, in order
    bool shows = true;               // Retail::Appearance::OptionShows with the choices taken
    std::vector<bool> allowed;       // per choice: the character's class may take it (Death Knight skins)
};
bool RetailCustomizationPanel(const CCharacterComponent* character, std::vector<RetailPanelOption>& options);

// Steps option `index` (0-based, as listed above) by `delta` choices, wrapping, or with `randomize` picks
// a random choice for every listed option; then refreshes geosets and textures. False for stock bodies.
bool RetailCustomizationCycle(CCharacterComponent* character, uint32_t index, int32_t delta, bool randomize = false);

// Barber shop: whether the rows on a bound component differ from the character's stored choices, and
// dropping those edits (back to the stored look).
bool RetailCustomizationEdited(const CCharacterComponent* character);
void RetailCustomizationDiscard(CCharacterComponent* character);

// The create screen's row choices, carried from a component that is about to be freed to the one that
// replaces it. Choices the new character is not offered fall back to defaults as usual.
using RetailCustomizationExtras = std::vector<std::pair<uint32_t, uint32_t>>;
void RetailCustomizationTakeExtras(const CCharacterComponent* character, RetailCustomizationExtras& extras);
void RetailCustomizationGiveExtras(const CCharacterComponent* character, const RetailCustomizationExtras& extras);

// Conditional bodies (the Orc male Upright posture) replace the component's model during the geometry
// pass. A unit showing the component is found from the character it is bound to, and glue screens read
// the component's model each time; any other holder of the model (a model frame) registers here to be
// handed the new body. A null `swap` unregisters.
// The size a Retail body is drawn at on the glue screens (create, select): the world's size for the race,
// CreatureDisplayInfo scale x CreatureModelData scale of its native display. The stock screens draw at 1.0,
// which suited the 3.3.5 bodies; some Retail bodies are modelled larger (Tauren male 1.35x) and are sized
// down through those scales, so the screens follow them. 1.0 for stock bodies.
float RetailCharacterGlueScale(const CCharacterComponent* character);
// FlashWOW: Retail's character-screen size for a client race and sex (ChrModel.CustomizeScale of its Retail body),
// used where every race shares one scene (the Death Knight's). 1 for races without a Retail body.
float RetailCustomizeScale(uint32_t raceId, uint32_t sexId);

using RetailBodyOwner = void (*)(void* owner, CM2Model* replacement);
void RetailCharacterSetBodyOwner(const CCharacterComponent* character, RetailBodyOwner swap, void* owner);

// The stock client race (1-11) whose helmets a race wears: itself, or for a new race the stock race whose
// ChrRaces client prefix it shares (Nightborne "Ni": Night Elf), by sex where the two differ (Dracthyr
// Visage: Blood Elf male, Human female). 0 if none.
uint32_t RetailCharacterStockRace(uint32_t raceId, uint32_t sexId);
// Whether a helmet model exists (an .mdx path is checked as the .m2 it loads as). Remembered per path.
bool RetailCharacterHelmFileExists(const char* mdxPath);

// The race whose HelmetGeosetVisData bit a character uses: for a Retail body of a new race the stock race above,
// otherwise its own race.
uint32_t RetailCharacterHelmetRace(const CCharacterComponent* character);

// How many values the facial hair selector cycles through on a Retail body (the choices of the option it
// drives), 0 for stock bodies. Used when the race has no CharacterFacialHairStyles rows.
uint32_t RetailCharacterFacialCount(const CCharacterComponent* character);
// The same for the skin selector (Skin Color, Fur Color, ...).
uint32_t RetailCharacterSkinCount(const CCharacterComponent* character);

// FlashWOW Retail NPCs (SXC/Units/NpcLook.h). The body an NPC of the ChrModel and sex wears: for a playable race
// the file its players load, with that client race and its CreatureModelData scale; for a creature race Retail's
// own body (client race 0, scale 0: the NPC's own). False when there is none, and the NPC keeps its 3.3.5 model.
bool RetailCharacterNpcBody(uint32_t chrModel, uint32_t sex, const char*& file, uint32_t& clientRace, float& modelScale);
// Gives an NPC's component (showing the unit `guid`) its Retail look: the ChrModel and Retail's choices, taken as they are. A zero
// ChrModel takes it away. Forgotten with the component (RetailCustomizationForget).
void RetailCharacterSetNpcLook(const CCharacterComponent* character, uint64_t guid, uint32_t chrModel, const std::vector<uint32_t>& choices);

// Drops the stored choices of a component that is going away.
void RetailCustomizationForget(const CCharacterComponent* character);

// Saving. A character's choices of the options above live on the server (mod-retail-customization)
// as (ChrCustomizationOption ID, ChrCustomizationChoice ID) pairs; RetailCustomizationNet.cpp carries
// them. A component bound to a character takes these stored choices wherever the create screen has
// not set any.
using RetailChoiceList = std::vector<std::pair<uint32_t, uint32_t>>;

// The choices the component shows for the options listed above, for a new character. False for
// stock bodies.
bool RetailCustomizationChoices(const CCharacterComponent* character, RetailChoiceList& choices);

// Binds a component to the character (GUID) it shows. True when that character's choices are not
// known yet and have not been asked for, so the caller should ask the server.
bool RetailCustomizationBind(const CCharacterComponent* character, uint64_t guid);

// A character's choices as the server stores them (empty: none stored). Bound components showing
// that character are refreshed.
void RetailCustomizationStore(uint64_t guid, const RetailChoiceList& choices);

// FlashWOW Two Forms: stores the choices that arrived while the character's form change was showing the old body.
void RetailCustomizationFlushDeferred(uint64_t guid);

// FlashWOW Two Forms: the Worgen arms shown on the Gilnean body while it changes into the Worgen. Attach
// takes the Worgen's race, sex, class and selector values (its fur is composed from them and the
// choices that came with the change); Update starts the arms' animation at the change's elapsed time
// once they have loaded (called every frame of the change); Drop removes them.
bool RetailCharacterAttachTransformArms(CM2Model* body, uint64_t guid, uint32_t race, uint32_t sex, uint32_t classId,
    uint32_t skin, uint32_t face, uint32_t hairStyle, uint32_t hairColor, uint32_t facial);
void RetailCharacterUpdateTransformArms(CM2Model* body, uint32_t elapsed);
void RetailCharacterDropTransformArms(CM2Model* body);

// Client startup, once the archives are open: reads ItemDisplayInfoRetail.dbc and starts reading the Retail item
// tables its displays need on a thread of their own, so the first character wearing one does not wait for them.
void RetailCharacterPreloadItems();

// Every frame (CCharacterComponent::Update): characters whose new look the look worker finished take it.
void RetailCharacterPump();

// Stops the look worker and releases every composed texture. Called at shutdown before TextureDestroy:
// textures still held at process exit would be freed after the graphics device is gone.
void RetailCharacterShutdown();

#endif
