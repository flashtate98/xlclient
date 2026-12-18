#include "WoW/Source/DB/Rec/SpellVisualKitSoundsRec.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"

SpellVisualKitSoundsRec::SpellVisualKitSoundsRec() {
}

SpellVisualKitSoundsRec::~SpellVisualKitSoundsRec() {
}

const char* SpellVisualKitSoundsRec::GetFilename() {
    return "DBFilesClient\\SpellVisualKitSounds.dbc";
}

bool SpellVisualKitSoundsRec::Read(SFileImpl* file, const char* stringBuffer) {
    int32_t idRead = SFileReadFile(file, &this->m_id, sizeof(this->m_id), nullptr, nullptr, 0);
    int32_t kitRead = SFileReadFile(file, &this->m_spellVisualKitID, sizeof(this->m_spellVisualKitID), nullptr, nullptr, 0);
    int32_t soundRead = SFileReadFile(file, &this->m_soundEntriesID, sizeof(this->m_soundEntriesID), nullptr, nullptr, 0);
    int32_t flagsRead = SFileReadFile(file, &this->m_flags, sizeof(this->m_flags), nullptr, nullptr, 0);
    int32_t reservedRead0 = SFileReadFile(file, &this->m_reserved[0], sizeof(this->m_reserved[0]), nullptr, nullptr, 0);
    int32_t reservedRead1 = SFileReadFile(file, &this->m_reserved[1], sizeof(this->m_reserved[1]), nullptr, nullptr, 0);

    if (!idRead
        | !kitRead
        | !soundRead
        | !flagsRead
        | !reservedRead0
        | !reservedRead1) {
        return false;
    }

    return true;
}
