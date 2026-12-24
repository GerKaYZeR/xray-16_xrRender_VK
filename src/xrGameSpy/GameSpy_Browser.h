#pragma once
#include "xrGameSpy/xrGameSpy.h"
#include "xrCore/Threading/Lock.hpp"
#include "xrCore/_std_extensions.h"

class CServerList;
class CGameSpy_QR2;

struct GameInfo
{
    shared_str InfoName;
    shared_str InfoData;
    GameInfo(LPCSTR Name, LPCSTR Data)
    {
        InfoName._set(Name);
        InfoData._set(Data);
    };
};

struct PlayerInfo
{
    string128 Name;
    s16 Frags;
    u16 Deaths;
    u8 Rank;
    u8 Team;
    bool Spectator;
    u8 Artefacts;
};

struct TeamInfo
{
    u8 Score;
};

struct ServerInfo
{
    //	SBServer pSBServer;
    string128 m_Address;
    string128 m_HostName;
    string128 m_ServerName;
    string128 m_SessionName;
    string128 m_ServerGameType;
    string128 m_ServerVersion;
    u32 m_GameType;

    s16 m_ServerNumPlayers;
    s16 m_ServerMaxPlayers;
    string128 m_ServerUpTime;
    s16 m_ServerNumTeams;
    bool m_bDedicated;
    bool m_bFFire;
    s16 m_s16FFire;
    bool m_bPassword;
    bool m_bUserPass;
    s16 m_Ping;
    s16 m_Port, m_HPort;
    int MaxPing;
    bool MapRotation;
    bool VotingEnabled;
    int SpectratorModes;
    int FragLimit;
    float TimeLimit;
    float DamageBlockTime;
    bool DamageBlockIndicators;
    bool AnomaliesEnabled;
    float AnomaliesTime;
    float ForceRespawn;
    float WarmUp;
    bool AutoTeamBalance;
    bool AutoTeamSwap;
    bool FriendlyIndicators;
    bool FriendlyNames;
    float FriendlyFire;
    int ArtefactCount;
    float ArtefactStayTime;
    float ArtefactRespawnTime;
    float Reinforcement;
    bool ShieldedBases;
    bool ReturnPlayers;
    bool BearerCantSprint;

    xr_vector<PlayerInfo> m_aPlayers;
    xr_vector<TeamInfo> m_aTeams;

    int Index;

    ServerInfo(){};
    ServerInfo(string128 NewAddress) { xr_strcpy(m_Address, NewAddress); };
    bool operator==(LPCSTR Address)
    {
        int res = xr_strcmp(m_Address, Address);
        return res == 0;
    };
};

enum class GSUpdateStatus
{
    Success,
    ConnectingToMaster,
    MasterUnreachable,
    OutOfService,
    Unknown
};

struct _ServerBrowser;

class XRGAMESPY_API CGameSpy_Browser
{
public:
    using UpdateCallback = fastdelegate::FastDelegate<void(CGameSpy_Browser*)>;

    struct SMasterListConfig
    {
        pcstr gamename;
        pcstr secretkey;
    };

private:
    //	string16	m_SecretKey;
    _ServerBrowser* m_pGSBrowser;
    CGameSpy_QR2* m_pQR2;
    UpdateCallback onUpdate;

    void ReadServerInfo(ServerInfo* pServerInfo, void* pServer);

    bool m_bTryingToConnectToMasterServer;
    bool m_bShowCMSErr;
    bool m_inited;

    Lock m_refresh_lock;

#if defined(XR_PLATFORM_ANDROID)
    // Поиск в локальной сети по Wi-Fi: широковещательный запрос и запрос
    // подробностей у сервера уходят по одному разу, без подтверждения.
    // Потерялся -- сервера нет в списке. Повторяем то и другое.
    u64 m_lan_started{};
    int m_lan_repeats{};
    xr_map<u64, int> m_query_retries;
    static u64 now_ms();

    // Свой поиск по широковещательному адресу подсети. GameSpy шлёт запрос на
    // 255.255.255.255, а телефон с мобильным интернетом отправляет такой пакет
    // по маршруту по умолчанию -- в сотовую сеть, не в Wi-Fi. Ответившие
    // сервера добавляются в список через ServerBrowserAuxUpdateIP.
    int m_lan_sock{ -1 };
    u64 m_lan_probe_until{};
    xr_set<u64> m_lan_found;

    // Мастер-сервер (gamegsc.com) из одновременных запросов списка с одного
    // адреса отвечает обычно на один, остальные висят без ответа. Браузеров
    // три (ЗП, ЧН, ТЧ) -- запросы идут по очереди (очередь ведёт
    // CGameSpy_BrowsersWrapper), промолчавший запрос повторяется.
    xr_string m_net_filter;
    pcstr m_gamename{};
    bool m_net_queued{};
    int m_net_attempts{};
    u64 m_net_started{};
    u64 m_net_next_try{};
    void LanProbeSend();
    void LanProbePoll();

    // Мастер-сервер (один адрес на все игры) отвечает на запрос списка через
    // раз, а чаще одного раза в несколько секунд с адреса -- не отвечает вовсе.
    // Поэтому запрос идёт в отдельный, скрытый браузер: видимый список не
    // стирается ни при «Обновить всё», ни при молчании мастер-сервера. Пришёл
    // список -- новые серверы добавляются в видимый (или скрытый становится
    // видимым, если видимый пуст).
    _ServerBrowser* m_pFetch{};
    bool m_list_internet{};
    void FetchMerge();
    // Последний список от мастер-сервера -- на диске (servers_<игра>.txt в
    // папке данных): при входе серверы из него опрашиваются напрямую, даже
    // если мастер-сервер молчит (он бывает недоступен минутами).
    void CacheSave();
    int CacheLoad();

public:
    void RetryServerQuery(void* server);

private:
#endif

public:
    CGameSpy_Browser(const SMasterListConfig& masterListCfg);
    ~CGameSpy_Browser();

    bool Init(UpdateCallback updateCb);
    void Clear();

    GSUpdateStatus RefreshList_Full(bool Local, const char* FilterStr = "");
    void RefreshQuick(int Index);
    bool HasAllKeys(int Index);
    bool CheckDirectConnection(int Index);

    void CallBack_OnUpdateCompleted();

    int GetServersCount();
    void GetServerInfoByIndex(ServerInfo* pServerInfo, int idx);
    void* GetServerByIndex(int id);
#if defined(XR_PLATFORM_ANDROID)
    bool MasterQueued() const { return m_net_queued; }
    bool MasterReady() const { return m_net_queued && now_ms() >= m_net_next_try; }
    bool MasterBusy() const;
    void StartMasterRequest();
#endif
    bool GetBool(void* srv, int keyId, bool defaultValue = false);
    int GetInt(void* srv, int keyId, int defaultValue = 0);
    float GetFloat(void* srv, int keyId, float defaultValue = 0.0f);
    const char* GetString(void* srv, int keyId, const char* defaultValue = nullptr);

    void OnUpdateFailed(void* server);
    GSUpdateStatus Update();

    void UpdateServerList();
    void SortBrowserByPing();

    void RefreshListInternet(const char* FilterStr);
};
