// File:		UIMessagesWindow.h
// Description:	Window with MP chat and Game Log ( with PDA messages in single and Kill Messages in MP)
// Created:		22.04.2005
// Author:		Serge Vynnychenko
// Mail:		narrator@gsc-game.kiev.ua
//
// Copyright 2005 GSC Game World

#pragma once

#include "xrUICore/Windows/UIWindow.h"

class CUIGameLog;
class CUIChatWnd;
struct GAME_NEWS_DATA;
struct KillMessageStruct;

class CUIMessagesWindow final : public CUIWindow
{
public:
    CUIMessagesWindow();

    void AddIconedPdaMessage(const GAME_NEWS_DATA* news);

    void AddLogMessage(const shared_str& msg) const;
    void AddLogMessage(KillMessageStruct& msg) const;
    void AddChatMessage(const shared_str& msg, const shared_str& author) const;
    void PendingMode(bool const is_in_pending_mode);
    CUIChatWnd* GetChatWnd() const { return m_pChatWnd; }
    void Show(bool show) override;
#if defined(XR_PLATFORM_ANDROID)
    ~CUIMessagesWindow() override;
    void Update() override;
#endif

    pcstr GetDebugType() override { return "CUIMessagesWindow"; }

protected:
    virtual void Init(float x, float y, float width, float height);

    CUIGameLog* m_pChatLog{};
    CUIChatWnd* m_pChatWnd{};
    CUIGameLog* m_pGameLog{};
    bool m_in_pending_mode{};

    Frect m_pending_chat_log_rect;
#if defined(XR_PLATFORM_ANDROID)
    Frect m_touch_log_rect{}; // место ленты из messages_window.xml (справа от миникарты)
    u32 m_touch_left_since{}; // с какого момента миникарты нет -- лента уходит к краю не сразу
    Frect m_touch_map_target{}; // где лента стояла у миникарты в последний раз: без карты она уходит к левому краю на той же высоте
    bool m_touch_map_target_set{};
    void TouchPlaceLog();
    Frect TouchLogAtMap();
#endif
    Frect m_inprogress_chat_log_rect;
};
