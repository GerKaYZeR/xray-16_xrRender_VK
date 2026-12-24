// xrServer.cpp: implementation of the xrServer class.
//
//////////////////////////////////////////////////////////////////////

#include "pch_script.h"
#include "xrServer.h"
#include "xrMessages.h"
#include "xrServer_Objects_ALife_All.h"
#include "Level.h"
#include "game_cl_base.h"
#include "game_sv_mp.h"
#include "game_cl_base_weapon_usage_statistic.h"
#include "ai_space.h"
#include "xrEngine/IGame_Persistent.h"
#include "Common/object_broker.h"
#include "xrEngine/Engine.h"
#include "xrEngine/GameFont.h"
#include "xrEngine/PerformanceAlert.hpp"
#include "xrEngine/XR_IOConsole.h"
#include "ui/UIInventoryUtilities.h"
#include "file_transfer.h"
#include "screenshot_server.h"
#include "xrServer_info.h"
#include "xrNetServer/NET_Messages.h"
#include <functional>

xrClientData::xrClientData() : IClient(Device.GetTimerGlobal())
{
    ps = NULL;
    Clear();
}

void xrClientData::Clear()
{
    owner = NULL;
    net_Ready = FALSE;
    net_Accepted = FALSE;
    net_PassUpdates = TRUE;
    m_ping_warn.m_maxPingWarnings = 0;
    m_ping_warn.m_dwLastMaxPingWarningTime = 0;
    m_admin_rights.m_has_admin_rights = FALSE;
};

xrClientData::~xrClientData() { xr_delete(ps); }
xrServer::xrServer() : IPureServer(Device.GetTimerGlobal(), GEnv.isDedicatedServer)
{
    m_file_transfers = NULL;
    m_aDelayedPackets.clear();
    m_server_logo = NULL;
    m_server_rules = NULL;
    m_last_updates_size = 0;
    m_last_update_time = 0;
}

xrServer::~xrServer()
{
    struct ClientDestroyer
    {
        static bool true_generator(IClient*) { return true; }
    };
    IClient* tmp_client = net_players.GetFoundClient(&ClientDestroyer::true_generator);
    while (tmp_client)
    {
        client_Destroy(tmp_client);
        tmp_client = net_players.GetFoundClient(&ClientDestroyer::true_generator);
    }
    m_aDelayedPackets.clear();
    entities.clear();
    delete_data(m_info_uploaders);
    xr_delete(m_server_logo);
    xr_delete(m_server_rules);
}

//--------------------------------------------------------------------

CSE_Abstract* xrServer::ID_to_entity(u16 ID)
{
    // XXX: research this situation. Do we need this?
    // game->entity_from_eid() calls this function anyway

    #pragma todo("??? to all : ID_to_entity - must be replaced to 'game->entity_from_eid()'")

    if (0xffff == ID)
        return 0;
    xrS_entities::iterator I = entities.find(ID);
    if (entities.end() != I)
        return I->second;
    else
        return 0;
}

//--------------------------------------------------------------------
IClient* xrServer::client_Create() { return xr_new<xrClientData>(); }
void xrServer::client_Replicate() {}
IClient* xrServer::client_Find_Get(ClientID ID)
{
    DWORD dwPort = 0;
    ip_address tmp_ip_address;

    if (!psNET_direct_connect)
        GetClientAddress(ID, tmp_ip_address, &dwPort);
    else
        tmp_ip_address.set("127.0.0.1");

    IClient* newCL = client_Create();
    newCL->ID = ID;
    if (!psNET_direct_connect)
    {
        newCL->m_cAddress = tmp_ip_address;
        newCL->m_dwPort = dwPort;
    }

    newCL->server = this;
    net_players.AddNewClient(newCL);

#ifndef MASTER_GOLD
    Msg("# New player created.");
#endif // #ifndef MASTER_GOLD
    return newCL;
};

u32 g_sv_Client_Reconnect_Time = 3;

void xrServer::client_Destroy(IClient* C)
{
    // Delete assosiated entity
    // xrClientData*	D = (xrClientData*)C;
    // CSE_Abstract* E = D->owner;
    IClient* alife_client = net_players.FindAndEraseClient(std::bind(std::equal_to<IClient*>(), C, std::placeholders::_1));
    // VERIFY(alife_client);
    if (alife_client)
    {
        CSE_Abstract* pOwner = static_cast<xrClientData*>(alife_client)->owner;
        CSE_Spectator* pS = smart_cast<CSE_Spectator*>(pOwner);
        if (pS)
        {
            NET_Packet P;
            P.w_begin(M_EVENT);
            P.w_u32(Level().timeServer()); // Device.TimerAsync());
            P.w_u16(GE_DESTROY);
            P.w_u16(pS->ID);
            SendBroadcast(C->ID, P, net_flags(TRUE, TRUE));
        };

        DelayedPacket pp;
        pp.SenderID = alife_client->ID;
        xr_deque<DelayedPacket>::iterator it;
        do
        {
            it = std::find(m_aDelayedPackets.begin(), m_aDelayedPackets.end(), pp);
            if (it != m_aDelayedPackets.end())
            {
                m_aDelayedPackets.erase(it);
                Msg("removing packet from delayed event storage");
            }
            else
                break;
        } while (true);

        if (pOwner)
        {
            game->CleanDelayedEventFor(pOwner->ID);
        }

        //.		if (!alife_client->flags.bVerified)
        xrClientData* xr_client = static_cast<xrClientData*>(alife_client);
        m_disconnected_clients.Add(xr_client); // xr_delete(alife_client);
    }
}

void xrServer::GetPooledState(xrClientData* xrCL)
{
    xrClientData* pooled_client = m_disconnected_clients.Get(xrCL);
    if (!pooled_client)
        return;

    NET_Packet tmp_packet;
    u16 tmp_fake;
    tmp_packet.w_begin(M_SPAWN);
    pooled_client->ps->net_Export(tmp_packet, TRUE);
    tmp_packet.r_begin(tmp_fake);
    xrCL->ps->net_Import(tmp_packet);
    xrCL->flags.bReconnect = TRUE;
    xr_delete(pooled_client);
}

//--------------------------------------------------------------------
int g_Dump_Update_Write = 0;

#ifdef DEBUG
bool g_sv_SendUpdate = false;
#endif

void xrServer::Update()
{
    ZoneScoped;

    if (Level().IsDemoPlayStarted() || Level().IsDemoPlayFinished())
        return; // diabling server when demo is playing
    stats.Update.Begin();
    NET_Packet Packet;

    VERIFY(verify_entities());

    ProceedDelayedPackets();
    // game update
    game->ProcessDelayedEvent();
    game->Update();
#if defined(XR_PLATFORM_ANDROID)
    StreamObjectsToRemote();
#endif

    // spawn queue
    u32 svT = Device.TimerAsync();
    while (!(q_respawn.empty() || (svT < q_respawn.begin()->timestamp)))
    {
        // get
        svs_respawn R = *q_respawn.begin();
        q_respawn.erase(q_respawn.begin());

        //
        CSE_Abstract* E = ID_to_entity(R.phantom);
        E->Spawn_Write(Packet, FALSE);
        u16 ID;
        Packet.r_begin(ID);
        R_ASSERT(M_SPAWN == ID);
        ClientID clientID;
        clientID.set(0xffff);
        Process_spawn(Packet, clientID);
    }

    SendUpdatesToAll();

    if (game->sv_force_sync)
        Perform_game_export();

    VERIFY(verify_entities());
    //-----------------------------------------------------

    PerformCheckClientsForMaxPing();
    Flush_Clients_Buffers();

    if (0 == (Device.dwFrame % 100)) // once per 100 frames
    {
        UpdateBannedList();
    }
    stats.Update.End();
}

void xrServer::SendGameUpdateTo(IClient* client)
{
    xrClientData* xr_client = static_cast<xrClientData*>(client);
    VERIFY(xr_client);
    if (!xr_client->net_Ready)
    {
        return;
    }

    if (!HasBandwidth(client)
#ifdef DEBUG
        && !g_sv_SendUpdate
#endif
        )
    {
        return;
    }

    NET_Packet Packet;
    u16 PacketType = M_UPDATE;
    Packet.w_begin(PacketType);
    game->net_Export_Update(Packet, xr_client->ID, xr_client->ID);
#if defined(XR_PLATFORM_ANDROID)
    // Оригинал ЧН получает обновления объектов внутри M_UPDATE.
    if (xr_client->m_original_cs && xr_client->m_cs_sent_tick != m_objects_tick)
    {
        if (m_cs_built_tick != m_objects_tick)
        {
            cs_make_objects();
            m_cs_built_tick = m_objects_tick;
        }
        xr_client->m_cs_sent_tick = m_objects_tick;
        if (Packet.B.count + m_cs_objects.B.count <= NET_PacketSizeLimit)
            Packet.w(m_cs_objects.B.data, m_cs_objects.B.count);
    }
#endif
    SendTo(xr_client->ID, Packet, net_flags(FALSE, TRUE));
}

void xrServer::MakeUpdatePackets()
{
    NET_Packet tmpPacket;
    u32 position;

    m_updator.begin_updates();

    xrS_entities::iterator I = entities.begin();
    xrS_entities::iterator E = entities.end();
    for (; I != E; ++I)
    { // all entities
        CSE_Abstract& Test = *(I->second);
#if defined(XR_PLATFORM_ANDROID)
        if (g_xrmpe_mode && smart_cast<CSE_ALifeCreatureActor*>(&Test))
        {
            static u32 s_last_dbg = 0;
            if (Device.dwTimeGlobal - s_last_dbg > 3000)
            {
                s_last_dbg = Device.dwTimeGlobal;
                Msg("~ xrMPE обновления: актёр [%u] %s owner=%d ready=%d relevant=%d поз %.1f %.1f %.1f", u32(Test.ID), Test.name(), int(Test.owner != nullptr),
                    int(Test.net_Ready), int(Test.Net_Relevant()), Test.o_Position.x, Test.o_Position.y, Test.o_Position.z);
                Msg("~ xrMPE время: игра %.0f с, окружение %.0f с", Level().GetGameDayTimeSec(), Level().GetEnvironmentGameDayTimeSec());
            }
        }
#endif

        if (0 == Test.owner)
            continue;
        if (!Test.net_Ready)
            continue;
        if (Test.s_flags.is(M_SPAWN_OBJECT_PHANTOM))
            continue; // Surely: phantom
        if (!Test.Net_Relevant())
            continue;

        tmpPacket.B.count = 0;
        // write specific data
        {
            tmpPacket.w_u16(Test.ID);
            tmpPacket.w_chunk_open8(position);
            Test.UPDATE_Write(tmpPacket);
            u32 ObjectSize = u32(tmpPacket.w_tell() - position) - sizeof(u8);
            tmpPacket.w_chunk_close8(position);

            if (ObjectSize == 0)
                continue;
#ifdef DEBUG
            if (g_Dump_Update_Write)
                Msg("* %s : %d", Test.name(), ObjectSize);
#endif
            m_updator.write_update_for(Test.ID, tmpPacket);
#if defined(XR_PLATFORM_ANDROID)
            if (g_xrmpe_mode && smart_cast<CSE_ALifeCreatureActor*>(&Test))
            {
                static std::map<u16, u32> s_last_hex_map;
                u32& s_last_hex = s_last_hex_map[Test.ID];
                if (Device.dwTimeGlobal - s_last_hex > 4000)
                {
                    s_last_hex = Device.dwTimeGlobal;
                    CSE_ALifeCreatureActor* ca = smart_cast<CSE_ALifeCreatureActor*>(&Test);
                    Msg("~ xrMPE: обновление актёра [%u] здоровье %.2f радиация %.2f %u байт:", u32(Test.ID), ca->get_health(),
                        ca->fRadiation, u32(tmpPacket.B.count));
                    string512 hex{};
                    for (u32 i = 0; i < tmpPacket.B.count && i < 100; ++i)
                        xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", tmpPacket.B.data[i]);
                    Msg("~   %s", hex);
                }
            }
#endif
        }
    } // all entities

    m_updator.end_updates(m_update_begin, m_update_end);
#if defined(XR_PLATFORM_ANDROID)
    ++m_objects_tick;
#endif
}

void xrServer::SendUpdatePacketsToAll()
{
    m_last_updates_size = 0;
    for (update_iterator_t i = m_update_begin; i != m_update_end; ++i)
    {
        NET_Packet& to_send = **i;
        if (to_send.B.count > 2)
        {
            m_last_updates_size += to_send.B.count;
            SendBroadcast(GetServerClient()->ID, to_send, net_flags(FALSE, TRUE));
            if (Level().IsDemoSave())
            {
                Level().SavePacket(to_send);
            }
        }
    }
}

void xrServer::SendUpdatesToAll()
{
    ZoneScoped;

    if (IsGameTypeSingle())
        return;

    KickCheaters();

    // sending game_update
    fastdelegate::FastDelegate1<IClient*, void> sendtofd;
    sendtofd.bind(this, &xrServer::SendGameUpdateTo);
    ForEachClientDoSender(sendtofd);

    if ((Device.dwTimeGlobal - m_last_update_time) >= u32(1000 / psNET_ServerUpdate))
    {
        MakeUpdatePackets();
        SendUpdatePacketsToAll();

#ifdef DEBUG
        g_sv_SendUpdate = false;
#endif
        if (game->sv_force_sync)
            Perform_game_export();
        VERIFY(verify_entities());
        m_last_update_time = Device.dwTimeGlobal;
    }
    if (m_file_transfers)
    {
        m_file_transfers->update_transfer();
        m_file_transfers->stop_obsolete_receivers();
    }
}

#if defined(XR_PLATFORM_ANDROID)
#include <unordered_map>
// Защита сервера от недоверенных клиентов. Выключателя нет: настройка, которую можно сохранить в user.ltx,
// оставила бы сервер без защиты после перезапуска.
int g_sv_security = 1;
// Типы сообщений, которые удалённый клиент вправе слать серверу.
static bool sv_remote_may_send(u16 type)
{
    switch (type)
    {
    case M_EVENT:
    case M_EVENT_PACK:
    case M_CL_UPDATE:
    case M_MOVE_PLAYERS_RESPOND:
    case M_CLIENTREADY:
    case M_CLIENT_REQUEST_CONNECTION_DATA:
    case M_CHAT_MESSAGE:
    case M_SV_MAP_NAME:
    case M_SV_DIGEST:
    case M_CL_AUTH:
    case M_CREATE_PLAYER_STATE:
    case M_STATISTIC_UPDATE_RESPOND:
    case M_PLAYER_FIRE:
    case M_REMOTE_CONTROL_AUTH:
    case M_REMOTE_CONTROL_CMD:
    case M_FILE_TRANSFER:
    case M_SECURE_KEY_SYNC:
    case M_SECURE_MESSAGE:
    case M_BATTLEYE: return true;
    default: return false;
    }
}

static void sv_security_reject(pcstr why, ClientID sender, u16 type)
{
    static u32 reported = 0;
    if (reported++ < 20 || reported % 1000 == 0)
        Msg("! Защита сервера: сообщение %u от 0x%08x отброшено (%s), всего %u", u32(type), sender.value(), why,
            reported);
}

// Консольные команды, которые удалённый администратор выполнять не может.
static bool sv_admin_command_allowed(pcstr command)
{
    if (!command || !command[0])
        return false;
    for (pcstr c = command; *c; ++c)
        if (*c == ';' || *c == '\n' || *c == '\r')
            return false;
    string64 name{};
    u32 n = 0;
    for (pcstr c = command; *c == ' '; ++c)
        ++command;
    while (command[n] && command[n] != ' ' && n + 1 < sizeof(name))
    {
        name[n] = char(tolower(static_cast<unsigned char>(command[n])));
        ++n;
    }
    name[n] = 0;
    static const pcstr denied[] = { "run_string", "run_script", "cfg_load", "cfg_save", "load", "save", "flush",
        "android_text", "quit", "exit", "dump_all_objects", "vid_restart", "keypress", "rs_", "debug", "script_",
        "ai_dbg", "fs_", "mod", "jump_to_level" };
    for (const pcstr d : denied)
    {
        const size_t len = xr_strlen(d);
        if (!strncmp(name, d, len) && (d[len - 1] == '_' || name[len] == 0))
            return false;
    }
    return true;
}
#endif

xr_vector<shared_str> _tmp_log;
void console_log_cb(void* context, const char* text) { _tmp_log.push_back(text); }
u32 xrServer::OnDelayedMessage(NET_Packet& P, ClientID sender) // Non-Zero means broadcasting with "flags" as returned
{
    u16 type;
    P.r_begin(type);

    // csPlayers.Enter			();

    VERIFY(verify_entities());
    xrClientData* CL = ID_to_client(sender);
    // R_ASSERT2						(CL, make_string("packet type [%d]",type).c_str());

    switch (type)
    {
    case M_CLIENT_REQUEST_CONNECTION_DATA:
    {
        IClient* tmp_client = net_players.GetFoundClient(ClientIdSearchPredicate(sender));
        VERIFY(tmp_client);
        OnCL_Connected(tmp_client);
        // OnCL_Connected				(CL);
    }
    break;
    case M_REMOTE_CONTROL_CMD:
    {
        if (CL->m_admin_rights.m_has_admin_rights)
        {
            string1024 buff;
            P.r_stringZ(buff);
#if defined(XR_PLATFORM_ANDROID)
            // Администратор -- не владелец устройства: скрипты, файлы настроек и выход игры по сети не нужны.
            if (!sv_admin_command_allowed(buff))
            {
                NET_Packet P_denied;
                P_denied.w_begin(M_REMOTE_CONTROL_CMD);
                P_denied.w_stringZ("this command is not allowed remotely");
                SendTo(sender, P_denied, net_flags(TRUE, TRUE));
                Msg("! Radmin [%s]: command refused: %.64s", CL->ps ? CL->ps->getName() : "?", buff);
                break;
            }
#endif
            Msg("* Radmin [%s] is running command: %s", CL->ps->getName(), buff);
            SetLogCB(LogCallback(console_log_cb, nullptr));
            _tmp_log.clear();
            pstr result_command;
            string64 tmp_number_str;
            xr_sprintf(tmp_number_str, " raid:%u", CL->ID.value());
            STRCONCAT(result_command, buff, tmp_number_str);
            Console->Execute(result_command);
            SetLogCB(NULL);

            NET_Packet P_answ;
            for (u32 i = 0; i < _tmp_log.size(); ++i)
            {
                P_answ.w_begin(M_REMOTE_CONTROL_CMD);
                P_answ.w_stringZ(_tmp_log[i]);
                SendTo(sender, P_answ, net_flags(TRUE, TRUE));
            }
        }
        else
        {
            NET_Packet P_answ;
            P_answ.w_begin(M_REMOTE_CONTROL_CMD);
            P_answ.w_stringZ("you dont have admin rights");
            SendTo(sender, P_answ, net_flags(TRUE, TRUE));
        }
    }
    break;
    case M_FILE_TRANSFER: { m_file_transfers->on_message(&P, sender);
    }
    break;
    }
    VERIFY(verify_entities());

    // csPlayers.Leave					();
    return 0;
}

u32 xrServer::OnMessageSync(NET_Packet& P, ClientID sender)
{
    csMessage.Enter();
    u32 ret = OnMessage(P, sender);
    csMessage.Leave();
    return ret;
}

extern float g_fCatchObjectTime;
u32 xrServer::OnMessage(NET_Packet& P, ClientID sender) // Non-Zero means broadcasting with "flags" as returned
{
    u16 type;
    P.r_begin(type);

    VERIFY(verify_entities());
    xrClientData* CL = ID_to_client(sender);
#if defined(XR_PLATFORM_ANDROID)
    // Клиент оригинала ЧН: номера событий -- в наши, разбор -- в формате 1.5.10.
    extern thread_local bool g_net_cs_io;
    struct cs_io_scope
    {
        bool prev;
        explicit cs_io_scope(bool on) : prev(g_net_cs_io) { g_net_cs_io = on; }
        ~cs_io_scope() { g_net_cs_io = prev; }
    } cs_io(CL && CL->m_original_cs);
    if (CL && CL->m_original_cs)
        cs_translate_in(P);
    {
        extern void net_xrmpe_remap_packet(u8* data, u32 size, bool to_pc);
        extern bool g_xrmpe_mode;
        if (g_xrmpe_mode && CL && !CL->flags.bLocal && !CL->m_original_cs)
            net_xrmpe_remap_packet(P.B.data, P.B.count, false);
    }

    // Защита сервера (4.10): сообщения от клиентов -- недоверенный ввод. Неизвестный отправитель --
    // выбрасываем; удалённому клиенту доступны только сообщения, которые клиент вообще шлёт игре
    // (остальные -- служебные между сервером и его собственным клиентом, и по ним любой игрок мог бы
    // рассылать «серверные» сообщения всем, менять уровень, загружать игру, ронять сервер по R_ASSERT).
    if (!CL)
    {
        sv_security_reject("sender-unknown", sender, type);
        return 0;
    }
    if (g_sv_security && !CL->flags.bLocal && !sv_remote_may_send(type))
    {
        sv_security_reject("remote-forbidden", sender, type);
        return 0;
    }
#endif

    switch (type)
    {
    case M_UPDATE:
    {
        Process_update(P, sender); // No broadcast
        VERIFY(verify_entities());
    }
    break;
    case M_SPAWN:
    {
        if (CL->flags.bLocal)
            Process_spawn(P, sender);

        VERIFY(verify_entities());
    }
    break;
    case M_EVENT:
    {
        Process_event(P, sender);
        VERIFY(verify_entities());
    }
    break;
    case M_EVENT_PACK:
    {
        NET_Packet tmpP;
        while (!P.r_eof())
        {
#if defined(XR_PLATFORM_ANDROID)
            // Длину каждого события присылает клиент: не больше остатка пакета, и внутри пакета событий
            // другого пакета событий не бывает (вложенность без предела -- переполнение стека).
            const u32 inner = P.r_u8();
            if (inner < sizeof(u16) || P.r_elapsed() < inner)
            {
                sv_security_reject("event-pack-bounds", sender, type);
                break;
            }
            tmpP.B.count = inner;
            P.r(&tmpP.B.data, inner);
            u16 inner_type;
            std::memcpy(&inner_type, tmpP.B.data, sizeof(inner_type));
            if (inner_type == M_EVENT_PACK)
            {
                sv_security_reject("event-pack-nested", sender, type);
                break;
            }
            OnMessage(tmpP, sender);
            continue;
#endif
            tmpP.B.count = P.r_u8();
            P.r(&tmpP.B.data, tmpP.B.count);

            OnMessage(tmpP, sender);
        };
    }
    break;
    case M_CL_UPDATE:
    {
        xrClientData* CL = ID_to_client(sender);
        if (!CL)
            break;
        CL->net_Ready = TRUE;

#if defined(XR_PLATFORM_ANDROID)
        {
            extern bool g_xrmpe_mode;
            static u32 s_upd_n = 0, s_drop_n = 0;
            if (g_xrmpe_mode && !CL->flags.bLocal)
            {
                if (!CL->net_PassUpdates)
                {
                    if (s_drop_n++ % 100 == 0)
                        Msg("~ xrMPE: M_CL_UPDATE от %s отброшен: net_PassUpdates=0 (%u)", CL->name.c_str(), s_drop_n);
                }
                else if (s_upd_n++ < 5 || s_upd_n % 60 == 0)
                {
                    u16 oid = 0;
                    if (P.r_elapsed() >= 2)
                    {
                        const u32 at = P.r_tell();
                        oid = P.r_u16();
                        P.r_seek(at);
                    }
                    Msg("~ xrMPE: M_CL_UPDATE от %s: объект %u, %u байт (всего %u)", CL->name.c_str(), u32(oid), u32(P.B.count), s_upd_n);
                    string512 hx{};
                    for (u32 i = 0; i < P.B.count && i < 100; ++i)
                        xr_sprintf(hx + i * 3, sizeof(hx) - i * 3, "%02x ", P.B.data[i]);
                    Msg("~   %s", hx);
                }
            }
        }
#endif
        if (!CL->net_PassUpdates)
            break;
#if defined(XR_PLATFORM_ANDROID)
        // M_CL_UPDATE принимает клиент самого сервера и обновляет по номеру любой объект: удалённый игрок
        // мог бы двигать чужие объекты и самого хозяина. Номер -- только у объекта этого же клиента.
        if (g_sv_security && !CL->flags.bLocal)
        {
            if (P.r_elapsed() < sizeof(u16) + sizeof(u32))
                break;
            const u32 at = P.r_tell();
            const u16 object_id = P.r_u16();
            P.r_seek(at);
            CSE_Abstract* owned = ID_to_entity(object_id);
            if (!owned || owned->owner != CL)
            {
                sv_security_reject("update-not-owner", sender, type);
                break;
            }
        }
#endif
        //-------------------------------------------------------------------
        u32 ClientPing = CL->stats.getPing();
        P.w_seek(P.r_tell() + 2, &ClientPing, 4);
        //-------------------------------------------------------------------
        if (SV_Client)
            SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
        VERIFY(verify_entities());
    }
    break;
    case M_MOVE_PLAYERS_RESPOND:
    {
        xrClientData* CL = ID_to_client(sender);
        if (!CL)
            break;
        CL->net_Ready = TRUE;
        CL->net_PassUpdates = TRUE;
    }
    break;
    //-------------------------------------------------------------------
    case M_CL_INPUT:
    {
        xrClientData* CL = ID_to_client(sender);
        if (CL)
            CL->net_Ready = TRUE;
        if (SV_Client)
            SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
        VERIFY(verify_entities());
    }
    break;
    case M_GAMEMESSAGE:
    {
        SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
        VERIFY(verify_entities());
    }
    break;
    case M_CLIENTREADY:
    {
        game->OnPlayerConnectFinished(sender);
        // game->signal_Syncronize	();
        VERIFY(verify_entities());
    }
    break;
    case M_SWITCH_DISTANCE:
    {
        game->switch_distance(P, sender);
        VERIFY(verify_entities());
    }
    break;
    case M_CHANGE_LEVEL:
    {
        if (game->change_level(P, sender))
        {
            SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
        }
        VERIFY(verify_entities());
    }
    break;
    case M_SAVE_GAME:
    {
        game->save_game(P, sender);
        VERIFY(verify_entities());
    }
    break;
    case M_LOAD_GAME:
    {
        game->load_game(P, sender);
        SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
        VERIFY(verify_entities());
    }
    break;
    case M_RELOAD_GAME:
    {
        SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
        VERIFY(verify_entities());
    }
    break;
    case M_SAVE_PACKET:
    {
        Process_save(P, sender);
        VERIFY(verify_entities());
    }
    break;
    case M_CLIENT_REQUEST_CONNECTION_DATA: { AddDelayedPacket(P, sender);
    }
    break;
    case M_CHAT_MESSAGE:
    {
        xrClientData* l_pC = ID_to_client(sender);
        OnChatMessage(&P, l_pC);
    }
    break;
    case M_SV_MAP_NAME:
    {
        xrClientData* l_pC = ID_to_client(sender);
        OnProcessClientMapData(P, l_pC->ID);
    }
    break;
    case M_SV_DIGEST:
    {
        R_ASSERT(CL);
        ProcessClientDigest(CL, &P);
    }
    break;
    case M_CHANGE_LEVEL_GAME:
    {
        ClientID CID;
        CID.set(0xffffffff);
        SendBroadcast(CID, P, net_flags(TRUE, TRUE));
    }
    break;
    case M_CL_AUTH: { game->AddDelayedEvent(P, GAME_EVENT_PLAYER_AUTH, 0, sender);
    }
    break;
    case M_CREATE_PLAYER_STATE: { game->AddDelayedEvent(P, GAME_EVENT_CREATE_PLAYER_STATE, 0, sender);
    }
    break;
    case M_STATISTIC_UPDATE: { SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
    }
    break;
    case M_STATISTIC_UPDATE_RESPOND:
    {
        // client method for collecting statistics are called from two places : 1 - this, 2 -
        // game_sv_mp::WritePlayerStats
        if (GameID() != eGameIDSingle)
        {
            game_sv_mp* my_game = static_cast<game_sv_mp*>(game);
            if (CL)
            {
                my_game->m_async_stats.set_responded(CL->ID);
                if (static_cast<IClient*>(CL) != GetServerClient())
                {
                    game_PlayerState* tmp_ps = CL->ps;
                    u32 tmp_pid = tmp_ps != NULL ? tmp_ps->m_account.profile_id() : 0;
                    Game().m_WeaponUsageStatistic->OnUpdateRespond(&P, CL->m_cdkey_digest, tmp_pid);
                }
            }
            else
            {
                Msg("! ERROR: SV: update respond received from unknown sender");
            }
        }
        // if (SV_Client) SendTo	(SV_Client->ID, P, net_flags(TRUE, TRUE));
    }
    break;
    case M_PLAYER_FIRE:
    {
        if (game)
            game->OnPlayerFire(sender, P);
    }
    break;
    case M_REMOTE_CONTROL_AUTH:
    {
        string512 reason;
        shared_str user;
        shared_str pass;
        P.r_stringZ(user);
        if (0 == xr_stricmp(user.c_str(), "logoff"))
        {
            CL->m_admin_rights.m_has_admin_rights = FALSE;
            if (CL->ps)
            {
                CL->ps->resetFlag(GAME_PLAYER_HAS_ADMIN_RIGHTS);
            }
            xr_strcpy(reason, "logged off");
            Msg("# Remote administrator logged off.");
        }
        else
        {
            P.r_stringZ(pass);
#if defined(XR_PLATFORM_ANDROID)
            // Подбор пароля: пять неудач за минуту -- и дальше попытки не проверяются.
            static std::unordered_map<u32, std::pair<u32, u32>> auth_failures;
            auto& fail = auth_failures[CL->ID.value()];
            const u32 now_s = Device.dwTimeGlobal / 1000;
            if (now_s - fail.second > 60)
                fail = { 0, now_s };
            if (fail.first >= 5)
            {
                Msg("# Remote administrator: too many failed logins from 0x%08x", CL->ID.value());
                xr_strcpy(reason, "too many attempts");
                NET_Packet P_blocked;
                P_blocked.w_begin(M_REMOTE_CONTROL_AUTH);
                P_blocked.w_stringZ(reason);
                SendTo(CL->ID, P_blocked, net_flags(TRUE, TRUE));
                break;
            }
#endif
            bool res = CheckAdminRights(user, pass, reason);
#if defined(XR_PLATFORM_ANDROID)
            if (!res)
                ++fail.first;
#endif
            if (res)
            {
                CL->m_admin_rights.m_has_admin_rights = TRUE;
                CL->m_admin_rights.m_dwLoginTime = Device.dwTimeGlobal;
                if (CL->ps)
                {
                    CL->ps->setFlag(GAME_PLAYER_HAS_ADMIN_RIGHTS);
                }
                Msg("# User [%s] logged as remote administrator.", user.c_str());
            }
            else
                Msg("# User [%s] tried to login as remote administrator. Access denied.", user.c_str());
        }
        NET_Packet P_answ;
        P_answ.w_begin(M_REMOTE_CONTROL_AUTH);
        P_answ.w_stringZ(reason);
        SendTo(CL->ID, P_answ, net_flags(TRUE, TRUE));
    }
    break;

    case M_REMOTE_CONTROL_CMD: { AddDelayedPacket(P, sender);
    }
    break;
    case M_BATTLEYE: {
    }
    break;
    case M_FILE_TRANSFER: { AddDelayedPacket(P, sender);
    }
    break;
    case M_SECURE_KEY_SYNC: { PerformSecretKeysSyncAck(CL, P);
    }
    break;
    case M_SECURE_MESSAGE: { OnSecureMessage(P, CL);
    }
    break;
    }

    VERIFY(verify_entities());

    return IPureServer::OnMessage(P, sender);
}

bool xrServer::CheckAdminRights(const shared_str& user, const shared_str& pass, string512& reason)
{
    bool res = false;
    string_path fn;
    FS.update_path(fn, "$app_data_root$", "radmins.ltx");
    if (FS.exist(fn))
    {
        CInifile ini(fn);
        if (ini.line_exist("radmins", user.c_str()))
        {
            if (ini.r_string("radmins", user.c_str()) == pass)
            {
                xr_strcpy(reason, sizeof(reason), "Access permitted.");
                res = true;
            }
            else
            {
                xr_strcpy(reason, sizeof(reason), "Access denied. Wrong password.");
            }
        }
        else
            xr_strcpy(reason, sizeof(reason), "Access denied. No such user.");
    }
    else
        xr_strcpy(reason, sizeof(reason), "Access denied.");

    return res;
}

void xrServer::SendTo_LL(ClientID ID, void* data, u32 size, u32 dwFlags, u32 dwTimeout)
{
    if ((SV_Client && SV_Client->ID == ID) || (psNET_direct_connect))
    {
        // optimize local traffic
        Level().OnMessage(data, size);
    }
    else
    {
        IClient* pClient = ID_to_client(ID);
        VERIFY2(pClient && pClient->flags.bConnected, "trying to send packet to disconnected client");
        if (!pClient || !pClient->flags.bConnected)
            return;
#if defined(XR_PLATFORM_ANDROID)
        if (static_cast<xrClientData*>(pClient)->m_original_cs)
        {
            NET_Packet cs;
            if (cs_translate_out(data, size, cs))
                IPureServer::SendTo_Buf(ID, cs.B.data, cs.B.count, dwFlags, dwTimeout);
            return;
        }
        {
            extern void net_xrmpe_remap_packet(u8* data, u32 size, bool to_pc);
            extern bool g_xrmpe_mode;
            if (g_xrmpe_mode && size >= 2 && size <= NET_PacketSizeLimit)
            {
                u8 tmp[NET_PacketSizeLimit];
                std::memcpy(tmp, data, size);
                net_xrmpe_remap_packet(tmp, size, true);
                u32 out_size = size;
                u16 pkt_type = 0;
                std::memcpy(&pkt_type, tmp, sizeof(pkt_type));
                if (pkt_type != M_GAMEMESSAGE && pkt_type != M_UPDATE && pkt_type != M_SPAWN)
                {
                    static int s_any_log = 0;
                    if (++s_any_log <= 400)
                    {
                        string512 hex{};
                        for (u32 i = 0; i < size && i < 60; ++i)
                            xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", tmp[i]);
                        Msg("~ xrMPE: пакет ПК-клиенту тип %u (%u байт): %s", u32(pkt_type), size, hex);
                    }
                }
                if (pkt_type == M_GAMEMESSAGE)
                {
                    static int s_gm_log = 0;
                    if (++s_gm_log <= 80)
                    {
                        string512 hex{};
                        for (u32 i = 0; i < size && i < 150; ++i)
                            xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", tmp[i]);
                        Msg("~ xrMPE: игровое сообщение ПК-клиенту (%u байт): %s", size, hex);
                    }
                }
                if (pkt_type == M_GAMEMESSAGE && size >= 6)
                {
                    // У ПК-мода номер игрового сообщения -- u16 (у OpenXRay u32): без этого клиент ПК читал ClientID и
                    // состояние игрока со сдвигом на 2 байта, принимал свой игрок за чужого и падал/ставил «Игра окончена».
                    // Сообщения, которые мы уже пишем в u16 (тип 0x38), узнаём по ненулевому старшему слову.
                    u32 gm_id = 0;
                    std::memcpy(&gm_id, tmp + 2, sizeof(gm_id));
                    if (gm_id < 0x30)
                    {
                        std::memmove(tmp + 4, tmp + 6, size - 6);
                        out_size = size - 2;
                    }
                }
                if (pkt_type == M_CHAT_MESSAGE && size > 4)
                {
                    // Чат ПК-мода: команда одним байтом (s8), без метки команды в конце; у нас -- s16 и метка.
                    std::memmove(tmp + 3, tmp + 4, size - 4);
                    u32 i = 3;
                    while (i < size - 1 && tmp[i])
                        ++i;
                    ++i;
                    while (i < size - 1 && tmp[i])
                        ++i;
                    ++i;
                    out_size = std::min<u32>(i, size - 1);
                }
                IPureServer::SendTo_Buf(ID, tmp, out_size, dwFlags, dwTimeout);
                return;
            }
        }
#endif

        IPureServer::SendTo_Buf(ID, data, size, dwFlags, dwTimeout);
    }
}
void xrServer::SendBroadcast(ClientID exclude, NET_Packet& P, u32 dwFlags)
{
    struct ClientExcluderPredicate
    {
        ClientID id_to_exclude;
        ClientExcluderPredicate(ClientID exclude) : id_to_exclude(exclude) {}
        bool operator()(IClient* client)
        {
            xrClientData* tmp_client = static_cast<xrClientData*>(client);
            if (client->ID == id_to_exclude)
                return false;
            if (!client->flags.bConnected)
                return false;
            if (!tmp_client->net_Accepted)
                return false;
            return true;
        }
    };
    struct ClientSenderFunctor
    {
        xrServer* m_owner;
        void* m_data;
        u32 m_size;
        u32 m_dwFlags;
        ClientSenderFunctor(xrServer* owner, void* data, u32 size, u32 dwFlags)
            : m_owner(owner), m_data(data), m_size(size), m_dwFlags(dwFlags)
        {
        }
        void operator()(IClient* client) { m_owner->SendTo_LL(client->ID, m_data, m_size, m_dwFlags); }
    };
    ClientSenderFunctor temp_functor(this, P.B.data, P.B.count, dwFlags);
    net_players.ForFoundClientsDo(ClientExcluderPredicate(exclude), temp_functor);
}
//--------------------------------------------------------------------
CSE_Abstract* xrServer::entity_Create(pcstr name) { return F_entity_Create(name); }
void xrServer::entity_Destroy(CSE_Abstract*& P)
{
#ifdef DEBUG
    if (dbg_net_Draw_Flags.test(dbg_destroy))
        Msg("xrServer::entity_Destroy : [%d][%s][%s]", P->ID, P->name(), P->name_replace());
#endif
    R_ASSERT(P);
    entities.erase(P->ID);
    m_tID_Generator.vfFreeID(P->ID, Device.TimerAsync());

    if (P->owner && P->owner->owner == P)
        P->owner->owner = NULL;

    P->owner = NULL;
    if (!ai().get_alife() || !P->m_bALifeControl)
    {
        F_entity_Destroy(P);
    }
}

#if defined(XR_PLATFORM_ANDROID)
#include <arpa/inet.h>
#include <ifaddrs.h>
static bool sv_address_is_local(xrServer* server, ClientID id)
{
    ip_address a;
    if (!server->GetClientAddress(id, a))
        return false;
    const u8 octets[4] = { u8(a.m_data.a1), u8(a.m_data.a2), u8(a.m_data.a3), u8(a.m_data.a4) };
    if (octets[0] == 127)
        return true;
    bool local = false;
    ifaddrs* list = nullptr;
    if (getifaddrs(&list) == 0)
    {
        for (const ifaddrs* i = list; i && !local; i = i->ifa_next)
        {
            if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
                continue;
            const auto* in = reinterpret_cast<const sockaddr_in*>(i->ifa_addr);
            u8 mine[4];
            std::memcpy(mine, &in->sin_addr.s_addr, sizeof(mine));
            local = !std::memcmp(mine, octets, sizeof(mine));
        }
        freeifaddrs(list);
    }
    return local;
}
#endif

//--------------------------------------------------------------------
void xrServer::Server_Client_Check(IClient* CL)
{
    if (SV_Client && SV_Client->ID == CL->ID)
    {
        if (!CL->flags.bConnected)
        {
            SV_Client = NULL;
        };
        return;
    };

    if (SV_Client && SV_Client->ID != CL->ID)
    {
        return;
    };

    if (!CL->flags.bConnected)
    {
        return;
    };

#if defined(XR_PLATFORM_ANDROID)
    // Номер процесса присылает сам клиент: кто знает номер процесса сервера, объявил бы себя «клиентом
    // сервера» и получил все его права. Своим считается только тот, кто пришёл с адреса этого устройства.
    if (static_cast<int>(CL->process_id) == GetCurrentProcessId() && (!g_sv_security || sv_address_is_local(this, CL->ID)))
#else
    if (static_cast<int>(CL->process_id) == GetCurrentProcessId())
#endif
    {
        CL->flags.bLocal = 1;
        SV_Client = (xrClientData*)CL;
        Msg("New SV client 0x%08x", SV_Client->ID.value());
    }
    else
    {
        CL->flags.bLocal = 0;
    }
};

bool xrServer::OnCL_QueryHost()
{
    if (game->Type() == eGameIDSingle)
        return false;
    return (GetClientsCount() != 0);
};

CSE_Abstract* xrServer::GetEntity(u32 Num)
{
    xrS_entities::iterator I = entities.begin(), E = entities.end();
    for (u32 C = 0; I != E; ++I, ++C)
    {
        if (C == Num)
            return I->second;
    };
    return NULL;
};

void xrServer::OnChatMessage(NET_Packet* P, xrClientData* CL)
{
    if (!CL->net_Ready)
        return;

    struct MessageSenderController
    {
        xrServer* m_owner;
        s16 m_team;
        game_PlayerState* m_sender_ps;
        NET_Packet* m_packet;
        MessageSenderController(xrServer* owner) : m_owner(owner) {}
        void operator()(IClient* client)
        {
            xrClientData* xr_client = static_cast<xrClientData*>(client);
            game_PlayerState* ps = xr_client->ps;
            if (!ps)
                return;
            if (!xr_client->net_Ready)
                return;
            if (m_team != -1 && ps->team != m_team)
                return;
            if (m_sender_ps->testFlag(GAME_PLAYER_FLAG_VERY_VERY_DEAD) &&
                !ps->testFlag(GAME_PLAYER_FLAG_VERY_VERY_DEAD))
            {
                return;
            }
            m_owner->SendTo(client->ID, *m_packet);
        }
    };
    MessageSenderController mesenger(this);
#if defined(XR_PLATFORM_ANDROID)
    // Сообщение собирает сервер: имя автора -- из его записи (клиент мог бы подписаться чужим), команда
    // -- его собственная (иначе можно читать чат чужой команды), текст -- без управляющих символов и не
    // длиннее предела.
    if (!CL->ps)
        return;
    NET_Packet rebuilt;
    {
        const s16 asked = P->r_s16();
        string256 name_in;
        P->r_stringZ(name_in);
        string256 text_in;
        P->r_stringZ(text_in);
        const s16 team_label = P->r_elapsed() >= sizeof(s16) ? P->r_s16() : 0;
        string256 text_out;
        u32 n = 0;
        for (const char* c = text_in; *c && n + 1 < sizeof(text_out) && n < 200; ++c)
            if (static_cast<unsigned char>(*c) >= 0x20)
                text_out[n++] = *c;
        text_out[n] = 0;
        if (!n)
            return;
        rebuilt.w_begin(M_CHAT_MESSAGE);
        const s16 team = asked == -1 ? s16(-1) : CL->ps->team;
        rebuilt.w_s16(team);
        rebuilt.w_stringZ(CL->ps->getName());
        rebuilt.w_stringZ(text_out);
        rebuilt.w_s16(team_label < 0 || team_label > 2 ? s16(0) : team_label);
        mesenger.m_team = team;
        mesenger.m_sender_ps = CL->ps;
        mesenger.m_packet = &rebuilt;
        ForEachClientDoSender(mesenger);
        return;
    }
#endif
    mesenger.m_team = P->r_s16();
    mesenger.m_sender_ps = CL->ps;
    mesenger.m_packet = P;
    ForEachClientDoSender(mesenger);
};

#ifdef DEBUG

static BOOL _ve_initialized = FALSE;
static BOOL _ve_use = TRUE;

bool xrServer::verify_entities() const
{
    if (!_ve_initialized)
    {
        _ve_initialized = TRUE;
        if (strstr(Core.Params, "-~ve"))
            _ve_use = FALSE;
    }
    if (!_ve_use)
        return true;

    xrS_entities::const_iterator I = entities.begin();
    xrS_entities::const_iterator E = entities.end();
    for (; I != E; ++I)
    {
        VERIFY2((*I).first != 0xffff, "SERVER : Invalid entity id as a map key - 0xffff");
        VERIFY2((*I).second, "SERVER : Null entity object in the map");
        VERIFY3((*I).first == (*I).second->ID,
            "SERVER : ID mismatch - map key doesn't correspond to the real entity ID", (*I).second->name_replace());
        verify_entity((*I).second);
    }
    return (true);
}

void xrServer::verify_entity(const CSE_Abstract* entity) const
{
    VERIFY(entity->m_wVersion != 0);
    if (entity->ID_Parent != 0xffff)
    {
        xrS_entities::const_iterator J = entities.find(entity->ID_Parent);
        VERIFY2(J != entities.end(),
            make_string("SERVER : Cannot find parent in the map [%s][%s]", entity->name_replace(), entity->name())
                .c_str());
        VERIFY3((*J).second, "SERVER : Null entity object in the map", entity->name_replace());
        VERIFY3((*J).first == (*J).second->ID,
            "SERVER : ID mismatch - map key doesn't correspond to the real entity ID", (*J).second->name_replace());
        VERIFY3(std::find((*J).second->children.begin(), (*J).second->children.end(), entity->ID) !=
                (*J).second->children.end(),
            "SERVER : Parent/Children relationship mismatch - Object has parent, but corresponding parent doesn't have "
            "children",
            (*J).second->name_replace());
    }

    xr_vector<u16>::const_iterator I = entity->children.begin();
    xr_vector<u16>::const_iterator E = entity->children.end();
    for (; I != E; ++I)
    {
        VERIFY3(*I != 0xffff, "SERVER : Invalid entity children id - 0xffff", entity->name_replace());
        xrS_entities::const_iterator J = entities.find(*I);
        VERIFY3(J != entities.end(), "SERVER : Cannot find children in the map", entity->name_replace());
        VERIFY3((*J).second, "SERVER : Null entity object in the map", entity->name_replace());
        VERIFY3((*J).first == (*J).second->ID,
            "SERVER : ID mismatch - map key doesn't correspond to the real entity ID", (*J).second->name_replace());
        VERIFY3((*J).second->ID_Parent == entity->ID,
            "SERVER : Parent/Children relationship mismatch - Object has children, but children doesn't have parent",
            (*J).second->name_replace());
    }
}

#endif // DEBUG

void xrServer::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    stats.FrameEnd();
    font.OutNext("Server:");
    font.OutNext("- update:     %2.2fms, %d", stats.Update.result, stats.Update.count);
    m_updator.CompressStats.FrameEnd();
    font.OutNext("- compress:   %2.2fms", m_updator.CompressStats.result);
    m_updator.CompressStats.FrameStart();
    stats.FrameStart();
}

shared_str xrServer::level_name(const shared_str& server_options) const { return (game->level_name(server_options)); }
shared_str xrServer::level_version(const shared_str& server_options) const
{
    return (game_sv_GameState::parse_level_version(server_options));
}

void xrServer::create_direct_client()
{
    SClientConnectData cl_data;
    cl_data.clientID.set(1);
    xr_strcpy(cl_data.name, "single_player");
    cl_data.process_id = GetCurrentProcessId();
    new_client(&cl_data);
}

void xrServer::ProceedDelayedPackets()
{
    ZoneScoped;
    DelayedPackestCS.Enter();
    while (!m_aDelayedPackets.empty())
    {
        DelayedPacket& DPacket = *m_aDelayedPackets.begin();
        OnDelayedMessage(DPacket.Packet, DPacket.SenderID);
        //		OnMessage(DPacket.Packet, DPacket.SenderID);
        m_aDelayedPackets.pop_front();
    }
    DelayedPackestCS.Leave();
};

void xrServer::AddDelayedPacket(NET_Packet& Packet, ClientID Sender)
{
    DelayedPackestCS.Enter();

    m_aDelayedPackets.push_back(DelayedPacket());
    DelayedPacket* NewPacket = &(m_aDelayedPackets.back());
    NewPacket->SenderID = Sender;
    CopyMemory(&(NewPacket->Packet), &Packet, sizeof(NET_Packet));

    DelayedPackestCS.Leave();
}

u32 g_sv_dwMaxClientPing = 2000;
u32 g_sv_time_for_ping_check = 15000; // 15 sec
u8 g_sv_maxPingWarningsCount = 5;

void xrServer::PerformCheckClientsForMaxPing()
{
    ZoneScoped;

    struct MaxPingClientDisconnector
    {
        xrServer* m_owner;
        MaxPingClientDisconnector(xrServer* owner) : m_owner(owner) {}
        void operator()(IClient* client)
        {
            xrClientData* Client = static_cast<xrClientData*>(client);
            game_PlayerState* ps = Client->ps;
            if (!ps)
                return;

            if (client == m_owner->GetServerClient())
                return;

            if (ps->ping > g_sv_dwMaxClientPing &&
                Client->m_ping_warn.m_dwLastMaxPingWarningTime + g_sv_time_for_ping_check < Device.dwTimeGlobal)
            {
                ++Client->m_ping_warn.m_maxPingWarnings;
                Client->m_ping_warn.m_dwLastMaxPingWarningTime = Device.dwTimeGlobal;

                if (Client->m_ping_warn.m_maxPingWarnings >= g_sv_maxPingWarningsCount)
                { // kick
                    pstr reason;
                    STRCONCAT(reason, StringTable().translate("st_kicked_by_server").c_str());
                    Level().Server->DisconnectClient(Client, reason);
                }
                else
                { // send warning
                    NET_Packet P;
                    P.w_begin(M_CLIENT_WARN);
                    P.w_u8(1); // 1 means max-ping-warning
                    P.w_u16(ps->ping);
                    P.w_u8(Client->m_ping_warn.m_maxPingWarnings);
                    P.w_u8(g_sv_maxPingWarningsCount);
                    m_owner->SendTo(Client->ID, P, net_flags(FALSE, TRUE));
                }
            }
        }
    };
    MaxPingClientDisconnector temp_functor(this);
    ForEachClientDoSender(temp_functor);
}

extern s32 g_sv_dm_dwFragLimit;
extern s32 g_sv_ah_dwArtefactsNum;
extern s32 g_sv_dm_dwTimeLimit;
extern int g_sv_ah_iReinforcementTime;
extern int g_sv_mp_iDumpStatsPeriod;
extern BOOL g_bCollectStatisticData;

// xr_token game_types[];
LPCSTR GameTypeToString(EGameIDs gt, bool bShort);

void xrServer::GetServerInfo(CServerInfo* si)
{
    string32 tmp;
    string256 tmp256;

    si->AddItem("Server port", xr_itoa(GetPort(), tmp, 10), RGB(128, 128, 255));
    LPCSTR time =
        InventoryUtilities::GetTimeAsString(Device.dwTimeGlobal, InventoryUtilities::etpTimeToSecondsAndDay).c_str();
    si->AddItem("Uptime", time, RGB(255, 228, 0));

    //	xr_strcpy( tmp256, get_token_name(game_types, game->Type() ) );
    xr_strcpy(tmp256, GameTypeToString(game->Type(), true));
    if (game->Type() == eGameIDDeathmatch || game->Type() == eGameIDTeamDeathmatch)
    {
        xr_strcat(tmp256, " [");
        xr_strcat(tmp256, xr_itoa(g_sv_dm_dwFragLimit, tmp, 10));
        xr_strcat(tmp256, "] ");
    }
    else if (game->Type() == eGameIDArtefactHunt || game->Type() == eGameIDCaptureTheArtefact)
    {
        xr_strcat(tmp256, " [");
        xr_strcat(tmp256, xr_itoa(g_sv_ah_dwArtefactsNum, tmp, 10));
        xr_strcat(tmp256, "] ");
    }

    // if ( g_sv_dm_dwTimeLimit > 0 )
    {
        xr_strcat(tmp256, " time limit [");
        xr_strcat(tmp256, xr_itoa(g_sv_dm_dwTimeLimit, tmp, 10));
        xr_strcat(tmp256, "] ");
    }
    if (game->Type() == eGameIDArtefactHunt || game->Type() == eGameIDCaptureTheArtefact)
    {
        xr_strcat(tmp256, " RT [");
        xr_strcat(tmp256, xr_itoa(g_sv_ah_iReinforcementTime, tmp, 10));
        xr_strcat(tmp256, "]");
    }
    si->AddItem("Game type", tmp256, RGB(128, 255, 255));

    if (g_pGameLevel)
    {
        time = InventoryUtilities::GetGameTimeAsString(InventoryUtilities::etpTimeToMinutes).c_str();

        xr_strcpy(tmp256, time);
        if (g_sv_mp_iDumpStatsPeriod > 0)
        {
            xr_strcat(tmp256, " statistic [");
            xr_strcat(tmp256, xr_itoa(g_sv_mp_iDumpStatsPeriod, tmp, 10));
            xr_strcat(tmp256, "]");
            if (g_bCollectStatisticData)
            {
                xr_strcat(tmp256, "[weapons]");
            }
        }
        si->AddItem("Game time", tmp256, RGB(205, 228, 178));
    }
}

void xrServer::AddCheater(shared_str const& reason, ClientID const& cheaterID)
{
    CheaterToKick new_cheater;
    new_cheater.reason = reason;
    new_cheater.cheater_id = cheaterID;
    m_cheaters.push_back(new_cheater);
}

void xrServer::KickCheaters()
{
    for (cheaters_t::iterator i = m_cheaters.begin(), ie = m_cheaters.end(); i != ie; ++i)
    {
        IClient* tmp_client = GetClientByID(i->cheater_id);
        if (!tmp_client)
        {
            Msg("! ERROR: KickCheaters: client [%u] not found", i->cheater_id.value());
            continue;
        }
        const ClientID tmp_client_id = tmp_client->ID;
        DisconnectClient(tmp_client, i->reason.c_str());

        NET_Packet P;
        P.w_begin(M_GAMEMESSAGE);
        P.w_u32(GAME_EVENT_SERVER_STRING_MESSAGE);
        P.w_stringZ(i->reason.c_str() + 2);
        Level().Server->SendBroadcast(tmp_client_id, P);
    }
    m_cheaters.clear();
}

void xrServer::MakeScreenshot(ClientID const& admin_id, ClientID const& cheater_id)
{
    Log("~ Server screenshot request is not supported.");
    return;
    if ((cheater_id == SV_Client->ID) && GEnv.isDedicatedServer)
    {
        return;
    }
    for (const auto& screenshot_proxy : m_screenshot_proxies)
    {
        if (!screenshot_proxy->is_active())
        {
            screenshot_proxy->make_screenshot(admin_id, cheater_id);
            Msg("* admin [%d] is making screeshot of client [%d]", admin_id.value(), cheater_id.value());
            return;
        }
    }
    Msg("! ERROR: SV: not enough file transfer proxies for downloading screenshot, please try later ...");
}
void xrServer::MakeConfigDump(ClientID const& admin_id, ClientID const& cheater_id)
{
    if ((cheater_id == SV_Client->ID) && GEnv.isDedicatedServer)
    {
        return;
    }
    for (const auto& screenshot_proxy : m_screenshot_proxies)
    {
        if (!screenshot_proxy->is_active())
        {
            screenshot_proxy->make_config_dump(admin_id, cheater_id);
            Msg("* admin [%d] is making config dump of client [%d]", admin_id.value(), cheater_id.value());
            return;
        }
    }
    Msg("! ERROR: SV: not enough file transfer proxies for downloading file, please try later ...");
}

void xrServer::initialize_screenshot_proxies()
{
    for (auto& screenshot_proxy : m_screenshot_proxies)
    {
        screenshot_proxy = xr_new<clientdata_proxy>(m_file_transfers);
    }
}

void xrServer::deinitialize_screenshot_proxies()
{
    for (auto& screenshot_proxy : m_screenshot_proxies)
    {
        xr_delete(screenshot_proxy);
    }
}

struct PlayerInfoWriter
{
    NET_Packet* dest;
    void operator()(IClient* C)
    {
        xrClientData* tmp_client = smart_cast<xrClientData*>(C);
        if (!tmp_client)
            return;

        dest->w_clientID(tmp_client->ID);
        dest->w_stringZ(tmp_client->m_cAddress.to_string().c_str());
        dest->w_stringZ(tmp_client->m_cdkey_digest);
    }
}; // struct PlayerInfoWriter

void xrServer::SendPlayersInfo(ClientID const& to_client)
{
    PlayerInfoWriter tmp_functor;
    NET_Packet tmp_packet;
    tmp_packet.w_begin(M_GAMEMESSAGE);
    tmp_packet.w_u32(GAME_EVENT_PLAYERS_INFO_REPLY);
    tmp_functor.dest = &tmp_packet;
    ForEachClientDo(tmp_functor);
    SendTo(to_client, tmp_packet, net_flags(TRUE, TRUE));
}
