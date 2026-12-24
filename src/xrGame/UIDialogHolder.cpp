#include "StdAfx.h"
#include "xrEngine/xr_input.h"
#include "UIDialogHolder.h"
#include "ui/UIPadHud.h"
#include "ui/UIDragDropListEx.h"
#include "ui/UICellItem.h"
#include "ui/UIDialogWnd.h"
#include "ui/UIScriptWnd.h"
#include "UIGameCustom.h"
#include "xrUICore/Cursor/UICursor.h"
#include "Level.h"
#include "Actor.h"
#include "Actor_Flags.h"
#include "xrEngine/xr_level_controller.h"
#include "xrEngine/CustomHUD.h"
#if defined(XR_PLATFORM_ANDROID)
#include "ui/UIGameTutorial.h"
#include "GamePersistent.h"
extern CUISequencer* g_tutorial;
extern CUISequencer* g_tutorial2;
#endif

dlgItem::dlgItem(CUIWindow* pWnd)
{
    wnd = pWnd;
    enabled = true;
}

bool dlgItem::operator<(const dlgItem& itm) const { return (int)enabled > (int)itm.enabled; }
bool operator==(const dlgItem& i1, const dlgItem& i2) { return (i1.wnd == i2.wnd) && (i1.enabled == i2.enabled); }
recvItem::recvItem(CUIDialogWnd* r)
{
    m_item = r;
    m_flags.zero();
}
bool operator==(const recvItem& i1, const recvItem& i2) { return i1.m_item == i2.m_item; }

CDialogHolder::CDialogHolder()
{
    m_b_in_update = false;
    RegisterDebuggable();
}

void CDialogHolder::OnDialogDestroyed(CUIDialogWnd* dialog)
{
    for (auto it = m_input_receivers.begin(); it != m_input_receivers.end();)
    {
        if (it->m_item == dialog)
            it = m_input_receivers.erase(it);
        else
            ++it;
    }
    // Идёт обход m_dialogsToRender (OnFrame) -- элементы не стираем, а гасим: disabled-записи окно не трогают
    for (auto* list : { &m_dialogsToRender, &m_dialogsToRender_new })
    {
        for (auto& item : *list)
        {
            if (item.wnd == dialog)
            {
                item.enabled = false;
                item.wnd = nullptr;
            }
        }
    }
}

CDialogHolder::~CDialogHolder()
{
    // Окна, которые переживут держателя, не должны хранить указатель на него
    for (auto& r : m_input_receivers)
        if (r.m_item && r.m_item->GetHolder() == this)
            r.m_item->SetHolder(nullptr);
    for (auto* list : { &m_dialogsToRender, &m_dialogsToRender_new })
    {
        for (auto& item : *list)
        {
            if (!item.enabled || !item.wnd)
                continue;
            if (auto* dlg = dynamic_cast<CUIDialogWnd*>(item.wnd))
                if (dlg->GetHolder() == this)
                    dlg->SetHolder(nullptr);
        }
    }
    UnregisterDebuggable();
}

void CDialogHolder::StartMenu(CUIDialogWnd* pDialog, bool bDoHideIndicators)
{
    R_ASSERT(!pDialog->IsShown());

    AddDialogToRender(pDialog);
    SetMainInputReceiver(pDialog, false);

    if (UseIndicators() && !m_input_receivers.empty()) //Alundaio
    {
        bool b = !!psHUD_Flags.test(HUD_CROSSHAIR_RT);
        m_input_receivers.back().m_flags.set(recvItem::eCrosshair, b);

        b = CurrentGameUI()->GameIndicatorsShown();
        m_input_receivers.back().m_flags.set(recvItem::eIndicators, b);

        if (bDoHideIndicators)
        {
            psHUD_Flags.set(HUD_CROSSHAIR_RT, FALSE);
            CurrentGameUI()->ShowGameIndicators(false);
        }
    }
    pDialog->SetHolder(this);

    if (pDialog->NeedCursor())
    {
        GetUICursor().Show();
        m_become_visible_time = Device.dwTimeContinual;
    }

    if (g_pGameLevel)
    {
        CActor* A = smart_cast<CActor*>(Level().CurrentViewEntity());
        if (A && pDialog->StopAnyMove())
        {
            A->StopAnyMove();
        };
        if (A)
        {
            A->IR_OnKeyboardRelease(kWPN_ZOOM);
            A->IR_OnKeyboardRelease(kWPN_FIRE);
        }
    }
}

void CDialogHolder::StopMenu(CUIDialogWnd* pDialog)
{
    R_ASSERT(pDialog->IsShown());

    if (TopInputReceiver() == pDialog)
    {
        if (UseIndicators() && !m_input_receivers.empty()) //Alundaio
        {
            bool b = !!m_input_receivers.back().m_flags.test(recvItem::eCrosshair);
            psHUD_Flags.set(HUD_CROSSHAIR_RT, b);
            b = !!m_input_receivers.back().m_flags.test(recvItem::eIndicators);
            CurrentGameUI()->ShowGameIndicators(b);
        }

        SetMainInputReceiver(NULL, false);
    }
    else
        SetMainInputReceiver(pDialog, true);

    RemoveDialogToRender(pDialog);
    pDialog->SetHolder(NULL);

    if (!TopInputReceiver() || !TopInputReceiver()->NeedCursor())
        GetUICursor().Hide();
}

void CDialogHolder::AddDialogToRender(CUIWindow* pDialog)
{
    dlgItem itm(pDialog);
    itm.enabled = true;

    bool bAdd =
        (m_dialogsToRender_new.end() == std::find(m_dialogsToRender_new.begin(), m_dialogsToRender_new.end(), itm));
    if (!bAdd)
        return;

    bAdd = (m_dialogsToRender.end() == std::find(m_dialogsToRender.begin(), m_dialogsToRender.end(), itm));
    if (!bAdd)
        return;

    if (m_b_in_update)
        m_dialogsToRender_new.push_back(itm);
    else
        m_dialogsToRender.push_back(itm);

    pDialog->Show(true);
}

void CDialogHolder::RemoveDialogToRender(CUIWindow* pDialog)
{
    dlgItem itm(pDialog);
    itm.enabled = true;
    xr_vector<dlgItem>::iterator it = std::find(m_dialogsToRender.begin(), m_dialogsToRender.end(), itm);

    if (it != m_dialogsToRender.end())
    {
        (*it).wnd->Show(false);
        (*it).wnd->Enable(false);
        (*it).enabled = false;
    }
}

void CDialogHolder::DoRenderDialogs()
{
    ZoneScoped;

    xr_vector<dlgItem>::iterator it = m_dialogsToRender.begin();
    for (; it != m_dialogsToRender.end(); ++it)
    {
        if ((*it).enabled && (*it).wnd->IsShown())
            (*it).wnd->Draw();
    }
#if defined(XR_PLATFORM_ANDROID)
    // Играют с геймпада -- внизу подсказка, какая кнопка что делает (как в Enhanced Edition).
    PadLegendDraw(TopInputReceiver());
#endif
}

void CDialogHolder::OnExternalHideIndicators()
{
    xr_vector<recvItem>::iterator it = m_input_receivers.begin();
    xr_vector<recvItem>::iterator it_e = m_input_receivers.end();
    for (; it != it_e; ++it)
    {
        (*it).m_flags.set(recvItem::eIndicators, FALSE);
        (*it).m_flags.set(recvItem::eCrosshair, FALSE);
    }
}

CUIDialogWnd* CDialogHolder::TopInputReceiver()
{
    if (!m_input_receivers.empty())
        return m_input_receivers.back().m_item;
    return NULL;
};

void CDialogHolder::SetMainInputReceiver(CUIDialogWnd* ir, bool _find_remove)
{
    if (TopInputReceiver() == ir)
        return;

    if (!ir || _find_remove)
    {
        if (m_input_receivers.empty())
            return;

        if (!ir)
            m_input_receivers.pop_back();
        else
        {
            VERIFY(ir && _find_remove);

            u32 cnt = m_input_receivers.size();
            for (; cnt > 0; --cnt)
                if (m_input_receivers[cnt - 1].m_item == ir)
                {
                    m_input_receivers[cnt].m_flags.set(
                        recvItem::eCrosshair, m_input_receivers[cnt - 1].m_flags.test(recvItem::eCrosshair));
                    m_input_receivers[cnt].m_flags.set(
                        recvItem::eIndicators, m_input_receivers[cnt - 1].m_flags.test(recvItem::eIndicators));
                    xr_vector<recvItem>::iterator it = m_input_receivers.begin();
                    std::advance(it, cnt - 1);
                    m_input_receivers.erase(it);
                    break;
                }
        }
    }
    else
    {
        m_input_receivers.push_back(recvItem(ir));
    }
};

void CDialogHolder::StartDialog(CUIDialogWnd* pDialog, bool bDoHideIndicators)
{
#if defined(XR_PLATFORM_ANDROID)
    // Пальцем курсор в центр не переносим (решение пользователя 21.10: «Опции», «Загрузить игру»): видимый
    // курсор (и режим тачпада) остаётся там, где его оставили; мышь и геймпад -- как на ПК.
    const bool touch = pInput && pInput->TouchIsPrimary() && !pInput->IsCurrentInputTypeController();
    if (pDialog && pDialog->NeedCenterCursor() && !touch)
#else
    if (pDialog && pDialog->NeedCenterCursor())
#endif
    {
        GetUICursor().SetUICursorPosition({ UI_BASE_WIDTH / 2.0f, UI_BASE_HEIGHT / 2.0f });
    }
    StartMenu(pDialog, bDoHideIndicators);
}

void CDialogHolder::StopDialog(CUIDialogWnd* pDialog) { StopMenu(pDialog); }

void CDialogHolder::StartStopMenu(CUIDialogWnd* pDialog, bool bDoHideIndicators)
{
    if (pDialog->IsShown())
        StopDialog(pDialog);
    else
        StartDialog(pDialog, bDoHideIndicators);
}

void CDialogHolder::OnFrame()
{
    ZoneScoped;

    m_b_in_update = true;

    UpdateCursorVisibility();

    CUIDialogWnd* wnd = TopInputReceiver();
    if (wnd && wnd->IsEnabled())
    {
        wnd->Update();
    }
    // else
    {
        xr_vector<dlgItem>::iterator it = m_dialogsToRender.begin();
        for (; it != m_dialogsToRender.end(); ++it)
            if ((*it).enabled && (*it).wnd->IsEnabled())
                (*it).wnd->Update();
    }

    if (m_is_foremost)
        UI().Focus().Update(wnd);

    m_b_in_update = false;
    if (!m_dialogsToRender_new.empty())
    {
        m_dialogsToRender.insert(m_dialogsToRender.end(), m_dialogsToRender_new.begin(), m_dialogsToRender_new.end());
        m_dialogsToRender_new.clear();
    }

    std::sort(m_dialogsToRender.begin(), m_dialogsToRender.end());
    while (!m_dialogsToRender.empty() && (!m_dialogsToRender[m_dialogsToRender.size() - 1].enabled))
        m_dialogsToRender.pop_back();
}

void CDialogHolder::CleanInternals()
{
    while (!m_input_receivers.empty())
        m_input_receivers.pop_back();

    m_dialogsToRender.clear();
    GetUICursor().Hide();
}

void CDialogHolder::UpdateCursorVisibility()
{
    if (m_is_foremost && !GEnv.isDedicatedServer)
    {
        auto& cursor = GetUICursor();
        const bool cursor_is_visible = cursor.IsVisible();
        const bool need_cursor = TopInputReceiver() && TopInputReceiver()->NeedCursor();

        const u32 cur_time = Device.dwTimeContinual;

        g_ui_takes_input = need_cursor;
#if defined(XR_PLATFORM_ANDROID)
        // Последовательность, забравшая ввод («Игра окончена», ролик,
        // обучающий экран), тоже интерфейс: CUISequencer::Start ставит флаг,
        // а здесь он каждый кадр сбрасывался. Касание по «Нажмите для выхода
        // в главное меню» уходило в камеру, и выйти можно было только кнопкой
        // прыжка или «назад».
        // CGamePersistent keeps a third one of its own: Call of Pripyat's
        // "press any key" after a load (game_loaded) runs there, and a tap on
        // it turned the camera instead of starting the game.
        CUISequencer* intro = g_pGamePersistent ? GamePersistent().intro_sequencer() : nullptr;
        for (CUISequencer* seq : { g_tutorial, g_tutorial2, intro })
            if (seq && seq->IsActive() && seq->TakesInput())
                g_ui_takes_input = true;
#endif

        // These conditions are optimal, don't reorder.
        if (need_cursor)
        {
            if (!cursor_is_visible)
            {
                cursor.Show();
                m_become_visible_time = cur_time;
            }
        }
        else if (cursor_is_visible)
        {
            if (cur_time - m_become_visible_time > psControllerCursorAutohideTime * 1000.f)
                cursor.Hide();
        }
    }
}

bool CDialogHolder::IR_UIOnKeyboardPress(int dik)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    // mouse click
    if (dik == MOUSE_1 || dik == MOUSE_2 || dik == MOUSE_3)
    {
        Fvector2 cp = GetUICursor().GetCursorPosition();
        EUIMessages action =
            (dik == MOUSE_1) ? WINDOW_LBUTTON_DOWN : (dik == MOUSE_2) ? WINDOW_RBUTTON_DOWN : WINDOW_CBUTTON_DOWN;
        if (TIR->OnMouseAction(cp.x, cp.y, action))
            return true;
    }

    bool consumed = TIR->OnKeyboardAction(dik, WINDOW_KEY_PRESSED);
#if defined(XR_PLATFORM_ANDROID)
    // Окно-скрипт (сохранение, загрузка, диалоги) отвечает «обработано» на любую кнопку геймпада, и крестовина в нём
    // не делала ничего: «Сохранить» было не нажать (бетатестер 10.11). Направления крестовины идут дальше -- фокус на
    // соседний элемент, а если фокусировать нечего, курсор шагом (ниже).
    if (consumed && dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX && UI().GetUICursor().IsVisible() &&
        smart_cast<CUIDialogWndEx*>(TIR))
    {
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_MOVE_LEFT:
        case kUI_MOVE_RIGHT:
        case kUI_MOVE_UP:
        case kUI_MOVE_DOWN:
        case kUI_ACCEPT: consumed = false; break; // «Выбрать» нажимает там, где стоит курсор (блок ниже)
        default: break;
        }
    }
#endif
    if (consumed)
        return true;

#if defined(XR_PLATFORM_ANDROID)
    // Геймпад, как в Enhanced Edition: «Выбрать» (A) нажимает то, на чём фокус (курсор стоит на нём), --
    // окна, которые сами понимают «Выбрать» (списки, окна сообщений), уже ответили выше. RT остаётся щелчком.
    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_AXIS_MAX &&
        GetBindedAction(dik, EKeyContext::UI) == kUI_ACCEPT)
    {
        // Нажатие -- там, где стоит курсор: он ходит по экрану свободно, как мышь, и «подтягивать» его к центру
        // подсвеченного предмета нельзя (жалоба 3.11: курсор перепрыгивает на соседний предмет).
        const Fvector2 cp = GetUICursor().GetCursorPosition();
        m_pad_accept_down = true;
        TIR->OnMouseAction(cp.x, cp.y, WINDOW_LBUTTON_DOWN);
        return true;
    }
#endif

    if (UI().GetUICursor().IsVisible() && dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        FocusDirection direction = FocusDirection::Same;
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_MOVE_LEFT:  direction = FocusDirection::Left; break;
        case kUI_MOVE_RIGHT: direction = FocusDirection::Right; break;
        case kUI_MOVE_UP:    direction = FocusDirection::Up; break;
        case kUI_MOVE_DOWN:  direction = FocusDirection::Down; break;
        }

        if (direction != FocusDirection::Same)
        {
            auto& focus = UI().Focus();
            const auto focused = focus.GetFocused();
            const Fvector2 vec = focused ? focused->GetAbsoluteCenterPos() : UI().GetUICursor().GetCursorPosition();
            const auto [candidate, candidate2] = focus.FindClosestFocusable(vec, direction);

            if (candidate || candidate2)
            {
                focus.SetFocused(candidate ? candidate : candidate2);
#if defined(XR_PLATFORM_ANDROID)
                // Курсор -- за фокусом: подсветка под ним и нажатие «Выбрать» приходятся на тот же элемент.
                // Список предметов (рюкзак, обыск трупа) -- целиком одно окно: центр длинного списка -- это его конец,
                // и курсор «улетал в самый конец инвентаря» (бетатестер 10.11). В список идём к ближайшей ячейке.
                bool warped = false;
                if (auto* list = smart_cast<CUIDragDropListEx*>(focus.GetFocused()))
                {
                    CUICellItem* best = nullptr;
                    float best_d = type_max<float>;
                    for (u32 i = 0, n = list->ItemsCount(); i < n; ++i)
                    {
                        CUICellItem* cell = list->GetItemIdx(i);
                        if (!cell)
                            continue;
                        const Fvector2 c = cell->GetAbsoluteCenterPos();
                        const float d = _sqr(c.x - vec.x) + _sqr(c.y - vec.y);
                        if (d < best_d)
                        {
                            best_d = d;
                            best = cell;
                        }
                    }
                    if (best)
                    {
                        GetUICursor().SetUICursorPosition(best->GetAbsoluteCenterPos());
                        warped = true;
                    }
                }
                if (!warped)
                    GetUICursor().WarpToWindow(focus.GetFocused(), true);
                const Fvector2 cp = GetUICursor().GetCursorPosition();
                TIR->OnMouseAction(cp.x, cp.y, WINDOW_MOUSE_MOVE);
#endif
            }
#if defined(XR_PLATFORM_ANDROID)
            else
            {
                // В этой стороне нечего фокусировать (окна-скрипты: сохранение, загрузка, диалоги -- у их элементов нет
                // фокуса): крестовина двигает курсор шагом, «Выбрать» нажимает там, где он стоит. Раньше крестовина
                // в таких окнах не делала ничего, и «Сохранить» было не нажать (бетатестер 10.11).
                constexpr float step = 40.f;
                Fvector2 d{};
                switch (direction)
                {
                case FocusDirection::Left:  d.x = -step; break;
                case FocusDirection::Right: d.x = step;  break;
                case FocusDirection::Up:    d.y = -step; break;
                case FocusDirection::Down:  d.y = step;  break;
                default: break;
                }
                GetUICursor().MoveCursorByPad(d);
                const Fvector2 cp = GetUICursor().GetCursorPosition();
                TIR->OnMouseAction(cp.x, cp.y, WINDOW_MOUSE_MOVE);
            }
#endif
            return true;
        }
    }

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
            //				IR->IR_OnKeyboardPress(get_binded_action(dik));
            {
                EGameActions action = GetBindedAction(dik);
                if (action != kQUICK_USE_1 && action != kQUICK_USE_2 && action != kQUICK_USE_3 &&
                    action != kQUICK_USE_4)
                    IR->IR_OnKeyboardPress(action);
            }
            return (false);
        }
    }

    return true;
}

bool CDialogHolder::IR_UIOnKeyboardRelease(int dik)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    // mouse click
    if (dik == MOUSE_1 || dik == MOUSE_2 || dik == MOUSE_3)
    {
        Fvector2 cp = GetUICursor().GetCursorPosition();
        EUIMessages action =
            (dik == MOUSE_1) ? WINDOW_LBUTTON_UP : (dik == MOUSE_2) ? WINDOW_RBUTTON_UP : WINDOW_CBUTTON_UP;
        if (TIR->OnMouseAction(cp.x, cp.y, action))
            return true;
    }

#if defined(XR_PLATFORM_ANDROID)
    if (m_pad_accept_down && dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_AXIS_MAX &&
        GetBindedAction(dik, EKeyContext::UI) == kUI_ACCEPT)
    {
        m_pad_accept_down = false;
        const Fvector2 cp = GetUICursor().GetCursorPosition();
        TIR->OnMouseAction(cp.x, cp.y, WINDOW_LBUTTON_UP);
        return true;
    }
#endif

    if (TIR->OnKeyboardAction(dik, WINDOW_KEY_RELEASED))
        return true;

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnKeyboardRelease(GetBindedAction(dik));
            return (false);
        }
    }
    return true;
}

bool CDialogHolder::IR_UIOnTextInput(pcstr text)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    return TIR->OnTextInput(text);
}

bool CDialogHolder::IR_UIOnKeyboardHold(int dik)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    if (TIR->OnKeyboardAction(dik, WINDOW_KEY_HOLD))
        return true;

#if defined(XR_PLATFORM_ANDROID)
    // Присед держится удержанием клавиши каждый кадр. Окно, которое стоит
    // на месте (обыск трупа, торговля), забирало и его: игрок вставал, пока
    // осматривал труп, и садился снова на выходе. Сидеть, красться и
    // выглядывать окно отдаёт игроку, ходить -- нет (решение пользователя
    // 30.09).
    if (TIR->StopAnyMove() && g_pGameLevel)
    {
        const int action = GetBindedAction(dik);
        if (action == kCROUCH || action == kACCEL || action == kL_LOOKOUT || action == kR_LOOKOUT)
        {
            IGameObject* O = Level().CurrentEntity();
            IInputReceiver* IR = O ? smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O)) : nullptr;
            if (IR)
                IR->IR_OnKeyboardHold(action);
        }
        return true;
    }
#endif

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnKeyboardHold(GetBindedAction(dik));
            return false;
        }
    }
    return true;
}

bool CDialogHolder::IR_UIOnMouseWheel(float x, float y)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    UpdateCursorVisibility();

    // Vertical scroll is in higher priority
    EUIMessages wheelMessage;
    if (y > 0)
        wheelMessage = WINDOW_MOUSE_WHEEL_UP;
    else if (y < 0)
        wheelMessage = WINDOW_MOUSE_WHEEL_DOWN;
    else if (x > 0)
        wheelMessage = WINDOW_MOUSE_WHEEL_RIGHT;
    else
        wheelMessage = WINDOW_MOUSE_WHEEL_LEFT;

    const Fvector2 pos = GetUICursor().GetCursorPosition();
    TIR->OnMouseAction(pos.x, pos.y, wheelMessage);
    return true;
}

bool CDialogHolder::IR_UIOnMouseMove(int dx, int dy)
{
    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    UpdateCursorVisibility();

    if (GetUICursor().IsVisible())
    {
        GetUICursor().UpdateCursorPosition({ (float)dx, (float)dy });
        Fvector2 cPos = GetUICursor().GetCursorPosition();
        TIR->OnMouseAction(cPos.x, cPos.y, WINDOW_MOUSE_MOVE);
    }
    else if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnMouseMove(dx, dy);
            return false;
        }
    };
    return true;
}

bool CDialogHolder::IR_UIOnControllerPress(int dik, const ControllerAxisState& state)
{
    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        return IR_UIOnKeyboardPress(dik);
    }

    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    if (TIR->OnControllerAction(dik, state, WINDOW_KEY_PRESSED))
        return true;

    // simulate mouse click
    if (GetUICursor().IsVisible())
    {
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_MOVE:
        {
            return true;
        }
        case kUI_MOVE_SECONDARY:
        {
            if (TIR->StopAnyMove())
                return true;
            break;
        }
        case kUI_CLICK_1:
        {
            Fvector2 cp = GetUICursor().GetCursorPosition();
            TIR->OnMouseAction(cp.x, cp.y, WINDOW_LBUTTON_DOWN);
            return true;
        }
        case kUI_CLICK_2:
        {
            Fvector2 cp = GetUICursor().GetCursorPosition();
            TIR->OnMouseAction(cp.x, cp.y, WINDOW_RBUTTON_DOWN);
            return true;
        }
        } // switch (GetBindedAction(dik, EKeyContext::UI))
    }

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnControllerPress(dik, state);
            return false;
        }
    };
    return true;
}

bool CDialogHolder::IR_UIOnControllerRelease(int dik, const ControllerAxisState& state)
{
    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        return IR_UIOnKeyboardRelease(dik);
    }

    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    if (TIR->OnControllerAction(dik, state, WINDOW_KEY_RELEASED))
        return true;

    // simulate mouse click
    if (GetUICursor().IsVisible())
    {
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_MOVE:
        {
            return true;
        }
        case kUI_MOVE_SECONDARY:
        {
            if (TIR->StopAnyMove())
                return true;
            break;
        }
        case kUI_CLICK_1:
        {
            Fvector2 cp = GetUICursor().GetCursorPosition();
            TIR->OnMouseAction(cp.x, cp.y, WINDOW_LBUTTON_UP);
            return true;
        }
        case kUI_CLICK_2:
        {
            Fvector2 cp = GetUICursor().GetCursorPosition();
            TIR->OnMouseAction(cp.x, cp.y, WINDOW_RBUTTON_UP);
            return true;
        }
        } // switch (GetBindedAction(dik, EKeyContext::UI))
    }

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnControllerRelease(dik, state);
            return false;
        }
    };
    return true;
}

bool CDialogHolder::IR_UIOnControllerHold(int dik, const ControllerAxisState& state)
{
    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        return IR_UIOnKeyboardHold(dik);
    }

    CUIDialogWnd* TIR = TopInputReceiver();
    if (!TIR)
        return false;
    if (!TIR->IR_process())
        return false;

    if (TIR->OnControllerAction(dik, state, WINDOW_KEY_HOLD))
        return true;

    if (GetUICursor().IsVisible())
    {
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_MOVE:
        {
#if defined(XR_PLATFORM_ANDROID)
            // Правый стик ведёт курсор как мышь (14.11), как и левый: скорость растёт с квадратом отклонения, к предметам
            // курсор не липнет. Прыжки по элементам -- крестовиной.
            {
                Fvector2 d = state.xy;
                d.mul(state.magnitude * g_pad_cursor_speed * psControllerStickSensScale * Device.fTimeDeltaReal);
                GetUICursor().MoveCursorByPad(d);
                const Fvector2 cPos = GetUICursor().GetCursorPosition();
                TIR->OnMouseAction(cPos.x, cPos.y, WINDOW_MOUSE_MOVE);
                return true;
            }
#else
            if (state.magnitude < 0.9f)
                return true;
#endif

            FocusDirection direction;

            if (fis_zero(state.y))
            {
                if (state.x < 0)
                    direction = FocusDirection::Left;
                else
                    direction = FocusDirection::Right;
            }
            else if (state.y < 0)
            {
                if (fis_zero(state.x))
                    direction = FocusDirection::Up;
                else if (state.x < 0)
                    direction = FocusDirection::UpperLeft;
                else
                    direction = FocusDirection::UpperRight;
            }
            else
            {
                if (fis_zero(state.x)) // same x
                    direction = FocusDirection::Down;
                else if (state.x < 0)
                    direction = FocusDirection::LowerLeft;
                else
                    direction = FocusDirection::LowerRight;
            }

            auto& focus = UI().Focus();
            const auto focused = focus.GetFocused();
            const Fvector2 vec = focused ? focused->GetAbsoluteCenterPos() : UI().GetUICursor().GetCursorPosition();
            const auto [candidate, candidate2] = focus.FindClosestFocusable(vec, direction);

            if (candidate || candidate2)
            {
                focus.SetFocused(candidate ? candidate : candidate2);
            }
            return true;
        }
        case kUI_MOVE_SECONDARY:
        {
            if (TIR->StopAnyMove())
            {
                static float intensity = psCursorIntensityMin;

                if (state.magnitude > 0.1f)
                {
                    if (state.magnitude > 0.99f)
                        intensity += psCursorIntensityStep;
                    else
                        intensity -= psCursorIntensityStep;

                    clamp(intensity, psCursorIntensityMin, psCursorIntensityMax);
                }
                else
                {
                    intensity = psCursorIntensityMin;
                }

#if defined(XR_PLATFORM_ANDROID)
                // Курсор -- как мышь: скорость растёт с квадратом отклонения (лёгкий наклон -- точная доводка),
                // полный наклон пересекает экран примерно за две секунды; к предметам курсор не липнет.
                (void)intensity;
                {
                    Fvector2 d = state.xy;
                    d.mul(state.magnitude * g_pad_cursor_speed * psControllerStickSensScale * Device.fTimeDeltaReal);
                    GetUICursor().MoveCursorByPad(d);
                }
#else
                const float scale = Device.fTimeDeltaReal * intensity * psControllerStickSensScale * 100.f;

                Fvector2 newPos = state.xy;
                newPos.mul(scale);
                GetUICursor().UpdateCursorPosition(newPos);
#endif

                Fvector2 cPos = GetUICursor().GetCursorPosition();
                TIR->OnMouseAction(cPos.x, cPos.y, WINDOW_MOUSE_MOVE);
                return true;
            }
            break;
        }
        case kUI_CLICK_1:
        case kUI_CLICK_2:
        {
            return true;
        }
        } // switch (GetBindedAction(dik, EKeyContext::UI))
    }

    if (!TIR->StopAnyMove() && g_pGameLevel)
    {
        IGameObject* O = Level().CurrentEntity();
        if (O)
        {
            IInputReceiver* IR = smart_cast<IInputReceiver*>(smart_cast<CGameObject*>(O));
            if (IR)
                IR->IR_OnControllerHold(dik, state);
            return false;
        }
    };
    return true;
}

bool CDialogHolder::FillDebugTree(const CUIDebugState& debugState)
{
#ifndef MASTER_GOLD
    if (m_input_receivers.empty())
        ImGui::BulletText("Input receivers: 0");
    else
    {
        if (ImGui::TreeNode(&m_input_receivers, "Input receivers: %zu", m_input_receivers.size()))
        {
            for (const auto& item : m_input_receivers)
                item.m_item->FillDebugTree(debugState);
            ImGui::TreePop();
        }
    }

    if (m_dialogsToRender.empty())
        ImGui::BulletText("Dialogs to render: 0");
    else
    {
        if (ImGui::TreeNode(&m_dialogsToRender, "Dialogs to render: %zu", m_dialogsToRender.size()))
        {
            for (const auto& item : m_dialogsToRender)
                item.wnd->FillDebugTree(debugState);
            ImGui::TreePop();
        }
    }
#endif
    return true;
}

void CDialogHolder::FillDebugInfo()
{
#ifndef MASTER_GOLD
    if (ImGui::CollapsingHeader(CDialogHolder::GetDebugType()))
    {
        ImGui::DragScalar("Cursor become visible time", ImGuiDataType_U32, &m_become_visible_time);
        ImGui::Checkbox("Foremost", &m_is_foremost);
    }
#endif
}
