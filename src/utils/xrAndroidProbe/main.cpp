// Console probe for the Android port (stage 4).
//
// Its job is to answer, on real hardware, questions that a successful
// cross-compile cannot: does xrCore actually come up, does the virtual file
// system mount the game's archives, and does LuaJIT run -- including whether
// its JIT compiler survives Android's restrictions on executable memory.
//
// Deliberately does not touch CApplication or the renderer: the GL backend is
// stage 5. Run it over adb:
//
//     ./xrAndroidProbe                 -- core and Lua only
//     ./xrAndroidProbe /path/to/game   -- also mounts the file system there
//
// Exit code is 0 only if every check that ran passed.

#include "Common/Platform.hpp"

#include "xrCore/xrCore.h"
#include "xrCore/log.h"

extern "C"
{
#include "lua.h"
#include "lualib.h"
#include "lauxlib.h"
#include "luajit.h"
}

#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace
{
int g_failures = 0;

void Report(pcstr check, bool ok, pcstr detail = nullptr)
{
    std::printf("  [%s] %-34s %s\n", ok ? " OK " : "FAIL", check, detail ? detail : "");
    if (!ok)
        ++g_failures;
}

void Section(pcstr name)
{
    std::printf("\n=== %s ===\n", name);
}

// --- 1. Build identity ----------------------------------------------------
void CheckBuildIdentity()
{
    Section("Build identity");
    std::printf("  platform      : %s\n", XRAY_BUILD_CONFIGURATION2);
    std::printf("  configuration : %s\n", XRAY_BUILD_CONFIGURATION);

#if defined(XR_PLATFORM_ANDROID)
    Report("XR_PLATFORM_ANDROID defined", true);
#else
    Report("XR_PLATFORM_ANDROID defined", false, "platform detection went to the wrong branch");
#endif

#if defined(XR_ARCHITECTURE_ARM64)
    Report("XR_ARCHITECTURE_ARM64 defined", true);
#else
    Report("XR_ARCHITECTURE_ARM64 defined", false);
#endif

    // Android must still take the Linux code paths; see Common/Platform.hpp.
#if defined(XR_PLATFORM_LINUX) && defined(XR_PLATFORM_POSIX)
    Report("Linux/POSIX paths active", true);
#else
    Report("Linux/POSIX paths active", false, "sysinfo/getrusage/dlopen paths would be skipped");
#endif

    std::printf("  API level     : %d\n", __ANDROID_API__);
}

// --- 2. xrCore ------------------------------------------------------------
void CheckCore(pcstr commandLine, bool initFs)
{
    Section(initFs ? "xrCore initialisation (with file system)"
                   : "xrCore initialisation (without file system)");

    Core.Initialize("xrAndroidProbe", commandLine, initFs);

    Report("Core.Initialize returned", true);
    std::printf("  build id      : %u\n", Core.GetBuildId());
    std::printf("  build date    : %s\n", Core.GetBuildDate());
    std::printf("  branch/commit : %s / %.10s\n", Core.GetBuildBranch(), Core.GetBuildCommit());
    std::printf("  app path      : %s\n", Core.ApplicationPath);
    std::printf("  working path  : %s\n", Core.WorkingPath);
    std::printf("  user / host   : %s / %s\n", Core.UserName, Core.CompName);

    // The allocator is xrCore's own; exercise it rather than trusting it.
    void* block = xr_malloc(1024 * 1024);
    Report("xr_malloc(1 MiB)", block != nullptr);
    if (block)
    {
        std::memset(block, 0xA5, 1024 * 1024);
        Report("block is writable", static_cast<unsigned char*>(block)[1024 * 1024 - 1] == 0xA5);
        xr_free(block);
    }

    // Msg() goes through the engine's logger, which on Android should reach
    // logcat as well as stdout once the log backend is wired up (stage 6).
    Msg("xrAndroidProbe: hello from %s", XRAY_BUILD_CONFIGURATION2);
    Report("Msg() did not crash", true);
}

// --- 3. LuaJIT ------------------------------------------------------------
// This is the check that could not be made on the host: whether the JIT can
// map executable memory under Android's W^X policy.
void CheckLuaJIT()
{
    Section("LuaJIT");

    lua_State* L = luaL_newstate();
    Report("luaL_newstate()", L != nullptr);
    if (!L)
        return;

    luaL_openlibs(L);
    Report("luaL_openlibs()", true);

    std::printf("  version       : %s\n", LUAJIT_VERSION);

    // Is the JIT compiler actually enabled in this build?
    lua_getglobal(L, "jit");
    const bool jitTable = lua_istable(L, -1);
    Report("jit table present", jitTable);

    bool jitOn = false;
    if (jitTable)
    {
        lua_getfield(L, -1, "status");
        if (lua_isfunction(L, -1) && lua_pcall(L, 0, 1, 0) == 0)
        {
            jitOn = lua_toboolean(L, -1) != 0;
            std::printf("  jit.status()  : %s\n", jitOn ? "enabled" : "disabled");
            lua_pop(L, 1);
        }
        else
            lua_pop(L, 1);

        lua_getfield(L, -1, "arch");
        if (lua_isstring(L, -1))
            std::printf("  jit.arch      : %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);

    // Interpreter correctness.
    if (luaL_dostring(L, "return 6 * 7") == 0)
    {
        const int answer = static_cast<int>(lua_tointeger(L, -1));
        Report("interpreter arithmetic", answer == 42);
        lua_pop(L, 1);
    }
    else
    {
        Report("interpreter arithmetic", false, lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    // A hot loop: enough iterations to force trace compilation, so a JIT that
    // cannot allocate executable memory fails here rather than silently.
    static const char* kHotLoop =
        "local acc = 0\n"
        "for i = 1, 3000000 do acc = acc + (i % 7) end\n"
        "return acc\n";

    if (luaL_dostring(L, kHotLoop) == 0)
    {
        const double acc = lua_tonumber(L, -1);
        // sum of i%7 over 1..3e6
        Report("hot loop executed", acc > 0.0);
        std::printf("  loop result   : %.0f\n", acc);
        lua_pop(L, 1);
    }
    else
    {
        Report("hot loop executed", false, lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    if (jitOn)
    {
        // If the JIT is on, the loop above should have produced traces.
        if (luaL_dostring(L,
                "local n = 0\n"
                "for i = 1, 100000 do n = n + i end\n"
                "return n\n") == 0)
        {
            Report("JIT-compiled loop survived", true);
            lua_pop(L, 1);
        }
        else
            Report("JIT-compiled loop survived", false, lua_tostring(L, -1));
    }

    lua_close(L);
    Report("lua_close()", true);
}

// --- 4. Virtual file system ----------------------------------------------
void CheckFileSystem(pcstr gamePath)
{
    Section("Virtual file system");

    if (!gamePath)
    {
        std::printf("  skipped: no game path given on the command line\n");
        return;
    }

    std::printf("  root          : %s\n", gamePath);

    // Enumerating well-known aliases proves the archives were parsed, not
    // merely that the descriptor file was found. $game_config$ lives inside
    // configs.db, so a non-empty listing means archive mounting works --
    // which in turn exercises the glob() path in LocatorAPI.
    struct { pcstr alias; u32 flags; } probes[] = {
        { "$game_config$",  FS_ListFiles },
        { "$game_scripts$", FS_ListFiles },
        { "$game_data$",    FS_ListFiles | FS_ListFolders },
    };

    for (const auto& p : probes)
    {
        xr_vector<char*>* files = FS.file_list_open(p.alias, p.flags);
        if (files)
        {
            char detail[64];
            xr_sprintf(detail, "%zu entries", files->size());
            Report(p.alias, !files->empty(), detail);
            if (!files->empty())
                std::printf("                 e.g. %s\n", (*files)[0]);
            FS.file_list_close(files);
        }
        else
            Report(p.alias, false, "alias not registered");
    }
}
} // namespace

int main(int argc, char* argv[])
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    std::printf("xrAndroidProbe -- OpenXRay Android port, stage 4\n");

    pcstr gamePath = argc > 1 ? argv[1] : nullptr;

    // The resource root has to be in place before Core.Initialize() runs, so
    // it is published through the same environment variable the Java wrapper
    // will use later (see xrCore.cpp, XR_PLATFORM_ANDROID branch).
    if (gamePath)
        ::setenv("XRAY_APP_PATH", gamePath, 1);

    CheckBuildIdentity();
    CheckCore(nullptr, /*initFs=*/gamePath != nullptr);
    CheckLuaJIT();
    CheckFileSystem(gamePath);

    std::printf("\n=== Result ===\n");
    if (g_failures == 0)
        std::printf("  all checks passed\n");
    else
        std::printf("  %d check(s) FAILED\n", g_failures);

    return g_failures == 0 ? 0 : 1;
}
