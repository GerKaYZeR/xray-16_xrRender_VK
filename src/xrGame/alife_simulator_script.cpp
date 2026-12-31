////////////////////////////////////////////////////////////////////////////
//  Module      : alife_simulator_script.cpp
//  Created     : 25.12.2002
//  Modified    : 13.05.2004
//  Author      : Dmitriy Iassenev
//  Description : ALife Simulator script export
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "alife_simulator.h"
#include "ai_space.h"
#include "alife_object_registry.h"
#include "alife_story_registry.h"
#include "xrScriptEngine/script_engine.hpp"
#include "xrServer_Objects_ALife_Monsters.h"
#include "restriction_space.h"
#include "alife_graph_registry.h"
#include "alife_spawn_registry.h"
#include "alife_registry_container.h"
#include "xrServer.h"
#include "Level.h"

#include "xrNetServer/NET_Messages.h"

typedef xr_vector<std::pair<shared_str, int>> STORY_PAIRS;
typedef STORY_PAIRS SPAWN_STORY_PAIRS;
LPCSTR _INVALID_STORY_ID = "INVALID_STORY_ID";
LPCSTR _INVALID_SPAWN_STORY_ID = "INVALID_SPAWN_STORY_ID";
STORY_PAIRS story_ids;
SPAWN_STORY_PAIRS spawn_story_ids;

CALifeSimulator* alife() { return (const_cast<CALifeSimulator*>(ai().get_alife())); }

bool valid_object_id(const CALifeSimulator* self, ALife::_OBJECT_ID object_id)
{
    VERIFY(self);
    return (object_id != 0xffff);
}

CSE_ALifeDynamicObject* alife_object(const CALifeSimulator* self, ALife::_OBJECT_ID object_id)
{
    VERIFY(self);
    if (!valid_object_id(self, object_id))
    {
#if defined(XR_PLATFORM_ANDROID)
        // «Нет объекта» (65535, например group_id у сталкера без отряда) -- обычный ответ: оригинальная игра
        // отвечает на него молча, а здесь строка со стеком вызовов писалась сотни раз за сессию.
        return nullptr;
#endif
        GEnv.ScriptEngine->script_log(LuaMessageType::Error,"! alife():object(id): invalid id[%u] specified", object_id);
        return nullptr;
    }
    return (self->objects().object(object_id, true));
}

CSE_ALifeDynamicObject* alife_object(const CALifeSimulator* self, pcstr name)
{
    VERIFY(self);

    // Скрипты ищут объекты по имени каждый кадр, а поиск -- перебор всех
    // объектов симуляции (тысячи) со сравнением строк. Найденное запоминается:
    // повторный поиск проверяет запомненный объект по номеру и сверяет имя, так
    // что ответ тот же, что дал бы перебор; не сошлось -- перебор, как раньше.
    static xr_unordered_map<xr_string, ALife::_OBJECT_ID> found;
    // Искали и не нашли -- пока набор объектов не менялся, не найдём и снова.
    static xr_unordered_map<xr_string, u32> missed;
    if (!name)
        return nullptr;
    if (const auto it = missed.find(name); it != missed.end())
    {
        if (it->second == self->objects().revision())
            return nullptr;
        missed.erase(it);
    }
    if (const auto it = found.find(name); it != found.end())
    {
        CSE_ALifeDynamicObject* obj = self->objects().object(it->second, true);
        if (obj && xr_strcmp(obj->name_replace(), name) == 0)
            return obj;
        found.erase(it);
    }

    for (CALifeObjectRegistry::OBJECT_REGISTRY::const_iterator it = self->objects().objects().begin();
         it != self->objects().objects().end(); ++it)
    {
        CSE_ALifeDynamicObject* obj = it->second;
        if (xr_strcmp(obj->name_replace(), name) == 0)
        {
            found[name] = it->first;
            return (it->second);
        }
    }

    missed[name] = self->objects().revision();
    return nullptr;
}

CSE_ALifeDynamicObject* alife_object(const CALifeSimulator* self, ALife::_OBJECT_ID id, bool no_assert)
{
    VERIFY(self);
    return (self->objects().object(id, no_assert));
}

CSE_ALifeDynamicObject* alife_story_object(const CALifeSimulator* self, ALife::_STORY_ID id)
{
    return (self->story_objects().object(id, true));
}

// Расширение движка для модов («Золотой шар»: 156 вызовов sim:assign_story_id): назначить уже созданному серверному
// объекту story-идентификатор. Без него скрипт падал на первой же строке после alife():create, а задание, метка на
// карте и «найти по story_id» не работали.
void alife_assign_story_id(CALifeSimulator* self, ALife::_OBJECT_ID id, ALife::_STORY_ID story_id)
{
    self->assign_story_id(id, story_id);
}

template <typename _id_type>
void generate_story_ids(STORY_PAIRS& result, _id_type INVALID_ID, LPCSTR section_name, LPCSTR INVALID_ID_STRING,
    LPCSTR invalid_id_description, LPCSTR invalid_id_redefinition, LPCSTR duplicated_id_description)
{
    result.clear();

    const CInifile* Ini = pGameIni;

    LPCSTR N, V;
    u32 k = 0;
    R_ASSERT(Ini->section_exist(section_name));

    result.reserve(Ini->line_count(section_name) + 1);
    while (Ini->r_line(section_name, k, &N, &V))
    {
        const shared_str& temp = Ini->r_string_wb(section_name, N);

        R_ASSERT3(!strchr(temp.c_str(), ' '), invalid_id_description, temp.c_str());
        R_ASSERT2(xr_strcmp(temp.c_str(), INVALID_ID_STRING), invalid_id_redefinition);

        for (const auto& story : result)
            R_ASSERT3(story.first != temp, duplicated_id_description, temp.c_str());

        result.emplace_back(temp.c_str(), atoi(N));
        ++k;
    }

    result.emplace_back(INVALID_ID_STRING, INVALID_ID);
}

void kill_entity0(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster, const GameGraph::_GRAPH_ID& game_vertex_id)
{
    alife->kill_entity(monster, game_vertex_id, 0);
}

void kill_entity1(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster)
{
    alife->kill_entity(monster, monster->m_tGraphID, 0);
}

void add_in_restriction(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster, ALife::_OBJECT_ID id)
{
    alife->add_restriction(monster->ID, id, RestrictionSpace::eRestrictorTypeIn);
}

void add_out_restriction(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster, ALife::_OBJECT_ID id)
{
    alife->add_restriction(monster->ID, id, RestrictionSpace::eRestrictorTypeOut);
}

void remove_in_restriction(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster, ALife::_OBJECT_ID id)
{
    alife->remove_restriction(monster->ID, id, RestrictionSpace::eRestrictorTypeIn);
}

void remove_out_restriction(CALifeSimulator* alife, CSE_ALifeMonsterAbstract* monster, ALife::_OBJECT_ID id)
{
    alife->remove_restriction(monster->ID, id, RestrictionSpace::eRestrictorTypeOut);
}

u32 get_level_id(CALifeSimulator* self) { return (self->graph().level().level_id()); }
// Скрипт мода просит создать объект по секции, которой нет в данных (detector_accum_0_activated, Xiaomi 25128RN17A,
// 20.11): F_entity_Create -> fatal «Can't open section». В Lua приходит nil, игра идёт дальше.
static bool alife_script_section_ok(pcstr section)
{
    if (section && pSettings->section_exist(section) && pSettings->line_exist(section, "class"))
        return true;
    GEnv.ScriptEngine->script_log(LuaMessageType::Error, "alife():create: секции [%s] нет в данных (ошибка мода), объект не создан",
        section ? section : "(nil)");
    return false;
}

CSE_ALifeDynamicObject* CALifeSimulator__create(CALifeSimulator* self, ALife::_SPAWN_ID spawn_id)
{
    const CALifeSpawnRegistry::SPAWN_GRAPH::CVertex* vertex = ai().alife().spawns().spawns().vertex(spawn_id);
    THROW2(vertex, "Invalid spawn id!");

    CSE_ALifeDynamicObject* spawn = smart_cast<CSE_ALifeDynamicObject*>(&vertex->data()->object());
    THROW(spawn);

    CSE_ALifeDynamicObject* object;
    self->create(object, spawn, spawn_id);

    return (object);
}

CSE_Abstract* CALifeSimulator__spawn_item(CALifeSimulator* self, LPCSTR section, const Fvector& position,
    u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id)
{
    if (!alife_script_section_ok(section))
        return nullptr;
    THROW(self);
    return (self->spawn_item(section, position, level_vertex_id, game_vertex_id, ALife::_OBJECT_ID(-1)));
}

CSE_Abstract* CALifeSimulator__spawn_item2(CALifeSimulator* self, LPCSTR section, const Fvector& position,
    u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id, ALife::_OBJECT_ID id_parent)
{
    if (!alife_script_section_ok(section))
        return nullptr;
    if (id_parent == ALife::_OBJECT_ID(-1))
        return (self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent));

    CSE_ALifeDynamicObject* object = ai().alife().objects().object(id_parent, true);
    if (!object)
    {
        Msg("! invalid parent id [%d] specified", id_parent);
        return (0);
    }

    if (!object->m_bOnline)
        return (self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent));

    NET_Packet packet;
    packet.w_begin(M_SPAWN);
    packet.w_stringZ(section);

    CSE_Abstract* item = self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent, false);
    item->Spawn_Write(packet, FALSE);
    self->server().FreeID(item->ID, 0);
    F_entity_Destroy(item);

    ClientID clientID;
    clientID.set(0xffff);

    u16 dummy;
    packet.r_begin(dummy);
    VERIFY(dummy == M_SPAWN);
    return (self->server().Process_spawn(packet, clientID));
}

//Alundaio: Allows to call alife():register(se_obj) manually afterward so that packet editing can be done safely when spawning object with a parent
CSE_Abstract* CALifeSimulator__spawn_item3(CALifeSimulator* self, pcstr section, const Fvector& position,
                                           u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id,
                                           ALife::_OBJECT_ID id_parent, bool reg = true)
{
    if (!alife_script_section_ok(section))
        return nullptr;
    if (reg)
        return CALifeSimulator__spawn_item2(self, section, position, level_vertex_id, game_vertex_id, id_parent);

    if (id_parent == ALife::_OBJECT_ID(-1))
        return (self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent));

    const auto object = ai().alife().objects().object(id_parent, true);
    if (!object)
    {
        GEnv.ScriptEngine->script_log(LuaMessageType::Error, "! invalid parent id [%u] specified", id_parent);
        return nullptr;
    }

    if (!object->m_bOnline)
        return (self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent));

    CSE_Abstract* item = self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent, false);

    return item;
}

CSE_Abstract* CALifeSimulator__spawn_ammo(CALifeSimulator* self, LPCSTR section, const Fvector& position,
    u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id, ALife::_OBJECT_ID id_parent, int ammo_to_spawn)
{
    if (!alife_script_section_ok(section))
        return nullptr;
    //	if (id_parent == ALife::_OBJECT_ID(-1))
    //		return (self->spawn_item(section,position,level_vertex_id,game_vertex_id,id_parent));
    CSE_ALifeDynamicObject* object = 0;
    if (id_parent != ALife::_OBJECT_ID(-1))
    {
        object = ai().alife().objects().object(id_parent, true);
        if (!object)
        {
            GEnv.ScriptEngine->script_log(LuaMessageType::Error, "! invalid parent id [%u] specified", id_parent);
            return (0);
        }
    }

    if (!object || !object->m_bOnline)
    {
        CSE_Abstract* item = self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent);

        CSE_ALifeItemAmmo* ammo = smart_cast<CSE_ALifeItemAmmo*>(item);
#if defined(XR_PLATFORM_ANDROID)
        // Моды просят патронов больше, чем помещается в пачку, -- берём полную пачку, а не роняем игру (25.10).
        if (!ammo)
            return item;
        if (ammo->m_boxSize < ammo_to_spawn)
            ammo_to_spawn = ammo->m_boxSize;
#else
        THROW(ammo);
        THROW(ammo->m_boxSize >= ammo_to_spawn);
#endif
        ammo->a_elapsed = (u16)ammo_to_spawn;

        return (item);
    }

    NET_Packet packet;
    packet.w_begin(M_SPAWN);
    packet.w_stringZ(section);

    CSE_Abstract* item = self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent, false);

    CSE_ALifeItemAmmo* ammo = smart_cast<CSE_ALifeItemAmmo*>(item);
#if defined(XR_PLATFORM_ANDROID)
    if (ammo && ammo->m_boxSize < ammo_to_spawn)
        ammo_to_spawn = ammo->m_boxSize;
    if (!ammo)
    {
        self->server().FreeID(item->ID, 0);
        F_entity_Destroy(item);
        return nullptr;
    }
#else
    THROW(ammo);
    THROW(ammo->m_boxSize >= ammo_to_spawn);
#endif
    ammo->a_elapsed = (u16)ammo_to_spawn;

    item->Spawn_Write(packet, FALSE);
    self->server().FreeID(item->ID, 0);
    F_entity_Destroy(item);

    ClientID clientID;
    clientID.set(0xffff);

    u16 dummy;
    packet.r_begin(dummy);
    VERIFY(dummy == M_SPAWN);
    return (self->server().Process_spawn(packet, clientID));
}

ALife::_SPAWN_ID CALifeSimulator__spawn_id(CALifeSimulator* self, ALife::_SPAWN_STORY_ID spawn_story_id)
{
    return (((const CALifeSimulator*)self)->spawns().spawn_id(spawn_story_id));
}

void CALifeSimulator__release(CALifeSimulator* self, CSE_Abstract* object, bool)
{
    VERIFY(self);
    //	self->release						(object,true);

    if (!object)
    {
        Msg("! alife():release(nil) пропущен (скрипт передал пустой объект)");
        return;
    }

    CSE_ALifeObject* alife_object = smart_cast<CSE_ALifeObject*>(object);
    THROW(alife_object);
    if (!alife_object->m_bOnline)
    {
        self->release(object, true);
        return;
    }

    // awful hack, for stohe only
    NET_Packet packet;
    packet.w_begin(M_EVENT);
    packet.w_u32(Level().timeServer());
    packet.w_u16(GE_DESTROY);
    packet.w_u16(object->ID);
    Level().Send(packet, net_flags(TRUE, TRUE));
}

LPCSTR get_level_name(const CALifeSimulator* self, int level_id)
{
    // Неизвестный id (моды вроде «Повелителя Зоны» спрашивают имена по своим номерам) не должен ронять игру R_ASSERT-ом.
    const auto& header = ai().game_graph().header();
    if (level_id < 0 || level_id > 255 || !header.level_exist((GameGraph::_LEVEL_ID)level_id))
    {
        Msg("! alife():level_name: no level with id %d in the game graph", level_id);
        return "";
    }
    LPCSTR result = header.level((GameGraph::_LEVEL_ID)level_id).name().c_str();
    return (result);
}

CSE_ALifeCreatureActor* get_actor(const CALifeSimulator* self)
{
    THROW(self);
    return (self->graph().actor());
}

KNOWN_INFO_VECTOR* registry(const CALifeSimulator* self, const ALife::_OBJECT_ID& id)
{
    THROW(self);
    return (self->registry(info_portions).object(id, true));
}

bool has_info(const CALifeSimulator* self, const ALife::_OBJECT_ID& id, LPCSTR info_id)
{
    const KNOWN_INFO_VECTOR* known_info = registry(self, id);
    if (!known_info)
        return (false);

    if (std::find_if(known_info->begin(), known_info->end(), CFindByIDPred(info_id)) == known_info->end())
        return (false);

    return (true);
}

bool dont_has_info(const CALifeSimulator* self, const ALife::_OBJECT_ID& id, LPCSTR info_id)
{
    THROW(self);
    // absurdly, but only because of scriptwriters needs
    return (!has_info(self, id, info_id));
}

//Alundaio: teleport object
void teleport_object(CALifeSimulator* alife, ALife::_OBJECT_ID id, GameGraph::_GRAPH_ID game_vertex_id, u32 level_vertex_id, const Fvector& position)
{
    alife->teleport_object(id, game_vertex_id, level_vertex_id, position);
}

void IterateInfo(const CALifeSimulator* alife, const ALife::_OBJECT_ID& id, const luabind::functor<void>& functor)
{
    const auto known_info = registry(alife, id);
    if (!known_info)
        return;

    for (const auto& it : *known_info)
        functor(id, it.info_id);
}

CSE_Abstract* reprocess_spawn(CALifeSimulator* self, CSE_Abstract* object)
{
    NET_Packet packet;
    packet.w_begin(M_SPAWN);
    packet.w_stringZ(object->s_name);

    object->Spawn_Write(packet, FALSE);
    self->server().FreeID(object->ID, 0);
    F_entity_Destroy(object);

    ClientID clientID;
    clientID.set(0xffff);

    u16 dummy;
    packet.r_begin(dummy);

    return self->server().Process_spawn(packet, clientID);
}

CSE_Abstract* try_to_clone_object(CALifeSimulator* self, CSE_Abstract* object, pcstr section, const Fvector& position,
                                  u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id, ALife::_OBJECT_ID id_parent,
                                  bool bRegister = true)
{
    CSE_ALifeItemWeaponMagazined* wpnmag = smart_cast<CSE_ALifeItemWeaponMagazined*>(object);
    if (!wpnmag)
        return nullptr;

    CSE_Abstract* absClone = self->spawn_item(section, position, level_vertex_id, game_vertex_id, id_parent, false);
    if (!absClone)
        return nullptr;

    CSE_ALifeItemWeaponMagazined * clone = smart_cast<CSE_ALifeItemWeaponMagazined*>(absClone);
    if (!clone)
        return nullptr;

    clone->wpn_flags = wpnmag->wpn_flags;
    clone->m_addon_flags = wpnmag->m_addon_flags;
    clone->m_fCondition = wpnmag->m_fCondition;
    clone->ammo_type = wpnmag->ammo_type;
    clone->m_upgrades = wpnmag->m_upgrades;
    clone->a_elapsed = wpnmag->a_elapsed;
    clone->a_current = wpnmag->a_current;

    return bRegister ? reprocess_spawn(self, absClone) : absClone;
}
CSE_Abstract* try_to_clone_object(CALifeSimulator* self, CSE_Abstract* object, pcstr section, const Fvector& position,
    u32 level_vertex_id, GameGraph::_GRAPH_ID game_vertex_id, ALife::_OBJECT_ID id_parent)
{
    return try_to_clone_object(self, object, section, position, level_vertex_id, game_vertex_id, id_parent, true);
}

void set_objects_per_update(CALifeSimulator* self, u32 count)
{
    self->objects_per_update(count);
}

void set_process_time(CALifeSimulator* self, int micro)
{
    self->set_process_time(micro);
}

xr_vector<u16>& get_children(const CALifeSimulator* self, CSE_Abstract* object)
{
    VERIFY(self);
    return object->children;
}
//-Alundaio

void iterate_objects(const CALifeSimulator* self, luabind::functor<bool> functor)
{
    THROW(self);
    for (const auto& it : self->objects().objects())
    {
        CSE_ALifeDynamicObject* obj = it.second;
        if (functor(obj))
            return;
    }
}

void set_start_position(Fvector& pos)
{
    g_start_position = pos;
}
void set_start_game_vertex_id(int id)
{
    g_start_game_vertex_id = id;
}

// К116: has_alife_info из _g.script одним вызовом (см. soc_native_info в script_engine.cpp).
static int native_has_alife_info(lua_State* L)
{
    const pcstr info = luaL_checkstring(L, 1);
    const CALifeSimulator* alife = ai().get_alife();
    lua_pushboolean(L, alife && has_info(alife, 0, info));
    return 1;
}

void CALifeSimulator::script_register(lua_State* luaState)
{
    using namespace luabind;
    using namespace luabind::policy;

    lua_register(luaState, "xr_has_alife_info", &native_has_alife_info);

    module(luaState)
    [
        class_<CALifeSimulator>("alife_simulator")
            .def("valid_object_id", &valid_object_id)
            .def("level_id", &get_level_id)
            .def("level_name", &get_level_name)
            .def("object",
                (CSE_ALifeDynamicObject * (*)(const CALifeSimulator*, ALife::_OBJECT_ID))(alife_object))
            .def("object", (CSE_ALifeDynamicObject * (*)(const CALifeSimulator*, ALife::_OBJECT_ID, bool))(
                               alife_object))
            .def("object", (CSE_ALifeDynamicObject *(*) (const CALifeSimulator*, pcstr))(alife_object))
            .def("assign_story_id", &alife_assign_story_id)
            .def("story_object", (CSE_ALifeDynamicObject * (*)(const CALifeSimulator*, ALife::_STORY_ID))(
                                     alife_story_object))
            .def("set_switch_online",
                (void (CALifeSimulator::*)(ALife::_OBJECT_ID, bool))(&CALifeSimulator::set_switch_online))
            .def("set_switch_offline",
                (void (CALifeSimulator::*)(ALife::_OBJECT_ID, bool))(&CALifeSimulator::set_switch_offline))
            .def("set_interactive",
                (void (CALifeSimulator::*)(ALife::_OBJECT_ID, bool))(&CALifeSimulator::set_interactive))
            .def("kill_entity", &CALifeSimulator::kill_entity)

            .def("kill_entity", &kill_entity0)
            .def("kill_entity", &kill_entity1)
            .def("add_in_restriction", &add_in_restriction)
            .def("add_out_restriction", &add_out_restriction)
            .def("remove_in_restriction", &remove_in_restriction)
            .def("remove_out_restriction", &remove_out_restriction)
            .def("remove_all_restrictions", &CALifeSimulator::remove_all_restrictions)
            .def("create", &CALifeSimulator__create)
            .def("create", &CALifeSimulator__spawn_item2)
            .def("create", &CALifeSimulator__spawn_item)
            .def("create", &CALifeSimulator__spawn_item3)
            .def("create_ammo", &CALifeSimulator__spawn_ammo)
            .def("release", &CALifeSimulator__release)
            .def("spawn_id", &CALifeSimulator__spawn_id)
            .def("actor", &get_actor)
            .def("has_info", &has_info)
            .def("dont_has_info", &dont_has_info)
            .def("switch_distance", (float (CALifeSimulator::*)())(&CALifeSimulator::switch_distance))
            .def("switch_distance", (void (CALifeSimulator::*)(float))
               (&CALifeSimulator::set_switch_distance))
            .def("set_switch_distance", (void (CALifeSimulator::*)(float))
               (&CALifeSimulator::set_switch_distance)) //Alundaio: renamed to set_switch_distance from switch_distance
            //Alundaio: extend alife simulator exports
            .def("teleport_object", &CALifeSimulator::teleport_object)
            .def("iterate_objects", &iterate_objects)
            .def("iterate_info", &IterateInfo)
            .def("clone_weapon", (CSE_Abstract* (*)(CALifeSimulator*, CSE_Abstract*, pcstr, const Fvector&, u32,
                GameGraph::_GRAPH_ID, ALife::_OBJECT_ID))&try_to_clone_object)
            .def("clone_weapon", (CSE_Abstract* (*)(CALifeSimulator*, CSE_Abstract*, pcstr, const Fvector&, u32,
                GameGraph::_GRAPH_ID, ALife::_OBJECT_ID, bool))&try_to_clone_object)
            .def("register", &reprocess_spawn)
            .def("set_objects_per_update", &set_objects_per_update)
            .def("set_process_time", &CALifeSimulator::set_process_time)
            .def("get_children", &get_children, return_stl_iterator()),
            //Alundaio: END

        def("alife", &alife),
        def("set_start_position", &set_start_position),
        def("set_start_game_vertex_id", &set_start_game_vertex_id)
    ];

    class CALifeSimulatorExporter1
    {
    };

    {
        if (story_ids.empty())
            generate_story_ids(story_ids, INVALID_STORY_ID, "story_ids", "INVALID_STORY_ID",
                "Invalid story id description (contains spaces)!", "INVALID_STORY_ID redifinition!",
                "Duplicated story id description!");

        luabind::class_<CALifeSimulatorExporter1> instance("story_ids");

        STORY_PAIRS::const_iterator I = story_ids.begin();
        STORY_PAIRS::const_iterator E = story_ids.end();
        for (; I != E; ++I)
            instance.enum_("_story_ids")[luabind::value((*I).first.c_str(), (*I).second)];

        luabind::module(luaState)[instance];
    }

    class CALifeSimulatorExporter2
    {
    };

    {
        if (spawn_story_ids.empty())
            generate_story_ids(spawn_story_ids, INVALID_SPAWN_STORY_ID, "spawn_story_ids", "INVALID_SPAWN_STORY_ID",
                "Invalid spawn story id description (contains spaces)!", "INVALID_SPAWN_STORY_ID redifinition!",
                "Duplicated spawn story id description!");

        luabind::class_<CALifeSimulatorExporter2> instance("spawn_story_ids");

        SPAWN_STORY_PAIRS::const_iterator I = spawn_story_ids.begin();
        SPAWN_STORY_PAIRS::const_iterator E = spawn_story_ids.end();
        for (; I != E; ++I)
            instance.enum_("_spawn_story_ids")[luabind::value((*I).first.c_str(), (*I).second)];

        luabind::module(luaState)[instance];
    }
}

#if 0 // def DEBUG
struct dummy {
    int count;
    lua_State* state;
    int ref;
};

void CALifeSimulator::validate			()
{
	typedef CALifeSpawnRegistry::SPAWN_GRAPH::const_vertex_iterator	const_vertex_iterator;
	const_vertex_iterator		I = spawns().spawns().vertices().begin();
	const_vertex_iterator		E = spawns().spawns().vertices().end();
	for ( ; I != E; ++I) {
		luabind::wrap_base		*base = smart_cast<luabind::wrap_base*>(&(*I).second->data()->object());
		if (!base)
			continue;

		if (!base->m_self.m_impl)
			continue;

		dummy					*_dummy = (dummy*)((void*)base->m_self.m_impl);
		lua_State				**_state = &_dummy->state;
		VERIFY2					(
			base->m_self.state(),
			make_string(
				"0x%08x name[%s] name_replace[%s]",
				*(int*)&_state,
				(*I).second->data()->object().name(),
				(*I).second->data()->object().name_replace()
			)
		);
	}
}
#endif // DEBUG
