#include "live.h"

#include "sound.h"

#include <algorithm>
#include <cmath>

#ifdef XRSDK_LUA
#include "lua.hpp"
#endif

namespace xrsdk
{
#ifdef XRSDK_LUA
// Команды предмета для просмотра. Номер предмета лежит в me.key.
struct LiveHost
{
    static Live& self(lua_State* l) { return *static_cast<Live*>(lua_touserdata(l, lua_upvalueindex(1))); }
    static u32 key(lua_State* l)
    {
        lua_getfield(l, 1, "key");
        const u32 id = u32(lua_tonumber(l, -1));
        lua_pop(l, 1);
        return id;
    }
    static std::string text(lua_State* l, int i)
    {
        const char* s = lua_tostring(l, i);
        return s ? s : "";
    }
    static int log(lua_State* l)
    {
        const std::string t = text(l, 1);
        self(l).app.log(t, t.rfind("! ", 0) == 0);
        return 0;
    }
    static int say(lua_State* l)
    {
        Live& s = self(l);
        s.line = text(l, 2);
        s.line_left = float(lua_tonumber(l, 3));
        return 0;
    }
    static int play(lua_State* l)
    {
        Live& s = self(l);
        const std::string name = game_path(text(l, 2));
        bytes b;
        bool found;
        {
            std::shared_lock guard(s.app.vfs_lock);
            found = s.app.vfs && s.app.vfs->read("sounds\\" + name + ".ogg", b);
        }
        std::string error = "нет звука " + name;
        if (!found || !s.sounds->play(key(l), name, b, float(lua_tonumber(l, 3)), error))
            s.app.log("! " + error, 1);
        return 0;
    }
    static int stop(lua_State* l)
    {
        self(l).sounds->stop(key(l));
        return 0;
    }
    static int distance(lua_State* l)
    {
        const Live& s = self(l);
        const Mat w = s.world.things().world(key(l));
        lua_pushnumber(l, std::sqrt((w[12] - s.actor[0]) * (w[12] - s.actor[0]) + (w[13] - s.actor[1]) * (w[13] - s.actor[1]) + (w[14] - s.actor[2]) * (w[14] - s.actor[2])));
        return 1;
    }
    static int position(lua_State* l)
    {
        const Mat w = self(l).world.things().world(key(l));
        for (size_t i = 12; i < 15; ++i)
            lua_pushnumber(l, w[i]);
        return 3;
    }
    static int push(lua_State* l)
    {
        Live& s = self(l);
        const u32 id = key(l);
        if (Live::Item* i = s.find(id))
        {
            const Mat w = s.world.things().world(id);
            const float v[3] = { float(lua_tonumber(l, 2)), float(lua_tonumber(l, 3)), float(lua_tonumber(l, 4)) };
            const float k = std::max(std::hypot(w[8], w[10]), 1e-5f), x = w[8] / k, z = w[10] / k;
            i->speed[0] += z * v[0] + x * v[2];
            i->speed[1] += v[1];
            i->speed[2] += z * v[2] - x * v[0];
            i->moving = true;
        }
        return 0;
    }
    static int effect(lua_State* l)
    {
        self(l).app.log("эффект: " + text(l, 2));
        return 0;
    }
    static int give(lua_State* l)
    {
        self(l).app.log("игрок получил: " + text(l, 2));
        return 0;
    }
    static int remove(lua_State* l)
    {
        Live& s = self(l);
        const u32 id = key(l);
        s.sounds->stop(id);
        if (Live::Item* i = s.find(id))
            i->gone = true;
        if (Node* n = s.world.things().find(id))
            n->visible = false;
        return 0;
    }
    static void guard(lua_State* l, lua_Debug*) { luaL_error(l, "скрипт слишком долго думает: похоже на бесконечный цикл"); }
};

bool Live::protect(int args, int results, const std::string& where)
{
    lua_sethook(lua, LiveHost::guard, LUA_MASKCOUNT, 20000000);
    const bool good = lua_pcall(lua, args, results, 0) == 0;
    lua_sethook(lua, nullptr, 0, 0);
    if (!good)
    {
        const std::string t = LiveHost::text(lua, -1);
        app.log(t.rfind(where, 0) == 0 ? t : where + ": " + t, 2);
        ++failed;
        lua_pop(lua, 1);
    }
    return good;
}

Live::Live(App& a, HandsWorld& w, std::function<float(const float*, const float*, u32)> r) : app(a), world(w), ray(std::move(r)), sounds(std::make_unique<Sounds>())
{
    world.things_hold(true);
    before = world.things().nodes;
    lua = luaL_newstate();
    if (!lua)
        return;
    luaJIT_setmode(lua, 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF); // иначе бесконечный цикл не прервать
    // Без файлов, системы и ffi: проект мог прийти от кого угодно.
    for (const auto& [name, open] : { std::pair<const char*, lua_CFunction>{ "", luaopen_base }, { LUA_TABLIBNAME, luaopen_table }, { LUA_STRLIBNAME, luaopen_string }, { LUA_MATHLIBNAME, luaopen_math } })
    {
        lua_pushcfunction(lua, open);
        lua_pushstring(lua, name);
        lua_call(lua, 1, 0);
    }
    for (const char* name : { "dofile", "loadfile", "load", "loadstring", "require", "module", "collectgarbage" })
    {
        lua_pushnil(lua);
        lua_setglobal(lua, name);
    }
    lua_newtable(lua);
    for (const auto& [name, f] : { std::pair<const char*, lua_CFunction>{ "log", LiveHost::log }, { "say", LiveHost::say }, { "play", LiveHost::play }, { "stop", LiveHost::stop },
             { "distance", LiveHost::distance }, { "position", LiveHost::position }, { "push", LiveHost::push }, { "effect", LiveHost::effect }, { "give", LiveHost::give }, { "remove", LiveHost::remove } })
    {
        lua_pushlightuserdata(lua, this);
        lua_pushcclosure(lua, f, 1);
        lua_setfield(lua, -2, name);
    }
    lua_setglobal(lua, "host");
    if (luaL_loadbuffer(lua, script_core, std::strlen(script_core), "=sdk_object") || !protect(0, 0, "sdk_object"))
        return;
    for (const Node& n : world.things().nodes)
    {
        if (n.script.empty())
            continue;
        bytes b;
        {
            std::shared_lock guard(app.vfs_lock);
            if (!app.vfs || !app.vfs->read("scripts\\" + n.script + ".script", b))
            {
                app.log("Нет файла scripts\\" + n.script + ".script", 1);
                continue;
            }
        }
        const std::string text = cp1251_to_utf8({ reinterpret_cast<const char*>(b.data()), b.size() });
        if (luaL_loadbuffer(lua, text.data(), text.size(), ("=" + n.script + ".script").c_str()))
        {
            app.log(LiveHost::text(lua, -1), 2);
            ++failed;
            lua_pop(lua, 1);
            continue;
        }
        // Свой стол имён у каждого файла, остальное -- из общего: как в игре.
        lua_newtable(lua);
        lua_newtable(lua);
        lua_getglobal(lua, "_G");
        lua_setfield(lua, -2, "__index");
        lua_setmetatable(lua, -2);
        lua_pushvalue(lua, -1);
        lua_setfenv(lua, -3);
        lua_insert(lua, -2); // стол, функция
        if (!protect(0, 0, n.script + ".script"))
        {
            lua_pop(lua, 1);
            continue;
        }
        Item i;
        i.id = n.id;
        lua_getfield(lua, -1, "use");
        i.has_use = lua_isfunction(lua, -1);
        lua_pop(lua, 1);
        lua_getfield(lua, -1, "tip");
        i.tip = lua_isstring(lua, -1) ? LiveHost::text(lua, -1) : "Использовать";
        lua_pop(lua, 1);
        lua_getglobal(lua, "make");
        lua_pushstring(lua, n.script.c_str());
        lua_pushvalue(lua, -3);
        lua_pushstring(lua, n.name.c_str());
        if (protect(3, 1, n.script))
        {
            lua_pushnumber(lua, n.id);
            lua_setfield(lua, -2, "key");
            i.ref = luaL_ref(lua, LUA_REGISTRYINDEX);
            if (Box box; world.things_model().bounds(world.things(), n.id, box))
                i.foot = world.things().world(n.id)[13] - box.min[1];
            items.push_back(i);
        }
        lua_pop(lua, 1);
    }
}

Live::~Live()
{
    if (lua)
        lua_close(lua);
    if (lost)
        return;
    world.things().nodes = before;
    world.things_hold(false);
    world.things_moved(0);
}

void Live::call(Item& i, const char* what, float value, bool with_value)
{
    lua_getglobal(lua, "call");
    lua_rawgeti(lua, LUA_REGISTRYINDEX, i.ref);
    lua_pushstring(lua, what);
    if (with_value)
        lua_pushnumber(lua, value);
    protect(with_value ? 3 : 2, 0, what);
}

void Live::update(float dt, const float* eye, const float* right)
{
    std::memcpy(actor, eye, 12);
    clock += dt;
    line_left = std::max(0.f, line_left - dt);
    bool moved = false;
    for (size_t k = 0; k < items.size(); ++k)
    {
        if (items[k].gone)
            continue;
        lua_getglobal(lua, "update");
        lua_rawgeti(lua, LUA_REGISTRYINDEX, items[k].ref);
        lua_pushnumber(lua, clock);
        lua_pushnumber(lua, dt);
        protect(3, 0, "update");
        Item& i = items[k];
        moved = moved || i.gone;
        Mat w = world.things().world(i.id);
        const float d[3] = { w[12] - eye[0], w[13] - eye[1], w[14] - eye[2] }, far = std::max(std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), 0.01f);
        sounds->place(i.id, std::min(1.f, 3 / far), std::clamp((d[0] * right[0] + d[1] * right[1] + d[2] * right[2]) / far, -1.f, 1.f) * 0.7f);
        if (!i.moving || i.gone)
            continue;
        i.speed[1] -= 19.62f * dt; // в движке тяжесть двойная, пусть проба прыгает так же
        const float from[3] = { w[12], w[13] - i.foot + 0.3f, w[14] }, down[3] = { 0, -1, 0 };
        for (size_t c = 0; c < 3; ++c)
            w[12 + c] += i.speed[c] * dt;
        const float floor = from[1] - ray(from, down, i.id);
        if (i.speed[1] < 0 && w[13] - i.foot <= floor)
        {
            w[13] = floor + i.foot;
            i.speed[1] = i.speed[1] < -1.5f ? -i.speed[1] * 0.3f : 0;
            i.speed[0] *= 0.6f;
            i.speed[2] *= 0.6f;
            if (i.speed[1] == 0 && std::hypot(i.speed[0], i.speed[2]) < 0.2f)
            {
                i.speed[0] = i.speed[2] = 0;
                i.moving = false;
            }
        }
        world.things().place(i.id, w);
        moved = true;
    }
    if (moved)
        world.things_moved(0);
}

void Live::use(u32 id)
{
    if (Item* i = find(id); i && !i->gone)
        call(*i, "use", 0, false);
}

void Live::hit(u32 id)
{
    if (Item* i = find(id); i && !i->gone)
        call(*i, "hit", 0.5f, true);
}
#else
Live::Live(App& a, HandsWorld& w, std::function<float(const float*, const float*, u32)> r) : app(a), world(w), ray(std::move(r)), sounds(std::make_unique<Sounds>())
{
    app.log("xrSdk собран без LuaJIT: пробовать скрипты можно только в игре", 1);
}
Live::~Live() = default;
void Live::update(float, const float*, const float*) {}
void Live::use(u32) {}
void Live::hit(u32) {}
#endif

Live::Item* Live::find(u32 id)
{
    const auto i = std::find_if(items.begin(), items.end(), [&](const Item& x) { return x.id == id; });
    return i == items.end() ? nullptr : &*i;
}

std::string Live::tip(u32 id)
{
    const Item* i = find(id);
    return i && !i->gone && i->has_use ? i->tip : "";
}

std::vector<std::string> Live::playing() const { return sounds->playing(); }
} // namespace xrsdk
