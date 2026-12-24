#include"pch.hpp"
#include <algorithm>

#include "UIListWnd.h"
#include "ScrollBar/UIScrollBar.h"
#include "Windows/UIFrameLineWnd.h"
#include "Cursor/UICursor.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
#endif

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Свайп держит палец за собой: пока палец прижат, движение приходит списку,
// даже если палец ушёл за его край (иначе движение получает только окно под
// пальцем, и свайп обрывался на краю). Отпускание -- после того, как список
// и его строки обработали подъём пальца.
struct SwipeCaptureRelease
{
    CUIWindow* wnd;
    bool on;
    ~SwipeCaptureRelease()
    {
        if (on && wnd->GetParent())
            wnd->GetParent()->SetCapture(wnd, false);
    }
};
} // namespace
#endif

//#define ACTIVE_BACKGROUND			"ui\\ui_pop_up_active_back"
//#define ACTIVE_BACKGROUND_WIDTH	16
//#define ACTIVE_BACKGROUND_HEIGHT	16

// разделитель для интерактивных строк в листе
//static const char cSeparatorChar = '%';

CUIListWnd::CUIListWnd() : CUIWindow("CUIListWnd")
{
    // Скрипты (мод «Повелитель Зоны», _ui_total.script) создают список и зовут Init(x, y, w, h), которого в экспорте не было:
    // полоса прокрутки и первый показанный индекс оставались неинициализированными, и первый AddItem падал (14.11).
    m_ScrollBar = nullptr;
    m_iFirstShownIndex = 0;
    m_iRowNum = 0;
    m_iItemWidth = 0.f;
    m_ActiveBackgroundFrame = nullptr;
    m_bListActivity = true;
    m_iFocusedItem = -1;
    m_iSelectedItem = -1;
    m_iFocusedItemGroupID = -1;
    m_iSelectedItemGroupID = -1;
    m_bShowSelectedItem = false;
    m_bActiveBackground = false;
    m_dwFontColor = 0xFFFFFFFF;
    SetItemHeight(DEFAULT_ITEM_HEIGHT);
    m_bVertFlip = false;
    m_bUpdateMouseMove = false;
    m_bForceFocusedItem = false;
    m_iLastUniqueID = 0;
    m_bAlwaysShowScroll = false;
    m_bAlwaysShowScroll_enable = false;
}

CUIListWnd::~CUIListWnd()
{
    while (!m_ItemList.empty())
        DetachChild(m_ItemList.front());

    m_ItemList.clear();
    xr_delete(m_ActiveBackgroundFrame);
}

/*
void CUIListWnd::Init(float x, float y, float width, float height)
{
	Init(x, y, width, height, m_iItemHeight);
}*/

void CUIListWnd::EnsureInit()
{
    if (!m_ScrollBar)
        InitListWnd(GetWndPos(), GetWndSize(), m_iItemHeight > 0.f ? m_iItemHeight : 1.f);
}

void CUIListWnd::InitListWnd(Fvector2 pos, Fvector2 size, float item_height)
{
    if (m_ScrollBar)
    {
        CUIScrollBar* old = m_ScrollBar;
        m_ScrollBar = nullptr;
        DetachChild(old);
    }
    inherited::SetWndPos(pos);
    inherited::SetWndSize(size);

    //добавить полосу прокрутки
    m_ScrollBar = xr_new<CUIScrollBar>();
    m_ScrollBar->SetAutoDelete(true);
    AttachChild(m_ScrollBar);

    if (!!m_scrollbar_profile)
        m_ScrollBar->InitScrollBar(Fvector2().set(size.x, 0.0f), size.y, false, m_scrollbar_profile.c_str());
    else
        m_ScrollBar->InitScrollBar(Fvector2().set(size.x, 0.0f), size.y, false);


    m_ScrollBar->SetWndPos(Fvector2().set(m_ScrollBar->GetWndPos().x - m_ScrollBar->GetWidth(),
                                          m_ScrollBar->GetWndPos().y));

    SetItemWidth(size.x - m_ScrollBar->GetWidth());

    m_iFirstShownIndex = 0;

    SetItemHeight(item_height);
    m_iRowNum = iFloor(size.y / m_iItemHeight);

    m_ScrollBar->SetRange(0, 0);
    m_ScrollBar->SetPageSize(0);
    m_ScrollBar->SetScrollPos(s16(m_iFirstShownIndex));

    m_ScrollBar->Show(false);
    m_ScrollBar->Enable(false);

    /*
        m_StaticActiveBackground.Init(ACTIVE_BACKGROUND,"hud\\default", 0,0,alNone);
        m_StaticActiveBackground.SetTile(iFloor(m_iItemWidth/ACTIVE_BACKGROUND_WIDTH),
                                         iFloor(m_iItemHeight/ACTIVE_BACKGROUND_HEIGHT),
                                         fmod(m_iItemWidth,float(ACTIVE_BACKGROUND_WIDTH)),
                                         fmod(m_iItemHeight,float(ACTIVE_BACKGROUND_HEIGHT)));
    */
    UpdateList();
}

//////////////////////////////////////////////////////////////////////////

/*was made within plan of dinamic changing of appea*/
void CUIListWnd::SetHeight(float height)
{
    EnsureInit();
    CUIWindow::SetHeight(height);
    m_iRowNum = iFloor(height / m_iItemHeight);
    m_ScrollBar->SetHeight(height);
    this->UpdateList();
    this->UpdateScrollBar();
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::SetWidth(float width)
{
    inherited::SetWidth(width);
    /*
        m_StaticActiveBackground.SetTile(iFloor(GetWidth()/ACTIVE_BACKGROUND_WIDTH),
                                         iFloor(m_iItemHeight/ACTIVE_BACKGROUND_HEIGHT),
                                         fmod(GetWidth(),float(ACTIVE_BACKGROUND_WIDTH)),
                                         fmod(float(m_iItemHeight),float(ACTIVE_BACKGROUND_HEIGHT))
                                         );
    */
}

void CUIListWnd::RemoveItem(int index)
{
    EnsureInit();
    if (index < 0 || index >= (int)m_ItemList.size())
        return;

    LIST_ITEM_LIST_it it;

    //выбрать нужный элемент
    it = m_ItemList.begin();
    for (int i = 0; i < index; ++i, ++it);

    R_ASSERT(m_ItemList.end() != it);

    DetachChild(*it);

    UpdateList();

    //обновить полосу прокрутки
    if (m_ItemList.size() > 0)
        m_ScrollBar->SetRange(0, s16(m_ItemList.size() - 1));
    else
        m_ScrollBar->SetRange(0, 0);

    m_ScrollBar->SetPageSize((m_iRowNum < (int)m_ItemList.size()) ? m_iRowNum : (int)m_ItemList.size());
    m_ScrollBar->SetScrollPos(s16(m_iFirstShownIndex));
    m_ScrollBar->Refresh();

    //перенумеровать индексы заново
    int i = 0;
    for (LIST_ITEM_LIST_it it = m_ItemList.begin(); m_ItemList.end() != it; ++it, i++)
    {
        (*it)->SetIndex(i);
    }
}

//////////////////////////////////////////////////////////////////////////

CUIListItem* CUIListWnd::GetItem(int index)
{
    if (index < 0 || index >= (int)m_ItemList.size())
        return nullptr;

    //выбрать нужный элемент
    auto it = m_ItemList.begin();
    for (int i = 0; i < index; ++i, ++it)
    {
        // Do nothing
    }

    R_ASSERT(m_ItemList.end() != it);

    return (*it);
}

void CUIListWnd::DetachChild(CUIWindow* pChild)
{
    LIST_ITEM_LIST_it it = std::find(m_ItemList.begin(), m_ItemList.end(), pChild);
    if (it != m_ItemList.end())
        m_ItemList.erase(it);

    inherited::DetachChild(pChild);
}

void CUIListWnd::RemoveAll()
{
    EnsureInit();
    if (m_ItemList.empty())
        return;

    while (!m_ItemList.empty())
    {
        DetachChild(m_ItemList.front());
    }

    m_iFirstShownIndex = 0;

    UpdateList();
    Reset();

    //обновить полосу прокрутки
    m_ScrollBar->SetRange(0, 0);
    m_ScrollBar->SetPageSize(1);
    m_ScrollBar->SetScrollPos(s16(m_iFirstShownIndex));

    UpdateScrollBar();
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::UpdateList()
{
    EnsureInit();
    if (m_ItemList.empty())
    {
        UpdateScrollBar();
        return;
    }

    const int count = static_cast<int>(m_ItemList.size());
    const int first = std::clamp(m_iFirstShownIndex, 0, count);
    int i = 0;
    for (CUIListItem* item : m_ItemList)
    {
        if (i < first || i >= static_cast<long long>(first) + m_iRowNum)
        {
            // до окна просмотра и после него (как в оригинале, где последний «лишний» ряд тоже скрывается)
            item->Show(false);
        }
        else
        {
            Frect rect_to_set;
            rect_to_set.lt.set(item->GetWndRect().left,
                               m_bVertFlip ? GetHeight() - (i - first) * m_iItemHeight - m_iItemHeight
                                           : (i - first) * m_iItemHeight);
            rect_to_set.rb.add(rect_to_set.lt, Fvector2().set(m_iItemWidth, m_iItemHeight));

            item->SetWndRect(rect_to_set);
            item->Show(true);
            item->Enable(m_bListActivity);
        }
        ++i;
    }

    UpdateScrollBar();
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (pWnd == m_ScrollBar)
    {
        if (msg == SCROLLBAR_VSCROLL)
        {
            m_iFirstShownIndex = m_ScrollBar->GetScrollPos();
            UpdateList();
            GetMessageTarget()->SendMessage(this, SCROLLBAR_VSCROLL, nullptr);
        }
    }
    else
    {
        //если сообщение пришло от одного из элементов списка

        if (IsChild(pWnd))
        {
            CUIListItem* pListItem2;
            CUIListItem* pListItem = smart_cast<CUIListItem*>(pWnd);
            R_ASSERT(pListItem);

            if (BUTTON_CLICKED == msg)
            {
                for (auto it = m_ChildWndList.begin(); it != m_ChildWndList.end(); ++it)
                {
                    pListItem2 = smart_cast<CUIListItem*>(*it);
                    if (!pListItem2)
                        continue;
                    if (pListItem2->GetGroupID() == -1)
                        continue;
                    if (pListItem2->GetGroupID() == pListItem->GetGroupID())
                    {
                        pListItem2->SetHighlightText(true);
                        pListItem2->SendMessage(this, LIST_ITEM_SELECT, pData);
                        m_iSelectedItem = pListItem2->GetIndex();
                        m_iSelectedItemGroupID = pListItem2->GetGroupID();
                    }
                    else
                    {
                        pListItem2->SetHighlightText(false);
                        pListItem2->SendMessage(this, LIST_ITEM_UNSELECT, pData);
                    }
                }
                GetMessageTarget()->SendMessage(this, LIST_ITEM_CLICKED, pListItem);
            }

            else if (WINDOW_FOCUS_RECEIVED == msg)
            {
                if (!m_bForceFocusedItem)
                {
                    m_iFocusedItem = pListItem->GetIndex();
                    m_iFocusedItemGroupID = pListItem->GetGroupID();
                }
                else if (m_iFocusedItem >= 0)
                    m_iFocusedItemGroupID = GetItem(m_iFocusedItem)->GetGroupID();

                // prototype code

                for (auto it = m_ChildWndList.begin(); it != m_ChildWndList.end(); ++it)
                {
                    pListItem2 = smart_cast<CUIListItem*>(*it);
                    if (!pListItem2)
                        continue;
                    if (pListItem2->GetGroupID() == -1)
                        continue;
                    if (pListItem2->GetGroupID() == pListItem->GetGroupID())
                    {
                        pListItem2->SetHighlightText(true);
                        pListItem2->SendMessage(this, WINDOW_FOCUS_RECEIVED, pData);
                    }
                    else
                    {
                        pListItem2->SetHighlightText(false);
                        pListItem2->SendMessage(this, WINDOW_FOCUS_LOST, pData);
                    }
                }
                // end prototype code
            }
            else if (WINDOW_FOCUS_LOST == msg)
            {
                if (pListItem->GetIndex() == m_iFocusedItem && !m_bForceFocusedItem)
                    m_iFocusedItem = -1;

                for (auto it = m_ChildWndList.begin(); it != m_ChildWndList.end(); ++it)
                {
                    pListItem2 = smart_cast<CUIListItem*>(*it);
                    if (!pListItem2)
                        continue;
                    pListItem2->SetHighlightText(false);
                    pListItem2->SendMessage(this, WINDOW_FOCUS_LOST, pData);
                }
                m_bUpdateMouseMove = true;
            }
        }
    }

    CUIWindow::SendMessage(pWnd, msg, pData);
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::DrawActiveBackFrame(const Frect& rect, CUIListItem* itm)
{
    Fvector2 _pos;
    _pos.set(rect.left, rect.top + (itm->GetIndex() - m_iFirstShownIndex) * GetItemHeight());
    float _d = GetItemHeight() - m_ActiveBackgroundFrame->GetHeight();
    if (_d > 0)
        _pos.y += (float)iFloor(_d / 2.0f);

    m_ActiveBackgroundFrame->SetWndPos(_pos);
    float _w = GetWidth();
    if (m_ScrollBar->IsShown())
        _w -= m_ScrollBar->GetWidth();
    m_ActiveBackgroundFrame->SetWidth(_w);
    m_ActiveBackgroundFrame->Draw();
}

void CUIListWnd::Draw()
{
    if (m_iFocusedItem != -1 && IsActiveBackgroundEnabled())
    {
        Frect rect;
        GetAbsoluteRect(rect);
        for (auto it = m_ChildWndList.begin(); it != m_ChildWndList.end(); ++it)
        {
            CUIListItem* pListItem2 = smart_cast<CUIListItem*>(*it);
            if (!pListItem2)
                continue;
            if (pListItem2->GetGroupID() == -1)
                continue;
            if ((pListItem2->GetGroupID() == m_iFocusedItemGroupID) &&
                ((pListItem2->GetIndex() >= m_iFirstShownIndex) &&
                    (pListItem2->GetIndex() <= m_iRowNum + m_iFirstShownIndex - 1)))
            {
                DrawActiveBackFrame(rect, pListItem2);
            }
        }
    }

    if (m_iSelectedItem != -1 && m_bShowSelectedItem)
    {
        Frect rect;
        GetAbsoluteRect(rect);
        for (auto it = m_ChildWndList.begin(); it != m_ChildWndList.end(); ++it)
        {
            CUIListItem* pListItem2 = smart_cast<CUIListItem*>(*it);
            if (!pListItem2)
                continue;
            if (pListItem2->GetGroupID() == -1)
                continue;
            if (pListItem2->GetIndex() == m_iSelectedItem)
            {
                GEnv.UI->PushScissor(rect);

                DrawActiveBackFrame(rect, pListItem2);

                GEnv.UI->PopScissor();
            }
        }
    }

    CUIWindow::Draw();
}

void CUIListWnd::SetItemWidth(float iItemWidth)
{
    m_iItemWidth = iItemWidth;
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::SetItemHeight(float iItemHeight)
{
    m_iItemHeight = iItemHeight;
    m_iRowNum = iFloor(GetHeight() / iItemHeight);
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::Reset()
{
    for (LIST_ITEM_LIST_it it = m_ItemList.begin(); m_ItemList.end() != it; ++it)
    {
        (*it)->Reset();
    }

    ResetAll();

    inherited::Reset();
}

//////////////////////////////////////////////////////////////////////////
//находит первый элемент с заданной pData, иначе -1
//////////////////////////////////////////////////////////////////////////

int CUIListWnd::FindItem(void* pData)
{
    int i = 0;
    for (LIST_ITEM_LIST_it it = m_ItemList.begin(); m_ItemList.end() != it; ++it, ++i)
    {
        if ((*it)->GetData() == pData)
            return i;
    }
    return -1;
}

int CUIListWnd::FindItemWithValue(int iValue)
{
    int i = 0;
    for (LIST_ITEM_LIST_it it = m_ItemList.begin(); m_ItemList.end() != it; ++it, ++i)
    {
        if ((*it)->GetValue() == iValue)
            return i;
    }
    return -1;
}

bool CUIListWnd::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
    EnsureInit();
#if defined(XR_PLATFORM_ANDROID)
    // Старый список (моды, «Повелитель Зоны») листался только полосой
    // прокрутки, а в ней на пальце и строки не ухватить.
    SwipeCaptureRelease release{ this, mouse_action == WINDOW_LBUTTON_UP && m_swipeCaptured };
    if (release.on)
        m_swipeCaptured = false;
    if (mouse_action == WINDOW_LBUTTON_DOWN || mouse_action == WINDOW_LBUTTON_DB_CLICK)
    {
        // По полосе прокрутки -- как было: её тянут саму.
        m_swipeDown = x < m_iItemWidth;
        m_swipeMoved = false;
        m_swipeTravel = 0.0f;
        m_swipeCarry = 0.0f;
        if (m_swipeDown && GetParent())
        {
            GetParent()->SetCapture(this, true);
            m_swipeCaptured = true;
        }
    }
    else if (mouse_action == WINDOW_LBUTTON_UP)
        m_swipeDown = false;
    else if (mouse_action == WINDOW_MOUSE_MOVE && m_swipeDown && pInput->iGetAsyncKeyState(MOUSE_1))
    {
        const float dy = GetUICursor().GetCursorPositionDelta().y;
        m_swipeTravel += _abs(dy);
        m_swipeCarry += dy;
        // Палец при касании чуть ездит: порог выше, чем у CUIScrollView, иначе
        // короткое касание строки считалось свайпом и строка не выбиралась.
        if (!m_swipeMoved && m_swipeTravel > 12.0f)
        {
            // Это свайп, а не выбор: строка, на которую лёг палец, не
            // должна сработать на его подъёме.
            m_swipeMoved = true;
            for (CUIListItem* item : m_ItemList)
                item->SetButtonState(CUIButton::BUTTON_NORMAL);
        }
        if (m_iItemHeight > 0.0f)
        {
            // Палец вверх -- к концу списка.
            const int rows = int(m_swipeCarry / m_iItemHeight);
            if (rows != 0)
            {
                m_swipeCarry -= float(rows) * m_iItemHeight;
                const int last = _max(0, int(m_ItemList.size()) - m_iRowNum);
                const int first = std::clamp(m_iFirstShownIndex - rows, 0, last);
                if (first != m_iFirstShownIndex)
                {
                    m_iFirstShownIndex = first;
                    m_ScrollBar->SetScrollPos(s16(m_iFirstShownIndex));
                    UpdateList();
                }
            }
        }
        if (m_swipeMoved)
            return true;
    }
#endif
    switch (mouse_action)
    {
    case WINDOW_MOUSE_WHEEL_DOWN:
        m_ScrollBar->TryScrollInc();
        return true;
    case WINDOW_MOUSE_WHEEL_UP:
        m_ScrollBar->TryScrollDec();
        return true;
    }

    return inherited::OnMouseAction(x, y, mouse_action);
}

bool CUIListWnd::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    return inherited::OnKeyboardAction(dik, keyboard_action);
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::UpdateScrollBar()
{
    EnsureInit();
    if (m_bAlwaysShowScroll_enable)
    {
        m_ScrollBar->Show(m_bAlwaysShowScroll);
        return;
    }

    if ((int)m_ItemList.size() <= m_ScrollBar->GetPageSize())
        m_ScrollBar->Show(false);
    else
        m_ScrollBar->Show(true);
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::EnableScrollBar(bool enable)
{
    EnsureInit();
    m_ScrollBar->SetEnabled(enable);
    UpdateScrollBar();
}

void CUIListWnd::ActivateList(bool activity)
{
    m_bListActivity = activity;
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::ScrollToBegin()
{
    EnsureInit();
    m_ScrollBar->SetScrollPos((s16)m_ScrollBar->GetMinRange());
    m_iFirstShownIndex = m_ScrollBar->GetScrollPos();
    UpdateList();
}

//////////////////////////////////////////////////////////////////////////

void CUIListWnd::ScrollToEnd()
{
    EnsureInit();
    u32 pos = m_ScrollBar->GetMaxRange() - m_ScrollBar->GetPageSize() + 1;

    if ((int)pos > m_ScrollBar->GetMinRange())
        m_ScrollBar->SetScrollPos(pos);
    else
        m_ScrollBar->SetScrollPos(m_ScrollBar->GetMinRange());

    m_iFirstShownIndex = m_ScrollBar->GetScrollPos();
    UpdateList();
}

void CUIListWnd::ScrollToPos(int position, float center_y_ratio /*= 0.5f*/)
{
    EnsureInit();
    if (IsScrollBarEnabled())
    {
        int pos = position - iFloor(float(m_iRowNum) * center_y_ratio);
        clamp(pos, m_ScrollBar->GetMinRange(), (m_ScrollBar->GetMaxRange() - m_ScrollBar->GetPageSize() / + 1));
        m_ScrollBar->SetScrollPos(pos);
        m_iFirstShownIndex = m_ScrollBar->GetScrollPos();
        UpdateList();
    }
}

void CUIListWnd::Update()
{
    if (m_bUpdateMouseMove)
    {
        OnMouseAction(cursor_pos.x, cursor_pos.y, WINDOW_MOUSE_MOVE);
        m_bUpdateMouseMove = false;
    }

    if (const auto focused = CursorOverWindow() ? UI().Focus().GetFocused() : nullptr)
    {
        const auto parentItem = focused->GetWindowBeforeParent(this);

        const auto listItem = dynamic_cast<CUIListItem*>(parentItem);
        const auto currentSelectedItem = GetItem(GetSelectedItem());

        if (listItem && listItem != currentSelectedItem)
        {
            const auto prevPos = m_iFirstShownIndex;

            ScrollToPos(GetItemPos(listItem));

            if (prevPos != m_iFirstShownIndex)
            {
                SendMessage(listItem, BUTTON_CLICKED, nullptr);
                UI().GetUICursor().WarpToWindow(focused);
            }
        }
    }

    inherited::Update();
    if (m_ActiveBackgroundFrame)
        m_ActiveBackgroundFrame->Update();
}

void CUIListWnd::SetFocusedItem(int iNewFocusedItem)
{
    m_iFocusedItem = iNewFocusedItem;
    m_bForceFocusedItem = true;
    EnableActiveBackground(true);
    if (m_iFocusedItem >= 0)
        m_iFocusedItemGroupID = GetItem(m_iFocusedItem)->GetGroupID();
}

int CUIListWnd::GetItemPos(CUIListItem* pItem)
{
    LIST_ITEM_LIST_it it = m_ItemList.begin();
    for (u32 i = 0; i < m_ItemList.size(); ++i)
    {
        if (*it == pItem)
            return i;
        ++it;
    }

    return -1;
}

//////////////////////////////////////////////////////////////////////////

bool CUIListWnd::IsScrollBarEnabled()
{
    EnsureInit();
    return m_ScrollBar->GetEnabled();
}

void CUIListWnd::EnableActiveBackground(bool enable)
{
    m_bActiveBackground = enable;

    if (enable)
    {
        create_active_back();
    }
    else
        destroy_active_back();
}

void CUIListWnd::ShowSelectedItem(bool show)
{
    m_bShowSelectedItem = show;

    if (show)
    {
        create_active_back();
    }
    else
        destroy_active_back();
}

void CUIListWnd::create_active_back()
{
    if (m_ActiveBackgroundFrame)
        return;

    m_ActiveBackgroundFrame = xr_new<CUIFrameLineWnd>("Active background frame");
    m_ActiveBackgroundFrame->SetWndSize({ GetWidth(), 18.0f });
    m_ActiveBackgroundFrame->InitTexture("ui_listline");
}

void CUIListWnd::destroy_active_back()
{
    if (!m_bShowSelectedItem && !m_bActiveBackground)
        xr_delete(m_ActiveBackgroundFrame);
}
