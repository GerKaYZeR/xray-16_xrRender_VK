#pragma once
#pragma pack(push, 1)

#define DPNSEND_IMMEDIATELLY 0x0100

#if defined(XR_PLATFORM_ANDROID)
// Значения DPNSEND_* из dplay8.h: сетевой слой Android (dplay8/dp8.h) их понимает.
#define DPNSEND_NOCOMPLETE 0x0002
#define DPNSEND_GUARANTEED 0x0008
#define DPNSEND_NONSEQUENTIAL 0x0010
#define DPNSEND_PRIORITY_HIGH 0x0080
#endif

IC u32 net_flags(
    bool bReliable = false, bool bSequental = true, bool bHighPriority = false, bool bSendImmediatelly = false)
{
#if defined(XR_PLATFORM_WINDOWS) || defined(XR_PLATFORM_ANDROID)
    return (bReliable ? DPNSEND_GUARANTEED : DPNSEND_NOCOMPLETE) | (bSequental ? 0 : DPNSEND_NONSEQUENTIAL) |
        (bHighPriority ? DPNSEND_PRIORITY_HIGH : 0) | (bSendImmediatelly ? DPNSEND_IMMEDIATELLY : 0);
#else // XXX: multiplayer on other platforms...
    return 0;
#endif
}

// xrMPE (g_xrmpe_mode) использует свои сигнатуры системных сообщений (проверено по xrNetServer.dll мода).
#if defined(XR_PLATFORM_ANDROID)
XRCORE_API extern bool g_xrmpe_mode;
inline u32 net_sys_sign1() { return g_xrmpe_mode ? 0x15092018u : 0x12071980u; }
inline u32 net_sys_sign2() { return g_xrmpe_mode ? 0x18012020u : 0x26111975u; }
#else
inline u32 net_sys_sign1() { return 0x12071980u; }
inline u32 net_sys_sign2() { return 0x26111975u; }
#endif

struct MSYS_CONFIG
{
    u32 sign1; // 0x12071980;
    u32 sign2; // 0x26111975;
};

struct MSYS_PING
{
    u32 sign1; // 0x12071980;
    u32 sign2; // 0x26111975;
    u32 dwTime_ClientSend;
    u32 dwTime_Server;
    u32 dwTime_ClientReceive;
};

#pragma pack(pop)
