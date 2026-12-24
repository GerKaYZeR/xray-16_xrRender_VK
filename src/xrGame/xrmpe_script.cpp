////////////////////////////////////////////////////////////////////////////
// xrMPE: глобальные Lua-функции мода (список -- docs/xrmpe/LUA_API_DELTA.md).
// Первая партия: роли сервера/клиента, тип игры, отправка событий. Остальное -- по мере надобности режимов.
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "Level.h"
#include "Actor.h"
#include "inventory_item_object.h"
#include "searchlight.h"
#include "Weapon.h"
#include "xrServerEntities/xrMessages.h"
#include "Weapon.h"
#include "xrServerEntities/xrMessages.h"
#include "GamePersistent.h"
#include "game_type.h"
#include "game_sv_base.h"
#include "xrServer.h"
#include "xrServer_Objects_ALife.h"
#include "xrScriptEngine/ScriptExporter.hpp"
#include "xrNetServer/NET_Messages.h"


// Предметы мода: гитара, активируемый предмет, деактиватор. Пока обычные предметы инвентаря (логики мода нет).
class CGuitar : public CInventoryItemObject
{
};
class CActivatedItem : public CInventoryItemObject
{
};
class CDeactivatorDetector : public CInventoryItemObject
{
};

namespace
{
bool xrmpe_is_dedicated_server() { return OnServer() && Level().Server && Level().Server->IsDedicated(); }

// Сервер, у которого есть собственный игрок (листен-сервер).
bool xrmpe_is_server_client() { return OnServer() && !xrmpe_is_dedicated_server(); }

u16 xrmpe_local_actor()
{
    if (!g_pGameLevel)
        return u16(-1);
    IGameObject* o = Level().CurrentControlEntity();
    return o ? o->ID() : u16(-1);
}

bool xrmpe_actor_net_ready(u16 id)
{
    if (!g_pGameLevel)
        return false;
    IGameObject* o = Level().Objects.net_Find(id);
    return o && smart_cast<CActor*>(o) && o->getVisible();
}

// Сервер начал загрузку уровня для нового игрока (во время неё симуляцию не трогаем).
bool xrmpe_server_started_loading() { return OnServer() && Level().Server && Level().Server->IsLoadingStarted(); }

// Событие клиента -> серверу (на листен-сервере уходит локально).
void xrmpe_u_event_send(NET_Packet& P)
{
    if (g_pGameLevel)
        Level().Send(P, net_flags(true, true));
}

// Сервер -> игроку, у чьего актёра id == game_id.
void xrmpe_u_event_send_to_reliable(NET_Packet& P, u16 game_id)
{
    if (!OnServer() || !Level().Server || !Level().Server->GetGameState())
        return;
    auto* cd = static_cast<xrClientData*>(Level().Server->GetGameState()->get_client(game_id));
    if (cd)
        Level().Server->SendTo(cd->ID, P, net_flags(true, true));
}

void xrmpe_u_event_gen(NET_Packet& P, u16 type, u16 dest)
{
    if (OnServer() && Level().Server && Level().Server->GetGameState())
        static_cast<game_sv_GameState*>(Level().Server->GetGameState())->u_EventGen(P, type, dest);
}

void xrmpe_send_broadcast(NET_Packet& P)
{
    if (OnServer() && Level().Server)
        Level().Server->SendBroadcast(BroadcastCID, P, net_flags(true, true));
}

void xrmpe_print_msg(pcstr text) { Msg("%s", text); }

bool xrmpe_is_object_actor_by_id(u16 id)
{
    if (!g_pGameLevel)
        return false;
    return smart_cast<CActor*>(Level().Objects.net_Find(id)) != nullptr;
}

// Ближайший к точке актёр-игрок (id объекта); 65535, если актёров нет.
u16 xrmpe_nearest_actor(const Fvector& pos, float* distance = nullptr)
{
    u16 best = u16(-1);
    float best_d = flt_max;
    if (g_pGameLevel)
    {
        const u32 count = Level().Objects.o_count();
        for (u32 i = 0; i < count; ++i)
        {
            IGameObject* o = Level().Objects.o_get_by_iterator(i);
            if (!o || !smart_cast<CActor*>(o))
                continue;
            const float d = o->Position().distance_to(pos);
            if (d < best_d)
            {
                best_d = d;
                best = o->ID();
            }
        }
    }
    if (distance)
        *distance = best_d;
    return best;
}

u16 xrmpe_get_nearest_actor(const Fvector& pos) { return xrmpe_nearest_actor(pos); }

float xrmpe_distance_to_nearest_actor(const Fvector& pos)
{
    float d = flt_max;
    xrmpe_nearest_actor(pos, &d);
    return d;
}

bool xrmpe_is_object_weapon(u16 id)
{
    return g_pGameLevel && smart_cast<CWeapon*>(Level().Objects.net_Find(id)) != nullptr;
}

void xrmpe_teleport_actor(u16 id, const Fvector& pos, const Fvector& dir)
{
    if (!g_pGameLevel)
        return;
    if (CActor* a = smart_cast<CActor*>(Level().Objects.net_Find(id)))
        a->MoveActor(pos, dir);
}

void xrmpe_teleport_local_actor(const Fvector& pos, const Fvector& dir) { xrmpe_teleport_actor(xrmpe_local_actor(), pos, dir); }

// Сетевые задания, отряды и голос мода: пока заглушки (в журнал, чтобы видеть вызовы)
void xrmpe_stub_str(pcstr name, pcstr arg) { Msg("~ xrMPE (заглушка): %s(%s)", name, arg ? arg : ""); }
void xrmpe_give_task_to_client(pcstr task) { xrmpe_stub_str("GiveTaskToClient", task); }
void xrmpe_give_info_to_client(pcstr info) { xrmpe_stub_str("give_info_to_client", info); }
void xrmpe_ask_reward() { xrmpe_stub_str("AskServerForReward", ""); }
void xrmpe_join_squad(u16 id) { Msg("~ xrMPE (заглушка): join_player_in_squad(%u)", u32(id)); }
void xrmpe_leave_squad(u16 id) { Msg("~ xrMPE (заглушка): delete_player_from_squad(%u)", u32(id)); }
void xrmpe_df_exclude(u16 id) { Msg("~ xrMPE (заглушка): df_add_exclude_id(%u)", u32(id)); }
} // namespace

// Вызывается из CActor::script_register (отдельный узел экспорта линкер выбросил бы из статической библиотеки).
void xrmpe_register_globals(lua_State* luaState)
{
    using namespace luabind;

    // Клиентские классы из class_registrator.script мода (серверные -- xrmpe_items.cpp)
    module(luaState)
    [
        class_<CInventoryItemObject, CGameObject>("CInventoryItemObject").def(constructor<>()),
        class_<CGuitar, CInventoryItemObject>("CGuitar").def(constructor<>()),
        class_<CActivatedItem, CInventoryItemObject>("CActivatedItem").def(constructor<>()),
        class_<CDeactivatorDetector, CInventoryItemObject>("CDeactivatorDetector").def(constructor<>()),
        class_<CProjector, CGameObject>("CProjector").def(constructor<>())
    ];

    module(luaState)
    [
        def("OnServer", +[]() { return OnServer(); }),
        def("OnClient", +[]() { return OnClient(); }),
        def("GameType", +[]() { return int(g_pGamePersistent ? g_pGamePersistent->GameType() : eGameIDNoGame); }),
        def("IsDedicatedServer", &xrmpe_is_dedicated_server),
        def("IsServerClient", &xrmpe_is_server_client),
        def("IsServerStartedLoading", &xrmpe_server_started_loading),
        def("IsActorNetReady", &xrmpe_actor_net_ready),
        def("LocalActor", &xrmpe_local_actor),
        def("IsLocalPlayerSpectator", +[]() { return false; }),
        def("is_object_actor_by_id", &xrmpe_is_object_actor_by_id),
        def("u_EventSend", &xrmpe_u_event_send),
        def("u_EventSendToReliable", &xrmpe_u_event_send_to_reliable),
        def("u_EventGen", &xrmpe_u_event_gen),
        def("SendBroadcast", &xrmpe_send_broadcast),
        def("print_msg", &xrmpe_print_msg),
        def("get_nearest_actor", &xrmpe_get_nearest_actor),
        def("get_distance_to_nearest_actor", &xrmpe_distance_to_nearest_actor),
        def("isObjectWeapon", &xrmpe_is_object_weapon),
        def("teleport_actor", &xrmpe_teleport_actor),
        def("teleport_local_actor", &xrmpe_teleport_local_actor),
        def("GiveTaskToClient", &xrmpe_give_task_to_client),
        def("give_info_to_client", &xrmpe_give_info_to_client),
        def("AskServerForReward", &xrmpe_ask_reward),
        def("join_player_in_squad", &xrmpe_join_squad),
        def("delete_player_from_squad", &xrmpe_leave_squad),
        def("df_add_exclude_id", &xrmpe_df_exclude),
        def("is_action_pressed", +[](int) { return false; }),
        def("set_third_person", +[]() {}),
        def("set_first_person", +[]() {}),
        def("set_enable_input_for_actor", +[](int) {}),
        def("set_script_anim", +[](pcstr) {}),
        def("RequestStartCaptureAudio", +[]() {}),
        def("RequestStopCaptureAudio", +[]() {}),
        def("GetMicEnergy", +[]() { return 0.f; }),
        def("get_nearest_actor", &xrmpe_get_nearest_actor),
        def("get_distance_to_nearest_actor", &xrmpe_distance_to_nearest_actor),
        def("isObjectWeapon", &xrmpe_is_object_weapon),
        def("teleport_actor", &xrmpe_teleport_actor),
        def("teleport_local_actor", &xrmpe_teleport_local_actor),
        def("GiveTaskToClient", &xrmpe_give_task_to_client),
        def("give_info_to_client", &xrmpe_give_info_to_client),
        def("AskServerForReward", &xrmpe_ask_reward),
        def("join_player_in_squad", &xrmpe_join_squad),
        def("delete_player_from_squad", &xrmpe_leave_squad),
        def("df_add_exclude_id", &xrmpe_df_exclude),
        def("is_action_pressed", +[](int) { return false; }),
        def("set_third_person", +[]() {}),
        def("set_first_person", +[]() {}),
        def("set_enable_input_for_actor", +[](int) {}),
        def("set_script_anim", +[](pcstr) {}),
        def("RequestStartCaptureAudio", +[]() {}),
        def("RequestStopCaptureAudio", +[]() {}),
        def("GetMicEnergy", +[]() { return 0.f; })
    ];
}
