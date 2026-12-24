#include "StdAfx.h"
#include "MainMenu.h"
#include "ui/UIDialogWnd.h"
#include "ui/UIMessageBoxEx.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/CameraManager.h"
#include "xrEngine/xr_level_controller.h"
#include "xrUICore/XML/UITextureMaster.h"
#include "ui/UIXmlInit.h"
#include <SDL.h>
#include "xrUICore/Buttons/UIBtnHint.h"
#include "xrUICore/Cursor/UICursor.h"
#include "xrGameSpy/GameSpy_Full.h"
#include "xrGameSpy/GameSpy_HTTP.h"
#include "xrGameSpy/GameSpy_Available.h"
#include "xrGameSpy/GameSpy_Browser.h"
#include "xrGameSpy/xrGameSpy.h"
#include "CdkeyDecode/cdkeydecode.h"
#include "xrCore/os_clipboard.h"
#include "xrGame/game_type.h"

#include "DemoInfo.h"
#include "DemoInfo_Loader.h"

#include "ui/UICDkey.h"

#ifdef XR_PLATFORM_WINDOWS
#include <shellapi.h>
#pragma comment(lib, "shell32.lib")
#endif

#include "Common/object_broker.h"

#include "account_manager.h"
#include "login_manager.h"
#include "profile_store.h"
#include "xrEngine/xr_input.h"

// fwd. decl.
extern ENGINE_API bool bShowPauseString;

//#define DEMO_BUILD

constexpr cpcstr ErrMsgBoxTemplate[] =
{
    "message_box_invalid_pass",
    "message_box_invalid_host",
    "message_box_session_full",
    "message_box_server_reject",
    "message_box_cdkey_in_use",
    "message_box_cdkey_disabled",
    "message_box_cdkey_invalid",
    "message_box_different_version",
    "message_box_gs_service_not_available",
    "message_box_sb_master_server_connect_failed",
    "msg_box_no_new_patch",
    "msg_box_connect_to_master_server",
    "msg_box_kicked_by_server",
    "msg_box_error_loading",
    "message_box_download_level"
};

extern bool b_shniaganeed_pp;

CMainMenu* MainMenu() { return (CMainMenu*)g_pGamePersistent->m_pMainMenu; };

CMainMenu::CMainMenu()
{
    ZoneScoped;

    class CResetEventCb : public CEventNotifierCallbackWithCid
    {
        CMainMenu* m_mainmenu;

    public:
        CResetEventCb(CID cid, CMainMenu* mm) : CEventNotifierCallbackWithCid(cid), m_mainmenu(mm) {}
        void ProcessEvent() override
        {
            // Окно меню -- скриптовый объект старого состояния Lua: убираем
            // его, пока оно живо. Новое создаём, когда движок скриптов
            // поднимется заново (CStartedEventCb): сейчас скриптовых классов
            // в фабрике может и не быть. После смерти уровень выгружен,
            // фабрика создана заново, и MAIN_MNU в ней появляется только в
            // SetupScriptEngine -- а поиск по фабрике без проверки отдавал
            // соседний класс (CMPPlayersBag), и загрузка падала.
            m_mainmenu->m_reload_on_script_start = m_mainmenu->IsActive();
            m_mainmenu->DestroyInternal(true);
        }
    };

    class CStartedEventCb : public CEventNotifierCallbackWithCid
    {
        CMainMenu* m_mainmenu;

    public:
        CStartedEventCb(CID cid, CMainMenu* mm) : CEventNotifierCallbackWithCid(cid), m_mainmenu(mm) {}
        void ProcessEvent() override
        {
            if (!m_mainmenu->m_reload_on_script_start)
                return;
            m_mainmenu->m_reload_on_script_start = false;
            if (m_mainmenu->IsActive())
                m_mainmenu->ReloadUI();
        }
    };

    m_script_reset_event_cid = ai().template Subscribe<CResetEventCb>(CAI_Space::EVENT_SCRIPT_ENGINE_RESET, this);
    m_script_started_event_cid = ai().template Subscribe<CStartedEventCb>(CAI_Space::EVENT_SCRIPT_ENGINE_STARTED, this);

    m_Flags.zero();
    m_startDialog = NULL;
    m_screenshotFrame = u32(-1);
    if (Device.b_is_Ready)
        OnDeviceCreate();
    g_btnHint = NULL;
    g_statHint = NULL;
    m_deactivated_frame = 0;

    m_downloaded_mp_map_url._set("");

    //-------------------------------------------

    m_NeedErrDialog = ErrNoError;
    m_start_time = 0;

    GetPlayerName();
    GetCDKeyFromRegistry();
    m_demo_info_loader = NULL;

    if (!GEnv.isDedicatedServer)
    {
        g_btnHint = xr_new<CUIButtonHint>();
        g_statHint = xr_new<CUIButtonHint>();
        m_pGameSpyFull = xr_new<CGameSpy_Full>();

        for (cpcstr name : ErrMsgBoxTemplate)
        {
            CUIMessageBoxEx* msgBox = m_pMB_ErrDlgs.emplace_back(xr_new<CUIMessageBoxEx>());
            if (!msgBox->InitMessageBox(name))
            {
                // Окна нет в xml игры (у Тени Чернобыля нет части шаблонов): ячейка остаётся пустой, чтобы номера
                // ошибок (EErrorDlg) по-прежнему указывали на свои окна, а не на соседние.
                m_pMB_ErrDlgs.back() = nullptr;
                xr_delete(msgBox);
            }
        }

        CUIMessageBoxEx* downloadMsg = m_pMB_ErrDlgs[DownloadMPMap];
        if (downloadMsg)
        {
            downloadMsg->AddCallbackStr("button_copy", MESSAGE_BOX_COPY_CLICKED,
                CUIWndCallback::void_function(this, &CMainMenu::OnDownloadMPMap_CopyURL));
            downloadMsg->AddCallbackStr(
                "button_yes", MESSAGE_BOX_YES_CLICKED, CUIWndCallback::void_function(this, &CMainMenu::OnDownloadMPMap));
        }

        m_account_mngr = xr_new<gamespy_gp::account_manager>(m_pGameSpyFull->GetGameSpyGP());
        m_login_mngr = xr_new<gamespy_gp::login_manager>(m_pGameSpyFull);
        m_profile_store = xr_new<gamespy_profile::profile_store>();
#if defined(XR_PLATFORM_ANDROID)
        // Вход GameSpy мёртв, а без профиля сетевая игра считает игрока
        // «не вошедшим». Локальный профиль сразу, имя -- просто Stalker.
        // Unless the player logged out ("Log out of profile"): then the menu
        // starts logged out, as they left it, until they log in again
        // (profile_auto_login, login_manager.cpp).
        extern ENGINE_API int g_profile_auto_login;
        if (!m_login_mngr->get_current_profile() && g_profile_auto_login)
            m_login_mngr->login_offline("Stalker", gamespy_gp::login_operation_cb());
#endif
    }

    Device.seqFrame.Add(this, REG_PRIORITY_LOW - 1000);
}

CMainMenu::~CMainMenu()
{
    Device.seqFrame.Remove(this);

    xr_delete(g_btnHint);
    xr_delete(g_statHint);

    xr_delete(m_startDialog);

    xr_delete(m_account_mngr);
    xr_delete(m_login_mngr);
    xr_delete(m_profile_store);
    xr_delete(m_pGameSpyFull);

    xr_delete(m_demo_info_loader);
    delete_data(m_pMB_ErrDlgs);

    ai().Unsubscribe(m_script_reset_event_cid, CAI_Space::EVENT_SCRIPT_ENGINE_RESET);
    ai().Unsubscribe(m_script_started_event_cid, CAI_Space::EVENT_SCRIPT_ENGINE_STARTED);
}

#if defined(XR_PLATFORM_ANDROID)
// Уровень возвращён в отрисовку на время редактора кнопок (меню его снимает).
static bool s_editor_scene = false;
#endif

void CMainMenu::Activate(bool bActivate)
{
    if (m_Flags.test(flActive) == bActivate)
        return;
    if (m_Flags.test(flGameSaveScreenshot))
        return;
    if ((m_screenshotFrame == Device.dwFrame) || (m_screenshotFrame == Device.dwFrame - 1) ||
        (m_screenshotFrame == Device.dwFrame + 1))
        return;

    bool b_is_single = IsGameTypeSingle();

    if (GEnv.isDedicatedServer && bActivate)
        return;

    if (bActivate)
    {
#if defined(XR_PLATFORM_ANDROID)
        xr_android_menu_open(true); // с этого места вылет выключает моды (безопасный режим)
#endif
        b_shniaganeed_pp = true;
        Device.Pause(TRUE, FALSE, TRUE, "mm_activate1");
        m_Flags.set(flActive | flNeedChangeCapture, TRUE);

        m_Flags.set(flRestoreCursor, GetUICursor().IsVisible());

        if (!ReloadUI())
            return;

        m_Flags.set(flRestoreConsole, Console->bVisible);

        if (b_is_single)
            m_Flags.set(flRestorePause, Device.Paused());

        Console->Hide();

        if (b_is_single)
        {
            m_Flags.set(flRestorePauseStr, bShowPauseString);
            bShowPauseString = FALSE;
            if (!m_Flags.test(flRestorePause))
                Device.Pause(TRUE, TRUE, FALSE, "mm_activate2");
        }

        if (g_pGameLevel)
        {
            if (b_is_single)
            {
                Device.seqFrame.Remove(g_pGameLevel);
            }
            Device.seqRender.Remove(g_pGameLevel);
            CCameraManager::ResetPP();
        };
        Device.seqRender.Add(this, 4); // 1-console 2-cursor 3-tutorial

        Console->Execute("stat_memory");
    }
    else
    {
        m_deactivated_frame = Device.dwFrame;
        m_Flags.set(flActive, FALSE);
        m_Flags.set(flNeedChangeCapture, TRUE);

        Device.seqRender.Remove(this);

        const bool show = Console->bVisible;
        if (show)
            Console->Hide();

        IR_Release();
        if (show)
            Console->Show();

        if (m_startDialog->IsShown())
            m_startDialog->HideDialog();

        CleanInternals();
#if defined(XR_PLATFORM_ANDROID)
        xr_android_menu_open(false);
#endif
        if (g_pGameLevel)
        {
            if (b_is_single)
            {
                Device.seqFrame.Add(g_pGameLevel);
            }
#if defined(XR_PLATFORM_ANDROID)
            // Редактор мог уже вернуть уровень в отрисовку -- дважды не добавляем.
            Device.seqRender.Remove(g_pGameLevel);
            s_editor_scene = false;
#endif
            Device.seqRender.Add(g_pGameLevel);
        };
        if (m_Flags.test(flRestoreConsole))
            Console->Show();

        if (b_is_single)
        {
            if (!m_Flags.test(flRestorePause))
                Device.Pause(FALSE, TRUE, FALSE, "mm_deactivate1");

            bShowPauseString = m_Flags.test(flRestorePauseStr);
        }

        if (m_Flags.test(flRestoreCursor))
            GetUICursor().Show();

        Device.Pause(FALSE, TRUE, TRUE, "mm_deactivate2");

        /* Xottab_DUTY:

           Original code does Device.Reset() twice
           if we are in main menu and game level exist

           The first time is normal reset
           The second one happens when
           we are closing main menu

           Probable reason is that level needs to be precached

           I changed Mixed and Debug to do precache only
           instead of resetting entire Device

           XXX: find any problems that may happen
        */
        if (m_Flags.test(flNeedVidRestart))
        {
            m_Flags.set(flNeedVidRestart, FALSE);
#ifdef NDEBUG
            Device.Reset();
#else
            // Do only a precache for Debug and Mixed
            Device.PreCache(20, false);
#endif
        }
    }
}

bool CMainMenu::ReloadUI()
{
    if (m_startDialog)
    {
        if (m_startDialog->IsShown())
            m_startDialog->HideDialog();
        CleanInternals();
    }
    IFactoryObject* dlg = NEW_INSTANCE(xray::make_clsid("MAIN_MNU"));
    if (!dlg)
    {
        // Класс главного меню (MAIN_MNU) не создался: скрипт ui_main_menu.script (чаще мода, который подменяет его) упал в
        // конструкторе или не зарегистрировал класс. Причина -- в строках [LUA] выше; без меню игроку не во что нажимать.
        Msg("! Главное меню не создано: класс MAIN_MNU не вернул объект (ошибка в ui_main_menu.script или в class_registrator.script, см. [LUA] выше)");
        m_Flags.set(flActive | flNeedChangeCapture, FALSE);
        return false;
    }
    xr_delete(m_startDialog);

    m_startDialog = smart_cast<CUIDialogWnd*>(dlg);
    VERIFY(m_startDialog);
    m_startDialog->m_bWorkInPause = true;
    m_startDialog->ShowDialog(true);
#if defined(XR_PLATFORM_ANDROID)
    // После сбоя подключения -- сразу «Сетевая игра» (окно причины поверх).
    extern int g_mp_return_menu;
    if (g_mp_return_menu && !g_pGameLevel)
    {
        g_mp_return_menu = 0;
        SwitchToMultiplayerMenu();
    }
#endif
    return true;
}

bool CMainMenu::IsActive() const { return m_Flags.test(flActive); }
bool CMainMenu::CanSkipSceneRendering()
{
#if defined(XR_PLATFORM_ANDROID)
    // Редактор экранных кнопок поверх загруженной игры показывает живой кадр
    // (прицел, оружие, здоровье, миникарту), чтобы кнопки ставились по нему.
    if (g_pGameLevel && g_touch_edit)
        return false;
#endif
    return IsActive() && !m_Flags.test(flGameSaveScreenshot);
}

void CMainMenu::IR_OnActivate()
{
    MarkForemost(true);
}

void CMainMenu::IR_OnDeactivate()
{
    MarkForemost(false);
}

// IInputReceiver
void CMainMenu::IR_OnMousePress(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardPress(btn);
};

void CMainMenu::IR_OnMouseRelease(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardRelease(btn);
};

void CMainMenu::IR_OnMouseHold(int btn)
{
    if (!IsActive())
        return;

    IR_OnKeyboardHold(btn);
};

void CMainMenu::IR_OnMouseMove(int x, int y)
{
    if (!IsActive())
        return;
    CDialogHolder::IR_UIOnMouseMove(x, y);
};

bool IWantMyMouseBackScreamed = false;
void CMainMenu::IR_OnKeyboardPress(int dik)
{
    if (!IsActive())
        return;

    if ((pInput->iGetAsyncKeyState(SDL_SCANCODE_LALT) || pInput->iGetAsyncKeyState(SDL_SCANCODE_RALT))
        && (pInput->iGetAsyncKeyState(SDL_SCANCODE_LGUI) || pInput->iGetAsyncKeyState(SDL_SCANCODE_RGUI)))
    {
        IWantMyMouseBackScreamed = true;
        pInput->GrabInput(false);
        Device.SetWindowDraggable(true);
    }

    switch (GetBindedAction(dik))
    {
    case kSCREENSHOT:
        GEnv.Render->Screenshot();
        return;

    case kCONSOLE:
        Console->Show();
        return;

    case kEDITOR:
        Device.editor().SwitchToNextState();
        return;
    }

    CDialogHolder::IR_UIOnKeyboardPress(dik);
};

void CMainMenu::IR_OnKeyboardRelease(int dik)
{
    if (!IsActive())
        return;

    if (IWantMyMouseBackScreamed)
    {
        IWantMyMouseBackScreamed = false;
        pInput->GrabInput(true);
        Device.SetWindowDraggable(false);
    }

    CDialogHolder::IR_UIOnKeyboardRelease(dik);
};

void CMainMenu::IR_OnKeyboardHold(int dik)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnKeyboardHold(dik);
};

void CMainMenu::IR_OnTextInput(pcstr text)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnTextInput(text);
}

void CMainMenu::IR_OnMouseWheel(float x, float y)
{
    if (!IsActive())
        return;

    CDialogHolder::IR_UIOnMouseWheel(x, y);
}

void CMainMenu::IR_OnControllerPress(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardPress(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerPress(dik, state);
}

void CMainMenu::IR_OnControllerRelease(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardRelease(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerRelease(dik, state);
}

void CMainMenu::IR_OnControllerHold(int dik, const ControllerAxisState& state)
{
    if (!IsActive())
        return;

    if (dik > XR_CONTROLLER_BUTTON_INVALID && dik < XR_CONTROLLER_BUTTON_MAX)
    {
        IR_OnKeyboardHold(dik);
        return;
    }
    CDialogHolder::IR_UIOnControllerHold(dik, state);
}

bool CMainMenu::OnRenderPPUI_query() { return IsActive() && !m_Flags.test(flGameSaveScreenshot) && b_shniaganeed_pp; }

#if defined(XR_PLATFORM_ANDROID)
void TouchDrawEditor(); // HUDManager.cpp
#endif

void CMainMenu::OnRender()
{
    ZoneScoped;

    if (m_Flags.test(flGameSaveScreenshot))
        return;

#if defined(XR_PLATFORM_ANDROID)
    // Редактор кнопок поверх игры: фон -- живой кадр игры. Слой меню
    // закрыл бы его целиком (в нём остаётся прошлый кадр меню), поэтому
    // его не выводим, а окна рисуем прямо поверх сцены.
    if (g_pGameLevel && g_touch_edit)
    {
        DoRenderDialogs();
        TouchDrawEditor();
        UI().RenderFont();
        return;
    }
    {
        extern ENGINE_API u32 g_level_start_pending;
        extern ENGINE_API void TouchDrawBlackScreen();
        if (g_level_start_pending && Device.dwTimeContinual - g_level_start_pending < 4000)
        {
            TouchDrawBlackScreen();
            return;
        }
    }
#endif
    GEnv.Render->RenderMenu();
    if (!OnRenderPPUI_query())
    {
        DoRenderDialogs();
#if defined(XR_PLATFORM_ANDROID)
        TouchDrawEditor();
        // Подписи редактора кнопок (и меню «Добавить кнопки») без загруженной игры -- здесь же, вместе с окнами.
        // Обычно их рисует конец кадра (TouchOverlay), но после слоя меню на пути Vulkan 1.1 (Mali-G57, Infinix
        // Hot 40 Pro) тот вывод не доходил до экрана: значки были, подписей и заголовка -- нет (20.10). Дважды за
        // кадр не рисуется (TouchDraw сам это проверяет).
        if (!g_pGameLevel && g_touch_edit && pInput)
            pInput->TouchDraw();
#endif
        UI().RenderFont();
    }
}

void CMainMenu::OnRenderPPUI_main()
{
    if (!IsActive())
        return;
#if defined(XR_PLATFORM_ANDROID)
    {
        extern ENGINE_API u32 g_level_start_pending;
        if (g_level_start_pending && Device.dwTimeContinual - g_level_start_pending < 4000)
            return;
    }
#endif

    if (m_Flags.test(flGameSaveScreenshot))
        return;

    UI().pp_start();

    if (OnRenderPPUI_query())
    {
        DoRenderDialogs();
#if defined(XR_PLATFORM_ANDROID)
        TouchDrawEditor();
#endif
        UI().RenderFont();
    }

    UI().pp_stop();
}

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Общий прямоугольник видимых потомков окна, в координатах экрана.
void unite_children(const CUIWindow* wnd, Frect& area, bool& any, int depth = 0)
{
    for (const CUIWindow* child : wnd->GetChildWndList())
    {
        if (!child || !child->IsShown())
            continue;
        Frect r;
        child->GetAbsoluteRect(r);
        if (r.width() > 0.f && r.height() > 0.f)
        {
            if (any)
            {
                area.x1 = _min(area.x1, r.x1);
                area.y1 = _min(area.y1, r.y1);
                area.x2 = _max(area.x2, r.x2);
                area.y2 = _max(area.y2, r.y2);
            }
            else
                area = r;
            any = true;
        }
        if (depth < 3)
            unite_children(child, area, any, depth + 1);
    }
}
} // namespace
#endif

void CMainMenu::OnRenderPPUI_PP()
{
    if (!IsActive())
        return;
#if defined(XR_PLATFORM_ANDROID)
    // Лупа выбранного пункта меню (увеличенный текст) рисуется отдельным проходом, уже после окон, и ложилась поверх открытого
    // окна (приветствие, «Отправить логи»). Раньше при любом открытом окне её не рисовали вовсе -- и пункт терял увеличение
    // (бетатестеры, 25.10). Теперь лупа остаётся, пока не пересекается с содержимым верхнего окна.
    Frect dialog_area{};
    bool has_dialog_area = false;
    if (ShownDialogsCount() > 1)
    {
        CUIDialogWnd* top = TopInputReceiver();
        if (!top)
            return;
        unite_children(top, dialog_area, has_dialog_area);
        if (!has_dialog_area)
            return;
    }
#endif

    if (m_Flags.test(flGameSaveScreenshot))
        return;

    UI().pp_start();

    for (auto& window : m_pp_draw_wnds)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (has_dialog_area)
        {
            Frect lens;
            window->GetAbsoluteRect(lens);
            if (lens.intersected(dialog_area))
                continue;
        }
#endif
        window->Draw();
    }

    UI().pp_stop();
}
/*
void CMainMenu::StartStopMenu(CUIDialogWnd* pDialog, bool bDoHideIndicators)
{
    pDialog->m_bWorkInPause = true;
    CDialogHolder::StartStopMenu(pDialog, bDoHideIndicators);
}*/

// pureFrame
void CMainMenu::OnFrame()
{
    ZoneScoped;

#if defined(XR_PLATFORM_ANDROID)
    if (IsActive() && g_pGameLevel)
    {
        const bool want = g_touch_edit != 0;
        if (want != s_editor_scene)
        {
            if (want)
                Device.seqRender.Add(g_pGameLevel);
            else
                Device.seqRender.Remove(g_pGameLevel);
            s_editor_scene = want;
        }
    }
#endif

    if (m_Flags.test(flNeedChangeCapture))
    {
        m_Flags.set(flNeedChangeCapture, FALSE);
        if (m_Flags.test(flActive))
            IR_Capture();
        else
            IR_Release();
    }
    CDialogHolder::OnFrame();

    // screenshot stuff
    if (m_Flags.test(flGameSaveScreenshot) && Device.dwFrame > m_screenshotFrame)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Снимок снимается в конце того кадра, в котором его заказали, а не
        // задним числом из цели кадра.
        //
        // A tile-based GPU is told at the end of the frame that the contents
        // of the render target are not wanted any more -- that is what saves
        // the write-back of every tile -- so reading it afterwards gives
        // whatever the tiles happen to hold. The picture therefore has to be
        // taken while the frame is still being assembled, which the GL
        // renderer does just before it is put on screen. That means the scene
        // has to stay drawn for this one frame: dropping it now, as the
        // desktop path does, would put the menu backdrop into the file
        // instead of the game. The flag comes off on the next frame.
        // Снимок может уйти в следующий кадр: итоговый проход в этот момент мог рисоваться прямо в экран
        // (vk_direct), и цель вывода пуста -- рендер переносит заказ (ScreenshotCaptureGameSave).
        // Меню за это время возвращалось на экран, и в файл ложилось оно, а не игра, поэтому сцену
        // держим несколько кадров: меню спрятано, пока снимок не снят наверняка.
        static u32 s_hold_frames = 0;
        if (!m_screenshotTaken)
        {
            m_screenshotTaken = true;
            s_hold_frames = 0;
            GEnv.Render->Screenshot(IRender::SM_FOR_GAMESAVE, m_screenshot_name);
        }
        else if (++s_hold_frames < 6)
        {
            // сцена остаётся
        }
        else
        {
            m_screenshotTaken = false;
            m_Flags.set(flGameSaveScreenshot, FALSE);

            if (g_pGameLevel && m_Flags.test(flActive))
            {
                Device.seqFrame.Remove(g_pGameLevel);
                Device.seqRender.Remove(g_pGameLevel);
            };

            if (m_Flags.test(flRestoreConsole))
                Console->Show();
        }
#else
        m_Flags.set(flGameSaveScreenshot, FALSE);
        GEnv.Render->Screenshot(IRender::SM_FOR_GAMESAVE, m_screenshot_name);

        if (g_pGameLevel && m_Flags.test(flActive))
        {
            Device.seqFrame.Remove(g_pGameLevel);
            Device.seqRender.Remove(g_pGameLevel);
        };

        if (m_Flags.test(flRestoreConsole))
            Console->Show();
#endif
    }

    if (IsActive() || m_sPDProgress.IsInProgress)
    {
        GSUpdateStatus status = m_pGameSpyFull->Update();
        if (status != GSUpdateStatus::ConnectingToMaster)
            Hide_CTMS_Dialog();
        switch (status)
        {
        case GSUpdateStatus::MasterUnreachable:
        case GSUpdateStatus::Unknown: SetErrorDialog(ErrMasterServerConnectFailed); break;
        case GSUpdateStatus::OutOfService: SetErrorDialog(ErrGSServiceFailed); break;
        }
    }

    if (IsActive())
    {
        CheckForErrorDlg();
        if (m_Flags.test(flNeedUIRestart))
        {
            m_Flags.set(flNeedUIRestart, false);
            ReloadUI();
            m_startDialog->SendMessage(m_startDialog, MAIN_MENU_RELOADED, NULL);
        }
    }
}

void CMainMenu::OnDeviceCreate() {}
void CMainMenu::Screenshot(IRender::ScreenshotMode mode, LPCSTR name)
{
    if (mode != IRender::SM_FOR_GAMESAVE)
    {
        GEnv.Render->Screenshot(mode, name);
    }
    else
    {
        m_Flags.set(flGameSaveScreenshot, TRUE);
        xr_strcpy(m_screenshot_name, name);
        if (g_pGameLevel && m_Flags.test(flActive))
        {
            Device.seqFrame.Add(g_pGameLevel);
            Device.seqRender.Add(g_pGameLevel);
        };
        m_screenshotFrame = Device.dwFrame + 1;
        m_Flags.set(flRestoreConsole, Console->bVisible);
        Console->Hide();
    }
}

void CMainMenu::RegisterPPDraw(CUIWindow* w)
{
    UnregisterPPDraw(w);
    m_pp_draw_wnds.push_back(w);
}

void CMainMenu::UnregisterPPDraw(CUIWindow* w)
{
    m_pp_draw_wnds.erase(std::remove(m_pp_draw_wnds.begin(), m_pp_draw_wnds.end(), w), m_pp_draw_wnds.end());
}

#if defined(XR_PLATFORM_ANDROID)
int g_mp_return_menu = 0; // главное меню после сбоя подключения сразу открывает «Сетевую игру»

namespace
{
pcstr net_fail_text_id(CMainMenu::EErrorDlg dlg)
{
    switch (dlg)
    {
    case CMainMenu::ErrInvalidHost: return "ui_st_net_fail_no_answer";
    case CMainMenu::ErrSessionFull: return "ui_st_net_fail_full";
    case CMainMenu::ErrInvalidPassword: return "ui_st_net_fail_password";
    case CMainMenu::ErrCDKeyInUse:
    case CMainMenu::ErrCDKeyDisabled:
    case CMainMenu::ErrCDKeyInvalid: return "ui_st_net_fail_cdkey";
    case CMainMenu::ErrDifferentVersion: return "ui_st_net_fail_version";
    case CMainMenu::ErrServerReject: return "ui_st_net_fail_generic";
    default: return nullptr;
    }
}
} // namespace
#endif

void CMainMenu::SetErrorDialog(EErrorDlg ErrDlg)
{
#if defined(XR_PLATFORM_ANDROID)
    // Ошибки подключения: текст -- простым языком, а меню после них сразу
    // открывает «Сетевую игру» (mobile_adapt.script), чтобы выбрать другой сервер.
    if (ErrDlg < ErrMax)
    {
        pcstr id = m_net_fail_reason.size() ? m_net_fail_reason.c_str() : net_fail_text_id(ErrDlg);
        if (id && m_pMB_ErrDlgs[ErrDlg])
        {
            m_pMB_ErrDlgs[ErrDlg]->SetText(StringTable().translate(id).c_str());
            // Только если подключение шло (уровень создан): ошибка в списке
            // серверов и так показывается поверх «Сетевой игры».
            if (g_pGameLevel)
                g_mp_return_menu = 1;
        }
    }
    m_net_fail_reason = nullptr;
#endif
    m_NeedErrDialog = ErrDlg;
};
void CMainMenu::CheckForErrorDlg()
{
    if (m_NeedErrDialog == ErrNoError)
        return;
    if (m_pMB_ErrDlgs[m_NeedErrDialog])
        m_pMB_ErrDlgs[m_NeedErrDialog]->ShowDialog(false);
    m_NeedErrDialog = ErrNoError;
};

bool CMainMenu::FillDebugTree(const CUIDebugState& debugState)
{
#ifndef MASTER_GOLD
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_OpenOnArrow;
    if (debugState.selected == this)
        flags |= ImGuiTreeNodeFlags_Selected;

    const bool open = ImGui::TreeNodeEx(this, flags, "Main menu (%s)", GetDebugType());
    if (ImGui::IsItemClicked())
        debugState.select(this);

    if (open)
    {
        CDialogHolder::FillDebugTree(debugState);
        if (m_startDialog)
            m_startDialog->FillDebugTree(debugState);
        else
            ImGui::BulletText("Please, open main menu to see it's structure");
        ImGui::TreePop();
    }

    return open;
#else
    UNUSED(debugState);
    return false;
#endif
}

void CMainMenu::SwitchToMultiplayerMenu()
{
#if defined(XR_PLATFORM_ANDROID)
    // Второй вызов в том же кадре (признак возврата после сбоя и прямой вызов
    // из Level_start) ронял скрипт меню: главное меню уже скрыто, GetHolder() пуст.
    static u32 switched_frame = u32(-1);
    if (switched_frame == Device.dwFrame)
        return;
    switched_frame = Device.dwFrame;
#endif
    m_startDialog->Dispatch(2, 1);
};
void CMainMenu::DestroyInternal(bool bForce)
{
    if (m_startDialog && ((m_deactivated_frame < Device.dwFrame + 4) || bForce))
    {
        m_startDialog->HideDialog();
        xr_delete(m_startDialog);
    }
}

void CMainMenu::OnPatchCheck(bool success)
{
    if (!success)
    {
#if !defined(XR_PLATFORM_ANDROID)
        if (m_pMB_ErrDlgs[NoNewPatch])
            m_pMB_ErrDlgs[NoNewPatch]->ShowDialog(false);
#else
        // На Android обновления приходят через Telegram-канал (кнопка открывает его),
        // окно "Нет новых патчей" не показываем.
        // m_pMB_ErrDlgs[NoNewPatch]->ShowDialog(false);
#endif
        return;
    }
    if (m_sPDProgress.IsInProgress)
        return;
}

#if defined(XR_PLATFORM_ANDROID)
extern int g_mp_return_menu;
#endif
void CMainMenu::OnSessionTerminate(LPCSTR reason)
{
    if (m_NeedErrDialog == SessionTerminate && (Device.dwTimeGlobal - m_start_time) < 8000)
        return;

    m_start_time = Device.dwTimeGlobal;
    LPCSTR str = StringTable().translate("ui_st_kicked_by_server").c_str();
    pstr text;

    if (reason && xr_strlen(reason) && reason[0] == '@')
    {
        STRCONCAT(text, reason + 1);
    }
    else
    {
        STRCONCAT(text, str, " ", reason);
    }

    if (m_pMB_ErrDlgs[SessionTerminate])
        m_pMB_ErrDlgs[SessionTerminate]->SetText(StringTable().translate(text).c_str());
    SetErrorDialog(CMainMenu::SessionTerminate);
#if defined(XR_PLATFORM_ANDROID)
    // Сервер отключил (кик, бан): после выхода с уровня -- сразу «Сетевая игра».
    if (g_pGameLevel && !IsGameTypeSingle())
        g_mp_return_menu = 1;
#endif
}

void CMainMenu::OnLoadError(LPCSTR module)
{
    LPCSTR str = StringTable().translate("ui_st_error_loading").c_str();
    string1024 Text;
    strconcat(sizeof(Text), Text, str, " ");
    xr_strcat(Text, sizeof(Text), module);
    if (m_pMB_ErrDlgs[LoadingError])
        m_pMB_ErrDlgs[LoadingError]->SetText(Text);
    SetErrorDialog(CMainMenu::LoadingError);
}

void CMainMenu::CancelDownload()
{
    m_sPDProgress.IsInProgress = false;
}

void CMainMenu::SetNeedVidRestart() { m_Flags.set(flNeedVidRestart, TRUE); }
void CMainMenu::OnDeviceReset()
{
    if (IsActive() && g_pGameLevel)
        SetNeedVidRestart();
}

void CMainMenu::OnUIReset()
{
    // At this point, we may still be executing Lua script.
    // It is not safe to recreate the menu here.
    m_Flags.set(flNeedUIRestart, true);
}

// -------------------------------------------------------------------------------------------------

LPCSTR AddHyphens(LPCSTR c)
{
    static string64 buf;

    u32 sz = xr_strlen(c);
    u32 j = 0;

    for (u32 i = 1; i <= 3; ++i)
    {
        buf[i * 5 - 1] = '-';
    }

    for (u32 i = 0; i < sz; ++i)
    {
        j = i + iFloor(i / 4.0f);
        buf[j] = c[i];
    }
    buf[sz + iFloor(sz / 4.0f)] = 0;

    return buf;
}

LPCSTR DelHyphens(LPCSTR c)
{
    static string64 buf;

    u32 sz = xr_strlen(c);
    u32 sz1 = _min(iFloor(sz / 4.0f), 3);

    u32 j = 0;
    for (u32 i = 0; i < sz - sz1; ++i)
    {
        j = i + iFloor(i / 4.0f);
        buf[i] = c[j];
    }
    buf[sz - sz1] = 0;

    return buf;
}

// extern	int VerifyClientCheck(const char *key, unsigned short cskey);

bool CMainMenu::IsCDKeyIsValid()
{
#ifdef XR_PLATFORM_WINDOWS
    if (!m_pGameSpyFull || !m_pGameSpyFull->GetGameSpyHTTP())
        return false;
    string64 CDKey = "";
    GetCDKey_FromRegistry(CDKey);

#ifndef DEMO_BUILD
    if (!xr_strlen(CDKey))
        return true;
#endif

    int GameID = 0;
    for (int i = 0; i < 4; i++)
    {
        GetGameID(&GameID, i);
        if (VerifyClientCheck(CDKey, (unsigned short)(GameID)) == 1)
            return true;
    };
    return false;
#else
    return true;
#endif
}

bool CMainMenu::ValidateCDKey()
{
    if (IsCDKeyIsValid())
        return true;
    SetErrorDialog(CMainMenu::ErrCDKeyInvalid);
    return false;
}

void CMainMenu::Show_CTMS_Dialog()
{
    if (!m_pMB_ErrDlgs[ConnectToMasterServer])
        return;
    if (m_pMB_ErrDlgs[ConnectToMasterServer]->IsShown())
        return;
    m_pMB_ErrDlgs[ConnectToMasterServer]->ShowDialog(false);
}

void CMainMenu::Hide_CTMS_Dialog()
{
    if (!m_pMB_ErrDlgs[ConnectToMasterServer])
        return;
    if (!m_pMB_ErrDlgs[ConnectToMasterServer]->IsShown())
        return;
    m_pMB_ErrDlgs[ConnectToMasterServer]->HideDialog();
}

// Версия игры для меню и сетевой игры, на всех платформах (решение
// пользователя): GAME_VERSION в xrGameSpy -- версия Зова Припяти (1.6.02), а
// в режиме Чистого неба сервер называет себя 1.5.10 и ищет серверы 1.5.10.
LPCSTR GameVersionForMode()
{
    if (ClearSkyMode)
        return "1.5.10";
    return GetGameVersion();
}

LPCSTR CMainMenu::GetGSVer()
{
    static string256 buff;
    xr_strcpy(buff, GameVersionForMode());
    return buff;
}

LPCSTR CMainMenu::GetPlayerName()
{
    gamespy_gp::login_manager* l_mngr = GetLoginMngr();
    gamespy_gp::profile const* tmp_prof = l_mngr ? l_mngr->get_current_profile() : NULL;

    if (tmp_prof)
    {
        m_player_name = tmp_prof->unique_nick();
    }
    else
    {
        string512 name;
        GetPlayerName_FromRegistry(name, sizeof(name));
        m_player_name = name;
    }
    return m_player_name.c_str();
}

LPCSTR CMainMenu::GetCDKeyFromRegistry()
{
    string512 key = { 0 };
    GetCDKey_FromRegistry(key);
    m_cdkey._set(key);
    return m_cdkey.c_str();
}

void CMainMenu::Show_DownloadMPMap(LPCSTR text, LPCSTR url)
{
    m_downloaded_mp_map_url._set(url);

    if (CUIMessageBoxEx* downloadMsg = m_pMB_ErrDlgs[DownloadMPMap])
    {
        downloadMsg->SetText(text);
        downloadMsg->SetTextEditURL(url);

        downloadMsg->ShowDialog(false);
    }
    else
    {
        OnDownloadMPMap(nullptr, nullptr);
    }
}

void CMainMenu::OnDownloadMPMap_CopyURL(CUIWindow* w, void* d)
{
    LPCSTR url = m_downloaded_mp_map_url.c_str();
    os_clipboard::copy_to_clipboard(url);
}

void CMainMenu::OnDownloadMPMap(CUIWindow* w, void* d)
{
    LPCSTR url = m_downloaded_mp_map_url.c_str();
#if defined(XR_PLATFORM_ANDROID)
    // Адрес присылает сервер. Раньше он шёл в system("xdg-open ...") -- то есть
    // любой сервер мог выполнить команду на устройстве. Теперь: только
    // http(s)-ссылка из безопасных символов, открывается браузером через SDL.
    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) || xr_strlen(url) > 1024)
    {
        Msg("! Ссылка на карту отклонена: не http(s)");
        return;
    }
    for (pcstr c = url; *c; ++c)
    {
        const u8 ch = u8(*c);
        if (ch <= 0x20 || ch >= 0x7f || strchr("\"'`<>\\^{}|", ch))
        {
            Msg("! Ссылка на карту отклонена: недопустимые символы");
            return;
        }
    }
    SDL_OpenURL(url);
#elif defined(XR_PLATFORM_WINDOWS)
    LPCSTR params = NULL;
    STRCONCAT(params, "/C start ", url);
    ShellExecute(0, "open", "cmd.exe", params, NULL, SW_SHOW);
#else
    std::string command = "xdg-open " + std::string{url};
    std::ignore = system(command.c_str());
#endif
}

demo_info const* CMainMenu::GetDemoInfo(LPCSTR file_name)
{
    if (!m_demo_info_loader)
    {
        m_demo_info_loader = xr_new<demo_info_loader>();
    }
    return m_demo_info_loader->get_demofile_info(file_name);
}
