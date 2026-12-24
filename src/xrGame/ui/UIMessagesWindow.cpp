// File:		UIMessagesWindow.h
// Description:	Window with MP chat and Game Log ( with PDA messages in single and Kill Messages in MP)
// Created:		22.04.2005
// Author:		Serge Vynnychenko
// Mail:		narrator@gsc-game.kiev.ua
//
// Copyright 2005 GSC Game World

#include "StdAfx.h"
#include "UIMessagesWindow.h"
#include "UIGameLog.h"
#include "UIChatWnd.h"
#include "xrUICore/XML/xrUIXmlParser.h"
#include "UIXmlInit.h"
#include "UIInventoryUtilities.h"
#include "game_news.h"
#include "UIPdaMsgListItem.h"
#include "xrGame/game_type.h"
#if defined(XR_PLATFORM_ANDROID)
#include "UIGameCustom.h"
#include "UIMainIngameWnd.h"
#include "xrEngine/xr_input.h"
#endif

constexpr cpcstr CHAT_LOG_LIST_PENDING = "chat_log_list_pending";

#if defined(XR_PLATFORM_ANDROID)
extern bool g_bDisableAllInput;
#endif
CUIMessagesWindow::CUIMessagesWindow() : CUIWindow("CUIMessagesWindow")
{
    Init(0, 0, UI_BASE_WIDTH, UI_BASE_HEIGHT);
}

#if defined(XR_PLATFORM_ANDROID)
CUIMessagesWindow::~CUIMessagesWindow()
{
    g_touch_msg_hit = nullptr;
    g_touch_msg_scroll = nullptr;
    g_touch_msg_bar_hit = nullptr;
    g_touch_msg_bar_drag = nullptr;
}

void CUIMessagesWindow::Update()
{
    TouchPlaceLog();
    CUIWindow::Update();
}

// Место ленты сообщений (решение пользователя 28.09):
//  - пальцем -- справа от миникарты, по её размеру; миникарта скрыта --
//    у левого края;
//  - клавиатурой и мышью -- там же, где в ЧН, слева внизу;
// и переезжает плавно, когда меняется способ ввода или миникарта.
// Лента у миникарты: справа от рамки карты, нижним краем вровень с нижним краем карты (решение пользователя
// 18.10: «справа снизу от миникарты», а не у её середины). Рамку берём у самой карты и сжимаем так же, как карту.
extern ENGINE_API int g_touch_log;
float g_touch_msg_bottom_dbg = 0.f;

Frect CUIMessagesWindow::TouchLogAtMap()
{
    const float k = std::clamp(g_touch_map_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
    const Frect& r = m_touch_log_rect;
    CUIGameCustom* ui = CurrentGameUI();
    Frect frame;
    Frect target;
    if (ui && ui->UIMainIngameWnd && ui->UIMainIngameWnd->TouchMapFrameRect(frame))
    {
        // Вмещает пять сообщений (по ~40 единиц), растёт вверх от нижнего края миникарты.
        const float height = std::max(r.height(), 205.f);
        // +10 пикселей экрана правее (решение пользователя 21.10), в единицах интерфейса.
        const float px10 = 10.f * UI_BASE_WIDTH / float(std::max(1u, Device.dwWidth));
        const float left = frame.right * k + 8.f + px10 + (ClearSkyMode || ShadowOfChernobylMode ? 0.f : 15.f);
        // Нижний край нижнего сообщения -- вровень с нижним краем рисунка миникарты (решение пользователя 19.10).
        const float bottom = frame.bottom * k + g_touch_msg_bottom_dbg + (ClearSkyMode || ShadowOfChernobylMode ? 0.f : 27.f);
        static u32 dbg_at = 0;
        if (g_touch_log && Device.dwTimeContinual - dbg_at > 2000)
        {
            dbg_at = Device.dwTimeContinual;
            Msg("* Лента: рамка карты %.1f %.1f %.1f %.1f, k=%.2f", frame.left, frame.top, frame.right, frame.bottom, k);
        }
        target.set(left, bottom - height, left + std::min(r.width(), 560.f), bottom);
    }
    else
        target.set(r.left * k, r.top * k, r.left * k + r.width(), r.top * k + r.height() * k);
    return target;
}

void CUIMessagesWindow::TouchPlaceLog()
{
    if (!m_pGameLog || !IsGameTypeSingle() || m_touch_log_rect.width() <= 0.f)
        return;

    Frect target;
    CUIGameCustom* ui = CurrentGameUI();
    if (!pInput || !g_touch_msg_at_map)
    {
        m_touch_left_since = 0;
        target.set(15.f, 365.f, 15.f + 800.f, 365.f + 270.f); // messages_window.xml ЧН
    }
    // Миникарты нет и тогда, когда интерфейс игрока спрятан сценой
    // (катсцена, выключенный ввод, скрытые индикаторы) -- кроме инвентаря,
    // над которым она рисуется. Открытое окно (обыск, торговля, разговор)
    // сцены не значит: миникарту оно прячет только на время, и лента не
    // должна уезжать к краю и возвращаться, пока игрок смотрит труп.
    else if (g_touch_map_alpha > 0.f && ui && ui->UIMainIngameWnd &&
        // Лента у карты, пока карту видно (рисовалась только что); когда интерфейс не
        // виден (диалог в сцене, где он включён лишь технически), -- от левого края.
        ((Device.dwTimeContinual - ui->UIMainIngameWnd->TouchMapDrawnAt() < 400 && !g_bDisableAllInput) ||
            (ui->UIMainIngameWnd->IsZoneMapShown() && g_touch_inventory_minimap)))
    {
        m_touch_left_since = 0;
        target = TouchLogAtMap();
        m_touch_map_target = target;
        m_touch_map_target_set = true;
    }
    else
    {
        // Миникарта пропадает и на один-два кадра при закрытии окна (обыск,
        // торговля): карта и признак «интерфейс спрятан» возвращаются не в тот
        // же кадр, и лента успевала поехать к краю и обратно. К краю -- только
        // если карты нет дольше полусекунды.
        if (!m_touch_left_since)
            m_touch_left_since = Device.dwTimeContinual;
        const Frect& r = m_touch_log_rect;
        if (!g_bDisableAllInput && Device.dwTimeContinual - m_touch_left_since < 500 && g_touch_map_alpha > 0.f)
            target = TouchLogAtMap();
        else if (m_touch_map_target_set)
        {
            // Миникарты нет (игрок погиб от выброса, интерфейс спрятан): лента уходит к левому краю, но высоту
            // не меняет -- раньше она переезжала сверху вниз, на место из messages_window.xml (решение пользователя 19.10).
            const Frect& at = m_touch_map_target;
            target.set(8.f, at.top, 8.f + at.width(), at.bottom);
        }
        else
            target.set(8.f, r.top, 8.f + r.width(), r.bottom);
    }

    Frect cur = m_pGameLog->GetWndRect();
    if (fsimilar(cur.left, target.left, 0.5f) && fsimilar(cur.top, target.top, 0.5f) &&
        fsimilar(cur.right, target.right, 0.5f) && fsimilar(cur.bottom, target.bottom, 0.5f))
    {
        if (!cur.cmp(target))
            m_pGameLog->TouchSetRect(target);
        return;
    }
    const float t = std::min(1.f, Device.fTimeDelta * 8.f);
    cur.left += (target.left - cur.left) * t;
    cur.top += (target.top - cur.top) * t;
    cur.right += (target.right - cur.right) * t;
    cur.bottom += (target.bottom - cur.bottom) * t;
    m_pGameLog->TouchSetRect(cur);
}
#endif

void CUIMessagesWindow::AddLogMessage(KillMessageStruct& msg) const { m_pGameLog->AddLogMessage(msg); }
void CUIMessagesWindow::AddLogMessage(const shared_str& msg) const { m_pGameLog->AddLogMessage(msg.c_str()); }

void CUIMessagesWindow::PendingMode(bool const is_pending_mode)
{
    if (is_pending_mode)
    {
        if (m_in_pending_mode)
            return;

        m_pChatWnd->PendingMode(is_pending_mode);
        m_pChatLog->SetWndRect(m_pending_chat_log_rect);
        m_in_pending_mode = true;
        return;
    }
    if (!m_in_pending_mode)
        return;

    m_pChatWnd->PendingMode(is_pending_mode);
    m_pChatLog->SetWndRect(m_inprogress_chat_log_rect);
    m_in_pending_mode = false;
}

void CUIMessagesWindow::Init(float x, float y, float width, float height)
{
    CUIXml xml;
    xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "messages_window.xml");
    m_pGameLog = xr_new<CUIGameLog>();
    m_pGameLog->SetAutoDelete(true);
    m_pGameLog->Show(true);
    AttachChild(m_pGameLog);
    if (IsGameTypeSingle())
    {
        CUIXmlInit::InitScrollView(xml, "sp_log_list", 0, m_pGameLog);
#if defined(XR_PLATFORM_ANDROID)
        m_touch_log_rect = m_pGameLog->GetWndRect();
        g_touch_msg_hit = [](float x, float y)
        {
            CUIGameCustom* ui = CurrentGameUI();
            CUIMessagesWindow* w = ui ? ui->m_pMessagesWnd : nullptr;
            if (!w || !w->m_pGameLog || !w->m_pGameLog->IsShown() || !w->m_pGameLog->TouchHasOverflow())
                return false;
            Frect r;
            w->m_pGameLog->GetAbsoluteRect(r);
            return x >= UI().ClientToScreenScaledX(r.left) && x <= UI().ClientToScreenScaledX(r.right) &&
                y >= UI().ClientToScreenScaledY(r.top) && y <= UI().ClientToScreenScaledY(r.bottom);
        };
        g_touch_msg_bar_hit = [](float x, float y)
        {
            CUIGameCustom* ui = CurrentGameUI();
            CUIMessagesWindow* w = ui ? ui->m_pMessagesWnd : nullptr;
            return w && w->m_pGameLog && w->m_pGameLog->TouchBarHit(x, y);
        };
        g_touch_msg_bar_drag = [](float y)
        {
            CUIGameCustom* ui = CurrentGameUI();
            CUIMessagesWindow* w = ui ? ui->m_pMessagesWnd : nullptr;
            if (w && w->m_pGameLog)
                w->m_pGameLog->TouchBarDrag(y);
        };
        g_touch_msg_scroll = [](float dy)
        {
            CUIGameCustom* ui = CurrentGameUI();
            CUIMessagesWindow* w = ui ? ui->m_pMessagesWnd : nullptr;
            if (w && w->m_pGameLog)
                w->m_pGameLog->TouchScroll(dy * UI_BASE_HEIGHT / float(Device.dwHeight));
        };
#endif
    }
    else
    {
        u32 color;
        CGameFont* pFont;

        m_pChatLog = xr_new<CUIGameLog>();
        m_pChatLog->SetAutoDelete(true);
        m_pChatLog->Show(true);
        AttachChild(m_pChatLog);
        m_pChatWnd = xr_new<CUIChatWnd>();
        m_pChatWnd->SetAutoDelete(true);
        AttachChild(m_pChatWnd);

        CUIXmlInit::InitScrollView(xml, "mp_log_list", 0, m_pGameLog);
        CUIXmlInit::InitFont(xml, "mp_log_list:font", 0, color, pFont);
        m_pGameLog->SetTextAtrib(pFont, color);

        CUIXmlInit::InitScrollView(xml, "chat_log_list", 0, m_pChatLog);
        m_inprogress_chat_log_rect = m_pChatLog->GetWndRect();

        m_in_pending_mode = false;

        XML_NODE pending_chat_list = xml.NavigateToNode(CHAT_LOG_LIST_PENDING);

        if (pending_chat_list)
        {
            m_pending_chat_log_rect.x1 = xml.ReadAttribFlt(CHAT_LOG_LIST_PENDING, 0, "x");
            m_pending_chat_log_rect.y1 = xml.ReadAttribFlt(CHAT_LOG_LIST_PENDING, 0, "y");
            m_pending_chat_log_rect.x2 = xml.ReadAttribFlt(CHAT_LOG_LIST_PENDING, 0, "width");
            m_pending_chat_log_rect.y2 = xml.ReadAttribFlt(CHAT_LOG_LIST_PENDING, 0, "height");
            m_pending_chat_log_rect.rb.add(m_pending_chat_log_rect.lt);
        }
        else
            m_pending_chat_log_rect = m_inprogress_chat_log_rect;

        CUIXmlInit::InitFont(xml, "chat_log_list:font", 0, color, pFont);
        m_pChatLog->SetTextAtrib(pFont, color);

        m_pChatWnd->Init(xml);
    }
}

void CUIMessagesWindow::AddIconedPdaMessage(const GAME_NEWS_DATA* news)
{
    CUIPdaMsgListItem* pItem = m_pGameLog->AddPdaMessage();

    cpcstr time_str = GetTimeAsString(news->receive_time, InventoryUtilities::etpTimeToMinutes).c_str();
    pItem->UITimeText.SetText(time_str);
    pItem->UITimeText.AdjustWidthToText();
    Fvector2 p = pItem->UICaptionText.GetWndPos();
    p.x = pItem->UITimeText.GetWndPos().x + pItem->UITimeText.GetWidth() + 3.0f;
    pItem->UICaptionText.SetWndPos(p);
    pItem->UICaptionText.SetTextST(news->news_caption.c_str());
    pItem->UIMsgText.SetTextST(news->news_text.c_str());
    pItem->UIMsgText.AdjustHeightToText();

    pItem->SetColorAnimation(
        "ui_main_msgs_short", LA_ONLYALPHA | LA_TEXTCOLOR | LA_TEXTURECOLOR, float(news->show_time));
    pItem->UIIcon.InitTexture(news->texture_name.c_str());

    const float h1 = _max(pItem->UIIcon.GetHeight(), pItem->UIMsgText.GetWndPos().y + pItem->UIMsgText.GetHeight());
    pItem->SetHeight(h1 + 3.0f);

    m_pGameLog->SendMessage(pItem, CHILD_CHANGED_SIZE);
}

void CUIMessagesWindow::AddChatMessage(const shared_str& msg, const shared_str& author) const
{
    m_pChatLog->AddChatMessage(msg.c_str(), author.c_str());
}

void CUIMessagesWindow::Show(bool show)
{
    if (m_pChatWnd)
        m_pChatWnd->Show(show);
    if (m_pGameLog)
        m_pGameLog->Show(show);
    if (m_pChatLog)
        m_pChatLog->Show(show);
}
