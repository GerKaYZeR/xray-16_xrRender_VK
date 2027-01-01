#pragma once

#include "xrCore/xr_types.h"
#include "xrCore/_flags.h"
#include "xrCore/client_id.h"
#include "xrCore/FTimer.h"

#ifdef XRAY_STATIC_BUILD
#   define XRNETSERVER_API
#else
#   ifdef XR_NETSERVER_EXPORTS
#      define XRNETSERVER_API XR_EXPORT
#   else
#      define XRNETSERVER_API XR_IMPORT
#   endif
#endif

// XXX: review and delete
//#include "xrCore/net_utils.h"
//#include <dplay/dplay8.h>
//#include "NET_Messages.h"

#include "NET_Compressor.h"

XRNETSERVER_API extern ClientID BroadcastCID;

XRNETSERVER_API extern Flags32 psNET_Flags;
#if defined(XR_NET_UDP) && !defined(XR_PLATFORM_ANDROID)
// Кооператив xrMPE собран только под Android (LocatorAPI.h); на ПК режима нет, и флаг всегда опущен.
extern XRNETSERVER_API bool g_xrmpe_mode;
#endif

#if defined(XR_NET_UDP)
// Сервер -- оригинальный ЧН 1.5.10 (exe GSC), а не OpenXRay: он шлёт настройку
// на 12 байт. Часть игровых сообщений у него в прежнем формате.
XRNETSERVER_API extern bool g_net_original_cs;
// The 1.5.10 mode is for Clear Sky only (set by CLevel from ClearSkyMode).
// In Call of Pripyat a server sending the 12-byte setup must not switch the
// client into parsing packets in the Clear Sky layout.
XRNETSERVER_API extern bool g_net_cs_compat_allowed;
XRNETSERVER_API extern int g_net_sv_dump; // консоль net_sv_dump: сырые пакеты сервера в журнал
#endif
XRNETSERVER_API extern int psNET_ClientUpdate;
XRNETSERVER_API extern int get_psNET_ClientUpdate();
XRNETSERVER_API extern int psNET_ClientPending;
XRNETSERVER_API extern char psNET_Name[];
XRNETSERVER_API extern int psNET_ServerUpdate;
XRNETSERVER_API extern int get_psNET_ServerUpdate();
XRNETSERVER_API extern int psNET_ServerPending;

XRNETSERVER_API extern bool psNET_direct_connect;

enum
{
    NETFLAG_MINIMIZEUPDATES = 1 << 0,
    NETFLAG_DBG_DUMPSIZE = 1 << 1,
    NETFLAG_LOG_SV_PACKETS = 1 << 2,
    NETFLAG_LOG_CL_PACKETS = 1 << 3,
};

IC u32 TimeGlobal(CTimer* timer) { return timer->GetElapsed_ms(); }
IC u32 TimerAsync(CTimer* timer) { return TimeGlobal(timer); }

#if defined(XR_PLATFORM_WINDOWS)
// DPlay
extern "C"
{
    typedef struct _DPN_CONNECTION_INFO DPN_CONNECTION_INFO;
}
#endif

class XRNETSERVER_API IClientStatistic
{
    struct ClientStatisticImpl* m_pimpl;

public:
    IClientStatistic();
    IClientStatistic(CTimer* timer);
    IClientStatistic(const IClientStatistic& rhs); // Required due to probable bug in CLevel::ProcessCompressedUpdate
    ~IClientStatistic();

#if defined(XR_PLATFORM_WINDOWS)
    void Update(DPN_CONNECTION_INFO& CI);
#elif defined(XR_NET_UDP)
    void Update(u32 rtt_ms, u32 retried, u32 dropped, u32 msgs_received, u32 msgs_sent);
#endif

    u32 getPing() const;
    u32 getBPS() const;
    u32 getPeakBPS() const;
    u32 getDroppedCount() const;
    u32 getRetriedCount() const;
    u32 getMPS_Receive() const;
    u32 getMPS_Send() const;
    u32 getReceivedPerSec() const;
    u32 getSendedPerSec() const;
    void Clear();
    //-----------------------------------------------------------------------
    u32 dwTimesBlocked;

    u32 dwBytesSended;
    u32 dwBytesSendedPerSec;

    u32 dwBytesReceived;
    u32 dwBytesReceivedPerSec;
};
