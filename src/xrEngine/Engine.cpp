// Engine.cpp: implementation of the CEngine class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "Engine.h"

#include "XR_IOConsole.h"
#include "xr_ioc_cmd.h"

#if defined(XR_PLATFORM_ANDROID)
#include "AndroidOverride.h"
#if defined(XR_PLATFORM_ANDROID)
#include <unistd.h>
#endif
#endif

struct SoundProcessor final : public pureFrame
{
    void OnFrame() override
    {
        GEnv.Sound->update(Device.vCameraPosition, Device.vCameraDirection, Device.vCameraTop, Device.vCameraRight);
    }
} g_sound_processor;

struct SoundRenderer final : public pureFrame
{
    void OnFrame() override
    {
        GEnv.Sound->render();
    }
} g_sound_renderer;

CEngine Engine;

CEngine::CEngine() {}
CEngine::~CEngine() {}

void CheckAndSetupRenderer()
{
    if (GEnv.isDedicatedServer)
    {
        Console->Execute("renderer renderer_r1");
        return;
    }

    if (strstr(Core.Params, "-rgl"))
        Console->Execute("renderer renderer_rgl");
    else if (strstr(Core.Params, "-r4"))
        Console->Execute("renderer renderer_r4");
    else if (strstr(Core.Params, "-r3"))
        Console->Execute("renderer renderer_r3");
    else if (strstr(Core.Params, "-r2.5"))
        Console->Execute("renderer renderer_r2.5");
    else if (strstr(Core.Params, "-r2a"))
        Console->Execute("renderer renderer_r2a");
    else if (strstr(Core.Params, "-r2"))
        Console->Execute("renderer renderer_r2");
    else if (strstr(Core.Params, "-r1"))
        Console->Execute("renderer renderer_r1");
    else
    {
#if defined(XR_PLATFORM_ANDROID)
        // По умолчанию -- Vulkan.
        //
        // On this hardware it draws the frame in about 22 ms against 37 ms for
        // GL, with the same picture. Set before the config is read, so a
        // renderer chosen in the menu, user.ltx or android.ltx still wins; and if
        // the device lacks Vulkan, SelectRenderer falls back to the next one.
        //
        // «Статическое освещение» (renderer_vk_r1): основное для всех мобильных устройств (решение
        // пользователя 7.10). Остальные -- в настройках видео.
        renderer_allow_override = true;
        Console->Execute("renderer renderer_vk_r1");
#endif
        CCC_LoadCFG_custom cmd("renderer ");
        cmd.Execute(Console->ConfigFile);
        renderer_allow_override = true;
#if defined(XR_PLATFORM_ANDROID)
        // Рендер можно выбрать и из android.ltx.
        //
        // user.ltx lives in the application's private directory, which adb can
        // neither read nor write, so the renderer could only be switched from
        // inside the game. android.ltx sits next to the game data where adb can
        // put it -- but the rest of it is applied in execUserScript, after
        // CEngineAPI::Initialize has already picked the renderer and the window
        // has been created for it. So the one line that has to be early is taken
        // here; applying it again later changes nothing.
        if (FILE* f = android_open_override("android.ltx"))
        {
            char line[256];
            while (fgets(line, sizeof line, f))
            {
                if (0 != strncmp(line, "renderer ", sizeof("renderer ") - 1))
                    continue;
                pstr end = line + xr_strlen(line);
                while (end > line && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t'))
                    *--end = '\0';
                Msg("* Android: renderer from android.ltx -- %s", line + sizeof("renderer ") - 1);
                Console->Execute(line);
            }
            fclose(f);
        }
        // Видеочип «потерялся» на динамическом освещении (vk_fatal пишет gpu_lost.txt): старые драйверы Mali
        // (r32, Mali-G57, 21.10) не вытягивают его -- и игра падала при каждом запуске, а из меню уже не выбраться.
        // Один раз открываемся на «Статическом»; вернуть динамику игрок может сам в настройках.
        {
            string_path marker;
            android_files_path(marker, sizeof marker, "gpu_lost.txt");
            if (marker[0] && 0 == access(marker, F_OK))
            {
                Msg("! Android: прошлый запуск -- видеочип не отвечал на динамическом освещении, рендер -- «Статическое»");
                Console->Execute("renderer renderer_vk_r1");
                // И в user.ltx сразу: если игру закроют, не дав сохранить настройки, следующий запуск снова
                // взял бы динамику -- и снова упал бы. Меняется только строка рендера.
                string_path cfg;
                FS.update_path(cfg, "$app_data_root$", Console->ConfigFile);
                for (char* c = cfg; *c; ++c)
                    if (*c == 0x5c)
                        *c = '/';
                if (FILE* f = fopen(cfg, "rb"))
                {
                    xr_string text, line;
                    char buf[512];
                    while (fgets(buf, sizeof buf, f))
                    {
                        if (0 == strncmp(buf, "renderer ", sizeof("renderer ") - 1))
                            text += "renderer renderer_vk_r1\r\n";
                        else
                            text += buf;
                    }
                    fclose(f);
                    if (FILE* w = fopen(cfg, "wb"))
                    {
                        fwrite(text.data(), 1, text.size(), w);
                        fclose(w);
                    }
                }
                remove(marker);
            }
        }
#endif
    }
}

extern void msCreate(pcstr name);

void CEngine::Initialize(GameModule* game, const RendererModules& modules)
{
    ZoneScoped;
#ifdef DEBUG
    msCreate("game");
#endif

    eQuit = Event.Handler_Attach("KERNEL:quit", this);

    Device.seqFrame.Add(this, REG_PRIORITY_HIGH + 1000);

    Device.seqFrame.Add(&g_sound_processor, REG_PRIORITY_NORMAL - 1000); // Place it after Level update
    Device.seqFrameMT.Add(&g_sound_renderer);

    External.CreateRendererList(modules);
    CheckAndSetupRenderer();

    External.Initialize(game);
    Sheduler.Initialize();
}

void CEngine::Destroy()
{
    ZoneScoped;

    Sheduler.Destroy();
    External.Destroy();
    Event._destroy();

    Event.Handler_Detach(eQuit, this);

    Device.seqFrameMT.Remove(&g_sound_processor);
    Device.seqFrame.Remove(&g_sound_processor);
    Device.seqFrame.Remove(this);
}

void CEngine::OnEvent(EVENT E, u64 P1, u64 P2)
{
    if (E == eQuit)
    {
        if (pInput != nullptr)
            pInput->GrabInput(false);

        SDL_Event quit = { SDL_QUIT };
        SDL_PushEvent(&quit);
    }
}

void CEngine::OnFrame()
{
    Event.OnFrame();
}
