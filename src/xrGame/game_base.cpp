#include "pch_script.h"
#include "game_base.h"
#include "ai_space.h"
#include "xrScriptEngine/script_engine.hpp"
#include "Level.h"
#include "xrMessages.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrNetServer/NET_Messages.h"
#endif

u64 g_qwStartGameTime = 12 * 60 * 60 * 1000;
float g_fTimeFactor = 10;
u64 g_qwEStartGameTime = 12 * 60 * 60 * 1000;

EGameIDs ParseStringToGameType(LPCSTR str);

game_PlayerState::game_PlayerState(NET_Packet* account_info)
{
    skin = 0;
    m_online_time = 0;
    team = 0;
    money_for_round = 0;

    experience_Real = 0;
    rank = 0;
    af_count = 0;
    experience_New = 0;

    flags__ = 0;
    m_bCurrentVoteAgreed = 2;
    RespawnTime = 0;
    m_bPayForSpawn = false;

    clear();

    if (account_info)
    {
        net_Import(*account_info);
    }
    else
    {
        if (GEnv.isDedicatedServer)
        {
            setFlag(GAME_PLAYER_FLAG_SKIP);
        }
        else
        {
            m_account.load_account();
        }
    }
}

void game_PlayerState::clear()
{
    m_iRivalKills = 0;
    m_iSelfKills = 0;
    m_iTeamKills = 0;
    m_iKillsInRowCurr = 0;
    m_iKillsInRowMax = 0;
    m_iDeaths = 0;
    lasthitter = 0;
    lasthitweapon = 0;
    experience_Real = 0;
    rank = 0;
    af_count = 0;
    experience_New = 0;
    pItemList.clear();
    pSpawnPointsList.clear();
    m_s16LastSRoint = -1;
    LastBuyAcount = 0;
    m_bClearRun = false;
    DeathTime = 0;
    mOldIDs.clear();
    money_added = 0;
    m_aBonusMoney.clear();
    m_player_ip = "";
    m_player_digest = "";
}

game_PlayerState::~game_PlayerState()
{
    pItemList.clear();
    pSpawnPointsList.clear();
};

bool game_PlayerState::testFlag(u16 f) const { return !!(flags__ & f); }
void game_PlayerState::setFlag(u16 f) { flags__ |= f; }
void game_PlayerState::resetFlag(u16 f) { flags__ &= ~(f); }
#if defined(XR_PLATFORM_ANDROID)
// xrMPE: у игрока в пакетах ПК-мода (по дампу его клиента) после времени смерти -- ещё 3 байта (0, 0, 0xff),
// а после блока аккаунта -- ещё 8 байт. Вариант: 0 -- как в OpenXRay, 1 -- 3 байта только перед аккаунтом
// (в полном состоянии), 2 -- 3 байта всегда. Переключается консолью xrmpe_ps_variant.
int g_xrmpe_ps_variant = 2;
static void xrmpe_ps_write_extra3(NET_Packet& P)
{
    P.w_u8(0);
    P.w_u8(0);
    P.w_u8(0xff);
}
static void xrmpe_ps_read_extra3(NET_Packet& P)
{
    P.r_u8();
    P.r_u8();
    P.r_u8();
}
#endif

void game_PlayerState::net_Export(NET_Packet& P, BOOL Full)
{
#if defined(XR_PLATFORM_ANDROID)
    // Раскладка ПК-мода xrMPE (по дизассемблеру и дампам его сервера): u16 признак полного (бит 0), u8 команда,
    // 4×s16, s32 деньги, u8 ранг, u16 флаги, u16 пинг, u16 id, s8 скин, u8 голос, u16 ?, u32 время, u8 ?, [аккаунт].
    // У OpenXRay: u8 признак, af_count вместо второго байта признака -- байты сдвигали деньги и "смерти" (счётчик -6144),
    // ПК-клиент показывал "Игра окончена".
    const bool mpe = g_xrmpe_mode && g_xrmpe_ps_variant >= 2;
#else
    const bool mpe = false;
#endif
    if (mpe)
        P.w_u16(Full ? 1 : 0);
    else
        P.w_u8(Full ? 1 : 0);

    P.w_u8(team);
    P.w_s16(m_iRivalKills);
    P.w_s16(m_iSelfKills);
    P.w_s16(m_iTeamKills);
    P.w_s16(m_iDeaths);
    P.w_s32(money_for_round);
    P.w_u8(rank);
    if (!mpe)
        P.w_u8(af_count);
#if defined(XR_PLATFORM_ANDROID)
    {
        // Игрок-наблюдатель до спавна у нас помечен "мёртвым"; ПК-мод кооператива видит это как гибель
        // персонажа ("Игра окончена: один из персонажей погиб"). Наблюдатель ещё не умер.
        u16 f = flags__;
        if (g_xrmpe_mode && (f & GAME_PLAYER_FLAG_SPECTATOR))
            f &= u16(~(GAME_PLAYER_FLAG_VERY_VERY_DEAD | GAME_PLAYER_FLAG_SPECTATOR));
        P.w_u16(f);
    }
#else
    P.w_u16(flags__);
#endif
    P.w_u16(ping);

    P.w_u16(GameID);
    P.w_s8(skin);
    P.w_u8(m_bCurrentVoteAgreed);

#if defined(XR_PLATFORM_ANDROID)
    if (mpe)
        P.w_u16(0);
    // варианты 3/4/5: время смерти -- 0 / 0xFFFFFFFF / время со старта; у сервера ПК -- время со старта
    if (g_xrmpe_mode && g_xrmpe_ps_variant == 3)
        P.w_u32(0);
    else if (g_xrmpe_mode && g_xrmpe_ps_variant == 4)
        P.w_u32(0xffffffff);
    else if (g_xrmpe_mode && g_xrmpe_ps_variant == 5)
        P.w_u32(Device.dwTimeGlobal);
    else
#endif
    P.w_u32(Device.dwTimeGlobal - DeathTime);
#if defined(XR_PLATFORM_ANDROID)
    if (mpe)
        P.w_u8(0xff);
#endif
    if (Full)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            xrmpe_ps_write_extra3(P);
#endif
        m_account.net_Export(P);
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            for (int i = 0; i < 8; ++i)
                P.w_u8(0);
#endif
    }
};

#if defined(XR_PLATFORM_ANDROID)
// Игрок в сообщениях оригинального ЧН 1.5.10 (по дампам с его серверов):
// имя сразу после признака полного обновления; после денег -- 2 байта (опыт);
// af_count нет; профиля GameSpy в конце нет.
static void net_Import_original_cs(game_PlayerState* ps, NET_Packet& P)
{
    const bool full = !!P.r_u8();
    if (full)
    {
        string256 name;
        P.r_stringZ_s(name);
        if (ps)
            ps->setName(name);
    }
    u8 team = P.r_u8();
    s16 rival = P.r_s16(), self = P.r_s16(), teamk = P.r_s16(), deaths = P.r_s16();
    s32 money = P.r_s32();
    std::ignore = P.r_s16(); // опыт
    u8 rank = P.r_u8();
    u16 flags = P.r_u16(), ping = P.r_u16(), game_id = P.r_u16();
    s8 skin = P.r_s8();
    u8 vote = P.r_u8();
    u32 death_time = P.r_u32();
    if (!ps)
        return; // skip_Import
    ps->team = team > 2 ? 0 : team; // номер команды -- индекс массивов у клиента
    ps->m_iRivalKills = rival;
    ps->m_iSelfKills = self;
    ps->m_iTeamKills = teamk;
    ps->m_iDeaths = deaths;
    ps->money_for_round = money;
    ps->rank = rank;
    ps->flags__ = flags;
    ps->ping = ping;
    ps->GameID = game_id;
    ps->skin = skin;
    ps->m_bCurrentVoteAgreed = vote;
    ps->DeathTime = death_time;
}
#endif

void game_PlayerState::net_Import(NET_Packet& P)
{
#if defined(XR_PLATFORM_ANDROID)
    if (g_net_original_cs)
    {
        net_Import_original_cs(this, P);
        return;
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    const bool mpe = g_xrmpe_mode && g_xrmpe_ps_variant >= 2;
#else
    const bool mpe = false;
#endif
    BOOL bFullUpdate = mpe ? !!(P.r_u16() & 1) : !!P.r_u8();

    P.r_u8(team);
#if defined(XR_PLATFORM_ANDROID)
    // Номер команды присылает сервер, а у клиента это индекс массивов.
    if (team > 2)
        team = 0;
#endif

    P.r_s16(m_iRivalKills);
    P.r_s16(m_iSelfKills);
    P.r_s16(m_iTeamKills);
    P.r_s16(m_iDeaths);

    P.r_s32(money_for_round);
    P.r_u8(rank);
    if (!mpe)
        P.r_u8(af_count);
    P.r_u16(flags__);
    P.r_u16(ping);

    P.r_u16(GameID);
    P.r_s8(skin);
    P.r_u8(m_bCurrentVoteAgreed);

    if (mpe)
        std::ignore = P.r_u16();
    DeathTime = P.r_u32();
    if (mpe)
        std::ignore = P.r_u8();
    if (bFullUpdate)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            xrmpe_ps_read_extra3(P);
#endif
        m_account.net_Import(P);
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            for (int i = 0; i < 8; ++i)
                P.r_u8();
#endif
    }
};

void game_PlayerState::skip_Import(NET_Packet& P)
{
#if defined(XR_PLATFORM_ANDROID)
    if (g_net_original_cs)
    {
        net_Import_original_cs(nullptr, P);
        return;
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    const bool mpe = g_xrmpe_mode && g_xrmpe_ps_variant >= 2;
#else
    const bool mpe = false;
#endif
    BOOL bFullUpdate = mpe ? !!(P.r_u16() & 1) : !!P.r_u8();

    P.r_u8(); //	team	);

    P.r_s16(); //	m_iRivalKills	);
    P.r_s16(); //	m_iSelfKills	);
    P.r_s16(); //	m_iTeamKills	);
    P.r_s16(); //	m_iDeaths		);

    P.r_s32(); //	money_for_round	);
    P.r_u8(); //	rank		);
    if (!mpe)
        P.r_u8(); //	af_count	);
    P.r_u16(); //	flags__	);
    P.r_u16(); //	ping	);

    P.r_u16(); //	GameID	);
    P.r_s8(); //	skin	);
    P.r_u8(); //	m_bCurrentVoteAgreed	);

    if (mpe)
        std::ignore = P.r_u16();
    P.r_u32(); // DeathTime
    if (mpe)
        std::ignore = P.r_u8();
    if (bFullUpdate)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            xrmpe_ps_read_extra3(P);
#endif
        player_account::skip_Import(P);
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && g_xrmpe_ps_variant == 1)
            for (int i = 0; i < 8; ++i)
                P.r_u8();
#endif
    }
}

void game_PlayerState::SetGameID(u16 NewID)
{
    if (mOldIDs.size() >= 10)
    {
        mOldIDs.pop_front();
    };
    mOldIDs.push_back(GameID);
    GameID = NewID;
}
bool game_PlayerState::HasOldID(u16 ID)
{
    auto ID_i = std::find(mOldIDs.begin(), mOldIDs.end(), ID);
    if (ID_i != mOldIDs.end() && *(ID_i) == ID)
        return true;
    return false;
}

game_GameState::game_GameState()
{
    m_type = EGameIDs(u32(0));
    m_phase = GAME_PHASE_NONE;
    m_round = -1;
    m_round_start_time_str[0] = 0;

    VERIFY(g_pGameLevel);
    m_qwStartProcessorTime = Level().timeServer_Async();
    m_qwStartGameTime = g_qwStartGameTime;
    m_fTimeFactor = g_fTimeFactor;
    m_qwEStartProcessorTime = m_qwStartProcessorTime;
    m_qwEStartGameTime = g_qwEStartGameTime;
    m_fETimeFactor = m_fTimeFactor;
}

CLASS_ID game_GameState::getCLASS_ID(LPCSTR game_type_name, bool isServer)
{
    /*	if (!GEnv.isDedicatedServer)
        {
            string_path		S;
            FS.update_path	(S,"$game_config$","script.ltx");
            CInifile		*l_tpIniFile = xr_new<CInifile>(S);
            R_ASSERT		(l_tpIniFile);

            string256				I;
            xr_strcpy(I,l_tpIniFile->r_string("common","game_type_clsid_factory"));

            luabind::functor<LPCSTR>	result;
            R_ASSERT					(GEnv.ScriptEngine->functor(I,result));
            shared_str clsid = result		(game_type_name, isServer);

            xr_delete			(l_tpIniFile);
            if(clsid.size()==0)
                xrDebug::Fatal		(DEBUG_INFO,"Unknown game type: %s",game_type_name);

            return				(TEXT2CLSID(*clsid));
        }*/

    EGameIDs gameID = ParseStringToGameType(game_type_name);
    switch (gameID)
    {
    case eGameIDSingle: return isServer ? xray::make_clsid("SV_SINGL") : xray::make_clsid("CL_SINGL");

    case eGameIDDeathmatch: return isServer ? xray::make_clsid("SV_DM   ") : xray::make_clsid("CL_DM   ");

    case eGameIDTeamDeathmatch: return isServer ? xray::make_clsid("SV_TDM  ") : xray::make_clsid("CL_TDM  ");

    case eGameIDArtefactHunt: return isServer ? xray::make_clsid("SV_AHUNT") : xray::make_clsid("CL_AHUNT");

    case eGameIDCaptureTheArtefact: return isServer ? xray::make_clsid("SV_CTA  ") : xray::make_clsid("CL_CTA  ");

    case eGameIDCooperative: return isServer ? xray::make_clsid("SV_COOP ") : xray::make_clsid("CL_COOP ");

    case eGameIDDefence: return isServer ? xray::make_clsid("SV_DF   ") : xray::make_clsid("CL_DF   ");

    default: return (xray::make_clsid("        "));
    }
}

void game_GameState::switch_Phase(u32 new_phase)
{
    OnSwitchPhase(m_phase, new_phase);

    m_phase = u16(new_phase);
    m_start_time = Level().timeServer();
}

ALife::_TIME_ID game_GameState::GetStartGameTime() { return (m_qwStartGameTime); }
ALife::_TIME_ID game_GameState::GetGameTime()
{
    return (m_qwStartGameTime +
        ALife::_TIME_ID(m_fTimeFactor * float(Level().timeServer_Async() - m_qwStartProcessorTime)));
}

float game_GameState::GetGameTimeFactor() { return (m_fTimeFactor); }
void game_GameState::SetGameTimeFactor(const float fTimeFactor)
{
    m_qwStartGameTime = GetGameTime();
    m_qwStartProcessorTime = Level().timeServer_Async();
    m_fTimeFactor = fTimeFactor;
}

void game_GameState::SetGameTimeFactor(ALife::_TIME_ID GameTime, const float fTimeFactor)
{
    m_qwStartGameTime = GameTime;
    m_qwStartProcessorTime = Level().timeServer_Async();
    m_fTimeFactor = fTimeFactor;
}

ALife::_TIME_ID game_GameState::GetEnvironmentGameTime()
{
    return (m_qwEStartGameTime +
        ALife::_TIME_ID(m_fETimeFactor * float(Level().timeServer_Async() - m_qwEStartProcessorTime)));
}

float game_GameState::GetEnvironmentGameTimeFactor() { return (m_fETimeFactor); }
void game_GameState::SetEnvironmentGameTimeFactor(const float fTimeFactor)
{
    m_qwEStartGameTime = GetEnvironmentGameTime();
    m_qwEStartProcessorTime = Level().timeServer_Async();
    m_fETimeFactor = fTimeFactor;
}

void game_GameState::SetEnvironmentGameTimeFactor(ALife::_TIME_ID GameTime, const float fTimeFactor)
{
    m_qwEStartGameTime = GameTime;
    m_qwEStartProcessorTime = Level().timeServer_Async();
    m_fETimeFactor = fTimeFactor;
}
