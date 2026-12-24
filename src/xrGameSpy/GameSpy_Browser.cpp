#include "stdafx.h"
#include "GameSpy_Browser.h"
#include "xrServerEntities/gametype_chooser.h"
#include "GameSpy_Keys.h"
#include "Common/object_broker.h"

#if defined(XR_PLATFORM_ANDROID)
#include <chrono>
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#define GAMETYPE_NAME_KEY 100
#define DEDICATED_KEY 101
#define G_USER_PASSWORD_KEY 135

namespace
{
void __cdecl SBCallback(ServerBrowser sb, SBCallbackReason reason, SBServer server, void* instance)
{
    CGameSpy_Browser* pGSBrowser = (CGameSpy_Browser*)instance;
    if (!pGSBrowser)
        return;
    switch (reason)
    {
    case sbc_serveradded: // a server was added to the list, may just have an IP & port at this point
    {
#ifdef _DEBUG
//.			Msg("sbc_serveradded");
#endif
        //			pGSBrowser->SortBrowserByPing();
        //			pGSBrowser->UpdateServerList();
    }
    break;
    case sbc_serverupdated: // server information has been updated - either basic or full information is now available
        // about this server
        {
#ifdef _DEBUG
//.			Msg("sbc_serverupdated");
#endif
            //			pGSBrowser->SortBrowserByPing();
            pGSBrowser->UpdateServerList();
        }
        break;
    case sbc_serverupdatefailed: // an attempt to retrieve information about this server, either directly or from the
        // master, failed
        {
#ifdef _DEBUG
//.			Msg("sbc_serverupdatefailed");
#endif
            //			pGSBrowser->OnUpdateFailed(server);
            //			pGSBrowser->SortBrowserByPing();
#if defined(XR_PLATFORM_ANDROID)
            pGSBrowser->RetryServerQuery(server);
#endif
            pGSBrowser->UpdateServerList();
        }
        break;
    case sbc_serverdeleted: // a server was removed from the list
    {
#ifdef _DEBUG
        Msg("sbc_serverdeleted");
#endif
        //			pGSBrowser->SortBrowserByPing();
        pGSBrowser->UpdateServerList();
    }
    break;
    case sbc_updatecomplete: // the server query engine is now idle
    {
#ifdef _DEBUG
//.			Msg("sbc_updatecomplete");
#endif
        //			pGSBrowser->SortBrowserByPing();
        pGSBrowser->UpdateServerList();
    }
    break;
    case sbc_queryerror: // the master returned an error string for the provided query
    {
#if defined(XR_PLATFORM_ANDROID)
        Msg("* xrGSB: ошибка запроса -- %s", ServerBrowserListQueryErrorA(sb));
#endif
#ifdef _DEBUG
        Msg("sbc_queryerror");
#endif
    }
    break;
    case sbc_serverchallengereceived: {
#ifdef _DEBUG
//.			Msg("sbc_serverchallengereceived");
#endif
    }
    break;
    default: { R_ASSERT2(0, "Unknown Callback Reason");
    }
    break;
    };
}
}

CGameSpy_Browser::CGameSpy_Browser(const SMasterListConfig& masterListCfg)
#ifdef CONFIG_PROFILE_LOCKS
    : m_refresh_lock(MUTEX_PROFILE_ID(CGameSpy_Browser::m_refresh_lock))
#endif // CONFIG_PROFILE_LOCKS
{
    m_pQR2 = NULL;
    m_pGSBrowser = NULL;
    m_pQR2 = xr_new<CGameSpy_QR2>();
    m_pQR2->RegisterAdditionalKeys();
    m_bTryingToConnectToMasterServer = false;
    m_bShowCMSErr = false;
    m_inited = false;
#if defined(XR_PLATFORM_ANDROID)
    m_gamename = masterListCfg.gamename;
#endif
    m_pGSBrowser = ServerBrowserNewA(masterListCfg.gamename, masterListCfg.gamename, masterListCfg.secretkey, 0,
        GAMESPY_BROWSER_MAX_UPDATES, QVERSION_QR2, SBFalse, SBCallback, this);
#if defined(XR_PLATFORM_ANDROID)
    m_pFetch = ServerBrowserNewA(masterListCfg.gamename, masterListCfg.gamename, masterListCfg.secretkey, 0,
        GAMESPY_BROWSER_MAX_UPDATES, QVERSION_QR2, SBFalse, SBCallback, this);
#endif
    if (!m_pGSBrowser)
    {
        Msg("! Unable to init Server Browser!");
    }
    //	else
    //		Msg("- GS Server Browser Inited!");
};

CGameSpy_Browser::~CGameSpy_Browser()
{
    Clear();
#if defined(XR_PLATFORM_ANDROID)
    if (m_lan_sock >= 0)
        close(m_lan_sock);
#endif

    delete_data(m_pQR2);
#if defined(XR_PLATFORM_ANDROID)
    if (m_pFetch)
    {
        ServerBrowserFree(m_pFetch);
        m_pFetch = nullptr;
    }
#endif
    if (m_pGSBrowser)
    {
        ServerBrowserFree(m_pGSBrowser);
        m_pGSBrowser = NULL;
    }
};

bool CGameSpy_Browser::Init(UpdateCallback updateCb)
{
    if (m_inited)
        Clear();
    onUpdate = updateCb;
    m_inited = true;
    return true;
};

void CGameSpy_Browser::Clear()
{
    onUpdate.clear();
    m_inited = false;
};

void CGameSpy_Browser::RefreshListInternet(const char* FilterStr)
{
    m_refresh_lock.Enter();
    static const u8 targetFields[] = {HOSTNAME_KEY, HOSTPORT_KEY, NUMPLAYERS_KEY, MAXPLAYERS_KEY, MAPNAME_KEY,
        GAMETYPE_KEY, GAMEVER_KEY, PASSWORD_KEY, G_USER_PASSWORD_KEY, DEDICATED_KEY, GAMETYPE_NAME_KEY};
    const int fieldCount = sizeof(targetFields) / sizeof(targetFields[0]);
#if defined(XR_PLATFORM_ANDROID)
    // Получив список, соединение с мастер-сервером закрыть: он держит одно
    // соединение с адреса, и открытое не пускало запрос следующего браузера.
    constexpr SBBool disconnect_on_complete = SBTrue;
#else
    constexpr SBBool disconnect_on_complete = SBFalse;
#endif
#if defined(XR_PLATFORM_ANDROID)
    ServerBrowserHalt(m_pFetch);
    ServerBrowserClear(m_pFetch);
    SBError error = ServerBrowserUpdateA(
        m_pFetch, onUpdate ? SBTrue : SBFalse, disconnect_on_complete, targetFields, fieldCount, FilterStr);
    m_bShowCMSErr = (error != sbe_noerror);
    Msg("* xrGSB %s: запрос к мастер-серверу -- %s", m_gamename, ServerBrowserErrorDescA(m_pFetch, error));
#else
    SBError error = ServerBrowserUpdateA(
        m_pGSBrowser, onUpdate ? SBTrue : SBFalse, disconnect_on_complete, targetFields, fieldCount, FilterStr);
    m_bShowCMSErr = (error != sbe_noerror);
#endif
    m_bTryingToConnectToMasterServer = false;

    m_refresh_lock.Leave();
}

GSUpdateStatus CGameSpy_Browser::RefreshList_Full(bool Local, const char* FilterStr)
{
    if (!m_pGSBrowser)
        return GSUpdateStatus::Success;

#if defined(XR_PLATFORM_ANDROID)
    // Прежний запрос к мастер-серверу ещё в потоке -- дождаться: браузер
    // GameSpy из двух потоков сразу трогать нельзя.
    m_refresh_lock.Enter();
    m_refresh_lock.Leave();
    m_net_queued = false;
    m_net_attempts = 0;
    m_net_next_try = 0;
    m_bShowCMSErr = false;
    if (!Local && m_list_internet && ServerBrowserCount(m_pGSBrowser) > 0)
    {
        // «Обновить всё» при готовом списке: известные серверы спросить
        // заново (игроки, пинг), а новый список -- в скрытом браузере.
        const int count = ServerBrowserCount(m_pGSBrowser);
        for (int i = 0; i < count; ++i)
            if (const SBServer server = ServerBrowserGetServer(m_pGSBrowser, i))
                ServerBrowserAuxUpdateServer(m_pGSBrowser, server, SBTrue, SBTrue);
        m_net_filter = FilterStr ? FilterStr : "";
        m_net_queued = true;
        return GSUpdateStatus::Success;
    }
    m_list_internet = !Local;
#endif
    const SBState state = ServerBrowserState(m_pGSBrowser);
    if ((state != sb_connected) && (state != sb_disconnected))
    {
        ServerBrowserHalt(m_pGSBrowser);
        Msg("xrGSB Refresh Stopped\n");
    }
    ServerBrowserClear(m_pGSBrowser);

    // do an update
    if (!Local)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Сам запрос уйдёт в свою очередь (StartMasterRequest); пока он идёт --
        // серверы из сохранённого списка, напрямую.
        m_net_filter = FilterStr ? FilterStr : "";
        m_net_queued = true;
        if (CacheLoad() > 0)
            return GSUpdateStatus::Success;
        return GSUpdateStatus::ConnectingToMaster;
#endif
        m_refresh_lock.Enter();
        m_refresh_lock.Leave();

        m_bTryingToConnectToMasterServer = true;

        xr_string filter{ FilterStr };
        Threading::SpawnThread("GS Internet Refresh", [this, filter]
        {
            RefreshListInternet(filter.c_str());
        });

        return GSUpdateStatus::ConnectingToMaster;
    }
    SBError error = ServerBrowserLANUpdate(m_pGSBrowser, onUpdate ? SBTrue : SBFalse, START_PORT_LAN, END_PORT_LAN);
    if (error != sbe_noerror)
    {
        Msg("! xrGSB Error - %s", ServerBrowserErrorDescA(m_pGSBrowser, error));
        return GSUpdateStatus::Unknown;
    }
#if defined(XR_PLATFORM_ANDROID)
    m_lan_started = now_ms();
    m_lan_repeats = 0;
    m_query_retries.clear();
    m_lan_found.clear();
    LanProbeSend();
#endif
    return GSUpdateStatus::Success;
};

#if defined(XR_PLATFORM_ANDROID)
u64 CGameSpy_Browser::now_ms()
{
    using namespace std::chrono;
    return u64(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

// Эхо-запрос QR2 на широковещательный адрес каждой подсети (Wi-Fi, точка
// доступа) -- на первые порты: сервер X-Ray занимает 5445 и следующие.
void CGameSpy_Browser::LanProbeSend()
{
    if (m_lan_sock < 0)
    {
        m_lan_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m_lan_sock < 0)
            return;
        int on = 1;
        setsockopt(m_lan_sock, SOL_SOCKET, SO_BROADCAST, &on, sizeof(on));
        fcntl(m_lan_sock, F_SETFL, fcntl(m_lan_sock, F_GETFL, 0) | O_NONBLOCK);
    }
    static constexpr u8 echo[] = { 0xFE, 0xFD, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00 };
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) != 0)
        return;
    for (ifaddrs* it = list; it; it = it->ifa_next)
    {
        if (!it->ifa_addr || it->ifa_addr->sa_family != AF_INET || !(it->ifa_flags & IFF_UP) ||
            !(it->ifa_flags & IFF_BROADCAST) || (it->ifa_flags & IFF_LOOPBACK) || !it->ifa_broadaddr)
            continue;
        sockaddr_in to = *reinterpret_cast<sockaddr_in*>(it->ifa_broadaddr);
        for (u16 port = START_PORT_LAN; port < START_PORT_LAN + 10; ++port)
        {
            to.sin_port = htons(port);
            sendto(m_lan_sock, echo, sizeof(echo), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
        }
    }
    freeifaddrs(list);
    m_lan_probe_until = now_ms() + 3000;
}

void CGameSpy_Browser::LanProbePoll()
{
    if (m_lan_sock < 0)
        return;
    u8 buffer[256];
    for (;;)
    {
        sockaddr_in from{};
        socklen_t len = sizeof(from);
        const ssize_t n = recvfrom(m_lan_sock, buffer, sizeof(buffer), 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (n <= 0)
            break;
        const u64 key = (u64(from.sin_addr.s_addr) << 16) | ntohs(from.sin_port);
        if (!m_lan_found.insert(key).second)
            continue;
        char ip[32];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof(ip));
        Msg("* xrGSB: в сети ответил сервер %s:%d", ip, int(ntohs(from.sin_port)));
        ServerBrowserAuxUpdateIPA(m_pGSBrowser, ip, ntohs(from.sin_port), SBFalse, SBTrue, SBTrue);
    }
    if (now_ms() > m_lan_probe_until)
    {
        close(m_lan_sock);
        m_lan_sock = -1;
    }
}

bool CGameSpy_Browser::MasterBusy() const
{
    return m_net_queued || m_bTryingToConnectToMasterServer ||
        (m_pFetch && ServerBrowserState(m_pFetch) == sb_listxfer);
}

static void cache_path(string_path& path, pcstr game)
{
    string64 name;
    xr_sprintf(name, "servers_%s.txt", game);
    FS.update_path(path, "$app_data_root$", name);
    for (char* c = path; *c; ++c)
        if (*c == '\\')
            *c = '/';
}

void CGameSpy_Browser::CacheSave()
{
    string_path path;
    cache_path(path, m_gamename);
    FILE* f = fopen(path, "w");
    if (!f)
        return;
    const int count = ServerBrowserCount(m_pGSBrowser);
    for (int i = 0; i < count; ++i)
        if (const SBServer server = ServerBrowserGetServer(m_pGSBrowser, i))
            if (const char* ip = SBServerGetPublicAddress(server))
                fprintf(f, "%s %u\n", ip, u32(SBServerGetPublicQueryPort(server)));
    fclose(f);
}

int CGameSpy_Browser::CacheLoad()
{
    string_path path;
    cache_path(path, m_gamename);
    FILE* f = fopen(path, "r");
    if (!f)
        return 0;
    int loaded = 0;
    char ip[64];
    unsigned port;
    while (fscanf(f, "%63s %u", ip, &port) == 2)
    {
        if (port && port < 65536)
        {
            ServerBrowserAuxUpdateIPA(m_pGSBrowser, ip, u16(port), SBFalse, SBTrue, SBTrue);
            ++loaded;
        }
    }
    fclose(f);
    Msg("* xrGSB %s: из сохранённого списка -- %d серверов", m_gamename, loaded);
    return loaded;
}

// Список от мастер-сервера пришёл в скрытый браузер.
void CGameSpy_Browser::FetchMerge()
{
    const int fetched = ServerBrowserCount(m_pFetch);
    if (ServerBrowserCount(m_pGSBrowser) == 0)
    {
        // Видимый пуст -- скрытый со всеми подробностями от мастер-сервера
        // становится видимым как есть.
        std::swap(m_pGSBrowser, m_pFetch);
        ServerBrowserClear(m_pFetch);
        Msg("* xrGSB %s: список от мастер-сервера -- %d", m_gamename, fetched);
    }
    else
    {
        int added = 0;
        for (int i = 0; i < fetched; ++i)
        {
            const SBServer server = ServerBrowserGetServer(m_pFetch, i);
            if (!server)
                continue;
            const char* ip = SBServerGetPublicAddress(server);
            const unsigned short port = SBServerGetPublicQueryPort(server);
            bool known = false;
            const int count = ServerBrowserCount(m_pGSBrowser);
            for (int k = 0; k < count && !known; ++k)
            {
                const SBServer have = ServerBrowserGetServer(m_pGSBrowser, k);
                known = have && SBServerGetPublicInetAddress(have) == SBServerGetPublicInetAddress(server) &&
                    SBServerGetPublicQueryPort(have) == port;
            }
            if (!known && ip)
            {
                ServerBrowserAuxUpdateIPA(m_pGSBrowser, ip, port, SBFalse, SBTrue, SBTrue);
                ++added;
            }
        }
        ServerBrowserClear(m_pFetch);
        Msg("* xrGSB %s: список от мастер-сервера -- %d, новых %d", m_gamename, fetched, added);
    }
    CacheSave();
    UpdateServerList();
}

void CGameSpy_Browser::StartMasterRequest()
{
    m_net_queued = false;
    ++m_net_attempts;
    m_net_started = now_ms();
    m_bTryingToConnectToMasterServer = true;
    Threading::SpawnThread("GS Internet Refresh", [this]
    {
        RefreshListInternet(m_net_filter.c_str());
    });
}

// Сервер ответил на поиск, но запрос подробностей (имя, карта, игроки)
// потерялся -- без них список сервер не показывает. До трёх повторов.
void CGameSpy_Browser::RetryServerQuery(void* server)
{
    const SBServer s = static_cast<SBServer>(server);
    const u64 key = (u64(SBServerGetPublicInetAddress(s)) << 16) | SBServerGetPublicQueryPort(s);
    int& tries = m_query_retries[key];
    if (tries >= 3)
        return;
    ++tries;
    Msg("* xrGSB: сервер %s:%d не ответил на запрос, повтор %d", SBServerGetPublicAddress(s),
        int(SBServerGetPublicQueryPort(s)), tries);
    ServerBrowserAuxUpdateServer(m_pGSBrowser, s, SBTrue, SBTrue);
}
#endif

void CGameSpy_Browser::CallBack_OnUpdateCompleted()
{
    int NumServers = ServerBrowserCount(m_pGSBrowser);

    ServerInfo NewServerInfo;
    for (int i = 0; i < NumServers; i++)
    {
        void* pServer = ServerBrowserGetServer(m_pGSBrowser, i);
        ReadServerInfo(&NewServerInfo, pServer);
    }
};

int CGameSpy_Browser::GetServersCount() { return ServerBrowserCount(m_pGSBrowser); };
void CGameSpy_Browser::GetServerInfoByIndex(ServerInfo* pServerInfo, int idx)
{
    void* pServer = GetServerByIndex(idx);
    ReadServerInfo(pServerInfo, pServer);
    pServerInfo->Index = idx;
}

void* CGameSpy_Browser::GetServerByIndex(int index) { return ServerBrowserGetServer(m_pGSBrowser, index); }
bool CGameSpy_Browser::GetBool(void* srv, int keyId, bool defaultValue)
{
    const char* key = m_pQR2->RegisteredKey(keyId);
    return SBServerGetBoolValueA(SBServer(srv), key, defaultValue ? SBTrue : SBFalse) == SBTrue;
}

int CGameSpy_Browser::GetInt(void* srv, int keyId, int defaultValue)
{
    const char* key = m_pQR2->RegisteredKey(keyId);
    return SBServerGetIntValueA(SBServer(srv), key, defaultValue);
}

float CGameSpy_Browser::GetFloat(void* srv, int keyId, float defaultValue)
{
    const char* key = m_pQR2->RegisteredKey(keyId);
    return float(SBServerGetFloatValueA(SBServer(srv), key, defaultValue));
}

const char* CGameSpy_Browser::GetString(void* srv, int keyId, const char* defaultValue)
{
    const char* key = m_pQR2->RegisteredKey(keyId);
    return SBServerGetStringValueA(SBServer(srv), key, defaultValue);
}

void CGameSpy_Browser::ReadServerInfo(ServerInfo* pServerInfo, void* gsServer)
{
    auto pServer = static_cast<SBServer>(gsServer);
    if (!pServer || !pServerInfo)
        return;
    xr_sprintf(pServerInfo->m_Address, "%s:%d", SBServerGetPublicAddress(pServer), SBServerGetPublicQueryPort(pServer));
    xr_sprintf(pServerInfo->m_HostName, "%s", SBServerGetPublicAddress(pServer));
    xr_sprintf(pServerInfo->m_ServerName, "%s", GetString(pServer, HOSTNAME_KEY, pServerInfo->m_HostName));
    xr_sprintf(pServerInfo->m_SessionName, "%s", GetString(pServer, MAPNAME_KEY, "Unknown"));
    xr_sprintf(pServerInfo->m_ServerGameType, "%s", GetString(pServer, GAMETYPE_KEY, "Unknown"));
    pServerInfo->m_bPassword = GetBool(pServer, PASSWORD_KEY);
    pServerInfo->m_bUserPass = GetBool(pServer, G_USER_PASSWORD_KEY);
    pServerInfo->m_Ping = (s16)(SBServerGetPing(pServer) & 0xffff);
    pServerInfo->m_ServerNumPlayers = (s16)GetInt(pServer, NUMPLAYERS_KEY, 0);
    pServerInfo->m_ServerMaxPlayers = (s16)GetInt(pServer, MAXPLAYERS_KEY, 32);
    xr_sprintf(pServerInfo->m_ServerUpTime, "%s", GetString(pServer, SERVER_UP_TIME_KEY, "Unknown"));
    pServerInfo->m_ServerNumTeams = (s16)GetInt(pServer, NUMTEAMS_KEY, 0);
    pServerInfo->m_Port = (s16)GetInt(pServer, HOSTPORT_KEY, 0);
    pServerInfo->m_HPort = (s16)SBServerGetPublicQueryPort(pServer);
    pServerInfo->m_bDedicated = GetBool(pServer, DEDICATED_KEY);
    pServerInfo->m_GameType = (u8)GetInt(pServer, GAMETYPE_NAME_KEY, 0);
    if (pServerInfo->m_GameType == 0)
    {
        pServerInfo->m_GameType = ParseStringToGameType(pServerInfo->m_ServerGameType);
    }
    xr_sprintf(pServerInfo->m_ServerVersion, "%s", GetString(pServer, GAMEVER_KEY, "--"));

    //--------- Read Game Infos ---------------------------//
    pServerInfo->m_aPlayers.clear();
    pServerInfo->m_aTeams.clear();
    //-------------------------------------------------------//
    if (SBServerHasFullKeys(pServer) == SBFalse)
        return;

    pServerInfo->MaxPing = GetInt(pServer, G_MAX_PING_KEY);
    pServerInfo->MapRotation = GetBool(pServer, G_MAP_ROTATION_KEY);
    pServerInfo->VotingEnabled = GetBool(pServer, G_VOTING_ENABLED_KEY);
    pServerInfo->SpectratorModes = GetInt(pServer, G_SPECTATOR_MODES_KEY);
    if (pServerInfo->m_GameType == eGameIDDeathmatch || pServerInfo->m_GameType == eGameIDTeamDeathmatch)
        pServerInfo->FragLimit = GetInt(pServer, G_FRAG_LIMIT_KEY);
    pServerInfo->TimeLimit = GetFloat(pServer, G_TIME_LIMIT_KEY);
    pServerInfo->DamageBlockTime = GetFloat(pServer, G_DAMAGE_BLOCK_TIME_KEY);
    if (pServerInfo->DamageBlockTime != 0)
        pServerInfo->DamageBlockIndicators = GetBool(pServer, G_DAMAGE_BLOCK_INDICATOR_KEY);
    pServerInfo->AnomaliesEnabled = GetBool(pServer, G_ANOMALIES_ENABLED_KEY);
    if (pServerInfo->AnomaliesEnabled)
        pServerInfo->AnomaliesTime = GetFloat(pServer, G_ANOMALIES_TIME_KEY);
    pServerInfo->ForceRespawn = GetFloat(pServer, G_FORCE_RESPAWN_KEY);
    pServerInfo->WarmUp = GetFloat(pServer, G_WARM_UP_TIME_KEY);
    if (pServerInfo->m_GameType == eGameIDTeamDeathmatch || pServerInfo->m_GameType == eGameIDArtefactHunt ||
        pServerInfo->m_GameType == eGameIDCaptureTheArtefact)
    {
        pServerInfo->AutoTeamBalance = GetBool(pServer, G_AUTO_TEAM_BALANCE_KEY);
        pServerInfo->AutoTeamSwap = GetBool(pServer, G_AUTO_TEAM_SWAP_KEY);
        pServerInfo->FriendlyIndicators = GetBool(pServer, G_FRIENDLY_INDICATORS_KEY);
        pServerInfo->FriendlyNames = GetBool(pServer, G_FRIENDLY_NAMES_KEY);
        pServerInfo->FriendlyFire = GetFloat(pServer, G_FRIENDLY_FIRE_KEY);
    };

    if (pServerInfo->m_GameType == eGameIDArtefactHunt || pServerInfo->m_GameType == eGameIDCaptureTheArtefact)
    {
        pServerInfo->ArtefactCount = GetInt(pServer, G_ARTEFACTS_COUNT_KEY);
        pServerInfo->ArtefactStayTime = GetFloat(pServer, G_ARTEFACT_STAY_TIME_KEY);
        pServerInfo->ArtefactRespawnTime = GetFloat(pServer, G_ARTEFACT_RESPAWN_TIME_KEY);
        int reinf = atoi(GetString(pServer, G_REINFORCEMENT_KEY, "0"));
        switch (reinf)
        {
        case -1: pServerInfo->Reinforcement = -1; break;
        case 0: pServerInfo->Reinforcement = 0; break;
        default: pServerInfo->Reinforcement = GetFloat(pServer, G_REINFORCEMENT_KEY); break;
        }
        pServerInfo->ShieldedBases = GetBool(pServer, G_SHIELDED_BASES_KEY);
        pServerInfo->ReturnPlayers = GetBool(pServer, G_RETURN_PLAYERS_KEY);
        pServerInfo->BearerCantSprint = GetBool(pServer, G_BEARER_CANT_SPRINT_KEY);
    }
    //--------- Read Players Info -------------------------//
    for (int i = 0; i < pServerInfo->m_ServerNumPlayers; i++)
    {
        PlayerInfo PInfo;
        snprintf(
            PInfo.Name, sizeof(PInfo.Name) - 1, "%s", SBServerGetPlayerStringValueA(pServer, i, "player", "Unknown"));
        PInfo.Name[sizeof(PInfo.Name) - 1] = 0;
        PInfo.Frags = s16(SBServerGetPlayerIntValueA(pServer, i, "score", 0));
        PInfo.Deaths = u16(SBServerGetPlayerIntValueA(pServer, i, "deaths", 0));
        PInfo.Rank = u8(SBServerGetPlayerIntValueA(pServer, i, "skill", 0));
        PInfo.Team = u8(SBServerGetPlayerIntValueA(pServer, i, "team", 0));
        PInfo.Spectator = (SBServerGetPlayerIntValueA(pServer, i, "spectator", 1)) != 0;
        PInfo.Artefacts = u8(SBServerGetPlayerIntValueA(pServer, i, "artefacts", 0));

        pServerInfo->m_aPlayers.push_back(PInfo);
    };
    //----------- Read Team Info ---------------------------//
    if (pServerInfo->m_GameType == eGameIDTeamDeathmatch || pServerInfo->m_GameType == eGameIDArtefactHunt ||
        pServerInfo->m_GameType == eGameIDCaptureTheArtefact)
    {
        for (int i = 0; i < pServerInfo->m_ServerNumTeams; i++)
        {
            TeamInfo TI;
            TI.Score = u8(SBServerGetTeamIntValueA(pServer, i, "t_score", 0));
            pServerInfo->m_aTeams.push_back(TI);
        }
    }
};

void CGameSpy_Browser::RefreshQuick(int Index)
{
    SBServer pServer = ServerBrowserGetServer(m_pGSBrowser, Index);
    if (!pServer)
        return;
    ServerInfo xServerInfo;
    ReadServerInfo(&xServerInfo, pServer);
    ServerBrowserAuxUpdateServer(m_pGSBrowser, pServer, SBFalse, SBTrue);
};

bool CGameSpy_Browser::CheckDirectConnection(int Index)
{
    SBServer pServer = ServerBrowserGetServer(m_pGSBrowser, Index);
    if (!pServer)
        return false;
    SBBool res = SBServerDirectConnect(pServer);
    return res == SBTrue;
};

void CGameSpy_Browser::OnUpdateFailed(void* server)
{
    ServerBrowserRemoveServer(m_pGSBrowser, static_cast<SBServer>(server));
}

GSUpdateStatus CGameSpy_Browser::Update()
{
#if defined(XR_PLATFORM_ANDROID)
    // Пока поток запроса к мастер-серверу соединяется, браузер его: список
    // в это время меняет состояние и буферы.
    if (m_bTryingToConnectToMasterServer)
        return GSUpdateStatus::ConnectingToMaster;
    if (const SBError think_error = ServerBrowserThink(m_pGSBrowser))
        Msg("* xrGSB %s: %s", m_gamename, ServerBrowserErrorDescA(m_pGSBrowser, think_error));
    if (m_net_attempts && !m_net_queued)
        ServerBrowserThink(m_pFetch);

    // Запрос к мастер-серверу ушёл, а список не пришёл (или соединиться не
    // вышло) -- ещё раз. Мастер-сервер отвечает либо за 0,2 с, либо никогда;
    // запросы с одного адреса чаще раза в несколько секунд он не слушает
    // (замер 27.09: при повторах подряд -- ни одного ответа за 50 с), поэтому
    // пауза перед повтором растёт. Видимый список при этом не трогается.
    if (m_net_attempts && !m_net_queued)
    {
        const SBState state = ServerBrowserState(m_pFetch);
        const int fetched = ServerBrowserCount(m_pFetch);
        const bool silent = state == sb_listxfer && fetched == 0 && now_ms() - m_net_started > 3000;
        if (fetched > 0 && state != sb_listxfer)
        {
            FetchMerge();
            m_net_attempts = 0;
        }
        else if (silent || m_bShowCMSErr)
        {
            Msg("* xrGSB %s: мастер-сервер %s, попытка %d", m_gamename, silent ? "молчит" : "недоступен", m_net_attempts);
            ServerBrowserHalt(m_pFetch);
            if (m_net_attempts < 12)
            {
                m_bShowCMSErr = false;
                m_net_queued = true;
                m_net_next_try = now_ms() + u64(std::min(15000 + 5000 * m_net_attempts, 45000));
            }
            else
            {
                // Сообщать о недоступности -- только если показать нечего.
                m_bShowCMSErr = ServerBrowserCount(m_pGSBrowser) == 0;
                m_net_attempts = 0;
            }
        }
        else if (state != sb_listxfer && fetched == 0 && now_ms() - m_net_started > 3000)
            m_net_attempts = 0; // мастер-сервер ответил пустым списком
    }
#else
    ServerBrowserThink(m_pGSBrowser);
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Ещё три широковещательных запроса за время поиска: новые серверы
    // добавляются (сервер узнаётся по адресу и порту). Повтор -- только своим
    // эхо-запросом: ServerBrowserLANUpdate останавливает движок запросов, и
    // запрос подробностей у уже найденного сервера обрывался насовсем --
    // сервер был в списке без имени и порта и не показывался. Кто подробностей
    // не прислал, того спросить ещё раз.
    if (m_lan_started && now_ms() - m_lan_started > u64(700 * (m_lan_repeats + 1)))
    {
        ++m_lan_repeats;
        LanProbeSend();
        const int count = ServerBrowserCount(m_pGSBrowser);
        for (int i = 0; i < count; ++i)
        {
            const SBServer server = ServerBrowserGetServer(m_pGSBrowser, i);
            if (server && SBServerHasFullKeys(server) != SBTrue)
                ServerBrowserAuxUpdateServer(m_pGSBrowser, server, SBTrue, SBTrue);
        }
        if (m_lan_repeats >= 3)
            m_lan_started = 0;
    }
    LanProbePoll();
#endif
    if (m_bTryingToConnectToMasterServer)
        return GSUpdateStatus::ConnectingToMaster;
#if defined(XR_PLATFORM_ANDROID)
    if ((m_net_queued || m_net_attempts) && ServerBrowserCount(m_pGSBrowser) == 0)
        return GSUpdateStatus::ConnectingToMaster;
#endif
    if (m_bShowCMSErr)
    {
        m_bShowCMSErr = false;
        return GSUpdateStatus::MasterUnreachable;
    }
    return GSUpdateStatus::Success;
};

void CGameSpy_Browser::UpdateServerList()
{
    if (onUpdate)
        onUpdate(this);
}

void CGameSpy_Browser::SortBrowserByPing() { ServerBrowserSortA(m_pGSBrowser, SBTrue, "ping", sbcm_int); }
bool CGameSpy_Browser::HasAllKeys(int Index)
{
    SBServer pServer = ServerBrowserGetServer(m_pGSBrowser, Index);
    if (!pServer)
        return true;
    ServerInfo xServerInfo;
    ReadServerInfo(&xServerInfo, pServer);
    //	xrGS_ServerBrowserAuxUpdateServer(m_pGSBrowser, pServer, SBFalse, SBTrue);
    return (SBServerHasFullKeys(pServer) == SBTrue);
};
