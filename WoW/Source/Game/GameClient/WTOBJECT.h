#ifndef WOW_SOURCE_GAME_GAMECLIENT_WTOBJECT_H
#define WOW_SOURCE_GAME_GAMECLIENT_WTOBJECT_H

#include <cstddef>
#include <cstdint>
#include "Engine/Source/Tempest/C3Vector.h"
#include "Engine/Source/Tempest/CImVector.h"

class CM2Model;
class CGxVertexPC;
class CTexture;

struct SWING {
    /* 0000 */ int32_t m_head;
    /* 0004 */ int32_t m_tail;
    /* 0008 */ C3Vector m_points [128];
    /* 0608 */ CImVector m_color;
    /* 060C */ uint32_t m_duration;
    /* 0610 */ uint32_t m_startTime;
    /* 0614 */ uint32_t m_lastTime;
    // FlashWOW: a Retail textured trail (the texture is not owned: WeaponTrailTexture keeps it) and its edges'
    // times, by edge number (m_points holds 64 edges as bottom / top pairs).
    static const uint32_t kMaxEdges = 64;
    CTexture* m_texture;
    uint32_t m_edgeTimes [kMaxEdges];
    // FlashWOW: when a textured trail records (Retail's WeaponTrailParam windows, absolute times; one window from the
    // start for duration when Retail has no timing for the swing), how long its edges live and how long it fades.
    struct Window {
        uint32_t start;
        uint32_t end;
        uint32_t edgeLife;
        uint32_t fade;
    };
    static const uint32_t kMaxWindows = 6;
    Window m_windows [kMaxWindows];
    uint32_t m_windowCount;
    uint16_t m_edgeLives [kMaxEdges];

    SWING();
    void FillVertices(CImVector color, uint8_t fade, CGxVertexPC* vertices);
    bool BuildTexturedStrip(uint32_t time, const C3Vector& top, const C3Vector& bottom);   // FlashWOW
    bool BuildVertexBuffer(uint32_t time, const C3Vector& top, const C3Vector& bottom);
};

class WTOBJECT {
    public:
    /* 0000 */ SWING* m_swing;
    /* 0004 */ CM2Model* m_model;

    ~WTOBJECT();
    void SetDrawTrail(const uint32_t* color, uint32_t duration, uint32_t textureFileDataId = 0);
    // FlashWOW: a textured trail recorded in these windows (ms after now: delay, duration, edge life, fade).
    void SetDrawTrailTimed(const uint32_t* color, uint32_t textureFileDataId, const uint32_t (*windows)[4], uint32_t count);
};

WTOBJECT* WeaponTrailCreate(CM2Model* model);
void WeaponTrailClose(WTOBJECT* trail);
void WeaponTrailsShutdown();
void WeaponTrailSetDrawTrail(WTOBJECT* trail, const uint32_t* a2, uint32_t a3, uint32_t textureFileDataId = 0);
void WeaponTrailSetDrawTrailTimed(WTOBJECT* trail, const uint32_t* color, uint32_t textureFileDataId,
                                  const uint32_t (*windows)[4], uint32_t count);   // FlashWOW

void WorldTextInitialize();
void WorldTextShutdown();

#endif
