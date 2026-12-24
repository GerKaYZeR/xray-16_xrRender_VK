//=============================================================================
//  Filename:   UIGameLog.h
//	Created by Vitaly 'Mad Max' Maximov, mad-max@gsc-game.kiev.ua
//	Copyright 2005. GSC Game World
//	---------------------------------------------------------------------------
//  Multiplayer game log window
//=============================================================================

#pragma once

#include "xrUICore/ScrollView/UIScrollView.h"

class CUIXml;
class CUIPdaKillMessage;
class CUIPdaMsgListItem;
class CUIStatic;
struct KillMessageStruct;

class CUIGameLog final : public CUIScrollView
{
public:
    CUIGameLog();
    CUIStatic* AddLogMessage(LPCSTR msg);
    CUIPdaKillMessage* AddLogMessage(KillMessageStruct& msg);
    CUIPdaMsgListItem* AddPdaMessage();
    void AddChatMessage(LPCSTR msg, LPCSTR author);
    virtual void Update();

    void SetTextAtrib(CGameFont* pFont, u32 color);
#if defined(XR_PLATFORM_ANDROID)
    // Прокрутка пальцем: сдвиг от конца ленты (новых сообщений) к старым, в
    // единицах интерфейса. Без касаний лента сама возвращается к новым.
    void TouchScroll(float dy);
    // Новое место ленты: полоса прокрутки -- к её правому краю.
    void TouchSetRect(const Frect& r);
    [[nodiscard]] bool TouchHasOverflow() const;
    // Полоса прокрутки: палец (координаты экрана) на ней / тянет её.
    [[nodiscard]] bool TouchBarHit(float sx, float sy) const;
    void TouchBarDrag(float sy);
    float m_touch_scroll{};
    u32 m_touch_scroll_time{};
#endif
    u32 GetTextColor() { return txt_color; }

    pcstr GetDebugType() override { return "CUIGameLog"; }

private:
    WINDOW_LIST toDelList;
    float kill_msg_height;
    u32 txt_color;
    CGameFont* m_pFont;
};
