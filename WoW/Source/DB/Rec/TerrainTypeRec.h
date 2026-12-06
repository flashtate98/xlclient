#ifndef WOW_SOURCE_DB_REC_TERRAINTYPEREC_H
#define WOW_SOURCE_DB_REC_TERRAINTYPEREC_H

#include <cstddef>
#include <cstdint>

class SFileImpl;

class TerrainTypeRec {
    public:
    static const int32_t s_numColumns = 6;
    static const int32_t s_rowSize = 24;
    // SXC: looked up by the TerrainID column, as retail's TerrainType.db2 (its ID); 3.3.5 took the row's position (the
    // same numbers in the stock file, 0 Dirt to 11 Water), so retail's types 12-26, 129 (coin) and 131 (carpet) can be
    // added without filler rows. The ground types WMO query faces carry (MOQG) are these.
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;   // TerrainID
    /* 0004 */ const char* m_terrainDesc;
    /* 0008 */ int32_t m_footstepSprayRun;
    /* 000C */ int32_t m_footstepSprayWalk;
    /* 0010 */ int32_t m_soundID;
    /* 0014 */ int32_t m_flags;
    /* 0018 */ int32_t m_generatedID;

    TerrainTypeRec();
    ~TerrainTypeRec();
    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

#endif
