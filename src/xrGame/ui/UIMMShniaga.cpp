#include "StdAfx.h"
#include "UIMMShniaga.h"
#include "xrUICore/Cursor/UICursor.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "UIXmlInit.h"
#include "MMSound.h"
#include "game_base_space.h"
#include "Level.h"
#include "Common/object_broker.h"
#include <math.h>
#include "Actor.h"
#include "saved_game_wrapper.h"
#include "login_manager.h"
#include "MainMenu.h"
#include "xrGameSpy/GameSpy_Full.h"
#include "UIHelper.h"

extern string_path g_last_saved_game;

CUIMMMagnifer::CUIMMMagnifer() : CUIStatic(CUIMMMagnifer::GetDebugType()) {}

CUIMMMagnifer::~CUIMMMagnifer()
{
    if (GetPPMode())
        MainMenu()->UnregisterPPDraw(this);
}

void CUIMMMagnifer::SetPPMode()
{
    m_bPP = true;
    MainMenu()->RegisterPPDraw(this);
    Show(false);
};

void CUIMMMagnifer::ResetPPMode()
{
    if (GetPPMode())
    {
        MainMenu()->UnregisterPPDraw(this);
        m_bPP = false;
    }
}

////////////////////////////////////////////

CUIMMShniaga::CUIMMShniaga() : CUIWindow(CUIMMShniaga::GetDebugType())
{
    m_sound = xr_new<CMMSound>();

    m_view = xr_new<CUIScrollView>();
    AttachChild(m_view);
    m_shniaga = xr_new<CUIStatic>("Shniaga");
    AttachChild(m_shniaga);
    m_magnifier = xr_new<CUIMMMagnifer>();
    m_shniaga->AttachChild(m_magnifier);
    m_magnifier->SetPPMode();
    m_mag_pos = 0;

    m_selected = NULL;

    m_start_time = 0;
    m_origin = 0;
    m_destination = 0;
    m_run_time = 0;

    m_flags.zero();

    m_selected_btn = -1;
    m_page = epi_none;
}

CUIMMShniaga::~CUIMMShniaga()
{
    xr_delete(m_magnifier);
    xr_delete(m_shniaga);
    xr_delete(m_view);
    xr_delete(m_sound);

    delete_data(m_buttons);
    delete_data(m_buttons_new);
    delete_data(m_buttons_new_network);
}

void CUIMMShniaga::InitShniaga(CUIXml& xml_doc, LPCSTR path)
{
    string256 _path;

    CUIXmlInit::InitWindow(xml_doc, path, 0, this);
    strconcat(sizeof(_path), _path, path, ":shniaga:magnifire");
    CUIXmlInit::InitStatic(xml_doc, _path, 0, m_magnifier);
    m_mag_pos = m_magnifier->GetWndPos().x;
    strconcat(sizeof(_path), _path, path, ":shniaga");
    CUIXmlInit::InitStatic(xml_doc, _path, 0, m_shniaga);

    strconcat(sizeof(_path), _path, path, ":shniaga:left_anim");
    m_anims[0] = UIHelper::CreateStatic(xml_doc, _path, m_shniaga, false);

    strconcat(sizeof(_path), _path, path, ":shniaga:right_anim");
    m_anims[1] = UIHelper::CreateStatic(xml_doc, _path, m_shniaga, false);

    strconcat(sizeof(_path), _path, path, ":shniaga:left_grating");
    m_gratings[0] = UIHelper::CreateStatic(xml_doc, _path, m_shniaga, false);

    strconcat(sizeof(_path), _path, path, ":shniaga:right_grating");
    m_gratings[1] = UIHelper::CreateStatic(xml_doc, _path, m_shniaga, false);

    strconcat(sizeof(_path), _path, path, ":buttons_region");
    CUIXmlInit::InitScrollView(xml_doc, _path, 0, m_view);
    strconcat(sizeof(_path), _path, path, ":shniaga:magnifire:y_offset");
    m_offset = xml_doc.ReadFlt(_path, 0, 0);

    if (!g_pGameLevel || !g_pGameLevel->bReady)
    {
        if (!*g_last_saved_game || !CSavedGameWrapper::valid_saved_game(g_last_saved_game))
            CreateList(m_buttons, xml_doc, "menu_main");
        else
            CreateList(m_buttons, xml_doc, "menu_main_last_save");

        CreateList(m_buttons_new, xml_doc, "menu_new_game");
    }
    else
    {
        if (GameID() == eGameIDSingle)
        {
            VERIFY(Actor());
            if (Actor() && !Actor()->g_Alive())
                CreateList(m_buttons, xml_doc, "menu_main_single_dead");
            else
                CreateList(m_buttons, xml_doc, "menu_main_single");
        }
        else
            CreateList(m_buttons, xml_doc, "menu_main_mm");
    }
    CreateList(m_buttons_new_network, xml_doc, "menu_network_game", false);

    ShowMain();

    m_sound->Init(xml_doc, "menu_sound");
    m_sound->music_Play();
}

void CUIMMShniaga::OnDeviceReset() {}

void CUIMMShniaga::CreateList(xr_vector<CUIStatic*>& lst, CUIXml& xml_doc, LPCSTR path, bool required /*= true*/)
{
    u32 color;
    CGameFont* pF;

    float button_height = xml_doc.ReadAttribFlt("button", 0, "h");
    const float btn_height = xml_doc.ReadAttribFlt(path, 0, "btn_height");

    if (button_height == 0.0f && btn_height > button_height)
        button_height = btn_height;

    R_ASSERT(button_height > 0 || !required);

    CUIXmlInit::InitFont(xml_doc, path, 0, color, pF);
    if (!pF)
    {
        R_ASSERT(!required);
        return;
    }

    int nodes_num = xml_doc.GetNodesNum(path, 0, "btn");

    XML_NODE tab_node = xml_doc.NavigateToNode(path, 0);
    xml_doc.SetLocalRoot(tab_node);

    for (int i = 0; i < nodes_num; ++i)
    {
        auto* st = xr_new<CUIStatic>("Button");
        st->SetWndPos(Fvector2().set(0, 0));
        st->SetWndSize(Fvector2().set(m_view->GetDesiredChildWidth(), button_height));
        st->SetFont(pF);
        st->SetTextComplexMode(false);
        st->SetTextST(xml_doc.ReadAttrib("btn", i, "caption"));
        st->SetTextColor(color);
        st->SetTextAlignment(CGameFont::alCenter);
        st->SetVTextAlignment(valCenter);
        st->SetWindowName(xml_doc.ReadAttrib("btn", i, "name"));
        st->SetMessageTarget(this);

        lst.push_back(st);
    }
    xml_doc.SetLocalRoot(xml_doc.GetRoot());
}

void CUIMMShniaga::SetPage(enum_page_id page_id, LPCSTR xml_file, LPCSTR xml_path)
{
    VERIFY(m_page != page_id);
    xr_vector<CUIStatic*>* lst = nullptr;
    switch (page_id)
    {
    case epi_main:             lst = &m_buttons;             break;
    case epi_new_game:         lst = &m_buttons_new;         break;
    case epi_new_network_game: lst = &m_buttons_new_network; break;
    }
    CUIXml tmp_xml;
    tmp_xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, xml_file);
    // Скрипт меню OpenXRay (res/gamedata) при вошедшем профиле GameSpy ставит страницу «menu_main_logout» --
    // она есть только в разметке ЗП. В ЧН её нет, и меню падало при запуске (20.10, планшет после сетевых
    // тестов). Нет страницы в разметке -- оставляем прежнюю.
    if (!tmp_xml.NavigateToNode(xml_path, 0))
    {
        Msg("! Main menu: no page [%s] in %s, the page stays as it was", xml_path, xml_file);
        return;
    }
    delete_data(*lst);
    CreateList(*lst, tmp_xml, xml_path);
}

void CUIMMShniaga::ShowPage(enum_page_id page_id)
{
    switch (page_id)
    {
    case epi_main:
    {
        ShowMain();
        break;
    }
    case epi_new_game:
    {
        ShowNewGame();
        break;
    }
    case epi_new_network_game:
    {
        ShowNetworkGame();
        break;
    }
    }
}

void CUIMMShniaga::ShowMain()
{
    m_page = epi_main;
    m_view->Clear();
    for (u32 i = 0; i < m_buttons.size(); i++)
        m_view->AddWindow(m_buttons[i], false);

    // Страницы может не быть в разметке (в ЧН нет кнопок сетевой игры, а скрипт меню показывает её при
    // сохранённом профиле GameSpy): пустой список -- нечего выбирать, а [0] читал мимо (вылет при запуске, 20.10).
    if (!m_buttons.empty())
        SelectBtn(m_buttons[0]);
}

void CUIMMShniaga::ShowNewGame()
{
    m_page = epi_new_game;
    m_view->Clear();
    for (u32 i = 0; i < m_buttons_new.size(); i++)
        m_view->AddWindow(m_buttons_new[i], false);

    if (!m_buttons_new.empty())
        SelectBtn(m_buttons_new[0]);
}

void CUIMMShniaga::ShowNetworkGame()
{
    m_page = epi_new_network_game;
    m_view->Clear();

    for (u32 i = 0, count = m_buttons_new_network.size(); i < count; ++i)
    {
        m_view->AddWindow(m_buttons_new_network[i], false);
    }
    if (!m_buttons_new_network.empty())
        SelectBtn(m_buttons_new_network[0]);
}

bool CUIMMShniaga::IsButton(CUIWindow* st)
{
    for (u32 i = 0; i < m_buttons.size(); ++i)
        if (m_buttons[i] == st)
            return true;

    for (u32 i = 0; i < m_buttons_new.size(); ++i)
        if (m_buttons_new[i] == st)
            return true;

    for (u32 i = 0, count = m_buttons_new_network.size(); i < count; ++i)
        if (m_buttons_new_network[i] == st)
            return true;

    return false;
}

void CUIMMShniaga::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    CUIWindow::SendMessage(pWnd, msg, pData);
    if (IsButton(pWnd))
    {
        switch (msg)
        {
        case WINDOW_FOCUS_RECEIVED: SelectBtn(pWnd); break;
        }
    }
}

void CUIMMShniaga::SelectBtn(int btn)
{
    m_view->Update();

    R_ASSERT(btn >= 0);
    if (epi_main == m_page)
        m_selected = m_buttons[btn];
    else if (epi_new_game == m_page)
        m_selected = m_buttons_new[btn];
    else if (epi_new_network_game == m_page)
        m_selected = m_buttons_new_network[btn];

    m_selected_btn = btn;
    ProcessEvent(E_Begin);
}

void CUIMMShniaga::SelectBtn(CUIWindow* btn)
{
    R_ASSERT(m_page >= 0);
    for (int i = 0; i < (int)m_buttons.size(); ++i)
    {
        if (0 == m_page)
        {
            if (m_buttons[i] == btn)
            {
                SelectBtn(i);
                return;
            }
        }
        else if (1 == m_page)
        {
            if (m_buttons_new[i] == btn)
            {
                SelectBtn(i);
                return;
            }
        }
        else if (2 == m_page)
        {
            if (m_buttons_new_network[i] == btn)
            {
                SelectBtn(i);
                return;
            }
        }
    }
}

void CUIMMShniaga::Draw() { CUIWindow::Draw(); }
void CUIMMShniaga::Update()
{
    if (m_start_time > Device.dwTimeContinual - m_run_time)
    {
        Fvector2 pos = m_shniaga->GetWndPos();

        if (m_anims[0])
        {
            float l = 2 * PI * m_anims[0]->GetHeight() / 2;
            int n = iFloor(pos.y / l);
            float a = 2 * PI * (pos.y - l * n) / l;
            m_anims[0]->SetHeading(-a);
            if (m_anims[1])
                m_anims[1]->SetHeading(a);
        }

        pos.y = this->pos(m_origin, m_destination, Device.dwTimeContinual - m_start_time);
        m_shniaga->SetWndPos(pos);
    }
    else
        ProcessEvent(E_Stop);

    if (m_start_time > Device.dwTimeContinual - m_run_time * 10 / 100)
        ProcessEvent(E_Finilize);

    ProcessEvent(E_Update);

    CUIWindow::Update();
}

bool CUIMMShniaga::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
    Fvector2 pos = UI().GetUICursor().GetCursorPosition();
    Frect r;
    m_magnifier->GetAbsoluteRect(r);
    // Второй быстрый щелчок приходит как двойной (UIWindow.cpp): без него
    // частые нажатия по пункту не доходили до него, пока пауза между ними
    // не станет больше окна двойного щелчка.
    if ((WINDOW_LBUTTON_DOWN == mouse_action || WINDOW_LBUTTON_DB_CLICK == mouse_action) && r.in(pos.x, pos.y))
    {
        OnBtnClick();
    }

    return CUIWindow::OnMouseAction(x, y, mouse_action);
}

void CUIMMShniaga::OnBtnClick()
{
    if (0 == xr_strcmp("btn_new_game", m_selected->WindowName()))
        ShowNewGame();
    else if (0 == xr_strcmp("btn_new_back", m_selected->WindowName()))
        ShowMain();
    else
        GetMessageTarget()->SendMessage(m_selected, BUTTON_CLICKED);
}

bool CUIMMShniaga::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (CUIWindow::OnKeyboardAction(dik, keyboard_action))
        return true;

    EGameActions action;
    if (IsBinded(kQUIT, dik))
        action = kUI_BACK;
    else
        action = GetBindedAction(dik, EKeyContext::UI);

    // Check here only for key press to fix too fast clicks
    if (WINDOW_KEY_PRESSED == keyboard_action)
    {
        switch (action)
        {
        case kUI_ACCEPT:
            OnBtnClick();
            return true;

        case kUI_BACK:
            if (m_page != epi_main)
            {
                ShowMain();
                return true;
            }
            break;
        case kUI_MOVE_UP:
        case kUI_MOVE_DOWN:
#if defined(XR_PLATFORM_ANDROID)
            if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
            {
                PadStep(action == kUI_MOVE_UP ? -1 : 1, 420);
                return true;
            }
#endif
            // CInput sends both 'key hold' and 'key press' during one frame for keyboard (not gamepad)
            // Prevent double scroll for keyboard
            // Prevent focus system triggering for gamepad
            return true;
        } // switch (GetBindedAction(dik))
    }
    else if (WINDOW_KEY_HOLD == keyboard_action)
    {
#if defined(XR_PLATFORM_ANDROID)
        if ((action == kUI_MOVE_UP || action == kUI_MOVE_DOWN) && dik > XR_CONTROLLER_BUTTON_INVALID &&
            dik < XR_CONTROLLER_BUTTON_MAX)
        {
            if (Device.dwTimeContinual >= m_pad_next_step && m_flags.test(fl_MovingStoped))
                PadStep(action == kUI_MOVE_UP ? -1 : 1, 170);
            return true;
        }
#endif
        switch (action)
        {
        case kUI_MOVE_UP:
            if (WINDOW_KEY_HOLD == keyboard_action && !m_flags.test(fl_MovingStoped))
                return true;

            if (m_selected_btn > 0)
                SelectBtn(m_selected_btn - 1);
            else
                SelectBtn(BtnCount() - 1);
            return true;

        case kUI_MOVE_DOWN:
            if (WINDOW_KEY_HOLD == keyboard_action && !m_flags.test(fl_MovingStoped))
                return true;

            if (m_selected_btn < BtnCount() - 1)
                SelectBtn(m_selected_btn + 1);
            else
                SelectBtn(0);
            return true;
        } // switch (GetBindedAction(dik))
    }

    return false;
}

bool CUIMMShniaga::OnControllerAction(int axis, const ControllerAxisState& state, EUIMessages controller_action)
{
    if (WINDOW_KEY_PRESSED == controller_action || WINDOW_KEY_HOLD == controller_action)
    {
        if (IsBinded(kUI_MOVE, axis, EKeyContext::UI) && !fis_zero(state.y))
        {
#if defined(XR_PLATFORM_ANDROID)
            // Один шаг на отклонение, повтор при удержании -- после паузы (см. PadStep).
            if (WINDOW_KEY_PRESSED == controller_action)
                PadStep(state.y < 0 ? -1 : 1, 420);
            else if (Device.dwTimeContinual >= m_pad_next_step && m_flags.test(fl_MovingStoped))
                PadStep(state.y < 0 ? -1 : 1, 220);
            return true;
#else
            if (!m_flags.test(fl_MovingStoped))
                return true;

            if (state.y < 0) // scroll up
            {
                if (m_selected_btn > 0)
                    SelectBtn(m_selected_btn - 1);
                else
                    SelectBtn(BtnCount() - 1);
            }
            else // scroll down
            {
                if (m_selected_btn < BtnCount() - 1)
                    SelectBtn(m_selected_btn + 1);
                else
                    SelectBtn(0);
            }
            return true;
#endif
        }
    }
    return CUIWindow::OnControllerAction(axis, state, controller_action);
}

#if defined(XR_PLATFORM_ANDROID)
void CUIMMShniaga::PadStep(int dir, u32 next_delay_ms)
{
    const int count = BtnCount();
    if (count <= 0)
        return;
    int b = m_selected_btn + dir;
    if (b < 0)
        b = count - 1;
    else if (b >= count)
        b = 0;
    SelectBtn(b);
    m_pad_next_step = Device.dwTimeContinual + next_delay_ms;
}
#endif

int CUIMMShniaga::BtnCount()
{
    R_ASSERT(-1);
    if (m_page == 0)
        return (int)m_buttons.size();
    else if (m_page == 1)
        return (int)m_buttons_new.size();
    else if (m_page == 2)
        return (int)m_buttons_new_network.size();
    else
        return -1;
}

float CUIMMShniaga::pos(float x1, float x2, u32 t)
{
    float x = 0;

    if (t <= m_run_time)
        x = log(1 + (t * 10.0f) / m_run_time) / log(11.0f);
    else if (t > m_run_time)
        x = 1;

    x *= abs(x2 - x1);

    if (x2 - x1 < 0)
        return x1 - x;
    else
        return x1 + x;
}

bool b_shniaganeed_pp = true;
void CUIMMShniaga::SetVisibleMagnifier(bool f)
{
    b_shniaganeed_pp = f;
    Fvector2 pos = m_magnifier->GetWndPos();
    if (f)
        pos.x = m_mag_pos;
    else
        pos.x = 1025;
    m_magnifier->SetWndPos(pos);
}

void CUIMMShniaga::ProcessEvent(EVENT ev)
{
    switch (ev)
    {
    case E_Begin:
    {
        // init whell sound
        m_sound->whell_Play();

        // calculate moving params
        m_start_time = Device.dwTimeContinual;
        m_origin = m_shniaga->GetWndPos().y;
        m_destination = m_selected->GetWndPos().y - m_magnifier->GetWndPos().y;
        m_destination += m_offset;
        m_run_time = u32((log(1 + abs(m_origin - m_destination)) / log(GetHeight())) * 300);
        if (m_run_time < 100)
            m_run_time = 100;

        // reset flags
        m_flags.set(fl_SoundFinalized, FALSE);
        m_flags.set(fl_MovingStoped, FALSE);
    }
    break;
    case E_Finilize:
        if (!m_flags.test(fl_SoundFinalized))
        {
            m_sound->whell_Click();

            m_flags.set(fl_SoundFinalized, TRUE);
        }
        break;
    case E_Stop:
        if (!m_flags.test(fl_MovingStoped))
        {
            m_sound->whell_Stop();

            Fvector2 pos = m_shniaga->GetWndPos();
            pos.y = m_destination;
            m_shniaga->SetWndPos(pos);

            m_flags.set(fl_MovingStoped, TRUE);
        }
        break;
    case E_Update: m_sound->music_Update(); break;
    }
}
