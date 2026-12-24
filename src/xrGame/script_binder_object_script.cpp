////////////////////////////////////////////////////////////////////////////
//	Module 		: script_binder_object_script.cpp
//	Created 	: 29.03.2004
//  Modified 	: 29.03.2004
//	Author		: Dmitriy Iassenev
//	Description : Script object binder script export
////////////////////////////////////////////////////////////////////////////

#include "pch_script.h"

#include "script_binder_object.h"
#include "script_binder_object_wrapper.h"
#include "xrServer_Objects_ALife.h"
#include "xrScriptEngine/script_engine.hpp"

#if defined(XR_PLATFORM_ANDROID)
// self.object в скриптах-биндерах читается на каждом шаге обновления каждого НПС и предмета. Поле, отданное через
// def_readwrite, создаёт при каждом чтении новый объект Lua с «зависимостью» на биндер -- на Скадовске это тысячи
// выделений за кадр, которые потом разбирает сборщик мусора, а основной поток ждёт его в конце кадра (профиль
// 19.10). Здесь объект создаётся один раз и хранится в реестре; для скрипта это то же самое значение.
namespace
{
luabind::object binder_object_get(CScriptBinderObject* self, lua_State* L)
{
    if (!self->m_object)
        return luabind::object();
    lua_State* main = GEnv.ScriptEngine->lua();
    if (self->m_object_ref == LUA_NOREF || self->m_object_ref_state != main)
    {
        self->drop_object_ref();
        luabind::object created(L, self->m_object);
        created.push(L);
        self->m_object_ref = luaL_ref(L, LUA_REGISTRYINDEX); // реестр общий для всех потоков одной машины
        self->m_object_ref_state = main;
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->m_object_ref);
    luabind::object result(luabind::from_stack(L, -1));
    lua_pop(L, 1);
    return result;
}

void binder_object_set(CScriptBinderObject* self, CScriptGameObject* object)
{
    if (self->m_object != object)
        self->drop_object_ref();
    self->m_object = object;
}
} // namespace
#endif

void CScriptBinderObject::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        class_<CScriptBinderObject, no_bases, default_holder, CScriptBinderObjectWrapper>("object_binder")
#if defined(XR_PLATFORM_ANDROID)
            .property("object", &binder_object_get, &binder_object_set)
#else
            .def_readwrite("object", &CScriptBinderObject::m_object)
#endif
            .def(constructor<CScriptGameObject*>())
            .def("reinit", &CScriptBinderObject::reinit, &CScriptBinderObjectWrapper::reinit_static)
            .def("reload", &CScriptBinderObject::reload, &CScriptBinderObjectWrapper::reload_static)
            .def("net_spawn", &CScriptBinderObject::net_Spawn, &CScriptBinderObjectWrapper::net_Spawn_static)
            .def("net_destroy", &CScriptBinderObject::net_Destroy, &CScriptBinderObjectWrapper::net_Destroy_static)
            .def("net_import", &CScriptBinderObject::net_Import, &CScriptBinderObjectWrapper::net_Import_static)
            .def("net_export", &CScriptBinderObject::net_Export, &CScriptBinderObjectWrapper::net_Export_static)
            .def("update", &CScriptBinderObject::shedule_Update, &CScriptBinderObjectWrapper::shedule_Update_static)
            .def("save", &CScriptBinderObject::save, &CScriptBinderObjectWrapper::save_static)
            .def("load", &CScriptBinderObject::load, &CScriptBinderObjectWrapper::load_static)
            .def("net_save_relevant", &CScriptBinderObject::net_SaveRelevant, &CScriptBinderObjectWrapper::net_SaveRelevant_static)
            .def("net_Relcase", &CScriptBinderObject::net_Relcase, &CScriptBinderObjectWrapper::net_Relcase_static)
    ];
}
