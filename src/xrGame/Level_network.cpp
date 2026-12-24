#include "pch_script.h"
#include "Level.h"
#include "Level_Bullet_Manager.h"
#include "xrServer.h"
#include "xrMessages.h"
#include "game_cl_base.h"
#include "NET_Queue.h"
#include "MainMenu.h"
#include "space_restriction_manager.h"
#include "ai_space.h"
#include "xrScriptEngine/script_engine.hpp"
#include "stalker_animation_data_storage.h"
#include "client_spawn_manager.h"
#include "seniority_hierarchy_holder.h"
#include "UIGameCustom.h"
#include "file_transfer.h"
#include "ui/UIGameTutorial.h"
#include "ui/UIPdaWnd.h"
#include "xrNetServer/NET_AuthCheck.h"
#include "xrNetServer/NET_Messages.h"

#include "xrPhysics/PhysicsCommon.h"
#include "xrPhysics/PHCommander.h"

const int max_objects_size = 2 * 1024;
const int max_objects_size_in_save = 8 * 1024;

extern bool g_b_ClearGameCaptions;

void CLevel::remove_objects()
{
    if (!IsGameTypeSingle())
        Msg("CLevel::remove_objects - Start");
    BOOL b_stored = psDeviceFlags.test(rsDisableObjectsAsCrows);

    int loop = 5;
    while (loop)
    {
        if (OnServer())
        {
            R_ASSERT(Server);
            Server->SLS_Clear();
        }

        if (OnClient())
            ClearAllObjects();
        // XXX: why does one need to do this 20 times?
        for (int i = 0; i < 20; ++i)
        {
            snd_Events.clear();
            psNET_Flags.set(NETFLAG_MINIMIZEUPDATES, FALSE);
            // ugly hack for checks that update is twice on frame
            // we need it since we do updates for checking network messages
            ++(Device.dwFrame);
            psDeviceFlags.set(rsDisableObjectsAsCrows, TRUE);
            ClientReceive();
            ProcessGameEvents();
            Objects.Update(false);
#ifdef DEBUG
            Msg("Update objects list...");
#endif // #ifdef DEBUG
            Objects.dump_all_objects();
        }

        if (Objects.o_count() == 0)
            break;
        else
        {
            --loop;
            Msg("Objects removal next loop. Active objects count=%d", Objects.o_count());
        }
    }

    BulletManager().Clear();
    ph_commander().clear();
    ph_commander_scripts().clear();

    if (!GEnv.isDedicatedServer)
        space_restriction_manager().clear();

    psDeviceFlags.set(rsDisableObjectsAsCrows, b_stored);
    g_b_ClearGameCaptions = true;

    if (!GEnv.isDedicatedServer)
        GEnv.ScriptEngine->collect_all_garbage();

    stalker_animation_data_storage().clear();

    VERIFY(GEnv.Render);
    GEnv.Render->models_Clear(FALSE);

    GEnv.Render->clear_static_wallmarks();

#ifdef DEBUG
    if (!GEnv.isDedicatedServer)
        if (!client_spawn_manager().registry().empty())
            client_spawn_manager().dump();
#endif // DEBUG
    if (!GEnv.isDedicatedServer)
    {
        VERIFY(client_spawn_manager().registry().empty());
        client_spawn_manager().clear();
    }

    g_pGamePersistent->destroy_particles(false);

    //.	xr_delete									(m_seniority_hierarchy_holder);
    //.	m_seniority_hierarchy_holder				= new CSeniorityHierarchyHolder();
    if (!IsGameTypeSingle())
        Msg("CLevel::remove_objects - End");
}

#ifdef DEBUG
extern void show_animation_stats();
#endif // DEBUG

extern CUISequencer* g_tutorial;
extern CUISequencer* g_tutorial2;

void CLevel::net_Stop()
{
    Msg("- Disconnect");

    if (CurrentGameUI())
    {
        CurrentGameUI()->HideShownDialogs();
        CurrentGameUI()->GetPdaMenu().Reset();
    }

    if (g_tutorial && !g_tutorial->Persistent())
        g_tutorial->Stop();

    if (g_tutorial2 && !g_tutorial->Persistent())
        g_tutorial2->Stop();

    bReady = false;
    m_bGameConfigStarted = FALSE;

    if (m_file_transfer)
        xr_delete(m_file_transfer);

    if (IsDemoPlay() && m_current_spectator) // destroying demo spectator ...
    {
        m_current_spectator->setDestroy(TRUE);
        SetControlEntity(NULL); // m_current_spectator == CurrentControlEntity()
        m_current_spectator = NULL;
    }
    else if (IsDemoSave() && !IsDemoInfoSaved())
        SaveDemoInfo();

    remove_objects();

    // WARNING ! remove_objects() uses this flag, so position of this line must e here ..
    game_configured = FALSE;

    IGame_Level::net_Stop();
    IPureClient::Disconnect();

    if (Server)
    {
        Server->Disconnect();
        xr_delete(Server);
    }

    if (!GEnv.isDedicatedServer)
        GEnv.ScriptEngine->collect_all_garbage();

#ifdef DEBUG
    show_animation_stats();
#endif // DEBUG
}

void CLevel::ClientSend()
{
    if (GameID() == eGameIDSingle || OnClient())
    {
        if (!net_HasBandwidth())
            return;
    };

    NET_Packet P;
    u32 start = 0;
    //----------- for E3 -----------------------------
    //	if ()
    {
        //		if (!(Game().local_player) || Game().local_player->testFlag(GAME_PLAYER_FLAG_VERY_VERY_DEAD)) return;
        if (CurrentControlEntity())
        {
            IGameObject* pObj = CurrentControlEntity();
            if (!pObj->getDestroy() && pObj->net_Relevant())
            {
                P.w_begin(M_CL_UPDATE);

                P.w_u16(u16(pObj->ID()));
                P.w_u32(0); // reserved place for client's ping

                pObj->net_Export(P);

                if (P.B.count > 9)
                {
                    if (!OnServer())
                        Send(P, net_flags(FALSE));
                }
            }
        }
    };
    if (m_file_transfer)
    {
        m_file_transfer->update_transfer();
        m_file_transfer->stop_obsolete_receivers();
    }
    if (OnClient())
    {
        Flush_Send_Buffer();
        return;
    }
    //-------------------------------------------------
    while (1)
    {
        P.w_begin(M_UPDATE);
        start = Objects.net_Export(&P, start, max_objects_size);

        if (P.B.count > 2)
        {
            stats.ClientSendInternal.Begin();
            Send(P, net_flags(FALSE));
            stats.ClientSendInternal.End();
        }
        else
            break;
    }
}

u32 CLevel::Objects_net_Save(NET_Packet* _Packet, u32 start, u32 max_object_size)
{
    NET_Packet& Packet = *_Packet;
    u32 position;
    for (; start < Objects.o_count(); start++)
    {
        IGameObject* object = Objects.o_get_by_iterator(start);
        CGameObject* P = smart_cast<CGameObject*>(object);
        //		Msg			("save:iterating:%d:%s, size[%d]",P->ID(),*P->cName(), Packet.w_tell() );
        if (P && !P->getDestroy() && P->net_SaveRelevant())
        {
#if defined(XR_PLATFORM_ANDROID)
            const u32 object_begin = Packet.w_tell();
            const u32 overruns_before = g_net_packet_overruns;
#endif
            Packet.w_u16(u16(P->ID()));
            Packet.w_chunk_open16(position);
            //			Msg						("save:saving:%d:%s",P->ID(),*P->cName());
            P->net_Save(Packet);
#ifdef DEBUG
            u32 size = u32(Packet.w_tell() - position) - sizeof(u16);
            //			Msg						("save:saved:%d bytes:%d:%s",size,P->ID(),*P->cName());
            if (size >= 65536)
            {
                xrDebug::Fatal(DEBUG_INFO, "Object [%s][%d] exceed network-data limit\n size=%d, Pend=%d, Pstart=%d",
                    P->cName().c_str(), P->ID(), size, Packet.w_tell(), position);
            }
#endif
            Packet.w_chunk_close16(position);
#if defined(XR_PLATFORM_ANDROID)
            if (P->ID() == 0) // персонаж: по этой строке видно, не обрезаны ли его данные
                Msg("* Сохранение: данные персонажа %u байт, с %u байта пакета", Packet.w_tell() - object_begin, object_begin);
            // Данные объекта не влезли в остаток пакета: лишнее NET_Packet::w молча отбрасывает, и сохранение
            // получалось обрезанным (ЗП: у персонажа уже в начале игры 8 КБ данных скриптов, а свободными перед
            // очередным объектом гарантировались только 8 КБ; такое сохранение потом не грузилось, 3.12).
            // Объект убирается из этого пакета и открывает следующий.
            if (g_net_packet_overruns != overruns_before)
            {
                if (object_begin > sizeof(u16))
                {
                    Msg("* Сохранение: [%s] не помещается после %u байт пакета -- переносится в следующий",
                        P->cName().c_str(), object_begin);
                    Packet.B.count = object_begin;
                    return start;
                }
                Msg("! Сохранение: данные [%s] не помещаются даже в пустой пакет и обрезаны", P->cName().c_str());
            }
#endif
            //			if (0==(--count))
            //				break;
            if (max_object_size >= (NET_PacketSizeLimit - Packet.w_tell()))
                break;
        }
    }
    return ++start;
}

void CLevel::ClientSave()
{
    NET_Packet P;
    u32 start = 0;

    for (;;)
    {
        P.w_begin(M_SAVE_PACKET);

        start = Objects_net_Save(&P, start, max_objects_size_in_save);

        if (P.B.count > 2)
            Send(P, net_flags(FALSE));
        else
            break;
    }
}

// extern	XRPHYSICS_API	float		phTimefactor;
extern BOOL g_SV_Disable_Auth_Check;

#if defined(XR_PLATFORM_ANDROID)
void net_cs_remap_event(u8* data, u32 size, bool incoming); // Level_network_messages.cpp
#endif

extern XRNETSERVER_API char g_xrmpe_server_addon[128];
void CLevel::Send(NET_Packet& P, u32 dwFlags, u32 dwTimeout)
{
    if (IsDemoPlayStarted() || IsDemoPlayFinished())
        return;
#if defined(XR_PLATFORM_ANDROID)
    if (g_xrmpe_server_addon[0] && !OnServer() && P.B.count >= 2)
    {
        string256 hex{};
        for (u32 i = 0; i < P.B.count && i < 40; ++i)
            xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", P.B.data[i]);
        Msg("~ xrMPE клиент шлёт %u байт: %s", P.B.count, hex);
    }
    if (g_xrmpe_server_addon[0] && !OnServer() && P.B.count >= 2)
    {
        extern void net_xrmpe_remap_packet(u8* data, u32 size, bool to_pc);
        u16 t;
        std::memcpy(&t, P.B.data, sizeof(t));
        if (t == M_EVENT || t == M_EVENT_PACK)
        {
            NET_Packet copy = P;
            net_xrmpe_remap_packet(copy.B.data, copy.B.count, true);
            IPureClient::Send(copy, dwFlags, dwTimeout);
            return;
        }
    }
    if (g_net_original_cs && !OnServer() && P.B.count >= 2)
    {
        // Номера событий -- в нумерацию оригинального ЧН (копия: пакет могут
        // отправить ещё раз).
        u16 type;
        std::memcpy(&type, P.B.data, sizeof(type));
        if (type == M_EVENT)
        {
            extern int g_net_compat_dump;
            if (g_net_compat_dump)
            {
                string256 hex{};
                for (u32 i = 0; i < P.B.count && i < 60; ++i)
                    xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", P.B.data[i]);
                Msg("~ сеть: отправка события %u байт: %s", P.B.count, hex);
            }
            NET_Packet copy = P;
            net_cs_remap_event(copy.B.data, copy.B.count, false);
            u16 id = 0;
            if (copy.B.count >= 8)
                std::memcpy(&id, copy.B.data + 6, sizeof(id));
            if (id != u16(-1)) // события, которого у оригинального ЧН нет, не шлём
                IPureClient::Send(copy, dwFlags, dwTimeout);
            return;
        }
        if (type == M_EVENT_PACK)
        {
            NET_Packet copy = P;
            for (u32 pos = 2; pos < copy.B.count;)
            {
                const u32 n = copy.B.data[pos];
                if (pos + 1 + n > copy.B.count)
                    break;
                net_cs_remap_event(copy.B.data + pos + 1, n, false);
                pos += 1 + n;
            }
            IPureClient::Send(copy, dwFlags, dwTimeout);
            return;
        }
    }
#endif
    // optimize the case when server located in our memory
    if (psNET_direct_connect)
    {
        ClientID _clid;
        _clid.set(1);
        Server->OnMessage(P, _clid);
    }
    else if (Server && game_configured && OnServer())
    {
#ifdef DEBUG
        VERIFY2(Server->IsPlayersMonitorLockedByMe() == false, "potential deadlock detected");
#endif
        Server->OnMessageSync(P, Game().local_svdpnid);
    }
    else
        IPureClient::Send(P, dwFlags, dwTimeout);

    if (g_pGameLevel && Level().game && GameID() != eGameIDSingle && !g_SV_Disable_Auth_Check)
    {
        // anti-cheat
        phTimefactor = 1.f;
        psDeviceFlags.set(rsConstantFPS, FALSE);
    }
}

void CLevel::net_Update()
{
    ZoneScoped;

    if (game_configured)
    {
        // If we have enought bandwidth - replicate client data on to server
        stats.ClientSend.Begin();
        ClientSend();
        stats.ClientSend.End();
    }
    // If server - perform server-update
    if (Server && OnServer())
        Server->Update();
}

struct _NetworkProcessor : public pureFrame
{
    virtual void OnFrame()
    {
        if (g_pGameLevel && !Device.Paused())
            g_pGameLevel->net_Update();
    }
} NET_processor;

pureFrame* g_pNetProcessor = &NET_processor;

const int ConnectionTimeOut = 60000; // 1 min

#if defined(XR_PLATFORM_ANDROID)
// Хеш файлов (FS.auth_get) у порта свой: шейдеры GL под Vulkan, скрипты
// порта, моды. Сервер OpenXRay на ПК сверяет его со своим и отказывает
// («Data verification failed»), пока на нём не включён
// sv_ignore_version_mismatch. Клиент на Android сообщает хеш, который
// посчитал бы ПК-клиент OpenXRay на оригинальных архивах 1.5.10. Хеш зависит
// от сборки OpenXRay и её gamedata, поэтому вариантов несколько: при отказе
// клиент переподключается со следующим, последним идёт свой.
//  168991605  -- OpenXRay из релиза (res/gamedata на 29030f81b, июль 2026);
//  1682159410 -- та же сборка, gamedata с шейдерами россыпью (ПК пользователя);
//  3714050133 -- то же плюс мод actor_menu/level_input на ПК пользователя.
int g_net_cs_auth_first = 0; // консоль net_cs_auth_first: с какого варианта сверки ЧН начинать
string512 g_net_pc_auth = "168991605 1682159410 3714050133";

u32 net_auth_candidates(u64* out, u32 max)
{
    u32 n = 0;
    // Сервер ПК-мода xrMPE: сверяет с хешем своих файлов; у клиента того же выпуска (0.9.0.0b) он такой.
    if (g_xrmpe_server_addon[0] && n + 1 < max)
        out[n++] = 2553469041ull;
    for (pcstr it = g_net_pc_auth; *it && n + 1 < max;)
    {
        char* end = nullptr;
        const u64 v = strtoull(it, &end, 10);
        if (end == it)
        {
            ++it;
            continue;
        }
        if (v)
            out[n++] = v;
        it = end;
    }
    // Как у клиента на чистой игре (оригинальный ЧН или OpenXRay без своих
    // файлов): сверка по одним архивам. Для оригинального сервера -- первым.
    const u64 vanilla = FS.auth_get_vanilla();
    if (g_net_original_cs)
    {
        // Оригинальный сервер ЧН: сначала хеш по его списку файлов.
        // Хеш оригинального клиента ЧН 1.5.10 на чистой игре (GOG, русская
        // локализация): его прислал серверу на Android сам оригинальный клиент
        // (27.09.2026). Так клиент на Android проходит сверку «чистых» серверов.
        constexpr u64 original_cs_auth = 1529680125ull;
        for (u32 i = n; i > 0; --i)
            out[i] = out[i - 1];
        out[0] = original_cs_auth;
        ++n;
    }
    if (vanilla && n + 1 < max)
        out[n++] = vanilla;
    out[n++] = FS.auth_get();
    return n;
}
#endif

bool CLevel::Connect2Server(const char* options)
{
    //NET_Packet P;
    m_bConnectResultReceived = false;
    m_bConnectResult = true;

    if (!psNET_direct_connect)
    {
        xr_auth_strings_t tmp_ignore;
        xr_auth_strings_t tmp_check;
        fill_auth_check_params(tmp_ignore, tmp_check);
        FS.auth_generate(tmp_ignore, tmp_check);
    }

#if defined(XR_PLATFORM_ANDROID)
    m_auth_try = 0;
retry_auth:
    m_auth_rejected = false;
#endif
    if (!Connect(options))
        return FALSE;
    //---------------------------------------------------------------------------
    if (psNET_direct_connect)
        m_bConnectResultReceived = true;

    u32 EndTime = CPU::GetTicks() + ConnectionTimeOut;
    while (!m_bConnectResultReceived)
    {
        ClientReceive();
        Sleep(5);
        if (Server)
            Server->Update();
        //-----------------------------------------
        u32 CurTime = CPU::GetTicks();
        if (CurTime > EndTime)
        {
            NET_Packet P;
            P.B.count = 0;
            P.r_pos = 0;

            P.w_u8(0);
            P.w_u8(0);
            P.w_stringZ("Data verification failed. Cheater?");

#if defined(XR_PLATFORM_ANDROID)
            m_auth_try = u32(-2); // сервер молчит -- дело не в хеше, перебирать нечего
            MainMenu()->SetNetFailReason("ui_st_net_fail_timeout");
#endif
            OnConnectResult(&P);
        }
        if (net_isFails_Connect())
        {
            OnConnectRejected();
            Disconnect();
            return FALSE;
        }
        //-----------------------------------------
    }
    Msg("%c client : connection %s - <%s>", m_bConnectResult ? '*' : '!', m_bConnectResult ? "accepted" : "rejected",
        m_sConnectResult.c_str());
#if defined(XR_PLATFORM_ANDROID)
    if (!m_bConnectResult && m_auth_rejected && !Server)
    {
        u64 candidates[16];
        if (m_auth_try + 1 < net_auth_candidates(candidates, 16))
        {
            Msg("* Сверка файлов: сервер не принял хеш, переподключение со следующим");
            ++m_auth_try;
            Disconnect();
            m_bConnectResultReceived = false;
            m_bConnectResult = true;
            goto retry_auth;
        }
    }
#endif
    if (!m_bConnectResult)
    {
        if (Server)
        {
            Server->Disconnect();
            xr_delete(Server);
        }
        OnConnectRejected();
        Disconnect();
        return FALSE;
    };

    if (psNET_direct_connect)
        net_Syncronised = TRUE;
    else
        net_Syncronize();

    while (!net_IsSyncronised())
    {
        Sleep(1);
        if (net_Disconnected)
        {
            OnConnectRejected();
            Disconnect();
            return FALSE;
        }
    };

    //---------------------------------------------------------------------------
    // P.w_begin	(M_CLIENT_REQUEST_CONNECTION_DATA);
    // Send		(P, net_flags(TRUE, TRUE, TRUE, TRUE));
    //---------------------------------------------------------------------------
    return TRUE;
};

void CLevel::OnBuildVersionChallenge()
{
    NET_Packet P;
    P.w_begin(M_CL_AUTH);
#ifdef USE_DEBUG_AUTH
    u64 auth = MP_DEBUG_AUTH;
    Msg("* Sending auth value ...");
#elif defined(XR_PLATFORM_ANDROID)
    u64 candidates[16];
    const u32 count = net_auth_candidates(candidates, 16);
    const u64 auth = candidates[std::min(m_auth_try, count - 1)];
    Msg("* Сверка файлов: хеш %llu, вариант %u из %u", auth, std::min(m_auth_try, count - 1) + 1, count);
#else
    u64 auth = FS.auth_get();
#endif //#ifdef DEBUG
    P.w_u64(auth);
#if defined(XR_PLATFORM_ANDROID)
    // Клиент xrMPE после хеша шлёт: u32 число аддонов (1), u8 0, имя аддона, u8 0 (по дампу настоящего клиента).
    if (g_xrmpe_server_addon[0])
    {
        P.w_u32(1);
        P.w_u8(0);
        P.w_stringZ(g_xrmpe_server_addon);
        P.w_u8(0);
    }
#endif
    SecureSend(P, net_flags(TRUE, TRUE, TRUE, TRUE));
};

void CLevel::OnConnectResult(NET_Packet* P)
{
    // multiple results can be sent during connection they should be "AND-ed"
    m_bConnectResultReceived = true;
    u8 result = P->r_u8();
    u8 res1 = P->r_u8();
    string512 ResultStr;
    P->r_stringZ_s(ResultStr);
    ClientID tmp_client_id;
    P->r_clientID(tmp_client_id);
    SetClientID(tmp_client_id);
#if defined(XR_PLATFORM_ANDROID)
    if (!result)
        Msg("* Сеть: отказ сервера, код %u, попытка сверки %u: %s", u32(res1), m_auth_try, ResultStr);
#endif
    if (!result)
    {
        m_bConnectResult = false;
        switch (res1)
        {
#if defined(XR_PLATFORM_ANDROID)
        // Оригинальный ЧН присылает отказ по сверке с другим кодом причины.
        default:
            if (res1 == ecr_data_verification_failed || !strstr(ResultStr, "Data verification failed"))
                break;
            [[fallthrough]];
#endif
        case ecr_data_verification_failed: // Standart error
        {
#if defined(XR_PLATFORM_ANDROID)
            // Отказ по хешу файлов: Connect2Server попробует следующий вариант,
            // окно ошибки -- только после последнего.
            u64 candidates[16];
            if (m_auth_try + 1 < net_auth_candidates(candidates, 16))
            {
                m_auth_rejected = true;
                break;
            }
#endif
            if (strstr(ResultStr, "Data verification failed. Cheater?"))
            {
#if defined(XR_PLATFORM_ANDROID)
                if (!MainMenu()->m_net_fail_reason.size())
                    MainMenu()->SetNetFailReason("ui_st_net_fail_files");
#endif
                MainMenu()->SetErrorDialog(CMainMenu::ErrDifferentVersion);
            }
        }
        break;
        case ecr_cdkey_validation_failed: // GameSpy CDKey
        {
            if (!xr_strcmp(ResultStr, "Invalid CD Key"))
                MainMenu()->SetErrorDialog(CMainMenu::ErrCDKeyInvalid); //, ResultStr);
            if (!xr_strcmp(ResultStr, "CD Key in use"))
                MainMenu()->SetErrorDialog(CMainMenu::ErrCDKeyInUse); //, ResultStr);
            if (!xr_strcmp(ResultStr, "Your CD Key is disabled. Contact customer service."))
                MainMenu()->SetErrorDialog(CMainMenu::ErrCDKeyDisabled); //, ResultStr);
        }
        break;
        case ecr_password_verification_failed: // login+password
        {
            MainMenu()->SetErrorDialog(CMainMenu::ErrInvalidPassword);
        }
        break;
        case ecr_have_been_banned:
        {
            if (!xr_strlen(ResultStr))
            {
                MainMenu()->OnSessionTerminate(StringTable().translate("st_you_have_been_banned").c_str());
            }
            else
            {
                MainMenu()->OnSessionTerminate(StringTable().translate(ResultStr).c_str());
            }
        }
        break;
        case ecr_profile_error:
        {
            if (!xr_strlen(ResultStr))
            {
                MainMenu()->OnSessionTerminate(StringTable().translate("st_profile_error").c_str());
            }
            else
            {
                MainMenu()->OnSessionTerminate(StringTable().translate(ResultStr).c_str());
            }
        }
        }
    };
    m_sConnectResult = ResultStr;
    if (IsDemoSave() && result)
    {
        P->r_u8(); // server client or not
        shared_str server_options;
        P->r_stringZ(server_options);
        StartSaveDemo(server_options);
    }
};

void CLevel::ClearAllObjects()
{
    u32 CLObjNum = Level().Objects.o_count();

    bool ParentFound = true;

    while (ParentFound)
    {
        ParentFound = false;
        for (u32 i = 0; i < CLObjNum; i++)
        {
            IGameObject* pObj = Level().Objects.o_get_by_iterator(i);
            if (!pObj->H_Parent())
                continue;
            //-----------------------------------------------------------
            NET_Packet GEN;
            GEN.w_begin(M_EVENT);
            //---------------------------------------------
            GEN.w_u32(Level().timeServer());
            GEN.w_u16(GE_OWNERSHIP_REJECT);
            GEN.w_u16(pObj->H_Parent()->ID());
            GEN.w_u16(u16(pObj->ID()));
            game_events->insert(GEN);
            if (g_bDebugEvents)
                ProcessGameEvents();
            //-------------------------------------------------------------
            ParentFound = true;
//-------------------------------------------------------------
#ifdef DEBUG
            Msg("Rejection of %s[%d] from %s[%d]", pObj->cNameSect().c_str(), pObj->ID(), pObj->H_Parent()->cNameSect().c_str(),
                pObj->H_Parent()->ID());
#endif
        };
        ProcessGameEvents();
    };

    CLObjNum = Level().Objects.o_count();

    for (u32 i = 0; i < CLObjNum; i++)
    {
        IGameObject* pObj = Level().Objects.o_get_by_iterator(i);
        if (pObj->H_Parent() != NULL)
        {
            if (IsGameTypeSingle())
            {
                FATAL("pObj->H_Parent()==NULL");
            }
            else
            {
                Msg("! ERROR: object's parent is not NULL");
            }
        }

        //-----------------------------------------------------------
        NET_Packet GEN;
        GEN.w_begin(M_EVENT);
        //---------------------------------------------
        GEN.w_u32(Level().timeServer());
        GEN.w_u16(GE_DESTROY);
        GEN.w_u16(u16(pObj->ID()));
        game_events->insert(GEN);
        if (g_bDebugEvents)
            ProcessGameEvents();
        //-------------------------------------------------------------
        ParentFound = true;
//-------------------------------------------------------------
#ifdef DEBUG
        Msg("Destruction of %s[%d]", pObj->cNameSect().c_str(), pObj->ID());
#endif
    };
    ProcessGameEvents();
};

void CLevel::OnInvalidHost()
{
    IPureClient::OnInvalidHost();
    if (MainMenu()->GetErrorDialogType() == CMainMenu::ErrNoError)
        MainMenu()->SetErrorDialog(CMainMenu::ErrInvalidHost);
};

void CLevel::OnInvalidPassword()
{
    IPureClient::OnInvalidPassword();
    MainMenu()->SetErrorDialog(CMainMenu::ErrInvalidPassword);
};

void CLevel::OnSessionFull()
{
    IPureClient::OnSessionFull();
    if (MainMenu()->GetErrorDialogType() == CMainMenu::ErrNoError)
        MainMenu()->SetErrorDialog(CMainMenu::ErrSessionFull);
}

void CLevel::OnConnectRejected()
{
    IPureClient::OnConnectRejected();

    //	if (MainMenu()->GetErrorDialogType() != CMainMenu::ErrNoError)
    //		MainMenu()->SetErrorDialog(CMainMenu::ErrServerReject);
};

void CLevel::net_OnChangeSelfName(NET_Packet* P)
{
    if (!P)
        return;
    string64 NewName;
    P->r_stringZ(NewName);
    if (!strstr(m_caClientOptions.c_str(), "/name="))
    {
        string1024 tmpstr;
        xr_strcpy(tmpstr, m_caClientOptions.c_str());
        xr_strcat(tmpstr, "/name=");
        xr_strcat(tmpstr, NewName);
        m_caClientOptions = tmpstr;
    }
    else
    {
        string1024 tmpstr;
        xr_strcpy(tmpstr, m_caClientOptions.c_str());
        *(strstr(tmpstr, "name=") + 5) = 0;
        xr_strcat(tmpstr, NewName);
        pcstr ptmp = strchr(strstr(m_caClientOptions.c_str(), "name="), '/');
        if (ptmp)
            xr_strcat(tmpstr, ptmp);
        m_caClientOptions = tmpstr;
    }
}
