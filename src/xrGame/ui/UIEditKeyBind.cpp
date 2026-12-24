#include "StdAfx.h"

#include "UIEditKeyBind.h"
#include "xrEngine/xr_input.h"
#include "xrEngine/xr_level_controller.h"
#include "Common/object_broker.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrUICore/XML/UITextureMaster.h"

CUIEditKeyBind::CUIEditKeyBind(bool primary, bool isGamepadBinds /*= false*/)
    : CUIStatic("CUIEditKeyBind")
{
    m_primary = primary;
    m_isGamepadBinds = isGamepadBinds;
    m_isEditMode = false;
    TextItemControl()->SetTextComplexMode(false);
    m_keyboard = NULL;
    m_opt_backup_value = NULL;
    m_action = NULL;
    UI().Focus().RegisterFocusable(this);
}

#if defined(XR_PLATFORM_ANDROID)
static CUIEditKeyBind* s_touch_active = nullptr; // поле, показавшее экранную клавиатуру
#endif

CUIEditKeyBind::~CUIEditKeyBind()
{
#if defined(XR_PLATFORM_ANDROID)
    if (m_touch_kbd)
    {
        m_touch_kbd = false;
        if (s_touch_active == this)
            s_touch_active = nullptr;
        if (pInput)
            pInput->DisableTextInput();
    }
    if (s_touch_active == this)
        s_touch_active = nullptr;
#endif
    UI().Focus().UnregisterFocusable(this);
}

u32 CutStringByLength(CGameFont* font, LPCSTR src, pstr dst, u32 dst_size, float length)
{
    if (font->IsMultibyte())
    {
        u16 nPos = font->GetCutLengthPos(length, src);
        VERIFY(nPos < dst_size);
        strncpy_s(dst, dst_size, src, nPos);
        dst[nPos] = '\0';
        return nPos;
    }
    else
    {
        float text_len = font->SizeOf_(src);
        UI().ClientToScreenScaledWidth(text_len);
        VERIFY(xr_strlen(src) <= dst_size);
        xr_strcpy(dst, dst_size, src);

        while (text_len > length)
        {
            dst[xr_strlen(dst) - 1] = 0;
            VERIFY(xr_strlen(dst));
            text_len = font->SizeOf_(dst);
            UI().ClientToScreenScaledWidth(text_len);
        }

        return xr_strlen(dst);
    }
}

void CUIEditKeyBind::SetText(const char* text)
{
    if (!text || 0 == xr_strlen(text))
        TextItemControl()->SetText("---");
    else
    {
        string256 buff;

        CutStringByLength(TextItemControl()->GetFont(), text, buff, sizeof(buff), GetWidth());

        TextItemControl()->SetText(buff);
    }
}

void CUIEditKeyBind::InitKeyBind(Fvector2 pos, Fvector2 size)
{
    CUIStatic::SetWndPos(pos);
    CUIStatic::SetWndSize(size);

    if (CUITextureMaster::ItemExist("ui_listline2")) // cop
        InitTexture("ui_listline2");
    else if (CUITextureMaster::ItemExist("ui_options_string")) // soc
        InitTexture("ui_options_string");
    else if (CUITextureMaster::ItemExist("ui_options_string_back")) // cs (exists in soc also, that's why it's last)
        InitTexture("ui_options_string_back");

    TextItemControl()->SetFont(UI().Font().pFontLetterica16Russian);
    SetStretchTexture(true);
    SetEditMode(false);
}

// Выход из режима выбора клавиши: выбрана клавиша или нажали мимо.
void CUIEditKeyBind::ExitEditMode()
{
#if defined(XR_PLATFORM_ANDROID)
    m_force_exit = true;
    OnFocusLost();
    m_force_exit = false;
#else
    OnFocusLost();
#endif
}

void CUIEditKeyBind::OnFocusLost()
{
#if defined(XR_PLATFORM_ANDROID)
    // Список настроек перехватывает мышь при касании, и фокус у поля
    // «теряется» каждый кадр, пока оно ждёт клавишу с экранной клавиатуры.
    // Выходит оно само: выбрана клавиша, коснулись другого поля, закрыли
    // окно (решение пользователя 30.09).
    // Мышь -- так же (23.10): щелчок по полю тут же «терял» фокус, и поле не ждало клавишу вовсе.
    if (m_isEditMode && (m_touch_kbd || m_mouse_edit) && !m_force_exit)
        return;
#endif
    CUIStatic::OnFocusLost();
    SetEditMode(false);
    TextItemControl()->SetTextColor((subst_alpha(TextItemControl()->GetTextColor(), color_get_A(0xffffffff))));
}

bool CUIEditKeyBind::OnMouseDown(int mouse_btn)
{
#if defined(XR_PLATFORM_ANDROID)
    // Повторное касание поля, которое ждёт клавишу с экранной клавиатуры, --
    // не клавиша «мышь 1»: поле ждёт дальше.
    if (m_isEditMode && m_touch_kbd && mouse_btn == MOUSE_1 && pInput->TouchIsPrimary())
    {
        pInput->ShowScreenKeyboard();
        return true;
    }
#endif
    if (m_isEditMode)
    {
        string64 message;

        m_keyboard = DikToPtr(mouse_btn, true);
        if (!m_keyboard)
            return true;

        SetValue();
        ExitEditMode();

        xr_strcpy(message, m_action->action_name);
        xr_strcat(message, "=");
        xr_strcat(message, m_keyboard->key_name);
        SendMessage2Group("key_binding", message);

        return true;
    }

    if (mouse_btn == MOUSE_1)
        SetEditMode(m_bCursorOverWindow);

    return CUIStatic::OnMouseDown(mouse_btn);
}

bool CUIEditKeyBind::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (dik == MOUSE_1 || dik == MOUSE_2 || dik == MOUSE_3)
        return false;

    if (CUIStatic::OnKeyboardAction(dik, keyboard_action))
        return true;

    string64 message;
    if (m_isEditMode)
    {
        const bool is_gamepad_key = dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX;

        // strictly separate keyboard/mouse from gamepad bindings
        if (m_isGamepadBinds != is_gamepad_key)
            return true;

        m_keyboard = DikToPtr(dik, true);
        if (!m_keyboard)
            return true;

        SetValue();

        xr_strcpy(message, m_action->action_name);
        xr_strcat(message, "=");
        xr_strcat(message, m_keyboard->key_name);
        ExitEditMode();
        SendMessage2Group("key_binding", message);
        return true;
    }
    return false;
}

bool CUIEditKeyBind::OnControllerAction(int axis, const ControllerAxisState& state, EUIMessages controller_action)
{
    if (CUIStatic::OnControllerAction(axis, state, controller_action))
        return true;

    if (m_isEditMode)
    {
        // strictly separate keyboard/mouse from gamepad bindings
        if (!m_isGamepadBinds)
            return true;

        m_keyboard = DikToPtr(axis, true);
        if (!m_keyboard)
            return true;

        SetValue();

        string64 message;
        xr_strcpy(message, m_action->action_name);
        xr_strcat(message, "=");
        xr_strcat(message, m_keyboard->key_name);
        ExitEditMode();
        SendMessage2Group("key_binding", message);
        return true;
    }

    return false;
}

void CUIEditKeyBind::Update()
{
    CUIStatic::Update();
}

void CUIEditKeyBind::SetEditMode(bool b)
{
    m_isEditMode = b;

#if defined(XR_PLATFORM_ANDROID)
    // Пальцем выбрать клавишу нечем, если не показать клавиатуру: нажатия
    // экранной клавиатуры приходят клавишами, как настоящие (решение
    // пользователя 30.09).
    if (b && !m_touch_kbd && pInput && pInput->TouchIsPrimary())
    {
        if (s_touch_active && s_touch_active != this)
            s_touch_active->ExitEditMode(); // другое поле -- прежнее выходит
        s_touch_active = this;
        m_touch_kbd = true;
        pInput->EnableTextInput();
    }
    else if (b && !m_touch_kbd)
    {
        // Щелчок мышью: поле ждёт клавишу, пока её не нажмут, не щёлкнут по другому полю или не закроют окно.
        if (s_touch_active && s_touch_active != this)
            s_touch_active->ExitEditMode();
        s_touch_active = this;
        m_mouse_edit = true;
    }
    if (!b && m_mouse_edit)
    {
        m_mouse_edit = false;
        if (s_touch_active == this)
            s_touch_active = nullptr;
    }
    if (!b && m_touch_kbd)
    {
        m_touch_kbd = false;
        if (s_touch_active == this)
            s_touch_active = nullptr;
        pInput->DisableTextInput();
    }
#endif

    if (b)
    {
        SetColorAnimation("ui_map_area_anim", LA_CYCLIC | LA_ONLYALPHA | LA_TEXTCOLOR);
        TextureOn();
        if (GetParent())
            GetParent()->SetKeyboardCapture(this, true);
    }
    else
    {
        SetColorAnimation(NULL, 0);
        TextureOff();
        if (GetParent())
            GetParent()->SetKeyboardCapture(this, false);
    }
}

void CUIEditKeyBind::AssignProps(const shared_str& entry, const shared_str& group)
{
    CUIOptionsItem::AssignProps(entry, group);
    m_action = ActionNameToPtr(entry.c_str());
}

void CUIEditKeyBind::SetValue()
{
    if (m_keyboard)
        SetText(m_keyboard->key_local_name.c_str());
    else
        SetText(NULL);
}

void CUIEditKeyBind::SetCurrentOptValue()
{
    VERIFY(m_action);
    if (!m_action)
        return;
    key_binding* binding = &g_key_bindings[m_action->id];

    int idx = (!m_isGamepadBinds) ? ((m_primary) ? 0 : 1) : 2;
    m_keyboard = binding->m_keyboard[idx];

    SetValue();
}

void CUIEditKeyBind::SaveOptValue()
{
    CUIOptionsItem::SaveOptValue();
    BindAction2Key();
}

void CUIEditKeyBind::SaveBackUpOptValue()
{
    CUIOptionsItem::SaveBackUpOptValue();
    m_opt_backup_value = m_keyboard;
}

void CUIEditKeyBind::UndoOptValue()
{
    m_keyboard = m_opt_backup_value;
    CUIOptionsItem::UndoOptValue();
}

bool CUIEditKeyBind::IsChangedOptValue() const
{
    return m_keyboard != m_opt_backup_value;
}

void CUIEditKeyBind::BindAction2Key()
{
    if (m_keyboard)
    {
        xr_string comm_bind = (!m_isGamepadBinds) ? ((m_primary) ? "bind " : "bind_sec ") : "bind_gpad ";
        comm_bind += m_action->action_name;
        comm_bind += " ";
        comm_bind += m_keyboard->key_name;
        Console->Execute(comm_bind.c_str());
    }
}

void CUIEditKeyBind::OnMessage(LPCSTR message)
{
    // message = "command=key"
    int eq = (int)strcspn(message, "=");

    if (!m_keyboard)
        return;

    if (0 != xr_strcmp(m_keyboard->key_name, message + eq + 1))
        return;

    string64 command;
    xr_strcpy(command, message);
    command[eq] = 0;

    if (0 == xr_strcmp(m_action->action_name, command))
        return; // fuck

    game_action* other_action = ActionNameToPtr(command);

    bool no_conflict  = IsGroupNotConflicted(m_action->key_group, other_action->key_group);
         no_conflict &= IsContextNotConflicted(m_action->key_context, other_action->key_context);
    if (no_conflict)
        return;

    SetText("---");
    m_keyboard = NULL;
}
