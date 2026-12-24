#include "NET_Server.h"
#include "NET_Common.h"
#include "NET_Log.h"
#include "NET_Messages.h"
#include "stdafx.h" // XXX: why PCH is not on the top of the file???
#include "xrCore/buffer_vector.h"
#include "xrGameSpy/xrGameSpy_MainDefs.h"

#include <functional>
#include <mutex>
#include <unordered_map>
#include <chrono>

#if defined(XR_PLATFORM_ANDROID)
#include "xrmpe_desc.h"
#if defined(XR_GNS)
#include "../dplay8/gns.h"
#endif
#include "../dplay8/dp8_xray.h"

#if defined(XR_PLATFORM_ANDROID)
XRNETSERVER_API int g_net_sv_dump = 0;
static void sv_dump(pcstr what, u32 id, const void* data, u32 size)
{
    static u32 count = 0;
    const u8* b = static_cast<const u8*>(data);
    // пинги синхронизации (подпись в начале или в склейке) не пишем
    const u8 sign[4] = { 0x80, 0x19, 0x07, 0x12 };
    if (size >= 4 && (!std::memcmp(b, sign, 4) || (size >= 10 && !std::memcmp(b + 6, sign, 4))))
        return;
    if (!g_net_sv_dump || ++count > 1500)
        return;
    string512 hex{};
    for (u32 i = 0; i < size && i < 64; ++i)
        xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", b[i]);
    Msg("~ сервер %s 0x%08x %u байт: %s", what, id, size, hex);
}
#endif


// Сообщения dp8 для IPureServer::net_Handler: зовутся из сетевого потока, как у DirectPlay.
enum : u32
{
    DP8_SV_ENUM_QUERY = 1,
    DP8_SV_INDICATE,
    DP8_SV_CREATE,
    DP8_SV_DESTROY,
    DP8_SV_RECEIVE,
};

struct dp8_sv_message
{
    u32 dpnid;
    const void* data;
    u32 size;
    dp8::address from;
    string512 reply;
    bool result;
};

struct IPureServer_dp8 : dp8::server_handler
{
    IPureServer* owner;
    explicit IPureServer_dp8(IPureServer* o) : owner(o) {}

    bool dp_enum_query(const dp8::address& from, const std::uint8_t* data, std::uint32_t size) override
    {
        dp8_sv_message m{};
        m.data = data;
        m.size = size;
        m.from = from;
        owner->net_Handler(DP8_SV_ENUM_QUERY, &m);
        return m.result;
    }
    bool dp_indicate_connect(const dp8::address& from, std::string& reply) override
    {
        dp8_sv_message m{};
        m.from = from;
        m.result = true;
        owner->net_Handler(DP8_SV_INDICATE, &m);
        reply = m.reply;
        return m.result;
    }
    void dp_create_player(std::uint32_t dpnid, const std::u16string&, const std::uint8_t* data,
        std::uint32_t size) override
    {
        dp8_sv_message m{};
        m.dpnid = dpnid;
        m.data = data;
        m.size = size;
        owner->net_Handler(DP8_SV_CREATE, &m);
    }
    void dp_destroy_player(std::uint32_t dpnid) override
    {
        dp8_sv_message m{};
        m.dpnid = dpnid;
        owner->net_Handler(DP8_SV_DESTROY, &m);
    }
    void dp_receive(std::uint32_t dpnid, const std::uint8_t* data, std::uint32_t size) override
    {
        dp8_sv_message m{};
        m.dpnid = dpnid;
        m.data = data;
        m.size = size;
        owner->net_Handler(DP8_SV_RECEIVE, &m);
    }
};
#endif

#if defined(XR_GNS)
// Рукопожатие xrMPE -> данные подключения OpenXRay (SClientConnectData).
static std::vector<std::uint8_t> xrmpe_connect_data(const gns::handshake& hs)
{
    SClientConnectData d;
    std::strncpy(d.name, hs.name, sizeof(d.name) - 1);
    d.name[sizeof(d.name) - 1] = 0;
    d.pass[0] = 0;
    d.process_id = hs.pid;
    const auto* b = reinterpret_cast<const std::uint8_t*>(&d);
    return std::vector<std::uint8_t>(b, b + sizeof(d));
}
#endif

static INetLog* pSvNetLog = nullptr;

#define NET_BANNED_STR "Player banned by server!"
#define NET_PROTECTED_SERVER_STR "Access denied by protected server for this player!"
#define NET_NOTFOR_SUBNET_STR "Your IP does not present in server's subnet"

pcstr nameTraffic = "traffic.net";

XRNETSERVER_API int psNET_ServerUpdate = 30; // FPS
XRNETSERVER_API int psNET_ServerPending = 3;

XRNETSERVER_API ClientID BroadcastCID(0xffffffff);

void ip_address::set(pcstr src_string)
{
    u32 buff[4];
    int cnt = sscanf(src_string, "%d.%d.%d.%d", &buff[0], &buff[1], &buff[2], &buff[3]);
    if (cnt == 4) {
        m_data.a1 = u8(buff[0] & 0xff);
        m_data.a2 = u8(buff[1] & 0xff);
        m_data.a3 = u8(buff[2] & 0xff);
        m_data.a4 = u8(buff[3] & 0xff);
    } else {
        Msg("! Bad ipAddress format [%s]", src_string);
        m_data.data = 0;
    }
}

xr_string ip_address::to_string() const
{
    string128 res;
    xr_sprintf(res, sizeof(res), "%d.%d.%d.%d", m_data.a1, m_data.a2, m_data.a3, m_data.a4);
    return res;
}

void IBannedClient::Load(CInifile& ini, const shared_str& sect)
{
    HAddr.set(sect.c_str());

    tm _tm_banned;
    const shared_str& time_to = ini.r_string(sect, "time_to");

    [[maybe_unused]] int res_t = sscanf(time_to.c_str(), "%02d.%02d.%d_%02d:%02d:%02d", &_tm_banned.tm_mday, &_tm_banned.tm_mon,
        &_tm_banned.tm_year, &_tm_banned.tm_hour, &_tm_banned.tm_min, &_tm_banned.tm_sec);
    VERIFY(res_t == 6);

    _tm_banned.tm_mon -= 1;
    _tm_banned.tm_year -= 1900;

    BanTime = mktime(&_tm_banned);

    Msg("- loaded banned client %s to %s", HAddr.to_string().c_str(), BannedTimeTo().c_str());
}

void IBannedClient::Save(CInifile& ini)
{
    ini.w_string(HAddr.to_string().c_str(), "time_to", BannedTimeTo().c_str());
}

xr_string IBannedClient::BannedTimeTo() const
{
    string256 res;

    return res;
}

IClient::IClient(CTimer* timer)
    : stats(timer)
    , server(nullptr)
{
    dwTime_LastUpdate = 0;
    flags.bLocal = FALSE;
    flags.bConnected = FALSE;
    flags.bReconnect = FALSE;
    flags.bVerified = TRUE;
}

IClient::~IClient() {}

struct ClientStatisticImpl {
#if defined(XR_PLATFORM_ANDROID)
    u32 rtt, retried, dropped;
#endif
    u32 mps_receive, mps_receive_base;
    u32 mps_send, mps_send_base;
    u32 dwBaseTime;
    CTimer* device_timer;
};

IClientStatistic::IClientStatistic()
    : m_pimpl(xr_new<ClientStatisticImpl>())
{
}

IClientStatistic::IClientStatistic(CTimer* timer)
{
    ZeroMemory(this, sizeof(*this));
    m_pimpl = xr_new<ClientStatisticImpl>();
    m_pimpl->device_timer = timer;
    m_pimpl->dwBaseTime = TimeGlobal(m_pimpl->device_timer);
}

IClientStatistic::IClientStatistic(const IClientStatistic& rhs)
    : m_pimpl(xr_new<ClientStatisticImpl>())
{
    *m_pimpl = *rhs.m_pimpl;
}

IClientStatistic::~IClientStatistic()
{
    xr_delete(m_pimpl);
}

#if defined(XR_PLATFORM_ANDROID)
void IClientStatistic::Update(u32 rtt_ms, u32 retried, u32 dropped, u32 msgs_received, u32 msgs_sent)
{
    const u32 time_global = TimeGlobal(m_pimpl->device_timer);
    if (time_global - m_pimpl->dwBaseTime >= 999)
    {
        m_pimpl->dwBaseTime = time_global;
        m_pimpl->mps_receive = msgs_received - m_pimpl->mps_receive_base;
        m_pimpl->mps_receive_base = msgs_received;
        m_pimpl->mps_send = msgs_sent - m_pimpl->mps_send_base;
        m_pimpl->mps_send_base = msgs_sent;

        dwBytesSendedPerSec = dwBytesSended;
        dwBytesSended = 0;
        dwBytesReceivedPerSec = dwBytesReceived;
        dwBytesReceived = 0;
    }
    m_pimpl->rtt = rtt_ms;
    m_pimpl->retried = retried;
    m_pimpl->dropped = dropped;
}

u32 IClientStatistic::getPing() const { return m_pimpl->rtt; }
u32 IClientStatistic::getBPS() const { return 0; }
u32 IClientStatistic::getPeakBPS() const { return 0; }
u32 IClientStatistic::getDroppedCount() const { return m_pimpl->dropped; }
u32 IClientStatistic::getRetriedCount() const { return m_pimpl->retried; }
#else
u32 IClientStatistic::getPing() const { return 0; }
u32 IClientStatistic::getBPS() const { return 0; }
u32 IClientStatistic::getPeakBPS() const { return 0; }
u32 IClientStatistic::getDroppedCount() const { return 0; }
u32 IClientStatistic::getRetriedCount() const { return 0; }
#endif
u32 IClientStatistic::getMPS_Receive() const { return m_pimpl->mps_receive; }
u32 IClientStatistic::getMPS_Send() const { return m_pimpl->mps_send; }
u32 IClientStatistic::getReceivedPerSec() const { return dwBytesReceivedPerSec; }
u32 IClientStatistic::getSendedPerSec() const { return dwBytesSendedPerSec; }

void IClientStatistic::Clear()
{
    // XXX: Ugly, ugly hack (just following the lead of original code). FIX!
    ClientStatisticImpl* const saved_impl = m_pimpl;
    CTimer* const saved_timer = m_pimpl->device_timer;
    ZeroMemory(this, sizeof(*this));
    ZeroMemory(m_pimpl, sizeof(*m_pimpl));
    m_pimpl = saved_impl;
    m_pimpl->device_timer = saved_timer;
    m_pimpl->dwBaseTime = TimeGlobal(m_pimpl->device_timer);
}

//------------------------------------------------------------------------------

void IClient::_SendTo_LL(const void* data, u32 size, u32 flags, u32 timeout)
{
    R_ASSERT(server);
    server->IPureServer::SendTo_LL(ID, const_cast<void*>(data), size, flags, timeout);
}

//------------------------------------------------------------------------------
IClient* IPureServer::ID_to_client(ClientID ID, bool ScanAll)
{
    if (0 == ID.value())
        return nullptr;
    IClient* ret_client = GetClientByID(ID);
    if (ret_client || !ScanAll)
        return ret_client;

    return nullptr;
}

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Ограничение потока от клиента: пакеты и байты в секунду (ведро с пополнением). Честный игрок шлёт
// десятки пакетов в секунду; поток за пределом -- заливка, из-за неё сервер встаёт для всех.
struct rate_bucket
{
    double packets = 600.0, bytes = 1.5e6;
    u64 last_ms = 0;
    u32 dropped = 0;
    u32 window_start_s = 0;
};
std::mutex g_rate_lock;
std::unordered_map<u32, rate_bucket> g_rate;
constexpr double RATE_PACKETS_PER_S = 300.0, RATE_PACKETS_BURST = 600.0;
constexpr double RATE_BYTES_PER_S = 600e3, RATE_BYTES_BURST = 1.5e6;
constexpr u32 RATE_DROPS_TO_KICK = 3000;

// true -- пакет пропускаем; kick -- клиента пора отключить.
bool rate_admit(u32 id, u32 size, bool& kick)
{
    kick = false;
    std::scoped_lock guard(g_rate_lock);
    rate_bucket& b = g_rate[id];
    const u64 now = u64(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    if (b.last_ms)
    {
        const double dt = double(now - b.last_ms) / 1000.0;
        b.packets = std::min(RATE_PACKETS_BURST, b.packets + dt * RATE_PACKETS_PER_S);
        b.bytes = std::min(RATE_BYTES_BURST, b.bytes + dt * RATE_BYTES_PER_S);
    }
    b.last_ms = now;
    if (b.packets >= 1.0 && b.bytes >= double(size))
    {
        b.packets -= 1.0;
        b.bytes -= double(size);
        return true;
    }
    const u32 now_s = u32(now / 1000);
    if (now_s - b.window_start_s > 30)
    {
        b.window_start_s = now_s;
        b.dropped = 0;
    }
    kick = ++b.dropped >= RATE_DROPS_TO_KICK;
    return false;
}

void rate_forget(u32 id)
{
    std::scoped_lock guard(g_rate_lock);
    g_rate.erase(id);
}
} // namespace
#endif

void IPureServer::_Recieve(const void* data, u32 data_size, u32 param)
{
#if defined(XR_PLATFORM_ANDROID)
    if (!SV_Client || SV_Client->ID.value() != param)
    {
        bool kick = false;
        if (!rate_admit(param, data_size, kick))
        {
            static u32 reported = 0;
            if (reported++ < 10 || reported % 1000 == 0)
                Msg("! Защита сервера: поток от 0x%08x выше предела, пакет брошен (всего %u)", param, reported);
            if (kick)
            {
                Msg("! Защита сервера: клиент 0x%08x заливает сервер пакетами -- отключён", param);
                ClientID flood_id;
                flood_id.set(param);
                if (IClient* flooder = GetClientByID(flood_id))
                    DisconnectClient(flooder, "flood");
            }
            return;
        }
    }
#endif
    if (data_size >= NET_PacketSizeLimit) {
        Msg("! too large packet size[%d] received, DoS attack?", data_size);
        return;
    }

    NET_Packet packet;
    ClientID id;

    id.set(param);
    packet.construct(data, data_size);
    // DWORD currentThreadId = GetCurrentThreadId();
    // Msg("-S- Entering to csMessages from _Receive [%d]", currentThreadId);
    csMessage.Enter();
    // LogStackTrace(
    //		make_string("-S- Entered to csMessages [%d]", currentThreadId).c_str());
    //---------------------------------------
    if (psNET_Flags.test(NETFLAG_LOG_SV_PACKETS)) {
        if (!pSvNetLog)
            pSvNetLog = xr_new<INetLog>("logs" DELIMITER "net_sv_log.log", TimeGlobal(device_timer));

        if (pSvNetLog)
            pSvNetLog->LogPacket(TimeGlobal(device_timer), &packet, true);
    }
    //---------------------------------------
    u32 result = OnMessage(packet, id);
    // Msg("-S- Leaving from csMessages [%d]", currentThreadId);
    csMessage.Leave();

    if (result)
        SendBroadcast(id, packet, result);
}

//==============================================================================
#ifdef CONFIG_PROFILE_LOCKS
IPureServer::IPureServer(CTimer* timer, bool Dedicated)
    : m_bDedicated(Dedicated)
    , csPlayers(MUTEX_PROFILE_ID(IPureServer::csPlayers))
    , csMessage(MUTEX_PROFILE_ID(csMessage))
#else
IPureServer::IPureServer(CTimer* timer, bool Dedicated)
    : m_bDedicated(Dedicated)
#endif
{
    device_timer = timer;
    stats.clear();
    stats.dwSendTime = TimeGlobal(device_timer);
    SV_Client = nullptr;
    pSvNetLog = nullptr; // new INetLog("logs//net_sv_log.log", TimeGlobal(device_timer));
#ifdef DEBUG
    sender_functor_invoked = false;
#endif
}

IPureServer::~IPureServer()
{
    for (u32 it = 0; it < BannedAddresses.size(); it++)
        xr_delete(BannedAddresses[it]);

    BannedAddresses.clear();

    SV_Client = nullptr;

    xr_delete(pSvNetLog);

    psNET_direct_connect = false;
}

IPureServer::EConnect IPureServer::Connect(pcstr options, GameDescriptionData& game_descr)
{
    connect_options = options;
    psNET_direct_connect = false;

    if (strstr(options, "/single"))
        psNET_direct_connect = true;

    // Parse options
    string4096 session_name;

    string64 password_str = "";
    u32 dwMaxPlayers = 0;

    // certainly we can use game_descr structure for determining level_name,
    // but for backward compatibility we save next line...
    xr_strcpy(session_name, options);
    if (strchr(session_name, '/'))
        *strchr(session_name, '/') = 0;

    if (strstr(options, "psw=")) {
        const char* PSW = strstr(options, "psw=") + 4;
        if (strchr(PSW, '/'))
            strncpy_s(password_str, PSW, strchr(PSW, '/') - PSW);
        else
            strncpy_s(password_str, PSW, 63);
    }
    if (strstr(options, "maxplayers=")) {
        const char* sMaxPlayers = strstr(options, "maxplayers=") + 11;
        string64 tmpStr = "";
        if (strchr(sMaxPlayers, '/'))
            strncpy_s(tmpStr, sMaxPlayers, strchr(sMaxPlayers, '/') - sMaxPlayers);
        else
            strncpy_s(tmpStr, sMaxPlayers, 63);
        dwMaxPlayers = atol(tmpStr);
    }
    if (dwMaxPlayers > 32 || dwMaxPlayers < 1)
        dwMaxPlayers = 32;
#ifdef DEBUG
    Msg("MaxPlayers = %d", dwMaxPlayers);
#endif // #ifdef DEBUG

    //-------------------------------------------------------------------
    bool bPortWasSet = false;
    u32 dwServerPort = START_PORT_LAN_SV;
    if (strstr(options, "portsv=")) {
        const char* ServerPort = strstr(options, "portsv=") + 7;
        string64 tmpStr = "";
        if (strchr(ServerPort, '/'))
            strncpy_s(tmpStr, ServerPort, strchr(ServerPort, '/') - ServerPort);
        else
            strncpy_s(tmpStr, ServerPort, 63);
        dwServerPort = atol(tmpStr);
        bPortWasSet = true; // this is not casual game
    }
    //-------------------------------------------------------------------

    if (!psNET_direct_connect) {
    //---------------------------

        bool bSimulator = false;
        if (strstr(Core.Params, "-netsim"))
            bSimulator = true;

        //dump_URL("! sv ", net_Address_device);

        // Set server-player info

#if defined(XR_PLATFORM_ANDROID)
        // DirectPlay 8 по сети (dplay8/dp8.h): та же сессия, что у ПК-сервера.
        dp8::app_desc desc;
        desc.flags = dp8::SESSION_CLIENT_SERVER | dp8::SESSION_NODPNSVR;
        std::memcpy(desc.application.data, NET_GUID_BYTES, 16);
        desc.session_name = dp8_widen(session_name);
        desc.max_players = m_bDedicated ? dwMaxPlayers + 2 : dwMaxPlayers + 1;
        desc.app_reserved.assign(
            reinterpret_cast<const u8*>(&game_descr), reinterpret_cast<const u8*>(&game_descr) + sizeof(game_descr));
        if (xr_strlen(password_str))
        {
            desc.flags |= dp8::SESSION_REQUIREPASSWORD;
            desc.password = dp8_widen(password_str);
        }

        dp8_close();
#if defined(XR_GNS)
        if (g_xrmpe_mode)
        {
            auto* gs = xr_new<gns::server>();
            gs->set_connect_data_builder(&xrmpe_connect_data);
            NET = gs;
            desc.app_reserved.assign(xrmpe::DESC_SIZE, 0);
            // На телефоне «-addon=» в строке запуска нет: кооператив играется с аддоном xrmpe_callofpripyat, его имя ПК-клиент
            // сверяет со своим (иначе тихо возвращается в меню).
            xr_string game_type = xrmpe::game_type_from_options(options);
            xr_string addon = xrmpe::addon_name();
            if (addon.empty() && game_type == "coop")
                addon = "xrmpe_callofpripyat.addon";
            Msg("* xrMPE: описание игры: тип '%s', аддон '%s'", game_type.c_str(), addon.c_str());
            xrmpe::encode(game_descr, game_type.c_str(), addon.c_str(), desc.app_reserved.data());
        }
        else
#endif
            NET = xr_new<dp8::server>();
        net_bridge = xr_new<IPureServer_dp8>(this);
        psNET_Port = dwServerPort;
        while (NET->host(desc, u16(psNET_Port), net_bridge) != dp8::OK)
        {
            Msg("! IPureServer : port %d is BUSY!", psNET_Port);
            if (bPortWasSet || ++psNET_Port > END_PORT_LAN)
            {
                dp8_close();
                return ErrConnect;
            }
        }
        Msg("- IPureServer : created on port %d!", psNET_Port);

        // DirectPlay сообщает о собственном игроке сервера сразу при Host.
        string512 server_type = "";
        Assign_ServerType(server_type);
#else
        HRESULT HostSuccess = S_FALSE;
        // We are now ready to host the app and will try different ports
        psNET_Port = dwServerPort;
        while (HostSuccess != S_OK) {
            if (HostSuccess != S_OK) {
                //			xr_string res = xrDebug::ErrorToString(HostSuccess);
                if (bPortWasSet) {
                    Msg("! IPureServer : port %d is BUSY!", psNET_Port);
                    return ErrConnect;
                }
                Msg("! IPureServer : port %d is BUSY!", psNET_Port);

                psNET_Port++;
                if (psNET_Port > END_PORT_LAN)
                    return ErrConnect;
            } else
                Msg("- IPureServer : created on port %d!", psNET_Port);
        }
#endif

    } // psNET_direct_connect

    //config_Load();

    if (!psNET_direct_connect) {
        BannedList_Load();
        IpList_Load();
    }

    return ErrNoError;
}

void IPureServer::Disconnect()
{
    //.	config_Save		();

    if (!psNET_direct_connect) {
        BannedList_Save();
        IpList_Unload();
    }
#if defined(XR_PLATFORM_ANDROID)
    dp8_close();
#endif
}

HRESULT IPureServer::net_Handler(u32 dwMessageType, PVOID pMessage)
{
#if defined(XR_PLATFORM_ANDROID)
    auto* m = static_cast<dp8_sv_message*>(pMessage);
    switch (dwMessageType)
    {
    case DP8_SV_ENUM_QUERY:
    {
        // Как у DirectPlay-версии: «ToConnect» -- поиск перед подключением, GUID -- список серверов.
        m->result = false;
        if (m->size >= sizeof("ToConnect") && !std::memcmp(m->data, "ToConnect", sizeof("ToConnect")))
            m->result = true;
        else if (m->size >= 16 && !std::memcmp(m->data, NET_GUID_BYTES, 16))
            m->result = OnCL_QueryHost();
        break;
    }
    case DP8_SV_INDICATE:
    {
        ip_address HAddr;
        HAddr.set(dp8_ip_string(m->from).c_str());
        if (GetBannedClient(HAddr))
        {
            xr_strcpy(m->reply, NET_BANNED_STR);
            m->result = false;
        }
        // first connected client is SV_Client so if it is NULL then this server client tries to connect ;)
        else if (SV_Client && !m_ip_filter.is_ip_present(HAddr.m_data.data))
        {
            xr_strcpy(m->reply, NET_NOTFOR_SUBNET_STR);
            m->result = false;
        }
        break;
    }
    case DP8_SV_CREATE:
    {
        SClientConnectData cl_data;
        Msg("* Сеть: клиент 0x%08x, данные подключения %u байт (у OpenXRay %u)", m->dpnid, m->size,
            u32(sizeof(cl_data)));
        sv_dump("данные подключения", m->dpnid, m->data, m->size);
        if (m->data && m->size == sizeof(cl_data))
            std::memcpy(&cl_data, m->data, sizeof(cl_data));
        // Данные подключения присылает клиент: строки -- не длиннее своих полей.
        cl_data.name[sizeof(cl_data.name) - 1] = 0;
        cl_data.pass[sizeof(cl_data.pass) - 1] = 0;
        cl_data.clientID.set(m->dpnid);
        new_client(&cl_data);
        break;
    }
    case DP8_SV_DESTROY:
    {
        IClient* tmp_client = net_players.GetFoundClient(ClientIdSearchPredicate(static_cast<ClientID>(m->dpnid)));
        if (tmp_client)
        {
            tmp_client->flags.bConnected = FALSE;
            tmp_client->flags.bReconnect = FALSE;
            rate_forget(m->dpnid);
            OnCL_Disconnected(tmp_client);
            // real destroy
            client_Destroy(tmp_client);
        }
        break;
    }
    case DP8_SV_RECEIVE:
    {
        sv_dump("<-", m->dpnid, m->data, m->size);
        MSYS_PING ping;
        if (m->size == sizeof(ping))
            std::memcpy(&ping, m->data, sizeof(ping));
        if (m->size == sizeof(ping) && ping.sign1 == net_sys_sign1() && ping.sign2 == net_sys_sign2())
        {
            // ping - save server time and reply
            ping.dwTime_Server = TimerAsync(device_timer);
            ClientID ID;
            ID.set(m->dpnid);
            IPureServer::SendTo_Buf(ID, &ping, sizeof(ping), net_flags(false, false, true, true));
        }
        else if (m->size > 2 * sizeof(u32) && reinterpret_cast<const MSYS_CONFIG*>(m->data)->sign1 == net_sys_sign1() &&
            reinterpret_cast<const MSYS_CONFIG*>(m->data)->sign2 == net_sys_sign2())
        {
            // прочие системные сообщения клиенту не нужны
        }
        else
            MultipacketReciever::RecievePacket(m->data, m->size, m->dpnid);
        break;
    }
    }
#endif
    return S_OK;
}

#if defined(XR_PLATFORM_ANDROID)
void IPureServer::dp8_close()
{
    if (NET)
    {
        NET->close(); // сетевой поток остановлен: обработчик больше не зовётся
        xr_delete(NET);
    }
    xr_delete(net_bridge);
}
#endif

void IPureServer::Flush_Clients_Buffers()
{
#if NET_LOG_PACKETS
    Msg("# flush server send-buf");
#endif

    struct LocalSenderFunctor {
        static void FlushBuffer(IClient* client) { client->FlushSendBuffer(0); }
    };

    net_players.ForEachClientDo(LocalSenderFunctor::FlushBuffer);
}

void IPureServer::SendTo_Buf(ClientID id, void* data, u32 size, u32 dwFlags, u32 dwTimeout)
{
    IClient* tmp_client = net_players.GetFoundClient(ClientIdSearchPredicate(id));
    VERIFY(tmp_client);
    tmp_client->SendPacket(data, size, dwFlags, dwTimeout);
}


void IPureServer::SendTo_LL(ClientID ID /*DPNID ID*/, void* data, u32 size, u32 dwFlags, u32 dwTimeout)
{
#if defined(XR_PLATFORM_ANDROID)
    sv_dump("->", ID.value(), data, size);
#endif
    //	if (psNET_Flags.test(NETFLAG_LOG_SV_PACKETS)) pSvNetLog->LogData(TimeGlobal(device_timer), data, size);
    if (psNET_Flags.test(NETFLAG_LOG_SV_PACKETS)) {
        if (!pSvNetLog)
            pSvNetLog = xr_new<INetLog>("logs" DELIMITER "net_sv_log.log", TimeGlobal(device_timer));
        if (pSvNetLog)
            pSvNetLog->LogData(TimeGlobal(device_timer), data, size);
    }

    // send it
#if defined(XR_PLATFORM_ANDROID)
    if (NET)
    {
        const dp8::hresult hr = NET->send_to(ID.value(), data, size, dwFlags);
        if (hr != dp8::OK && hr != dp8::ERR_CONNECTIONLOST && hr != dp8::ERR_INVALIDPLAYER)
            Msg("! ERROR: Failed to send net-packet to 0x%08x, reason: 0x%08x", ID.value(), u32(hr));
    }
#endif

    // verify
}

void IPureServer::SendTo(ClientID ID /*DPNID ID*/, NET_Packet& P, u32 dwFlags, u32 dwTimeout)
{
    SendTo_LL(ID, P.B.data, P.B.count, dwFlags, dwTimeout);
}

void IPureServer::SendBroadcast_LL(ClientID exclude, void* data, u32 size, u32 dwFlags)
{
    struct ClientExcluderPredicate {
        ClientID id_to_exclude;
        ClientExcluderPredicate(ClientID exclude)
            : id_to_exclude(exclude)
        {
        }

        bool operator()(IClient* client)
        {
            if (client->ID == id_to_exclude)
                return false;
            if (!client->flags.bConnected)
                return false;
            return true;
        }
    };

    struct ClientSenderFunctor {
        IPureServer* m_owner;
        void* m_data;
        u32 m_size;
        u32 m_dwFlags;

        ClientSenderFunctor(IPureServer* owner, void* data, u32 size, u32 dwFlags)
            : m_owner(owner)
            , m_data(data)
            , m_size(size)
            , m_dwFlags(dwFlags)
        {
        }

        void operator()(IClient* client) { m_owner->SendTo_LL(client->ID, m_data, m_size, m_dwFlags); }
    };

    ClientSenderFunctor temp_functor(this, data, size, dwFlags);
    net_players.ForFoundClientsDo(ClientExcluderPredicate(exclude), temp_functor);
}

void IPureServer::SendBroadcast(ClientID exclude, NET_Packet& P, u32 dwFlags)
{
    // Perform broadcasting
    SendBroadcast_LL(exclude, P.B.data, P.B.count, dwFlags);
}

u32 IPureServer::OnMessage(NET_Packet& P, ClientID sender) // Non-Zero means broadcasting with "flags" as returned
{
    /*
    u16 m_type;
    P.r_begin(m_type);
    switch (m_type)
    {
    case M_CHAT:
    {
        char buffer[256];
        P.r_string(buffer);
        printf("RECEIVE: %s\n", buffer);
    }
        break;
    }
    */

    return 0;
}

void IPureServer::OnCL_Connected(IClient* CL) { Msg("* Player 0x%08x connected.\n", CL->ID.value()); }
void IPureServer::OnCL_Disconnected(IClient* CL) { Msg("* Player 0x%08x disconnected.\n", CL->ID.value()); }

bool IPureServer::HasBandwidth(IClient* C)
{
    u32 dwTime = TimeGlobal(device_timer);
    u32 dwInterval = 0;

    if (psNET_direct_connect) {
        UpdateClientStatistic(C);
        C->dwTime_LastUpdate = dwTime;
        dwInterval = 1000;
        return true;
    }

    if (psNET_ServerUpdate != 0)
        dwInterval = 1000 / psNET_ServerUpdate;
    if (psNET_Flags.test(NETFLAG_MINIMIZEUPDATES))
        dwInterval = 1000; // approx 2 times per second

    HRESULT hr;
    if (psNET_ServerUpdate != 0 && (dwTime - C->dwTime_LastUpdate) > dwInterval) {
        // check queue for "empty" state
#if defined(XR_PLATFORM_ANDROID)
        hr = S_OK;
        u32 dwPending = NET ? NET->send_queue(C->ID.value()) : 0;
#else
        u32 dwPending;
        if (FAILED(hr))
            return false;
#endif

        if (dwPending > u32(psNET_ServerPending)) {
            C->stats.dwTimesBlocked++;
            return false;
        }

        UpdateClientStatistic(C);
        // ok
        C->dwTime_LastUpdate = dwTime;
        return true;
    }
    return false;
}

void IPureServer::UpdateClientStatistic(IClient* C)
{
    // Query network statistic for this client
#if defined(XR_PLATFORM_ANDROID)
    dp8::link_stats s;
    if (!psNET_direct_connect && NET && NET->stats(C->ID.value(), s))
        C->stats.Update(s.rtt_ms, s.retried, s.dropped, s.msgs_received, s.msgs_sent);
#endif
}

void IPureServer::ClearStatistic()
{
    stats.clear();
    struct StatsClearFunctor {
        static void Clear(IClient* client) { client->stats.Clear(); }
    };
    net_players.ForEachClientDo(StatsClearFunctor::Clear);
}

/*
bool IPureServer::DisconnectClient(IClient* C)
{
    if (!C) return false;

    string64 Reason = "st_kicked_by_server";
    HRESULT res = NET->DestroyClient(C->ID.value(), Reason, xr_strlen(Reason) + 1, 0);
    CHK_DX(res);
    return true;
}
*/

bool IPureServer::DisconnectClient(IClient* C, pcstr Reason)
{
    if (!C)
        return false;

#if defined(XR_PLATFORM_ANDROID)
    if (NET)
        NET->destroy_client(C->ID.value(), Reason, xr_strlen(Reason) + 1);
#endif
    return true;
}

bool IPureServer::DisconnectAddress(const ip_address& Address, pcstr reason)
{
    u32 players_count = net_players.ClientsCount();
    buffer_vector<IClient*> PlayersToDisconnect(xr_alloca(players_count * sizeof(IClient*)), players_count);

    struct ToDisconnectFillerFunctor {
        IPureServer* m_owner;
        buffer_vector<IClient*>* dest;
        ip_address const* address_to_disconnect;

        ToDisconnectFillerFunctor(
            IPureServer* owner, buffer_vector<IClient*>* dest_disconnect, ip_address const* address)
            : m_owner(owner)
            , dest(dest_disconnect)
            , address_to_disconnect(address)
        {
        }

        void operator()(IClient* client)
        {
            ip_address tmp_address;
            m_owner->GetClientAddress(client->ID, tmp_address);
            if (*address_to_disconnect == tmp_address)
                dest->push_back(client);
        }
    };

    ToDisconnectFillerFunctor tmp_functor(this, &PlayersToDisconnect, &Address);
    net_players.ForEachClientDo(tmp_functor);

    buffer_vector<IClient*>::iterator it = PlayersToDisconnect.begin();
    buffer_vector<IClient*>::iterator it_e = PlayersToDisconnect.end();

    for (; it != it_e; ++it) {
        DisconnectClient(*it, reason);
    }
    return true;
}

bool IPureServer::GetClientAddress(ClientID ID, ip_address& Address, u32* pPort)
{
#if defined(XR_PLATFORM_ANDROID)
    dp8::address a;
    if (!NET || !NET->client_address(ID.value(), a))
        return false;
    Address.set(dp8_ip_string(a).c_str());
    if (pPort)
        *pPort = a.port;
#endif
    return true;
}

IBannedClient* IPureServer::GetBannedClient(const ip_address& Address)
{
    for (u32 it = 0; it < BannedAddresses.size(); it++) {
        IBannedClient* pBClient = BannedAddresses[it];
        if (pBClient->HAddr == Address)
            return pBClient;
    }
    return nullptr;
}

void IPureServer::BanClient(IClient* C, u32 BanTime)
{
    ip_address ClAddress;
    GetClientAddress(C->ID, ClAddress);
    BanAddress(ClAddress, BanTime);
}

void IPureServer::BanAddress(const ip_address& Address, u32 BanTimeSec)
{
    if (GetBannedClient(Address)) {
        Msg("Already banned\n");
        return;
    }

    IBannedClient* pNewClient = xr_new<IBannedClient>();
    pNewClient->HAddr = Address;
    time(&pNewClient->BanTime);
    pNewClient->BanTime += BanTimeSec;
    if (pNewClient) {
        BannedAddresses.push_back(pNewClient);
        BannedList_Save();
    }
}

void IPureServer::UnBanAddress(const ip_address& Address)
{
    if (!GetBannedClient(Address)) {
        Msg("! Can't find address %s in ban list.", Address.to_string().c_str());
        return;
    }

    for (u32 it = 0; it < BannedAddresses.size(); it++) {
        IBannedClient* pBClient = BannedAddresses[it];
        if (pBClient->HAddr == Address) {
            xr_delete(BannedAddresses[it]);
            BannedAddresses.erase(BannedAddresses.begin() + it);
            Msg("Unbanning %s", Address.to_string().c_str());
            BannedList_Save();
            break;
        }
    }
}

void IPureServer::Print_Banned_Addreses()
{
    Msg("- ----banned ip list begin-------");
    for (u32 i = 0; i < BannedAddresses.size(); i++) {
        IBannedClient* pBClient = BannedAddresses[i];
        Msg("- %s to %s", pBClient->HAddr.to_string().c_str(), pBClient->BannedTimeTo().c_str());
    }
    Msg("- ----banned ip list end-------");
}

void IPureServer::BannedList_Save()
{
    string_path temp;
    FS.update_path(temp, "$app_data_root$", GetBannedListName());

    CInifile ini(temp, false, false, true);

    for (u32 it = 0; it < BannedAddresses.size(); it++) {
        IBannedClient* cl = BannedAddresses[it];
        cl->Save(ini);
    }
}

void IPureServer::BannedList_Load()
{
    string_path temp;
    FS.update_path(temp, "$app_data_root$", GetBannedListName());

    CInifile ini(temp);

    auto it = ini.sections().begin();
    auto it_e = ini.sections().end();

    for (; it != it_e; ++it) {
        const shared_str& sect_name = (*it)->Name;
        IBannedClient* Cl = xr_new<IBannedClient>();
        Cl->Load(ini, sect_name);
        BannedAddresses.push_back(Cl);
    }
}

void IPureServer::IpList_Load()
{
    Msg("* Initializing IP filter.");
    m_ip_filter.load();
}

void IPureServer::IpList_Unload()
{
    Msg("* Deinitializing IP filter.");
    m_ip_filter.unload();
}

bool IPureServer::IsPlayerIPDenied(u32 ip_address) { return !m_ip_filter.is_ip_present(ip_address); }
bool banned_client_comparer(IBannedClient* C1, IBannedClient* C2) { return C1->BanTime > C2->BanTime; }

void IPureServer::UpdateBannedList()
{
    if (!BannedAddresses.size())
        return;
    sort(BannedAddresses.begin(), BannedAddresses.end(), banned_client_comparer);
    time_t T;
    time(&T);

    IBannedClient* Cl = BannedAddresses.back();
    if (Cl->BanTime < T) {
        ip_address Address = Cl->HAddr;
        UnBanAddress(Address);
    }
}

constexpr pcstr IPureServer::GetBannedListName() { return "banned_list_ip.ltx"; }
