////////////////////////////////////////////////////////////////////////////
//	Module 		: script_binder_object.cpp
//	Created 	: 29.03.2004
//  Modified 	: 29.03.2004
//	Author		: Dmitriy Iassenev
//	Description : Script object binder
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "script_binder_object.h"
#include "script_game_object.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrScriptEngine/script_engine.hpp"
#include <luabind/detail/ref.hpp>
#endif

CScriptBinderObject::CScriptBinderObject(CScriptGameObject* object) { m_object = object; }
CScriptBinderObject::~CScriptBinderObject()
{
#ifdef DEBUG
    if (m_object)
        Msg("Destroying binded object %s", m_object->Name());
#endif
#if defined(XR_PLATFORM_ANDROID)
    drop_object_ref();
#endif
}

#if defined(XR_PLATFORM_ANDROID)
void CScriptBinderObject::drop_object_ref()
{
    if (m_object_ref_state && m_object_ref != LUA_NOREF)
    {
        // Машину Lua могли пересоздать (смена уровня, загрузка): в мёртвом состоянии освобождать нечего.
        const auto alive = luabind::detail::lua_state_alive_hook();
        if (!alive || alive(m_object_ref_state))
            luaL_unref(m_object_ref_state, LUA_REGISTRYINDEX, m_object_ref);
    }
    m_object_ref = LUA_NOREF;
    m_object_ref_state = nullptr;
}
#endif

void CScriptBinderObject::reinit() {}
void CScriptBinderObject::reload(LPCSTR section) {}
bool CScriptBinderObject::net_Spawn(SpawnType DC) { return (true); }
void CScriptBinderObject::net_Destroy() {}
void CScriptBinderObject::net_Import(NET_Packet* net_packet) {}
void CScriptBinderObject::net_Export(NET_Packet* net_packet) {}
void CScriptBinderObject::shedule_Update(u32 time_delta) {}
void CScriptBinderObject::save(NET_Packet* output_packet) {}
void CScriptBinderObject::load(IReader* input_packet) {}
bool CScriptBinderObject::net_SaveRelevant() { return (false); }
void CScriptBinderObject::net_Relcase(CScriptGameObject* object) {}
