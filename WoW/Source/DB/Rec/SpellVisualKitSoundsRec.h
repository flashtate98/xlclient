#ifndef WOW_SOURCE_DB_REC_SPELLVISUALKITSOUNDSREC_H
#define WOW_SOURCE_DB_REC_SPELLVISUALKITSOUNDSREC_H

#include <cstddef>
#include <cstdint>

class SFileImpl;

// Not in the original: FlashWOW. DBFilesClient\SpellVisualKitSounds.dbc: extra sounds a spell visual kit plays alongside
// its own (CEffect::PostInitialize), one row each: Retail's layered kit sounds. Optional: without the file, kits play
// only their own sound. Flags and the reserved columns are for later uses (delays, conditions) and must be 0 for now.
class SpellVisualKitSoundsRec {
    public:
    static const int32_t s_numColumns = 6;
    static const int32_t s_rowSize = 24;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_spellVisualKitID;
    /* 0008 */ int32_t m_soundEntriesID;
    /* 000C */ int32_t m_flags;
    /* 0010 */ int32_t m_reserved [2];

    SpellVisualKitSoundsRec();
    ~SpellVisualKitSoundsRec();
    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

#endif
