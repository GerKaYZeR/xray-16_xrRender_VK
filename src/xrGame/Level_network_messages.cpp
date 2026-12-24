#include "StdAfx.h"
#include "xrEngine/xr_level_controller.h"
#include "Entity.h"
#include "xrServer_Objects.h"
#include "Level.h"
#include "xrMessages.h"
#include "game_cl_base.h"
#include "NET_Queue.h"

#include "xrServer.h"
#include "Actor.h"
#include "Artefact.h"
#include "game_cl_base_weapon_usage_statistic.h"
#include "ai_space.h"
#include "saved_game_wrapper.h"
#include "xrAICore/Navigation/level_graph.h"
#include "file_transfer.h"
#include "Message_Filter.h"
#include "xrPhysics/IPHWorld.h"

extern LPCSTR map_ver_string;
pstr remove_version_option(LPCSTR opt_str, pstr new_opt_str, u32 new_opt_str_size)
{
    LPCSTR temp_substr = strstr(opt_str, map_ver_string);
    if (!temp_substr)
    {
        xr_strcpy(new_opt_str, new_opt_str_size, opt_str);
        return new_opt_str;
    }
    strncpy_s(new_opt_str, new_opt_str_size, opt_str, static_cast<size_t>(temp_substr - opt_str - 1));
    temp_substr = strchr(temp_substr, '/');
    if (!temp_substr)
        return new_opt_str;

    xr_strcat(new_opt_str, new_opt_str_size, temp_substr);
    return new_opt_str;
}

#ifdef DEBUG
s32 lag_simmulator_min_ping = 0;
s32 lag_simmulator_max_ping = 0;
static bool SimmulateNetworkLag()
{
    static u32 max_lag_time = 0;

    if (!lag_simmulator_max_ping && !lag_simmulator_min_ping)
        return false;

    if (!max_lag_time || (max_lag_time <= Device.dwTimeGlobal))
    {
        CRandom tmp_random(Device.dwTimeGlobal);
        max_lag_time = Device.dwTimeGlobal + tmp_random.randI(lag_simmulator_min_ping, lag_simmulator_max_ping);
        return false;
    }
    return true;
}
#endif

#if defined(XR_PLATFORM_ANDROID)
int g_net_compat_dump = 0; // консоль net_compat_dump
bool g_net_cs_raw_action = false; // net_cs_action: код действия -- как есть, без перевода
bool g_net_protocol_error = false; // разбор сообщения сервера вышел за его конец
#endif

#if defined(XR_PLATFORM_ANDROID)
// Номера событий GE_* у оригинального ЧН 1.5.10. По дампам: 0..25 совпадают с
// нашими, событий GE_INV_BOX_STATUS и GE_INV_OWNER_STATUS (26, 27) у него нет --
// дальше всё сдвинуто на 2 (его 26 -- наш GE_ZONE_STATE_CHANGE 28, его 32 --
// наш GE_GAME_EVENT 34: так шлёт сам оригинальный клиент).
// net_cs_ge_shift 3 -- прежний вариант, где считалось, что нет и
// GE_ACTOR_MAX_HEALTH (оставлен для сравнения на публичных серверах).
int g_net_cs_ge_shift = 2;
u16 net_cs_event_in(u16 id)
{
    if (id < 26)
        return id;
    if (g_net_cs_ge_shift == 3 && id >= 30)
        return u16(id + 3);
    return u16(id + 2);
}
u16 net_cs_event_out(u16 id)
{
    if (id < GE_INV_BOX_STATUS)
        return id;
    if (id < GE_ZONE_STATE_CHANGE)
        return u16(-1); // у оригинального ЧН такого события нет
    if (g_net_cs_ge_shift == 3)
    {
        if (id == GE_ACTOR_MAX_HEALTH)
            return u16(-1);
        if (id > GE_ACTOR_MAX_HEALTH)
            return u16(id - 3);
    }
    return u16(id - 2);
}

// Коды игровых действий (GE_INV_ACTION: смена оружия, стрельба, перезарядка...)
// у оригинального ЧН 1.5.10 -- по порядку его таблицы действий (строки его
// xrGame.dll). У OpenXRay таблица перестроена (kLOOK_AROUND, kENGINE,
// kCAM_AUTOAIM...), поэтому код переводится через имя действия.
static const pcstr cs_actions[] = { "left", "right", "up", "down", "jump", "crouch", "crouch_toggle", "accel",
    "sprint_toggle", "forward", "back", "lstrafe", "rstrafe", "llookout", "rlookout", "cam_1", "cam_2", "cam_3",
    "cam_4", "cam_zoom_in", "cam_zoom_out", "torch", "night_vision", "show_detector", "wpn_1", "wpn_2", "wpn_3",
    "wpn_4", "wpn_5", "wpn_6", "artefact", "wpn_next", "wpn_fire", "wpn_zoom", "wpn_zoom_inc", "wpn_zoom_dec",
    "wpn_reload", "wpn_func", "wpn_firemode_prev", "wpn_firemode_next", "pause", "drop", "use", "scores", "chat",
    "chat_team", "screenshot", "quit", "console", "inventory", "buy_menu", "skin_menu", "team_menu", "active_jobs",
    "map", "contacts", "ext_1", "vote_begin", "vote", "vote_yes", "vote_no", "next_slot", "prev_slot" };

static u16 net_cs_action(u16 cmd, bool incoming)
{
    if (incoming)
    {
        if (cmd < std::size(cs_actions))
            return u16(ActionNameToId(cs_actions[cmd], true));
        return cmd;
    }
    pcstr name = IdToActionName(EGameActions(cmd));
    if (name)
        for (u16 i = 0; i < std::size(cs_actions); ++i)
            if (!xr_strcmp(cs_actions[i], name))
                return i;
    return cmd;
}

// Номера событий ПК-мода xrMPE: по дампу его клиента GE_GAME_EVENT у него 36, у нас 34; 0..25 совпадают
// (info_transfer 15, wpn_state 19, inv_action 25). Где именно появились два лишних события между 26 и 34 --
// не сверено, сдвигаем всё от нашего GE_GAME_EVENT.
static u16 xrmpe_ev(u16 id, bool to_pc)
{
    if (to_pc)
        return id >= 34 && id != u16(-1) ? u16(id + 2) : id;
    return id >= 36 && id != u16(-1) ? u16(id - 2) : id;
}
void net_xrmpe_remap_packet(u8* data, u32 size, bool to_pc)
{
    if (size < 2)
        return;
    u16 type;
    std::memcpy(&type, data, sizeof(type));
    const auto one = [&](u8* ev, u32 n) {
        if (n < 8)
            return;
        u16 id;
        std::memcpy(&id, ev + 6, sizeof(id));
        id = xrmpe_ev(id, to_pc);
        std::memcpy(ev + 6, &id, sizeof(id));
    };
    if (type == M_EVENT)
        one(data, size);
    else if (type == M_EVENT_PACK)
    {
        for (u32 pos = 2; pos < size;)
        {
            const u32 n = data[pos];
            if (pos + 1 + n > size)
                break;
            one(data + pos + 1, n);
            pos += 1 + n;
        }
    }
}

// Событие в пакете: u16 сообщение, u32 время, u16 тип -- тип со смещения 6,
// получатель -- 8, дальше данные события.
void net_cs_remap_event(u8* data, u32 size, bool incoming)
{
    if (size < 8)
        return;
    u16 id;
    std::memcpy(&id, data + 6, sizeof(id));
    const u16 ours = incoming ? net_cs_event_in(id) : id;
    id = incoming ? ours : net_cs_event_out(id);
    std::memcpy(data + 6, &id, sizeof(id));
    // Состояния предмета в руках: у ЧН 1.5.10 покой 0, достаётся 1, убирается 2,
    // спрятан 3 (по дампам); у нас спрятан 0, покой 1, достаётся 2, убирается 3.
    // Остальные (огонь 5, перезарядка 7...) совпадают. Сервер ЧН ведёт
    // состояния оружия клиента этим событием: без перевода «покой» был
    // «спрятан», и оружие не доставалось.
    if (ours == GE_WPN_STATE_CHANGE && size >= 11)
    {
        static constexpr u8 cs_to_ours[4] = { 1, 2, 3, 0 };
        static constexpr u8 ours_to_cs[4] = { 3, 0, 1, 2 };
        u8& st = data[10];
        const u8 was = st;
        if (st < 4)
            st = incoming ? cs_to_ours[st] : ours_to_cs[st];
        if (g_net_compat_dump)
        {
            u16 dest;
            std::memcpy(&dest, data + 8, sizeof(dest));
            Msg("~ сеть: состояние оружия %u %s: %u -> %u", u32(dest), incoming ? "от сервера" : "серверу",
                u32(was), u32(st));
        }
    }
    extern bool g_net_cs_raw_action;
    if (ours == GE_INV_ACTION && size >= 12 && !g_net_cs_raw_action)
    {
        u16 cmd;
        std::memcpy(&cmd, data + 10, sizeof(cmd));
        cmd = net_cs_action(cmd, incoming);
        std::memcpy(data + 10, &cmd, sizeof(cmd));
    }
}
#endif

void CLevel::ClientReceive()
{
    ZoneScoped;

    m_dwRPC = 0;
    m_dwRPS = 0;

    if (IsDemoPlayStarted())
    {
        SimulateServerUpdate();
    }
#ifdef DEBUG
    if (SimmulateNetworkLag())
        return;
#endif
    StartProcessQueue();
#if defined(XR_PLATFORM_ANDROID)
    const u32 overruns_before = g_net_packet_overruns;
#endif
    for (NET_Packet* P = net_msg_Retreive(); P; P = net_msg_Retreive())
    {
        if (IsDemoSaveStarted())
        {
            SavePacket(*P);
        }
        //-----------------------------------------------------
        m_dwRPC++;
        m_dwRPS += P->B.count;
        //-----------------------------------------------------
        u16 m_type;
        u16 ID;
        P->r_begin(m_type);
#if defined(XR_PLATFORM_ANDROID)
        const u32 overruns_packet = g_net_packet_overruns;
        const u32 packet_size = P->B.count;
#endif
#if defined(XR_PLATFORM_ANDROID)
        // Отладка совместимости с оригинальным ЧН 1.5.10: типы первых сообщений
        // в журнал, состояние игры и игроков -- целиком в файлы net_<n>_<тип>.bin.
        if (g_net_compat_dump)
        {
            static u32 dumped = 0;
            // M_UPDATE без обновлений объектов (одно состояние игры) -- не в файлы
            const bool bare_update = m_type == M_UPDATE && P->B.count <= 64;
            if (dumped < 20000 && !bare_update)
            {
                ++dumped;
                if (m_type != M_UPDATE && m_type != M_UPDATE_OBJECTS && m_type != M_COMPRESSED_UPDATE_OBJECTS)
                    Msg("~ сеть: сообщение %u, %u байт", u32(m_type), u32(P->B.count));
                if (m_type == M_SV_CONFIG_GAME || m_type == M_SV_CONFIG_NEW_CLIENT ||
                    m_type == M_GAMEMESSAGE || m_type == M_EVENT || m_type == M_EVENT_PACK ||
                    m_type == M_SPAWN || m_type == M_UPDATE)
                {
                    string_path fn, name;
                    xr_sprintf(name, "net_%03u_%u.bin", dumped, u32(m_type));
                    FS.update_path(fn, "$fs_root$", name);
                    for (char* c = fn; *c; ++c)
                        if (*c == '\\')
                            *c = '/'; // fopen не понимает обратные косые
                    if (FILE* f = fopen(fn, "wb"))
                    {
                        fwrite(P->B.data, 1, P->B.count, f);
                        fclose(f);
                    }
                }
            }
        }
#endif
        switch (m_type)
        {
        case M_SPAWN:
        {
            if (!bReady) //! m_bGameConfigStarted ||
            {
                Msg("! Unconventional M_SPAWN received : map_data[%s] | bReady[%s] | deny_m_spawn[%s]",
                    (map_data.m_map_sync_received) ? "true" : "false", (bReady) ? "true" : "false",
                    deny_m_spawn ? "true" : "false");
                break;
            }
            /*/
            cl_Process_Spawn(*P);
            /*/
            // Msg("--- Client received M_SPAWN message...");
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
            //*/
        }
        break;
        case M_EVENT:
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            // Msg("Client received M_EVENT message...");
#if defined(XR_PLATFORM_ANDROID)
            if (g_net_original_cs)
                net_cs_remap_event(P->B.data, P->B.count, true);
            {
                extern XRNETSERVER_API char g_xrmpe_server_addon[128];
                if (g_xrmpe_server_addon[0])
                    net_xrmpe_remap_packet(P->B.data, P->B.count, false);
            }
#endif
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
            break;
        case M_EVENT_PACK:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            NET_Packet tmpP;
            while (!P->r_eof())
            {
                tmpP.B.count = P->r_u8();
                P->r(&tmpP.B.data, tmpP.B.count);
                tmpP.timeReceive = P->timeReceive;
#if defined(XR_PLATFORM_ANDROID)
                if (g_net_original_cs)
                    net_cs_remap_event(tmpP.B.data, tmpP.B.count, true);
                {
                    extern XRNETSERVER_API char g_xrmpe_server_addon[128];
                    if (g_xrmpe_server_addon[0])
                        net_xrmpe_remap_packet(tmpP.B.data, tmpP.B.count, false);
                }
#endif

                game_events->insert(tmpP);
                if (g_bDebugEvents)
                    ProcessGameEvents();
            };
        }
        break;
        case M_UPDATE: { if (!game) break; // игра ещё не создана (сообщение раньше M_SV_CONFIG_NEW_CLIENT)
            game->net_import_update(*P);
#if defined(XR_PLATFORM_ANDROID)
            // Оригинальный ЧН 1.5.10 шлёт обновления объектов в том же сообщении,
            // сразу за состоянием игрока и временем (u16 ID, u8 размер, данные) --
            // отдельного M_UPDATE_OBJECTS у него нет. Без этого не двигались
            // чужие игроки и не приходил активный слот своего актёра.
            if (g_net_original_cs && !P->r_eof())
            {
                Objects.net_Import(P);
                if (OnClient())
                    UpdateDeltaUpd(timeServer());
                // Как у M_UPDATE_OBJECTS: число шагов коррекции и, главное,
                // m_bNeed_CrPr. Без него make_NetCorrectionPrediction не
                // запускался вовсе, и позиция чужих игроков не применялась --
                // они стояли на месте, поворачиваясь (углы ставятся прямо при
                // разборе).
                IClientStatistic pStat = Level().GetStatistic();
                const u32 dTime = (Level().timeServer() + pStat.getPing()) < P->timeReceive ?
                    pStat.getPing() : Level().timeServer() - P->timeReceive + pStat.getPing();
                SetNumCrSteps(physics_world()->CalcNumSteps(dTime));
            }
#endif
        }
        break;
        case M_UPDATE_OBJECTS:
        {
            Objects.net_Import(P);

            if (OnClient())
                UpdateDeltaUpd(timeServer());
            IClientStatistic pStat = Level().GetStatistic();
            u32 dTime = 0;

            if ((Level().timeServer() + pStat.getPing()) < P->timeReceive)
            {
                dTime = pStat.getPing();
            }
            else
                dTime = Level().timeServer() - P->timeReceive + pStat.getPing();

            u32 NumSteps = physics_world()->CalcNumSteps(dTime);
            SetNumCrSteps(NumSteps);
        }
        break;
        case M_COMPRESSED_UPDATE_OBJECTS:
        {
            Flags8 compression_type;
            P->r_u8(compression_type.flags);
            ProcessCompressedUpdate(*P, compression_type);
        }
        break;
        case M_CL_UPDATE:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            if (OnClient())
                break;
            P->r_u16(ID);
            u32 Ping = P->r_u32();
            CGameObject* O = smart_cast<CGameObject*>(Objects.net_Find(ID));
            if (0 == O)
                break;
            O->net_Import(*P);
            //---------------------------------------------------
            UpdateDeltaUpd(timeServer());
            if (pObjects4CrPr.empty() && pActors4CrPr.empty())
                break;
            if (!smart_cast<CActor*>(O))
                break;

            u32 dTime = 0;
            if ((Level().timeServer() + Ping) < P->timeReceive)
            {
#ifdef DEBUG
//					Msg("! TimeServer[%d] < TimeReceive[%d]", Level().timeServer(), P->timeReceive);
#endif
                dTime = Ping;
            }
            else
                dTime = Level().timeServer() - P->timeReceive + Ping;
            u32 NumSteps = physics_world()->CalcNumSteps(dTime);
            SetNumCrSteps(NumSteps);

            O->CrPr_SetActivationStep(u32(physics_world()->StepsNum()) - NumSteps);
            AddActor_To_Actors4CrPr(O);
        }
        break;
        case M_MOVE_PLAYERS:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
        }
        break;
        // [08.11.07] Alexander Maniluk: added new message handler for moving artefacts.
        case M_MOVE_ARTEFACTS:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            u8 Count = P->r_u8();
            for (u8 i = 0; i < Count; ++i)
            {
                u16 ID = P->r_u16();
                Fvector NewPos;
                P->r_vec3(NewPos);
                CArtefact* OArtefact = smart_cast<CArtefact*>(Objects.net_Find(ID));
                if (!OArtefact)
                    break;
                OArtefact->MoveTo(NewPos);
                // destroy_physics_shell(OArtefact->PPhysicsShell());
            };
            /*NET_Packet PRespond;
            PRespond.w_begin(M_MOVE_ARTEFACTS_RESPOND);
            Send(PRespond, net_flags(TRUE, TRUE));*/
        }
        break;
        //------------------------------------------------
        case M_CL_INPUT:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            P->r_u16(ID);
            IGameObject* O = Objects.net_Find(ID);
            if (0 == O)
                break;
            O->net_ImportInput(*P);
        }
        break;
        //---------------------------------------------------
        case M_SV_CONFIG_NEW_CLIENT: InitializeClientGame(*P); break;
        case M_SV_CONFIG_GAME:
            if (!game)
                break;
            game->net_import_state(*P);
            break;
        case M_SV_CONFIG_FINISHED: { game_configured = TRUE;
#ifdef DEBUG
            Msg("- Game configuring : Finished ");
#endif // #ifdef DEBUG
            if (IsDemoPlayStarted() && !m_current_spectator)
            {
                SpawnDemoSpectator();
            }
        }
        break;
        case M_MIGRATE_DEACTIVATE: // TO:   Changing server, just deactivate
        {
            NODEFAULT;
        }
        break;
        case M_MIGRATE_ACTIVATE: // TO:   Changing server, full state
        {
            NODEFAULT;
        }
        break;
        case M_CHAT:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            char buffer[256];
            P->r_stringZ(buffer);
            Msg("- %s", buffer);
        }
        break;
        case M_GAMEMESSAGE:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            if (!game)
                break;
#if defined(XR_PLATFORM_ANDROID)
            extern XRNETSERVER_API char g_xrmpe_server_addon[128];
            if (g_xrmpe_server_addon[0])
            {
                static int s_gm_dump = 0;
                if (++s_gm_dump <= 120)
                {
                    u32 gm_id = 0;
                    if (P->B.count >= 6)
                        std::memcpy(&gm_id, P->B.data + 2, sizeof(gm_id));
                    Msg("~ xrMPE: игровое сообщение сервера ПК: номер %u, %u байт", gm_id, u32(P->B.count));
                    for (u32 off = 0; off < P->B.count && off < 240; off += 48)
                    {
                        string256 hex{};
                        for (u32 i = off; i < P->B.count && i < off + 48; ++i)
                            xr_sprintf(hex + (i - off) * 3, sizeof(hex) - (i - off) * 3, "%02x ", P->B.data[i]);
                        Msg("~   +%u: %s", off, hex);
                    }
                }
            }
#endif
#if defined(XR_PLATFORM_ANDROID)
            if (g_xrmpe_server_addon[0] && P->B.count >= 4 && P->B.count + 2 < NET_PacketSizeLimit)
            {
                // Номер игрового сообщения у ПК-мода u16, у нас u32 -- расширяем.
                std::memmove(P->B.data + 6, P->B.data + 4, P->B.count - 4);
                P->B.data[4] = 0;
                P->B.data[5] = 0;
                P->B.count += 2;
            }
#endif
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
        }
        break;
        case M_RELOAD_GAME:
        case M_LOAD_GAME:
        case M_CHANGE_LEVEL: {
#ifdef DEBUG
            Msg("--- Changing level message received...");
#endif // #ifdef DEBUG
            if (m_type == M_LOAD_GAME)
            {
                string256 saved_name;
                P->r_stringZ_s(saved_name);
                if (xr_strlen(saved_name) && ai().get_alife())
                {
                    CSavedGameWrapper wrapper(saved_name);
                    if (wrapper.level_id() == ai().level_graph().level_id())
                    {
                        Engine.Event.Defer("Game:QuickLoad", size_t(xr_strdup(saved_name)), 0);

                        break;
                    }
                }
            }
            MakeReconnect();
        }
        break;
        case M_SAVE_GAME: { ClientSave();
        }
        break;
        case M_GAMESPY_CDKEY_VALIDATION_CHALLENGE: { OnGameSpyChallenge(P);
        }
        break;
        case M_AUTH_CHALLENGE:
        {
            ClientSendProfileData();
            OnBuildVersionChallenge();
        }
        break;
        case M_CLIENT_CONNECT_RESULT: { OnConnectResult(P);
        }
        break;
        case M_CHAT_MESSAGE:
        {
            /*if (!game_configured)
            {
                Msg("! WARNING: ignoring game event [%d] - game not configured...", m_type);
                break;
            }*/
            if (!game)
                break;
#if defined(XR_PLATFORM_ANDROID)
            {
                // Чат от сервера xrMPE приходит в формате мода (команда -- s8, без метки): приводим к нашему.
                extern bool g_xrmpe_mode;
                if (g_xrmpe_mode && OnClient())
                {
                    const s8 team8 = P->r_s8();
                    string256 nm, tx;
                    P->r_stringZ(nm);
                    P->r_stringZ(tx);
                    NET_Packet Q;
                    Q.w_begin(M_CHAT_MESSAGE);
                    Q.w_s16(s16(team8));
                    Q.w_stringZ(nm);
                    Q.w_stringZ(tx);
                    Q.w_s16(0);
                    u16 qt;
                    Q.r_begin(qt);
                    Game().OnChatMessage(&Q);
                    break;
                }
            }
#endif
            Game().OnChatMessage(P);
        }
        break;
        case M_CLIENT_WARN:
        {
            if (!game)
                break;
            Game().OnWarnMessage(P);
        }
        break;
        case M_REMOTE_CONTROL_AUTH:
        case M_REMOTE_CONTROL_CMD: { if (!game) break;
            Game().OnRadminMessage(m_type, P);
        }
        break;
        case M_SV_MAP_NAME: { map_data.ReceiveServerMapSync(*P);
        }
        break;
        case M_SV_DIGEST: { SendClientDigestToServer();
        }
        break;
        case M_CHANGE_LEVEL_GAME:
        {
            Msg("- M_CHANGE_LEVEL_GAME Received");

            if (OnClient())
            {
                MakeReconnect();
            }
            else
            {
                const char* m_SO = m_caServerOptions.c_str();
                //					const char* m_CO = m_caClientOptions.c_str();

                m_SO = strchr(m_SO, '/');
                if (m_SO)
                    m_SO++;
                m_SO = strchr(m_SO, '/');

                shared_str LevelName;
                shared_str LevelVersion;
                shared_str GameType;

                P->r_stringZ(LevelName);
                P->r_stringZ(LevelVersion);
                P->r_stringZ(GameType);

                /*
                u32 str_start = P->r_tell();
                P->skip_stringZ();
                u32 str_end = P->r_tell();

                u32 temp_str_size = str_end - str_start;
                R_ASSERT2(temp_str_size < 256, "level name too big");
                LevelName = static_cast<char*>(xr_alloca(temp_str_size + 1));
                P->r_seek(str_start);
                P->r_stringZ(LevelName);


                str_start = P->r_tell();
                P->skip_stringZ();
                str_end = P->r_tell();
                temp_str_size = str_end - str_start;
                R_ASSERT2(temp_str_size < 256, "incorect game type");
                GameType = static_cast<char*>(xr_alloca(temp_str_size + 1));
                P->r_seek(str_start);
                P->r_stringZ(GameType);*/

                string4096 NewServerOptions = "";
                xr_sprintf(NewServerOptions, "%s/%s/%s%s", LevelName.c_str(), GameType.c_str(), map_ver_string,
                    LevelVersion.c_str());

                if (m_SO)
                {
                    string4096 additional_options;
                    xr_strcat(NewServerOptions, sizeof(NewServerOptions),
                        remove_version_option(m_SO, additional_options, sizeof(additional_options)));
                }
                m_caServerOptions = NewServerOptions;
                MakeReconnect();
            };
        }
        break;
        case M_CHANGE_SELF_NAME: { net_OnChangeSelfName(P);
        }
        break;
        case M_BULLET_CHECK_RESPOND:
        {
            if (!game)
                break;
            if (GameID() != eGameIDSingle)
                Game().m_WeaponUsageStatistic->On_Check_Respond(P);
        }
        break;
        case M_STATISTIC_UPDATE:
        {
            Msg("--- CL: On Update Request");
            if (!game)
                break;
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
        }
        break;
        case M_STATISTIC_UPDATE_RESPOND: // deprecated, see  xrServer::OnMessage
        {
            /*Msg("--- CL: On Update Respond");
            if (!game) break;
            if (GameID() != eGameIDSingle)
                Game().m_WeaponUsageStatistic->OnUpdateRespond(P);*/
        }
        break;
        case M_FILE_TRANSFER:
        {
            game_events->insert(*P);
            if (g_bDebugEvents)
                ProcessGameEvents();
        }
        break;
        case M_SECURE_KEY_SYNC: { OnSecureKeySync(*P);
        }
        break;
        case M_SECURE_MESSAGE: { OnSecureMessage(*P);
        }
        break;
        }

#if defined(XR_PLATFORM_ANDROID)
        if (g_net_packet_overruns != overruns_packet)
        {
            static u32 logged[256]{};
            if (m_type < 256 && logged[m_type]++ < 3)
                Msg("! Сеть: сообщение %u (%u байт) прочитано за концом", u32(m_type), packet_size);
        }
#endif
        net_msg_Release();
    }
    EndProcessQueue();

    if (g_bDebugEvents)
        ProcessGameSpawns();
#if defined(XR_PLATFORM_ANDROID)
    // Сообщения чужого формата (оригинальный сервер ЧН 1.5.10): дальше
    // клиент работал бы на мусоре и падал -- отключаемся с причиной (CLevel::OnFrame).
    extern XRNETSERVER_API char g_xrmpe_server_addon[128];
    if (g_net_packet_overruns != overruns_before && !IsGameTypeSingle() && !OnServer() && !g_xrmpe_server_addon[0])
    {
        Msg("! Сеть: сообщение сервера разобрано за его концом (%u раз) -- несовместимый протокол",
            g_net_packet_overruns - overruns_before);
        g_net_protocol_error = true;
    }
#endif
}

void CLevel::OnMessage(void* data, u32 size) { IPureClient::OnMessage(data, size); };
