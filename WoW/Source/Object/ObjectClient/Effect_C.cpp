#include "Effect_C.h"
#include <cstring>
#include <memory>
#include <random>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Storm/H/storm.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Services/ParticleSystem2.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/Object/ObjectClient/Object_C.h"
#include "WoW/Source/WorldClient/World.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/DB/Rec/SpellVisualEffectNameRec.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "Engine/Source/ConsoleBase/ConsoleVar.h"
#include "WoW/Source/DB/Rec/SpellVisualKitRec.h"
#include "WoW/Source/Magic/MagicClient/SpellEnums.h"
#include "WoW/Source/Magic/MagicClient/SpellVisuals.h"
#include "WoW/Source/Ui/GameUI.h"
#include "WoW/Source/DB/DBClient/DBCacheInstances.h"
#include "WoW/Common/ComponentCore/CharacterComponent.h"
#include "WoW/Source/WorldClient/FrameTime.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "Engine/Source/Tempest/CMath.h"
#include "Engine/Source/Tempest/CAaBox.h"
#include "WoW/Source/Object/ObjectClient/Movement_C.h"
#include "Engine/Source/BlizzardCore/Source/System/Log/Log.h"  // FlashWOW: Logs\Effects.log
#include <atomic>

class CGObject_C;
static void LogEffectCreated(const CEffect* effect, CGObject_C* object, const C3Vector* position);    // FlashWOW diagnostic
#include "WoW/Source/WorldClient/Map.h"
#include "WoW/Source/DB/Rec/CreatureModelDataRec.h"
#include "WoW/Source/DB/Rec/SpellVisualKitModelAttachRec.h"
#include "WoW/Source/Ui/WorldFrame.h"
#include "WoW/Source/DB/Rec/SpellRec.h"
#include "Engine/Source/Gx/CGxBuf.h"
#include "Engine/Source/Gx/CGxDevice/CGxDevice.h"
#include "Engine/Source/Gx/CGxVertexPC.h"
#include "Engine/Source/Gx/Gx.h"
#include "Engine/Source/Model2/M2Light.h"
#include "WoW/Source/DB/Rec/CreatureDisplayInfoRec.h"
#include "WoW/Source/DB/Rec/ItemDisplayInfoRec.h"
#include "WoW/Source/Object/CreatureStats.h"
#include "SXC/Units/GroundEffects.h"  // FlashWOW: spell effects on the ground

static void EndExtraKitSounds(const CEffect* effect);    // FlashWOW: SpellVisualKitSounds.dbc, below
static void PlayExtraKitSounds(CEffect* effect);
static bool ExtraKitSoundsPlaying(CEffect* effect);

// STATIC: 0x00ADA764
static const char* s_specialUnitEffectNames[] = {
    "HARDCODED Footstep Water Run Spray",
    "HARDCODED Footstep Water Walk Spray",
    "HARDCODED Breath Underwater",
    "HARDCODED Breath Cold",
    "HARDCODED Loot Art",
    "HARDCODED Unit Level Up",
    "HARDCODED Mount Poof",
    "HARDCODED Inebriated Bubbles",
    "HARDCODED Meeting Stone Join",
    "HARDCODED Reputation",
    "HARDCODED Resist Spell",
    "HARDCODED Achievement Base",
    "FLASHWOW Altered Form Quick Change",    // Not in the original: FlashWOW Two Forms (SPECIALEFFECT_ALTEREDFORMQUICK)
    "FLASHWOW Altered Form Change",          // (SPECIALEFFECT_ALTEREDFORM)
    "FLASHWOW Dracthyr Form Change",         // (SPECIALEFFECT_DRACTHYRFORM)
};

// STATIC: 0x00CA0504
static CEffect* s_orphanedEffects;

// STATIC: 0x00CA0508
static CEffect* s_destroyedEffects;

// STATIC: 0x00CA050C
static int32_t s_specialUnitEffectIDs[sizeof(s_specialUnitEffectNames) / sizeof(s_specialUnitEffectNames[0])];

// VERIFY: 8db32f34 auto
// OFFSET: 0x006F7520
static int32_t BuildSpecialUnitEffectTable() {
    memset(s_specialUnitEffectIDs, 0, sizeof(s_specialUnitEffectIDs));

    for (int32_t i = 0; i < g_spellVisualEffectNameDB.m_numRecords; i++) {
        SpellVisualEffectNameRec* rec = (i < 0 || i >= g_spellVisualEffectNameDB.m_numRecords) ? nullptr : &g_spellVisualEffectNameDB.m_records[i];

        for (uint32_t effect = 0; effect < sizeof(s_specialUnitEffectNames) / sizeof(s_specialUnitEffectNames[0]); effect++) {
            if (!SStrCmp(s_specialUnitEffectNames[effect], rec->m_name, STORM_MAX_STR)) {
                s_specialUnitEffectIDs[effect] = rec->m_id;
                break;
            }
        }
    }

    return 1;
}

// VERIFY: d8c1c6a0 auto
// OFFSET: 0x006F75E0
int32_t SpecialUnitEffectsInitialize() {
    return BuildSpecialUnitEffectTable();
}

// VERIFY: 00dde46e manual
// OFFSET: 0x006FA3C0
void CEffect::Destroy() {
    while (s_destroyedEffects) {
        CEffect* effect = s_destroyedEffects;

        if (--effect->m_refCount == 0) {
            delete effect;
        }
    }

    while (s_orphanedEffects) {
        CEffect* effect = s_orphanedEffects;

        if (--effect->m_refCount == 0) {
            delete effect;
        }
    }
}

// VERIFY: 2ef1b8ec manual
// OFFSET: 0x006F74B0
void CEffect::UnLinkSelf() {
    if (this->m_prevLink) {
        *this->m_prevLink = this->m_next;
    }

    if (this->m_next) {
        this->m_next->m_prevLink = this->m_prevLink;
    }

    this->m_prevLink = nullptr;
    this->m_next = nullptr;
}

// VERIFY: 694be16d auto
// OFFSET: 0x006F75B0
const SpellVisualEffectNameRec* GetSpecialSpellVisualEffectNameRec(int32_t effect) {
    return g_spellVisualEffectNameDB.GetRecord(s_specialUnitEffectIDs[effect]);
}

// VERIFY: 582bd84a auto
// OFFSET: 0x006F75F0
void CEffect::SetEmissionRateIgnoresDistance(int32_t ignore) {
    if (!this->m_model || !this->m_model->IsLoaded(0, 0)) {
        return;
    }

    for (uint32_t i = 0; ; i++) {
        CM2Model* model = this->m_model;

        if (!(model->m_fFlags & 0x1)) {
            model->WaitForLoad(nullptr);
        }

        if (i >= model->m_shared->m_data->m_particles.m_count) {
            break;
        }

        model = this->m_model;

        if (!(model->m_fFlags & 0x1)) {
            model->WaitForLoad(nullptr);
        }

        CParticleEmitter2* emitter = model->m_particleEmitters[i];

        if (ignore) {
            emitter->m_flags |= 0x400000;
        } else {
            emitter->m_flags &= ~0x400000;
        }
    }
}

// VERIFY: be80d20e manual
// OFFSET: 0x006F76C0
void CEffect::LinkTo(CEffect** head) {
    if (this->m_prevLink) {
        *this->m_prevLink = this->m_next;
    }

    if (this->m_next) {
        this->m_next->m_prevLink = this->m_prevLink;
    }

    this->m_next = nullptr;
    this->m_prevLink = head;
    this->m_next = *head;
    *head = this;

    if (this->m_next) {
        this->m_next->m_prevLink = &this->m_next;
    }
}

// VERIFY: 166255dc manual
// OFFSET: 0x006F7850
void CEffect::DetachFromParent() {
    if (this->m_model && this->m_model->m_attachParent) {
        this->m_model->DetachFromParent();
    }
}

// VERIFY: 552c4366 auto
// OFFSET: 0x006F7870
void CEffect::SetEnabled(int32_t enabled) {
    if (!this->m_model) {
        return;
    }

    this->m_model->m_baseAlpha = enabled ? 1.0f : 0.0f;
    this->m_model->SetEmittersEnabled(enabled);
    this->m_model->SetRibbonsEnabled(enabled);
}

// VERIFY: af80ebbc auto
// OFFSET: 0x006F78B0
void CEffect::InitLightningEndpoint() {
    this->m_lightningState = 0;

    if (!this->m_model) {
        return;
    }

    uint32_t time = this->m_model->m_scene->m_time;

    if (!time) {
        time = 1;
    }

    this->m_model->m_lastAnimTime = time;
    this->SetEnabled(0);
}

// VERIFY: 71fcd0d5 auto
// OFFSET: 0x006F7900
void CEffect::ConnectToLightningThisFrame() {
    if (!this->m_lightningState && this->m_model) {
        this->m_model->m_lastAnimTime = 0;
        this->SetEnabled(1);
    }

    this->m_lightningState = 2;
}

// VERIFY: 43ed07f0 auto
// OFFSET: 0x006F97D0
void CEffect::AddFishingLine(CGObject_C* object, const WOWGUID& target) {
    CM2Model* model = object->m_worldModel;

    if (!model) {
        return;
    }

    CM2Model* line = model->m_attachList;

    while (line && line->m_attachmentId != 1) {
        line = line->m_attachNext;
    }

    this->m_lineModel = line;
    line->m_refCount++;
    this->m_lineModel->m_fFlags |= 0x20;
    this->m_lineModel->m_drawCallback = &CEffect::DrawFishingString;
    this->m_lineModel->m_drawArg = this;
    this->m_sourceGuid = object->m_obj->m_guid;
    this->m_targetGuid = target;
}

// VERIFY: 9ce5579d manual
// OFFSET: 0x006F9D70
CEffect::CEffect() {
    this->m_sxcOnGround = false;   // FlashWOW (SXC::GroundEffects)
    this->m_attachmentId = -1;
    this->m_model = nullptr;
    this->m_lineModel = nullptr;
    this->m_sourceGuid = WOWGUID();
    this->m_targetGuid = WOWGUID();
    this->m_spellId = 0;
    this->m_kitRec = nullptr;
    this->m_effectNameRec = nullptr;
    this->m_flags = 0;
    this->m_lightning[0] = nullptr;
    this->m_lightning[1] = nullptr;
    this->m_lightning[2] = nullptr;
    this->m_lightning[3] = nullptr;
    this->m_lightning[4] = nullptr;
    this->m_lightning[5] = nullptr;
    this->m_lightning[6] = nullptr;
    this->m_lightning[7] = nullptr;
    this->m_lightning[8] = nullptr;
    this->m_lightning[9] = nullptr;
    this->m_lightning[10] = nullptr;
    this->m_lightning[11] = nullptr;
    this->unused_0080 = 0;
    this->unused_0084 = 0;
    this->m_facing = 0.0f;
    this->m_lightningAttachment = -1;
    this->m_mountTransition = nullptr;
    this->m_pendingCacheId = 0;
    this->m_displayId = 0;
    this->m_itemSlot = 12;
    this->m_fadeTime = 0;
    this->m_transportGuid = WOWGUID();
    this->m_startTime = 0;
    this->m_expireTime = 0;
    this->unk_00D0 = 0;
    this->m_attachToModel = 0;
    this->m_attachToMount = 0;
    this->unused_00DC = 0;
    this->unused_00E0 = 0.0f;
    this->unused_00E4 = 0.0f;
    this->m_alpha = 0.0f;
    this->m_mapEntity = nullptr;
    this->m_refCount = 1;
    this->m_lightningRefCount = 0;
    this->m_lightningState = 0;
    this->m_attachRec = nullptr;
    this->m_prevLink = nullptr;
    this->m_next = nullptr;
}

// VERIFY: c30a71c8 auto
// OFFSET: 0x006F7A00
void CEffect::MoveToOrphanList() {
    this->LinkTo(&s_orphanedEffects);
}

// VERIFY: 1b5e24a5 manual
// OFFSET: 0x006FA390
void CEffect::Release() {
    if (this->m_refCount-- == 1) {
        delete this;
    }
}

// VERIFY: 07c58fd0 manual
// OFFSET: 0x006F7C40
void CEffect::InitFromUnit(C3Vector position, uint32_t time, int32_t spellId, const SpellVisualKitRec* kit, const SpellVisualEffectNameRec* effectName, const WOWGUID* guid, uint32_t flags, void (*callback)(CM2Model*, uint32_t, uint32_t, int32_t, uint32_t, uint64_t), uint32_t a9, const SpellVisualKitModelAttachRec* attach, WOWGUID transport) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->m_effectNameRec = effectName;
    this->m_sourceGuid = *guid;
    this->m_position = position;
    this->m_flags = flags | 0x8002;
    this->m_transportGuid = transport;
    this->m_kitRec = kit;
    this->m_spellId = spellId;
    this->m_startTime = time;
    this->m_fadeTime = a9;
    this->m_facing = unit->GetSmoothFacing();
    this->m_attachRec = attach;

    // FlashWOW: an attachment retail lays on the ground (flag 0x20; SXC::GroundEffects): on the floor under the unit instead
    // of at the unit's exact position, its flat batches painted onto the ground. Not on a transport (the position is the
    // transport's then).
    if (!transport.m_guid && SXC::GroundEffects::OnGround(attach) && SXC::GroundEffects::Place(this->m_position)) {
        this->m_sxcOnGround = true;
    }

    this->m_model = World::s_m2Scene->CreateModel(this->m_effectNameRec->m_fileName, 0);

    if (this->m_model && this->m_sxcOnGround) {
        this->m_model->m_sxcGroundEffect = true;
    }

    if (this->m_model) {
        this->m_refCount++;
        this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
        this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
        this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));

        if (this->m_flags & 0x400000) {
            this->SetEmissionRateIgnoresDistance(1);
        }
    }

    this->LinkTo(&unit->m_effectList);
}

// VERIFY: 2e373253 auto
// OFFSET: 0x006F7680
void CEffect::CreateModelFromEffect(CM2Model* model, void* arg) {
    CEffect* effect = static_cast<CEffect*>(arg);

    if (effect->m_flags & 0x400000) {
        effect->SetEmissionRateIgnoresDistance(1);
    }

    // Not in the original: FlashWOW Retail spell effects. A Retail aura model opens with its own Birth (127): the
    // Shield Wall shields fly in, then it stands (0) or holds (158) and ends with Decay (159), which 3.3.5 already
    // plays. 3.3.5's aura models have no Birth; they start straight on 0. (CGObject_C::AuraEffectHandler goes on
    // from the Birth.)
    if ((effect->m_flags & 0x1000) && model->HasSequence(127)) {
        model->SetBoneSequence(0xFFFFFFFF, 127, 0xFFFFFFFF, 0, 1.0f, 1, 1);
        return;
    }

    model->SetBoneSequence(0xFFFFFFFF, 0, 0xFFFFFFFF, 0, 1.0f, 1, 1);
}

// VERIFY: 392d7fa2 manual
// OFFSET: 0x006F7B00
void CEffect::EffectEvent(CM2Model* model, uint32_t boneId, uint32_t eventId, uint32_t data, const C3Vector* position, uint32_t time, uint64_t param) {
    CEffect* effect = reinterpret_cast<CEffect*>(static_cast<uintptr_t>(param));
    CGUnit_C* object = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(effect->m_targetGuid, TYPE_OBJECT, __FILE__, __LINE__));

    if (!object) {
        return;
    }

    if (eventId == 0x444E5324) {
        if ((object->m_obj->m_type & TYPE_UNIT) && object->IsActiveMover()) {
            SE2SoundKitProperties properties;
            properties.ResetToDefaults();

            static CVar* s_listenerAtCharacter = CVar::Lookup("Sound_ListenerAtCharacter");

            int32_t listenerAtCharacter = s_listenerAtCharacter->m_intValue;

            if (listenerAtCharacter) {
                properties.m_volumeScale = 0.64999998f;
            }

            properties.m_priority = 110;
            SI2::PlaySoundKit(data, listenerAtCharacter ? nullptr : position, &effect->m_soundKitObject, &properties, 0, nullptr, 1, 0);
        } else {
            SI2::PlaySoundKit(data, position, &effect->m_soundKitObject, nullptr, 0, nullptr, 1, 0);
        }

        if (!(effect->m_flags & 0x200000)) {
            SI2::AttachToObject(&effect->m_soundKitObject, object->m_obj->m_guid);
        }
    } else if (eventId == 0x54494824 && (object->m_obj->m_type & TYPE_UNIT)) {
        object->PlayWoundAnimKit(0);
    }
}

// VERIFY: ac84d6f6 manual
// OFFSET: 0x006F94C0
void CEffect::AddEffect(int32_t attachType, int32_t spellId, const SpellVisualKitRec* kit, const SpellVisualEffectNameRec* effectName, const WOWGUID* target, const WOWGUID* source, uint32_t flags, void (*callback)(CM2Model*, uint32_t, uint32_t, int32_t, uint32_t, uint64_t), const C3Vector* position, uint32_t a10, const SpellVisualKitModelAttachRec* attach) {
    CGObject_C* object = static_cast<CGObject_C*>(ClntObjMgrObjectPtr(*source, TYPE_OBJECT, __FILE__, __LINE__));

    if (!object) {
        return;
    }

    this->m_effectNameRec = effectName;
    CEffect::DestroyMatchingEffects(object, effectName, attachType, spellId, kit ? kit->m_id : 0, attach);

    if (attachType == -1) {
        DebugLog("**** CEffect::AddEffect called with ATTACH_NONE\n");
    }

    this->m_attachmentId = attachType;
    this->m_sourceGuid = *target;
    this->m_targetGuid = *source;
    this->m_kitRec = kit;
    this->m_fadeTime = a10;
    this->m_attachRec = attach;
    this->m_spellId = spellId;
    this->m_effectNameRec = effectName;
    this->m_flags = flags;

    if (position) {
        this->m_offset = *position;
        this->m_flags = flags | 0x10000;
    }

    LogEffectCreated(this, static_cast<CGObject_C*>(ClntObjMgrObjectPtr(*source, TYPE_OBJECT, __FILE__, __LINE__)), position);    // FlashWOW diagnostic
    this->m_model = World::s_m2Scene->CreateModel(effectName->m_fileName, 0);

    if (this->m_model) {
        this->m_refCount++;
        this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
        this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
        this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));

        if (this->m_flags & 0x400000) {
            this->SetEmissionRateIgnoresDistance(1);
        }
    }

    this->LinkTo(&object->m_effectList);
}

// VERIFY: 2eb5c934 auto
// OFFSET: 0x006F8A60
void __stdcall CEffect::DestroyMatchingEffects(CGObject_C* object, const SpellVisualEffectNameRec* effectName, int32_t attachType, int32_t spellId, int32_t kitId, const SpellVisualKitModelAttachRec* attach) {
    if (attachType == -1) {
        return;
    }

    CEffect* effect = object->m_effectList;

    while (effect) {
        CEffect* next = effect->m_next;

        if (effect->m_effectNameRec && effect->m_effectNameRec->m_id == effectName->m_id && (!effect->m_kitRec || effect->m_kitRec->m_id == kitId) && (!effect->m_attachRec || effect->m_attachRec == attach) && (!spellId || effect->m_spellId == static_cast<uint32_t>(spellId)) && effect->m_attachmentId == attachType) {
            effect->MoveToDestroyList();
        }

        effect = next;
    }
}

// VERIFY: 25c89a39 manual
// OFFSET: 0x006F7E40
void CEffect::AddSoundEffect(int32_t soundId, int32_t expireTime, int32_t spellId, const C3Vector* position, CGObject_C* object, uint32_t fadeTime) {
    if (!object) {
        return;
    }

    this->LinkTo(&object->m_effectList);
    this->m_refCount++;
    this->m_expireTime = expireTime;
    this->m_spellId = spellId;
    this->m_sourceGuid = object->m_obj->m_guid;
    this->m_fadeTime = fadeTime;

    const C3Vector* soundPosition = position;

    if (position) {
        this->m_position = *position;
    } else {
        this->m_position = object->GetPosition();
        soundPosition = &this->m_position;
    }

    SE2SoundKitProperties properties;
    properties.ResetToDefaults();

    if (this->m_flags & 0x1) {
        properties.m_loopMode = 1;
        properties.m_noRandomStart = 1;
    } else {
        properties.m_maxAudibleBehavior = 0;
        properties.m_loopMode = 2;

        if (CGUnit_C::s_activeMover == this->m_sourceGuid) {
            properties.m_priority = 110;
        }
    }

    // Not in the original: FlashWOW, a kit may have only extra sounds (SpellVisualKitSounds.dbc): none of its own
    if (soundId) {
        SI2::PlaySoundKit(soundId, soundPosition, &this->m_soundKitObject, &properties, 0, nullptr, 1, 0);

        if (!(this->m_flags & 0x200000)) {
            SI2::AttachToObject(&this->m_soundKitObject, object->m_obj->m_guid);
        }
    }

    this->m_flags |= 0x100800;

    if (this->m_kitRec && !(this->m_flags & 0x400)) {
        PlayExtraKitSounds(this);    // Not in the original: FlashWOW
    }
}

// VERIFY: 561572d5 manual
// OFFSET: 0x006F7FD0
void CEffect::AddAnimKitEffect(int32_t spellId, const SpellVisualKitRec* kit, const WOWGUID* guid, uint32_t flags, uint32_t fadeTime) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->LinkTo(&unit->m_effectList);
    this->m_refCount++;
    this->m_spellId = spellId;
    this->m_sourceGuid = *guid;
    this->m_flags |= flags | 0x800;
    this->m_kitRec = kit;
    this->m_fadeTime = fadeTime;
}

// STATIC: 0x00A32AF4
static const int32_t s_specialUnitEffectAttachments[] = { 50, 50, 17, 17, 19, 19, 19, 17, 19, 19, 34, 19, 19, 19, 19 };    // FlashWOW: + Cataclysm's 12 and 13 and the Dracthyr's 14, all at the feet (Cataclysm's 53 for 13 is the Worgen's chest)

// VERIFY: f48d6796 auto
// OFFSET: 0x006F8F40
void CEffect::ReleaseLightningRef() {
    if (--this->m_lightningRefCount == 0) {
        this->MoveToDestroyList();
    }
}

// VERIFY: e6c5c900 manual
// OFFSET: 0x006F9260
void CEffect::AddSpecialEffect(int32_t type, const WOWGUID& target, void (*callback)(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param)) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(target, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit || static_cast<uint32_t>(type) >= NUM_UNITEFFECTSPECIALS) {
        return;
    }

    int32_t attachment = s_specialUnitEffectAttachments[type];

    if (attachment == 50 || !unit->m_worldModel) {
        return;
    }

    this->m_sourceGuid = target;
    this->m_targetGuid = target;
    this->m_flags = 0;
    this->m_attachmentId = attachment;

    if (unit->m_worldModel->IsLoaded(0, 0) && !unit->m_worldModel->HasAttachment(this->m_attachmentId)) {
        this->m_attachmentId = 19;
    }

    this->m_effectNameRec = g_spellVisualEffectNameDB.GetRecord(s_specialUnitEffectIDs[type]);

    if (!this->m_effectNameRec) {    // Not in the original: FlashWOW, a special effect whose row the DBC lacks
        return;
    }

    CEffect::DestroyMatchingEffects(unit, this->m_effectNameRec, attachment, 0, 0, nullptr);
    this->m_model = World::s_m2Scene->CreateModel(this->m_effectNameRec->m_fileName, 0);

    if (this->m_model) {
        this->m_refCount++;
        this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
        this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
        this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));
    }

    this->LinkTo(&unit->m_effectList);
}

// VERIFY: 3f5d1803 manual
// OFFSET: 0x006F93A0
void CEffect::AddSpecialByPosition(int32_t type, C3Vector position, const WOWGUID* guid, uint32_t flags, void (*callback)(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param)) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->m_sourceGuid = *guid;
    this->m_position.x = position.x;
    this->m_flags = flags | 2;
    this->m_position.y = position.y;
    this->m_position.z = position.z;
    this->m_transportGuid = WOWGUID();
    this->m_effectNameRec = g_spellVisualEffectNameDB.GetRecord(s_specialUnitEffectIDs[type]);

    if (!this->m_effectNameRec) {    // Not in the original: FlashWOW, a special effect whose row the DBC lacks
        return;
    }

    this->m_model = World::s_m2Scene->CreateModel(this->m_effectNameRec->m_fileName, 0);

    if (this->m_model) {
        this->m_refCount++;
        this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
        this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
        this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));

        if (this->m_flags & 0x400000) {
            this->SetEmissionRateIgnoresDistance(1);
        }
    }

    this->LinkTo(&unit->m_effectList);
}

// VERIFY: 097c23de auto
// OFFSET: 0x006F74F0
void CEffect::ClearLightning() {
    for (uint32_t i = 0; i < sizeof(this->m_lightning) / sizeof(this->m_lightning[0]); i++) {
        if (this->m_lightning[i]) {
            LightningObjectReleaseRef(this->m_lightning[i]);
        }

        this->m_lightning[i] = nullptr;
    }
}

// VERIFY: 4c42526f auto
// OFFSET: 0x006F8600
void CEffect::ApplyItemVisualByItemId(int32_t id, const WOWGUID& guid, void* param, bool success) {
    ItemRec* item = g_itemDB.GetRecord(id);

    if (!item) {
        return;
    }

    CEffect* effect = static_cast<CEffect*>(param);
    effect->m_itemSlot = CCharacterComponent::GetItemSlotForInvType(static_cast<INVENTORY_TYPES>(item->m_inventoryType));
    effect->m_displayId = item->m_displayInfoID;
    effect->ApplyItemVisual();
}

// VERIFY: 57136c38 manual
// OFFSET: 0x006F8700
void CEffect::ClearItemVisualEffect() {
    if (!(this->m_flags & 0x80000)) {
        return;
    }

    if (this->m_itemSlot < 12) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (unit) {
            if (unit->m_characterComponent) {
                unit->m_characterComponent->RemoveItem(static_cast<ITEM_SLOT>(this->m_itemSlot));
                unit->RefreshComponentItem(this->m_itemSlot);
                CGGameUI::UnitModelUpdate(this->m_sourceGuid, 3);
            }

            this->m_itemSlot = 12;
        }
    }

    if (this->m_pendingCacheId) {
        g_itemDBCache.CancelCallback(this->m_pendingCacheId, CEffect::ApplyItemVisualByItemId, nullptr);
        this->m_pendingCacheId = 0;
    }

    this->m_flags &= 0x80000;
    this->m_itemSlot = 12;
}

// VERIFY: 9f9c444f manual
// OFFSET: 0x006F87C0
void CEffect::MoveToDestroyList() {
    this->LinkTo(&s_destroyedEffects);
    this->m_flags |= 0x900;

    if (this->m_flags & 0x4) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (unit) {
            if (this->m_attachToMount && unit->m_mountModel) {
                unit->m_mountModel->m_lastAnimTime = 0;
                this->m_attachToMount = 0;
            }

            if (this->m_attachToModel && unit->m_worldModel) {
                unit->m_worldModel->m_lastAnimTime = 0;
                this->m_attachToModel = 0;
            }

            unit->UpdateBaseAnimation(0, -1);
        }
    }

    if (SI2::IsLooping(&this->m_soundKitObject)) {
        SI2::StopSound(&this->m_soundKitObject, 0, 0.15000001f, 1);
    } else {
        SI2::Detach(&this->m_soundKitObject);
    }

    EndExtraKitSounds(this);    // Not in the original: FlashWOW (SpellVisualKitSounds.dbc)

    if (this->m_mountTransition) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (unit) {
            if (SpellVisualsIsMountTransitionFinished(this->m_mountTransition)) {
                unit->CompleteMountTransition();
            } else {
                unit->StopMountTransition();
            }

            unit->UpdateBaseAnimation(0, -1);
        }

        SpellVisualsCancelMountTransition(this->m_mountTransition);
        this->m_mountTransition = nullptr;
    }

    if (this->m_model) {
        this->m_model->SetSequenceCallback(nullptr, 0);
        this->m_model->SetEventCallback(nullptr, 0);
        this->m_model->SetLoadedCallback(nullptr, nullptr);
        CM2Model* model = this->m_model;

        if (model->m_attachParent) {
            model->m_fFlags &= ~0x80u;
        } else {
            model->m_fFlags &= ~0x8u;
        }

        if (model->m_attachParent) {
            model->m_fFlags &= ~0x20000u;
        } else {
            model->m_fFlags &= ~0x10000u;
        }

        if (this->m_model->m_attachParent) {
            this->m_model->m_fFlags |= 0x20000;
        } else {
            this->m_model->m_fFlags |= 0x10000;
        }

        this->m_model->SetEmittersEnabled(0);
    }

    this->ClearItemVisualEffect();
    this->ClearLightning();

    if (!this->m_prevLink) {
        this->m_refCount++;
    }
}

// VERIFY: 7b7099ce manual
// OFFSET: 0x006F9EC0
CEffect::~CEffect() {
    if (this->m_model) {
        if (this->m_model->m_attachParent) {
            this->m_model->DetachFromParent();
        }

        this->m_model->SetSequenceCallback(nullptr, 0);
        this->m_model->SetEventCallback(nullptr, 0);
        this->m_model->SetLoadedCallback(nullptr, nullptr);
        CM2Model* model = this->m_model;

        if (model->m_attachParent) {
            model->m_fFlags &= ~0x80u;
        } else {
            model->m_fFlags &= ~0x8u;
        }

        if (model->m_attachParent) {
            model->m_fFlags &= ~0x20000u;
        } else {
            model->m_fFlags &= ~0x10000u;
        }

        this->m_model->Release();
        this->m_model = nullptr;
    }

    if (this->m_lineModel) {
        this->m_lineModel->m_fFlags |= 0x20;
        this->m_lineModel->m_drawCallback = nullptr;
        this->m_lineModel->m_drawArg = nullptr;
        this->m_lineModel->Release();
    }

    this->UnLinkSelf();

    if (this->m_mapEntity) {
        World::ObjectDestroy(this->m_mapEntity);
    }

    if (SI2::IsLooping(&this->m_soundKitObject)) {
        SI2::StopSound(&this->m_soundKitObject, 0, 0.15000001f, 1);
    } else {
        SI2::Detach(&this->m_soundKitObject);
    }

    EndExtraKitSounds(this);    // Not in the original: FlashWOW (SpellVisualKitSounds.dbc)

    if (this->m_mountTransition) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (unit) {
            unit->StopMountTransition();
            unit->UpdateBaseAnimation(0, -1);
        }

        SpellVisualsCancelMountTransition(this->m_mountTransition);
        this->m_mountTransition = nullptr;

        if (this->m_pendingCacheId) {
            g_creatureDBCache.CancelCallback(this->m_pendingCacheId, CEffect::MountTransitionCacheCB, this);
            this->m_pendingCacheId = 0;
        }
    }

    this->ClearItemVisualEffect();
    this->ClearLightning();
}

// VERIFY: bf507d37 manual
// OFFSET: 0x006FA450
void CEffect::CleanUpStaticLists() {
    uint32_t now = FrameTime::s_curTimeMs;
    CEffect* effect = s_orphanedEffects;

    while (effect) {
        CEffect* next = effect->m_next;

        if (!effect->m_startTime || static_cast<int32_t>(now - effect->m_startTime) > 0) {
            effect->EffectUpdate();
        }

        if (effect->m_expireTime && static_cast<int32_t>(now - effect->m_expireTime) > 0) {
            effect->UnLinkSelf();

            if (effect->m_refCount-- == 1) {
                delete effect;
            }
        }

        effect = next;
    }

    effect = s_destroyedEffects;

    while (effect) {
        CEffect* next = effect->m_next;

        if (!effect->m_model || !(effect->m_model->m_fFlags & 0x400)) {
            effect->UnLinkSelf();

            if (effect->m_refCount-- == 1) {
                delete effect;
            }
        }

        effect = next;
    }
}

// VERIFY: f8d5c444 manual
// OFFSET: 0x006FA5B0
void CEffect::AddLootEffect(CGUnit_C* unit, void (*callback)(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param)) {
    this->m_sourceGuid = unit->m_obj->m_guid;
    this->m_flags = 0x8;
    this->m_attachmentId = 19;
    const SpellVisualEffectNameRec* effectName = GetSpecialSpellVisualEffectNameRec(SPECIALEFFECT_LOOTART);
    this->m_effectNameRec = effectName;
    this->m_model = World::s_m2Scene->CreateModel(effectName->m_fileName, 0);

    if (!this->m_model) {
        delete this;
        return;
    }

    if (this->m_flags & 0x400000) {
        this->SetEmissionRateIgnoresDistance(1);
    }

    this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
    this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
    this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));
    this->LinkTo(&unit->m_effectList);
    this->m_refCount++;
}

// VERIFY: 7e81c241 manual
// OFFSET: 0x006F7720
C3Vector CEffect::TransformPositionByTransport() {
    if (!this->m_transportGuid) {
        return this->m_position;
    }

    C44Matrix transport;

    if (MovementGetTransportMtxSafe(this->m_transportGuid, &transport)) {
        this->m_worldPosition = this->m_position * transport;
        return this->m_worldPosition;
    }

    this->m_position = this->m_worldPosition;
    this->m_transportGuid = WOWGUID();
    return this->m_worldPosition;
}

// VERIFY: f3d1c304 manual
// OFFSET: 0x006F7950
float __stdcall CEffect::ComputeModelScaleFromTarget(CGObject_C* object) {
    CM2Model* model = object->GetObjectModel();

    if (model && !model->IsLoaded(0, 1)) {
        return 1.0f;
    }

    float scale = 1.0f;

    if (object->m_obj->m_type & TYPE_UNIT) {
        CreatureModelDataRec* modelData = static_cast<CGUnit_C*>(object)->GetModelData();

        if (modelData) {
            scale = modelData->m_worldEffectScale;
        }
    }

    CAaBox box = model->GetBoundingBox();
    float size = box.t.x - box.b.x;
    float depth = box.t.y - box.b.y;

    if (depth <= size) {
        size = depth;
    }

    size *= 0.30000001f;

    if (size <= 1.0f) {
        return 1.0f * scale;
    }

    return size * scale;
}

// VERIFY: cd786896 auto
// OFFSET: 0x006F8040
void CEffect::AddLightning(int32_t expireTime, uint32_t spellId, const SpellVisualKitRec* kit, const WOWGUID* guid, uint32_t flags) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->LinkTo(&unit->m_effectList);
    this->m_refCount++;
    this->m_kitRec = kit;
    this->m_expireTime = expireTime;
    this->m_spellId = spellId;
    this->m_sourceGuid = *guid;
    this->m_flags = flags;
}

// VERIFY: bf2f00fc manual
// OFFSET: 0x006F84F0
void CEffect::ApplyModelAttachRecToMatrix(const SpellVisualKitModelAttachRec* attach, C44Matrix& matrix, float facing) {
    float x = matrix.d0;
    float y = matrix.d1;
    float z = matrix.d2;
    matrix.d0 = 0.0f;
    matrix.d1 = 0.0f;
    matrix.d2 = 0.0f;

    if (0.0f != attach->m_yaw) {
        matrix.RotateAroundZ(-attach->m_yaw);
    }

    if (0.0f != attach->m_pitch) {
        matrix.RotateAroundY(attach->m_pitch);
    }

    if (0.0f != attach->m_roll) {
        matrix.RotateAroundX(attach->m_roll);
    }

    if (facing == 0.0f) {
        matrix.d0 = attach->m_offset[0] + x;
        matrix.d1 = y - attach->m_offset[1];
    } else {
        float s;
        float c;
        CMath::sincos_(facing - 1.5707964f, &s, &c);
        matrix.d0 = c * attach->m_offset[1] + x - attach->m_offset[0] * s;
        matrix.d1 = c * attach->m_offset[0] + s * attach->m_offset[1] + y;
    }

    matrix.d2 = attach->m_offset[2] + z;
}

// VERIFY: 9308087b manual
// OFFSET: 0x006F8AE0
C44Matrix* CEffect::TransformPosition(C44Matrix* matrix, CGObject_C* object) {
    *matrix = C44Matrix();
    C3Vector position = this->TransformPositionByTransport();
    matrix->d0 = position.x;
    matrix->d1 = position.y;
    matrix->d2 = position.z;

    float facing = 0.0f;

    if (object) {
        if (object->m_obj->m_type & TYPE_UNIT) {
            facing = static_cast<CGUnit_C*>(object)->GetSmoothFacing();
        } else {
            facing = object->GetFacing();
        }
    }

    if (this->m_flags & 0x8000) {
        matrix->RotateAroundZ(this->m_facing);
    } else if (object) {
        matrix->RotateAroundZ(facing);
    }

    float scale = 1.0f;

    if ((this->m_flags & 0x200) && object) {
        float targetScale = CEffect::ComputeModelScaleFromTarget(object);
        scale = object->GetTrueScale() * targetScale;
    }

    if (this->m_effectNameRec) {
        float minScale = this->m_effectNameRec->m_minAllowedScale;
        float effectScale = scale * this->m_effectNameRec->m_scale;
        scale = this->m_effectNameRec->m_maxAllowedScale;

        if (effectScale < minScale) {
            scale = minScale;
        } else if (effectScale < scale) {
            scale = effectScale;
        }
    }

    if (scale <= 0.0f) {
        scale = 1.0f;
    }

    matrix->Scale(scale);

    if (this->m_attachRec) {
        CEffect::ApplyModelAttachRecToMatrix(this->m_attachRec, *matrix, (this->m_flags & 0x8000) ? this->m_facing : facing);
    }

    return matrix;
}

// Not in the original: FlashWOW diagnostic (2027-01-01). A spell's impact on a creature it kills (Starfire's on a one-shot
// wolf or harpy) floats far above the body. Every spell effect (and any effect on a dead or dying unit) goes to
// Logs\Effects.log when it is created (its attachment, a position it was given, the unit's state) and on its first
// frames: where it is against where the unit stands, and the animation playing.
static std::atomic<int> s_effectLogLines{0};
static std::unordered_map<const CEffect*, int> s_effectLogFrames;

static bool EffectLogWanted(const CEffect* effect, CGObject_C* object) {
    const bool dying = object && (object->m_obj->m_type & TYPE_UNIT) && static_cast<CGUnit_C*>(object)->IsDeadOrAttachmentDying();
    return (effect->m_spellId || dying) && s_effectLogLines.load() < 1500;
}

static void LogEffectCreated(const CEffect* effect, CGObject_C* object, const C3Vector* position) {
    if (!EffectLogWanted(effect, object)) {
        return;
    }

    s_effectLogLines++;
    const bool unit = object && (object->m_obj->m_type & TYPE_UNIT);
    const C3Vector stands = object ? object->GetPosition() : C3Vector{ 0.0f, 0.0f, 0.0f };
    char given[96] = "no position";

    if (position) {
        SStrPrintf(given, sizeof(given), "given position (%.2f %.2f %.2f)", position->x, position->y, position->z);
    }

    Blizzard::Log::Printf(1, "Logs/Effects.log",
        "spell %u created: %s, kit %d, attachment %d, %s; on unit (%.2f %.2f %.2f)%s\n",
        effect->m_spellId, effect->m_effectNameRec ? effect->m_effectNameRec->m_fileName : "?",
        effect->m_kitRec ? effect->m_kitRec->m_id : 0, effect->m_attachmentId, given, stands.x, stands.y, stands.z,
        unit && static_cast<CGUnit_C*>(object)->IsDeadOrAttachmentDying() ? ", dead or dying" : "");
}

static void LogEffectFrame(const CEffect* effect, CGObject_C* object, CM2Model* parent, const char* how) {
    if (!EffectLogWanted(effect, object) || s_effectLogFrames[effect]++ >= 3) {
        return;
    }

    s_effectLogLines++;
    const bool unit = (object->m_obj->m_type & TYPE_UNIT) != 0;
    const C3Vector at = effect->m_position;
    const C3Vector stands = object->GetPosition();
    const uint32_t anim = unit ? static_cast<CGUnit_C*>(object)->GetCurrentTorsoAnimId() : 0;
    Blizzard::Log::Printf(1, "Logs/Effects.log",
        "spell %u frame %d (%s): %s at attachment %d on %s: effect (%.2f %.2f %.2f), unit (%.2f %.2f %.2f), up %.2f; "
        "animation %u%s\n",
        effect->m_spellId, s_effectLogFrames[effect], how, effect->m_effectNameRec ? effect->m_effectNameRec->m_fileName : "?",
        effect->m_attachmentId, parent && parent->m_shared ? parent->m_shared->m_fileName : "?",
        at.x, at.y, at.z, stands.x, stands.y, stands.z, at.z - stands.z, anim,
        unit && static_cast<CGUnit_C*>(object)->IsDeadOrAttachmentDying() ? ", dead or dying" : "");
}

// VERIFY: 03a1abb4 manual
// OFFSET: 0x006F8C50
int32_t CEffect::UpdateAttachment() {
    if (this->m_attachmentId == -1) {
        if (this->m_model && this->m_model->m_attachParent) {
            this->m_model->DetachFromParent();
        }

        if (CGObject_C* placed = ClntObjMgrObjectPtr(this->m_targetGuid ? this->m_targetGuid : this->m_sourceGuid, TYPE_OBJECT, __FILE__, __LINE__)) {
            LogEffectFrame(this, placed, placed->m_worldModel, "in the world");    // FlashWOW diagnostic
        }

        return 1;
    }

    CGObject_C* object;

    if (this->m_targetGuid) {
        object = ClntObjMgrObjectPtr(this->m_targetGuid, TYPE_OBJECT, __FILE__, __LINE__);
    } else if (this->m_sourceGuid) {
        object = ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_OBJECT, __FILE__, __LINE__);
    } else {
        object = nullptr;
    }

    if (!object) {
        if (this->m_model && this->m_model->m_attachParent) {
            this->m_model->DetachFromParent();
        }

        return 0;
    }

    CM2Model* parent = object->m_worldModel;

    if (parent && !parent->IsLoaded(0, 0)) {
        DebugLog("**** CEffect::UpdateAttachment() called before %s finished loading\n", parent->m_shared->m_fileNameWithoutPath);

        if (this->m_model && this->m_model->m_attachParent) {
            this->m_model->DetachFromParent();
        }

        this->MoveToDestroyList();
        return 0;
    }

    CreatureModelDataRec* modelData = (object->m_obj->m_type & TYPE_UNIT) ? static_cast<CGUnit_C*>(object)->GetModelData() : nullptr;

    if ((this->m_attachmentId == 2 || this->m_attachmentId == 1) && modelData) {
        CreatureModelDataRec* data = static_cast<CGUnit_C*>(object)->GetModelData();

        if (data && (data->m_flags & 0x10)) {
            this->DetachFromParent();
            return 0;
        }
    }

    if (!parent || !parent->HasAttachment(this->m_attachmentId)) {
        if (this->m_model && this->m_model->m_attachParent) {
            this->m_model->DetachFromParent();
        }

        this->MoveToDestroyList();
        return 0;
    }

    float scale = 1.0f;

    if (modelData) {
        scale = modelData->m_attachedEffectScale;
    }

    const float modelScale = scale;    // FlashWOW: the model's own, for the ModelAttach offset below

    if (this->m_effectNameRec) {
        scale *= this->m_effectNameRec->m_scale;
        float effectScale = scale;
        float worldScale = parent->GetAttachmentWorldScale(this->m_attachmentId) * scale;

        if (worldScale > 0.000001f) {
            if (this->m_effectNameRec->m_maxAllowedScale < worldScale) {
                scale = effectScale / worldScale * this->m_effectNameRec->m_maxAllowedScale;
            } else if (this->m_effectNameRec->m_minAllowedScale > worldScale) {
                scale = this->m_effectNameRec->m_minAllowedScale / worldScale * effectScale;
            }
        }
    }

    if (this->m_model && (1.0f != scale || this->m_attachRec)) {
        C44Matrix transform;

        if (this->m_attachRec) {
            CEffect::ApplyModelAttachRecToMatrix(this->m_attachRec, transform, 0.0f);

            // Not in the original: FlashWOW. The offset shrinks with the model's AttachedEffectScale as the effect does:
            // a small race's Sprint trail sits as far from its back as a Human's does from theirs, for its size.
            transform.d0 *= modelScale;
            transform.d1 *= modelScale;
            transform.d2 *= modelScale;
        }

        transform.Scale(scale);
        this->m_model->SetWorldTransform(transform);
    }

    if (this->m_flags & 0x10000) {
        if (this->m_model && (this->m_model->m_attachParent != parent || this->m_model->m_attachmentId != static_cast<uint32_t>(this->m_attachmentId))) {
            this->DetachFromParent();
            this->m_model->AttachToParent(parent, this->m_attachmentId, &this->m_offset, 0);
        }

        this->m_position = this->m_offset;
    } else {
        if (this->m_model && (this->m_model->m_attachParent != parent || this->m_model->m_attachmentId != static_cast<uint32_t>(this->m_attachmentId))) {
            this->DetachFromParent();
            this->m_model->AttachToParent(parent, this->m_attachmentId, nullptr, 0);
        }

        this->m_position = parent->GetAttachmentPosition(this->m_attachmentId);
    }

    LogEffectFrame(this, object, parent, (this->m_flags & 0x10000) ? "attached, offset by the given position" : "attached");    // FlashWOW diagnostic
    this->m_transportGuid = WOWGUID();

    if (this->m_flags & 0x2000000) {
        this->m_model->m_fFlags |= 0x100000;
    }

    object->SetBoundsDirty();
    return 1;
}

// VERIFY: a7cc6925 manual
// OFFSET: 0x006FA050
void CEffect::EffectUpdate() {
    if (!(this->m_flags & 0x900)) {
        this->PostInitialize();
    }

    if ((this->m_flags & 0x40000) && this->m_lightningState > 0 && !--this->m_lightningState && this->m_model) {
        this->m_model->m_baseAlpha = 0.0f;
        this->m_model->SetEmittersEnabled(0);
        this->m_model->SetRibbonsEnabled(0);
    }

    if ((this->m_flags & 0x4000) || ((this->m_flags & 0x2) && this->m_transportGuid)) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (unit && this->m_mapEntity && this->m_model) {
            if (this->m_flags & 0x4000) {
                this->m_position = unit->GetRawPosition();

                if (unit->m_movement->m_flags & 0x40000000) {
                    this->m_position.z -= unit->m_unit->m_unitFieldHoverheight;
                }

                this->m_transportGuid.m_guid = unit->GetTransportGUID();

                // FlashWOW: a ground effect following its unit stays on the floor under it (SXC::GroundEffects).
                if (this->m_sxcOnGround && !this->m_transportGuid.m_guid) {
                    SXC::GroundEffects::Place(this->m_position);
                }
            }

            C44Matrix transform;
            this->TransformPosition(&transform, unit);
            CAaBox box;
            CAaSphere sphere;
            C3Vector light;

            if (this->m_model->IsLoaded(0, 0)) {
                box = this->m_model->GetBoundingBox();
                sphere = this->m_model->GetBoundingSphere();
                light = sphere.c;
            }

            light.z = 1.0f;
            this->m_model->m_fFlags |= 0x8000;
            this->m_model->m_worldTransform = transform;
            C44Matrix world = this->m_model->m_worldTransform;
            CMap::ObjectUpdate(this->m_mapEntity, world, box, sphere, light, false, 0xFFFFFFFF);
        }
    }

    if ((this->m_flags & 0x4) && this->m_expireTime && static_cast<int32_t>(FrameTime::s_curTimeMs - this->m_expireTime) > 0) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

        if (!unit) {
            return;
        }

        if (this->m_attachToMount && unit->m_mountModel) {
            unit->m_mountModel->m_lastAnimTime = 0;
            this->m_attachToMount = 0;
        }

        if (this->m_attachToModel && unit->m_worldModel) {
            unit->m_worldModel->m_lastAnimTime = 0;
            this->m_attachToModel = 0;
        }

        unit->UpdateBaseAnimation(0, -1);
        this->MoveToDestroyList();
    } else if (this->unk_00D0 && static_cast<int32_t>(FrameTime::s_curTimeMs - this->unk_00D0) > 0) {
        CGObject_C* object = ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_OBJECT, __FILE__, __LINE__);

        if (!object) {
            return;
        }

        object->m_scaleChangeTime = 0;
        object->m_scaleModifier = 1.0f;
        this->MoveToDestroyList();
    } else if (!(this->m_flags & 0x20) && this->m_expireTime && static_cast<int32_t>(FrameTime::s_curTimeMs - this->m_expireTime) > 0) {
        this->MoveToDestroyList();
    }

    // A sound kit's effect lasts while its sounds play (FlashWOW: its extra sounds too, a delayed one still to come)
    if ((this->m_flags & 0x100000) && !SI2::IsPlaying(&this->m_soundKitObject) && !ExtraKitSoundsPlaying(this)) {
        this->MoveToDestroyList();
    }
}

// VERIFY: eb25cf59 manual
// OFFSET: 0x006F8970
void CEffect::UpdateWorldObject(float elapsed, uint32_t flags) {
    if ((!this->m_startTime || static_cast<int32_t>(FrameTime::s_curTimeMs - this->m_startTime) > 0) && this->m_model) {
        this->m_model->SetAnimating(1);

        if (!(this->m_flags & 0x100) && this->m_model->IsLoaded(0, 0)) {
            CM2Model* model = this->m_model;
            CM2Model* parent = model->m_attachParent;
            uint32_t visible = flags & 1;

            if (parent) {
                model->m_fFlags = (model->m_fFlags & ~0x80u) | (visible << 7);
            } else {
                model->m_fFlags = (model->m_fFlags & ~0x8u) | (visible << 3);
            }

            if (parent) {
                model->m_fFlags = (model->m_fFlags & ~0x20000u) | (visible << 17);
            } else {
                model->m_fFlags = (model->m_fFlags & ~0x10000u) | (visible << 16);
            }

            this->m_startTime = 0;
        }
    }

    if (this->m_expireTime && static_cast<int32_t>(FrameTime::s_curTimeMs - this->m_expireTime) > 0) {
        this->MoveToDestroyList();
    }
}

// Not in the original: FlashWOW, a kit sound by the unit's sex. A kit holds one sound; these kits play one for a male
// and another for a female (Running Wild's precast growl: the Worgen's own, retail's male and female aggro sounds).
struct SexKitSound {
    int32_t kit;
    int32_t male;
    int32_t female;
};

static const SexKitSound kSexKitSounds[] = {
    { 991169, 999722, 999723 },     // Running Wild, precast
};

// The sound the kit plays on `effect`'s unit: its own, or its row's for the unit's sex.
static int32_t KitSoundFor(const CEffect* effect) {
    const SpellVisualKitRec* kit = effect->m_kitRec;

    if (!kit) {
        return 0;
    }

    for (const SexKitSound& entry : kSexKitSounds) {
        if (entry.kit != kit->m_id) {
            continue;
        }

        const WOWGUID guid = effect->m_targetGuid ? effect->m_targetGuid : effect->m_sourceGuid;
        CGUnit_C* unit = guid ? static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__)) : nullptr;

        if (unit) {
            return unit->m_unit->m_unitFieldBytes0[2] ? entry.female : entry.male;
        }
    }

    return kit->m_soundID;
}

// Not in the original: FlashWOW. Extra sounds a kit plays alongside its own (SpellVisualKitSounds.dbc: kit, sound): the
// layers Retail stacks on one moment (Wing Buffet's cast: the cast, a gust, wing beats). Each plays like the kit's own
// sound, and stops with the kit as its own does (a looping one, on a state kit, lasts as long as the aura).
//
// DBFilesClient\SpellVisualKitSounds.dbc: ID, Name (a string, for people: what the row is), SpellVisualKitID,
// SoundEntriesID, Flags (0 for now), DelayMs (after the kit starts: a footfall in its animation), FadeInMs, FadeOutMs (a
// looping sound's, as the kit ends; else the kits' 150), Voice, ChancePercent. Voice (FlashWOW race shouts): instead of
// SoundEntriesID (0), the line of the casting player's own voice (RaceVoiceSounds.dbc, by the race shown and the voice's
// sex): 1 battle shout, 2 charge, 3 melee wind-up, 4 caster wind-up, 5 caster release, 6 taunt; or from the caster's
// own CreatureSoundData (the grunts its melee swings make): 7 exertion, 8 critical exertion, Retail's voice for a spell
// going off. Only players voice them. ChancePercent: how often the row plays, 1-99 (0 or 100: always), each client rolling its own. Optional, and not one of the
// client's own tables (DBClient.cpp's list is the original client's, which WarcraftXL core binds by address): read
// here, once, the first time a kit plays its sounds. Without the file, kits play only their own sound.
class SpellVisualKitSoundsRec {
    public:
    static const int32_t s_numColumns = 10;
    static const int32_t s_rowSize = 40;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ const char* m_name;
    /* 0008 */ int32_t m_spellVisualKitID;
    /* 000C */ int32_t m_soundEntriesID;
    /* 0010 */ int32_t m_flags;
    /* 0014 */ int32_t m_delayMs;
    /* 0018 */ int32_t m_fadeInMs;
    /* 001C */ int32_t m_fadeOutMs;
    /* 0020 */ int32_t m_voice;
    /* 0024 */ int32_t m_chancePercent;

    static const char* GetFilename() {
        return "DBFilesClient\\SpellVisualKitSounds.dbc";
    }

    bool Read(SFileImpl* file, const char* stringBuffer) {
        uint32_t nameOfs = 0;
        int32_t read = SFileReadFile(file, &this->m_id, sizeof(this->m_id), nullptr, nullptr, 0) ? 1 : 0;
        read &= SFileReadFile(file, &nameOfs, sizeof(nameOfs), nullptr, nullptr, 0) ? 1 : 0;

        for (int32_t* field : { &this->m_spellVisualKitID, &this->m_soundEntriesID, &this->m_flags, &this->m_delayMs,
            &this->m_fadeInMs, &this->m_fadeOutMs, &this->m_voice, &this->m_chancePercent }) {
            read &= SFileReadFile(file, field, sizeof(*field), nullptr, nullptr, 0) ? 1 : 0;
        }

        this->m_name = stringBuffer ? &stringBuffer[nameOfs] : "";
        return read != 0;
    }
};

// Not in the original: FlashWOW race shouts. Each race's voice lines, by the voice's sex (the battle shout, charge and
// wind-ups a kit asks for: SpellVisualKitSounds.dbc's Voice). DBFilesClient\RaceVoiceSounds.dbc: ID, RaceID, then a male
// and a female SoundEntriesID for each line in Voice order: BattleShout, Charge, MeleeWindup, CasterWindup, CasterRelease,
// Taunt (0: none). Optional, read like SpellVisualKitSounds.dbc. Retail keeps these with each body's CreatureSoundData
// (WindupSoundID, WindupCriticalSoundID for the caster's, ChargeSoundID, BattleShoutSoundID, TauntSoundID).
static constexpr int32_t kVoiceLines = 6;
// Lines past RaceVoiceSounds.dbc's, from the caster's CreatureSoundData: 7 its exertion, 8 its critical exertion.
static constexpr int32_t kVoiceExertion = 7;
static constexpr int32_t kVoiceExertionCritical = 8;
static constexpr int32_t kVoiceLast = kVoiceExertionCritical;

class RaceVoiceSoundsRec {
    public:
    static const int32_t s_numColumns = 2 + kVoiceLines * 2;
    static const int32_t s_rowSize = s_numColumns * 4;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_raceID;
    /* 0008 */ int32_t m_soundID[kVoiceLines][2];  // [line][sex]

    static const char* GetFilename() {
        return "DBFilesClient\\RaceVoiceSounds.dbc";
    }

    bool Read(SFileImpl* file, const char*) {
        return SFileReadFile(file, &this->m_id, s_rowSize, nullptr, nullptr, 0) != 0;
    }
};

// The voice line's sound for a race and sex, or 0.
static int32_t RaceVoiceSound(uint32_t race, uint32_t sex, int32_t voice) {
    static std::unordered_map<uint32_t, const RaceVoiceSoundsRec*> s_byRace;
    static bool s_built = false;

    if (!s_built) {
        s_built = true;
        static WowClientDB<RaceVoiceSoundsRec> s_db;
        SFileImpl* file = nullptr;

        if (SFile::OpenEx(nullptr, RaceVoiceSoundsRec::GetFilename(), 0x20000, &file)) {
            SFileCloseFile(file);
            s_db.Load(__FILE__, __LINE__);
        }

        for (int32_t i = 0; i < s_db.m_numRecords; i++) {
            s_byRace[static_cast<uint32_t>(s_db.m_records[i].m_raceID)] = &s_db.m_records[i];
        }
    }

    const auto found = s_byRace.find(race);

    if (found == s_byRace.end() || voice < 1 || voice > kVoiceLines || sex > 1) {
        return 0;
    }

    return found->second->m_soundID[voice - 1][sex];
}

struct KitExtraSound {
    int32_t soundId;        // 0 for a voice line
    uint32_t delayMs;
    float fadeIn;           // seconds
    float fadeOut;
    int32_t voice;          // FlashWOW race shouts: the line of the caster's voice (RaceVoiceSound), 0 for soundId
    int32_t chancePercent;  // 1-99, else always
};

struct KitExtraSoundObject {
    std::unique_ptr<SE2SoundKitObject> object;
    float fadeOut;
};

struct KitExtraSoundPending {
    KitExtraSound sound;
    uint32_t at;            // FrameTime ms
};

static std::unordered_map<int32_t, std::vector<KitExtraSound>> s_kitExtraSounds;
static bool s_kitExtraSoundsBuilt = false;
static std::unordered_map<const CEffect*, std::vector<KitExtraSoundObject>> s_kitExtraSoundObjects;
static std::unordered_map<CEffect*, std::vector<KitExtraSoundPending>> s_kitExtraSoundsPending;
static constexpr float kKitSoundStopFade = 0.15000001f;      // the kits' own (CEffect::Release)

static const std::vector<KitExtraSound>* KitExtraSounds(int32_t kitId) {
    if (!s_kitExtraSoundsBuilt) {
        s_kitExtraSoundsBuilt = true;

        // A missing table is fatal to WowClientDB::Load: read it only if the patch has it
        static WowClientDB<SpellVisualKitSoundsRec> s_db;
        SFileImpl* file = nullptr;

        if (SFile::OpenEx(nullptr, SpellVisualKitSoundsRec::GetFilename(), 0x20000, &file)) {
            SFileCloseFile(file);
            s_db.Load(__FILE__, __LINE__);
        }

        for (int32_t i = 0; i < s_db.m_numRecords; i++) {
            const SpellVisualKitSoundsRec* rec = &s_db.m_records[i];

            const bool voice = rec->m_voice >= 1 && rec->m_voice <= kVoiceLast;

            if (rec->m_spellVisualKitID > 0 && (rec->m_soundEntriesID > 0 || voice)) {
                s_kitExtraSounds[rec->m_spellVisualKitID].push_back({ voice ? 0 : rec->m_soundEntriesID,
                    static_cast<uint32_t>(rec->m_delayMs > 0 ? rec->m_delayMs : 0),
                    rec->m_fadeInMs > 0 ? rec->m_fadeInMs / 1000.0f : 0.0f,
                    rec->m_fadeOutMs > 0 ? rec->m_fadeOutMs / 1000.0f : kKitSoundStopFade,
                    voice ? rec->m_voice : 0, rec->m_chancePercent });
            }
        }
    }

    const auto found = s_kitExtraSounds.find(kitId);
    return found != s_kitExtraSounds.end() ? &found->second : nullptr;
}

// FlashWOW race shouts: the voice line's sound for the player the kit plays on (the caster, for its precast and cast kits),
// by the race shown (a Gilnean or Visage its own, a disguise its look's: GetDisplayRace) and the voice's sex. 0 for
// anyone else, or a race without that line.
static int32_t VoiceSoundFor(const CEffect* effect, int32_t voice) {
    const WOWGUID guid = effect->m_targetGuid ? effect->m_targetGuid : effect->m_sourceGuid;
    CGUnit_C* unit = guid ? static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_PLAYER, __FILE__, __LINE__)) : nullptr;

    if (!unit) {
        return 0;
    }

    // The grunts: the same CreatureSoundData its melee swings use, so they match whatever the body shown sounds like.
    if (voice == kVoiceExertion || voice == kVoiceExertionCritical) {
        const CreatureSoundDataRec* soundData = unit->GetSoundData();
        return !soundData ? 0 : voice == kVoiceExertion ? soundData->m_soundExertionID : soundData->m_soundExertionCriticalID;
    }

    return RaceVoiceSound(unit->GetDisplayRace(), unit->GetVoiceSex(), voice);
}

static void StartExtraKitSound(CEffect* effect, const KitExtraSound& sound) {
    const int32_t soundId = sound.voice ? VoiceSoundFor(effect, sound.voice) : sound.soundId;

    if (soundId <= 0) {
        return;
    }

    KitExtraSoundObject played { std::make_unique<SE2SoundKitObject>(), sound.fadeOut };
    effect->PlayKitSound(soundId, played.object.get(), sound.fadeIn, true);
    s_kitExtraSoundObjects[effect].push_back(std::move(played));
}

// A row with a chance plays that often (FlashWOW: a caster's occasional wind-up).
static bool RollKitSoundChance(int32_t percent) {
    if (percent <= 0 || percent >= 100) {
        return true;
    }

    static std::mt19937 s_random(std::random_device {}());
    return static_cast<int32_t>(s_random() % 100) < percent;
}

static void PlayExtraKitSounds(CEffect* effect) {
    const std::vector<KitExtraSound>* sounds = KitExtraSounds(effect->m_kitRec->m_id);

    if (!sounds) {
        return;
    }

    for (const KitExtraSound& sound : *sounds) {
        if (!RollKitSoundChance(sound.chancePercent)) {
            continue;
        }

        if (sound.delayMs) {
            s_kitExtraSoundsPending[effect].push_back({ sound, FrameTime::s_curTimeMs + sound.delayMs });
        } else {
            StartExtraKitSound(effect, sound);
        }
    }
}

// Not in the original: FlashWOW. Whether a kit has extra sounds: a kit with no model and no sound of its own still makes
// its sound effect for them (CGUnit_C::PlaySpellVisualKit_PlayAnims).
bool KitHasExtraSounds(int32_t kitId) {
    return KitExtraSounds(kitId) != nullptr;
}

static bool ExtraKitSoundsPlaying(CEffect* effect) {
    if (s_kitExtraSoundsPending.count(effect)) {
        return true;
    }

    const auto found = s_kitExtraSoundObjects.find(effect);

    if (found == s_kitExtraSoundObjects.end()) {
        return false;
    }

    for (KitExtraSoundObject& played : found->second) {
        if (SI2::IsPlaying(played.object.get())) {
            return true;
        }
    }

    return false;
}

// Each frame (CGUnit_C::PreAnimate, the active player's): delayed extra sounds whose moment came, while their kit lasts.
void UpdateDelayedKitSounds() {
    for (auto it = s_kitExtraSoundsPending.begin(); it != s_kitExtraSoundsPending.end();) {
        std::vector<KitExtraSoundPending>& pending = it->second;

        for (size_t i = 0; i < pending.size();) {
            if (static_cast<int32_t>(FrameTime::s_curTimeMs - pending[i].at) >= 0) {
                const KitExtraSound sound = pending[i].sound;
                pending.erase(pending.begin() + i);
                StartExtraKitSound(it->first, sound);
            } else {
                i++;
            }
        }

        it = pending.empty() ? s_kitExtraSoundsPending.erase(it) : std::next(it);
    }
}

// As the kit's own sound ends with the kit: a looping one stops, any other plays out.
static void EndExtraKitSounds(const CEffect* effect) {
    s_kitExtraSoundsPending.erase(const_cast<CEffect*>(effect));    // a delayed one whose kit ended first: never
    const auto found = s_kitExtraSoundObjects.find(effect);

    if (found == s_kitExtraSoundObjects.end()) {
        return;
    }

    for (KitExtraSoundObject& played : found->second) {
        if (SI2::IsLooping(played.object.get())) {
            SI2::StopSound(played.object.get(), 0, played.fadeOut, 1);
        } else {
            SI2::Detach(played.object.get());
        }
    }

    s_kitExtraSoundObjects.erase(found);
}

// VERIFY: d4130505 manual
// OFFSET: 0x006F9840
void CEffect::PostInitialize() {
    if (this->m_model && !this->m_model->IsLoaded(0, 0)) {
        return;
    }

    this->m_flags |= 0x800;
    const int32_t soundId = KitSoundFor(this);      // FlashWOW: by sex for some kits (kSexKitSounds)
    int32_t hasSound = !(this->m_flags & 0x400) && this->m_kitRec && soundId && soundId != -1;

    if ((this->m_flags & 0x2) && !this->m_mapEntity && this->m_model) {
        CGObject_C* source = ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_OBJECT, __FILE__, __LINE__);
        C44Matrix transform;
        C44Matrix* matrix = this->TransformPosition(&transform, source);
        this->m_model->m_fFlags |= 0x8000;
        this->m_model->m_worldTransform = *matrix;
        C44Matrix world = this->m_model->m_worldTransform;
        this->m_mapEntity = CMap::ObjectCreateStatic(this->m_model, world, &CGWorldFrame::SpellEffectEnumProc, nullptr, reinterpret_cast<uintptr_t>(this));
        CAaBox box;
        CAaSphere sphere;
        C3Vector light;

        if (this->m_model->IsLoaded(0, 0)) {
            box = this->m_model->GetBoundingBox();
            sphere = this->m_model->GetBoundingSphere();
            light = sphere.c;
        }

        light.z = 1.0f;
        world = this->m_model->m_worldTransform;
        CMap::ObjectUpdate(this->m_mapEntity, world, box, sphere, light, false, 0xFFFFFFFF);
        int32_t animating = !this->m_startTime || static_cast<int32_t>(FrameTime::s_curTimeMs - this->m_startTime) > 0;
        this->m_model->SetAnimating(animating);
        CM2Model* model = this->m_model;
        CM2Model* parent = model->m_attachParent;
        uint32_t visible = animating & 1;

        if (parent) {
            model->m_fFlags = (model->m_fFlags & ~0x80u) | (visible << 7);
        } else {
            model->m_fFlags = (model->m_fFlags & ~0x8u) | (visible << 3);
        }

        if (parent) {
            model->m_fFlags = (model->m_fFlags & ~0x20000u) | (visible << 17);
        } else {
            model->m_fFlags = (model->m_fFlags & ~0x10000u) | (visible << 16);
        }
    }

    SpellRec spell;

    if (this->m_spellId && g_spellDB.GetRecord(this->m_spellId, &spell) && (spell.m_attributesExE & 0x40000000)) {
        this->m_model->m_fFlags |= 0x4;
    }

    if (!this->UpdateAttachment()) {
        return;
    }

    if ((this->m_flags & 0x10) && this->m_kitRec && this->m_kitRec->m_shakeID > 0) {
        C3Vector position = this->TransformPositionByTransport();
        SpellVisualsPlayCameraShakeID(this->m_kitRec->m_shakeID, &position);
    }

    // FlashWOW: the kit's own sound, then its extra sounds (SpellVisualKitSounds.dbc)
    if (hasSound) {
        this->PlayKitSound(soundId, &this->m_soundKitObject);
    }

    if (!(this->m_flags & 0x400) && this->m_kitRec) {
        PlayExtraKitSounds(this);
    }
}

// Not in the original: FlashWOW. PostInitialize's kit sound, played into `handle`: the kit's own, or an extra one
// (SpellVisualKitSounds.dbc), each on the kit's unit as the original played the kit's sound.
void CEffect::PlayKitSound(int32_t soundId, SE2SoundKitObject* handle, float fadeIn, bool ownLoop) {
    CGObject_C* object = nullptr;

    if (this->m_targetGuid) {
        object = ClntObjMgrObjectPtr(this->m_targetGuid, TYPE_OBJECT, __FILE__, __LINE__);
    } else if (this->m_sourceGuid && !(this->m_flags & 0x2000)) {
        object = ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_OBJECT, __FILE__, __LINE__);
    }

    SE2SoundKitProperties properties;
    properties.ResetToDefaults();

    if (fadeIn > 0.0f) {
        properties.m_fadeInTime = fadeIn;    // FlashWOW: SpellVisualKitSounds.dbc's FadeInMs
    }
    int32_t focus = CGObject_C::GetFocusObject() == object;
    static CVar* s_listenerAtCharacter = CVar::Lookup("Sound_ListenerAtCharacter");
    int32_t listenerAtCharacter = 0;

    if (focus && s_listenerAtCharacter->m_intValue && !(this->m_flags & 0x200000)) {
        listenerAtCharacter = 1;
    }

    if (focus || this->m_sourceGuid == CGUnit_C::s_activeMover) {
        properties.m_priority = 110;
    }

    if (CGGameUI::SequenceMusicIsPlaying()) {
        return;
    }

    if (this->m_flags & 0x1) {
        if (!object) {
            C3Vector position = this->TransformPositionByTransport();
            SI2::PlaySoundKit(soundId, &position, handle, fadeIn > 0.0f ? &properties : nullptr, 0, nullptr, 1, 0);
            return;
        }

        C3Vector position = object->GetPosition();

        if (this->m_flags & 0x1000) {
            properties.m_streaming = true;
            properties.m_maxAudibleBehavior = 0;
        }

        properties.m_noRandomStart = 1;
        SI2::PlaySoundKit(soundId, &position, handle, &properties, 0, nullptr, 1, 0);

        if (!(this->m_flags & 0x200000)) {
            SI2::AttachToObject(handle, object->m_obj->m_guid);
        }

        return;
    }

    C3Vector position = C3Vector();
    const C3Vector* soundPosition = nullptr;
    properties.m_loopMode = ownLoop ? 0 : 2;    // FlashWOW: an extra sound loops if its SoundEntries row says so (0x200)
    properties.m_maxAudibleBehavior = 0;

    if (listenerAtCharacter) {
        properties.m_volumeScale = 0.64999998f;
    } else {
        position = this->TransformPositionByTransport();
        soundPosition = &position;
    }

    SI2::PlaySoundKit(soundId, soundPosition, handle, &properties, 0, nullptr, 1, 0);

    if (!listenerAtCharacter && !(this->m_flags & 0x200000) && object) {
        SI2::AttachToObject(handle, object->m_obj->m_guid);
    }
}

// VERIFY: 5e1b1086 auto
// OFFSET: 0x006F7480
static void MountTransitionSequenceCB(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param) {
    if (sequenceId != 127) {
        return;
    }

    CEffect* effect = reinterpret_cast<CEffect*>(static_cast<uintptr_t>(param));

    if (effect->m_mountTransition) {
        SpellVisualsFlagMountTransitionFinished(effect->m_mountTransition);
    }
}

// VERIFY: 84fadc9f auto
// OFFSET: 0x006F7D60
void CEffect::InitAtPosition(int32_t spellId, const SpellVisualKitRec* kit, const SpellVisualEffectNameRec* effectName, uint32_t flags, void (*callback)(CM2Model*, uint32_t, uint32_t, int32_t, uint32_t, uint64_t), const C3Vector* position, uint32_t a8, WOWGUID transport) {
    this->m_effectNameRec = effectName;
    this->m_attachmentId = -1;
    this->m_sourceGuid = WOWGUID();
    this->m_targetGuid = WOWGUID();
    this->m_position = *position;
    this->m_transportGuid = transport;
    this->m_spellId = spellId;
    this->m_kitRec = kit;
    this->m_effectNameRec = effectName;
    this->m_flags = flags | 0x2;
    this->m_fadeTime = a8;
    this->m_model = World::s_m2Scene->CreateModel(effectName->m_fileName, 0);

    if (this->m_model) {
        this->m_refCount++;
        this->m_model->SetLoadedCallback(&CEffect::CreateModelFromEffect, this);
        this->m_model->SetSequenceCallback(reinterpret_cast<void*>(callback), reinterpret_cast<uintptr_t>(this));
        this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));

        if (this->m_flags & 0x400000) {
            this->SetEmissionRateIgnoresDistance(1);
        }
    }

    this->LinkTo(&s_orphanedEffects);
}

// VERIFY: a5956734 auto
// OFFSET: 0x006F80B0
void CEffect::CreateProceduralEffectImpl(int32_t expireTime, float param, uint32_t spellId, const SpellVisualKitRec* kit, const WOWGUID* guid, uint32_t flags) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->LinkTo(&unit->m_effectList);
    this->m_refCount++;

    if (unit->m_mountModel && unit->m_mountModel->IsLoaded(0, 0)) {
        this->m_attachToMount = unit->m_mountModel->m_lastAnimTime == 0;

        if (param > 0.0f) {
            uint32_t duration = static_cast<uint32_t>(param * 1000.0f);
            uint32_t animId = unit->GetCurrentTorsoAnimId();
            M2SequenceInfo info;
            info.Clear();
            unit->m_mountModel->GetSequenceInfo(animId, 0, info);

            if (info.m_duration < duration) {
                duration = info.m_duration;
            }

            unit->SetBoneSequenceTimeRecursive(unit->m_mountModel, 0xFFFFFFFF, duration, 0);
        }

        unit->UpdateBoneSequenceFlags(unit->m_mountModel, 1, 0);
    } else {
        this->m_attachToMount = 1;
    }

    if (unit->m_worldModel && unit->m_worldModel->IsLoaded(0, 0)) {
        this->m_attachToModel = unit->m_worldModel->m_lastAnimTime == 0;

        if (param > 0.0f) {
            uint32_t duration = static_cast<uint32_t>(param * 1000.0f);
            uint32_t animId = unit->GetCurrentTorsoAnimId();
            M2SequenceInfo info;
            info.Clear();
            unit->m_worldModel->GetSequenceInfo(animId, 0, info);

            if (info.m_duration < duration) {
                duration = info.m_duration;
            }

            unit->SetBoneSequenceTimeRecursive(unit->m_worldModel, 0xFFFFFFFF, duration, 0);
        }

        unit->UpdateBoneSequenceFlags(unit->m_worldModel, 1, 0);
    } else {
        this->m_attachToModel = 1;
    }

    this->m_kitRec = kit;
    this->m_expireTime = expireTime;
    this->m_spellId = spellId;
    this->m_sourceGuid = *guid;
    this->m_flags |= flags | 0x4;
}

// VERIFY: fc96753b manual
// OFFSET: 0x006F82D0
void CEffect::ApplyItemVisual() {
    if (!(this->m_flags & 0x80000) || this->m_itemSlot >= 12 || !this->m_displayId) {
        return;
    }

    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    ItemDisplayInfoRec rec;
    bool firstSlot = this->m_itemSlot == 0;
    bool canEquip = unit->CanEquipItemsInThisForm() && (unit->m_obj->m_type & TYPE_PLAYER);

    if ((firstSlot || canEquip) && g_itemDisplayInfoDB.GetRecord(this->m_displayId, &rec)) {
        CCharacterComponent* component = unit->m_characterComponent;

        if (component) {
            component->RemoveItem(static_cast<ITEM_SLOT>(this->m_itemSlot));
            component->AddItem(static_cast<ITEM_SLOT>(this->m_itemSlot), &rec, 0);
            CGGameUI::UnitModelUpdate(this->m_sourceGuid, 3);
        }
    }
}

// VERIFY: 0b274ac7 manual
// OFFSET: 0x006F83D0
int32_t CEffect::LoadMountTransitionModel() {
    if (!this->m_displayId) {
        return 0;
    }

    CreatureDisplayInfoRec* display = g_creatureDisplayInfoDB.GetRecord(this->m_displayId);

    if (!display) {
        return 0;
    }

    CreatureModelDataRec* modelData = g_creatureModelDataDB.GetRecord(display->m_modelID);

    if (!modelData) {
        return 0;
    }

    this->m_model = World::s_m2Scene->CreateModel(modelData->m_modelName, 0);
    this->m_model->SetSequenceCallback(reinterpret_cast<void*>(&MountTransitionSequenceCB), reinterpret_cast<uintptr_t>(this));
    this->m_model->SetEventCallback(reinterpret_cast<void*>(&CEffect::EffectEvent), reinterpret_cast<uintptr_t>(this));
    CCharacterComponent::ReplaceMonsterSkin(this->m_model, display, modelData);
    this->m_model->SetBoneSequence(0xFFFFFFFF, 127, 0xFFFFFFFF, 0, 1.0f, 1, 1);
    CM2Model* model = this->m_model;

    if (model->m_attachParent) {
        model->m_fFlags &= ~0x80;
    } else {
        model->m_fFlags &= ~0x8;
    }

    if (model->m_attachParent) {
        model->m_fFlags &= ~0x20000;
    } else {
        model->m_fFlags &= ~0x10000;
    }

    this->m_model->SetAnimating(1);
    return 1;
}

// VERIFY: b4754e47 auto
// OFFSET: 0x006F8650
void CEffect::InitProceduralEffect(int32_t expireTime, int32_t param, uint32_t spellId, const SpellVisualKitRec* kit, const WOWGUID* guid, uint32_t flags) {
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(*guid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    this->m_expireTime = expireTime;
    this->m_spellId = spellId;
    this->m_kitRec = kit;
    this->m_sourceGuid = *guid;
    this->m_flags |= flags | 0x80000;
    this->m_pendingCacheId = param;
    this->LinkTo(&unit->m_effectList);
    this->m_refCount++;

    if (g_itemDBCache.GetRecord(this->m_pendingCacheId, *guid, &CEffect::ApplyItemVisualByItemId, this, false)) {
        CEffect::ApplyItemVisualByItemId(param, *guid, this, true);
    }
}

// VERIFY: 78e5d527 manual
// OFFSET: 0x006F8F50
void CEffect::DrawFishingString(CM2Model* model, const CM2Lighting* lighting, void* arg) {
    if (!model->HasEvent('HCC$')) {
        return;
    }

    CEffect* effect = static_cast<CEffect*>(arg);
    CGObject_C* bobber = ClntObjMgrObjectPtr(effect->m_targetGuid, TYPE_GAMEOBJECT, __FILE__, __LINE__);

    if (!bobber) {
        return;
    }

    C3Vector start = model->GetEventPosition('HCC$');
    C3Vector end = bobber->GetPosition();
    end.z = bobber->GetScale() * bobber->m_height * 0.2f + end.z;
    float dx = end.x - start.x;
    float dy = end.y - start.y;
    float dz = end.z - start.z;
    CGxBuf* buf = g_theGxDevicePtr->BufStream(GxPoolTarget_Vertex, sizeof(CGxVertexPC), 65);
    CGxVertexPC* vertices = reinterpret_cast<CGxVertexPC*>(g_theGxDevicePtr->BufLock(buf));
    const C3Vector& ambient = lighting->m_sunAmbient;
    CImVector color;
    color.b = static_cast<uint8_t>(static_cast<int32_t>(ambient.z > 0.0f ? (ambient.z < 1.0f ? ambient.z * 255.0f + 0.5f : 255.0f) : 0.0f));
    color.g = static_cast<uint8_t>(static_cast<int32_t>(ambient.y > 0.0f ? (ambient.y < 1.0f ? ambient.y * 255.0f + 0.5f : 255.0f) : 0.0f));
    color.r = static_cast<uint8_t>(static_cast<int32_t>(ambient.x > 0.0f ? (ambient.x < 1.0f ? ambient.x * 255.0f + 0.5f : 255.0f) : 0.0f));
    color.a = 0xFF;
    GxFormatColor(color);

    for (int32_t i = 0; i < 65; i++) {
        float t = i * 0.015625f;
        vertices[i].p.x = dx * t + start.x;
        vertices[i].p.y = dy * t + start.y;
        vertices[i].p.z = dz * t + start.z;
        vertices[i].p.z = vertices[i].p.z - sinf(t * 3.1415927f) * 0.5f;
        vertices[i].c = color;
    }

    GxBufUnlock(buf, 0);
    GxPrimVertexPtr(buf, GxVBF_PC);
    g_theGxDevicePtr->RsPush();
    GxRsSet(GxRs_Lighting, 0);
    GxRsSet(GxRs_Texture0, 0);
    CGxBatch batch;
    batch.m_primType = GxPrim_LineStrip;
    batch.m_start = 0;
    batch.m_count = 65;
    batch.m_minIndex = 0;
    batch.m_maxIndex = 64;
    g_theGxDevicePtr->Draw(&batch, 0);
    g_theGxDevicePtr->RsPop();
}

// VERIFY: 891c7da6 auto
// OFFSET: 0x006F9610
void CEffect::MountTransitionCacheCB(int32_t id, const WOWGUID& guid, void* param, bool success) {
    CEffect* effect = static_cast<CEffect*>(param);
    WOWGUID key = { static_cast<uint64_t>(effect->m_spellId) | 0x1FE0000000000000ull };
    CreatureStats_C* stats = g_creatureDBCache.GetRecord(id, key, nullptr, nullptr, false);

    if (stats) {
        effect->m_displayId = stats->m_displayId[0];
        effect->m_pendingCacheId = 0;
        effect->LoadMountTransitionModel();
        effect->UpdateAttachment();
    }
}

// VERIFY: c6d8c4e1 auto
// OFFSET: 0x006F9670
void CEffect::AddMountTransition(uint32_t spellId, const SpellVisualKitRec* kit, const WOWGUID* guid) {
    this->m_sourceGuid = *guid;
    this->m_spellId = spellId;
    this->m_kitRec = kit;
    this->m_attachmentId = 19;
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(this->m_sourceGuid, TYPE_UNIT, __FILE__, __LINE__));

    if (!unit) {
        return;
    }

    SpellRec spell;

    if (!g_spellDB.GetRecord(spellId, &spell)) {
        return;
    }

    this->m_pendingCacheId = 0;
    this->m_displayId = 0;

    for (uint32_t i = 0; i < 3; i++) {
        if (spell.m_effect[i] == SPELL_EFFECT_APPLY_AURA && spell.m_effectAura[i] == SPELL_AURA_MOUNTED) {
            int32_t creatureId = spell.m_effectMiscValue[i];
            this->m_pendingCacheId = creatureId;
            WOWGUID key = { static_cast<uint64_t>(spellId) | 0x1FE0000000000000ull };
            CreatureStats_C* stats = g_creatureDBCache.GetRecord(creatureId, key, &CEffect::MountTransitionCacheCB, this, false);

            if (stats) {
                this->m_displayId = stats->m_displayId[0];
                this->m_pendingCacheId = 0;
                break;
            }
        }
    }

    if (this->m_displayId ? this->LoadMountTransitionModel() : this->m_pendingCacheId) {
        this->LinkTo(&unit->m_effectList);
        this->m_refCount++;
        this->m_mountTransition = SpellVisualsStartMountTransition(unit);
        unit->StartMountTransition(this->m_mountTransition, this);
    }
}
