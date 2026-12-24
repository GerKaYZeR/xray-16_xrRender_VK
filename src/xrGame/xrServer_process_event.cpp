#include "StdAfx.h"
#include "xrServer.h"
#include "game_sv_single.h"
#include "alife_simulator.h"
#include "xrServer_Objects.h"
#include "game_base.h"
#include "game_cl_base.h"
#include "ai_space.h"
#include "alife_object_registry.h"
#include "xrServer_Objects_ALife_Items.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "xrNetServer/NET_Messages.h"
#include "Hit.h"
#include "xrServerEntities/xrMessages.h"

#if defined(XR_PLATFORM_ANDROID)
extern int g_sv_security;
// События, которые удалённый клиент вправе прислать серверу. Исходящие от клиента: действия его собственного
// игрока. Всё, что порождает сам сервер (деньги, перемещение, смерть, ограничения, видимость, статусы
// ящиков), и серверные игровые события (подключение, убийство, раунд, артефакты) -- только со стороны сервера.
int g_xrmpe_echo_inv = 0; // консоль xrmpe_echo_inv 1
static bool sv_remote_event_allowed(xrServer* sv, xrClientData* from, u16 type, CSE_Abstract* receiver, NET_Packet& P)
{
    switch (type)
    {
    case GE_MONEY:
    case GE_TELEPORT_OBJECT:
    case GE_ADD_RESTRICTION:
    case GE_REMOVE_RESTRICTION:
    case GE_REMOVE_ALL_RESTRICTIONS:
    case GE_CHANGE_VISUAL:
    case GE_RESPAWN:
    case GE_CHANGE_POS:
    case GE_INSTALL_UPGRADE:
    case GE_INV_BOX_STATUS:
    case GE_INV_OWNER_STATUS:
    case GE_FREEZE_OBJECT:
    case GE_DIE:
    case GE_ASSIGN_KILLER:
    case GE_ZONE_STATE_CHANGE: return false;
    // Действия над собственным игроком: получатель -- объект этого клиента.
    case GE_INV_ACTION:
    case GEG_PLAYER_ACTIVATE_SLOT:
    case GEG_PLAYER_ITEM_EAT:
    case GEG_PLAYER_DISABLE_SPRINT:
    case GEG_PLAYER_WEAPON_HIDE_STATE: return receiver && receiver->owner == from;
    // Попадание присылает клиент стрелка: «кто попал» должен быть его же объект (или это урон самому
    // себе), сила -- конечное неотрицательное число в разумных пределах. Иначе игрок бил бы от чужого
    // имени, лечил бы и убивал мгновенно любого.
    case GE_HIT:
    case GE_HIT_STATISTIC:
    {
        if (P.r_elapsed() < 2 * sizeof(u16) + 2 * sizeof(float))
            return false;
        SHit hit;
        hit.PACKET_TYPE = type;
        hit.Read_Packet_Cont(P);
        if (!std::isfinite(hit.power) || hit.power < 0.f || hit.power > 5000.f || !std::isfinite(hit.impulse))
            return false;
        if (!receiver)
            return false;
        const bool self_hit = receiver->owner == from;
        if (hit.whoID == 0xffff)
            return self_hit;
        if (hit.whoID == receiver->ID)
            return self_hit;
        const u16 who = hit.whoID;
        CSE_Abstract* who_entity = sv->ID_to_entity(who);
        return who_entity && who_entity->owner == from;
    }
    case GE_GAME_EVENT:
    {
        if (P.r_elapsed() < sizeof(u16))
            return false;
        const u32 at = P.r_tell();
        const u16 game_event = P.r_u16();
        P.r_seek(at);
        switch (game_event)
        {
        case GAME_EVENT_PLAYER_CONNECTED:
        case GAME_EVENT_PLAYER_DISCONNECTED:
        case GAME_EVENT_PLAYER_KILLED:
        case GAME_EVENT_PLAYER_HITTED:
        case GAME_EVENT_ON_HIT:
        case GAME_EVENT_ON_TOUCH:
        case GAME_EVENT_ROUND_STARTED:
        case GAME_EVENT_ROUND_END:
        case GAME_EVENT_ARTEFACT_SPAWNED:
        case GAME_EVENT_ARTEFACT_DESTROYED:
        case GAME_EVENT_ARTEFACT_TAKEN:
        case GAME_EVENT_ARTEFACT_DROPPED:
        case GAME_EVENT_ARTEFACT_ONBASE:
        case GAME_EVENT_PLAYER_ENTER_TEAM_BASE:
        case GAME_EVENT_PLAYER_LEAVE_TEAM_BASE:
        case GAME_EVENT_VOTE_STOP:
        case GAME_EVENT_VOTE_END:
        case GAME_EVENT_PLAYERS_MONEY_CHANGED:
        case GAME_EVENT_SERVER_STRING_MESSAGE:
        case GAME_EVENT_SERVER_DIALOG_MESSAGE: return false;
        }
        return true;
    }
    }
    return true;
}
#endif

void xrServer::Process_event(NET_Packet& P, ClientID sender)
{
#ifdef SLOW_VERIFY_ENTITIES
    VERIFY(verify_entities());
#endif

    u32 timestamp;
    u16 type;
    u16 destination;
    u32 MODE = net_flags(TRUE, TRUE);

    // correct timestamp with server-unique-time (note: direct message correction)
    P.r_u32(timestamp);

    // read generic info
    P.r_u16(type);
    P.r_u16(destination);

    CSE_Abstract* receiver = game->get_entity_from_eid(destination);
#if defined(XR_PLATFORM_ANDROID)
    if (g_xrmpe_mode)
    {
        xrClientData* const f = ID_to_client(sender);
        if (f && !f->flags.bLocal)
        {
            string256 hex{};
            const u32 left = P.r_elapsed();
            for (u32 i = 0; i < left && i < 24; ++i)
                xr_sprintf(hex + i * 3, sizeof(hex) - i * 3, "%02x ", P.B.data[P.r_tell() + i]);
            Msg("~ xrMPE событие от %s: тип %u, цель %u, дальше %u байт: %s", f->name.c_str(), u32(type), u32(destination), left, hex);
        }
    }
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Защита сервера: что удалённому клиенту делать с чужими объектами и состоянием игры нельзя.
    {
        xrClientData* const from = ID_to_client(sender);
        if (g_sv_security && from && !from->flags.bLocal && !sv_remote_event_allowed(this, from, type, receiver, P))
        {
            static u32 reported = 0;
            if (reported++ < 20 || reported % 1000 == 0)
                Msg("! Защита сервера: событие %u от 0x%08x отброшено (всего %u)", u32(type), sender.value(),
                    reported);
            return;
        }
    }
    // События присылают клиенты -- в сетевой игре любые. Всё, что ниже
    // роняло сервер по R_ASSERT или нулевому указателю, -- пропускается.
    if (receiver && !receiver->owner)
    {
        Msg("! SV: событие %u для объекта без владельца [%u] -- пропущено", u32(type), u32(destination));
        return;
    }
#endif
    if (receiver)
    {
        R_ASSERT(receiver->owner);
        receiver->OnEvent(P, type, timestamp, sender);
    };

    switch (type)
    {
    case GE_GAME_EVENT:
    {
        u16 game_event_type;
        P.r_u16(game_event_type);
        game->AddDelayedEvent(P, game_event_type, timestamp, sender);
    }
    break;
    case GE_INFO_TRANSFER:
    case GE_WPN_STATE_CHANGE:
    case GE_ZONE_STATE_CHANGE:
    case GE_ACTOR_JUMPING:
    case GEG_PLAYER_PLAY_HEADSHOT_PARTICLE:
    case GEG_PLAYER_ATTACH_HOLDER:
    case GEG_PLAYER_DETACH_HOLDER:
    case GEG_PLAYER_ITEM2SLOT:
    case GEG_PLAYER_ITEM2BELT:
    case GEG_PLAYER_ITEM2RUCK:
    case GE_GRENADE_EXPLODE: { SendBroadcast(BroadcastCID, P, MODE);
    }
    break;
    case GEG_PLAYER_ACTIVATEARTEFACT:
    {
        Process_event_activate(P, sender, timestamp, destination, P.r_u16(), true);
        break;
    };
    case GE_INV_ACTION:
    {
        xrClientData* CL = ID_to_client(sender);
        if (CL)
            CL->net_Ready = TRUE;
        if (SV_Client)
            SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
#if defined(XR_PLATFORM_ANDROID)
        {
            // ПК-мод xrMPE: действия с инвентарём игрок выполняет по эху сервера.
            extern bool g_xrmpe_mode;
            extern int g_xrmpe_echo_inv;
            if (g_xrmpe_mode && g_xrmpe_echo_inv && CL && !CL->flags.bLocal)
            {
                Msg("~ xrMPE: эхо GE_INV_ACTION игроку %s", CL->name.c_str());
                SendTo(sender, P, net_flags(TRUE, TRUE));
            }
        }
#endif
    }
    break;
    case GE_RESPAWN:
    {
        CSE_Abstract* E = receiver;
#if defined(XR_PLATFORM_ANDROID)
        if (E && !E->s_flags.is(M_SPAWN_OBJECT_PHANTOM))
            break;
#endif
        if (E)
        {
            R_ASSERT(E->s_flags.is(M_SPAWN_OBJECT_PHANTOM));

            svs_respawn R;
            R.timestamp = timestamp + E->RespawnTime * 1000;
            R.phantom = destination;
            q_respawn.insert(R);
        }
    }
    break;
    case GE_TRADE_BUY:
    case GE_OWNERSHIP_TAKE:
    {
        Process_event_ownership(P, sender, timestamp, destination);
        VERIFY(verify_entities());
    }
    break;
    case GE_OWNERSHIP_TAKE_MP_FORCED:
    {
        Process_event_ownership(P, sender, timestamp, destination, TRUE);
        VERIFY(verify_entities());
    }
    break;
    case GE_TRADE_SELL:
    case GE_OWNERSHIP_REJECT:
    case GE_LAUNCH_ROCKET:
    {
        Process_event_reject(P, sender, timestamp, destination, P.r_u16());
        VERIFY(verify_entities());
    }
    break;
    case GE_DESTROY:
    {
        Process_event_destroy(P, sender, timestamp, destination, NULL);
        VERIFY(verify_entities());
    }
    break;
    case GE_TRANSFER_AMMO:
    {
        u16 id_entity;
        P.r_u16(id_entity);
        CSE_Abstract* e_parent = receiver; // кто забирает (для своих нужд)
        CSE_Abstract* e_entity = game->get_entity_from_eid(id_entity); // кто отдает
        if (!e_entity)
            break;
        if (0xffff != e_entity->ID_Parent)
            break; // this item already taken
#if defined(XR_PLATFORM_ANDROID)
        if (!e_parent || e_parent->owner != ID_to_client(sender))
            break; // чужой или несуществующий получатель
#endif
        xrClientData* c_parent = e_parent->owner;
        xrClientData* c_from = ID_to_client(sender);
        R_ASSERT(c_from == c_parent); // assure client ownership of event

        // Signal to everyone (including sender)
        SendBroadcast(BroadcastCID, P, MODE);

        // Perfrom real destroy
        entity_Destroy(e_entity);
        VERIFY(verify_entities());
    }
    break;
    case GE_HIT:
    case GE_HIT_STATISTIC:
    {
        P.r_pos -= 2;
        if (type == GE_HIT_STATISTIC)
        {
            P.B.count -= 4;
            P.w_u32(sender.value());
        };
        game->AddDelayedEvent(P, GAME_EVENT_ON_HIT, 0, ClientID());
    }
    break;
    case GE_ASSIGN_KILLER:
    {
        u16 id_src;
        P.r_u16(id_src);

        CSE_Abstract* e_dest = receiver; // кто умер
        // this is possible when hit event is sent before destroy event
        if (!e_dest)
            break;

        CSE_ALifeCreatureAbstract* creature = smart_cast<CSE_ALifeCreatureAbstract*>(e_dest);
        if (creature)
            creature->set_killer_id(id_src);

        //		Msg							("[%d][%s] killed [%d][%s]",id_src,id_src==u16(-1) ? "UNKNOWN" :
        // game->get_entity_from_eid(id_src)->name_replace(),id_dest,e_dest->name_replace());

        break;
    }
    case GE_CHANGE_VISUAL:
    {
        CSE_Visual* visual = smart_cast<CSE_Visual*>(receiver);
        VERIFY(visual);
#if defined(XR_PLATFORM_ANDROID)
        if (!visual)
            break;
#endif
        string256 tmp;
        P.r_stringZ(tmp);
        visual->set_visual(tmp);
    }
    break;
    case GE_DIE:
    {
        // Parse message

        u16 id_src;
        P.r_u16(id_src);

        [[maybe_unused]] xrClientData* l_pC = ID_to_client(sender);
        VERIFY(game && l_pC);

#ifndef MASTER_GOLD
        u16 id_dest = destination;

        if ((game->Type() != eGameIDSingle) && l_pC && l_pC->owner)
        {
            Msg("* [%2d] killed by [%2d] - sended by [0x%08x]", id_dest, id_src, l_pC->ID.value());
        }
#endif // #ifndef MASTER_GOLD

        CSE_Abstract* e_dest = receiver; // кто умер
        // this is possible when hit event is sent before destroy event
        if (!e_dest)
            break;

#ifndef MASTER_GOLD
        if (game->Type() != eGameIDSingle)
            Msg("* [%2d] is [%s:%s]", id_dest, e_dest->s_name.c_str(), e_dest->name_replace());
#endif // #ifndef MASTER_GOLD

        CSE_Abstract* e_src = game->get_entity_from_eid(id_src); // кто убил
        if (!e_src)
        {
            xrClientData* C = (xrClientData*)game->get_client(id_src);
            if (C)
                e_src = C->owner;
        };
        VERIFY(e_src);
        if (!e_src)
        {
            Msg("! ERROR: SV: src killer not exist.");
            return;
        }
//			R_ASSERT2			(e_dest && e_src, "Killer or/and being killed are offline or not exist at all :(");
#ifndef MASTER_GOLD
        if (game->Type() != eGameIDSingle)
            Msg("* [%2d] is [%s:%s]", id_src, e_src->s_name.c_str(), e_src->name_replace());
#endif // #ifndef MASTER_GOLD

        game->on_death(e_dest, e_src);

        xrClientData* c_src = e_src->owner; // клиент, чей юнит убил
#if defined(XR_PLATFORM_ANDROID)
        if (!c_src || !c_src->owner)
            break;
#endif

        if (c_src->owner->ID == id_src)
        {
            // Main unit
            P.w_begin(M_EVENT);
            P.w_u32(timestamp);
            P.w_u16(type);
            P.w_u16(destination);
            P.w_u16(id_src);
            P.w_clientID(c_src->ID);
        }

        SendBroadcast(BroadcastCID, P, MODE);

        //////////////////////////////////////////////////////////////////////////
        //
        if (game->Type() == eGameIDSingle)
        {
            P.w_begin(M_EVENT);
            P.w_u32(timestamp);
            P.w_u16(GE_KILL_SOMEONE);
            P.w_u16(id_src);
            P.w_u16(destination);
            SendTo(c_src->ID, P, net_flags(TRUE, TRUE));
        }
        //////////////////////////////////////////////////////////////////////////

        VERIFY(verify_entities());
    }
    break;
    case GE_ADDON_ATTACH:
    case GE_ADDON_DETACH: { SendBroadcast(BroadcastCID, P, net_flags(TRUE, TRUE));
    }
    break;
    case GE_CHANGE_POS: {
#if defined(XR_PLATFORM_ANDROID)
        if (!SV_Client)
            break;
#endif
        SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
    }
    break;
    case GE_INSTALL_UPGRADE:
    {
        shared_str upgrade_id;
        P.r_stringZ(upgrade_id);
        CSE_ALifeInventoryItem* iitem = smart_cast<CSE_ALifeInventoryItem*>(receiver);
        if (!iitem)
        {
            break;
        }
        iitem->add_upgrade(upgrade_id);
    }
    break;
    case GE_INV_BOX_STATUS:
    {
        u8 can_take, closed;
        P.r_u8(can_take);
        P.r_u8(closed);
        shared_str tip_text;
        P.r_stringZ(tip_text);

        CSE_ALifeInventoryBox* box = smart_cast<CSE_ALifeInventoryBox*>(receiver);
        if (!box)
        {
            break;
        }
        box->m_can_take = (can_take == 1);
        box->m_closed = (closed == 1);
        box->m_tip_text._set(tip_text);
    }
    break;
    case GE_INV_OWNER_STATUS:
    {
        u8 can_take, closed;
        P.r_u8(can_take);
        P.r_u8(closed);

        CSE_ALifeTraderAbstract* iowner = smart_cast<CSE_ALifeTraderAbstract*>(receiver);
        if (!iowner)
        {
            break;
        }
        iowner->m_deadbody_can_take = (can_take == 1);
        iowner->m_deadbody_closed = (closed == 1);
    }
    break;

    case GEG_PLAYER_DISABLE_SPRINT:
    case GEG_PLAYER_WEAPON_HIDE_STATE: { SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
#ifdef SLOW_VERIFY_ENTITIES
        VERIFY(verify_entities());
#endif
    }
    break;
    case GEG_PLAYER_ACTIVATE_SLOT:
    case GEG_PLAYER_ITEM_EAT: { SendTo(SV_Client->ID, P, net_flags(TRUE, TRUE));
#ifdef SLOW_VERIFY_ENTITIES
        VERIFY(verify_entities());
#endif
    }
    break;
    case GEG_PLAYER_USE_BOOSTER:
    {
        if (receiver && receiver->owner && (receiver->owner != SV_Client))
        {
            NET_Packet tmp_packet;
            CGameObject::u_EventGen(tmp_packet, GEG_PLAYER_USE_BOOSTER, receiver->ID);
            SendTo(receiver->owner->ID, P, net_flags(TRUE, TRUE));
        }
    }
    break;
    case GEG_PLAYER_ITEM_SELL: { game->OnPlayer_Sell_Item(sender, P);
    }
    break;
    case GE_TELEPORT_OBJECT: { game->teleport_object(P, destination);
    }
    break;
    case GE_ADD_RESTRICTION: { game->add_restriction(P, destination);
    }
    break;
    case GE_REMOVE_RESTRICTION: { game->remove_restriction(P, destination);
    }
    break;
    case GE_REMOVE_ALL_RESTRICTIONS: { game->remove_all_restrictions(P, destination);
    }
    break;
    case GE_MONEY:
    {
        CSE_Abstract* e_dest = receiver;
        CSE_ALifeTraderAbstract* pTa = smart_cast<CSE_ALifeTraderAbstract*>(e_dest);
#if defined(XR_PLATFORM_ANDROID)
        if (!pTa) // наблюдатель, ещё не созданный или не торговец -- денег нет
            break;
#endif
        pTa->m_dwMoney = P.r_u32();
    }
    break;
    case GE_FREEZE_OBJECT: break;
    case GE_REQUEST_PLAYERS_INFO: { SendPlayersInfo(sender);
    }
    break;
    default:
#if defined(XR_PLATFORM_ANDROID)
        // Событие чужого формата (клиент оригинального ЧН): не ронять сервер.
        Msg("! Сервер: событие %u от клиента 0x%08x не поддерживается -- пропущено", u32(type), sender.value());
#else
        R_ASSERT2(0, "Game Event not implemented!!!");
#endif
        break;
    }
}
