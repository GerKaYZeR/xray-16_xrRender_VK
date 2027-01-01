#include "stdafx.h"
#include "scene_module.h"

#include "xrEngine/x_ray.h"
#include "xrGame/xrGame.h"
#include "Include/xrRender/xrRender.h"

#if !defined(XR_PLATFORM_WINDOWS)
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <getopt.h>
#endif

#if defined(XR_PLATFORM_ANDROID)
// Renames main() to SDL_main(), which is the symbol SDLActivity looks up
// inside libmain.so after loading it. Without this the library would carry an
// ordinary main() that nothing ever calls.
#include <SDL_main.h>
#endif

// Always request high performance GPU
extern "C"
{
// https://docs.nvidia.com/gameworks/content/technologies/desktop/optimus.htm
XR_EXPORT u32 NvOptimusEnablement = 0x00000001; // NVIDIA Optimus

// https://gpuopen.com/amdpowerxpressrequesthighperformance/
XR_EXPORT u32 AmdPowerXpressRequestHighPerformance = 0x00000001; // PowerXpress or Hybrid Graphics
}

#if defined(XR_PLATFORM_ANDROID)
// Исключения «vector» (std::length_error / std::out_of_range) долетали до SDL_main без следа: «exception: vector», а где
// брошено -- неизвестно (ЗП, Redmi 13C, «Последнее сохранение», 26.10). Ссылка идёт с --wrap=__cxa_throw: перед броском
// таких исключений в xr_events.log пишется нативный стек. На ход программы не влияет, бросок пропускается дальше.
#include <typeinfo>
#include <stdexcept>
#include <new>
extern "C" void __real___cxa_throw(void* obj, std::type_info* tinfo, void (*dest)(void*));
extern "C" __attribute__((noreturn)) void __wrap___cxa_throw(void* obj, std::type_info* tinfo, void (*dest)(void*))
{
    static thread_local bool busy = false;
    if (!busy && (*tinfo == typeid(std::length_error) || *tinfo == typeid(std::out_of_range) ||
            *tinfo == typeid(std::bad_alloc) || *tinfo == typeid(std::logic_error)))
    {
        busy = true;
        Msg("! исключение %s: бросок отсюда", tinfo->name());
        xr_events_native_backtrace();
        busy = false;
    }
    __real___cxa_throw(obj, tinfo, dest);
    __builtin_unreachable();
}
#endif

RendererModules s_render_modules =
{
#ifdef XR_PLATFORM_WINDOWS
    xray::render::render_r4::GetRendererModule(),
#endif
    xray::render::render_gl::GetRendererModule(),
    xray::render::render_vk::GetRendererModule(),
    xray::render::render_vk_r1::GetRendererModule(),
};

struct tracy_raii
{
    ~tracy_raii()
    {
#ifdef TRACY_ENABLE
        tracy::GetProfiler().RequestShutdown();
        while (!tracy::GetProfiler().HasShutdownFinished())
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
#endif
    }
};

int entry_point(pcstr commandLine)
{
    tracy_raii raii;
    GameModule* game = &xrGame;
    if (strstr(commandLine, "-scene"))
        game = &sceneModule;
    else if (strstr(commandLine, "-nogame"))
        game = nullptr;

    CApplication app{ commandLine, game, s_render_modules };

    return app.Run();
}

#if defined(XR_PLATFORM_WINDOWS)
int StackoverflowFilter(const int exceptionCode)
{
    if (exceptionCode == EXCEPTION_STACK_OVERFLOW)
        return EXCEPTION_EXECUTE_HANDLER;
    return EXCEPTION_CONTINUE_SEARCH;
}

int APIENTRY WinMain(HINSTANCE inst, HINSTANCE prevInst, char* commandLine, int cmdShow)
{
    int result = 0;
    // BugTrap can't handle stack overflow exception, so handle it here
    __try
    {
        result = entry_point(commandLine);
    }
    __except (StackoverflowFilter(GetExceptionCode()))
    {
        _resetstkoflw();
        FATAL("stack overflow");
    }

    return result;
}
#else
int main(int argc, char *argv[])
{
    int result = EXIT_FAILURE;

#if defined(XR_PLATFORM_ANDROID)
    // The resource root cannot be discovered from inside the process on
    // Android (see the XR_PLATFORM_ANDROID branch in xrCore.cpp). The Activity
    // hands it over through SDLActivity.getArguments() as "-xrpath <dir>", and
    // it is republished here as an environment variable, which is where xrCore
    // looks for it. Doing this before entry_point() runs guarantees it is set
    // well ahead of Core.Initialize().
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (0 == xr_strcmp(argv[i], "-xrpath"))
        {
            ::setenv("XRAY_APP_PATH", argv[i + 1], 1);
            break;
        }
    }

    // The game is landscape only. SDL asks the Activity to set the requested
    // orientation itself once it knows the window size, and that call
    // overrides whatever the manifest asked for -- so the manifest alone does
    // not settle it. This hint is what SDL passes along, and it has to be in
    // place before the video subsystem starts.
    //
    // Both landscape directions are allowed: turning the tablet end for end is
    // still horizontal, and refusing it would only annoy. MainActivity pins
    // the same thing from the Java side, see setOrientationBis there.
    ::setenv("SDL_ORIENTATIONS", "LandscapeLeft LandscapeRight", 1);
#endif

    try
    {
        char* commandLine = nullptr;
        int i;
        if(argc > 1)
        {
            size_t sum = 1;
            for(i = 1; i < argc; ++i)
                sum += strlen(argv[i]) + 1;

            commandLine = (char*)xr_malloc(sum);
            ZeroMemory(commandLine, sum);

            for(i = 1; i < argc; ++i)
            {
                strcat(commandLine, argv[i]);
                strcat(commandLine, " ");
            }

            result = entry_point(commandLine);

            xr_free(commandLine);
        }
        else
            result = entry_point("");
    }
    catch (const std::overflow_error& e)
    {
        _resetstkoflw();
        FATAL_F("stack overflow: %s", e.what());
    }
    catch (const std::runtime_error& e)
    {
        FATAL_F("runtime error: %s", e.what());
    }
    catch (const std::exception& e)
    {
        FATAL_F("exception: %s", e.what());
    }
    catch (...)
    {
    // this executes if f() throws std::string or int or any other unrelated type
    }

    return result;
}
#endif
