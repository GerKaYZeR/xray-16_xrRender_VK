////////////////////////////////////////////////////////////////////////////
//	Module 		: actor_script.cpp
//	Created 	: 17.01.2008
//  Modified 	: 17.01.2008
//	Author		: Dmitriy Iassenev
//	Description : actor script export
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "Actor.h"
#include "actor_mp_client.h"
#include "ActorCondition.h"
#include "level_changer.h"

void xrmpe_register_globals(lua_State* luaState);

void CActor::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        class_<CActor, CGameObject>("CActor")
            .def(constructor<>())
            .def("conditions", &CActor::conditions),
        // xrMPE: class_registrator.script мода регистрирует CActorMP (клиентский актёр кооператива)
        class_<CActorMP, CActor>("CActorMP")
            .def(constructor<>()),
        class_<CLevelChanger, CGameObject>("CLevelChanger")
            .def(constructor<>())
    ];
    xrmpe_register_globals(luaState);
}
