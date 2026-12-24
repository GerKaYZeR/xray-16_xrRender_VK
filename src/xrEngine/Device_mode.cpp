#include "stdafx.h"

#if defined(XR_PLATFORM_ANDROID)
#include "AndroidOverride.h"
#endif

#include "xrCore/xr_token.h"
#include "xr_input.h"

xr_vector<xr_token> vid_monitor_token;
xr_map<u32, xr_vector<xr_token>> vid_mode_token;

void FillResolutionsForMonitor(const int monitorID)
{
#if defined(XR_PLATFORM_ANDROID)
    // Панель одна, а рисовать можно во что угодно.
    //
    // The list of display modes on a phone holds exactly one entry -- the
    // panel -- so the options dialog had a single line in it and no way to
    // trade resolution for frames. The engine does not render into the panel
    // anyway: it renders into its own buffers and CHW::Present stretches the
    // result, so any size will do. These are shares of the panel, which keeps
    // its aspect ratio and so keeps the stretch from distorting anything.
    //
    // Lowering it is also the only way to make the interface bigger. Its
    // layout is authored against a fixed 1024x768 canvas that is stretched
    // over the whole frame, so a widget always takes up the same share of the
    // screen; the smaller the frame, the larger everything is on the panel.
    SDL_DisplayMode panel;
    if (SDL_GetCurrentDisplayMode(monitorID, &panel) == 0)
    {
        // Мерить надо поверхность, а не панель.
        //
        // The two are not the same on a phone: Samsung hands the game a
        // surface of 1560x720 while the display mode says 3120x1440, and
        // rendering into the larger of the two meant four times the pixels
        // for a picture that is scaled down to the smaller one before anyone
        // sees it. The window is only there once the device is up, so the
        // display mode is the fallback for the first call.
        int wide = _max(panel.w, panel.h);
        int tall = _min(panel.w, panel.h);
        if (Device.m_sdlWnd)
        {
            int sw = 0, sh = 0;
            SDL_GL_GetDrawableSize(Device.m_sdlWnd, &sw, &sh);
            if (sw > 0 && sh > 0)
            {
                wide = _max(sw, sh);
                tall = _min(sw, sh);
            }
        }

        // Тридцать разрешений от родного вниз (решение пользователя 9.11; было двадцать, 21.10, и десять, 13.10):
        // диагональ уменьшается равными шагами до 0,2 родной, пропорции панели сохраняются. Родное -- первое среди
        // обычных, оно же по умолчанию; меньшие растягиваются на экран при выводе (CHW::Present). Самым верхним
        // пунктом стоит «Своё разрешение» (vid_custom_w / vid_custom_h, не меньше 200 на 200).
        constexpr int count = 30;
        constexpr float smallest = 0.2f;

        // Сам пункт показывает окно настроек: имя -- ключ строки, значение -- VID_CUSTOM_TOKEN (xr_ioc_cmd.cpp).
        vid_mode_token[monitorID].emplace_back(xr_strdup("ui_mm_vid_custom"), 1000);

        int index = 0;
        int lastW = 0;
        for (int i = 0; i < count; ++i)
        {
            const float share = 1.f - (1.f - smallest) * float(i) / float(count - 1);
            // Кратно четырём: половинные цели рендера делятся на два дважды. Родное -- как есть.
            const int w = i == 0 ? wide : (int(float(wide) * share) + 3) & ~3;
            const int h = i == 0 ? tall : (int(float(tall) * share) + 3) & ~3;
            // Слишком мелкие не предлагаем, но родное -- всегда, каким бы маленьким ни был экран.
            if (w == lastW || (i > 0 && (w < 200 || h < 200)))
                continue;
            lastW = w;

            string256 buf;
            xr_sprintf(buf, sizeof(buf), "%dx%d (%dHz)", w, h, panel.refresh_rate);
            vid_mode_token[monitorID].emplace_back(xr_strdup(buf), index++);
        }

        string1024 list{};
        for (const xr_token& t : vid_mode_token[monitorID])
        {
            xr_strcat(list, " | ");
            xr_strcat(list, t.name);
        }
        Msg("* Android: разрешения (поверхность %dx%d):%s", wide, tall, list);

        vid_mode_token[monitorID].emplace_back(nullptr, -1);
        return;
    }
#endif

    const int modeCount = SDL_GetNumDisplayModes(monitorID);
    R_ASSERT3(modeCount > 0, "Failed to find display modes", SDL_GetError());

    for (int i = modeCount - 1; i >= 0; --i)
    {
        SDL_DisplayMode mode;
        const int result = SDL_GetDisplayMode(monitorID, i, &mode);
        R_ASSERT3(result == 0, "Failed to find specified display mode", SDL_GetError());

        string256 buf;
        xr_sprintf(buf, sizeof(buf), "%ux%u (%dHz)", mode.w, mode.h, mode.refresh_rate);
        vid_mode_token[monitorID].emplace_back(xr_strdup(buf), i);
    }

    vid_mode_token[monitorID].emplace_back(nullptr, -1);
}

void FillImGuiMonitorData(const int monitorID)
{
    ImGuiPlatformIO& platform_io = ImGui::GetPlatformIO();

    // Warning: the validity of monitor DPI information on Windows
    // depends on the application DPI awareness settings,
    // which generally needs to be set in the manifest or at runtime.
    ImGuiPlatformMonitor monitor;
    SDL_Rect r;
    SDL_GetDisplayBounds(monitorID, &r);
    monitor.MainPos = monitor.WorkPos = ImVec2((float)r.x, (float)r.y);
    monitor.MainSize = monitor.WorkSize = ImVec2((float)r.w, (float)r.h);

    SDL_GetDisplayUsableBounds(monitorID, &r);
    monitor.WorkPos = ImVec2((float)r.x, (float)r.y);
    monitor.WorkSize = ImVec2((float)r.w, (float)r.h);

    // FIXME-VIEWPORT: On MacOS SDL reports actual monitor DPI scale, ignoring OS configuration. We may want to set
    //  DpiScale to cocoa_window.backingScaleFactor here.
    float dpi = 0.0f;
    if (!SDL_GetDisplayDPI(monitorID, &dpi, nullptr, nullptr))
        monitor.DpiScale = dpi / 96.0f;

    monitor.PlatformHandle = (void*)(intptr_t)monitorID;
    platform_io.Monitors.push_back(monitor);
}

void CRenderDevice::FillVideoModes()
{
    ZoneScoped;

    const int displayCount = SDL_GetNumVideoDisplays();
    R_ASSERT3(displayCount > 0, "Failed to find display", SDL_GetError());

    for (int i = 0; i < displayCount; ++i)
    {
        string256 buf;
        xr_sprintf(buf, "%d. %s", i, SDL_GetDisplayName(i));
        vid_monitor_token.emplace_back(xr_strdup(buf), i);

        FillResolutionsForMonitor(i);
        FillImGuiMonitorData(i);
    }
    vid_monitor_token.emplace_back(nullptr, -1);
}

void CRenderDevice::CleanupVideoModes()
{
    ZoneScoped;

    for (auto& [monitor_id, tokens] : vid_mode_token)
    {
        for (auto& token : tokens)
        {
            auto tokenName = const_cast<pstr>(token.name);
            xr_free(tokenName);
        }
        tokens.clear();
    }
    vid_mode_token.clear();

    for (auto& token : vid_monitor_token)
    {
        pstr tokenName = const_cast<pstr>(token.name);
        xr_free(tokenName);
    }
    vid_monitor_token.clear();

    ImGui::GetPlatformIO().Monitors.resize(0);
}

void CRenderDevice::SetWindowDraggable(bool draggable)
{
    // Only draggable if resizable too
    const bool windowed = psDeviceMode.WindowStyle == rsWindowed || psDeviceMode.WindowStyle == rsWindowedBorderless;
    const bool resizable = SDL_GetWindowFlags(Device.m_sdlWnd) & SDL_WINDOW_RESIZABLE;
    m_allowWindowDrag = draggable && windowed && resizable;

    SDL_SetWindowOpacity(Device.m_sdlWnd, m_allowWindowDrag ? 0.95f : 1.0f);
}

void CRenderDevice::UpdateWindowProps()
{
#if defined(XR_PLATFORM_ANDROID)
    // The window is the panel, always, and nothing here applies: there is no
    // border to drop, no position to set, and no second monitor to move to.
    // Resizing it is actively wrong -- SDL passes the size through to the
    // SurfaceView, so asking for a smaller render size shrank the surface
    // itself and the compositor drew the game in a corner of the screen
    // instead of filling it. The render size lives in the framebuffer the
    // engine draws into; CHW::Present stretches that onto the panel.
    //
    // The tail of the function still has to run. UpdateWindowRects is what
    // gives the interface its client rectangle, and skipping it left that at
    // zero -- CUICursor divides the interface's base width by it, so every
    // touch in the menu landed nowhere and the game could not be started.
    // The render size still has to be chosen. The early return below skips the
    // whole tail of this function, SelectResolution included, so it was never
    // called on Android at all -- and with it render.txt, the only way to ask
    // for a render size smaller than the panel. The frame was locked to
    // 2560x1600 no matter what the file said.
    SelectResolution(false);

    SDL_PumpEvents();
    UpdateWindowRects();

    {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = { float(psDeviceMode.Width), float(psDeviceMode.Height) };
        io.DisplayFramebufferScale = ImVec2{ 1.f, 1.f };
    }
    return;
#endif

    ZoneScoped;

    const bool windowed = psDeviceMode.WindowStyle != rsFullscreen;
    SelectResolution(windowed);

    // Changing monitor, unset fullscreen for the previous monitor
    // and move the window to the new monitor
    if (SDL_GetWindowDisplayIndex(m_sdlWnd) != static_cast<int>(psDeviceMode.Monitor))
    {
        SDL_SetWindowFullscreen(m_sdlWnd, SDL_DISABLE);

        SDL_Rect rect;
        SDL_GetDisplayBounds(psDeviceMode.Monitor, &rect);
        SDL_SetWindowPosition(m_sdlWnd, rect.x, rect.y);
    }

    if (psDeviceMode.WindowStyle != rsFullscreenBorderless)
        SDL_SetWindowSize(m_sdlWnd, psDeviceMode.Width, psDeviceMode.Height);
    else
    {
        SDL_DisplayMode current;
        SDL_GetCurrentDisplayMode(psDeviceMode.Monitor, &current);

        SDL_SetWindowSize(m_sdlWnd, current.w, current.h);
    }

    if (windowed)
    {
        const bool drawBorders = psDeviceMode.WindowStyle == rsWindowed;
        const bool useDesktopFullscreen = b_is_Ready && psDeviceMode.WindowStyle == rsFullscreenBorderless;

        SDL_SetWindowBordered(m_sdlWnd, drawBorders ? SDL_TRUE : SDL_FALSE);
        SDL_SetWindowResizable(m_sdlWnd, !useDesktopFullscreen ? SDL_TRUE : SDL_FALSE);
        SDL_SetWindowFullscreen(m_sdlWnd, useDesktopFullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : SDL_DISABLE);
    }
    else if (b_is_Ready)
    {
        SDL_SetWindowResizable(m_sdlWnd, SDL_FALSE);
        SDL_SetWindowFullscreen(m_sdlWnd, SDL_WINDOW_FULLSCREEN);

        SDL_DisplayMode mode;
        SDL_GetWindowDisplayMode(m_sdlWnd, &mode);
        mode.w = psDeviceMode.Width;
        mode.h = psDeviceMode.Height;
        mode.refresh_rate = psDeviceMode.RefreshRate;
        SDL_SetWindowDisplayMode(m_sdlWnd, &mode);
    }

    SDL_PumpEvents();
    UpdateWindowRects();

    ImGuiIO& io = ImGui::GetIO();

    io.DisplaySize = { static_cast<float>(psDeviceMode.Width), static_cast<float>(psDeviceMode.Height) };
    io.DisplayFramebufferScale = ImVec2{ float(dwWidth / m_rcWindowClient.w), float(dwHeight / m_rcWindowClient.h) };
}

void CRenderDevice::UpdateWindowRects()
{
    m_rcWindowClient.x = 0;
    m_rcWindowClient.y = 0;
#if defined(XR_PLATFORM_ANDROID)
    // The interface measures itself against the client rectangle, and touches
    // are reported to it in render pixels. Both have to mean the same thing,
    // so the client rectangle follows the render size rather than the panel:
    // otherwise the cursor lands at a fraction of where the finger is.
    //
    // It must never come out zero. CUICursor divides the interface's base
    // width by it, once, and keeps the result -- so a single call made before
    // the render size was known left every touch mapping to infinity and the
    // cursor pinned in the corner of the screen, with the menu ignoring it.
    m_rcWindowClient.w = int(dwWidth);
    m_rcWindowClient.h = int(dwHeight);
    if (m_rcWindowClient.w <= 0 || m_rcWindowClient.h <= 0)
        SDL_GetWindowSize(m_sdlWnd, &m_rcWindowClient.w, &m_rcWindowClient.h);
#else
    SDL_GetWindowSize(m_sdlWnd, &m_rcWindowClient.w, &m_rcWindowClient.h);
#endif

    SDL_GetWindowPosition(m_sdlWnd, &m_rcWindowBounds.x, &m_rcWindowBounds.y);
    SDL_GetWindowSize(m_sdlWnd, &m_rcWindowBounds.w, &m_rcWindowBounds.h);

    int top, left, bottom, right;
    SDL_GetWindowBordersSize(m_sdlWnd, &top, &left, &bottom, &right);
    m_rcWindowBounds.x -= left;
    m_rcWindowBounds.y -= top;
    m_rcWindowBounds.w += right;
    m_rcWindowBounds.h += bottom;
}

#if defined(XR_PLATFORM_ANDROID)
// «Своё разрешение» (9.11): размер из полей настроек; задаётся в xr_ioc_cmd.cpp (vid_custom_w, vid_custom_h).
extern ENGINE_API int g_vid_custom_w;
extern ENGINE_API int g_vid_custom_h;

// Есть ли такой размер в списке разрешений (частота не сравнивается: панель может сменить её на ходу).
static bool ResolutionOffered(u32 monitor, u32 width, u32 height)
{
    if (!width || !height)
        return false;
    // Размер, который игрок сам ввёл в полях «Своё разрешение», -- допустимый, а не «мусор из user.ltx».
    if (g_vid_custom_w > 0 && g_vid_custom_h > 0 && width == u32(g_vid_custom_w) && height == u32(g_vid_custom_h) &&
        width >= 200 && height >= 200)
        return true;
    const auto it = vid_mode_token.find(monitor);
    if (it == vid_mode_token.end())
        return false;
    for (const xr_token& token : it->second)
    {
        u32 w = 0, h = 0;
        if (token.name && sscanf(token.name, "%ux%u", &w, &h) == 2 && w == width && h == height)
            return true;
    }
    return false;
}
#endif

void CRenderDevice::SelectResolution(const bool windowed)
{
#if defined(XR_PLATFORM_ANDROID)
    // Read the render size before anything else has a chance to settle it.
    // vid_mode in user.ltx is too late: the resolution is chosen here, and the
    // configuration scripts run afterwards. A plain file next to the game data
    // can also be changed on a device without rebuilding anything, which is
    // what makes it usable for finding a resolution that runs well:
    //
    //   adb shell "echo 1280x800 > .../files/render.txt"
    {
        // Только один раз за запуск: иначе выбор в опциях затирался бы этим
        // файлом при первом же пересоздании рендера.
        static bool renderTxtRead = false;
        static bool renderTxtUsed = false;
        if (FILE* f = renderTxtRead ? nullptr : android_open_override("render.txt"))
        {
            renderTxtRead = true;
            char line[64]{};
            if (fgets(line, sizeof line, f))
            {
                u32 w = 0, h = 0;
                if (sscanf(line, "%ux%u", &w, &h) == 2 && w >= 320 && h >= 240)
                {
                    psDeviceMode.Width = w;
                    psDeviceMode.Height = h;
                    renderTxtUsed = true;
                    Msg("* Android: render.txt asks for %ux%u", w, h);
                }
                else
                    Msg("! Android: render.txt is not a WxH size: %s", line);
            }
            fclose(f);
        }

        // Разрешение -- родное (размер поверхности, которую выдала система) или одно из списка в
        // опциях (FillResolutionsForMonitor). Всё остальное -- выбор с другого устройства, старое
        // значение из user.ltx, мусор -- заменяется родным. render.txt -- только для замеров через adb.
        if (!renderTxtUsed && !ResolutionOffered(psDeviceMode.Monitor, psDeviceMode.Width, psDeviceMode.Height))
        {
            int sw = 0, sh = 0;
            if (Device.m_sdlWnd)
                SDL_GL_GetDrawableSize(Device.m_sdlWnd, &sw, &sh);
            if (sw <= 0 || sh <= 0)
            {
                SDL_DisplayMode panel;
                if (SDL_GetCurrentDisplayMode(psDeviceMode.Monitor, &panel) == 0)
                {
                    sw = panel.w;
                    sh = panel.h;
                }
            }
            if (sw > 0 && sh > 0)
            {
                psDeviceMode.Width = u32(_max(sw, sh));
                psDeviceMode.Height = u32(_min(sw, sh));
            }
        }
    }

#endif

    // Dedicated server hardcoded resolution
    // XXX: to be removed
    if (GEnv.isDedicatedServer)
    {
        psDeviceMode.Width = 640;
        psDeviceMode.Height = 480;
    }
    else if (psDeviceMode.Width == 0 && psDeviceMode.Height == 0 && psDeviceMode.RefreshRate == 0)
    {
        SDL_DisplayMode current;
        SDL_GetCurrentDisplayMode(psDeviceMode.Monitor, &current);
        psDeviceMode.Width = current.w;
        psDeviceMode.Height = current.h;
        psDeviceMode.RefreshRate = current.refresh_rate;
#if defined(XR_PLATFORM_ANDROID)
        // Сколько пикселей рисовать при первом запуске.
        //
        // The panel is not a statement about what the chip can fill. Measured
        // on the tablet, one scene, standing still: 4.1 megapixels take 52 ms a
        // frame, 2.3 take 49, 1.0 take 32 and 0.6 take 25 -- below a megapixel
        // the frame stops depending on the count at all, so there is nothing to
        // be gained by going lower, and above two there is a great deal to
        // lose. The default therefore aims just over a megapixel, which is
        // where the curve turns, and takes the panel as it is when it is
        // already smaller than that. Everything else the resolution list in the
        // options offers, and the choice is remembered.
        if (Device.m_sdlWnd)
        {
            int sw = 0, sh = 0;
            SDL_GL_GetDrawableSize(Device.m_sdlWnd, &sw, &sh);
            if (sw > 0 && sh > 0)
            {
                u32 w = u32(_max(sw, sh));
                u32 h = u32(_min(sw, sh));

                constexpr float budget = 1.25f * 1024.f * 1024.f;
                const float pixels = float(w) * float(h);
                if (pixels > budget)
                {
                    const float k = _sqrt(budget / pixels);
                    w = (u32(float(w) * k) + 3) & ~3u;
                    h = (u32(float(h) * k) + 3) & ~3u;
                }

                psDeviceMode.Width = w;
                psDeviceMode.Height = h;
                Msg("* Android: первый запуск, рисуем %ux%u из панели %dx%d",
                    w, h, _max(sw, sh), _min(sw, sh));
            }
        }
#endif
    }
#if defined(XR_PLATFORM_ANDROID)
    // The surface is whatever the panel is, and it cannot be changed. But the
    // render targets do not have to match it: Clear Sky's deferred renderer
    // fills several full-screen buffers every frame, and at 2560x1600 that is
    // the whole budget of a mobile GPU. So vid_mode is taken at face value
    // here -- the engine renders at that size and CHW::Present stretches the
    // finished frame onto the panel.
    //
    // The list of display modes is not consulted, and must not be: it holds
    // the one mode the panel has, and snapping to it is exactly what has to be
    // avoided.
    else if (psDeviceMode.Width && psDeviceMode.Height)
    {
        // Частота берётся у панели: она стоит в названиях пунктов списка, и
        // без неё выбранное разрешение не совпало бы ни с одним из них.
        if (!psDeviceMode.RefreshRate)
        {
            SDL_DisplayMode panel;
            if (SDL_GetCurrentDisplayMode(psDeviceMode.Monitor, &panel) == 0)
                psDeviceMode.RefreshRate = panel.refresh_rate;
        }

        Msg("* Android: rendering at %ux%u, scaled to the panel on present",
            psDeviceMode.Width, psDeviceMode.Height);
    }
#endif
    else if (!windowed) // check if safe for fullscreen
    {
        string256 buf;
        xr_sprintf(buf, "%ux%u (%dHz)", psDeviceMode.Width, psDeviceMode.Height, psDeviceMode.RefreshRate);

        auto modes = vid_mode_token[psDeviceMode.Monitor];
        const auto it = std::find_if(modes.begin(), modes.end(), [&buf](const xr_token& token)
        {
            return token.name && xr_strcmp(token.name, buf) == 0;
        });

        if (it == modes.end()) // not found
        {
            SDL_DisplayMode current =
            {
                SDL_PIXELFORMAT_UNKNOWN,
                (int)psDeviceMode.Width,
                (int)psDeviceMode.Height,
                (int)psDeviceMode.RefreshRate,
                nullptr
            };

            SDL_DisplayMode closest; // try closest or fallback to desktop mode
            if (!SDL_GetClosestDisplayMode(psDeviceMode.Monitor, &current, &closest))
            {
                SDL_GetCurrentDisplayMode(psDeviceMode.Monitor, &closest);
            }

            psDeviceMode.Width = closest.w;
            psDeviceMode.Height = closest.h;
            psDeviceMode.RefreshRate = closest.refresh_rate;
        }
    }

    dwWidth = psDeviceMode.Width;
    dwHeight = psDeviceMode.Height;

#if defined(XR_PLATFORM_ANDROID)
    // The render size is settled here, and everything that scales itself
    // against the client rectangle is built afterwards -- so fill it in now
    // rather than waiting for the first UpdateWindowProps.
    UpdateWindowRects();
#endif
}

SDL_Window* CRenderDevice::GetApplicationWindow()
{
    return m_sdlWnd;
}

void CRenderDevice::OnErrorDialog(bool beforeDialog)
{
    const bool restore = !beforeDialog;
    const bool needUpdateInput = pInput && pInput->IsExclusiveMode();

    if (restore)
        UpdateWindowProps();
    else
        SDL_SetWindowFullscreen(m_sdlWnd, SDL_FALSE);

    if (needUpdateInput)
        pInput->GrabInput(restore);
}

void CRenderDevice::OnFatalError()
{
    // make it sure window will hide in any way
    SDL_SetWindowFullscreen(m_sdlWnd, SDL_FALSE);
    SDL_SetWindowAlwaysOnTop(m_sdlWnd, SDL_FALSE);
    SDL_ShowWindow(m_sdlWnd);
    SDL_MinimizeWindow(m_sdlWnd);
    SDL_HideWindow(m_sdlWnd);
}
