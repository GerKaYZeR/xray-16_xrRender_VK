#include "StdAfx.h"
#include "xrServer.h"
#include "xrMessages.h"
#include "xrServer_Objects.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "Level.h"
#if defined(XR_PLATFORM_ANDROID)
void xrmpe_send_weather(pcstr name, bool forced, ClientID to);
#endif
#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrNetServer/NET_Messages.h"

void xrServer::Perform_connect_spawn(CSE_Abstract* E, xrClientData* CL, NET_Packet& P)
{
    P.B.count = 0;
    xr_vector<u16>::iterator it = std::find(conn_spawned_ids.begin(), conn_spawned_ids.end(), E->ID);
    if (it != conn_spawned_ids.end())
    {
        //.		Msg("Rejecting redundant SPAWN data [%d]", E->ID);
        return;
    }

    conn_spawned_ids.push_back(E->ID);

    if (E->net_Processed)
        return;
    if (E->s_flags.is(M_SPAWN_OBJECT_PHANTOM))
        return;

#if defined(XR_PLATFORM_ANDROID)
    // xrMPE: удалённому клиенту (ПК) уходят только онлайновые объекты A-Life -- как в настоящей сетевой игре; оффлайновые
    // приходят позже при switch_online. Все ~1900 объектов Затона ПК-клиент создавал дольше таймаута подключения.
    if (g_xrmpe_mode && !CL->flags.bLocal && !conn_ref_positions.empty())
    {
        struct far_chk
        {
            xrServer* s;
            bool operator()(CSE_Abstract* e, int depth = 0) const
            {
                if (e->s_flags.is(M_SPAWN_OBJECT_ASPLAYER) || depth > 8)
                    return false;
                CSE_ALifeObject* a = smart_cast<CSE_ALifeObject*>(e);
                if (!a)
                    return false;
                // Скрипт аномалий клиента мода падает, пока у клиента нет своего актёра: их присылаем при дозагрузке.
                if (smart_cast<CSE_ALifeCustomZone*>(e))
                    return true;
                CSE_Abstract* par = s->ID_to_entity(e->ID_Parent);
                if (par)
                    return (*this)(par, depth + 1);
                for (const Fvector& r : s->conn_ref_positions)
                    if (r.distance_to(e->o_Position) <= s->conn_ref_radius)
                        return false;
                return true;
            }
        };
        if (far_chk{ this }(E))
            return;
    }
#endif

#if defined(XR_PLATFORM_ANDROID)
    if (g_xrmpe_mode && !CL->flags.bLocal)
        Msg("~ сервер -> ПК: спавн [%u] %s (%s) родитель %u", u32(E->ID), E->name_replace(), E->name(), u32(E->ID_Parent));
#endif

    //.	Msg("Perform connect spawn [%d][%s]", E->ID, E->s_name.c_str());

    // Connectivity order
    CSE_Abstract* Parent = ID_to_entity(E->ID_Parent);
    if (Parent)
        Perform_connect_spawn(Parent, CL, P);

    // Process
    Flags16 save = E->s_flags;
    //-------------------------------------------------
    E->s_flags.set(M_SPAWN_UPDATE, TRUE);
    if (0 == E->owner)
    {
        // PROCESS NAME; Name this entity
        if (E->s_flags.is(M_SPAWN_OBJECT_ASPLAYER))
        {
            CL->owner = E;
            VERIFY(CL->ps);
#if defined(XR_PLATFORM_ANDROID)
            // Одиночная игра: имя объекта героя -- «actor», как в данных игры. Имя игрока из профиля («Stalker»)
            // ломало скрипты, которые узнают героя по имени (check_enemy_name(actor): собака Ноя считала героя
            // врагом, помощники торговцев на Скадовске и др.; 24.10). Имя игрока нужно только сетевой игре.
            if (IsGameTypeSingle())
                E->set_name_replace("");
            else
#endif
            E->set_name_replace(CL->ps->getName());
        }

        // Associate
        E->owner = CL;
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && !CL->flags.bLocal && smart_cast<CSE_ALifeCreatureActor*>(E))
        {
            NET_Packet T;
            T.w_begin(M_SPAWN);
            E->Spawn_Write(T, TRUE);
            const u32 n = T.B.count;
            Msg("~ xrMPE: спавн актёра [%u] для %s: Spawn_Write %u байт", u32(E->ID), CL->name.c_str(), n);
            for (u32 off = 0; off < n; off += 48)
            {
                string256 hex{};
                for (u32 i = off; i < n && i < off + 48; ++i)
                    xr_sprintf(hex + (i - off) * 3, sizeof(hex) - (i - off) * 3, "%02x ", T.B.data[i]);
                Msg("~   +%u: %s", off, hex);
            }
            NET_Packet U;
            U.w_begin(M_UPDATE);
            E->UPDATE_Write(U);
            Msg("~ xrMPE: UPDATE_Write актёра [%u]: %u байт", u32(E->ID), u32(U.B.count));
            for (u32 off = 0; off < U.B.count; off += 48)
            {
                string256 hex{};
                for (u32 i = off; i < U.B.count && i < off + 48; ++i)
                    xr_sprintf(hex + (i - off) * 3, sizeof(hex) - (i - off) * 3, "%02x ", U.B.data[i]);
                Msg("~   +%u: %s", off, hex);
            }
        }
#endif
        E->Spawn_Write(P, TRUE);
        E->UPDATE_Write(P);

        CSE_ALifeObject* object = smart_cast<CSE_ALifeObject*>(E);
        VERIFY(object);
        if (!object->keep_saved_data_anyway())
            object->client_data.clear();
    }
    else
    {
        E->Spawn_Write(P, FALSE);
        E->UPDATE_Write(P);
        //		CSE_ALifeObject*	object = smart_cast<CSE_ALifeObject*>(E);
        //		VERIFY				(object);
        //		VERIFY				(object->client_data.empty());
    }
    //-----------------------------------------------------
    E->s_flags = save;
    SendTo(CL->ID, P, net_flags(TRUE, TRUE));
#if defined(XR_PLATFORM_ANDROID)
    if (g_xrmpe_mode && !CL->flags.bLocal)
        CL->m_stream_sent.push_back(E->ID);
#endif
    E->net_Processed = TRUE;
}

void xrServer::SendConfigFinished(ClientID const& clientId)
{
    NET_Packet P;
    P.w_begin(M_SV_CONFIG_FINISHED);
    SendTo(clientId, P, net_flags(TRUE, TRUE));
#if defined(XR_PLATFORM_ANDROID)
    Msg("~ сервер: M_SV_CONFIG_FINISHED -> 0x%08x", clientId.value());
#endif
}

void xrServer::SendConnectionData(IClient* _CL)
{
    conn_spawned_ids.clear();
    xrClientData* CL = (xrClientData*)_CL;
    NET_Packet P;
    // Replicate current entities on to this client
    xrS_entities::iterator I = entities.begin(), E = entities.end();
    for (; I != E; ++I)
        I->second->net_Processed = FALSE;
#if defined(XR_PLATFORM_ANDROID)
    if (g_xrmpe_mode)
    {
        u32 total = 0, alife = 0, online = 0, offl_skip = 0;
        for (I = entities.begin(); I != E; ++I)
        {
            ++total;
            if (CSE_ALifeObject* a = smart_cast<CSE_ALifeObject*>(I->second))
            {
                ++alife;
                online += a->m_bOnline ? 1 : 0;
            }
        }
        conn_ref_positions.clear();
        for (I = entities.begin(); I != E; ++I)
            if (I->second->s_flags.is(M_SPAWN_OBJECT_ASPLAYER) || smart_cast<CSE_ALifeCreatureActor*>(I->second))
                conn_ref_positions.push_back(I->second->o_Position);
        u32 near_cnt = 0;
        for (I = entities.begin(); I != E; ++I)
            for (const Fvector& r : conn_ref_positions)
                if (r.distance_to(I->second->o_Position) <= conn_ref_radius)
                {
                    ++near_cnt;
                    break;
                }
        Msg("~ сервер: объектов %u, A-Life %u, онлайн %u, рядом %u (точек %u, радиус %.0f), клиент %s, local=%d", total,
            alife, online, near_cnt, u32(conn_ref_positions.size()), conn_ref_radius, CL->name.c_str(), int(CL->flags.bLocal));
        if (!CL->flags.bLocal && g_pGamePersistent && g_pGamePersistent->Environment().CurrentWeatherName.size())
            Msg("~ сервер: время суток игры %.0f с, окружения %.0f с, погода %s, множитель %.2f / %.2f", Level().GetGameDayTimeSec(),
                Level().GetEnvironmentGameDayTimeSec(), g_pGamePersistent->Environment().GetWeather().c_str(), Level().GetGameTimeFactor(),
                Level().GetEnvironmentTimeFactor());
        if (!CL->flags.bLocal && g_pGamePersistent)
        {
            CEnvironment& env = g_pGamePersistent->Environment();
            for (auto& kv : env.WeatherCycles)
                Msg("~ xrMPE: цикл погоды %s, окружений %u", kv.first.c_str(), u32(kv.second.size()));
            for (auto& kv : env.WeatherFXs)
                Msg("~ xrMPE: эффект погоды %s, окружений %u", kv.first.c_str(), u32(kv.second.size()));
            if (env.CurrentWeather)
                for (CEnvDescriptor* d : *env.CurrentWeather)
                    Msg("~ xrMPE: окружение %s в %.0f с", d->m_identifier.c_str(), d->exec_time);
            Msg("~ xrMPE: сейчас %s -> %s, цикл %s", env.Current[0] ? env.Current[0]->m_identifier.c_str() : "?",
                env.Current[1] ? env.Current[1]->m_identifier.c_str() : "?", env.CurrentCycleName.c_str());
            xrmpe_send_weather(env.GetWeather().c_str(), true, CL->ID);
        }
    }
#endif
    for (I = entities.begin(); I != E; ++I)
        Perform_connect_spawn(I->second, CL, P);

    // Start to send server logo and rules
    SendServerInfoToClient(CL->ID);

    /*
        Msg("--- Our sended SPAWN IDs:");
        xr_vector<u16>::iterator it = conn_spawned_ids.begin();
        for (; it != conn_spawned_ids.end(); ++it)
        {
            Msg("%d", *it);
        }
        Msg("---- Our sended SPAWN END");
    */
};

void xrServer::OnCL_Connected(IClient* _CL)
{
    xrClientData* CL = (xrClientData*)_CL;
    CL->net_Accepted = TRUE;
    /*if (Level().IsDemoPlay())
    {
        Level().StartPlayDemo();
        return;
    };*/
#if defined(XR_PLATFORM_ANDROID)
    // xrMPE: клиент мода ждёт подтверждения запроса данных -- сообщения того же типа (M_CLIENT_REQUEST_CONNECTION_DATA)
    // от сервера: оно ставит ему флаг «настройка идёт», без него синхронизация клиента ждёт до таймаута.
    if (g_xrmpe_mode && !CL->flags.bLocal)
    {
        NET_Packet ack;
        ack.w_begin(M_CLIENT_REQUEST_CONNECTION_DATA);
        SendTo(CL->ID, ack, net_flags(TRUE, TRUE));
    }
#endif
    ///	Server_Client_Check(CL);
    // csPlayers.Enter					();	//sychronized by a parent call
    Export_game_type(CL);
    Perform_game_export();
    SendConnectionData(CL);

    VERIFY2(CL->ps, "Player state not created");
    if (!CL->ps)
    {
        Msg("! ERROR: Player state not created - incorect message sequence!");
        return;
    }

    game->OnPlayerConnect(CL->ID);
}

void xrServer::SendConnectResult(IClient* CL, u8 res, u8 res1, pcstr ResultStr)
{
    NET_Packet P;
    P.w_begin(M_CLIENT_CONNECT_RESULT);
    P.w_u8(res);
    P.w_u8(res1);
    P.w_stringZ(ResultStr);
    P.w_clientID(CL->ID);

    if (SV_Client && SV_Client == CL)
        P.w_u8(1);
    else
        P.w_u8(0);
    P.w_stringZ(Level().m_caServerOptions);

    SendTo(CL->ID, P);

    if (!res) // need disconnect
    {
#ifdef MP_LOGGING
        Msg("* Server disconnecting client, reason: %s", ResultStr);
#endif
        Flush_Clients_Buffers();
        DisconnectClient(CL, ResultStr);
    }

    if (Level().IsDemoPlay())
    {
        Level().StartPlayDemo();

        return;
    }
};

void xrServer::SendProfileCreationError(IClient* CL, char const* reason)
{
    VERIFY(CL);

    NET_Packet P;
    P.w_begin(M_CLIENT_CONNECT_RESULT);
    P.w_u8(0);
    P.w_u8(ecr_profile_error);
    P.w_stringZ(reason);
    P.w_clientID(CL->ID);
    SendTo(CL->ID, P);
    if (CL != GetServerClient())
    {
        Flush_Clients_Buffers();
        DisconnectClient(CL, reason);
    }
}

// this method response for client validation on connect state (CLevel::net_start_client2)
// the first validation is CDKEY, then gamedata checksum (NeedToCheckClient_BuildVersion), then
// banned or not...
// WARNING ! if you will change this method see M_AUTH_CHALLENGE event handler
void xrServer::Check_GameSpy_CDKey_Success(IClient* CL)
{
    if (NeedToCheckClient_BuildVersion(CL))
        return;
    //-------------------------------------------------------------
    RequestClientDigest(CL);
};

BOOL g_SV_Disable_Auth_Check = FALSE;
#if defined(XR_PLATFORM_ANDROID)
u32 net_auth_candidates(u64* out, u32 max); // Level_network.cpp
#endif
#if defined(XR_PLATFORM_ANDROID)
// Хеш файлов у телефона и ПК не совпадёт никогда: на Android свои шейдеры,
// скрипты и моды. По умолчанию -- не выгонять за это (sv_ignore_version_mismatch).
BOOL g_sv_ignore_version_mismatch = TRUE;
#else
BOOL g_sv_ignore_version_mismatch = FALSE;
#endif

bool xrServer::NeedToCheckClient_BuildVersion(IClient* CL)
{
    /*#ifdef DEBUG

        return false;

    #endif*/
    xrClientData* tmp_client = smart_cast<xrClientData*>(CL);
    VERIFY(tmp_client);
    PerformSecretKeysSync(tmp_client);

    if (g_SV_Disable_Auth_Check)
        return false;
    CL->flags.bVerified = FALSE;
    NET_Packet P;
    P.w_begin(M_AUTH_CHALLENGE);
    SendTo(CL->ID, P);
    return true;
};

void xrServer::OnBuildVersionRespond(IClient* CL, NET_Packet& P)
{
    u16 Type;
    P.r_begin(Type);
    u64 _our = FS.auth_get();
    u64 _him = P.r_u64();
#if defined(XR_PLATFORM_ANDROID)
    Msg("* Сверка файлов: у сервера %llu, у клиента %s -- %llu", _our, CL->name.c_str(), _him);
#endif

#ifdef USE_DEBUG_AUTH
    Msg("_our = %d", _our);
    Msg("_him = %d", _him);
    _our = MP_DEBUG_AUTH;
#endif // USE_DEBUG_AUTH

#if defined(XR_PLATFORM_ANDROID)
    // Хеш чистого клиента оригинального Clear Sky 1.5.10: это он. Дальше ему
    // всё -- в формате 1.5.10 (xrServer_cs_compat.cpp).
    // Clear Sky only: elsewhere this would let any client skip the file check
    // by sending this number, and be served in the 1.5.10 layout.
    if (ClearSkyMode && _him == 1529680125ull)
    {
        xrClientData* data = static_cast<xrClientData*>(CL);
        data->m_original_cs = true;
        Msg("* Сеть: клиент %s -- оригинальный Clear Sky 1.5.10", CL->name.c_str());
        _our = _him;
    }
    // Клиенты на Android сообщают хеш ПК-клиента OpenXRay (net_pc_auth), и
    // ПК-клиент -- свой: оба варианта -- «те же файлы, что у ПК».
    if (_our != _him)
    {
        u64 candidates[16];
        const u32 count = net_auth_candidates(candidates, 16);
        for (u32 i = 0; i < count; ++i)
            if (candidates[i] == _him)
                _our = _him;
    }
#endif
    if (_our != _him && !g_sv_ignore_version_mismatch)
    {
        SendConnectResult(CL, 0, ecr_data_verification_failed, "Data verification failed. Cheater?");
    }
    else
    {
        bool bAccessUser = false;
        string512 res_check;

        if (!CL->flags.bLocal)
        {
            bAccessUser = Check_ServerAccess(CL, res_check);
        }

        if (CL->flags.bLocal || bAccessUser)
        {
            // Check_BuildVersion_Success( CL );
            RequestClientDigest(CL);
        }
        else
        {
            Msg("* Client 0x%08x has an incorrect password", CL->ID.value());
            xr_strcat(res_check, "Invalid password.");
            SendConnectResult(CL, 0, ecr_password_verification_failed, res_check);
        }
    }
};

void xrServer::Check_BuildVersion_Success(IClient* CL)
{
    CL->flags.bVerified = TRUE;
    SendConnectResult(CL, 1, 0, "All Ok");
}

#if defined(XR_PLATFORM_ANDROID)
// ---- xrMPE: дозагрузка объектов удалённому (ПК) клиенту по приближению его актёра ----
void xrServer::SendSpawnStream(CSE_Abstract* E, xrClientData* CL)
{
    if (!E || E->s_flags.is(M_SPAWN_OBJECT_PHANTOM) || E->s_flags.is(M_SPAWN_OBJECT_ASPLAYER) || E->owner == CL)
        return;
    if (std::find(CL->m_stream_sent.begin(), CL->m_stream_sent.end(), E->ID) != CL->m_stream_sent.end())
        return;
    if (CSE_Abstract* par = ID_to_entity(E->ID_Parent))
        SendSpawnStream(par, CL);
    CL->m_stream_sent.push_back(E->ID);
    NET_Packet P;
    P.w_begin(M_SPAWN);
    Flags16 save = E->s_flags;
    E->s_flags.set(M_SPAWN_UPDATE, TRUE);
    E->Spawn_Write(P, FALSE);
    E->UPDATE_Write(P);
    E->s_flags = save;
    SendTo(CL->ID, P, net_flags(TRUE, TRUE));
}

void xrServer::StreamObjectsToRemote()
{
    if (!g_xrmpe_mode)
        return;
    struct per_client
    {
        xrServer* s;
        void operator()(IClient* c) const
        {
            xrClientData* CL = static_cast<xrClientData*>(c);
            if (!CL || CL->flags.bLocal || !CL->net_Ready || !CL->owner)
                return;
            const u32 now = Device.dwTimeGlobal;
            if (now - CL->m_stream_tick < 1000)
                return;
            CL->m_stream_tick = now;
            if (!CL->m_weather_sent_tick || now - CL->m_weather_sent_tick > 20000)
            {
                CL->m_weather_sent_tick = now ? now : 1;
                if (g_pGamePersistent)
                    xrmpe_send_weather(g_pGamePersistent->Environment().GetWeather().c_str(), false, CL->ID);
            }
            const Fvector pos = CL->owner->o_Position;
            u32 sent = 0;
            for (auto& kv : s->entities)
            {
                CSE_Abstract* E = kv.second;
                if (!smart_cast<CSE_ALifeObject*>(E) || E->ID_Parent != 0xffff)
                    continue;
                if (pos.distance_to(E->o_Position) > 150.f)
                    continue;
                const size_t before = CL->m_stream_sent.size();
                s->SendSpawnStream(E, CL);
                if (CL->m_stream_sent.size() != before && ++sent >= 25)
                    break;
            }
            if (sent)
                Msg("~ сервер: ПК-клиенту %s дослано объектов %u", CL->name.c_str(), sent);
        }
    } fn{ this };
    ForEachClientDo(fn);
}
#endif

#if defined(XR_PLATFORM_ANDROID)
#include "game_sv_base.h"
// xrMPE: движок ПК-мода при level.set_weather на сервере шлёт клиентам M_GAMEMESSAGE с типом 0x38:
// имя погоды (stringZ) и флаг принудительной смены (u8). Без этого ПК-клиент живёт на своей погоде.
void xrmpe_send_weather(pcstr name, bool forced, ClientID to)
{
    if (!g_xrmpe_mode || !name || !name[0] ||  !Level().Server)
        return;
    NET_Packet P;
    P.w_begin(M_GAMEMESSAGE);
    P.w_u16(0x38);
    P.w_stringZ(name);
    P.w_u8(forced ? 1 : 0);
    if (to.value())
        Level().Server->SendTo(to, P, net_flags(TRUE, TRUE));
    else if (Level().Server->GetServerClient())
        Level().Server->SendBroadcast(Level().Server->GetServerClient()->ID, P, net_flags(TRUE, TRUE));
    Msg("~ xrMPE: погода %s (принудительно %d) отправлена клиентам", name, int(forced));
}
#endif
