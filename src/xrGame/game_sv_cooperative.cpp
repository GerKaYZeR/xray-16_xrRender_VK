#include "StdAfx.h"
#include "game_sv_cooperative.h"
#include "xrServer.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "alife_graph_registry.h"
#include "alife_time_manager.h"
#include "Common/object_broker.h"
#include "GamePersistent.h"
#include "ai_space.h"
#include "coop_start.h"
#include "xrServer_Objects_ALife_Monsters.h"
#include "xrServerEntities/xrMessages.h"

game_sv_Cooperative::game_sv_Cooperative() { m_type = eGameIDCooperative; }

void game_sv_Cooperative::Create(shared_str& options)
{
    inherited::Create(options);
    g_coop_load[0] = 0;
    if (const char* ld = strstr(options.c_str(), "load="))
    {
        ld += 5;
        size_t n = 0;
        while (ld[n] && ld[n] != '/' && ld[n] != '?' && n < sizeof(g_coop_load) - 1)
            ++n;
        strncpy_s(g_coop_load, sizeof(g_coop_load), ld, n);
        g_coop_load[n] = 0;
        Msg("* coop: загрузка сохранения %s", g_coop_load);
    }
    if (!strstr(Core.Params, "-no_coop_alife"))
    {
        m_alife_simulator = xr_new<CALifeSimulator>(m_server, &options);
        if (g_coop_load[0])
            purge_saved_players();
    }
    // Раундов и «готов» нет: мир живёт, пока на сервере есть игроки.
    switch_Phase(GAME_PHASE_INPROGRESS);
}

void game_sv_Cooperative::LoadTeams()
{
    m_sBaseWeaponCostSection._set("cooperative_base_cost");
    if (!pSettings->section_exist(m_sBaseWeaponCostSection))
    {
        R_ASSERT2(0, "No section for base weapon cost for this type of the Game!");
        return;
    }
    m_strWeaponsData->Load(m_sBaseWeaponCostSection);
    LoadTeamData("coop_team");
}

// В [coop_team] скины записаны парами «модель:профиль» (stalker_hero_degtyarev_1:actor_degtyarev).
void game_sv_Cooperative::LoadSkinsForTeam(const shared_str& caSection, TEAM_SKINS_NAMES* pTeamSkins)
{
    inherited::LoadSkinsForTeam(caSection, pTeamSkins);
    for (auto& skin : *pTeamSkins)
    {
        string256 name;
        xr_strcpy(name, skin.c_str());
        if (char* colon = strchr(name, ':'))
            *colon = 0;
        skin = name;
    }
}

void game_sv_Cooperative::OnPlayerConnectFinished(ClientID id_who)
{
    inherited::OnPlayerConnectFinished(id_who); // наблюдатель + сообщение о подключении

    xrClientData* cd = m_server->ID_to_client(id_who);
    if (!cd || !cd->ps)
        return;
    game_PlayerState* ps = cd->ps;
    // Первый игрок -- Дегтярёв, остальные -- напарники.
    u32 players_before = 0;
    for (u32 i = 0; i < get_players_count(); ++i)
        ++players_before;
    ps->team = 0;
    ps->skin = (players_before > 1) ? 1 : 0;
    ps->resetFlag(GAME_PLAYER_FLAG_SPECTATOR);
    RespawnPlayer(id_who, true);
}

BOOL game_sv_Cooperative::CanHaveFriendlyFire() { return FALSE; }

// Без рюкзака Deathmatch и покупок: сразу выдаём предметы из default_items секции [coop_team].
int g_xrmpe_loadout = 0; // консоль xrmpe_loadout 1: выдавать АК и патроны
void game_sv_Cooperative::RespawnPlayer(ClientID id_who, bool NoSpectator)
{
    game_sv_mp::RespawnPlayer(id_who, NoSpectator);

    xrClientData* cd = m_server->ID_to_client(id_who);
    if (!cd || !cd->ps)
        return;
    CSE_ALifeCreatureActor* actor = smart_cast<CSE_ALifeCreatureActor*>(cd->owner);
    Msg("~ coop: RespawnPlayer %s: владелец %s, актёр %s, local=%d", cd->name.c_str(), cd->owner ? cd->owner->name() : "нет", actor ? "да" : "нет", int(cd->flags.bLocal));
    if (!actor)
        return;
    game_PlayerState* ps = cd->ps;

    if (TeamStruct* team = GetTeamData(u8(ps->team)))
        Player_AddMoney(ps, team->m_iM_OnRespawn);

#if defined(XR_PLATFORM_ANDROID)
    {
        // Как у сервера ПК-мода: автомат АК-74 с патронами, а не только нож (оружие и боезапас в худе ПК-клиента).
        extern int g_xrmpe_loadout;
        static const pcstr extra[] = { "mp_wpn_ak74", "mp_ammo_5.45x39_fmj", "mp_ammo_5.45x39_fmj", "mp_ammo_5.45x39_fmj",
            "mp_ammo_5.45x39_fmj", "mp_ammo_5.45x39_fmj" };
        static const pcstr extra_pm[] = { "mp_wpn_pm", "mp_ammo_9x18_fmj", "mp_ammo_9x18_fmj" };
        if (g_xrmpe_loadout == 2)
        {
            for (pcstr name : extra_pm)
            {
                if (pSettings->section_exist(name))
                    SpawnWeapon4Actor(actor->ID, name, 0, ps->pItemList);
                else
                    Msg("! coop: стартовый набор: нет секции %s", name);
            }
        }
        else if (g_xrmpe_loadout)
        for (pcstr name : extra)
        {
            if (pSettings->section_exist(name))
                SpawnWeapon4Actor(actor->ID, name, 0, ps->pItemList);
            else
                Msg("! coop: стартовый набор: нет секции %s", name);
        }
    }
#endif
    if (!pSettings->line_exist("coop_team", "default_items"))
        return;
    string4096 list;
    xr_strcpy(list, pSettings->r_string("coop_team", "default_items"));
    const u32 count = _GetItemCount(list);
    for (u32 i = 0; i < count; ++i)
    {
        string256 name;
        _GetItem(list, i, name);
        if (pSettings->section_exist(name))
            SpawnWeapon4Actor(actor->ID, name, 0, ps->pItemList);
        else
            Msg("! coop: default_items: нет секции %s", name);
    }
}

BOOL game_sv_Cooperative::OnPreCreate(CSE_Abstract* E)
{
    if (smart_cast<CSE_ALifeCreatureActor*>(E) && xr_strcmp(E->s_name.c_str(), "mp_actor") != 0)
    {
        // Герой из spawn-файла (Дегтярёв в начале Затона): запоминаем, где он стоит, и в игру не берём.
        m_start_valid = true;
        m_start_pos = E->o_Position;
        m_start_angle = E->o_Angle;
        Msg("* coop: точка появления игроков (%.1f, %.1f, %.1f) из актёра spawn-файла", m_start_pos.x, m_start_pos.y,
            m_start_pos.z);
        return FALSE;
    }
    return inherited::OnPreCreate(E);
}

void game_sv_Cooperative::assign_RP(CSE_Abstract* E, game_PlayerState* ps_who)
{
    if ((m_start_valid || g_coop_start.valid) && (smart_cast<CSE_ALifeCreatureActor*>(E) || smart_cast<CSE_Spectator*>(E)))
    {
        // Игроки встают рядом друг с другом в начале уровня.
        u32 slot = 0;
        for (u32 i = 0; i < get_players_count(); ++i)
            ++slot;
        slot = slot ? slot - 1 : 0;
        if (g_coop_start.valid)
        {
            m_start_valid = true;
            m_start_pos = g_coop_start.position;
            m_start_angle = g_coop_start.angle;
            if (CSE_ALifeDynamicObject* dyn = smart_cast<CSE_ALifeDynamicObject*>(E))
            {
                dyn->m_tGraphID = g_coop_start.game_vertex;
                dyn->m_tNodeID = g_coop_start.level_vertex;
            }
        }
        E->o_Position = m_start_pos;
        E->o_Position.x += 1.5f * float(slot % 4);
        E->o_Angle = m_start_angle;
        return;
    }
    inherited::assign_RP(E, ps_who);
}

game_sv_Cooperative::~game_sv_Cooperative() { delete_data(m_alife_simulator); }

void game_sv_Cooperative::OnCreate(u16 id_who)
{
    inherited::OnCreate(id_who);
    if (!ai().get_alife())
        return;
    CSE_Abstract* e_who = get_entity_from_eid(id_who);
    if (!e_who || !e_who->m_bALifeControl)
        return;
    CSE_ALifeObject* alife_object = smart_cast<CSE_ALifeObject*>(e_who);
    if (!alife_object)
        return;
    alife_object->m_bOnline = true;
    if (alife_object->ID_Parent != 0xffff)
    {
        CSE_ALifeDynamicObject* parent = ai().alife().objects().object(alife_object->ID_Parent, true);
        if (parent && (smart_cast<CSE_ALifeTraderAbstract*>(parent) || smart_cast<CSE_ALifeInventoryBox*>(parent)))
            alife().create(alife_object);
        else
            alife_object->m_bALifeControl = false;
    }
    else
        alife().create(alife_object);
}

BOOL game_sv_Cooperative::OnTouch(u16 eid_who, u16 eid_what, BOOL bForced)
{
    const BOOL result = inherited::OnTouch(eid_who, eid_what, bForced);
    if (!ai().get_alife() || !result)
        return result;
    CSE_Abstract* e_who = get_entity_from_eid(eid_who);
    CSE_Abstract* e_what = get_entity_from_eid(eid_what);
    if (!e_who || !e_what)
        return result;
    CSE_ALifeInventoryItem* item = smart_cast<CSE_ALifeInventoryItem*>(e_what);
    CSE_ALifeDynamicObject* owner = smart_cast<CSE_ALifeDynamicObject*>(e_who);
    if (item && owner && ai().alife().graph().level().object(item->base()->ID, true) &&
        ai().alife().objects().object(e_who->ID, true) && ai().alife().objects().object(e_what->ID, true))
        alife().graph().attach(*e_who, item, owner->m_tGraphID, false, false);
    return result;
}

void game_sv_Cooperative::OnDetach(u16 eid_who, u16 eid_what)
{
    inherited::OnDetach(eid_who, eid_what);
    if (!ai().get_alife())
        return;
    CSE_Abstract* e_who = get_entity_from_eid(eid_who);
    CSE_Abstract* e_what = get_entity_from_eid(eid_what);
    if (!e_who || !e_what)
        return;
    CSE_ALifeInventoryItem* item = smart_cast<CSE_ALifeInventoryItem*>(e_what);
    CSE_ALifeDynamicObject* owner = smart_cast<CSE_ALifeDynamicObject*>(e_who);
    if (!item || !owner)
        return;
    if (ai().alife().objects().object(e_who->ID, true) && !ai().alife().graph().level().object(item->base()->ID, true) &&
        ai().alife().objects().object(e_what->ID, true))
        alife().graph().detach(*e_who, item, owner->m_tGraphID, false, false);
}

void game_sv_Cooperative::on_death(CSE_Abstract* e_dest, CSE_Abstract* e_src)
{
    inherited::on_death(e_dest, e_src);
    if (ai().get_alife())
        alife().on_death(e_dest, e_src);
}

ALife::_TIME_ID game_sv_Cooperative::GetStartGameTime()
{
    if (ai().get_alife() && ai().alife().initialized())
        return ai().alife().time_manager().start_game_time();
    return inherited::GetStartGameTime();
}

ALife::_TIME_ID game_sv_Cooperative::GetGameTime()
{
    if (ai().get_alife() && ai().alife().initialized())
        return ai().alife().time_manager().game_time();
    return inherited::GetGameTime();
}

float game_sv_Cooperative::GetGameTimeFactor()
{
    if (ai().get_alife() && ai().alife().initialized())
        return ai().alife().time_manager().time_factor();
    return inherited::GetGameTimeFactor();
}

void game_sv_Cooperative::SetGameTimeFactor(const float fTimeFactor)
{
    if (ai().get_alife() && ai().alife().initialized())
        alife().time_manager().set_time_factor(fTimeFactor);
    else
        inherited::SetGameTimeFactor(fTimeFactor);
}

void game_sv_Cooperative::SetGameTimeFactor(ALife::_TIME_ID GameTime, const float fTimeFactor)
{
    if (ai().get_alife() && ai().alife().initialized())
        alife().time_manager().set_game_time_factor(GameTime, fTimeFactor);
    else
        inherited::SetGameTimeFactor(GameTime, fTimeFactor);
}

void game_sv_Cooperative::sls_default()
{
    if (ai().get_alife())
        alife().update_switch();
}

shared_str game_sv_Cooperative::level_name(const shared_str& server_options) const
{
    if (!ai().get_alife())
        return inherited::level_name(server_options);
    return alife().level_name();
}

void game_sv_Cooperative::switch_distance(NET_Packet& net_packet, ClientID)
{
    if (ai().get_alife())
        alife().set_switch_distance(net_packet.r_float());
}

void game_sv_Cooperative::teleport_object(NET_Packet& net_packet, u16 id)
{
    if (!ai().get_alife())
        return;
    GameGraph::_GRAPH_ID game_vertex_id;
    u32 level_vertex_id;
    Fvector position;
    net_packet.r(&game_vertex_id, sizeof(game_vertex_id));
    net_packet.r(&level_vertex_id, sizeof(level_vertex_id));
    net_packet.r_vec3(position);
    alife().teleport_object(id, game_vertex_id, level_vertex_id, position);
}

// Сохранение кооператива: пишется состояние A-Life сервера (мир, NPC, предметы, время). Игроки при загрузке создаются заново.
void game_sv_Cooperative::save_game(NET_Packet& net_packet, ClientID sender)
{
    if (!ai().get_alife())
        return;
    if (m_alife_simulator)
        m_alife_simulator->save(net_packet);
}

// После загрузки в мире остались игроки из сохранения: запоминаем, где стоял первый, и убираем всех -- новые игроки
// создаются при подключении как обычно.
void game_sv_Cooperative::purge_saved_players()
{
    if (!m_alife_simulator)
        return;
    xr_vector<CSE_ALifeDynamicObject*> players;
    for (auto& it : m_alife_simulator->objects().objects())
        if (smart_cast<CSE_ALifeCreatureActor*>(it.second))
            players.push_back(it.second);
    for (CSE_ALifeDynamicObject* pl : players)
    {
        if (!g_coop_start.valid)
        {
            g_coop_start.valid = true;
            g_coop_start.game_vertex = pl->m_tGraphID;
            g_coop_start.level_vertex = pl->m_tNodeID;
            g_coop_start.position = pl->o_Position;
            g_coop_start.angle = pl->o_Angle;
        }
        m_alife_simulator->release(pl, true);
    }
    m_alife_simulator->graph().reset_actor();
    Msg("* coop: из сохранения убрано игроков: %u", (u32)players.size());
}
