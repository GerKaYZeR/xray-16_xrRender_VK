#include "StdAfx.h"
#include "UIDialogWnd.h"

CUIDialogWnd::CUIDialogWnd(pcstr window_name) : CUIWindow(window_name)
{
    m_pParentHolder = NULL;
    m_bWorkInPause = false;
    m_bShowMe = false;
}

CUIDialogWnd::~CUIDialogWnd()
{
    // Окно скрипта мода удалил сборщик мусора Lua, пока оно числилось в списках держателя: TopInputReceiver()
    // возвращал уже освобождённый объект, вызов NeedCursor() шёл по чужой таблице (Tecno CK7n, Poco C65: вылет в
    // CDialogHolder::UpdateCursorVisibility при загрузке, 20.11).
    if (m_pParentHolder)
    {
        m_pParentHolder->OnDialogDestroyed(this);
        m_pParentHolder = nullptr;
    }
}
void CUIDialogWnd::Show(bool status)
{
#if defined(XR_PLATFORM_ANDROID)
    const bool was_shown = IsShown();
#endif
    inherited::Show(status);

    if (status)
    {
        ResetAll();
#if defined(XR_PLATFORM_ANDROID)
        // Окно прятали, пока палец ещё лежал (редактор раскладки прячет
        // главное меню; выход из него -- системной «Назад»): захват мыши
        // оставался у того, кого касались, и касания уходили только ему --
        // кнопки модов в меню не нажимались, пока не тронешь само меню.
        // Только при появлении: Show(true) зовут и у видимого окна, и сброс
        // посреди касания срывал обычный щелчок.
        if (!was_shown)
        {
            if (CUIWindow* capturer = GetMouseCapturer())
            {
                SetCapture(capturer, false);
            }
        }
#endif
    }
}

bool CUIDialogWnd::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (!IR_process())
        return false;
    if (inherited::OnKeyboardAction(dik, keyboard_action))
        return true;
    return false;
}

bool CUIDialogWnd::OnControllerAction(int axis, const ControllerAxisState& state, EUIMessages controller_action)
{
    if (!IR_process())
        return false;
    if (inherited::OnControllerAction(axis, state, controller_action))
        return true;
    return false;
}

bool CUIDialogWnd::IR_process()
{
    if (!IsEnabled())
        return false;

    if (GetHolder() && GetHolder()->IgnorePause())
        return true;

    if (Device.Paused() && !WorkInPause())
        return false;

    return true;
}

void CUIDialogWnd::FillDebugInfo()
{
#ifndef MASTER_GOLD
    CUIWindow::FillDebugInfo();

    if (ImGui::CollapsingHeader(CUIDialogWnd::GetDebugType()))
    {
        ImGui::LabelText("Current holder", "%s", m_pParentHolder ? m_pParentHolder->GetDebugType() : "none");
        ImGui::LabelText("Work in pause", m_bWorkInPause ? "true" : "false");
    }
#endif
}

CDialogHolder* CurrentDialogHolder();

void CUIDialogWnd::ShowOrHideDialog(bool bDoHideIndicators)
{
    if (IsShown())
        GetHolder()->StopDialog(this);
    else
        CurrentDialogHolder()->StartDialog(this, bDoHideIndicators);
}

void CUIDialogWnd::ShowDialog(bool bDoHideIndicators)
{
    if (!IsShown())
        CurrentDialogHolder()->StartDialog(this, bDoHideIndicators);
}

void CUIDialogWnd::HideDialog()
{
    if (GetHolder() && IsShown())
        GetHolder()->StopDialog(this);
}
