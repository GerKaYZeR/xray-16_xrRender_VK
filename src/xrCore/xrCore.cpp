// xrCore.cpp : Defines the entry point for the DLL application.
//
#include "stdafx.h"
#pragma hdrstop

#if defined(XR_PLATFORM_WINDOWS)
#include <mmsystem.h>
#include <objbase.h>
#pragma comment(lib, "winmm.lib")
#elif defined(XR_PLATFORM_POSIX)
#include <sys/types.h>
#include <sys/stat.h>
#include <pwd.h>
#include <unistd.h>
#endif
#include "xrCore.h"
#include "xrCore/_std_extensions.h"
#include "Threading/TaskManager.hpp"
#include "Text/StringConversion.hpp"

#include <SDL.h>

#if __has_include(".GitInfo.hpp")
#include ".GitInfo.hpp"
#endif

#include "Compression/compression_ppmd_stream.h"
extern compression::ppmd::stream* trained_model;

XRCORE_API xrCore Core;

static u32 init_counter = 0;

#define DO_EXPAND(...) __VA_ARGS__##1
#define EXPAND(VAL) DO_EXPAND(VAL)

#ifdef CI
#if EXPAND(CI) == 1
#undef CI
#endif
#endif

#ifdef APPVEYOR
#if EXPAND(APPVEYOR) == 1
#undef APPVEYOR
#endif
#endif

#ifdef GITHUB_ACTIONS
#if EXPAND(GITHUB_ACTIONS) == 1
#undef GITHUB_ACTIONS
#endif
#endif

#ifndef GIT_INFO_CURRENT_COMMIT
#define GIT_INFO_CURRENT_COMMIT "unknown"
#endif

#ifndef GIT_INFO_CURRENT_BRANCH
#define GIT_INFO_CURRENT_BRANCH "unknown"
#endif

void SDLLogOutput(void* userdata, int category, SDL_LogPriority priority, const char* message);

const pcstr xrCore::buildDate = __DATE__;
const pcstr xrCore::buildCommit = GIT_INFO_CURRENT_COMMIT;
const pcstr xrCore::buildBranch = GIT_INFO_CURRENT_BRANCH;

#if defined(XR_PLATFORM_ANDROID)
// Символы, которых не должно быть в имени сохранения (valid_saved_game_name, команда start server(...)), заменяются пробелом,
// подряд идущие пробелы схлопываются. Имя устройства с скобками («S23 Ultra(Иван)») делало все сохранения игрока
// «invalid file name»: «Последнее сохранение» -- чёрный экран (бетатестер 10.11).
XRCORE_API void android_clean_save_name(pstr s)
{
    char* w = s;
    bool space = false;
    for (char* r = s; *r; ++r)
    {
        char c = *r;
        if (strchr(":*?\"<>|^()[]%", c))
            c = ' ';
        if (c == ' ')
        {
            if (space)
                continue;
            space = true;
        }
        else
            space = false;
        *w++ = c;
    }
    *w = 0;
    while (w > s && w[-1] == ' ')
        *--w = 0;
}
#endif

void SanitizeString(pcstr str)
{
    pstr mut_str = const_cast<pstr>(str);

    while (*mut_str != '\0')
    {
        if (static_cast<u8>(*mut_str) < 32)
        {
            *mut_str = '_';
        }
        else
        {
            switch (*mut_str)
            {
            case '\\':
            case '/':
            case ':':
            case '*':
            case '?':
            case '"':
            case '<':
            case '>':
            case '|':
            case ',':
            case '.':
                *mut_str = '_';
                break;
            default:
                break;
            }
        }
        ++mut_str;
    }
}

xrCore::xrCore()
    : ApplicationName{}, ApplicationPath{},
      WorkingPath{},
      UserName{}, CompName{},
      Params(nullptr), dwFrame(0),
      PluginMode(false)
{
    CalculateBuildId();
}

void xrCore::CalculateBuildId()
{
    const int startDay = 31;
    const int startMonth = 1;
    const int startYear = 1999;
    const char* monthId[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    const int daysInMonth[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    int days;
    int months = 0;
    int years;
    string16 month;
    string256 buffer;
    xr_strcpy(buffer, buildDate);
    sscanf(buffer, "%s %d %d", month, &days, &years);
    for (int i = 0; i < 12; i++)
    {
        if (xr_stricmp(monthId[i], month))
            continue;
        months = i;
        break;
    }
    buildId = (years - startYear) * 365 + days - startDay;
    for (int i = 0; i < months; i++)
        buildId += daysInMonth[i];
    for (int i = 0; i < startMonth - 1; i++)
        buildId -= daysInMonth[i];
}

void xrCore::PrintBuildInfo()
{
    Msg("%s %s build %d, %s (%s)", ApplicationName, XRAY_BUILD_CONFIGURATION, buildId, buildDate, XRAY_BUILD_CONFIGURATION2);

    pcstr name      = "Custom";
    pcstr buildUniqueId = nullptr;
    pcstr buildId   = nullptr;
    pcstr builder   = nullptr;
    pcstr commit    = GetBuildCommit();
    pcstr branch    = GetBuildBranch();

#if defined(CI)
#   if defined(APPVEYOR)
    name            = "AppVeyor";
    buildUniqueId   = APPVEYOR_BUILD_ID;
    buildId         = APPVEYOR_BUILD_VERSION;
    builder         = APPVEYOR_ACCOUNT_NAME;
#   elif defined(GITHUB_ACTIONS)
    name            = "GitHub Actions";
    buildUniqueId   = GITHUB_RUN_ID;
    buildId         = GITHUB_RUN_NUMBER;
    builder         = GITHUB_REPOSITORY;
#else
#   pragma TODO("PrintBuildInfo for other CIs")
    name            = "CI";
    builder         = "Unknown CI";
#   endif
#endif

    string512 buf;
    strconcat(buf, name, " build "); // "%s build "

    if (buildId)
    {
        strconcat(buf, buf, buildId, " "); // "id "
        if (buildUniqueId)
            strconcat(buf, buf, "(", buildUniqueId, ") "); // "(unique id) "
    }

    strconcat(buf, buf, "from commit[", commit, "]"); // "from commit[hash]"
    strconcat(buf, buf, " branch[", branch, "]"); // " branch[name]"

    if (builder)
        strconcat(buf, buf, " (built by ", builder, ")"); // " (built by builder)"

    Log(buf); // "%s build %s from commit[%s] branch[%s] (built by %s)"
}

void xrCore::Initialize(pcstr _ApplicationName, pcstr commandLine, bool init_fs, pcstr fs_fname, bool plugin)
{
    ZoneScoped;
    xr_strcpy(ApplicationName, _ApplicationName);
    PrintBuildInfo();

    if (0 == init_counter)
    {
#if defined(XR_ARCHITECTURE_X86) || defined(XR_ARCHITECTURE_X64)
        R_ASSERT2(CPU::HasSSE2, "Your CPU must support SSE2.");
#endif

        PluginMode = plugin;
        if (commandLine)
            Params = xr_strdup(commandLine);
        else
            Params = xr_strdup("");

#if defined(XR_PLATFORM_WINDOWS)
        timeBeginPeriod(1);
        CoInitializeEx(nullptr, COINIT_MULTITHREADED); // needed for OpenAL initialization

        string_path fn, dr, di;

        // application path
        GetModuleFileName(GetModuleHandle("xrCore"), fn, sizeof(fn));
        _splitpath(fn, dr, di, nullptr, nullptr);
        strconcat(sizeof(ApplicationPath), ApplicationPath, dr, di);
#elif defined(XR_PLATFORM_ANDROID)
        // On Android the resource root cannot be discovered from inside the
        // process. SDL_GetBasePath() returns null there, and the fallback,
        // SDL_GetPrefPath(), reaches the Java side through JNI -- which does
        // not merely fail without an attached JVM, it dereferences null and
        // takes the process down (SDL_AndroidGetInternalStoragePath ->
        // LocalReferenceHolder_Init).
        //
        // The path is therefore supplied from outside: by the Java wrapper for
        // the packaged application, or through XRAY_APP_PATH when running from
        // a shell, as the stage-4 console probe does. This also matches the
        // rule that the game's resources live outside the repository and are
        // located through configuration.
        if (pcstr appPathFromEnv = std::getenv("XRAY_APP_PATH");
            appPathFromEnv && appPathFromEnv[0] != '\0')
        {
            xr_strcpy(ApplicationPath, sizeof(ApplicationPath), appPathFromEnv);
        }
        else
        {
            // Nothing was handed in: fall back to the directory the executable
            // itself lives in, which is what a shell invocation expects.
            string_path exePath;
            const ssize_t length = ::readlink("/proc/self/exe", exePath, sizeof(exePath) - 1);
            if (length > 0)
            {
                exePath[length] = '\0';
                if (pstr lastSlash = strrchr(exePath, '/'))
                    lastSlash[1] = '\0';
                xr_strcpy(ApplicationPath, sizeof(ApplicationPath), exePath);
            }
            else
            {
                xr_strcpy(ApplicationPath, sizeof(ApplicationPath), "./");
            }
        }
#elif defined(XR_PLATFORM_POSIX)
        char* base_path = SDL_GetBasePath();
        if (!base_path)
        {
            if (strstr(Core.Params, "-shoc") || strstr(Core.Params, "-soc"))
                base_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Shadow of Chernobyl");
            else if (strstr(Core.Params, "-cs"))
                base_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Clear Sky");
            else
                base_path = SDL_GetPrefPath("GSC Game World", "S.T.A.L.K.E.R. - Call of Pripyat");
        }
        SDL_strlcpy(ApplicationPath, base_path, sizeof(ApplicationPath));
        SDL_free(base_path);
#else
#   error Select or add implementation for your platform
#endif

#ifdef _EDITOR
        // working path
        if (strstr(Params, "-wf"))
        {
            string_path c_name;
            sscanf(strstr(Core.Params, "-wf ") + 4, "%[^ ] ", c_name);
            SetCurrentDirectory(c_name);
        }
#endif

#if defined(XR_PLATFORM_WINDOWS)
        GetCurrentDirectory(sizeof(WorkingPath), WorkingPath);
#elif defined(XR_PLATFORM_POSIX)
        getcwd(WorkingPath, sizeof(WorkingPath));
#else
#   error Select or add implementation for your platform
#endif

#if defined(XR_PLATFORM_WINDOWS)
        // User/Comp Name
        DWORD sz_user = sizeof(UserName);
        GetUserName(UserName, &sz_user);

        DWORD sz_comp = sizeof(CompName);
        GetComputerName(CompName, &sz_comp);
#elif defined(XR_PLATFORM_POSIX)
        uid_t uid = geteuid();
        struct passwd *pw = getpwuid(uid);
        if (pw)
        {
            // NOTE: pw_gecos is optional in POSIX, and bionic always leaves it
            // null -- Android keeps no GECOS field at all. Passing it straight
            // to strncpy() faults there, so it has to be checked first.
            if (pw->pw_gecos && pw->pw_gecos[0] != '\0')
                strncpy(UserName, pw->pw_gecos, sizeof(UserName) - 1);
            else if (pw->pw_name)
                strncpy(UserName, pw->pw_name, sizeof(UserName) - 1);
        }
        else
            Msg("! Failed to get user name");

#if defined(XR_PLATFORM_ANDROID)
        // Имя устройства из настроек Android (MainActivity.deviceName) -- им
        // подписаны сохранения; системное имя пользователя приложения
        // («u0_a274») игроку ничего не говорит. Приходит в UTF-8, строки
        // игры -- windows-1251, поэтому кириллица остаётся кириллицей.
        if (const char* device = getenv("XR_DEVICE_NAME"); device && device[0])
        {
            const xr_string name = Utf8ToCp1251(device);
            if (!name.empty())
                xr_strcpy(UserName, name.c_str());
        }
#endif
        if (gethostname(CompName, sizeof(CompName)) == 0)
            CompName[sizeof(CompName) - 1] = '\0';
        else
            Msg("! Failed to get computer name");
#else
#   error Select or add implementation for your platform
#endif

#if defined(XR_PLATFORM_ANDROID)
        android_clean_save_name(UserName);
#endif
        SanitizeString(UserName);
        SanitizeString(CompName);

        auto is_usable_name = [](pcstr str)
        {
            if (!str || !str[0])
                return false;
            for (pcstr p = str; *p; ++p)
            {
                if (*p != '_')
                    return true;
            }
            return false;
        };

        if (!is_usable_name(UserName))
            xr_strcpy(UserName, sizeof(UserName), "Player");
        if (!is_usable_name(CompName))
            xr_strcpy(CompName, sizeof(CompName), "Computer");

#ifdef DEBUG
        Msg("UserName: %s", UserName);
        Msg("ComputerName: %s", CompName);
#endif

        Memory._initialize();

        SDL_LogSetOutputFunction(SDLLogOutput, nullptr);
        Msg("\ncommand line %s\n", Params);
#if defined(XR_PLATFORM_ANDROID)
        // Какой патч стоит: метка распакованных данных (.pack_id, её пишет PackInstaller). По шапке сборки
        // (дата, commit) версии не различить -- она у всех сборок одна.
        if (const char* app = getenv("XRAY_APP_PATH"); app && app[0])
        {
            string_path marker;
            strconcat(sizeof marker, marker, app, app[xr_strlen(app) - 1] == '/' ? "" : "/", ".pack_id");
            char id[128]{};
            if (FILE* f = fopen(marker, "rb"))
            {
                const size_t n = fread(id, 1, sizeof id - 1, f);
                fclose(f);
                id[n] = 0;
                for (char* c = id; *c; ++c)
                    if (*c == '\r' || *c == '\n')
                        *c = 0;
            }
            Msg("* Патч: %s", id[0] ? id : "нет (данные залиты вручную)");
        }
#endif
        _initialize_cpu();
        TaskScheduler = xr_make_unique<TaskManager>();
        TaskScheduler->SpawnThreads();
        // xrDebug::Initialize ();

        rtc_initialize();

        xr_FS = xr_make_unique<CLocatorAPI>();

        xr_EFS = xr_make_unique<EFS_Utils>();
        //. R_ASSERT (co_res==S_OK);
    }
    if (init_fs)
    {
        u32 flags = 0u;
        if (strstr(Params, "-build") != nullptr)
            flags |= CLocatorAPI::flBuildCopy;
        if (strstr(Params, "-ebuild") != nullptr)
            flags |= CLocatorAPI::flBuildCopy | CLocatorAPI::flEBuildCopy;
#ifdef DEBUG
        if (strstr(Params, "-cache"))
            flags |= CLocatorAPI::flCacheFiles;
        else
            flags &= ~CLocatorAPI::flCacheFiles;
#endif // DEBUG
#ifdef _EDITOR // for EDITORS - no cache
        flags &= ~CLocatorAPI::flCacheFiles;
#endif // _EDITOR

// TODO Add proper check for CMake Windows build
#if !defined(XR_PLATFORM_WINDOWS)
        if (xr_stricmp(ApplicationPath, CMAKE_INSTALL_FULL_DATAROOTDIR) != 0)
            flags |= CLocatorAPI::flScanAppRoot;
#endif

#ifndef _EDITOR
#ifndef ELocatorAPIH
        if (strstr(Params, "-file_activity") != nullptr)
            flags |= CLocatorAPI::flDumpFileActivity;
#endif
#endif
        FS._initialize(flags, nullptr, fs_fname);
        EFS._initialize();
    }
    init_counter++;
}

void xrCore::_destroy()
{
    --init_counter;
    if (0 == init_counter)
    {
        ZoneScoped;
        FS._destroy();
        EFS._destroy();
        xr_FS = nullptr;
        xr_EFS = nullptr;

        if (trained_model)
        {
            void* buffer = trained_model->buffer();
            xr_free(buffer);
            xr_delete(trained_model);
        }
        TaskScheduler = nullptr;
        xr_free(Params);
        Memory._destroy();
#ifdef XR_PLATFORM_WINDOWS
        CoUninitialize();
        timeEndPeriod(1);
#endif
    }
}

void SDLLogOutput(void* /*userdata*/, int category, SDL_LogPriority priority, const char* message)
{
    pcstr from;
    switch (category)
    {
    case SDL_LOG_CATEGORY_APPLICATION:  from = "application"; break;
    case SDL_LOG_CATEGORY_ERROR:        from = "error"; break;
    case SDL_LOG_CATEGORY_ASSERT:       from = "assert"; break;
    case SDL_LOG_CATEGORY_SYSTEM:       from = "system"; break;
    case SDL_LOG_CATEGORY_AUDIO:        from = "audio"; break;
    case SDL_LOG_CATEGORY_VIDEO:        from = "video"; break;
    case SDL_LOG_CATEGORY_RENDER:       from = "render"; break;
    case SDL_LOG_CATEGORY_INPUT:        from = "input"; break;
    case SDL_LOG_CATEGORY_TEST:         from = "test"; break;
    case SDL_LOG_CATEGORY_CUSTOM:       from = "custom"; break;
    default:                            from = "unknown"; break;
    }

    char mark;
    pcstr type;
    switch (priority)
    {
    case SDL_LOG_PRIORITY_VERBOSE:      mark = '%'; type = "verbose"; break;
    case SDL_LOG_PRIORITY_DEBUG:        mark = '#'; type = "debug"; break;
    case SDL_LOG_PRIORITY_INFO:         mark = '='; type = "info"; break;
    case SDL_LOG_PRIORITY_WARN:         mark = '~'; type = "warn"; break;
    case SDL_LOG_PRIORITY_ERROR:        mark = '!'; type = "error"; break;
    case SDL_LOG_PRIORITY_CRITICAL:     mark = '$'; type = "critical"; break;
    default:                            mark = ' '; type = "unknown"; break;
    }

    static constexpr pcstr format = "%c [sdl][%s][%s]: %s";

    // NOTE: the size has to come from the strings' lengths. sizeof() applied
    // to a pointer yields the pointer's own size -- 8 bytes -- so the buffer
    // used to be 33 bytes no matter how long the message was. Outside Windows
    // xr_sprintf() resolves to plain sprintf(), which ignores the limit, so
    // any SDL message longer than a few characters overflowed the stack. It
    // stayed latent until Android, where -fstack-protector turns it straight
    // into "stack corruption detected" during window creation.
    const size_t size = xr_strlen(format) + xr_strlen(from) + xr_strlen(type) + xr_strlen(message) + 1;
    pstr buf = (pstr)xr_alloca(size);

    xr_sprintf(buf, size, format, mark, from, type, message);
    Log(buf);
}
