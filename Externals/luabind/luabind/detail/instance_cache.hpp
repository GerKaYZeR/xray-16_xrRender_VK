// Кэш обёрток luabind для объектов с постоянным адресом (xray, Android).
//
// Каждый возврат указателя в Lua создавал новый userdata с финализатором __gc: alife(), game_object при каждом
// object_by_id и т.п. дают сотни тысяч таких обёрток между циклами сборки мусора, и атомарная фаза LuaJIT
// (разделение userdata, метки финализации) растягивалась на 40-180 мс (замер Poco X4 GT, ЗП). Здесь для нескольких
// типов обёртка запоминается в реестре Lua по адресу в таблице со слабыми значениями: пока на неё кто-то ссылается
// или пока цикл сборки её не убрал, тот же адрес даёт ту же обёртку.
#ifndef LUABIND_INSTANCE_CACHE_XRAY_HPP
#define LUABIND_INSTANCE_CACHE_XRAY_HPP

#include <type_traits>
#include <luabind/lua_include.hpp>

class CScriptGameObject;
class CALifeSimulator;
class CGameGraph;
class CRenderDevice;
class CInifile; // ini_file: system_ini(), spawn_ini() и т.п. -- ~17% обёрток между циклами сборки (ТЧ, 9.11)

namespace luabind
{
namespace detail
{
template <class T>
struct instance_cache_enabled
{
#if defined(__ANDROID__)
    using U = typename std::remove_cv<T>::type;
    static constexpr bool value = std::is_same<U, CScriptGameObject>::value || std::is_same<U, CALifeSimulator>::value ||
        std::is_same<U, CGameGraph>::value || std::is_same<U, CRenderDevice>::value || std::is_same<U, CInifile>::value;
#else
    static constexpr bool value = false;
#endif
};

// Кладёт на стек таблицу кэша (одну для обычных указателей, другую для const).
inline void push_instance_cache(lua_State* L, bool is_const)
{
    static char key_plain, key_const;
    void* key = is_const ? static_cast<void*>(&key_const) : static_cast<void*>(&key_plain);
    lua_pushlightuserdata(L, key);
    lua_rawget(L, LUA_REGISTRYINDEX);
    if (!lua_istable(L, -1))
    {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_newtable(L);
        lua_pushliteral(L, "v");
        lua_setfield(L, -2, "__mode");
        lua_setmetatable(L, -2);
        lua_pushlightuserdata(L, key);
        lua_pushvalue(L, -2);
        lua_rawset(L, LUA_REGISTRYINDEX);
    }
}

// Если для адреса есть живая обёртка -- кладёт её на стек и возвращает true.
inline bool push_cached_instance(lua_State* L, const void* ptr, bool is_const)
{
    push_instance_cache(L, is_const);
    lua_pushlightuserdata(L, const_cast<void*>(ptr));
    lua_rawget(L, -2);
    if (lua_isnil(L, -1))
    {
        lua_pop(L, 2);
        return false;
    }
    lua_remove(L, -2);
    return true;
}

// Запоминает обёртку, лежащую на вершине стека.
inline void store_cached_instance(lua_State* L, const void* ptr, bool is_const)
{
    push_instance_cache(L, is_const);
    lua_pushlightuserdata(L, const_cast<void*>(ptr));
    lua_pushvalue(L, -3);
    lua_rawset(L, -3);
    lua_pop(L, 1);
}
} // namespace detail
} // namespace luabind

#endif
