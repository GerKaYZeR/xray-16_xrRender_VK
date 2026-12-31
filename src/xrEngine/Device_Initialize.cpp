#include "stdafx.h"

#if defined(XR_PLATFORM_ANDROID)
ENGINE_API bool android_activity_call_bool(pcstr method);
#endif
#include "embedded_resources_management.h"

#include "xr_input.h"
#include "GameFont.h"
#include "PerformanceAlert.hpp"
#include "xrCore/ModuleLookup.hpp"

#include <SDL.h>
#if defined(XR_PLATFORM_ANDROID)
#include <unistd.h>
#endif
#ifdef IMGUI_ENABLE_VIEWPORTS
#   include <SDL_syswm.h>
#endif

SDL_HitTestResult WindowHitTest(SDL_Window* win, const SDL_Point* area, void* data);

namespace
{
// This is put in a separate function due to bunch of defines.
// Keeping that in CRenderDevice::Initialize would harm the readability.
void SetSDLSettings(pcstr title)
{
#ifdef  SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
#endif
#ifdef  SDL_HINT_AUDIO_DEVICE_APP_NAME
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_APP_NAME, title);
#endif
#ifdef  SDL_HINT_APP_NAME
    SDL_SetHint(SDL_HINT_APP_NAME, title);
#endif
#ifdef  SDL_HINT_IME_SHOW_UI
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
#endif
#ifdef  SDL_HINT_MOUSE_AUTO_CAPTURE
    SDL_SetHint(SDL_HINT_MOUSE_AUTO_CAPTURE, "0");
#endif
}
} // namespace

void CRenderDevice::Initialize()
{
    ZoneScoped;
    Log("Initializing Engine...");
    TimerGlobal.Start();
    TimerMM.Start();

    {
        Uint32 flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN |
            SDL_WINDOW_RESIZABLE;

        GEnv.Render->ObtainRequiredWindowFlags(flags);

        int icon = IDI_ICON_COP;
        pcstr title = "S.T.A.L.K.E.R.: Call of Pripyat";

        if (ShadowOfChernobylMode)
        {
            icon = IDI_ICON_SOC;
            title = "S.T.A.L.K.E.R.: Shadow of Chernobyl";
        }
        else if (ClearSkyMode)
        {
            icon = IDI_ICON_CS;
            title = "S.T.A.L.K.E.R.: Clear Sky";
        }

        title = READ_IF_EXISTS(pSettingsOpenXRay, r_string_wb,
            "window", "title", title).c_str();

        xr_strcpy(Core.ApplicationTitle, title);
        SetSDLSettings(title);

#if defined(XR_PLATFORM_ANDROID)
        const u32 windowCreateStart = SDL_GetTicks();
#endif
        m_sdlWnd = SDL_CreateWindow(title, 0, 0, 640, 480, flags);
#if defined(XR_PLATFORM_ANDROID)
        // Поверхности окна может ещё не быть (запуск сразу после того, как система закрыла игру по памяти, или
        // игру свернули во время запуска): «Could not fetch native window» и вылет (Infinix Hot 50, 22.10).
        // Ждём её до 10 мин, обрабатывая события, -- поверхность приходит, когда игра снова на экране. Свёрнутая игра --
        // не вылет: на время ожидания метка launch_pending снята, иначе следующий запуск выключил бы моды (LocatorAPI.cpp).
        if (!m_sdlWnd)
        {
            Msg("! Окно не создано (%s) -- ждём поверхность", SDL_GetError());
            string_path pending;
            FS.update_path(pending, "$fs_root$", "launch_pending");
            const bool marked = 0 == unlink(pending);
            for (int attempt = 0; !m_sdlWnd && attempt < 3000; ++attempt)
            {
                SDL_PumpEvents();
                SDL_Delay(200);
                m_sdlWnd = SDL_CreateWindow(title, 0, 0, 640, 480, flags);
            }
            if (!m_sdlWnd)
            {
                Msg("! Игра так и не вернулась на экран -- выход");
                FlushLog();
                _exit(0);
            }
            if (marked)
            {
                if (FILE* file = fopen(pending, "wb"))
                    fclose(file);
            }
        }
#endif
        R_ASSERT3(m_sdlWnd, "Unable to create SDL window", SDL_GetError());
#if defined(XR_PLATFORM_ANDROID)
        {
            // Холодный старт в паузе (Redmi Note 13 Pro+: SDL_CreateWindow ждал 2 мин 47 с, пока активность не
            // вернулась на экран) -- след в журнале; после этого события окна приходят пакетом (10, 10, 12, 7) и
            // MINIMIZED без RESTORED оставлял игру неактивной. Состояние «на экране» берём у Java, а не у первых событий.
            const u32 waited = SDL_GetTicks() - windowCreateStart;
            const bool foreground = android_activity_call_bool("isForeground");
            if (waited > 1000)
                Msg("* Android: окно создавалось %u мс -- активность была не на экране", waited);
            Msg("* Android: активность на экране: %s", foreground ? "да" : "нет");
            if (foreground)
                b_is_Active = true;
        }
#endif

        SDL_SetWindowHitTest(m_sdlWnd, WindowHitTest, nullptr);
        SDL_SetWindowMinimumSize(m_sdlWnd, 256, 192);
        xrDebug::SetWindowHandler(this);
        ExtractAndSetWindowIcon(m_sdlWnd, icon);

#if defined(XR_PLATFORM_ANDROID)
        // Теперь, когда поверхность есть, список разрешений можно построить от
        // неё, а не от панели -- эти два размера на телефоне не совпадают, см.
        // FillResolutionsForMonitor. Первый раз список собирали до окна.
        CleanupVideoModes();
        FillVideoModes();
#endif

        TracySetProgramName(title);
    }

#ifdef IMGUI_ENABLE_VIEWPORTS
    // Register main window handle (which is owned by the main application, not by us)
    // This is mostly for consistency, so that our code can use same logic for main and secondary viewports.
    {
        ImGuiViewport* main_viewport = ImGui::GetMainViewport();
        main_viewport->PlatformUserData = IM_NEW(ImGuiViewportData){ m_sdlWnd };
        main_viewport->PlatformHandle = m_sdlWnd;
        main_viewport->PlatformHandleRaw = nullptr;
        SDL_SysWMinfo info;
        SDL_VERSION(&info.version);
        if (SDL_GetWindowWMInfo(m_sdlWnd, &info))
        {
#if defined(SDL_VIDEO_DRIVER_WINDOWS)
            main_viewport->PlatformHandleRaw = (void*)info.info.win.window;
#elif defined(__APPLE__) && defined(SDL_VIDEO_DRIVER_COCOA)
            main_viewport->PlatformHandleRaw = (void*)info.info.cocoa.window;
#endif
        }
    }
#endif

    if (!GEnv.isDedicatedServer)
    {
        seqFrame.Add(&m_editor, -5);
    }
}

void CRenderDevice::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    font.OutNext("*** ENGINE:   %2.2fms", stats.EngineTotal.result);
    font.OutNext("FPS/RFPS:     %3.1f/%3.1f", stats.fFPS, stats.fRFPS);
    font.OutNext("TPS:          %2.2f M", stats.fTPS);
    if (alert && stats.fFPS < 30)
        alert->Print(font, "FPS       < 30:   %3.1f", stats.fFPS);
}

SDL_HitTestResult WindowHitTest(SDL_Window* /*window*/, const SDL_Point* pArea, void* /*data*/)
{
    if (!Device.IsWindowDraggable())
        return SDL_HITTEST_NORMAL;

    SDL_Point area = *pArea; // copy
    const auto& rect = Device.m_rcWindowClient;

    // size of additional interactive area (in pixels)
    constexpr int hit = 15;
    constexpr int fix = 65535; // u32(-1)

    // Workaround for SDL bug
    if (area.x + hit >= fix && rect.w <= fix - hit)
        area.x -= fix;

    const bool leftSide = area.x <= rect.x + hit;
    const bool topSide = area.y <= rect.y + hit;
    const bool bottomSide = area.y >= rect.h - hit;
    const bool rightSide = area.x >= rect.w - hit;

    if (leftSide && topSide)
        return SDL_HITTEST_RESIZE_TOPLEFT;

    if (rightSide && topSide)
        return SDL_HITTEST_RESIZE_TOPRIGHT;

    if (rightSide && bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOMRIGHT;

    if (leftSide && bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOMLEFT;

    if (topSide)
        return SDL_HITTEST_RESIZE_TOP;

    if (rightSide)
        return SDL_HITTEST_RESIZE_RIGHT;

    if (bottomSide)
        return SDL_HITTEST_RESIZE_BOTTOM;

    if (leftSide)
        return SDL_HITTEST_RESIZE_LEFT;

    return SDL_HITTEST_DRAGGABLE;
}

void* CRenderDevice::GetApplicationWindowHandle() const
{
#if defined(XR_PLATFORM_WINDOWS)
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(m_sdlWnd, &info))
        return info.info.win.window;
#endif
    return nullptr;
}
