//=============================================================================
//  Filename:   UIGameLog.h
//	Created by Vitaly 'Mad Max' Maximov, mad-max@gsc-game.kiev.ua
//	Copyright 2005. GSC Game World
//	---------------------------------------------------------------------------
//  Multiplayer game log window
//=============================================================================
#include "StdAfx.h"
#include "UIGameLog.h"
#include "UIXmlInit.h"
#include "UIPdaMsgListItem.h"
#include "UIPdaKillMessage.h"
#include "xrUICore/Lines/UILines.h"

CUIGameLog::CUIGameLog()
{
    kill_msg_height = 20;
    txt_color = 0xff000000;
    m_pFont = NULL;
}

CUIStatic* CUIGameLog::AddLogMessage(LPCSTR msg)
{
    CUIStatic* pItem{};
    ADD_TEXT_TO_VIEW3(msg, pItem, this);
    pItem->SetFont(m_pFont);
    pItem->SetTextColor(txt_color);
    pItem->SetColorAnimation("ui_main_msgs_short", LA_ONLYALPHA | LA_TEXTCOLOR, 5000.0f);
    ForceUpdate();
    return pItem;
}

CUIPdaMsgListItem* CUIGameLog::AddPdaMessage()
{
    CUIPdaMsgListItem* pItem = xr_new<CUIPdaMsgListItem>();
    pItem->InitPdaMsgListItem(Fvector2().set(GetDesiredChildWidth(), 10.0f));
    pItem->SetColorAnimation("ui_main_msgs_short", LA_ONLYALPHA | LA_TEXTCOLOR | LA_TEXTURECOLOR);
    AddWindow(pItem, true);

    return pItem;
}

CUIPdaKillMessage* CUIGameLog::AddLogMessage(KillMessageStruct& msg)
{
    CUIPdaKillMessage* pItem = xr_new<CUIPdaKillMessage>();
    pItem->SetWidth(GetDesiredChildWidth());
    pItem->SetHeight(kill_msg_height);
    pItem->Init(msg, m_pFont);
    AddWindow(pItem, true);
    return pItem;
}

void CUIGameLog::AddChatMessage(LPCSTR msg, LPCSTR author)
{
    pstr fullLine;
    STRCONCAT(fullLine, author, " ", msg);

    _TrimRight(fullLine);

    auto* pItem = xr_new<CUIStatic>("Chat message");
    pItem->SetTextComplexMode(true);
    pItem->SetText(fullLine);
    pItem->SetCutWordsMode(true);
    pItem->SetFont(m_pFont);
    pItem->SetTextColor(txt_color);
    pItem->SetColorAnimation("ui_main_msgs_short", LA_ONLYALPHA | LA_TEXTCOLOR, 5000.0f);
    pItem->SetWidth(this->GetDesiredChildWidth());
    pItem->AdjustHeightToText();
    AddWindow(pItem, true);
}

void CUIGameLog::SetTextAtrib(CGameFont* pFont, u32 color)
{
    m_pFont = pFont;
    txt_color = color;
}

#if defined(XR_PLATFORM_ANDROID)
void CUIGameLog::TouchScroll(float dy)
{
    m_touch_scroll += dy;
    m_touch_scroll_time = Device.dwTimeGlobal;
}

void CUIGameLog::TouchSetRect(const Frect& r)
{
    SetWndRect(r);
    if (m_VScrollBar)
        m_VScrollBar->SetWndPos(Fvector2().set(r.width() - m_VScrollBar->GetWidth(), m_VScrollBar->GetWndPos().y));
    ForceUpdate();
}

bool CUIGameLog::TouchHasOverflow() const { return m_pad && m_pad->GetHeight() > GetHeight() + 1.f; }

// Полоса тонкая, пальцем в неё не попасть: берём полосу шире -- слева от неё
// тоже, там нет ничего, кроме краёв текста.
bool CUIGameLog::TouchBarHit(float sx, float sy) const
{
    if (!m_VScrollBar || !m_VScrollBar->IsShown() || !TouchHasOverflow())
        return false;
    Frect r;
    m_VScrollBar->GetAbsoluteRect(r);
    const float left = UI().ClientToScreenScaledX(r.left) - 0.012f * float(Device.dwWidth);
    const float right = UI().ClientToScreenScaledX(r.right) + 0.006f * float(Device.dwWidth);
    return sx >= left && sx <= right && sy >= UI().ClientToScreenScaledY(r.top) - 0.02f * float(Device.dwHeight) &&
        sy <= UI().ClientToScreenScaledY(r.bottom) + 0.02f * float(Device.dwHeight);
}

// Верх полосы -- самые старые сообщения (смещение «extra»), низ -- новые.
void CUIGameLog::TouchBarDrag(float sy)
{
    if (!m_VScrollBar || !TouchHasOverflow())
        return;
    Frect r;
    m_VScrollBar->GetAbsoluteRect(r);
    const float top = UI().ClientToScreenScaledY(r.top);
    const float bottom = UI().ClientToScreenScaledY(r.bottom);
    if (bottom - top < 1.f)
        return;
    const float t = std::clamp((sy - top) / (bottom - top), 0.f, 1.f);
    m_touch_scroll = (1.f - t) * _max(0.f, m_pad->GetHeight() - GetHeight());
    m_touch_scroll_time = Device.dwTimeGlobal;
}
#endif

void CUIGameLog::Update()
{
    CUIScrollView::Update();
    toDelList.clear();

    auto it = m_pad->GetChildWndList().begin();
    auto it_e = m_pad->GetChildWndList().end();

    for (; it != it_e; ++it)
    {
        CUILightAnimColorConroller* pItem = smart_cast<CUILightAnimColorConroller*>(*it);

        if (!pItem->IsColorAnimationPresent())
            toDelList.push_back(*it);
    }

    // Delete elements
    it_e = toDelList.end();

    for (it = toDelList.begin(); it != it_e; ++it)
        RemoveWindow(*it);

#if defined(XR_PLATFORM_ANDROID)
    // Не влезшие сообщения не выбрасываются, а уходят за край: ленту можно
    // листать (решение пользователя 28.09). Уходят они, как и прежде, когда
    // догорят (анимация цвета выше).
    if (m_flags.test(eNeedRecalc))
        RecalcSize();
    if (m_touch_scroll > 0.f && Device.dwTimeGlobal - m_touch_scroll_time > 5000)
        m_touch_scroll = 0.f; // давно не трогали -- обратно к новым
    if (m_flags.test(eInverseDir))
    {
        const float extra = _max(0.f, m_pad->GetHeight() - GetHeight());
        m_touch_scroll = std::clamp(m_touch_scroll, 0.f, extra);
        m_pad->SetWndPos(Fvector2().set(m_pad->GetWndPos().x, GetHeight() - m_pad->GetHeight() + m_touch_scroll));
        // Ползунок полосы идёт за листанием (раньше стоял на месте).
        if (m_VScrollBar)
        {
            // Диапазон -- высота ленты целиком, как у RecalcSize: с диапазоном «extra»
            // ползунок считался неуместным (меньше страницы) и пропадал.
            m_VScrollBar->SetRange(0, iFloor(m_pad->GetHeight()));
            m_VScrollBar->SetScrollPos(iFloor(extra - m_touch_scroll));
        }
    }
    return;
#endif
    // REMOVE INVISIBLE AND PART VISIBLE ITEMS
    if (m_flags.test(eNeedRecalc))
        RecalcSize();

    toDelList.clear();
    Frect visible_rect;
    GetAbsoluteRect(visible_rect);
    it_e = m_pad->GetChildWndList().end();
    for (it = m_pad->GetChildWndList().begin(); it != it_e; ++it)
    {
        Frect r;
        (*it)->GetAbsoluteRect(r);
        r.shrink(3.0f, 3.0f);

        if (!(visible_rect.in(r.x1, r.y1) && visible_rect.in(r.x2, r.y1) && visible_rect.in(r.x1, r.y2) &&
                visible_rect.in(r.x2, r.y2)))
            toDelList.push_back(*it);
    }

    // Delete elements
    it_e = toDelList.end();
    for (it = toDelList.begin(); it != it_e; ++it)
        RemoveWindow(*it);

    if (m_flags.test(eNeedRecalc))
        RecalcSize();
}
