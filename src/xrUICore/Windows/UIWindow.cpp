#include "pch.hpp"

#include "UIWindow.h"

#include "Cursor/UICursor.h"
#include "xrEngine/editor_helper.h"

CUIWindow::CUIWindow(pcstr window_name) : m_windowName(window_name)
{
    Show(true);
    Enable(true);
}

CUIWindow::~CUIWindow()
{
    VERIFY(!(GetParent() && IsAutoDelete()));

    CUIWindow* parent = GetParent();
    bool ad = IsAutoDelete();
    if (parent && !ad)
        parent->CUIWindow::DetachChild(this);

    DetachAll();
}

void CUIWindow::Draw()
{
#if defined(XR_PLATFORM_ANDROID)
    // По индексу: если Draw ребёнка меняет список (вынимает или добавляет
    // окна), итератор повис бы в освобождённой памяти.
    for (size_t i = 0; i < m_ChildWndList.size(); ++i)
    {
        CUIWindow* child = m_ChildWndList[i];
        if (!child->IsShown())
            continue;
        if (child->GetCustomDraw())
            continue;
        child->Draw();
    }
#else
    for (auto it = m_ChildWndList.begin(); m_ChildWndList.end() != it; ++it)
    {
        if (!(*it)->IsShown())
            continue;
        if ((*it)->GetCustomDraw())
            continue;
        (*it)->Draw();
    }
#endif
}

void CUIWindow::Draw(float x, float y)
{
    SetWndPos(Fvector2().set(x, y));
    Draw();
}

void CUIWindow::Update()
{
    bool cursor_on_window = false;
    if (GetUICursor().IsVisible())
    {
        Fvector2 temp = GetUICursor().GetCursorPosition();
        Frect r;
        GetAbsoluteRect(r);
        // Запас на палец расширяет только попадание, но не рисунок и не
        // обрезку: об этом прямоугольнике больше никто не спрашивает.
        if (m_touch_padding > 0.f)
            r.grow(m_touch_padding, m_touch_padding);
        cursor_on_window = !!r.in(temp);
    }
    // RECEIVE and LOST focus
    if (m_bCursorOverWindow != cursor_on_window)
    {
        if (cursor_on_window)
            OnFocusReceive();
        else
            OnFocusLost();
    }

    for (auto it = m_ChildWndList.begin(); m_ChildWndList.end() != it; ++it)
    {
        if (!(*it)->IsShown())
            continue;
        (*it)->Update();
    }
}

void CUIWindow::AttachChild(CUIWindow* pChild)
{
    R_ASSERT(pChild);
    if (!pChild)
        return;

#if defined(XR_PLATFORM_ANDROID)
    // Окно уже ребёнок этого окна (скрипты модов вызывают AttachChild повторно): раньше fatal error, теперь запись в журнал
    // и пропуск (CoC на Pixel 7, 3.11).
    if (IsChild(pChild))
    {
        Msg("! CUIWindow::AttachChild: окно уже ребёнок этого окна -- пропускаю");
        return;
    }
#endif
    R_ASSERT(!IsChild(pChild));
#if defined(XR_PLATFORM_ANDROID)
    // Окно уже чей-то ребёнок -- вынимаем из прежнего списка. Иначе parent
    // перезаписывается, деструктор окна вынимает его только из нового
    // родителя, а в старом списке остаётся висячий указатель (вылет в
    // CUIMiniMap::Draw, 2.10).
    if (CUIWindow* old = pChild->GetParent(); old && old != this && old->IsChild(pChild))
    {
        auto it = std::find(old->m_ChildWndList.begin(), old->m_ChildWndList.end(), pChild);
        if (it != old->m_ChildWndList.end())
            old->m_ChildWndList.erase(it);
    }
#endif
    pChild->SetParent(this);
    m_ChildWndList.push_back(pChild);
}

void CUIWindow::DetachChild(CUIWindow* pChild)
{
    R_ASSERT(pChild);
    if (NULL == pChild)
        return;

    if (m_pMouseCapturer == pChild)
        SetCapture(pChild, false);

    //.	SafeRemoveChild			(pChild);
    auto it = std::find(m_ChildWndList.begin(), m_ChildWndList.end(), pChild);
    R_ASSERT(it != m_ChildWndList.end());
    m_ChildWndList.erase(it);

    pChild->SetParent(NULL);

    if (pChild->IsAutoDelete())
        xr_delete(pChild);
}

void CUIWindow::DetachAll()
{
    while (!m_ChildWndList.empty())
    {
        DetachChild(m_ChildWndList.back());
    }
}

void CUIWindow::GetAbsoluteRect(Frect& r) const
{
    auto parent = GetParent();
    if (parent == nullptr)
    {
        GetWndRect(r);
        return;
    }
    parent->GetAbsoluteRect(r);

    Frect rr;
    GetWndRect(rr);
    r.left += rr.left;
    r.top += rr.top;
    r.right = r.left + GetWidth();
    r.bottom = r.top + GetHeight();
}

//реакция на мышь
//координаты курсора всегда, кроме начального вызова
//задаются относительно текущего окна

// Двойное касание предметов (400 мс) считает сам предмет (CUICellItem): общее
// окно двойного клика шире 250 мс делало главное меню и опции отзывчивыми
// через раз -- быстрые нажатия превращались в двойной щелчок, который не все
// элементы считают нажатием.
#define DOUBLE_CLICK_TIME 250

#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
// Пальцем двойной щелчок не нужен (предметы считают двойное касание сами), и
// быстрые касания не должны превращаться в «двойной щелчок» -- не все элементы
// считают его нажатием (решение пользователя 30.09: задержка 0).
static u32 DoubleClickTime() { return pInput && pInput->TouchIsPrimary() ? 0u : u32(DOUBLE_CLICK_TIME); }
#else
static u32 DoubleClickTime() { return DOUBLE_CLICK_TIME; }
#endif

#if defined(XR_PLATFORM_ANDROID)
// Щит после закрытия выпадающего списка (14.11): выбор пункта (например, разрешения) касанием двигал ползунки и
// комбо под пальцем -- нажатие и отпускание после закрытия списка доставались окнам под ним. Пока щит активен,
// нажатия и отпускания у корневого окна гасятся.
u32 g_ui_touch_shield_until = 0;
#endif

bool CUIWindow::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
    cursor_pos.x = x;
    cursor_pos.y = y;

    if (WINDOW_LBUTTON_DOWN == mouse_action)
    {
        static u32 _last_db_click_frame = 0;
        const u32 dwCurTime = Device.dwTimeContinual;

        if ((_last_db_click_frame != Device.dwFrame) && (dwCurTime - m_dwLastClickTime < DoubleClickTime()))
        {
            mouse_action = WINDOW_LBUTTON_DB_CLICK;
            _last_db_click_frame = Device.dwFrame;
        }

        m_dwLastClickTime = dwCurTime;
    }

    if (GetParent() == NULL)
    {
        const Frect& wndRect = GetWndRect();
        if (!wndRect.in(cursor_pos))
            return false;
        //получить координаты относительно окна
        cursor_pos.x -= wndRect.left;
        cursor_pos.y -= wndRect.top;
    }

#if defined(XR_PLATFORM_ANDROID)
    if (!GetParent() && g_ui_touch_shield_until && Device.dwTimeContinual < g_ui_touch_shield_until &&
        (mouse_action == WINDOW_LBUTTON_DOWN || mouse_action == WINDOW_LBUTTON_UP || mouse_action == WINDOW_LBUTTON_DB_CLICK))
        return true;
#endif
    //если есть дочернее окно,захватившее мышь, то
    //сообщение направляем ему сразу
    if (m_pMouseCapturer)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Журнал касаний: кто держит мышь, когда палец лёг. Касание, ушедшее
        // захватившему окну, до остального окна не доходит.
        extern ENGINE_API int g_touch_log;
        if (g_touch_log && WINDOW_LBUTTON_DOWN == mouse_action && !GetParent())
        {
            string512 chain{};
            for (const CUIWindow* w = m_pMouseCapturer; w; w = w->GetMouseCapturer())
            {
                xr_strcat(chain, " > ");
                xr_strcat(chain, w->WindowName().c_str() ? w->WindowName().c_str() : "?");
                if (w->GetMouseCapturer() == w)
                    break;
            }
            Msg("* Касание: мышь у %s%s", WindowName().c_str() ? WindowName().c_str() : "?", chain);
        }
#endif
        m_pMouseCapturer->OnMouseAction(cursor_pos.x - m_pMouseCapturer->GetWndRect().left,
            cursor_pos.y - m_pMouseCapturer->GetWndRect().top, mouse_action);
        return true;
    }

    // handle any action
    switch (mouse_action)
    {
    case WINDOW_MOUSE_MOVE: OnMouseMove(); break;
    case WINDOW_MOUSE_WHEEL_DOWN: OnMouseScroll(WINDOW_MOUSE_WHEEL_DOWN); break;
    case WINDOW_MOUSE_WHEEL_UP: OnMouseScroll(WINDOW_MOUSE_WHEEL_UP); break;
    case WINDOW_MOUSE_WHEEL_LEFT: OnMouseScroll(WINDOW_MOUSE_WHEEL_LEFT); break;
    case WINDOW_MOUSE_WHEEL_RIGHT: OnMouseScroll(WINDOW_MOUSE_WHEEL_RIGHT); break;
    case WINDOW_LBUTTON_DOWN:
        if (OnMouseDown(MOUSE_1))
            return true;
        break;
    case WINDOW_RBUTTON_DOWN:
        if (OnMouseDown(MOUSE_2))
            return true;
        break;
    case WINDOW_CBUTTON_DOWN:
        if (OnMouseDown(MOUSE_3))
            return true;
        break;
    case WINDOW_LBUTTON_DB_CLICK:
        if (OnDbClick())
            return true;
        break;
    default: break;
    }

    //Проверка на попадание мыши в окно,
    //происходит в обратном порядке, чем рисование окон
    //(последние в списке имеют высший приоритет)
    WINDOW_LIST::reverse_iterator it = m_ChildWndList.rbegin();

    for (; it != m_ChildWndList.rend(); ++it)
    {
        CUIWindow* w = (*it);
#if defined(XR_PLATFORM_ANDROID)
        // Скрытое окно касаний не получает. Вкладки опций (и окна модов)
        // лежат друг на друге и скрываются, а не отключаются, -- касание
        // могло достаться скрытой вкладке вместо видимой.
        if (!w->IsShown())
            continue;
#endif
        // Запас на палец проверяем здесь же, по текущему положению курсора.
        //
        // The branch below falls back to CursorOverWindow, and that flag is
        // worked out once a frame, in Update. A touch delivers the move and
        // the press in the same frame, so at the moment of the press the flag
        // still describes where the finger was before -- and a hit that landed
        // in the widened ring rather than in the window itself was decided by
        // stale information, which is to say it was not decided at all.
        Frect wndRect = w->GetWndRect();
        if (w->GetTouchPadding() > 0.f)
            wndRect.grow(w->GetTouchPadding(), w->GetTouchPadding());
        if (wndRect.in(cursor_pos))
        {
            if (w->IsEnabled())
            {
                if (w->OnMouseAction(
                        cursor_pos.x - w->GetWndRect().left, cursor_pos.y - w->GetWndRect().top, mouse_action))
                    return true;
            }
        }
        else if (w->IsEnabled() && w->CursorOverWindow())
        {
            if (w->OnMouseAction(cursor_pos.x - w->GetWndRect().left, cursor_pos.y - w->GetWndRect().top, mouse_action))
                return true;
        }
    }

    return false;
}

void CUIWindow::OnMouseMove() {}
void CUIWindow::OnMouseScroll(float iDirection) {}
bool CUIWindow::OnDbClick()
{
    if (GetMessageTarget())
        GetMessageTarget()->SendMessage(this, WINDOW_LBUTTON_DB_CLICK);
    return false;
}

bool CUIWindow::OnMouseDown(int mouse_btn) { return false; }
void CUIWindow::OnMouseUp(int mouse_btn) {}
void CUIWindow::OnFocusReceive()
{
    m_dwFocusReceiveTime = Device.dwTimeGlobal;
    m_bCursorOverWindow = true;

    if (GetMessageTarget())
        GetMessageTarget()->SendMessage(this, WINDOW_FOCUS_RECEIVED, NULL);
}

void CUIWindow::OnFocusLost()
{
    m_dwFocusReceiveTime = 0;
    m_bCursorOverWindow = false;

    if (GetMessageTarget())
        GetMessageTarget()->SendMessage(this, WINDOW_FOCUS_LOST, NULL);
}

//Сообщение, посылаемое дочерним окном,
//о том, что окно хочет захватить мышь,
//все сообщения от нее будут направляться только
//ему в независимости от того где мышь
void CUIWindow::SetCapture(CUIWindow* pChildWindow, bool capture_status)
{
    if (GetParent())
    {
        GetParent()->SetCapture(this, capture_status);
    }

    if (capture_status)
    {
        //оповестить дочернее окно о потере фокуса мыши
        if (NULL != m_pMouseCapturer)
            m_pMouseCapturer->SendMessage(this, WINDOW_MOUSE_CAPTURE_LOST);

        m_pMouseCapturer = pChildWindow;
    }
    else
    {
        m_pMouseCapturer = NULL;
    }
}

//реакция на клавиатуру
bool CUIWindow::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    bool result;

    //если есть дочернее окно,захватившее клавиатуру, то
    //сообщение направляем ему сразу
    if (NULL != m_pKeyboardCapturer)
    {
        result = m_pKeyboardCapturer->OnKeyboardAction(dik, keyboard_action);

        if (result)
            return true;
    }

    WINDOW_LIST::reverse_iterator it = m_ChildWndList.rbegin();

    for (; it != m_ChildWndList.rend(); ++it)
    {
        if ((*it)->IsEnabled())
        {
            result = (*it)->OnKeyboardAction(dik, keyboard_action);

            if (result)
                return true;
        }
    }
    return false;
}

//реакция на геймпад
bool CUIWindow::OnControllerAction(int axis, const ControllerAxisState& state, EUIMessages controller_action)
{
    bool result;

    //если есть дочернее окно,захватившее клавиатуру, то
    //сообщение направляем ему сразу
    // XXX: introduce m_pControllerCapturer?
    if (NULL != m_pKeyboardCapturer)
    {
        result = m_pKeyboardCapturer->OnControllerAction(axis, state, controller_action);

        if (result)
            return true;
    }

    WINDOW_LIST::reverse_iterator it = m_ChildWndList.rbegin();

    for (; it != m_ChildWndList.rend(); ++it)
    {
        if ((*it)->IsEnabled())
        {
            result = (*it)->OnControllerAction(axis, state, controller_action);

            if (result)
                return true;
        }
    }
    return false;
}

bool CUIWindow::OnTextInput(pcstr text)
{
    bool result;

    // если есть дочернее окно,захватившее клавиатуру,
    // то сообщение направляем сразу ему
    if (nullptr != m_pKeyboardCapturer)
    {
        result = m_pKeyboardCapturer->OnTextInput(text);

        if (result)
            return true;
    }

    WINDOW_LIST::reverse_iterator it = m_ChildWndList.rbegin();

    for (; it != m_ChildWndList.rend(); ++it)
    {
        if ((*it)->IsEnabled())
        {
            result = (*it)->OnTextInput(text);

            if (result)
                return true;
        }
    }
    return false;
}

void CUIWindow::SetKeyboardCapture(CUIWindow* pChildWindow, bool capture_status)
{
    if (NULL != GetParent())
        GetParent()->SetKeyboardCapture(this, capture_status);

    if (capture_status)
    {
        if (m_pKeyboardCapturer != pChildWindow)
        {
            //оповестить дочернее окно о потере фокуса клавиатуры
            if (m_pKeyboardCapturer)
                m_pKeyboardCapturer->SendMessage(this, WINDOW_KEYBOARD_CAPTURE_LOST);

            m_pKeyboardCapturer = pChildWindow;
        }
    }
    else
        m_pKeyboardCapturer = NULL;
}

//обработка сообщений
void CUIWindow::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    //оповестить дочерние окна
    for (auto it = m_ChildWndList.begin(); m_ChildWndList.end() != it; ++it)
    {
        if ((*it)->IsEnabled())
            (*it)->SendMessage(pWnd, msg, pData);
    }
}

CUIWindow* CUIWindow::GetCurrentMouseHandler() { return GetTop()->GetChildMouseHandler(); }
CUIWindow* CUIWindow::GetChildMouseHandler()
{
    CUIWindow* pWndResult;
    WINDOW_LIST::reverse_iterator it = m_ChildWndList.rbegin();

    for (; it != m_ChildWndList.rend(); ++it)
    {
        Frect wndRect = (*it)->GetWndRect();
        // very strange code.... i can't understand difference between
        // first and second condition. I Got It from OnMouseAction() method;
        if (wndRect.in(cursor_pos))
        {
            if ((*it)->IsEnabled())
            {
                return pWndResult = (*it)->GetChildMouseHandler();
            }
        }
        else if ((*it)->IsEnabled() && (*it)->CursorOverWindow())
        {
            return pWndResult = (*it)->GetChildMouseHandler();
        }
    }

    return this;
}

//для перевода окна и потомков в исходное состояние
void CUIWindow::Reset()
{
    m_pMouseCapturer    = nullptr;
    m_pKeyboardCapturer = nullptr;
}

void CUIWindow::ResetAll()
{
    for (auto it = m_ChildWndList.begin(); m_ChildWndList.end() != it; ++it)
    {
        (*it)->Reset();
    }
}

CUIWindow* CUIWindow::GetMessageTarget() { return m_pMessageTarget ? m_pMessageTarget : GetParent(); }
bool CUIWindow::IsChild(CUIWindow* pPossibleChild) const
{
    WINDOW_LIST::const_iterator it = std::find(m_ChildWndList.begin(), m_ChildWndList.end(), pPossibleChild);
    return it != m_ChildWndList.end();
}

CUIWindow* CUIWindow::FindChild(const shared_str name)
{
    if (WindowName() == name)
        return this;

    WINDOW_LIST::const_iterator it = m_ChildWndList.begin();
    WINDOW_LIST::const_iterator it_e = m_ChildWndList.end();
    for (; it != it_e; ++it)
    {
        CUIWindow* pRes = (*it)->FindChild(name);
        if (pRes != NULL)
            return pRes;
    }
    return NULL;
}

void CUIWindow::SetParent(CUIWindow* pNewParent)
{
    R_ASSERT(!(m_pParentWnd && m_pParentWnd->IsChild(this)));

    m_pParentWnd = pNewParent;
}

void CUIWindow::ShowChildren(bool show)
{
    for (auto it = m_ChildWndList.begin(); m_ChildWndList.end() != it; ++it)
        (*it)->Show(show);
}

static bool is_in(Frect const& a, Frect const& b) // b in a
{
    return (a.x1 < b.x1) && (a.x2 > b.x2) && (a.y1 < b.y1) && (a.y2 > b.y2);
}

bool fit_in_rect(CUIWindow* w, Frect const& vis_rect, float border, float dx16pos) // this = hint wnd
{
    float const cursor_height = 43.0f;
    Fvector2 cursor_pos = GetUICursor().GetCursorPosition();
    if (UI().is_widescreen())
    {
        cursor_pos.x -= dx16pos;
    }

    if (!vis_rect.in(cursor_pos))
    {
        return false;
    }

    Frect rect;
    rect.set(-border, -border, w->GetWidth() - 2.0f * border, w->GetHeight() - 2.0f * border);
    rect.add(cursor_pos.x, cursor_pos.y);

    rect.sub(0.0f, rect.height() - border);
    if (!is_in(vis_rect, rect))
    {
        rect.sub(rect.width() - border, 0.0f);
    }
    if (!is_in(vis_rect, rect))
    {
        rect.add(0.0f, rect.height() - border);
    }
    if (!is_in(vis_rect, rect))
    {
        rect.add(rect.width() - border, cursor_height);
    }

    float yn = rect.top - vis_rect.height() + rect.height() - border + cursor_height;
    if (!is_in(vis_rect, rect))
    {
        rect.sub(0.0f, yn);
    }
    if (!is_in(vis_rect, rect))
    {
        rect.sub(rect.width() - border, 0.0f);
    }

    w->SetWndPos(rect.lt);
    return true;
}

bool CUIWindow::FillDebugTree(const CUIDebugState& debugState)
{
#ifndef MASTER_GOLD
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_OpenOnArrow;
    if (debugState.selected == this)
        flags |= ImGuiTreeNodeFlags_Selected;
    if (m_ChildWndList.empty())
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_Bullet;

    const bool open = ImGui::TreeNodeEx(this, flags, "%s (%s)", WindowName().c_str(), GetDebugType());

    const bool examined = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled);
    if (examined)
        debugState.examined = this;
    if (ImGui::IsItemClicked())
        debugState.select(this);

    if (debugState.settings.drawWndRects && (IsShown() || examined))
    {
        const auto& focus = UI().Focus();
        auto& colors = debugState.settings.colors;

        Frect rect;
        GetAbsoluteRect(rect);
        UI().ClientToScreenScaled(rect.lt, rect.lt.x, rect.lt.y);
        UI().ClientToScreenScaled(rect.rb, rect.rb.x, rect.rb.y);

        Fcolor color;
        const bool hovered = CursorOverWindow();

        if (examined)
            color = colors.examined;
        else if (focus.GetFocused() == this)
            color = colors.focused;
        else if (debugState.settings.coloredRects)
        {
            const u32 alpha = hovered ? 255 : 200;
            // This is pseudo RNG, so when we are seeding it with 'this' pointer
            // we can expect predictable and stable values (no *blinking* at all)
            CRandom rnd;
            rnd.seed((s32)(intptr_t)this);
            color = color_rgba(rnd.randI(255), rnd.randI(255), rnd.randI(255), alpha);
        }
        else if (focus.IsValuable(this))
            color = hovered ? colors.focusableValuableHovered : colors.focusableValuable;
        else if (focus.IsNonValuable(this))
            color = hovered ? colors.focusableNonValuableHovered : colors.focusableNonValuable;
        else
            color = hovered ? colors.normalHovered : colors.normal;

        const auto mainVP = ImGui::GetMainViewport();
        const auto draw_list = examined ? ImGui::GetForegroundDrawList(mainVP) : ImGui::GetBackgroundDrawList(mainVP);
        draw_list->AddRect((const ImVec2&)rect.lt, (const ImVec2&)rect.rb, color.get_windows());
    }

    if (open)
    {
        for (const auto& child : m_ChildWndList)
        {
            child->FillDebugTree(debugState);
        }
        if (!m_ChildWndList.empty())
            ImGui::TreePop();
    }

    return open;
#else
    UNUSED(debugState);
    return false;
#endif
}

void CUIWindow::FillDebugInfo()
{
#ifndef MASTER_GOLD
    if (!ImGui::CollapsingHeader(CUIWindow::GetDebugType()))
        return;

    ImGui::DragFloat2("Position", (float*)&m_wndPos);
    ImGui::DragFloat2("Size", (float*)&m_wndSize);

    bool v = m_bShowMe;
    if (ImGui::Checkbox("Visible", &v))
        m_bShowMe = v;

    v = m_bIsEnabled;
    if (ImGui::Checkbox("Enabled", &v))
        m_bIsEnabled = v;

    ImGui::Separator();
    ImGui::BeginDisabled();

    v = m_bAutoDelete;
    if (ImGui::Checkbox("Auto delete", &v))
        m_bAutoDelete = v;

    v = m_bCursorOverWindow;
    if (ImGui::Checkbox("Cursor over window", &v))
        m_bCursorOverWindow = v;

    v = m_bCustomDraw;
    if (ImGui::Checkbox("Custom draw", &v))
        v = m_bCustomDraw;

    ImGui::DragFloat2("Last cursor position", (float*)&cursor_pos);
    ImGui::DragScalar("Last click time", ImGuiDataType_U32, &m_dwLastClickTime);
    ImGui::DragScalar("Focus receive time", ImGuiDataType_U32, &m_dwFocusReceiveTime);
    ImGui::EndDisabled();

    ImGui::Separator();
    ImGui::LabelText("Parent", "%s", m_pParentWnd ? m_pParentWnd->WindowName().c_str() : "none");
    ImGui::LabelText("Mouse capturer", "%s", m_pMouseCapturer ? m_pMouseCapturer->WindowName().c_str() : "none");
    ImGui::LabelText("Keyboard capturer", "%s", m_pKeyboardCapturer ? m_pKeyboardCapturer->WindowName().c_str() : "none");
    ImGui::LabelText("Message target", "%s", m_pMessageTarget ? m_pMessageTarget->WindowName().c_str() : "none");
#endif
}
