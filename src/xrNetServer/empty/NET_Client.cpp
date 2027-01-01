#include "NET_Client.h"
#include "NET_Common.h"
#include "NET_Log.h"
#include "NET_Messages.h"
#include "NET_Server.h"
#include "stdafx.h"
#include "xrCore/Threading/Lock.hpp"

#include "xrGameSpy/xrGameSpy_MainDefs.h"

#if defined(XR_NET_UDP)
#include "../dplay8/dp8_xray.h"
#include "xrmpe_desc.h"
#if defined(XR_GNS)
#include "../dplay8/gns.h"
#endif
#include <unistd.h>

// Сообщения dp8 для IPureClient::net_Handler: зовутся из сетевого потока, как у DirectPlay.
enum : u32
{
    DP8_CL_RECEIVE = 1,
    DP8_CL_TERMINATE,
};

struct dp8_cl_message
{
    const void* data;
    u32 size;
    s32 hr;
};

struct IPureClient_dp8 : dp8::client_handler
{
    IPureClient* owner;
    explicit IPureClient_dp8(IPureClient* o) : owner(o) {}

    void dp_receive(const std::uint8_t* data, std::uint32_t size) override
    {
        dp8_cl_message m{ data, size, 0 };
        owner->net_Handler(DP8_CL_RECEIVE, &m);
    }
    void dp_terminate(dp8::hresult hr, const std::uint8_t* data, std::uint32_t size) override
    {
        dp8_cl_message m{ data, size, hr };
        owner->net_Handler(DP8_CL_TERMINATE, &m);
    }
};
#endif

static INetLog* pClNetLog = nullptr;

#ifdef CONFIG_PROFILE_LOCKS
INetQueue::INetQueue()
    : pcs(xr_new<Lock>(MUTEX_PROFILE_ID(INetQueue)))
#else
INetQueue::INetQueue()
    : pcs(xr_new<Lock>())
#endif
{
    unused.reserve(128);
    for (int i = 0; i < 16; i++)
        unused.push_back(xr_new<NET_Packet>());
}

INetQueue::~INetQueue()
{
    pcs->Enter();
    u32 it;
    for (it = 0; it < unused.size(); it++)
        xr_delete(unused[it]);
    for (it = 0; it < ready.size(); it++)
        xr_delete(ready[it]);
    pcs->Leave();
    xr_delete(pcs);
}

// Когда очередь в последний раз выделяла новый пакет (мс): пока выделяет -- идёт загрузка, пул нужен.
static u32 LastTimeCreate = 0;

NET_Packet* INetQueue::Create()
{
    NET_Packet* P = nullptr;

    if (unused.empty()) {
        ready.push_back(xr_new<NET_Packet>());
        P = ready.back();
        //---------------------------------------------
        LastTimeCreate = CPU::GetTicks();
        //---------------------------------------------
    } else {
        ready.push_back(unused.back());
        unused.pop_back();
        P = ready.back();
    }
    // pcs->Leave();
    return P;
}

NET_Packet* INetQueue::Create(const NET_Packet& _other)
{
    NET_Packet* P = nullptr;
    pcs->Enter();
    if (unused.empty()) {
        ready.push_back(xr_new<NET_Packet>());
        P = ready.back();
        //---------------------------------------------
        LastTimeCreate = CPU::GetTicks();
        //---------------------------------------------
    } else {
        ready.push_back(unused.back());
        unused.pop_back();
        P = ready.back();
    }
    CopyMemory(P, &_other, sizeof(NET_Packet));
    pcs->Leave();
    return P;
}

NET_Packet* INetQueue::Retreive()
{
    NET_Packet* P = nullptr;

    if (!ready.empty())
        P = ready.front();
    //---------------------------------------------
    else {
        // Пакет -- 16 КБ, а загрузка уровня раздувает очередь на тысячи пакетов (сотни МБ), и пул не
        // уменьшался никогда. Три секунды без новых пакетов -- возвращаем память сотнями.
        const u32 idle_since = CPU::GetTicks() - 3000;
        for (u32 n = 0; n < 512 && unused.size() > 64 && LastTimeCreate < idle_since; ++n)
        {
            xr_delete(unused.back());
            unused.pop_back();
        }
    }

    return P;
}

void INetQueue::Release()
{
    VERIFY(!ready.empty());
    //---------------------------------------------
    // Пакет, прошедший очередь, возвращается в пул (или освобождается, если пул уже большой и новые пакеты
    // давно не нужны). Раньше он не возвращался никуда: каждое событие теряло 16 КБ.
    NET_Packet* done = ready.front();
    ready.pop_front();
    done->B.count = 0;
    if (unused.size() > 64 && LastTimeCreate < CPU::GetTicks() - 3000)
        xr_delete(done);
    else
        unused.push_back(done);
}

void INetQueue::LockQ()
{
    pcs->Enter();
}

void INetQueue::UnlockQ()
{
    pcs->Leave();
}

const u32 syncQueueSize = 512;
#if defined(XR_NET_UDP)
// Синхронизация времени по интернету (не по локальной сети): 256 замеров при
// задержке 40 мс и потерях шли минутами -- игрок висел на «Проверка ключа».
const int syncSamples = 64;
#else
//const int syncSamples = 256;
#endif

class XRNETSERVER_API syncQueue {
    u32 table[syncQueueSize];
    u32 write;
    u32 count;

public:
    syncQueue() { clear(); }

    void push(u32 value)
    {
        table[write++] = value;
        if (write == syncQueueSize)
            write = 0;

        if (count <= syncQueueSize)
            count++;
    }

    u32* begin() { return table; }
    u32* end() { return table + count; }
    u32 size() const { return count; }

    void clear()
    {
        write = 0;
        count = 0;
    }
} net_DeltaArray;

//-------
XRNETSERVER_API Flags32 psNET_Flags = { 0 };
XRNETSERVER_API int psNET_ClientUpdate = 30; // FPS
XRNETSERVER_API int psNET_ClientPending = 2;
XRNETSERVER_API char psNET_Name[32] = "Player";
XRNETSERVER_API bool psNET_direct_connect = false;
#if defined(XR_NET_UDP)
XRNETSERVER_API bool g_net_original_cs = false;
XRNETSERVER_API bool g_net_cs_compat_allowed = false;
#endif

/****************************************************************************
 *
 * DirectPlay8 Service Provider GUIDs
 *
 ****************************************************************************/

static HRESULT WINAPI Handler(PVOID pvUserContext,
    DWORD dwMessageType,
    PVOID pMessage)
{
    IPureClient* C = (IPureClient*)pvUserContext;
    return C->net_Handler(dwMessageType, pMessage);
}

//------------------------------------------------------------------------------

void IPureClient::_SendTo_LL(const void* data,
    u32 size,
    u32 flags,
    u32 timeout)
{
    IPureClient::SendTo_LL(const_cast<void*>(data), size, flags, timeout);
}

//------------------------------------------------------------------------------

void IPureClient::_Recieve(const void* data, u32 data_size, u32 /*param*/)
{
    MSYS_PING* cfg = (MSYS_PING*)data;
    net_Statistic.dwBytesReceived += data_size;

    if ((data_size >= 2 * sizeof(u32)) && (cfg->sign1 == net_sys_sign1()) && (cfg->sign2 == net_sys_sign2())) {
        // Internal system message
        // Оригинальный сервер ЧН 1.5.10 отвечает на пинг сообщением на 32786
        // байт: первые 20 -- тот же MSYS_PING, дальше довесок.
        if (data_size == sizeof(MSYS_PING)
#if defined(XR_NET_UDP)
            || data_size > sizeof(MSYS_PING) + sizeof(u32)
#endif
        ) {
            // It is reverted(server) ping
            u32 time = TimerAsync(device_timer);
#if defined(XR_NET_UDP)
            if (data_size > sizeof(MSYS_PING))
            {
                // Длинное сообщение от оригинального сервера ЧН -- его собственный
                // пинг, не ответ на наш: отвечаем эхом, как сервер X-Ray клиенту.
                MSYS_PING echo;
                std::memcpy(&echo, data, sizeof(echo));
                echo.dwTime_ClientReceive = time;
                if (NET)
                    NET->send(&echo, sizeof(echo), net_flags(false, false, true));
                return;
            }
#endif

            u32 ping = time - (cfg->dwTime_ClientSend);
            u32 delta = cfg->dwTime_Server + ping / 2 - time;
#if defined(XR_NET_UDP)
            {
                static u32 ping_logged = 0;
                if (ping_logged < 40 || ping_logged % 50 == 0)
                    Msg("~ сеть: пинг до сервера %u мс, поправка времени %d", ping, int(delta));
                ++ping_logged;
            }
#endif

            net_DeltaArray.push(delta);
            Sync_Average();
            return;
        }

        // Оригинальный ЧН 1.5.10 шлёт настройку на 4 байта длиннее (12 байт).
#if defined(XR_NET_UDP)
        const bool cs_setup = g_net_cs_compat_allowed && data_size == sizeof(MSYS_CONFIG) + sizeof(u32);
#else
        constexpr bool cs_setup = false;
#endif
        if (data_size == sizeof(MSYS_CONFIG) || cs_setup) {
#if defined(XR_NET_UDP)
            g_net_original_cs = cs_setup;
            if (g_net_original_cs)
                Msg("* Сеть: сервер -- оригинальный Clear Sky 1.5.10");
#endif
            net_Connected = EnmConnectionCompleted;
            return;
        }
#if defined(XR_NET_UDP)
        {
            string512 hex{};
            const u8* bytes = static_cast<const u8*>(data);
            for (u32 i = 0; i < data_size && i < 64; ++i)
                xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", bytes[i]);
            Msg("! Unknown system message: %u байт: %s", data_size, hex);
        }
        // Служебное сообщение, которого клиент не знает (у оригинального ЧН
        // 1.5.10 такие есть): игре его отдавать нельзя -- разбор мусора ронял игру.
        return;
#else
        Msg("! Unknown system message");
#endif
    }
#if defined(XR_NET_UDP)
    if (net_Connected != EnmConnectionCompleted)
    {
        // Сообщение до завершения соединения отбрасывается -- в журнал, чтобы
        // было видно, что шлёт чужой сервер (оригинальный ЧН).
        string256 hex{};
        const u8* bytes = static_cast<const u8*>(data);
        for (u32 i = 0; i < data_size && i < 48; ++i)
            xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", bytes[i]);
        Msg("! Сообщение до соединения отброшено: %u байт: %s", data_size, hex);
    }
#endif
    if (net_Connected == EnmConnectionCompleted) {
        // one of the messages - decompress it

        if (psNET_Flags.test(NETFLAG_LOG_CL_PACKETS)) {
            if (!pClNetLog)
                pClNetLog = xr_new<INetLog>("logs//net_cl_log.log", timeServer());

            if (pClNetLog)
                pClNetLog->LogData(timeServer(), const_cast<void*>(data), data_size,
                    true);
        }

        OnMessage(const_cast<void*>(data), data_size);
    }
}

//==============================================================================
#ifdef CONFIG_PROFILE_LOCKS
IPureClient::IPureClient(CTimer* timer)
    : net_Statistic(timer)
    , net_csEnumeration(
          xr_new<Lock>(MUTEX_PROFILE_ID(IPureClient::net_csEnumeration)))
#else
IPureClient::IPureClient(CTimer* timer)
    : net_Statistic(timer)
    , net_csEnumeration(xr_new<Lock>())
#endif
{
    device_timer = timer;
    net_TimeDelta_User = 0;
    net_Time_LastUpdate = 0;
    net_TimeDelta = 0;
    net_TimeDelta_Calculated = 0;

    pClNetLog = nullptr; // new INetLog("logs//net_cl_log.log", timeServer());
}

IPureClient::~IPureClient()
{
#if defined(XR_NET_UDP)
    dp8_close();
#endif
    xr_delete(pClNetLog);
    pClNetLog = nullptr;
    psNET_direct_connect = false;
    xr_delete(net_csEnumeration);
}

bool IPureClient::Connect(pcstr options)
{
    R_ASSERT(options);
    net_Disconnected = false;
#if defined(XR_NET_UDP)
    // Режим совместимости с оригинальным ЧН включает только настройка от
    // такого сервера. Одиночная игра подключается напрямую и настройки не
    // получает: без сброса режим переживал сетевую игру -- сдвигал номера
    // событий и коды действий в одиночной, и там переставали меняться оружие,
    // садиться в машину и брать оружие NPC.
    g_net_original_cs = false;
#endif

    if (!psNET_direct_connect) {
        string256 server_name = "";
        // xr_strcpy(server_name,options);
        if (strchr(options, '/'))
            strncpy_s(server_name, options, strchr(options, '/') - options);
        if (strchr(server_name, '/'))
            *strchr(server_name, '/') = 0;

        string64 password_str = "";
        if (strstr(options, "psw=")) {
            const char* PSW = strstr(options, "psw=") + 4;
            if (strchr(PSW, '/'))
                strncpy_s(password_str, PSW, strchr(PSW, '/') - PSW);
            else
                xr_strcpy(password_str, PSW);
        }

        string64 user_name_str = "";
        if (strstr(options, "name=")) {
            const char* NM = strstr(options, "name=") + 5;
            if (strchr(NM, '/'))
                strncpy_s(user_name_str, NM, strchr(NM, '/') - NM);
            else
                xr_strcpy(user_name_str, NM);
        }

        string64 user_pass = "";
        if (strstr(options, "pass=")) {
            const char* UP = strstr(options, "pass=") + 5;
            if (strchr(UP, '/'))
                strncpy_s(user_pass, UP, strchr(UP, '/') - UP);
            else
                xr_strcpy(user_pass, UP);
        }

        int psSV_Port = START_PORT_LAN_SV;
        if (strstr(options, "port=")) {
            string64 portstr;
            xr_strcpy(portstr, strstr(options, "port=") + 5);
            if (strchr(portstr, '/'))
                *strchr(portstr, '/') = 0;
            psSV_Port = atol(portstr);
            clamp(psSV_Port, int(START_PORT), int(END_PORT));
        }

        bool bPortWasSet = false;
        int psCL_Port = START_PORT_LAN_CL;
        if (strstr(options, "portcl=")) {
            string64 portstr;
            xr_strcpy(portstr, strstr(options, "portcl=") + 7);
            if (strchr(portstr, '/'))
                *strchr(portstr, '/') = 0;
            psCL_Port = atol(portstr);
            clamp(psCL_Port, int(START_PORT), int(END_PORT));
            bPortWasSet = true;
        }
        // Msg("* Client connect on port %d\n", psNET_Port);

        //
        net_Connected = EnmConnectionWait;
        net_Syncronised = false;
        net_Disconnected = false;

        //---------------------------

        bool bSimulator = false;
        if (strstr(Core.Params, "-netsim"))
            bSimulator = true;

        // Setup client info
        /*xr_strcpy( tmp, server_name );
    xr_strcat( tmp, "/name=" );
    xr_strcat( tmp, user_name_str );
    xr_strcat( tmp, "/" );*/

#if defined(XR_NET_UDP)
        if (!dp8_connect(server_name, password_str, user_name_str, user_pass, psSV_Port, psCL_Port, bPortWasSet))
            return false;
#else
        if (xr_stricmp(server_name, "localhost") == 0) {

            u32 c_port = u32(psCL_Port);
            HRESULT res = S_FALSE;
            while (res != S_OK) {
                if (res != S_OK) {
                    //			xr_string res =
                    // xrDebug::ErrorToString(HostSuccess);

                    if (bPortWasSet) {
                        Msg("! IPureClient : port %d is BUSY!", c_port);
                        return false;
                    }
                    Msg("! IPureClient : port %d is BUSY!", c_port);

                    c_port++;
                    if (c_port > END_PORT_LAN) {
                        return false;
                    }
                } else {
                    Msg("- IPureClient : created on port %d!", c_port);
                }
            }

            //		R_CHK(res);
            if (res != S_OK)
                return false;

            // Create ONE node
            HOST_NODE NODE;

            // Retreive session name
            char desc[4096];
            ZeroMemory(desc, sizeof(desc));
            net_Hosts.push_back(NODE);
        } else {
            string64 EnumData;
            EnumData[0] = 0;
            xr_strcat(EnumData, "ToConnect");
            // We now have the host address so lets enum
            u32 c_port = psCL_Port;
            HRESULT res = S_FALSE;
            while (res != S_OK && c_port <= END_PORT) {

                if (res != S_OK) {
                    // xr_string res = xrDebug::ErrorToString(HostSuccess);

                    c_port++;
                } else
                    Msg("- IPureClient : created on port %d!", c_port);
            }

            // ****** Connection
            if (net_Hosts.empty()) {
                OnInvalidHost();
                return false;
            }

            //WCHAR SessionPasswordUNICODE[4096];
            //if (xr_strlen(password_str)) {
            //}

            net_csEnumeration->Enter();
            // real connect
            for (u32 I = 0; I < net_Hosts.size(); I++)
                Msg("* HOST #%d: %s\n", I + 1, net_Hosts[I].dpSessionName.c_str());

            if (res != S_OK)
                return false;
        }
#endif

        // Caps
        /*
    GUID			sp_guid;
    DPN_SP_CAPS		sp_caps;

    net_Address_device->GetSP(&sp_guid);
    ZeroMemory		(&sp_caps,sizeof(sp_caps));
    sp_caps.dwSize	= sizeof(sp_caps);
    R_CHK			(NET->GetSPCaps(&sp_guid,&sp_caps,0));
    sp_caps.dwSystemBufferSize	= 0;
    R_CHK			(NET->SetSPCaps(&sp_guid,&sp_caps,0));
    R_CHK			(NET->GetSPCaps(&sp_guid,&sp_caps,0));
    */
    } // psNET_direct_connect
    // Sync
    net_TimeDelta = 0;
    return true;
}

void IPureClient::Disconnect()
{
#if defined(XR_NET_UDP)
    dp8_close();
    g_net_original_cs = false; // см. Connect
#endif
    // Clean up Host _list_
    net_csEnumeration->Enter();

    // XXX: Were we supposed to do something here? Because this code currently does absolutely nothing
    #if 0
    for (u32 i = 0; i < net_Hosts.size(); i++) {
        HOST_NODE& N = net_Hosts[i];
    }
    #endif

    net_Hosts.clear();
    net_csEnumeration->Leave();

    net_Connected = EnmConnectionWait;
    net_Syncronised = false;
}

HRESULT IPureClient::net_Handler(u32 dwMessageType, PVOID pMessage)
{
    // HRESULT     hr = S_OK;
#if defined(XR_NET_UDP)
    const auto* m = static_cast<const dp8_cl_message*>(pMessage);
    switch (dwMessageType)
    {
    case DP8_CL_RECEIVE: RecievePacket(m->data, m->size); break;
    case DP8_CL_TERMINATE:
    {
        net_Disconnected = true;
        if (m->size)
        {
            // Причина от сервера -- строка с нулём (IPureServer::DisconnectClient).
            const xr_string reason(static_cast<pcstr>(m->data), strnlen(static_cast<pcstr>(m->data), m->size));
            OnSessionTerminate(reason.c_str());
        }
        else
        {
            Msg("- Session terminated : 0x%08x", u32(m->hr));
            // Без причины от сервера игрок оказывался в меню молча.
            if (m->hr == dp8::ERR_CONNECTIONLOST)
                OnSessionTerminate("@ui_st_net_fail_lost");
            else if (m->hr == dp8::ERR_HOSTTERMINATEDSESSION)
                OnSessionTerminate("@ui_st_net_fail_closed");
        }
        break;
    }
    }
#endif
    return S_OK;
}

#if defined(XR_NET_UDP)
#if defined(XR_NET_UDP)
XRNETSERVER_API char g_xrmpe_server_addon[128] = "";
#endif
bool IPureClient::dp8_connect(pcstr server_name, pcstr password, pcstr user_name, pcstr user_pass, int sv_port,
    int cl_port, bool cl_port_set)
{
    if (g_xrmpe_mode)
        return gns_connect(server_name, password, user_name, user_pass, sv_port);
    dp8_close();
    NET = xr_new<dp8::client>();
    net_bridge = xr_new<IPureClient_dp8>(this);

    // Свой порт; занят -- следующий, как у DirectPlay-версии.
    u32 c_port = u32(cl_port);
    while (NET->bind(u16(c_port)) != dp8::OK)
    {
        Msg("! IPureClient : port %d is BUSY!", c_port);
        if (cl_port_set || ++c_port > END_PORT_LAN)
            return false;
    }
    Msg("- IPureClient : created on port %d!", c_port);

    const bool local = xr_stricmp(server_name, "localhost") == 0;
    dp8::address server;
    if (!dp8::resolve(local ? "127.0.0.1" : server_name, u16(sv_port), server))
    {
        OnInvalidHost();
        return false;
    }

    dp8::app_desc wanted;
    std::memcpy(wanted.application.data, NET_GUID_BYTES, 16);
    wanted.password = dp8_widen(password);

    if (!local)
    {
        // Сначала поиск по адресу: к ответившей сессии и подключаемся.
        const char enum_data[] = "ToConnect";
        std::vector<dp8::enum_result> hosts;
        NET->enum_hosts(server, wanted.application, enum_data, sizeof(enum_data), 10, 1000, hosts);
        net_csEnumeration->Enter();
        for (const dp8::enum_result& h : hosts)
        {
            if (h.desc.app_reserved.size() == sizeof(m_game_description))
                std::memcpy(&m_game_description, h.desc.app_reserved.data(), sizeof(m_game_description));
            HOST_NODE node;
            node.dpSessionName = dp8_narrow(h.desc.session_name).c_str();
            node.dp_ip = h.from.ip;
            node.dp_port = h.from.port;
            std::memcpy(node.dp_instance, h.desc.instance.data, 16);
            net_Hosts.push_back(std::move(node));
        }
        for (u32 I = 0; I < net_Hosts.size(); I++)
            Msg("* HOST #%d: %s\n", I + 1, net_Hosts[I].dpSessionName.c_str());
        const bool none = net_Hosts.empty();
        if (!none)
        {
            server.ip = net_Hosts.front().dp_ip;
            server.port = net_Hosts.front().dp_port;
            std::memcpy(wanted.instance.data, net_Hosts.front().dp_instance, 16);
        }
        net_csEnumeration->Leave();
        if (none)
        {
            OnInvalidHost();
            return false;
        }
    }

    SClientConnectData cl_data;
    cl_data.process_id = u32(getpid());
    xr_strcpy(cl_data.name, user_name);
    xr_strcpy(cl_data.pass, user_pass);

    dp8::app_desc session;
    std::string reply;
    const dp8::hresult res = NET->connect(
        server, wanted, dp8_widen(user_name), &cl_data, sizeof(cl_data), net_bridge, session, reply);
    if (!reply.empty())
        Msg("Connection result : %s", reply.c_str());
    switch (res)
    {
    case dp8::ERR_INVALIDPASSWORD: OnInvalidPassword(); break;
    case dp8::ERR_SESSIONFULL: OnSessionFull(); break;
    case dp8::ERR_CANTCREATEPLAYER: Msg("! Error: Can\'t create player"); break;
    default: break;
    }
    if (res != dp8::OK)
    {
        Msg("! IPureClient : connection to %s failed (0x%08x)", server.to_string().c_str(), u32(res));
        return false;
    }

    if (local)
    {
        if (session.app_reserved.size() != sizeof(m_game_description))
        {
            OnInvalidHost();
            return false;
        }
        std::memcpy(&m_game_description, session.app_reserved.data(), sizeof(m_game_description));
        HOST_NODE node;
        node.dpSessionName = dp8_narrow(session.session_name).c_str();
        node.dp_ip = server.ip;
        node.dp_port = server.port;
        std::memcpy(node.dp_instance, session.instance.data, 16);
        net_csEnumeration->Enter();
        net_Hosts.push_back(std::move(node));
        net_csEnumeration->Leave();
    }
    return true;
}

bool IPureClient::gns_connect(
    pcstr server_name, pcstr password, pcstr user_name, [[maybe_unused]] pcstr user_pass, int sv_port)
{
#if defined(XR_GNS)
    dp8_close();
    auto* gc = xr_new<gns::client>();
    NET = gc;
    net_bridge = xr_new<IPureClient_dp8>(this);
    gc->set_identity(user_name, nullptr, u32(getpid()));

    const bool local = xr_stricmp(server_name, "localhost") == 0;
    dp8::address server;
    if (!dp8::resolve(local ? "127.0.0.1" : server_name, u16(sv_port), server))
    {
        OnInvalidHost();
        return false;
    }
    dp8::app_desc wanted;
    wanted.password = dp8_widen(password);
    dp8::app_desc session;
    std::string reply;
    const dp8::hresult res = NET->connect(server, wanted, dp8_widen(user_name), nullptr, 0, net_bridge, session, reply);
    if (!reply.empty())
        Msg("Connection result : %s", reply.c_str());
    switch (res)
    {
    case dp8::ERR_INVALIDPASSWORD: OnInvalidPassword(); break;
    case dp8::ERR_SESSIONFULL: OnSessionFull(); break;
    default: break;
    }
    if (res != dp8::OK)
    {
        Msg("! IPureClient : connection to %s failed (0x%08x)", server.to_string().c_str(), u32(res));
        return false;
    }
    if (session.app_reserved.size() != xrmpe::DESC_SIZE)
    {
        OnInvalidHost();
        return false;
    }
    string128 addon;
    xrmpe::decode(session.app_reserved.data(), m_game_description, addon);
    Msg("--- Received map name from server: %s", m_game_description.map_name);
#if defined(XR_NET_UDP)
    xr_strcpy(g_xrmpe_server_addon, addon);
#endif
    if (addon[0])
        Msg("--- Received addon name from server: %s", addon);
    HOST_NODE node;
    node.dpSessionName = "xrMPE";
    node.dp_ip = server.ip;
    node.dp_port = server.port;
    net_csEnumeration->Enter();
    net_Hosts.push_back(std::move(node));
    net_csEnumeration->Leave();
    return true;
#else
    Msg("! xrMPE: сборка без GameNetworkingSockets");
    return false;
#endif
}

void IPureClient::dp8_close()
{
    if (NET)
    {
        NET->close(); // сетевой поток остановлен: обработчик больше не зовётся
        xr_delete(NET);
    }
    xr_delete(net_bridge);
}
#endif

void IPureClient::OnMessage(void* data, u32 size)
{
    // One of the messages - decompress it
    net_Queue.LockQ();
    NET_Packet* P = net_Queue.Create();

    P->construct(data, size);
    P->timeReceive = timeServer_Async(); // TimerAsync(device_timer);

    u16 m_type;
    P->r_begin(m_type);
#if defined(XR_NET_UDP)
    {
        extern XRNETSERVER_API int g_net_sv_dump;
        static u32 s_cl_dump_count = 0;
        bool want = P->B.count > 2;
        if (want && g_xrmpe_server_addon[0] && m_type != 1)
            want = false;
        if (want && g_xrmpe_server_addon[0] && m_type == 1)
        {
            // спавны мира не нужны: только игроки и их предметы (mp_*)
            want = P->B.count > 6 && P->B.data[2] == 'm' && P->B.data[3] == 'p' && P->B.data[4] == '_';
        }
        if ((g_net_sv_dump || g_xrmpe_server_addon[0]) && want && ++s_cl_dump_count <= 3000)
        {
            Msg("~ клиент получил тип %u, %u байт", u32(m_type), u32(P->B.count));
            for (u32 off = 0; off < P->B.count && off < 960; off += 48)
            {
                string256 hex{};
                for (u32 i = off; i < P->B.count && i < off + 48; ++i)
                    xr_sprintf(hex + (i - off) * 3, sizeof(hex) - (i - off) * 3, "%02x ", P->B.data[i]);
                Msg("~   +%u: %s", off, hex);
            }
        }
    }
#endif
    net_Queue.UnlockQ();
}

void IPureClient::timeServer_Correct(u32 sv_time, u32 cl_time)
{
    u32 ping = net_Statistic.getPing();
    u32 delta = sv_time + ping / 2 - cl_time;
    net_DeltaArray.push(delta);
    Sync_Average();
}

void IPureClient::SendTo_LL(void* data, u32 size, u32 dwFlags, u32 dwTimeout)
{
    if (net_Disconnected)
        return;

    if (psNET_Flags.test(NETFLAG_LOG_CL_PACKETS)) {
        if (!pClNetLog)
            pClNetLog = xr_new<INetLog>("logs" DELIMITER "net_cl_log.log", timeServer());
        if (pClNetLog)
            pClNetLog->LogData(timeServer(), data, size);
    }

    net_Statistic.dwBytesSended += size;

#if defined(XR_NET_UDP)
    if (NET)
    {
        const dp8::hresult hr = NET->send(data, size, dwFlags);
        if (hr != dp8::OK && hr != dp8::ERR_CONNECTIONLOST)
            Msg("! ERROR: Failed to send net-packet, reason: 0x%08x", u32(hr));
    }
#endif

    // verify

    //	Msg("- Client::SendTo_LL [%d]", size);
}

void IPureClient::Send(NET_Packet& packet, u32 dwFlags, u32 dwTimeout)
{
    SendPacket(packet.B.data, packet.B.count, dwFlags, dwTimeout);
}

void IPureClient::Flush_Send_Buffer()
{
    FlushSendBuffer(0);
}

bool IPureClient::net_HasBandwidth()
{
    u32 dwTime = TimeGlobal(device_timer);
    u32 dwInterval = 0;
    if (net_Disconnected)
        return false;

    if (psNET_ClientUpdate != 0)
        dwInterval = 1000 / psNET_ClientUpdate;
    if (psNET_Flags.test(NETFLAG_MINIMIZEUPDATES))
        dwInterval = 1000; // approx 3 times per second

    if (psNET_direct_connect) {
        if (0 != psNET_ClientUpdate && (dwTime - net_Time_LastUpdate) > dwInterval) {
            net_Time_LastUpdate = dwTime;
            return true;
        }
        return false;
    }
    if (0 != psNET_ClientUpdate && (dwTime - net_Time_LastUpdate) > dwInterval) {
        // check queue for "empty" state
        u32 dwPending = 0;
#if defined(XR_NET_UDP)
        if (NET)
            dwPending = NET->send_queue();
#endif

        if (dwPending > u32(psNET_ClientPending)) {
            net_Statistic.dwTimesBlocked++;
            return false;
        }

        UpdateStatistic();

        // ok
        net_Time_LastUpdate = dwTime;
        return true;
    }
    return false;
}

void IPureClient::UpdateStatistic()
{
    // Query network statistic for this client
#if defined(XR_NET_UDP)
    dp8::link_stats s;
    if (NET && NET->stats(s))
    {
        net_Statistic.Update(s.rtt_ms, s.retried, s.dropped, s.msgs_received, s.msgs_sent);
        static u32 last_log = 0;
        const u32 now = TimerAsync(device_timer);
        if (now - last_log > 3000)
        {
            last_log = now;
            Msg("~ сеть: транспорт rtt=%u мс, повторов=%u, принято=%u сообщ. (%u Б), отправлено=%u (%u Б) | next_recv=%u next_send=%u в полёте=%u в очереди=%u принятых за дырой=%u последний приём %u мс назад",
                s.rtt_ms, s.retried, s.msgs_received, s.bytes_received, s.msgs_sent, s.bytes_sent, s.next_recv,
                s.next_send, s.inflight, s.waiting, s.holes_ahead, s.last_recv_age_ms);
        }
    }
#endif
}

void IPureClient::Sync_Thread()
{
    //***** Ping server
#if defined(XR_NET_UDP)
    // Как у DirectPlay-версии: пинги по одному, пока не наберётся выборка.
    MSYS_PING clPing;
    net_DeltaArray.clear();
    u32 sync_last_rtt = 1000;
    while (NET && !net_Disconnected && !net_Syncronised)
    {
        while (NET && !net_Disconnected && NET->send_queue())
            Sleep(1);
        if (!NET || net_Disconnected)
            break;

        clPing.sign1 = net_sys_sign1();
        clPing.sign2 = net_sys_sign2();
        clPing.dwTime_ClientSend = TimerAsync(device_timer);
        if (NET->send(&clPing, sizeof(clPing), net_flags(false, false, true)) != dp8::OK)
        {
            Msg("* CLIENT: SyncThread: EXIT. (failed to send - disconnected?)");
            break;
        }

        const u32 old_size = net_DeltaArray.size();
        const u32 timeBegin = TimerAsync(device_timer);
        // Потерянный ответ (пинг идёт без гарантии доставки) ждём недолго.
        const u32 wait_ms = std::clamp<u32>(4 * sync_last_rtt, 300, 5000);
        while (net_DeltaArray.size() == old_size && TimerAsync(device_timer) - timeBegin < wait_ms)
            Sleep(1);
        if (net_DeltaArray.size() != old_size)
            sync_last_rtt = TimerAsync(device_timer) - timeBegin;

        if (net_DeltaArray.size() >= syncSamples)
        {
            net_Syncronised = true;
            net_TimeDelta = net_TimeDelta_Calculated;
        }
    }
#endif
}

void IPureClient::Sync_Average()
{
#if defined(XR_NET_UDP)
    //***** Analyze results
    s64 summary_delta = 0;
    const s32 size = net_DeltaArray.size();
    if (size <= 0)
        return;
    for (u32* I = net_DeltaArray.begin(), *E = I + size; I != E; I++)
        summary_delta += *((int*)I);

    s64 frac = s64(summary_delta) % s64(size);
    if (frac < 0)
        frac = -frac;
    summary_delta /= s64(size);
    if (frac > s64(size / 2))
        summary_delta += (summary_delta < 0) ? -1 : 1;
    net_TimeDelta_Calculated = s32(summary_delta);
    net_TimeDelta = (net_TimeDelta * 5 + net_TimeDelta_Calculated) / 6;
#endif
}

void IPureClient::net_Syncronize()
{
    net_Syncronised = false;
    net_DeltaArray.clear();
    Threading::SpawnThread("network-time-sync", [this]
    {
        Sync_Thread();
    });
}

bool IPureClient::net_isDisconnected() const
{
    return net_Disconnected;
}

void IPureClient::ClearStatistic()
{
    net_Statistic.Clear();
}
bool IPureClient::net_IsSyncronised()
{
    return net_Syncronised;
}

IPureClient::HOST_NODE::HOST_NODE()
{
}

IPureClient::HOST_NODE::HOST_NODE(const HOST_NODE& rhs)
{
    dpSessionName = rhs.dpSessionName;
#if defined(XR_NET_UDP)
    dp_ip = rhs.dp_ip;
    dp_port = rhs.dp_port;
    std::memcpy(dp_instance, rhs.dp_instance, sizeof(dp_instance));
#endif
}

IPureClient::HOST_NODE::HOST_NODE(HOST_NODE&& rhs) noexcept
{
    dpSessionName.swap(rhs.dpSessionName);
#if defined(XR_NET_UDP)
    dp_ip = rhs.dp_ip;
    dp_port = rhs.dp_port;
    std::memcpy(dp_instance, rhs.dp_instance, sizeof(dp_instance));
#endif
}

IPureClient::HOST_NODE::~HOST_NODE() noexcept
{
}

bool IPureClient::GetServerAddress(ip_address& pAddress, u32* pPort)
{
#if defined(XR_NET_UDP)
    *pPort = 0;
    dp8::address a;
    if (!NET || !NET->server_address(a))
        return false;
    pAddress.set(dp8_ip_string(a).c_str());
    *pPort = a.port;
#endif
    return true;
};
