#include "pch.hpp"
#include "UIComboBox.h"
#include "XML/UITextureMaster.h"
#include "ScrollBar/UIScrollBar.h"
#include "ListBox/UIListBoxItem.h"
#include "xrCore/xr_token.h"

#define CB_HEIGHT 20.0f

#if defined(XR_PLATFORM_ANDROID)
extern u32 g_ui_touch_shield_until;
#endif

CUIComboBox::CUIComboBox() : CUIWindow("CUIComboBox")
{
    AttachChild(&m_frameLine);
    AttachChild(&m_text);

    AttachChild(&m_list_frame);
    m_list_frame.AttachChild(&m_list_box);

    m_iListHeight = 0;
    m_bInited = false;
    m_eState = LIST_FONDED;
    m_textColor[0] = 0xff00ff00;

    UI().Focus().RegisterFocusable(this);
}

CUIComboBox::~CUIComboBox()
{
    UI().Focus().UnregisterFocusable(this);
}

void CUIComboBox::SetListLength(int length)
{
    R_ASSERT(0 == m_iListHeight);
    m_iListHeight = length;
}

void CUIComboBox::InitComboBox(Fvector2 pos, float width)
{
    const float lb_text_offset = 5.0f;

    m_bInited = true;
    if (0 == m_iListHeight)
        m_iListHeight = 4;

    CUIWindow::SetWndPos(pos);
    CUIWindow::SetWndSize(Fvector2().set(width, CB_HEIGHT));

    m_frameLine.InitIB(Fvector2().set(0, 0), Fvector2().set(width, CB_HEIGHT));

    // horizontal by default
    // Try to init enabled state with COP texture name
    // If it was successful then init highlighted state too
    if (m_frameLine.InitState(S_Enabled, "ui_inGame2_combobox_linetext", false))
    {
        m_frameLine.InitState(S_Highlighted, "ui_inGame2_combobox_linetext");
    }
    else // Try to initialize with SOC/CS texture names
    {
        m_frameLine.InitState(S_Enabled, "ui_cb_linetext_e", false);
        m_frameLine.InitState(S_Highlighted, "ui_cb_linetext_h", false);
    }

    // Edit Box on left side of frame line
    m_text.SetWndPos(Fvector2().set(lb_text_offset, 0.0f));
    m_text.SetWndSize(Fvector2().set(width - lb_text_offset, CB_HEIGHT));

    m_text.SetVTextAlignment(valCenter);
    m_text.SetTextColor(m_textColor[0]);
    m_text.Enable(false);

    // height of list equal to height of ONE element
    float item_height = 0.f;
    if (!CUITextureMaster::GetTextureHeight("ui_inGame2_combobox_line_b", item_height))
        CUITextureMaster::GetTextureHeight("ui_cb_listline_b", item_height);

    m_list_box.SetWndPos(Fvector2().set(lb_text_offset, 0.0f));
    m_list_box.SetWndSize(Fvector2().set(width - lb_text_offset, item_height * m_iListHeight));
    m_list_box.InitScrollView();
    m_list_box.SetTextColor(m_textColor[0]);
    m_list_box.SetItemHeight(item_height);

    if (CUITextureMaster::ItemExist("ui_inGame2_combobox_line_e"))
        m_list_box.SetSelectionTexture("ui_inGame2_combobox_line");
    else if (CUITextureMaster::ItemExist("ui_cb_listline_e"))
        m_list_box.SetSelectionTexture("ui_cb_listline");

    // frame(texture) for list
    if (!m_list_frame.InitTexture("ui_inGame2_combobox", false))
        m_list_frame.InitTexture("ui_cb_listbox", false);

    m_list_frame.SetWndSize(Fvector2().set(width, m_list_box.GetItemHeight() * m_iListHeight));
    m_list_frame.SetWndPos(Fvector2().set(0.0f, CB_HEIGHT));

    m_list_box.Show(true);
    m_list_frame.Show(false);
    m_list_box.SetMessageTarget(this);
}

#if defined(XR_PLATFORM_ANDROID)
// «Своё разрешение» (vid_mode, пункт 1000): окно настроек показывает под списком поля ширины и высоты, пока выбран он.
extern ENGINE_API int g_vid_custom_ui;
extern ENGINE_API int g_vid_custom_dirty;
static constexpr int VID_CUSTOM_ID = 1000;
// У списка, созданного скриптом, привязки к настройке нет (m_entry пуст): сравнивать строку с nullptr нельзя.
static bool is_vid_mode(const shared_str& entry) { return entry.size() && 0 == xr_strcmp(entry.c_str(), "vid_mode"); }
#endif

CUIListBoxItem* CUIComboBox::AddItem_(LPCSTR str, int _data)
{
    R_ASSERT2(m_bInited, "Can't add item to ComboBox before Initialization");
    CUIListBoxItem* itm = m_list_box.AddTextItem(str);
    itm->SetData((void*)(__int64)_data);
    return itm;
}

void CUIComboBox::OnListItemSelect()
{
    m_text.SetText(m_list_box.GetSelectedText());
    CUIListBoxItem* itm = m_list_box.GetSelectedItem();

    const int bk_itoken_id = m_itoken_id;

    m_itoken_id = (int)(__int64)itm->GetData();
#if defined(XR_PLATFORM_ANDROID)
    if (is_vid_mode(m_entry))
        g_vid_custom_ui = m_itoken_id == VID_CUSTOM_ID ? 1 : 0;
#endif
    ShowList(false);

    if (bk_itoken_id != m_itoken_id)
        GetMessageTarget()->SendMessage(this, LIST_ITEM_SELECT, nullptr);
}

void CUIComboBox::SetText(LPCSTR text)
{
    if (!text)
        return;

    m_text.SetText(text);
}

void CUIComboBox::disable_id(int id)
{
    if (m_disabled.end() == std::find(m_disabled.begin(), m_disabled.end(), id))
        m_disabled.push_back(id);
}

void CUIComboBox::enable_id(int id)
{
    xr_vector<int>::iterator it = std::find(m_disabled.begin(), m_disabled.end(), id);

    if (m_disabled.end() != it)
        m_disabled.erase(it);
}

void CUIComboBox::SetCurrentOptValue()
{
    m_list_box.Clear();
    const xr_token* tok = GetOptToken();

    if (!tok)
    {
        // Мод описал в окне опций список для команды, которой в этой сборке нет (_colorgrading_preset и подобные --
        // настройки десктопных шейдеров): раньше здесь был вылет «Option token doesnt exist», теперь пункт остаётся пустым.
        static xr_vector<shared_str> reported;
        const shared_str entry = m_entry.c_str();
        if (std::find(reported.begin(), reported.end(), entry) == reported.end())
        {
            reported.push_back(entry);
            Msg("! Опции: для [%s] нет списка значений -- пункт пропущен", m_entry.c_str());
        }
        return;
    }

	while (tok->name)
    {
        if (m_disabled.end() == std::find(m_disabled.begin(), m_disabled.end(), tok->id))
        {
#if defined(XR_PLATFORM_ANDROID)
            // Имя пункта «Своё разрешение» -- ключ строки: показываем перевод.
            if (tok->id == VID_CUSTOM_ID && is_vid_mode(m_entry))
                AddItem_(StringTable().translate(tok->name).c_str(), tok->id);
            else
#endif
            AddItem_(tok->name, tok->id);
        }
        tok++;
    }

    cpcstr cur_val = StringTable().translate(GetOptTokenValue()).c_str();
    m_text.SetText(cur_val);
    m_list_box.SetSelectedText(cur_val);

#if defined(XR_PLATFORM_ANDROID)
    // Разрешение: пункты списка подписаны частотой панели на момент его составления, а у телефона с плавающей
    // частотой (S26 Ultra, 60..120 Гц) она бывает другой, чем в текущем режиме, -- точного совпадения нет. Тогда
    // ниже ставился номер 1 «первый», а у разрешений это второй пункт, и выбор именно его не считался изменением:
    // 1476x680 не применялось, остальные -- да (жалоба 19.10). Сверяем по ширине и высоте без частоты.
    if (!m_list_box.GetSelectedItem() && is_vid_mode(m_entry))
    {
        u32 w = 0, h = 0;
        if (2 == sscanf(cur_val, "%ux%u", &w, &h))
        {
            for (u32 i = 0; i < m_list_box.GetSize(); ++i)
            {
                u32 iw = 0, ih = 0;
                if (2 == sscanf(m_list_box.GetText(i), "%ux%u", &iw, &ih) && iw == w && ih == h)
                {
                    m_list_box.SetSelectedIDX(i);
                    m_text.SetText(m_list_box.GetText(i));
                    break;
                }
            }
        }
    }
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Текущего размера нет среди обычных пунктов -- значит, это своё разрешение: выбираем его пункт, поля покажут размер.
    if (!m_list_box.GetSelectedItem() && is_vid_mode(m_entry))
    {
        for (u32 i = 0; i < m_list_box.GetSize(); ++i)
        {
            CUIListBoxItem* item = m_list_box.GetItemByIDX(int(i));
            if (item && (int)(__int64)item->GetData() == VID_CUSTOM_ID)
            {
                m_list_box.SetSelectedIDX(i);
                m_text.SetText(m_list_box.GetText(i));
                break;
            }
        }
    }
#endif

    if (CUIListBoxItem* itm = m_list_box.GetSelectedItem())
        m_itoken_id = (int)(__int64)itm->GetData();
#if defined(XR_PLATFORM_ANDROID)
    else
        m_itoken_id = -1; // текущее значение не нашлось в списке: изменением считается выбор любого пункта
#else
    else
        m_itoken_id = 1; // first
#endif
}

void CUIComboBox::SaveBackUpOptValue()
{
    m_opt_backup_value = m_itoken_id;
#if defined(XR_PLATFORM_ANDROID)
    if (is_vid_mode(m_entry))
    {
        g_vid_custom_ui = m_itoken_id == VID_CUSTOM_ID ? 1 : 0;
        g_vid_custom_dirty = 0;
    }
#endif
}

void CUIComboBox::UndoOptValue()
{
    m_itoken_id = m_opt_backup_value;
    OnChangedOptValue();
    SetItemToken(m_itoken_id);
    CUIOptionsItem::UndoOptValue();
}

void CUIComboBox::SaveOptValue()
{
    CUIOptionsItem::SaveOptValue();

    if (const xr_token* tok = GetOptToken())
    {
        cpcstr cur_val = get_token_name(tok, m_itoken_id);
        SaveOptStringValue(cur_val);
    }
}

bool CUIComboBox::IsChangedOptValue() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Размер своего разрешения правят в полях, а пункт остаётся тем же: это тоже изменение.
    if (m_itoken_id == VID_CUSTOM_ID && g_vid_custom_dirty && is_vid_mode(m_entry))
        return true;
#endif
    return m_opt_backup_value != m_itoken_id;
}
LPCSTR CUIComboBox::GetText() const { return m_text.GetText(); }
u32 CUIComboBox::GetSize() const { return m_list_box.GetSize(); }
LPCSTR CUIComboBox::GetTextOf(int index)
{
    if (u32(index) >= GetSize())
        return "";

    return m_list_box.GetText(index);
}

void CUIComboBox::SetItemIDX(int idx)
{
    m_list_box.SetSelectedIDX(idx);
    CUIListBoxItem* itm = m_list_box.GetSelectedItem();
    if (!itm) // отмена к значению, которого в списке не было (-1, см. SetCurrentOptValue)
        return;
    m_itoken_id = (int)(__int64)itm->GetData();
#if defined(XR_PLATFORM_ANDROID)
    if (is_vid_mode(m_entry))
        g_vid_custom_ui = m_itoken_id == VID_CUSTOM_ID ? 1 : 0;
#endif

    m_text.SetText(m_list_box.GetSelectedText());

    OnChangedOptValue();
}

void CUIComboBox::SetItemToken(int tok_id)
{
    const int idx = m_list_box.GetIdxByTAG(tok_id);
    SetItemIDX(idx);
}

bool CUIComboBox::SetNextItemSelected(bool next, bool loop)
{
    const auto lastItem = (int)m_list_box.GetSize() - 1;

    int idx = (int)m_list_box.GetSelectedIDX();

    if (next)
    {
        if (idx < lastItem)
            idx++;
        else if (loop)
            idx = 0;
        else
            return false;
    }
    else
    {
        if (idx > 0)
            --idx;
        else if (loop)
            idx = lastItem;
        else
            return false;
    }
    SetItemIDX(idx);
    return true;
}

void CUIComboBox::OnBtnClicked() { ShowList(!m_list_frame.IsShown()); }
void CUIComboBox::ShowList(bool bShow)
{
    if (bShow)
    {
        SetHeight(m_text.GetHeight() + m_list_box.GetHeight());
        m_list_frame.Show(true);
        m_eState = LIST_EXPANDED;
        GetParent()->SetCapture(this, true);
        UI().Focus().LockToWindow(&m_list_frame);
    }
    else
    {
#if defined(XR_PLATFORM_ANDROID)
        if (m_eState == LIST_EXPANDED)
            g_ui_touch_shield_until = Device.dwTimeContinual + 350;
#endif
        m_list_frame.Show(false);
        SetHeight(m_frameLine.GetHeight());
        m_eState = LIST_FONDED;
        GetParent()->SetCapture(this, false);
        if (UI().Focus().GetLocker() == &m_list_frame)
            UI().Focus().Unlock();
    }
}

void CUIComboBox::Update()
{
    CUIWindow::Update();
    if (!m_bIsEnabled)
    {
        m_frameLine.SetCurrentState(S_Disabled);
        m_text.SetTextColor(m_textColor[1]);
    }
    else
    {
        m_text.SetTextColor(m_textColor[0]);

        if (m_list_frame.IsShown())
        {
            Device.seqRender.Remove(this);
            Device.seqRender.Add(this, 3);
        }
    }
}

void CUIComboBox::OnFocusLost()
{
    CUIWindow::OnFocusLost();
    if (m_bIsEnabled)
        m_frameLine.SetCurrentState(S_Enabled);
    // Раскрывая список, ShowList запирает фокус в нём -- этот сброс фокуса со строки комбо закрывал список в тот же миг.
    if (m_eState == LIST_EXPANDED && pInput->IsCurrentInputTypeController() &&
        UI().Focus().GetLocker() != &m_list_frame)
        ShowList(false);
}

void CUIComboBox::OnFocusReceive()
{
    CUIWindow::OnFocusReceive();
    if (m_bIsEnabled)
        m_frameLine.SetCurrentState(S_Highlighted);
}

bool CUIComboBox::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
#if defined(XR_PLATFORM_ANDROID)
    // Раскрытый список листают пальцем: строка под пальцем выбирается только
    // касанием без свайпа, и только когда палец отпущен.
    if (mouse_action == WINDOW_LBUTTON_UP && m_touchPendingSelect)
    {
        CUIWindow::OnMouseAction(x, y, mouse_action);
        m_touchPendingSelect = false;
        if (!m_list_box.SwipeMoved())
            OnListItemSelect();
        return true;
    }
    struct in_down_guard
    {
        bool& flag;
        ~in_down_guard() { flag = false; }
    } in_down{ m_touchInDown };
    m_touchInDown = mouse_action == WINDOW_LBUTTON_DOWN || mouse_action == WINDOW_LBUTTON_DB_CLICK;
#endif
    if (CUIWindow::OnMouseAction(x, y, mouse_action))
        return true;
    if (mouse_action == WINDOW_LBUTTON_DOWN)
    {
        switch (m_eState)
        {
        case LIST_EXPANDED:
            if (!m_list_box.ScrollBar()->CursorOverWindow())
            {
                ShowList(false);
                return true;
            }
        case LIST_FONDED:
            OnBtnClicked();
            return true;
        }
    }
    else if (mouse_action == WINDOW_RBUTTON_DOWN)
    {
        SetNextItemSelected(true, true);
    }

    return false;
}

bool CUIComboBox::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (CUIWindow::OnKeyboardAction(dik, keyboard_action))
        return true;

    if (CursorOverWindow() && keyboard_action == WINDOW_KEY_PRESSED)
    {
        switch (GetBindedAction(dik, EKeyContext::UI))
        {
        case kUI_ACCEPT:
        case kUI_BACK:
            if (m_list_frame.IsShown())
            {
                ShowList(false);
                return true;
            }
            break;
        case kUI_MOVE_LEFT:
        {
            if (!m_list_frame.IsShown())
                SetNextItemSelected(false, false);
            return true;
        }
        case kUI_MOVE_RIGHT:
        {
            if (!m_list_frame.IsShown())
                SetNextItemSelected(true, false);
            return true;
        }
        case kUI_MOVE_UP:
        {
            if (m_list_frame.IsShown())
            {
                SetNextItemSelected(false, false);
                if (CUIListBoxItem* itm = m_list_box.GetSelectedItem())
                    UI().Focus().SetFocused(itm);
                return true;
            }
            break;
        }
        case kUI_MOVE_DOWN:
        {
            if (m_list_frame.IsShown())
            {
                SetNextItemSelected(true, false);
                if (CUIListBoxItem* itm = m_list_box.GetSelectedItem())
                    UI().Focus().SetFocused(itm);
                return true;
            }
            break;
        }
        } // switch (action)
    }

    return false;
}

bool CUIComboBox::OnControllerAction(int axis, const ControllerAxisState& state, EUIMessages controller_action)
{
    if (CUIWindow::OnControllerAction(axis, state, controller_action))
        return true;

    if (CursorOverWindow())
    {
        if (IsBinded(kUI_MOVE, axis, EKeyContext::UI))
        {
            if (std::abs(state.x) > 0.5f && std::abs(state.y) < 0.2f)
            {
                if (!m_list_frame.IsShown())
                    SetNextItemSelected(state.x > 0, false);
                return true;
            }
            if (std::abs(state.y) > 0.5f && std::abs(state.x) < 0.2f)
            {
                if (m_list_frame.IsShown())
                {
                    SetNextItemSelected(state.y > 0, false);
                    if (CUIListBoxItem* itm = m_list_box.GetSelectedItem())
                        UI().Focus().SetFocused(itm);
                    return true;
                }
            }
        }
    }

    return false;
}

void CUIComboBox::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    CUIWindow::SendMessage(pWnd, msg, pData);

    switch (msg)
    {
    case LIST_ITEM_CLICKED:
        if (pWnd == &m_list_box)
        {
#if defined(XR_PLATFORM_ANDROID)
            if (m_touchInDown)
            {
                m_touchPendingSelect = true;
                break;
            }
#endif
            OnListItemSelect();
        }
        break;
    default: break;
    }
}

void CUIComboBox::OnRender()
{
    if (IsShown())
    {
        if (m_list_frame.IsShown())
        {
            m_list_frame.Draw();
            Device.seqRender.Remove(this);
        }
    }
}

void CUIComboBox::Draw() { CUIWindow::Draw(); }
void CUIComboBox::ClearList()
{
    m_list_box.Clear();
    m_text.SetText("");
    m_itoken_id = 0;
    ShowList(false);
    m_disabled.clear();
}

void CUIComboBox::SetSelectedIDX(u32 idx)
{
    m_list_box.SetSelectedIDX(idx);
}

u32 CUIComboBox::GetSelectedIDX()
{
    return m_list_box.GetSelectedIDX();
}
