// Android platform layer.
//
// Android runs the Linux kernel and bionic, which implements virtually all of
// the POSIX surface the engine relies on. Rather than duplicating ~400 lines
// of Win32 shim, this file reuses PlatformLinux.inl and only patches the
// places where bionic actually diverges from glibc.
//
// Keep deviations below documented: each one should say *why* bionic needs it,
// so the list can be re-checked when the NDK API level is raised.
//
// On minimum API level: the build targets API 28 (Android 9). Several POSIX
// functions the engine relies on -- glob()/globfree() in xrCore's LocatorAPI
// among them -- are __INTRODUCED_IN(28) in bionic, so anything lower would
// mean reimplementing them here. Hardware able to run Clear Sky at all is far
// newer than Android 9, so raising the floor costs nothing in practice.

#include "Common/PlatformLinux.inl"

#include <android/log.h>

// --- bionic deviations ----------------------------------------------------

// Engine logging.
//
// xrCore's AddOne() pushes every Log()/Msg() line through OutputDebugString,
// which PlatformLinux.inl sends to std::cerr. On Android nothing reads a
// process's stdout or stderr, so the entire engine log would be invisible --
// and with it every diagnostic the port depends on. logcat is where Android
// debugging actually happens, so that is where it goes.
//
// AddOne calls this twice per line, once with the text and once with a bare
// "\n"; logcat adds its own line breaks, so the newline-only call is dropped
// rather than emitted as an empty entry.
inline void OutputDebugString(const char* str)
{
    if (!str || str[0] == '\0')
        return;
    if (str[0] == '\n' && str[1] == '\0')
        return;

    __android_log_write(ANDROID_LOG_INFO, "OpenXRay", str);
}

// Android applications have no meaningful home directory: getpwuid() returns
// an entry whose pw_dir is not writable. Callers that want a per-user writable
// location must go through SDL_GetPrefPath(), or -- for the game resources
// themselves -- through the path handed in from the Java side.
#define XR_ANDROID_NO_HOME_DIR 1

// bionic ships <execinfo.h>, but only declares backtrace() from API 33 on, so
// __has_include() alone is not proof the functions exist. StackTrace.cpp tests
// XR_ANDROID_HAS_EXECINFO in addition to the header check, and degrades to an
// empty stack trace when it is absent. Symbolising stacks on device would need
// libunwindstack; deferred until the engine actually runs (stage 4).
#if __ANDROID_API__ >= 33
#   define XR_ANDROID_HAS_EXECINFO 1
#endif
