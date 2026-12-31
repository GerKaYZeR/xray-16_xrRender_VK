//-----------------------------------------------------------------------------
// File: x_ray.cpp
//
// Programmers:
// Oles - Oles Shishkovtsov
// AlexMX - Alexander Maksimchuk
//-----------------------------------------------------------------------------
#include "stdafx.h"
#if defined(XR_PLATFORM_ANDROID)
#include <sys/stat.h>
#endif

#if defined(XR_PLATFORM_ANDROID)
#include "AndroidOverride.h"
#endif

#include "x_ray.h"

#include "embedded_resources_management.h"

#include "xrCore/Threading/TaskManager.hpp"
#include "xrNetServer/NET_AuthCheck.h"

#include <SDL_syswm.h>

#include "IGame_Persistent.h"
#include "LightAnimLibrary.h"
#include "XR_IOConsole.h"
#if defined(XR_PLATFORM_ANDROID)
#include <malloc.h>
#include <jni.h>
#include "xrScriptEngine/script_engine.hpp"
#endif

#if defined(XR_PLATFORM_WINDOWS)
#include "AccessibilityShortcuts.hpp"
#include "Text_Console.h"
#else
#define CTextConsole CConsole
#pragma todo("Implement text console or it's alternative")
#endif

#ifdef XR_PLATFORM_WINDOWS
#include <locale>

#include "DiscordGameSDK/discord.h"
#define USE_DISCORD_INTEGRATION

#include "xrCore/Text/StringConversion.hpp"
#endif

// global variables
constexpr size_t MAX_WINDOW_EVENTS = 32;

#ifdef USE_DISCORD_INTEGRATION
constexpr discord::ClientId DISCORD_APP_ID = 421286728695939072;
#endif

ENGINE_API CInifile* pGameIni = nullptr;
ENGINE_API bool CallOfPripyatMode = false;
ENGINE_API bool ClearSkyMode = false;
ENGINE_API bool ShadowOfChernobylMode = false;

ENGINE_API string512 g_sLaunchOnExit_params{};
ENGINE_API string512 g_sLaunchOnExit_app{};
ENGINE_API string_path g_sLaunchWorkingFolder{};

namespace
{
struct PathIncludePred
{
private:
    const xr_auth_strings_t* ignored;

public:
    explicit PathIncludePred(const xr_auth_strings_t* ignoredPaths) : ignored(ignoredPaths) {}
    bool IsIncluded(pcstr path)
    {
        if (!ignored)
            return true;

        return allow_to_include_path(*ignored, path);
    }
};
}

template <typename T>
void InitConfig(T& config, pcstr name, bool fatal = true,
    bool readOnly = true, bool loadAtStart = true, bool saveAtEnd = true,
    u32 sectCount = 0, const CInifile::allow_include_func_t& allowIncludeFunc = nullptr)
{
    string_path fname;
    FS.update_path(fname, "$game_config$", name);
    config = xr_new<CInifile>(fname, readOnly, loadAtStart, saveAtEnd, sectCount, allowIncludeFunc);

    CHECK_OR_EXIT(config->section_count() || !fatal,
        make_string("Cannot find file %s.\nReinstalling application may fix this problem.", fname));
}

// XXX: make it more fancy
// некрасиво слишком
void set_shoc_mode()
{
    CallOfPripyatMode = false;
    ShadowOfChernobylMode = true;
    ClearSkyMode = false;
}

void set_cs_mode()
{
    CallOfPripyatMode = false;
    ShadowOfChernobylMode = false;
    ClearSkyMode = true;
}

void set_cop_mode()
{
    CallOfPripyatMode = true;
    ShadowOfChernobylMode = false;
    ClearSkyMode = false;
}

void set_free_mode()
{
    CallOfPripyatMode = false;
    ShadowOfChernobylMode = false;
    ClearSkyMode = false;
}

void InitSettings()
{
    ZoneScoped;

    xr_auth_strings_t ignoredPaths, checkedPaths;
    fill_auth_check_params(ignoredPaths, checkedPaths); //TODO port xrNetServer to Linux
    PathIncludePred includePred(&ignoredPaths);
    CInifile::allow_include_func_t includeFilter;
    includeFilter.bind(&includePred, &PathIncludePred::IsIncluded);

    InitConfig(pSettings, "system.ltx");
    InitConfig(pSettingsAuth, "system.ltx", true, true, true, false, 0, includeFilter);
    InitConfig(pSettingsOpenXRay, "openxray.ltx", false, true, true, false);
    InitConfig(pGameIni, "game.ltx");

    if (strstr(Core.Params, "-shoc") || strstr(Core.Params, "-soc"))
        set_shoc_mode();
    else if (strstr(Core.Params, "-cs"))
        set_cs_mode();
    else if (strstr(Core.Params, "-cop"))
        set_cop_mode();
    else if (strstr(Core.Params, "-unlock_game_mode"))
        set_free_mode();
    else
    {
        pcstr gameMode = READ_IF_EXISTS(pSettingsOpenXRay, r_string, "compatibility", "game_mode", "cop");
        if (xr_strcmpi("cop", gameMode) == 0)
            set_cop_mode();
        else if (xr_strcmpi("cs", gameMode) == 0)
            set_cs_mode();
        else if (xr_strcmpi("shoc", gameMode) == 0 || xr_strcmpi("soc", gameMode) == 0)
            set_shoc_mode();
        else if (xr_strcmpi("unlock", gameMode) == 0)
            set_free_mode();
    }
}

void InitConsole()
{
    ZoneScoped;

    if (GEnv.isDedicatedServer)
        Console = xr_new<CTextConsole>();
    else
        Console = xr_new<CConsole>();

    Console->Initialize();
    xr_strcpy(Console->ConfigFile, "user.ltx");
    if (strstr(Core.Params, "-ltx "))
    {
        string64 c_name;
        sscanf(strstr(Core.Params, "-ltx ") + strlen("-ltx "), "%[^ ] ", c_name);
        xr_strcpy(Console->ConfigFile, c_name);
    }
}

void destroySettings()
{
    ZoneScoped;
    auto s = const_cast<CInifile**>(&pSettings);
    xr_delete(*s);

    auto sa = const_cast<CInifile**>(&pSettingsAuth);
    xr_delete(*sa);

    auto so = const_cast<CInifile**>(&pSettingsOpenXRay);
    xr_delete(*so);

    xr_delete(pGameIni);
}

void destroyConsole()
{
    ZoneScoped;
    Console->Execute("cfg_save");
    Console->Destroy();
    xr_delete(Console);
}

void execUserScript()
{
    ZoneScoped;
    Console->Execute("default_controls");
#if defined(XR_PLATFORM_ANDROID)
    // Геймпад: раскладка EE «классическая»; назначения игрока из user.ltx ставятся поверх (bind_c).
    Console->Execute("pad_layout classic");
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Первый запуск (настроек игрока ещё нет): качество «Среднее». Дальше выбор игрока -- его.
    {
        string_path user_cfg;
        FS.update_path(user_cfg, "$app_data_root$", Console->ConfigFile);
        if (!strstr(user_cfg, ".ltx"))
            xr_strcat(user_cfg, ".ltx");
        // Файл настроек ещё не в реестре файловой системы -- смотрим на диск.
        for (char* c = user_cfg; *c; ++c)
            if (*c == 0x5c)
                *c = '/';
        struct stat user_stat;
        if (stat(user_cfg, &user_stat) != 0)
        {
            Msg("* Android: первый запуск -- качество «Среднее»");
            Console->Execute("_preset Default");
            Console->Execute("vid_window_mode st_opt_fullscreen_borderless");
        }
    }
#endif
    Console->ExecuteScript(Console->ConfigFile);

#if defined(XR_PLATFORM_ANDROID)
    // Прежде здесь принудительно включались r2_ssao_opt_data и
    // r2_ssao_half_data. Затенение в половинном разрешении при любых
    // настройках давало блоки и «зерно» даже на максимальном качестве --
    // теперь действует то, что выбрано в настройках.
    //
    // Уменьшенную копию глубины для SSAO (r2_ssao_opt_data) выключаем: при
    // затенении в полном разрешении она только лишний проход -- 1,7 мс
    // видеочипа на 2560x1600 (32,1 -> 30,4 мс), а SSAO берёт глубину прямо из
    // G-буфера, без потери качества. Прежние сборки сохранили "on" в user.ltx.
    Console->Execute("r2_ssao_opt_data off");
    Console->Execute("r2_ssao_half_data off");
    // Режим окна -- всегда «Полноэкранный (быстрый Alt+Tab)»; в Зове Припяти настройка скрыта
    // (решение пользователя 7.10). В Чистом небе она на месте, и там по умолчанию -- только в первый запуск.
    // 22.10: полный экран при каждом запуске во всех частях -- в Чистом небе оконный режим из настроек больше не
    // переживает перезапуск (оконный режим на телефоне -- это видимые системные панели и полоса у камеры).
    Console->Execute("vid_window_mode st_opt_fullscreen_borderless");

    // Отладочные замеры -- только по явной просьбе (android.ltx, живая
    // консоль). Прежние сборки сохраняли их в user.ltx, и игра шла с замером
    // каждой отрисовки: пять запросов часов и поиск строки на отрисовку,
    // около 7% времени потока кадра.
    // 23.10 подробный замер был включён «ВРЕМЕННО» ради журналов бетатестеров; 3.11 возвращён в 0 в релизе:
    // отчёты замера не нужны игрокам, а сам замер -- лишняя работа на каждую отрисовку. Включается так же, как
    // прежде: строки "vk_profile 1", "perf_log 1", "frame_profile 1" в android.ltx (читается ниже, последним) или
    // команды в живой консоли.
    Console->Execute("vk_profile 0");
    Console->Execute("perf_log 0");
    Console->Execute("vk_trace 0");
    Console->Execute("vk_exp 0");
    Console->Execute("frame_profile 0");
    Console->Execute("touch_log 0");
    // Скорость игрового времени -- как в игре (alife.ltx), а не из прежнего
    // user.ltx: там мог остаться отладочный time_factor_single 0.01.
    Console->Execute("time_factor_single 10");
    // Переменная частота закраски -- по умолчанию выключена: блоки 2x2 в
    // малоконтрастных местах видны как «пиксели». Прежние сборки сохраняли
    // её включённой в user.ltx.
    Console->Execute("vk_vrs 0");

    // An override layer that can actually be written to from a computer.
    //
    // user.ltx lives in the application's private directory, which the engine
    // rewrites on exit and which adb is refused even a listing of -- so a
    // setting could not be tried on the device at all: whatever the game had
    // saved won, silently. This file sits next to the game data, where adb can
    // put it, and is applied last:
    //
    //   adb shell "echo r2_smap_size 512 > .../files/android.ltx"
    //
    // Read with plain stdio and fed to the console a line at a time, rather
    // than handed to ExecuteScript: the virtual file system resolves names
    // through its own mount points, and an absolute path is not one of them --
    // which is why the first version of this quietly did nothing at all, and
    // took a round of measurements with it.
    android_report_previous_run();
    {
        FILE* f = android_open_override("android.ltx");

        if (f)
        {
            char line[512];
            while (fgets(line, sizeof line, f))
            {
                pstr end_of_line = line + xr_strlen(line);
                while (end_of_line > line && (end_of_line[-1] == '\n' || end_of_line[-1] == '\r'
                    || end_of_line[-1] == ' ' || end_of_line[-1] == '\t'))
                    *--end_of_line = '\0';

                if (line[0] == '\0' || line[0] == ';' || line[0] == '/')
                    continue;

                Msg("*   %s", line);
                Console->Execute(line);
            }
            fclose(f);
        }
    }
#endif
}

constexpr pcstr FRAME_MARK_APPLICATION_STARTUP = "Application startup";
constexpr pcstr FRAME_MARK_APPLICATION_SHUTDOWN = "Application shutdown";
constexpr pcstr FRAME_MARK_APPLICATION_RUN = "Application run";

CApplication::CApplication(pcstr commandLine, GameModule* game, const RendererModules& modules)
{
    TracySetProgramName("OpenXRay");
    Threading::SetCurrentThreadName("Primary thread");
    FrameMarkStart(FRAME_MARK_APPLICATION_STARTUP);

    if (strstr(commandLine, "-dedicated"))
        GEnv.isDedicatedServer = true;

    xrDebug::Initialize(commandLine);
    {
        ZoneScopedN("SDL_Init");
        u32 flags = SDL_INIT_VIDEO;
        if (!strstr(commandLine, "-no_gamepad"))
            flags |= SDL_INIT_GAMECONTROLLER;
        R_ASSERT3(SDL_Init(flags) == 0, "Unable to initialize SDL", SDL_GetError());
    }

#ifdef XR_PLATFORM_WINDOWS
    AccessibilityShortcuts shortcuts;
    if (!GEnv.isDedicatedServer)
        shortcuts.Disable();
#endif

    if (!strstr(commandLine, "-nosplash"))
    {
        const bool topmost = !strstr(commandLine, "-splashnotop");
        ShowSplash(topmost);
    }

    SDL_StopTextInput(); // It's enabled by default for some reason, we don't want it
    const auto& inputTask = TaskManager::AddTask([]
    {
        const bool captureInput = !strstr(Core.Params, "-i");
        pInput = xr_new<CInput>(captureInput);
    });

    const auto& createSoundDevicesList = TaskManager::AddTask([]
    {
        Engine.Sound.CreateDevicesList();
    });

    pcstr fsltx = "-fsltx ";
    string_path fsgame = "";
    if (strstr(commandLine, fsltx))
    {
        const size_t sz = xr_strlen(fsltx);
        sscanf(strstr(commandLine, fsltx) + sz, "%[^ ] ", fsgame);
    }

    Core.Initialize("OpenXRay", commandLine, true, *fsgame ? fsgame : nullptr);

    InitSettings();
    // Adjust player & computer name for Asian
    if (pSettings->line_exist("string_table", "no_native_input"))
    {
        xr_strcpy(Core.UserName, sizeof(Core.UserName), "Player");
        xr_strcpy(Core.CompName, sizeof(Core.CompName), "Computer");
    }

    Device.InitializeImGui();
    Device.FillVideoModes();
    TaskScheduler->Wait(inputTask);
    InitConsole();

    Engine.Initialize(game, modules);
    Device.Initialize();

    Console->OnDeviceInitialize();

    execUserScript();
    InitializeDiscord();

    TaskScheduler->Wait(createSoundDevicesList);
    Engine.Sound.Create();

    // ...command line for auto start
    pcstr startArgs = strstr(Core.Params, "-start ");
    if (startArgs)
        Console->Execute(startArgs + 1);
    pcstr loadArgs = strstr(Core.Params, "-load ");
    if (loadArgs)
        Console->Execute(loadArgs + 1);

    // Initialize APP
    const auto& createLightAnim = TaskScheduler->AddTask([]
    {
        LALib.OnCreate();
    });

    Device.Create();
    TaskScheduler->Wait(createLightAnim);

    if (game)
    {
        m_game_module = game;
        g_pGamePersistent = game->create_persistent();
        R_ASSERT(g_pGamePersistent);
    }
    if (g_pGamePersistent)
        g_pGamePersistent->OnAppStart();
    else
        Console->Show();

    FrameMarkEnd(FRAME_MARK_APPLICATION_STARTUP);
}

CApplication::~CApplication()
{
    FrameMarkStart(FRAME_MARK_APPLICATION_SHUTDOWN);

    if (g_pGamePersistent)
        g_pGamePersistent->OnAppEnd();

    if (m_game_module)
        m_game_module->destroy_persistent(g_pGamePersistent);

    Engine.Event.Dump();

    xr_delete(pInput);
    destroySettings();

    LALib.OnDestroy();

    destroyConsole();

    Device.CleanupVideoModes();
    Device.DestroyImGui();
    Engine.Sound.Destroy();

    Device.Destroy();
    Engine.Destroy();

#ifdef USE_DISCORD_INTEGRATION
    discord::Core::Destroy(&m_discord_core);
#endif

    // check for need to execute something external
    if (/*xr_strlen(g_sLaunchOnExit_params) && */ xr_strlen(g_sLaunchOnExit_app))
    {
#if defined(XR_PLATFORM_WINDOWS)
        // CreateProcess need to return results to next two structures
        STARTUPINFO si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};
        // We use CreateProcess to setup working folder
        pcstr tempDir = xr_strlen(g_sLaunchWorkingFolder) ? g_sLaunchWorkingFolder : nullptr;
        CreateProcess(g_sLaunchOnExit_app, g_sLaunchOnExit_params, nullptr, nullptr, FALSE, 0, nullptr, tempDir, &si, &pi);
#endif
    }

    Core._destroy();
    {
        ZoneScopedN("SDL_Quit");
        SDL_Quit();
    }

    xrDebug::Finalize();
    FrameMarkEnd(FRAME_MARK_APPLICATION_SHUTDOWN);
}

#if defined(XR_PLATFORM_ANDROID)
ENGINE_API bool android_activity_call_bool(pcstr method);
ENGINE_API u32 android_rendered_frames(); // device.cpp

// Перезапуск процесса (сторож чёрного экрана): MainActivity.restartProcess() запускает игру заново и убивает процесс.
static void android_restart_process()
{
    JNIEnv* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = env ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    if (!activity)
        return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, "restartProcess", "()V"))
        env->CallVoidMethod(activity, id);
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}
// Для сторожа чёрного кадра рендера (Layers/xrRenderVK/vkr_screenshot.cpp).
ENGINE_API void android_restart_process_public() { android_restart_process(); }
// Система просит память (SDL_APP_LOWMEMORY) или игра ушла в фон: отдаём всё, что можно вернуть без потерь для
// игрока, -- полный сбор мусора Lua, кэши строк, свободные страницы аллокатора. В фоне процесс, занявший гигабайты,
// первым уходит под нож системы; в игре нехватка памяти даёт Scudo «internal map failure» и вылет.
static void android_trim_memory(pcstr why)
{
    static u32 last_ms = 0;
    const u32 now = SDL_GetTicks();
    if (last_ms && now - last_ms < 3000)
        return;
    last_ms = now;
    Msg("* Android: %s -- возвращаем память", why);
    if (GEnv.ScriptEngine)
        GEnv.ScriptEngine->collect_all_garbage();
    Memory.mem_compact();
    constexpr int kMPurge = -101; // M_PURGE (bionic): вернуть системе освобождённые страницы
    mallopt(kMPurge, 0);
}
#endif

int CApplication::Run()
{
    HideSplash();
    Device.Run();

    while (!SDL_QuitRequested()) // SDL_PumpEvents is here
    {
        FrameMarkStart(FRAME_MARK_APPLICATION_RUN);
        bool canCallActivate = false;
        bool shouldActivate = false;
#if defined(XR_PLATFORM_ANDROID)
        static bool androidWasInBackground = false;
        static bool androidAwaitingSurface = false;
        static bool android_window_active = true;
        static bool android_audio_focus_lost = false;
        bool androidNeedReset = false;
        // «Вернулись из фона» решается по итоговому состоянию пакета событий, а не по каждому событию: при уходе
        // SDL шлёт 13 (FOCUS_LOST), 9 (RESTORED), 7 (MINIMIZED) подряд, и RESTORED принимался за возвращение --
        // лишний Device.Reset (213 мс, цепочка показа на уходящей поверхности).
        bool androidReturnedFromBg = false;
#endif

#if defined(XR_PLATFORM_ANDROID)
        {
            SDL_Event low;
            if (SDL_PeepEvents(&low, 1, SDL_GETEVENT, SDL_APP_LOWMEMORY, SDL_APP_LOWMEMORY) > 0)
                android_trim_memory("системе не хватает памяти");
        }
#endif
        SDL_Event events[MAX_WINDOW_EVENTS];
        const int count = SDL_PeepEvents(events, MAX_WINDOW_EVENTS,
            SDL_GETEVENT, SDL_WINDOWEVENT, SDL_WINDOWEVENT);

        for (int i = 0; i < count; ++i)
        {
            const SDL_Event event = events[i];

            switch (event.type)
            {
            case SDL_WINDOWEVENT:
            {
                const auto window = SDL_GetWindowFromID(event.window.windowID);
#if defined(XR_PLATFORM_ANDROID)
                Msg("* Android: событие окна %u (%d, %d), кадр %u",
                    u32(event.window.event), event.window.data1, event.window.data2,
                    Device.dwFrame);
#endif

                switch (event.window.event)
                {
                case SDL_WINDOWEVENT_SHOWN:
                case SDL_WINDOWEVENT_FOCUS_GAINED:
                case SDL_WINDOWEVENT_RESTORED:
                case SDL_WINDOWEVENT_MAXIMIZED:
                    if (window != Device.m_sdlWnd)
                        Device.OnWindowActivate(window, true);
                    else
                    {
                        canCallActivate = true;
                        shouldActivate = true;
#if defined(XR_PLATFORM_ANDROID)
                        // Захват указателя мыши Android снимает с фокусом (шторка, окно разрешения, «Свернуть»); по возвращении
                        // он не возвращался -- указатель оставался на фоне и упирался в край экрана, помогал перезапуск
                        // (бетатестер, 27.10). Просим относительный режим заново на каждое возвращение фокуса.
                        if (pInput && pInput->InputIsGrabbed())
                        {
                            SDL_SetRelativeMouseMode(SDL_FALSE);
                            SDL_SetRelativeMouseMode(SDL_TRUE);
                        }
                        // Пока игра была в фоне, система уничтожила
                        // поверхность и по возвращении создала новую. Всё, что
                        // рендер знал о старой, устарело -- отсюда чёрный
                        // экран при живом звуке. Пересобираем цели рендера.
                        if (androidWasInBackground)
                        {
                            androidWasInBackground = false;
                            androidReturnedFromBg = true;
                        }
#endif
                    }
                    continue;

                case SDL_WINDOWEVENT_HIDDEN:
                case SDL_WINDOWEVENT_FOCUS_LOST:
                case SDL_WINDOWEVENT_MINIMIZED:
                    if (window != Device.m_sdlWnd)
                        Device.OnWindowActivate(window, false);
                    else
                    {
                        canCallActivate = true;
                        shouldActivate = false;
#if defined(XR_PLATFORM_ANDROID)
                        androidReturnedFromBg = false; // в этом же пакете снова ушли: возвращения не было
                        // Поверхность исчезает только в фоне (скрыто/свёрнуто). Потеря фокуса от шторки
                        // уведомлений, окна разрешения или клавиатуры её не трогает -- пересоздавать
                        // рендер из-за этого незачем (рывок в секунды и скачок памяти).
                        if (event.window.event != SDL_WINDOWEVENT_FOCUS_LOST)
                            androidWasInBackground = true;
                        android_trim_memory("игра ушла в фон");
                        // Из фона игру закрывают смахиванием -- это не вылет драйвера: отметка сборки конвейеров (vkBackend.cpp)
                        // не должна пережить такой выход, иначе следующий запуск выбросит дисковый кэш конвейеров.
                        {
                            string_path mark;
                            FS.update_path(mark, "$app_data_root$", "vk_pipeline_building.mark");
                            for (char* c = mark; *c; ++c)
                                if (*c == 0x5c)
                                    *c = '/';
                            remove(mark);
                        }

                        // Настройки сохраняем здесь, а не при выходе.
                        //
                        // cfg_save runs from destroyConsole, that is, when the
                        // game is closed the way a desktop closes it. Android
                        // closes applications by killing them: the player
                        // presses Home and the process is gone whenever the
                        // system feels like it, with nothing run on the way
                        // out. Everything chosen in the options -- the
                        // resolution above all -- was lost, and the game came
                        // back with the settings it had before. Going to the
                        // background is the last moment we are certain to get.
                        if (Console)
                            Console->Execute("cfg_save");
#endif
                    }
                    continue;
                } // switch (event.window.event)
            }
            } // switch (event.type)

            // Only process event in Device
            // if it wasn't processed in the switch above
            Device.ProcessEvent(event);
        } // for (int i = 0; i < count; ++i)

#if defined(XR_PLATFORM_ANDROID)
        if (androidReturnedFromBg && shouldActivate)
        {
            Msg("* Android: вернулись из фона, пересоздаём рендер");
            androidNeedReset = true;
        }
#endif

        // Workaround for screen blinking when there's too much timeouts
        if (canCallActivate)
        {
            Device.OnWindowActivate(Device.m_sdlWnd, shouldActivate);
#if defined(XR_PLATFORM_ANDROID)
            // Свёрнутая игра молчит: пауза эмиттеров игрой не гасит сам вывод
            // OpenAL (его поток живёт отдельно от потока SDL, который в фоне
            // спит), поэтому устройство останавливаем явно и запускаем при возврате.
            android_window_active = shouldActivate;
#endif
        }
#if defined(XR_PLATFORM_ANDROID)
        // Звук: пауза, пока окно не на экране или система отдала звуковой фокус другому (звонок, плеер);
        // раз в полсекунды -- проверка фокуса и того, что устройство вывода не пропало.
        if (GEnv.Sound)
        {
            static u32 last_poll = 0;
            const u32 now_ms = SDL_GetTicks();
            if (now_ms - last_poll > 500)
            {
                last_poll = now_ms;
                android_audio_focus_lost = android_activity_call_bool("isAudioFocusLost");
                if (android_window_active && !android_audio_focus_lost)
                    GEnv.Sound->check_device();
            }
            const bool want_pause = !android_window_active || android_audio_focus_lost;
            static bool sound_paused = false;
            if (want_pause != sound_paused)
            {
                sound_paused = want_pause;
                GEnv.Sound->pause_device(want_pause);
            }
        }

        // Активность на экране -- по данным Java, а не по потоку событий SDL; плюс сторож чёрного экрана.
        //
        // Redmi Note 13 Pro+: сразу после старта SDL присылал FOCUS_GAINED, а за ним MINIMIZED без RESTORED. Игра
        // считала себя свёрнутой (b_is_Active=false), кадры не рисовались, звук шёл -- чёрный экран при музыке меню.
        // MainActivity.isForeground() = возобновлена + в фокусе + поверхность готова. Если Java говорит «на экране»
        // непрерывно секунду, а движок неактивен -- активируем принудительно. Не более 6 раз за процесс.
        //
        // Сторож: Java «на экране» 3 с, а ни один кадр не показан. Шаги: (1) принудительная активация и Reset;
        // (2) через 4 с -- удаляем кэши конвейеров и SPIR-V и Reset; (3) через 8 с -- маркер gpu_lost.txt (следующий
        // запуск на запасном рендере R1, Engine.cpp) и перезапуск процесса. Перезапусков не более двух подряд
        // (счётчик в blackscreen_tries.txt, очищается, когда кадры пошли). Цикл Run не работает, пока грузится
        // уровень, поэтому загрузка сторожа не будит.
        {
            static u32 last_fg_poll = 0, fg_since = 0, progress_ms = 0, last_rendered = 0;
            static int forced_activations = 0, wd_step = 0;
            static bool tries_cleared = false;
            const u32 now_ms = SDL_GetTicks();
            if (now_ms - last_fg_poll >= 500)
            {
                // Между опросами прошло больше двух секунд: цикл Run не крутился (загрузка уровня, сохранения,
                // долгий Reset) -- это не чёрный экран, отсчёт тишины начинаем заново.
                const bool loop_was_away = last_fg_poll != 0 && now_ms - last_fg_poll > 2000;
                last_fg_poll = now_ms;
                if (loop_was_away)
                    progress_ms = now_ms;
                const bool fg = android_activity_call_bool("isForeground");
                if (!fg)
                {
                    fg_since = 0;
                    wd_step = 0;
                }
                else
                {
                    const u32 rendered = android_rendered_frames();
                    if (fg_since == 0)
                    {
                        fg_since = now_ms ? now_ms : 1;
                        progress_ms = now_ms;
                        last_rendered = rendered;
                    }
                    if (rendered != last_rendered)
                    {
                        last_rendered = rendered;
                        progress_ms = now_ms;
                        if (wd_step)
                        {
                            Msg("* Сторож: кадры пошли после шага %d", wd_step);
                            wd_step = 0;
                        }
                    }
                    if (!tries_cleared && now_ms - progress_ms < 1000 && now_ms - fg_since > 10000)
                    {
                        tries_cleared = true;
                        string_path tries;
                        android_files_path(tries, sizeof tries, "blackscreen_tries.txt");
                        if (tries[0])
                            remove(tries);
                    }

                    if (!Device.b_is_Active && now_ms - fg_since >= 1000 && forced_activations < 6)
                    {
                        ++forced_activations;
                        Msg("* Android: окно не активно по событиям, но активность на экране %u мс -- принудительная "
                            "активация (%d)", now_ms - fg_since, forced_activations);
                        Device.OnWindowActivate(Device.m_sdlWnd, true);
                        android_window_active = true;
                        androidWasInBackground = false;
                        androidNeedReset = true;
                        progress_ms = now_ms; // сторожу -- заново отсчитывать от активации
                    }

                    const u32 stall = now_ms - progress_ms;
                    if (wd_step == 0 && stall >= 3000)
                    {
                        wd_step = 1;
                        Msg("* Сторож: на экране %u мс, кадров нет %u мс (рендер активен: %d) -- шаг 1: активация и Reset",
                            now_ms - fg_since, stall, int(Device.b_is_Active));
                        if (!Device.b_is_Active)
                        {
                            Device.OnWindowActivate(Device.m_sdlWnd, true);
                            android_window_active = true;
                            androidWasInBackground = false;
                        }
                        androidNeedReset = true;
                    }
                    else if (wd_step == 1 && stall >= 7000)
                    {
                        wd_step = 2;
                        Msg("* Сторож: кадров нет %u мс -- шаг 2: сброс кэшей конвейеров и SPIR-V, Reset", stall);
                        const char* caches[] = {"vk_pipeline_cache.bin", "vk_spirv_cache.bin"};
                        for (const char* name : caches)
                        {
                            string_path path;
                            FS.update_path(path, "$app_data_root$", name);
                            for (char* c = path; *c; ++c)
                                if (*c == 0x5c)
                                    *c = '/';
                            const int rc = remove(path);
                            Msg("* Сторож: %s -- %s", name, rc == 0 ? "удалён" : "не удалён");
                        }
                        androidNeedReset = true;
                    }
                    else if (wd_step == 2 && stall >= 15000)
                    {
                        wd_step = 3;
                        string_path tries;
                        android_files_path(tries, sizeof tries, "blackscreen_tries.txt");
                        int n = 0;
                        if (tries[0])
                            if (FILE* f = fopen(tries, "rb"))
                            {
                                if (fscanf(f, "%d", &n) != 1)
                                    n = 0;
                                fclose(f);
                            }
                        if (n >= 2 || !tries[0])
                        {
                            Msg("! Сторож: шаг 3 -- кадров нет %u мс, но перезапуски уже были (%d): оставляем как есть",
                                stall, n);
                        }
                        else
                        {
                            Msg("! Сторож: шаг 3 -- кадров нет %u мс: запасной рендер на следующем запуске и перезапуск "
                                "процесса (попытка %d из 2)", stall, n + 1);
                            if (FILE* f = fopen(tries, "wb"))
                            {
                                fprintf(f, "%d\n", n + 1);
                                fclose(f);
                            }
                            string_path marker;
                            android_files_path(marker, sizeof marker, "gpu_lost.txt");
                            if (marker[0])
                                if (FILE* f = fopen(marker, "wb"))
                                {
                                    fputs("blackscreen_watchdog 0\n", f);
                                    fclose(f);
                                }
                            if (Console)
                                Console->Execute("cfg_save");
                            FlushLog();
                            android_restart_process();
                        }
                    }
                }
            }
        }
#endif

#if defined(XR_PLATFORM_ANDROID)
        // Возврат из фона: ждём, пока система вернёт поверхность.
        //
        // While the game is in the background Android destroys the drawing
        // surface. SDL wakes the engine and sends WINDOWEVENT_RESTORED from
        // its event pump, but the surface itself comes back later, from the
        // Java thread. Binding the context before that binds it to nothing,
        // and every frame afterwards is drawn into the void: the picture
        // stays black while the sound plays on, and eglSwapBuffers returns in
        // a tenth of a millisecond instead of the usual one. So wait until the
        // surface actually exists, then bind to it and rebuild the targets --
        // they were made for a surface that no longer exists.
        if (androidNeedReset)
            androidAwaitingSurface = true;

        if (androidAwaitingSurface)
        {
            SDL_SysWMinfo info;
            SDL_VERSION(&info.version);
            // У GL поверхность -- EGLSurface, её SDL пересоздаёт сам. У Vulkan EGL-поверхности нет вовсе
            // (info.android.surface всегда пуст): ждали её вечно, Device.Reset не звался, и если рендер сам не
            // замечал потерю цепочки показа, экран оставался чёрным (13.10, S26: «Опции» -> свернуть -> развернуть).
            // Для Vulkan достаточно, чтобы вернулось само окно (ANativeWindow).
            const bool gl = SDL_GL_GetCurrentContext() != nullptr;
            const bool have = SDL_GetWindowWMInfo(Device.m_sdlWnd, &info)
                && (gl ? info.info.android.surface != nullptr : info.info.android.window != nullptr);

            if (androidNeedReset)
                Msg("* Android: возврат из фона, поверхность %s",
                    have ? "уже есть" : "ещё не вернулась");

            if (have)
            {
                androidAwaitingSurface = false;
                if (SDL_GLContext ctx = SDL_GL_GetCurrentContext())
                {
                    const int rc = SDL_GL_MakeCurrent(Device.m_sdlWnd, ctx);
                    Msg("* Android: контекст привязан к поверхности, код %d", rc);
                }
                Device.Reset();
            }
        }
#endif

        Device.ProcessFrame();

        UpdateDiscordStatus();
        FrameMarkEnd(FRAME_MARK_APPLICATION_RUN);
    } // while (!SDL_QuitRequested())

    Device.Shutdown();

    return 0;
}

void CApplication::ShowSplash(bool topmost)
{
    if (m_window)
        return;

    ZoneScoped;

    m_surface = std::move(ExtractSplashScreen());
    if (!m_surface)
    {
        Log("~ Couldn't create surface from image:", SDL_GetError());
        return;
    }

    Uint32 flags = SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN;

    if (topmost)
        flags |= SDL_WINDOW_ALWAYS_ON_TOP;

    m_window = SDL_CreateWindow("OpenXRay", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, m_surface->w, m_surface->h, flags);
    SDL_ShowWindow(m_window);

    m_splash_thread = Threading::RunThread("Splash Thread", &CApplication::SplashProc, this);
    SDL_PumpEvents();
}

constexpr u32 SPLASH_FRAMERATE = 30;

void CApplication::SplashProc()
{
    {
        ZoneScopedN("Update splash image");
        const auto current = SDL_GetWindowSurface(m_window);
        SDL_BlitSurface(m_surface, nullptr, current, nullptr);
        SDL_UpdateWindowSurface(m_window);
    }
    while (!m_should_exit.load(std::memory_order_acquire))
    {
        UpdateDiscordStatus();
        Sleep(SPLASH_FRAMERATE);
    }
}

void CApplication::HideSplash()
{
    if (!m_window)
        return;

    ZoneScoped;

    m_should_exit.store(true, std::memory_order_release);
    m_splash_thread.join();

    SDL_DestroyWindow(m_window);
    m_window = nullptr;

    SDL_FreeSurface(m_surface);
}

void CApplication::InitializeDiscord()
{
#ifdef USE_DISCORD_INTEGRATION
    ZoneScoped;
    discord::Core* core;
    discord::Core::Create(DISCORD_APP_ID, discord::CreateFlags::NoRequireDiscord, &core);

#   ifndef MASTER_GOLD
    if (core)
    {
        const auto level = xrDebug::DebuggerIsPresent() ? discord::LogLevel::Debug : discord::LogLevel::Info;
        core->SetLogHook(level, [](discord::LogLevel level, pcstr message)
        {
            switch (level)
            {
            case discord::LogLevel::Error: Log("!", message); break;
            case discord::LogLevel::Warn:  Log("~", message); break;
            case discord::LogLevel::Info:  Log("*", message); break;
            case discord::LogLevel::Debug: Log("#", message); break;
            }
        });
    }
#   endif

    if (core)
    {
        const std::locale locale("");

        discord::Activity activity{};
        activity.SetType(discord::ActivityType::Playing);
        activity.SetApplicationId(DISCORD_APP_ID);
        activity.SetState(StringToUTF8(Core.ApplicationTitle, locale).c_str());
        activity.GetAssets().SetLargeImage("logo");
        core->ActivityManager().UpdateActivity(activity, nullptr);

        std::lock_guard guard{ m_discord_lock };
        m_discord_core = core;
    }
#endif
}

void CApplication::UpdateDiscordStatus()
{
#ifdef USE_DISCORD_INTEGRATION
    if (!m_discord_core)
        return;

    ZoneScoped;
    std::lock_guard guard{ m_discord_lock };
    m_discord_core->RunCallbacks();
#endif
}
