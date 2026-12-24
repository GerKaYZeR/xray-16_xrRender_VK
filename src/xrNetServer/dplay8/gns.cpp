// GameNetworkingSockets-транспорт xrMPE. Описание формата -- в gns.h.
#if !defined(DP8_STANDALONE)
#include "stdafx.h"
#endif

#include "gns.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <unistd.h>

#include <steam/isteamnetworkingutils.h>
#include <steam/steamnetworkingsockets.h>

#if defined(DP8_STANDALONE)
#define GNS_LOG(...) std::fprintf(stderr, __VA_ARGS__)
#else
#define GNS_LOG(...) Msg(__VA_ARGS__)
#endif

namespace gns
{
namespace
{
using clock_t_ = std::chrono::steady_clock;

std::mutex g_lib_mutex;
int g_lib_users = 0;
bool g_lib_ok = false;

} // namespace

struct server_impl;
struct client_impl;

namespace
{
server_impl* g_server = nullptr;
client_impl* g_client = nullptr;

void on_status(SteamNetConnectionStatusChangedCallback_t* info);

bool lib_acquire()
{
    std::lock_guard<std::mutex> lock(g_lib_mutex);
    if (g_lib_users++ == 0)
    {
        SteamNetworkingErrMsg err;
        g_lib_ok = GameNetworkingSockets_Init(nullptr, err);
        if (!g_lib_ok)
        {
            GNS_LOG("! GNS: GameNetworkingSockets_Init failed: %s", err);
            return false;
        }
        ISteamNetworkingUtils* u = SteamNetworkingUtils();
        // Соединения по IP без сертификатов: так работает xrMPE (Steam не нужен).
        u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_IP_AllowWithoutAuth, 1);
        u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_TimeoutInitial, 15000);
        u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_TimeoutConnected, 20000);
        u->SetGlobalConfigValueInt32(k_ESteamNetworkingConfig_SendBufferSize, 4 * 1024 * 1024);
        u->SetGlobalCallback_SteamNetConnectionStatusChanged(&on_status);
        u->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Warning,
            [](ESteamNetworkingSocketsDebugOutputType, const char* msg) { GNS_LOG("* GNS: %s", msg); });
    }
    return g_lib_ok;
}

void lib_release()
{
    std::lock_guard<std::mutex> lock(g_lib_mutex);
    if (--g_lib_users == 0 && g_lib_ok)
    {
        GameNetworkingSockets_Kill();
        g_lib_ok = false;
    }
}

int send_flags(std::uint32_t dp_flags)
{
    // DPNSEND_GUARANTEED = 8 -- надёжно; остальное (NOCOMPLETE/NONSEQUENTIAL) -- без гарантий.
    int f = (dp_flags & 0x0008) ? k_nSteamNetworkingSend_Reliable : k_nSteamNetworkingSend_Unreliable;
    if (dp_flags & 0x0100)
        f |= k_nSteamNetworkingSend_NoNagle;
    return f;
}

void fill_stats(HSteamNetConnection conn, dp8::link_stats& out)
{
    SteamNetConnectionRealTimeStatus_t st{};
    if (!SteamNetworkingSockets()->GetConnectionRealTimeStatus(conn, &st, 0, nullptr))
        return;
    out.rtt_ms = std::uint32_t(st.m_nPing < 0 ? 0 : st.m_nPing);
    out.bytes_sent = 0;
    out.waiting = std::uint32_t(st.m_cbPendingReliable + st.m_cbPendingUnreliable);
    out.inflight = std::uint32_t(st.m_cbSentUnackedReliable);
}

dp8::address to_address(const SteamNetworkingIPAddr& a)
{
    dp8::address r;
    r.ip = a.GetIPv4();
    r.port = a.m_port;
    return r;
}

std::uint32_t now_ms()
{
    return std::uint32_t(
        std::chrono::duration_cast<std::chrono::milliseconds>(clock_t_::now().time_since_epoch()).count());
}

std::string cut(const char* s, size_t n)
{
    size_t len = 0;
    while (len < n && s[len])
        ++len;
    return std::string(s, len);
}
} // namespace

// ============================================================ server

struct conn_state
{
    bool established{};
    handshake hs{};
};

struct server_impl
{
    dp8::server_handler* handler{};
    dp8::app_desc desc;
    std::string password;
    HSteamListenSocket listen{ k_HSteamListenSocket_Invalid };
    HSteamNetPollGroup poll{ k_HSteamNetPollGroup_Invalid };
    std::atomic<bool> run{ false };
    std::thread worker;
    std::mutex mtx;
    std::map<HSteamNetConnection, conn_state> conns;
    connect_data_builder builder{};

    std::uint32_t established_count()
    {
        std::uint32_t n = 0;
        for (auto& c : conns)
            n += c.second.established;
        return n;
    }

    void drop(HSteamNetConnection c, int reason, const char* text)
    {
        SteamNetworkingSockets()->CloseConnection(c, reason, text, false);
    }

    void on_handshake(HSteamNetConnection c, conn_state& cs, const handshake& hs)
    {
        // Пароль сессии: пустой пароль -- без проверки.
        if (!password.empty() && cut(hs.pass, sizeof(hs.pass)) != password)
        {
            GNS_LOG("* [IPureServer] Password mismatch from conn %u", unsigned(c));
            drop(c, END_PASSWORD, "Password mismatch");
            conns.erase(c);
            return;
        }
        if (desc.max_players && established_count() >= desc.max_players)
        {
            drop(c, END_FULL, "Session full");
            conns.erase(c);
            return;
        }
        std::vector<std::uint8_t> payload = desc.app_reserved;
        payload.resize(DESCRIPTION_SIZE, 0);
        SteamNetworkingSockets()->SendMessageToConnection(
            c, payload.data(), uint32(payload.size()), k_nSteamNetworkingSend_Reliable, nullptr);
        cs.established = true;
        cs.hs = hs;
        std::vector<std::uint8_t> data;
        if (builder)
            data = builder(hs);
        else
            data.assign(reinterpret_cast<const std::uint8_t*>(&hs), reinterpret_cast<const std::uint8_t*>(&hs) + sizeof(hs));
        GNS_LOG("* [IPureServer] Connection finished %u", unsigned(c));
        handler->dp_create_player(std::uint32_t(c), std::u16string(), data.data(), std::uint32_t(data.size()));
    }

    void poll_messages()
    {
        SteamNetworkingMessage_t* msgs[64];
        const int n = SteamNetworkingSockets()->ReceiveMessagesOnPollGroup(poll, msgs, 64);
        for (int i = 0; i < n; ++i)
        {
            SteamNetworkingMessage_t* m = msgs[i];
            const HSteamNetConnection c = m->m_conn;
            const auto* data = static_cast<const std::uint8_t*>(m->m_pData);
            const std::uint32_t size = std::uint32_t(m->m_cbSize);
            std::unique_lock<std::mutex> lock(mtx);
            auto it = conns.find(c);
            if (it == conns.end())
            {
                m->Release();
                continue;
            }
            if (size == HANDSHAKE_SIZE && *reinterpret_cast<const std::uint32_t*>(data) == HANDSHAKE_MAGIC)
            {
                if (!it->second.established)
                {
                    handshake hs;
                    std::memcpy(&hs, data, sizeof(hs));
                    on_handshake(c, it->second, hs);
                }
                // Повтор рукопожатия от клиента, который не получил описание, уже принят -- молча.
            }
            else if (!it->second.established)
            {
                // Данные до рукопожатия не нужны.
            }
            else if (size > 65535)
            {
                GNS_LOG("!! [IPureServer] Client tried to send too BIG PACKET, conn %u", unsigned(c));
                drop(c, END_GENERIC, "Packet too big");
            }
            else if (size > 0)
            {
                lock.unlock();
                handler->dp_receive(std::uint32_t(c), data, size);
            }
            m->Release();
        }
    }

    void on_status_changed(SteamNetConnectionStatusChangedCallback_t* info)
    {
        const HSteamNetConnection c = info->m_hConn;
        const auto state = info->m_info.m_eState;
        const auto old = info->m_eOldState;
        if (info->m_info.m_hListenSocket == k_HSteamListenSocket_Invalid || info->m_info.m_hListenSocket != listen)
            return;
        if (state == k_ESteamNetworkingConnectionState_Connecting && old == k_ESteamNetworkingConnectionState_None)
        {
            std::string reply;
            const dp8::address from = to_address(info->m_info.m_addrRemote);
            GNS_LOG("* [IPureServer] Connection request from %s", from.to_string().c_str());
            if (!handler->dp_indicate_connect(from, reply))
            {
                drop(c, END_BANNED, reply.empty() ? "Banned by the Server" : reply.c_str());
                return;
            }
            if (SteamNetworkingSockets()->AcceptConnection(c) != k_EResultOK)
            {
                drop(c, END_GENERIC, "Already Closed");
                return;
            }
            if (!SteamNetworkingSockets()->SetConnectionPollGroup(c, poll))
            {
                drop(c, END_GENERIC, "Poll group Problem");
                return;
            }
            std::lock_guard<std::mutex> lock(mtx);
            conns[c] = conn_state();
        }
        else if (state == k_ESteamNetworkingConnectionState_ClosedByPeer ||
            state == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)
        {
            bool was = false;
            {
                std::lock_guard<std::mutex> lock(mtx);
                auto it = conns.find(c);
                if (it != conns.end())
                {
                    was = it->second.established;
                    conns.erase(it);
                }
            }
            SteamNetworkingSockets()->CloseConnection(c, 0, nullptr, false);
            if (was)
                handler->dp_destroy_player(std::uint32_t(c));
        }
    }

    void loop()
    {
        while (run)
        {
            SteamNetworkingSockets()->RunCallbacks();
            poll_messages();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

server::server() : m(new server_impl) {}
server::~server()
{
    close();
    delete m;
}

void server::set_connect_data_builder(connect_data_builder b) { m->builder = b; }

dp8::hresult server::host(const dp8::app_desc& desc, std::uint16_t port, dp8::server_handler* handler)
{
    if (!lib_acquire())
        return dp8::ERR_GENERIC;
    m->desc = desc;
    m->handler = handler;
    m->password.clear();
    for (char16_t c : desc.password)
        m->password.push_back(c < 0x80 ? char(c) : '?');
    SteamNetworkingIPAddr addr;
    addr.Clear();
    addr.m_port = port;
    g_server = m;
    m->listen = SteamNetworkingSockets()->CreateListenSocketIP(addr, 0, nullptr);
    if (m->listen == k_HSteamListenSocket_Invalid)
    {
        GNS_LOG("!! [IPureServer] Failed to listen on port %d", int(port));
        g_server = nullptr;
        lib_release();
        return dp8::ERR_GENERIC;
    }
    m->poll = SteamNetworkingSockets()->CreatePollGroup();
    GNS_LOG("~~ [IPureServer] Server listening on port %d", int(port));
    m->run = true;
    m->worker = std::thread([this] { m->loop(); });
    return dp8::OK;
}

void server::close()
{
    if (m->run.exchange(false) && m->worker.joinable())
        m->worker.join();
    if (m->listen != k_HSteamListenSocket_Invalid)
    {
        std::map<HSteamNetConnection, conn_state> conns;
        {
            std::lock_guard<std::mutex> lock(m->mtx);
            conns.swap(m->conns);
        }
        for (auto& c : conns)
            SteamNetworkingSockets()->CloseConnection(c.first, END_GENERIC, "Server closed", true);
        SteamNetworkingSockets()->CloseListenSocket(m->listen);
        m->listen = k_HSteamListenSocket_Invalid;
        if (m->poll != k_HSteamNetPollGroup_Invalid)
            SteamNetworkingSockets()->DestroyPollGroup(m->poll);
        m->poll = k_HSteamNetPollGroup_Invalid;
        g_server = nullptr;
        lib_release();
    }
}

dp8::hresult server::send_to(std::uint32_t dpnid, const void* data, std::uint32_t size, std::uint32_t flags)
{
    if (m->listen == k_HSteamListenSocket_Invalid)
        return dp8::ERR_NOCONNECTION;
    const EResult r = SteamNetworkingSockets()->SendMessageToConnection(
        HSteamNetConnection(dpnid), data, size, send_flags(flags), nullptr);
    return r == k_EResultOK ? dp8::OK : (r == k_EResultNoConnection ? dp8::ERR_INVALIDPLAYER : dp8::ERR_GENERIC);
}

dp8::hresult server::destroy_client(std::uint32_t dpnid, const void* reason, std::uint32_t size)
{
    std::string text;
    if (reason && size)
        text.assign(static_cast<const char*>(reason), strnlen(static_cast<const char*>(reason), size));
    SteamNetworkingSockets()->CloseConnection(HSteamNetConnection(dpnid), END_GENERIC, text.c_str(), true);
    return dp8::OK;
}

bool server::client_address(std::uint32_t dpnid, dp8::address& out) const
{
    SteamNetConnectionInfo_t info;
    if (!SteamNetworkingSockets()->GetConnectionInfo(HSteamNetConnection(dpnid), &info))
        return false;
    out = to_address(info.m_addrRemote);
    return true;
}

std::uint32_t server::send_queue(std::uint32_t dpnid) const
{
    SteamNetConnectionRealTimeStatus_t st{};
    if (!SteamNetworkingSockets()->GetConnectionRealTimeStatus(HSteamNetConnection(dpnid), &st, 0, nullptr))
        return 0;
    return std::uint32_t(st.m_cbPendingReliable + st.m_cbPendingUnreliable) ? 1 : 0;
}

bool server::stats(std::uint32_t dpnid, dp8::link_stats& out) const
{
    out = dp8::link_stats();
    SteamNetConnectionRealTimeStatus_t st{};
    if (!SteamNetworkingSockets()->GetConnectionRealTimeStatus(HSteamNetConnection(dpnid), &st, 0, nullptr))
        return false;
    fill_stats(HSteamNetConnection(dpnid), out);
    return true;
}

// ============================================================ client

struct client_impl
{
    dp8::client_handler* handler{};
    HSteamNetConnection conn{ k_HSteamNetConnection_Invalid };
    std::atomic<bool> run{ false };
    std::thread worker;
    std::atomic<int> state{ 0 }; // 0 нет, 1 соединяется, 2 установлено, 3 закрыто
    std::atomic<int> end_reason{ 0 };
    std::string end_debug;
    std::mutex mtx;
    dp8::address server_addr;
    std::string name = "Stalker", pass, computer;
    std::uint32_t pid{};
    bool desc_received{};
    std::vector<std::uint8_t> desc;

    void on_status_changed(SteamNetConnectionStatusChangedCallback_t* info)
    {
        if (info->m_hConn != conn)
            return;
        const auto s = info->m_info.m_eState;
        if (s == k_ESteamNetworkingConnectionState_Connected)
            state = 2;
        else if (s == k_ESteamNetworkingConnectionState_ClosedByPeer ||
            s == k_ESteamNetworkingConnectionState_ProblemDetectedLocally)
        {
            {
                std::lock_guard<std::mutex> lock(mtx);
                end_debug = info->m_info.m_szEndDebug;
            }
            end_reason = info->m_info.m_eEndReason;
            state = 3;
        }
    }

    void send_handshake()
    {
        handshake hs{};
        hs.magic = HANDSHAKE_MAGIC;
        hs.pid = pid;
        std::strncpy(hs.name, name.c_str(), sizeof(hs.name) - 1);
        std::strncpy(hs.pass, pass.c_str(), sizeof(hs.pass) - 1);
        std::strncpy(hs.computer, computer.c_str(), sizeof(hs.computer) - 1);
        SteamNetworkingSockets()->SendMessageToConnection(
            conn, &hs, sizeof(hs), k_nSteamNetworkingSend_Reliable, nullptr);
    }

    // Принять сообщения; true -- пришло описание игры.
    void receive(bool during_connect)
    {
        SteamNetworkingMessage_t* msgs[64];
        const int n = SteamNetworkingSockets()->ReceiveMessagesOnConnection(conn, msgs, 64);
        for (int i = 0; i < n; ++i)
        {
            SteamNetworkingMessage_t* m = msgs[i];
            const auto* data = static_cast<const std::uint8_t*>(m->m_pData);
            const std::uint32_t size = std::uint32_t(m->m_cbSize);
            if (!desc_received)
            {
                {
                    char hex[100]{};
                    for (std::uint32_t i = 0; i < size && i < 24; ++i)
                        std::snprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", data[i]);
                    GNS_LOG("* [IPureClient] до описания пришло %u байт: %s", unsigned(size), hex);
                }
                if (size == DESCRIPTION_SIZE)
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    desc.assign(data, data + size);
                    desc_received = true;
                }
            }
            else if (!during_connect && handler && size > 0)
                handler->dp_receive(data, size);
            m->Release();
        }
    }

    void loop()
    {
        while (run)
        {
            SteamNetworkingSockets()->RunCallbacks();
            receive(false);
            if (state == 3)
            {
                run = false;
                std::string text;
                {
                    std::lock_guard<std::mutex> lock(mtx);
                    text = end_debug;
                }
                if (handler)
                {
                    text.push_back('\0');
                    handler->dp_terminate(dp8::ERR_CONNECTIONLOST, reinterpret_cast<const std::uint8_t*>(text.data()),
                        std::uint32_t(text.size()));
                }
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
};

client::client() : m(new client_impl)
{
    char host[64]{};
    gethostname(host, sizeof(host) - 1);
    m->computer = host;
    m->pid = std::uint32_t(getpid());
}

client::~client()
{
    close();
    delete m;
}

void client::set_identity(const char* name, const char* pass, std::uint32_t pid)
{
    m->name = name ? name : "";
    m->pass = pass ? pass : "";
    m->pid = pid;
}

dp8::hresult client::bind(std::uint16_t) { return dp8::OK; }

dp8::hresult client::enum_hosts(const dp8::address&, const dp8::guid&, const void*, std::uint32_t, std::uint32_t,
    std::uint32_t, std::vector<dp8::enum_result>& out)
{
    out.clear();
    return dp8::OK;
}

dp8::hresult client::connect(const dp8::address& to, const dp8::app_desc& wanted, const std::u16string&, const void*,
    std::uint32_t, dp8::client_handler* handler, dp8::app_desc& session, std::string& reply)
{
    if (!lib_acquire())
        return dp8::ERR_GENERIC;
    m->handler = handler;
    m->pass.clear();
    for (char16_t c : wanted.password)
        m->pass.push_back(c < 0x80 ? char(c) : '?');
    m->server_addr = to;
    m->desc_received = false;
    m->state = 1;
    g_client = m;

    SteamNetworkingIPAddr addr;
    addr.Clear();
    addr.SetIPv4(to.ip, to.port);
    m->conn = SteamNetworkingSockets()->ConnectByIPAddress(addr, 0, nullptr);
    if (m->conn == k_HSteamNetConnection_Invalid)
    {
        g_client = nullptr;
        lib_release();
        return dp8::ERR_INVALIDHOSTADDRESS;
    }
    GNS_LOG("-- [IPureClient] Connecting to server at %s", to.to_string().c_str());

    const std::uint32_t t0 = now_ms();
    std::uint32_t last_hs = 0;
    bool hs_sent = false;
    dp8::hresult result = dp8::ERR_TIMEDOUT;
    while (now_ms() - t0 < 20000)
    {
        SteamNetworkingSockets()->RunCallbacks();
        if (m->state == 3)
        {
            const int reason = m->end_reason;
            {
                std::lock_guard<std::mutex> lock(m->mtx);
                reply = m->end_debug;
            }
            result = reason == END_PASSWORD ? dp8::ERR_INVALIDPASSWORD :
                reason == END_FULL          ? dp8::ERR_SESSIONFULL :
                reason == END_BANNED        ? dp8::ERR_HOSTREJECTEDCONNECTION :
                                              dp8::ERR_NOCONNECTION;
            break;
        }
        if (m->state == 2)
        {
            const std::uint32_t t = now_ms();
            if (!hs_sent || t - last_hs >= 2000)
            {
                m->send_handshake();
                hs_sent = true;
                last_hs = t;
            }
            m->receive(true);
            if (m->desc_received)
            {
                result = dp8::OK;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (result != dp8::OK)
    {
        SteamNetworkingSockets()->CloseConnection(m->conn, 0, nullptr, false);
        m->conn = k_HSteamNetConnection_Invalid;
        g_client = nullptr;
        lib_release();
        return result;
    }
    session = dp8::app_desc();
    {
        std::lock_guard<std::mutex> lock(m->mtx);
        session.app_reserved = m->desc;
    }
    session.max_players = wanted.max_players;
    m->run = true;
    m->worker = std::thread([this] { m->loop(); });
    return dp8::OK;
}

dp8::hresult client::send(const void* data, std::uint32_t size, std::uint32_t flags)
{
    if (m->conn == k_HSteamNetConnection_Invalid || m->state != 2)
        return dp8::ERR_CONNECTIONLOST;
    const EResult r =
        SteamNetworkingSockets()->SendMessageToConnection(m->conn, data, size, send_flags(flags), nullptr);
    return r == k_EResultOK ? dp8::OK : dp8::ERR_CONNECTIONLOST;
}

void client::close()
{
    m->run = false;
    if (m->worker.joinable())
        m->worker.join();
    if (m->conn != k_HSteamNetConnection_Invalid)
    {
        SteamNetworkingSockets()->CloseConnection(m->conn, 0, "Disconnected", true);
        m->conn = k_HSteamNetConnection_Invalid;
        g_client = nullptr;
        lib_release();
    }
    m->state = 0;
}

std::uint32_t client::send_queue() const
{
    SteamNetConnectionRealTimeStatus_t st{};
    if (m->conn == k_HSteamNetConnection_Invalid ||
        !SteamNetworkingSockets()->GetConnectionRealTimeStatus(m->conn, &st, 0, nullptr))
        return 0;
    return std::uint32_t(st.m_cbPendingReliable + st.m_cbPendingUnreliable) ? 1 : 0;
}

bool client::stats(dp8::link_stats& out) const
{
    out = dp8::link_stats();
    if (m->conn == k_HSteamNetConnection_Invalid)
        return false;
    fill_stats(m->conn, out);
    return true;
}

bool client::server_address(dp8::address& out) const
{
    if (m->conn == k_HSteamNetConnection_Invalid)
        return false;
    out = m->server_addr;
    return true;
}

namespace
{
void on_status(SteamNetConnectionStatusChangedCallback_t* info)
{
    if (g_server && info->m_info.m_hListenSocket != k_HSteamListenSocket_Invalid)
        g_server->on_status_changed(info);
    else if (g_client)
        g_client->on_status_changed(info);
}
} // namespace
} // namespace gns
