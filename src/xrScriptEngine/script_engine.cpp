////////////////////////////////////////////////////////////////////////////
//  Module      : script_engine.cpp
//  Created     : 01.04.2004
//  Modified    : 01.04.2004
//  Author      : Dmitriy Iassenev
//  Description : XRay Script Engine
////////////////////////////////////////////////////////////////////////////

#include "pch.hpp"

#include "Common/Noncopyable.hpp"
#include "xrCore/ModuleLookup.hpp"

#include "script_engine.hpp"
#include "script_process.hpp"
#include "script_profiler.hpp"
#include "script_thread.hpp"
#include "BindingsDumper.hpp"
#ifdef USE_DEBUGGER
#include "script_debugger.hpp"
#endif
#ifdef DEBUG
#include "script_thread.hpp"
#endif

#include "xrLuaFix/xrLuaFix.h"

#include <tracy/TracyLua.hpp>

#include <luabind/class_info.hpp>
#include <luabind/detail/ref.hpp>

#include <stdarg.h>
#include <vector>
#include <filesystem>

#if defined(XR_PLATFORM_ANDROID)
#include <luajit.h>
#if defined(XR_PLATFORM_ANDROID)
#if defined(XR_ARCHITECTURE_ARM64)
extern "C" int lj_mcode_pool_usable(void);
#else
static int lj_mcode_pool_usable() { return 0; } // пул есть только в сборке arm64 (lj_mcode.c): на 32 битах JIT выключен
#endif
#endif

#if defined(XR_PLATFORM_ANDROID)
// Скрипты модов читают файлы игры обычным io.open по физическому пути gamedata\..., а на телефоне эти файлы лежат в архивах
// игры или в общей папке модов (бета-тест 28.10, «Повелитель Зоны» ТЧ: tool_info.script -- «info_portions.xml: No such file»,
// вылет при запуске). Если файла по пути нет, берём его из файловой системы движка и отдаём копию из кэша.
static int android_vfs_path(lua_State* L)
{
    const char* path = luaL_checkstring(L, 1);
    xr_string s(path);
    for (char& c : s)
        if (c == '\\')
            c = '/';
    xr_string low = s;
    for (char& c : low)
        c = char(tolower(static_cast<unsigned char>(c)));
    const size_t pos = low.find("/gamedata/");
    if (pos == xr_string::npos)
    {
        lua_pushnil(L);
        return 1;
    }
    xr_string rel = s.substr(pos + 10);
    for (char& c : rel)
        if (c == '/')
            c = '\\';
    string_path full;
    if (!FS.exist(full, "$game_data$", rel.c_str()))
    {
        lua_pushnil(L);
        return 1;
    }
    IReader* r = FS.r_open(full);
    if (!r)
    {
        lua_pushnil(L);
        return 1;
    }
    string_path dir;
    FS.update_path(dir, "$app_data_root$", "vfs_cache\\");
    xr_string flat = rel;
    for (char& c : flat)
        if (c == '\\' || c == '/')
            c = '_';
    xr_string out = xr_string(dir) + flat;
    for (char& c : out)
        if (c == '\\')
            c = '/';
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(out).parent_path(), ec);
    FILE* f = fopen(out.c_str(), "wb");
    bool ok = false;
    if (f)
    {
        ok = fwrite(r->pointer(), 1, size_t(r->length()), f) == size_t(r->length());
        fclose(f);
    }
    FS.r_close(r);
    if (ok)
        lua_pushstring(L, out.c_str());
    else
        lua_pushnil(L);
    return 1;
}
#endif

#endif

Flags32 g_LuaDebug;
int g_LuaDumpDepth = 0;

#define SCRIPT_GLOBAL_NAMESPACE "_G"

static const char* file_header_old = "local function script_name() \
return \"%s\" \
end \
local this = {} \
%s this %s \
setmetatable(this, {__index = " SCRIPT_GLOBAL_NAMESPACE "}) \
setfenv(1, this) ";

static const char* file_header_new = "local function script_name() \
return \"%s\" \
end \
local this = {} \
this." SCRIPT_GLOBAL_NAMESPACE " = " SCRIPT_GLOBAL_NAMESPACE " \
%s this %s \
setfenv(1, this) ";

static const char* file_header = nullptr;

static void* lua_alloc(void* ud, void* ptr, size_t osize, size_t nsize)
{
    (void)ud;
    (void)osize;
    if (nsize == 0)
    {
        xr_free(ptr);
        return nullptr;
    }
    return xr_realloc(ptr, nsize);
}

static void* __cdecl luabind_allocator(void* context, const void* pointer, size_t const size)
{
    if (!size)
    {
        void* non_const_pointer = const_cast<LPVOID>(pointer);
        xr_free(non_const_pointer);
        return nullptr;
    }
    if (!pointer)
    {
        return xr_malloc(size);
    }
    void* non_const_pointer = const_cast<LPVOID>(pointer);
    return xr_realloc(non_const_pointer, size);
}

namespace
{
void LuaJITLogError(lua_State* ls, const char* msg)
{
    const char* info = nullptr;
    if (!lua_isnil(ls, -1))
    {
        info = lua_tostring(ls, -1);
        lua_pop(ls, 1);
    }
    Msg("! LuaJIT: %s (%s)", msg, info ? info : "no info");
}
// tries to execute 'jit'+command
bool RunJITCommand(lua_State* ls, const char* command)
{
    string128 buf;
    xr_strcpy(buf, "jit.");
    xr_strcat(buf, command);
    if (luaL_dostring(ls, buf))
    {
        LuaJITLogError(ls, "Unrecognized command");
        return false;
    }
    return true;
}
}

const char* const CScriptEngine::GlobalNamespace = SCRIPT_GLOBAL_NAMESPACE;
Lock CScriptEngine::stateMapLock;
xr_unordered_map<lua_State*, CScriptEngine*> CScriptEngine::stateMap;

string4096 CScriptEngine::g_ca_stdout;

void CScriptEngine::reinit()
{
    ZoneScoped;
    stateMapLock.Enter();
    stateMap.reserve(32); // 32 lua states should be enough
    stateMapLock.Leave();
    luabind::detail::lua_state_alive_hook() = &CScriptEngine::IsStateAlive;
    luabind::detail::lua_state_epoch_hook() = &CScriptEngine::StateEpoch;
    if (m_virtual_machine)
    {
        if (m_profiler)
            m_profiler->OnDispose(m_virtual_machine);

        lua_close(m_virtual_machine);
        s_stateEpoch.fetch_add(1, std::memory_order_acq_rel);
        UnregisterEngineStates(this);
    }
#if defined(XR_PLATFORM_ANDROID)
    // LuaJIT will not open a state through a caller-supplied allocator here.
    // Verified on device (Adreno 810, arm64, GC64 build): luaL_newstate()
    // succeeds while lua_newstate(lua_alloc, nullptr) returns null, and it is
    // not the allocator itself -- the same failure occurs with a plain
    // realloc()-backed one, and the entropy sources LuaJIT seeds from are
    // fine. The state open fails inside LuaJIT's own protected call.
    //
    // luaL_newstate() uses LuaJIT's bundled allocator, which is the
    // configuration upstream actually tests on 64-bit targets. The cost is
    // that Lua's heap no longer passes through xrMemory, so it stops showing
    // up in the engine's memory statistics. That is a reporting loss, not a
    // correctness one, and worth it to have scripts run at all.
    m_virtual_machine = luaL_newstate();
#else
    m_virtual_machine = lua_newstate(lua_alloc, nullptr);
#endif
    if (!m_virtual_machine)
    {
        Log("! ERROR : Cannot initialize script virtual machine!");
        return;
    }
    RegisterState(m_virtual_machine, this);
    if (strstr(Core.Params, "-_g"))
        file_header = file_header_new;
    else
        file_header = file_header_old;
    scriptBufferSize = 1024 * 1024;
    scriptBuffer = xr_alloc<char>(scriptBufferSize);

    if (m_profiler)
        m_profiler->OnReinit(m_virtual_machine);
}

#if defined(XR_PLATFORM_ANDROID)
// Сколько раз подряд одна и та же ошибка Lua попадает в журнал целиком (со стеком); дальше -- молчим, итоговая
// строка со счётом пишется на 10-м повторе, затем на каждой степени десяти.
bool CScriptEngine::error_repeat_allowed(cpcstr text)
{
    constexpr u32 limit = 10;
    u64 h = 1469598103934665603ull;
    for (const char* p = text; *p; ++p)
        h = (h ^ u8(*p)) * 1099511628211ull;
    if (m_error_counts.size() > 4096)
        m_error_counts.clear();
    const u32 n = ++m_error_counts[h];
    if (n <= limit)
        return true;
    if (n == limit + 1 || n == 100 || n == 1000 || n == 10000 || n == 100000 || n == 1000000)
    {
        char head[161];
        snprintf(head, sizeof head, "%s", text);
        Msg("! [LUA][ERROR] (эта ошибка уже %u раз, повторы скрыты вместе со стеком: %s)", n - 1, head);
    }
    return false;
}

long CScriptEngine::lua_memory_kb() { return m_virtual_machine ? long(lua_gc(lua(), LUA_GCCOUNT, 0)) : -1; }
#endif

void CScriptEngine::print_stack(lua_State* L)
{
    if (L == nullptr)
        L = lua();

    // Frames are logged as errors, and an error line prints the stack, so the frames must not print it again.
    const bool isNested = logReenterability;
    logReenterability = true;

    lua_Debug l_tDebugInfo;
    for (int i = 0; lua_getstack(L, i, &l_tDebugInfo); i++)
    {
        lua_getinfo(L, "nSlu", &l_tDebugInfo);

        if (!xr_strcmp(l_tDebugInfo.what, "C"))
        {
            script_log(LuaMessageType::Error, "%2d : [C  ] %s", i, l_tDebugInfo.name ? l_tDebugInfo.name : "");
        }
        else
        {
            string_path temp;
            if (l_tDebugInfo.name)
                xr_sprintf(temp, "%s(%d)", l_tDebugInfo.name, l_tDebugInfo.linedefined);
            else
                xr_sprintf(temp, "function <%s:%d>", l_tDebugInfo.short_src, l_tDebugInfo.linedefined);

            script_log(LuaMessageType::Error, "%2d : [%3s] %s(%d) : %s", i, l_tDebugInfo.what,
                l_tDebugInfo.short_src, l_tDebugInfo.currentline, temp);
        }

        // Giperion: verbose log
        if (g_LuaDumpDepth > 0)
        {
            script_log(LuaMessageType::Error, "\t Locals: ");
            int VarID = 1;
            pcstr name;

            while ((name = lua_getlocal(L, &l_tDebugInfo, VarID++)) != nullptr)
            {
                luabind::detail::stack_pop pop{ L, 1 };
                log_value(L, name, 1);
            }
        }
        // -Giperion
    }

    logReenterability = isNested;
}

void CScriptEngine::log_value(lua_State* L, pcstr name, int depth)
{
    using namespace luabind::detail;

    string32 tab_buffer{};
    FillMemory(tab_buffer, std::min(int(sizeof(tab_buffer) - 1), depth), '\t');

    string256 value{};
    char colon{ ':' };
    bool log_table{};

    const int ntype = lua_type(L, -1);
    pcstr type = lua_typename(L, ntype);

    switch (ntype)
    {
    case LUA_TNIL:
    case LUA_TFUNCTION:
    case LUA_TTHREAD:
        colon = '\0';
        break;

    case LUA_TNUMBER:
        xr_sprintf(value, "%f", lua_tonumber(L, -1));
        break;

    case LUA_TBOOLEAN:
        xr_sprintf(value, "%s", lua_toboolean(L, -1) ? "true" : "false");
        break;

    case LUA_TSTRING:
        xr_sprintf(value, "%.255s", lua_tostring(L, -1));
        break;

    case LUA_TTABLE:
        if (depth <= g_LuaDumpDepth)
            log_table = true;
        else
            xr_sprintf(value, "[...]");
        break;

    case LUA_TUSERDATA:
        if (const auto* object = get_instance(L, -1))
        {
            if (const auto* rep = object->crep())
            {
                type = rep->name();
                if (depth <= g_LuaDumpDepth)
                {
                    lua_getfenv(L, -1);
                    log_table = true;
                }
                else
                    xr_sprintf(value, "[...]");
                break;
            }
        }
        [[fallthrough]];

    default:
        xr_strcpy(value, "[not available]");
        break;
    }

    script_log(LuaMessageType::Error, "%s %s %s %c %s", tab_buffer, type, name, colon, value);
    if (log_table)
    {
        luabind::table members(luabind::from_stack(L, -1));
        for (luabind::iterator it(members), end; it != end; ++it)
        {
            auto proxy = *it;
            proxy.push(L);
            stack_pop pop{ L, 1 };
            if (lua_iscfunction(L, -1))
                continue;
            log_value(L, lua_tostring(L, -2), depth + 1);
        }

        if (ntype == LUA_TUSERDATA)
            lua_pop(L, 1);
    }
}

bool CScriptEngine::parse_namespace(pcstr caNamespaceName, pstr b, size_t b_size, pstr c, size_t c_size)
{
    *b = 0;
    *c = 0;
    pstr S2;
    STRCONCAT(S2, caNamespaceName);
    pstr S = S2;
    for (int i = 0;; i++)
    {
        if (!xr_strlen(S))
        {
            script_log(LuaMessageType::Error, "the namespace name %s is incorrect!", caNamespaceName);
            return false;
        }
        pstr S1 = strchr(S, '.');
        if (S1)
            *S1 = 0;
        if (i)
            xr_strcat(b, b_size, "{");
        xr_strcat(b, b_size, S);
        xr_strcat(b, b_size, "=");
        if (i)
            xr_strcat(c, c_size, "}");
        if (S1)
            S = ++S1;
        else
            break;
    }
    return true;
}

bool CScriptEngine::load_buffer(
lua_State* L, LPCSTR caBuffer, size_t tSize, LPCSTR caScriptName, LPCSTR caNameSpaceName)
{
    int l_iErrorCode;
    if (caNameSpaceName && xr_strcmp(GlobalNamespace, caNameSpaceName))
    {
        string512 insert, a, b;
        LPCSTR header = file_header;
        if (!parse_namespace(caNameSpaceName, a, sizeof(a), b, sizeof(b)))
            return false;
        xr_sprintf(insert, header, caNameSpaceName, a, b);
        const size_t str_len = xr_strlen(insert);
        const size_t total_size = str_len + tSize;
        if (total_size >= scriptBufferSize)
        {
            scriptBufferSize = total_size;
            scriptBuffer = (char*)xr_realloc(scriptBuffer, scriptBufferSize);
        }
        xr_strcpy(scriptBuffer, total_size, insert);
        CopyMemory(scriptBuffer + str_len, caBuffer, tSize);
        l_iErrorCode = luaL_loadbuffer(L, scriptBuffer, tSize + str_len, caScriptName);
    }
    else
        l_iErrorCode = luaL_loadbuffer(L, caBuffer, tSize, caScriptName);
    if (l_iErrorCode)
    {
        print_output(L, caScriptName, l_iErrorCode);
        on_error(L);
        return false;
    }
    return true;
}

#if defined(XR_PLATFORM_ANDROID)
namespace
{
// Кончается ли текст внутри C-комментария так, как его читает лексер LuaJIT (lj_lex.c, «C-style comments»).
// Тот после «*», за которым не «/», пропускает ещё один символ, и «/** ... /**/» в конце bind_stalker.script
// Тени Чернобыля не закрывается: комментарий тянется до конца файла и съедал бы дописанный ниже вызов.
// Лексер не правится -- иначе ожил бы код после таких «закрытий» в любых скриптах. Строки и Lua-комментарии
// пропускаются, чтобы «/*» внутри них не считалось.
bool ends_in_open_c_comment(const char* s, size_t n)
{
    size_t i = 0;
    const auto skip_long_bracket = [&](size_t open) -> bool // s[open] == '[': «[==[ ... ]==]»
    {
        size_t j = open + 1, eq = 0;
        while (j < n && s[j] == '=')
            ++j, ++eq;
        if (j >= n || s[j] != '[')
            return false;
        for (size_t k = j + 1; k < n; ++k)
        {
            if (s[k] != ']')
                continue;
            size_t m = k + 1, e = 0;
            while (m < n && s[m] == '=')
                ++m, ++e;
            if (e == eq && m < n && s[m] == ']')
            {
                i = m + 1;
                return true;
            }
        }
        i = n;
        return true;
    };
    while (i < n)
    {
        const char c = s[i];
        if (c == '-' && i + 1 < n && s[i + 1] == '-')
        {
            i += 2;
            if (i < n && s[i] == '[' && skip_long_bracket(i))
                continue;
            while (i < n && s[i] != '\n' && s[i] != '\r')
                ++i;
        }
        else if (c == '"' || c == '\'')
        {
            for (++i; i < n && s[i] != c && s[i] != '\n'; ++i)
                if (s[i] == '\\')
                    ++i;
            ++i;
        }
        else if (c == '[' && skip_long_bracket(i))
            continue;
        else if (c == '/' && i + 1 < n && s[i + 1] == '/')
        {
            while (i < n && s[i] != '\n' && s[i] != '\r')
                ++i;
        }
        else if (c == '/' && i + 1 < n && s[i + 1] == '*')
        {
            bool closed = false;
            for (i += 2; i < n && !closed; ++i) // как в lj_lex.c: после «*» без «/» -- ещё шаг
                if (s[i] == '*' && i + 1 < n && s[++i] == '/')
                    closed = true;
            if (!closed)
                return true;
        }
        else
            ++i;
    }
    return false;
}

// Мобильные вставки в скрипты меню -- и в оригинальные, и в модовые.
//
// Меню Clear Sky -- скрипты самой игры, и моды их часто заменяют целиком.
// Прежде мобильное вшивалось в копии этих скриптов, и первый же мод с
// собственным ui_mm_opt_main.script терял вкладку мобильного управления и
// «Моды». Теперь в конец загружаемого скрипта дописывается вызов
// mobile_adapt.<имя>(this) -- он оборачивает методы классов, чей бы скрипт
// ни был (android/gamedata/scripts/mobile_adapt.script), -- а строка версии
// получает приписку Mobile.
bool mobile_adapt(pcstr script_path, const char* text, size_t size, xr_string& out)
{
    pcstr name = script_path;
    for (pcstr p = script_path; *p; ++p)
        if (*p == '\\' || *p == '/')
            name = p + 1;
    string64 base;
    xr_strcpy(base, name);
    if (char* dot = strrchr(base, '.'))
        *dot = 0;
    xr_strlwr(base);

    const bool menu = !xr_strcmp(base, "ui_main_menu") || !xr_strcmp(base, "ui_mp_main");
    const bool options = !xr_strcmp(base, "ui_mm_opt_main") || !xr_strcmp(base, "ui_mm_opt_gameplay") || !xr_strcmp(base, "ui_mm_opt_video") ||
        // «Тень от травы» и «Туман» (mobile_adapt.ui_mm_opt_video_adv, 24.10).
        !xr_strcmp(base, "ui_mm_opt_video_adv") ||
        !xr_strcmp(base, "ui_mm_opt_controls") ||
        // «Повелитель Зоны»: описание предмета (mobile_adapt.zm_dialog).
        !xr_strcmp(base, "zm_dialog") ||
        // «Повелитель Зоны» встроенный: списки предметов дополняются из конфигов (mobile_adapt.zm_tbl).
        !xr_strcmp(base, "zm_tbl") ||
        // «Повелитель Зоны» Тени Чернобыля: исправления мода (mobile_adapt.ui_cheat_dialog) и уборка
        // его переходов-телепортов (mobile_adapt.bind_stalker).
        !xr_strcmp(base, "ui_cheat_dialog") || !xr_strcmp(base, "bind_stalker") ||
        // Faction Commander: файл настроек (mobile_adapt.faction_commander_ui).
        !xr_strcmp(base, "faction_commander_ui") ||
        // Журнал анекдотов у костра (mobile_adapt.xr_sound): ловим «смех без анекдота».
        !xr_strcmp(base, "xr_sound") || !xr_strcmp(base, "sound_manager") ||
        // Вступительная сцена «Болота»: герой сразу ложится (mobile_adapt.xr_logic).
        !xr_strcmp(base, "xr_logic") ||
        // Раненые (Лиманск): порог «20|...» не срабатывал на здоровье 0.2 (mobile_adapt.xr_wounded).
        !xr_strcmp(base, "xr_wounded") ||
        // Динамическая музыка: враги, ушедшие из боя, держали её вечно (mobile_adapt.xrs_dyn_music).
        !xr_strcmp(base, "xrs_dyn_music") ||
        // «Путь во мгле»: диалог Колязина зовёт spawn_escape.spawn_esc_army_npc_stepan, которой в моде нет
        // (mobile_adapt.spawn_escape).
        !xr_strcmp(base, "spawn_escape") ||
        // «Путь во мгле»: бесконечный цикл случайного набора предметов тайника (mobile_adapt.xr_effects).
        !xr_strcmp(base, "xr_effects");
    if (!menu && !options)
        return false;

    out.assign(text, size);
    // Дописанный ниже вызов не должен оказаться внутри незакрытого C-комментария (bind_stalker.script ТЧ).
    if (ends_in_open_c_comment(out.data(), out.size()))
        out += "\n\n*/";
    if (menu)
    {
        // _ver:SetText("ver. " .. mm:GetGSVer()) -- сама версия не трогается:
        // по ней сверяются серверы.
        constexpr pcstr from = "mm:GetGSVer())";
        constexpr pcstr to = "mm:GetGSVer() .. \" Mobile\")";
        for (size_t at = out.find(from); at != xr_string::npos; at = out.find(from, at))
        {
            const size_t line = out.rfind('\n', at);
            const xr_string head = out.substr(line == xr_string::npos ? 0 : line, at - (line == xr_string::npos ? 0 : line));
            if (head.find("SetText") != xr_string::npos && out.compare(at, xr_strlen(to), to) != 0)
            {
                out.replace(at, xr_strlen(from), to);
                at += xr_strlen(to);
            }
            else
                at += xr_strlen(from);
        }
        // Главное меню: кнопка «Повелитель Зоны», если мод установлен.
        if (!xr_strcmp(base, "ui_main_menu"))
            out += "\nif is_touch_input ~= nil and mobile_adapt ~= nil then mobile_adapt.ui_main_menu(this) end\n";
    }
    else
    {
        // Только если правка для этого скрипта есть: иначе mobile_adapt.<имя> через __index находил в _G сам модуль
        // (bind_stalker в Зове Припяти) и звал таблицу -- «attempt to call field 'bind_stalker'» в каждом журнале.
        out += "\nif is_touch_input ~= nil and mobile_adapt ~= nil and type(rawget(mobile_adapt, '";
        out += base;
        out += "')) == 'function' then mobile_adapt.";
        out += base;
        out += "(this) end\n";
    }
    return true;
}
} // namespace
#endif

namespace
{
// Правки скриптов Тени Чернобыля под отличия движка. Правка срабатывает, только если в скрипте
// есть точная подстрока, так что скрипты других игр и моды её не затрагивают.
//
// task_manager.script: при записи "нет цели" пишется w_u32(-1), а при чтении проверяется
// ~= -1. В оригинале r_u32 отдавал число со знаком, здесь -- без знака (4294967295), поэтому
// пустая цель считалась настоящей, и загрузка сохранения падала на alife():object(...).
#if defined(XR_PLATFORM_ANDROID)
// К116. has_alife_info(имя) -- проверка сюжетной метки, её зовёт каждое условие логики НПС и предметов. В скрипте это два
// вызова через luabind; вместо них одна функция движка с тем же ответом. Только если текст функции -- оригинальный: своя
// версия мода остаётся как есть.
bool soc_native_info(xr_string& out)
{
    constexpr pcstr head = "function has_alife_info(info_id)";
    constexpr pcstr original = "localaa=alife()ifaa==nilthenreturnfalseendreturnaa:has_info(0,info_id)end";
    const size_t from = out.find(head);
    if (from == xr_string::npos)
        return false;
    size_t at = from + xr_strlen(head);
    for (pcstr want = original; *want;)
    {
        if (at >= out.size())
            return false;
        const char c = out[at];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
            ++at;
        else if (c == '-' && at + 1 < out.size() && out[at + 1] == '-' && out.compare(at, 4, "--[[") != 0)
            while (at < out.size() && out[at] != '\n')
                ++at;
        else if (c == *want)
            ++at, ++want;
        else
            return false;
    }
    const xr_string body = out.substr(from + xr_strlen(head), at - from - xr_strlen(head));
    out.replace(from, at - from, "has_alife_info = xr_has_alife_info or function(info_id)" + body);
    return true;
}
#endif

bool soc_script_compat(pcstr script_path, const char* text, size_t size, xr_string& out)
{
    pcstr name = script_path;
    for (pcstr p = script_path; *p; ++p)
        if (*p == '\\' || *p == '/')
            name = p + 1;
    string64 base;
    xr_strcpy(base, name);
    if (char* dot = strrchr(base, '.'))
        *dot = 0;
    xr_strlwr(base);

#if defined(XR_PLATFORM_ANDROID)
    if (!xr_strcmp(base, "_g"))
    {
        // printf оригинала собирает строку, а log() её никуда не пишет: на каждый вызов -- работа и мусор для сборщика.
        // Меняется только эта точная строка; printf мода, который пишет сам, остаётся как есть.
        constexpr pcstr head = "function printf(fmt,...)";
        constexpr pcstr body = "log(string.format(fmt,...))";
        out.assign(text, size);
        const size_t fn = out.find(head);
        const size_t at = fn == xr_string::npos ? fn : out.find(body, fn);
        bool changed = false;
        if (at != xr_string::npos && out.find_first_not_of(" \t\r\n", fn + xr_strlen(head)) == at)
        {
            out.erase(at, xr_strlen(body));
            changed = true;
        }
        changed |= soc_native_info(out);
        return changed;
    }
#endif
    if (!xr_strcmp(base, "dialog_manager"))
    {
        // Запомненная фраза не нашлась в таблице: оригинал нарочно ломал скрипт (local a = lll.phrase + 1), и ошибка
        // роняла игру при разговоре с раненым на Свалке и в других диалогах (бета-тест 26.10). Теперь память о фразе
        // просто сбрасывается, фраза считается недоступной.
        constexpr pcstr bad_line = "local a = lll.phrase + 1";
        constexpr pcstr call = "local value, number = calculate_predicate(npc, ttt )";
        out.assign(text, size);
        bool changed = false;
        size_t at = out.find(bad_line);
        if (at != xr_string::npos)
        {
            out.replace(at, xr_strlen(bad_line), "sel_tbl[npc:id()] = nil");
            changed = true;
        }
        at = out.find(call);
        if (at != xr_string::npos)
        {
            out.replace(at, xr_strlen(call),
                "local value, number = false, 0 if ttt ~= nil then value, number = calculate_predicate(npc, ttt) end");
            changed = true;
        }
        return changed;
    }
    if (xr_strcmp(base, "task_manager") != 0)
        return false;

    constexpr pcstr from = "if self.task_info[id].type == \"defend_lager\" then";
    constexpr pcstr to = "if self.task_info[id].type == \"defend_lager\" and self.task_info[id].selected_target"
                         " and self.task_info[id].selected_target ~= 4294967295"
                         " and alife():object(self.task_info[id].selected_target) then";
    out.assign(text, size);
    const size_t at = out.find(from);
    if (at == xr_string::npos)
        return false;
    out.replace(at, xr_strlen(from), to);
    return true;
}
} // namespace

bool CScriptEngine::do_file(LPCSTR caScriptName, LPCSTR caNameSpaceName)
{
    int start = lua_gettop(lua());
    string_path l_caLuaFileName;
    IReader* l_tpFileReader = FS.r_open(caScriptName);
    if (!l_tpFileReader)
    {
        script_log(LuaMessageType::Error, "Cannot open file \"%s\"", caScriptName);
        return false;
    }
    strconcat(sizeof(l_caLuaFileName), l_caLuaFileName, "@", caScriptName);
    LPCSTR script_text = static_cast<LPCSTR>(l_tpFileReader->pointer());
    size_t script_size = l_tpFileReader->length();
    // xrMPE: рядом со скриптом может лежать «X.dscript» -- его текст дописывается в конец «X.script» одним блоком
    // (функции перекрывают прежние, а локальные переменные скрипта видны в дописанной части).
    xr_string with_dscript;
    if (const size_t name_len = xr_strlen(caScriptName);
        name_len > 7 && 0 == xr_strcmp(caScriptName + name_len - 7, ".script"))
    {
        string_path dscript_name;
        xr_strcpy(dscript_name, caScriptName);
        dscript_name[name_len - 7] = 0;
        xr_strcat(dscript_name, ".dscript");
        if (FS.exist(dscript_name))
        {
            if (IReader* d = FS.r_open(dscript_name))
            {
                with_dscript.assign(script_text, script_size);
                with_dscript += "\n";
                with_dscript.append(static_cast<LPCSTR>(d->pointer()), d->length());
                FS.r_close(d);
                script_text = with_dscript.c_str();
                script_size = with_dscript.size();
                Msg("* DScript: %s дополнен", caScriptName);
            }
        }
    }
    // Правки скриптов Тени Чернобыля под отличия движка.
    xr_string compat;
    if (soc_script_compat(caScriptName, script_text, script_size, compat))
    {
        script_text = compat.c_str();
        script_size = compat.size();
    }
#if defined(XR_PLATFORM_ANDROID)
    xr_string adapted;
    if (mobile_adapt(caScriptName, script_text, script_size, adapted))
    {
        script_text = adapted.c_str();
        script_size = adapted.size();
    }
#endif
    if (!load_buffer(lua(), script_text, script_size, l_caLuaFileName, caNameSpaceName))
    {
        // VERIFY(lua_gettop(lua())>=4);
        // lua_pop(lua(), 4);
        // VERIFY(lua_gettop(lua())==start-3);
        lua_settop(lua(), start);
        FS.r_close(l_tpFileReader);
        return false;
    }
    FS.r_close(l_tpFileReader);
    int errFuncId = -1;
#ifdef USE_DEBUGGER
    if (debugger())
        errFuncId = debugger()->PrepareLua(lua());
#endif
    if (0) //.
    {
        for (int i = 0; lua_type(lua(), -i - 1); i++)
            Msg("%2d : %s", -i - 1, lua_typename(lua(), lua_type(lua(), -i - 1)));
    }
    // because that's the first and the only call of the main chunk - there is no point to compile it
    // luaJIT_setmode(lua(), 0, LUAJIT_MODE_ENGINE|LUAJIT_MODE_OFF); // Oles
    int l_iErrorCode = lua_pcall(lua(), 0, 0, (-1 == errFuncId) ? 0 : errFuncId); // new_Andy
// luaJIT_setmode(lua(), 0, LUAJIT_MODE_ENGINE|LUAJIT_MODE_ON); // Oles
#ifdef USE_DEBUGGER
    if (debugger())
        debugger()->UnPrepareLua(lua(), errFuncId);
#endif
    if (l_iErrorCode)
    {
        print_output(lua(), caScriptName, l_iErrorCode);
        on_error(lua());
        lua_settop(lua(), start);
        return false;
    }
    return true;
}

bool CScriptEngine::load_file_into_namespace(LPCSTR caScriptName, LPCSTR caNamespaceName)
{
#if defined(XR_PLATFORM_ANDROID)
    xr_mark_cur(2, caScriptName);
#endif
    int start = lua_gettop(lua());
    if (!do_file(caScriptName, caNamespaceName))
    {
        lua_settop(lua(), start);
        return false;
    }
    VERIFY(lua_gettop(lua()) == start);
    return true;
}

bool CScriptEngine::namespace_loaded(LPCSTR name, bool remove_from_stack)
{
    [[maybe_unused]] int start = lua_gettop(lua());

    lua_pushstring(lua(), GlobalNamespace);
    lua_rawget(lua(), LUA_GLOBALSINDEX);
    if (!lua_istable(lua(), -1))
    {
        // globals["_G"] не таблица (11.11, ТЧ, jump_to_level: SIGSEGV в lua_rawget по не-таблице; по скриптам и движку
        // _G нигде не присваивается -- похоже на порчу состояния Lua). Само пространство «_G» -- это таблица глобалов.
        Msg("! Lua: globals._G не таблица (тип %s) -- берём таблицу глобалов", lua_typename(lua(), lua_type(lua(), -1)));
        lua_pop(lua(), 1);
        lua_pushvalue(lua(), LUA_GLOBALSINDEX);
    }
    string256 S2 = { 0 };
    xr_strcpy(S2, name);
    pstr S = S2;
    for (;;)
    {
        if (!xr_strlen(S))
        {
            VERIFY(lua_gettop(lua()) >= 1);
            lua_pop(lua(), 1);
            VERIFY(start == lua_gettop(lua()));
            return false;
        }
        pstr S1 = strchr(S, '.');
        if (S1)
            *S1 = 0;
        lua_pushstring(lua(), S);
        lua_rawget(lua(), -2);
        if (lua_isnil(lua(), -1))
        {
            // lua_settop(lua(), 0);
            VERIFY(lua_gettop(lua()) >= 2);
            lua_pop(lua(), 2);
            VERIFY(start == lua_gettop(lua()));
            return false; // there is no namespace!
        }
        else if (!lua_istable(lua(), -1) && 0 == xr_strcmp(S, GlobalNamespace))
        {
            // «_G._G» -- не таблица (ТЧ, jump_to_level, 11.11: один раз за сеанс, повторить не удалось; ни скрипты игры, ни наши
            // не присваивают _G). Само пространство имён _G -- это глобальная таблица, которую мы уже держим на стеке:
            // пропускаем звено вместо вылета и пишем в журнал.
            Msg("! Lua: поле _G._G не таблица (тип %s) -- звено пропущено", lua_typename(lua(), lua_type(lua(), -1)));
            lua_pop(lua(), 1);
            lua_pushvalue(lua(), -1); // как после обычного шага: [..., родитель, «потомок» = тот же _G], ниже remove(-2)
        }
        else if (!lua_istable(lua(), -1))
        {
            // lua_settop(lua(), 0);
            VERIFY(lua_gettop(lua()) >= 1);
            lua_pop(lua(), 1);
            VERIFY(start == lua_gettop(lua()));
            FATAL(" Error : the namespace name is already being used by the non-table object!\n");
            return false;
        }
        lua_remove(lua(), -2);
        if (S1)
            S = ++S1;
        else
            break;
    }
    if (!remove_from_stack)
        VERIFY(lua_gettop(lua()) == start + 1);
    else
    {
        VERIFY(lua_gettop(lua()) >= 1);
        lua_pop(lua(), 1);
        VERIFY(lua_gettop(lua()) == start);
    }
    return true;
}

bool CScriptEngine::object(LPCSTR identifier, int type)
{
    [[maybe_unused]] int start = lua_gettop(lua());

    // Таблица пространства имён -- на вершине стека. Раньше она перебиралась целиком (lua_next по всем глобалам с
    // lua_tostring на каждом ключе) при каждой проверке «есть ли такая функция», а движок спрашивает об этом на каждый
    // объект (on_unregister при выгрузке уровня: 600+ мс), удар, клавишу и обновление НПС. Прямой поиск по ключу -- то же
    // самое (lua_next тоже не смотрит метатаблицы), но за один обращение к таблице.
    lua_pushstring(lua(), identifier);
    lua_rawget(lua(), -2);
    const bool found = lua_type(lua(), -1) == type;
    lua_pop(lua(), 2); // значение и таблица: как и раньше, таблица со стека снимается
    VERIFY(lua_gettop(lua()) == start - 1);
    return found;
}

bool CScriptEngine::object(LPCSTR namespace_name, LPCSTR identifier, int type)
{
    [[maybe_unused]] int start = lua_gettop(lua());

    if (xr_strlen(namespace_name) && !namespace_loaded(namespace_name, false))
    {
        VERIFY(lua_gettop(lua()) == start);
        return false;
    }
    bool result = object(identifier, type);
    VERIFY(lua_gettop(lua()) == start);
    return result;
}

luabind::object CScriptEngine::name_space(LPCSTR namespace_name)
{
    string256 S1 = { 0 };
    xr_strcpy(S1, namespace_name);
    pstr S = S1;
    luabind::object lua_namespace = luabind::globals(lua());
    for (;;)
    {
        if (!xr_strlen(S))
            return lua_namespace;
        pstr I = strchr(S, '.');
        if (!I)
            return lua_namespace[(const char*)S];
        *I = 0;
        lua_namespace = lua_namespace[(const char*)S];
        S = I + 1;
    }
}

// Диагностика ошибок скриптов (мод/игра): в журнале только «файл:строка: сообщение», самой строки кода нет, и по отчёту
// игрока нельзя понять, чего скрипту не хватает в движке (нужно было открывать мод). Печатаем строку исходника (и соседние)
// один раз на каждую пару файл:строка.
static void log_script_error_source(pcstr message)
{
    if (!message)
        return;
    static std::vector<xr_string> reported;
    static size_t total = 0;
    if (total >= 40)
        return;
    pcstr ext = strstr(message, ".script:");
    if (!ext)
        return;
    pcstr num = ext + 8;
    if (*num < '0' || *num > '9')
        return;
    const int line_no = atoi(num);
    pcstr begin = ext;
    while (begin > message && begin[-1] != '\\' && begin[-1] != '/' && begin[-1] != ' ')
        --begin;
    string256 name = {};
    const size_t name_len = size_t(ext - begin);
    if (!name_len || name_len >= sizeof(name) - 8)
        return;
    memcpy(name, begin, name_len);
    xr_string key = xr_string(name) + ":" + std::to_string(line_no).c_str();
    for (const auto& k : reported)
        if (k == key)
            return;
    reported.push_back(key);
    ++total;
    string_path path;
    xr_strcat(name, ".script");
    FS.update_path(path, "$game_scripts$", name);
    if (!FS.exist(path))
        return;
    IReader* r = FS.r_open(path);
    if (!r)
        return;
    const char* data = static_cast<const char*>(r->pointer());
    const size_t len = size_t(r->length());
    int cur = 1;
    size_t pos = 0;
    while (pos <= len && cur <= line_no + 1)
    {
        size_t end = pos;
        while (end < len && data[end] != '\n')
            ++end;
        if (cur >= line_no - 1 && cur <= line_no + 1)
        {
            string512 buf = {};
            size_t n = end - pos;
            if (n > 0 && data[pos + n - 1] == '\r')
                --n;
            if (n > sizeof(buf) - 1)
                n = sizeof(buf) - 1;
            memcpy(buf, data + pos, n);
            Msg("! [LUA] исходник %s:%d%s | %s", name, cur, cur == line_no ? " <<<" : "    ", buf);
        }
        if (end >= len)
            break;
        pos = end + 1;
        ++cur;
    }
    FS.r_close(r);
}

bool CScriptEngine::print_output(lua_State* L, pcstr caScriptFileName, int errorCode, pcstr caErrorText)
{
    CScriptEngine* scriptEngine = GetInstance(L);
    VERIFY(scriptEngine);

    if (caErrorText)
    {
        const auto [logHeader, luaLogHeader] = get_message_headers(LuaMessageType::Error);
        Msg("%sSCRIPT ERROR: %s\n", logHeader, caErrorText);
    }

    // Error handlers call this with the error message on top of the stack.
    const pcstr S = lua_gettop(L) > 0 && lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;

    if (errorCode)
        print_error(L, errorCode, S);

    if (!S)
        return false;

    if (!xr_strcmp(S, "cannot resume dead coroutine"))
    {
        VERIFY2("Please do not return any values from main!!!", caScriptFileName);
#if defined(USE_DEBUGGER)
        if (scriptEngine->debugger() && scriptEngine->debugger()->Active())
        {
            scriptEngine->debugger()->Write(S);
            scriptEngine->debugger()->ErrorBreak();
        }
#endif
    }
    else
    {
        if (!errorCode)
            scriptEngine->script_log(LuaMessageType::Info, "Output from %s", caScriptFileName);
        else
            log_script_error_source(S);
#if defined(USE_DEBUGGER)
        if (scriptEngine->debugger() && scriptEngine->debugger()->Active())
        {
            scriptEngine->debugger()->Write(S);
            scriptEngine->debugger()->ErrorBreak();
        }
#endif
    }

    return true;
}

void CScriptEngine::print_error(lua_State* L, int iErrorCode, pcstr message)
{
    CScriptEngine* scriptEngine = GetInstance(L);
    VERIFY(scriptEngine);
    if (!scriptEngine)
    {
        // Ошибка в вызове из другого потока Lua: движок не найден -- без этой проверки игра вылетала на ошибке
        // скрипта (обработчик кнопки окна «Повелитель Зоны» без владельца), вместо записи в журнал.
        Msg("! [LUA] SCRIPT ERROR (code %d, state without engine)", iErrorCode);
        return;
    }

    pcstr header = nullptr;

    switch (iErrorCode)
    {
    case LUA_ERRRUN:
        header = "SCRIPT RUNTIME ERROR";
        break;
    case LUA_ERRMEM:
        header = "SCRIPT ERROR (memory allocation)";
        break;
    case LUA_ERRERR:
        header = "SCRIPT ERROR (while running the error handler function)";
        break;
    case LUA_ERRFILE:
        header = "SCRIPT ERROR (while running file)";
        break;
    case LUA_ERRSYNTAX:
        header = "SCRIPT SYNTAX ERROR";
        break;
    case LUA_YIELD:
        scriptEngine->script_log(LuaMessageType::Info, "Thread is yielded");
        return;
    default: NODEFAULT;
    }

    if (message)
        scriptEngine->script_log(LuaMessageType::Error, "%s: %s", header, message);
    else
        scriptEngine->script_log(LuaMessageType::Error, "%s", header);
}

void CScriptEngine::flush_log()
{
    string_path log_file_name;
    strconcat(sizeof(log_file_name), log_file_name, Core.ApplicationName, "_", Core.UserName, "_lua.log");
    FS.update_path(log_file_name, "$logs$", log_file_name);
    m_output.save_to(log_file_name);
}

CScriptEngine::CScriptEngine(bool is_editor, bool is_with_profiler)
{
    luabind::allocator = &luabind_allocator;
    luabind::allocator_context = nullptr;
    m_current_thread = nullptr;
    m_virtual_machine = nullptr;
    m_profiler = is_with_profiler && !is_editor ? xr_new<CScriptProfiler>(this) : nullptr;
    m_stack_level = 0;
    m_reload_modules = false;
    m_last_no_file_length = 0;
    *m_last_no_file = 0;
#ifdef USE_DEBUGGER
#ifndef USE_LUA_STUDIO
    static_assert(false, "Do not define USE_LUA_STUDIO macro without USE_DEBUGGER macro");
    m_scriptDebugger = nullptr;
    restartDebugger();
#endif
#endif
    m_is_editor = is_editor;
}

#if defined(XR_PLATFORM_ANDROID)
static CScriptEngine* g_crashLuaEngine = nullptr;
#endif

CScriptEngine::~CScriptEngine()
{
#if defined(XR_PLATFORM_ANDROID)
    if (g_crashLuaEngine == this)
        g_crashLuaEngine = nullptr;
#endif
    if (m_profiler)
    {
        if (m_virtual_machine)
            m_profiler->OnDispose(m_virtual_machine);

        xr_delete(m_profiler);
    }

    if (m_virtual_machine)
    {
        lua_close(m_virtual_machine);
        s_stateEpoch.fetch_add(1, std::memory_order_acq_rel);
        UnregisterEngineStates(this);
    }
    while (!m_script_processes.empty())
        remove_script_process(m_script_processes.begin()->first);
#ifdef DEBUG
    flush_log();
#endif
#ifdef USE_DEBUGGER
    xr_delete(m_scriptDebugger);
#endif
    if (scriptBuffer)
        xr_free(scriptBuffer);
}

void CScriptEngine::unload()
{
    lua_settop(lua(), m_stack_level);
    m_last_no_file_length = 0;
    *m_last_no_file = 0;
#if defined(XR_PLATFORM_ANDROID)
    m_no_files.clear();
    m_error_counts.clear();
    m_script_failures.clear();
#endif
}

int CScriptEngine::lua_panic(lua_State* L)
{
    print_output(L, "", LUA_ERRRUN, "PANIC");
    FATAL("Lua panic");
    return 0;
}

#if defined(XR_PLATFORM_ANDROID)
// Одна и та же ошибка скрипта (каждый кадр из колбэка) в журнал пишется не больше пяти раз, дальше -- молча.
static bool android_lua_error_is_quiet(lua_State* L)
{
    const char* msg = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
    u32 h = 2166136261u;
    for (const char* c = msg; *c; ++c)
        h = (h ^ u8(*c)) * 16777619u;
    static xr_map<u32, int> seen;
    return ++seen[h] > 5;
}
#endif

void CScriptEngine::lua_error(lua_State* L)
{
#if defined(XR_PLATFORM_ANDROID)
    // Ошибка скрипта (диалог, колбэк, условие) -- запись в журнале и дальше, а не вылет всей игры из-за одной строки
    // чужого скрипта (бетатестеры, 25.10: task_manager ТЧ 1.0004, pda.script, ui_god_dialog). Функция вернёт то, что
    // получится из сообщения об ошибке (ложь/ноль/пустое); ошибки самого движка (R_ASSERT) по-прежнему фатальны.
    if (!android_lua_error_is_quiet(L))
    {
        print_output(L, "", LUA_ERRRUN);
        on_error(L);
        Msg("! Lua: ошибка скрипта проигнорирована");
    }
    return;
#else
    print_output(L, "", LUA_ERRRUN);
    on_error(L);

#if !XRAY_EXCEPTIONS
    xrDebug::Fatal(DEBUG_INFO, "LUA error: %s", lua_tostring(L, -1));
#else
    throw lua_tostring(L, -1);
#endif
#endif
}

int CScriptEngine::lua_pcall_failed(lua_State* L)
{
#if defined(XR_PLATFORM_ANDROID)
    if (!android_lua_error_is_quiet(L))
    {
        print_output(L, "", LUA_ERRRUN);
        on_error(L);
    }
    return 1; // сообщение об ошибке остаётся результатом pcall; окна ошибки на телефоне нет
#endif
    print_output(L, "", LUA_ERRRUN);
    on_error(L);

    luabind::detail::stack_pop pop{ L, lua_isstring(L, -1) ? 1 : 0 };

    if (xrDebug::WouldShowErrorMessage())
    {
        const auto err = lua_tostring(L, -1);

        static bool ignoreAlways;
        const auto result = xrDebug::Fail(ignoreAlways, DEBUG_INFO, "LUA error", err);

        if (result == AssertionResult::tryAgain || result == AssertionResult::ignore)
            return LUA_OK;
    }

    return LUA_ERRRUN;
}

#if !XRAY_EXCEPTIONS
void CScriptEngine::lua_cast_failed(lua_State* L, const luabind::type_id& info)
{
    string128 buf;
    xr_sprintf(buf, "cannot cast lua value to %s", info.name());
    print_output(L, "", LUA_ERRRUN, buf);
    xrDebug::Fatal(DEBUG_INFO, "LUA error: cannot cast lua value to %s", info.name());
}
#endif

void CScriptEngine::setup_callbacks()
{
#ifdef USE_DEBUGGER
    if (debugger())
        debugger()->PrepareLuaBind();

    if (!debugger() || !debugger()->Active())
#endif
    {
#if !XRAY_EXCEPTIONS || defined(XR_PLATFORM_ANDROID)
        // Android: luabind собран без исключений, и без обратного вызова ошибка Lua в функции, вызванной из C++ (колбэк
        // объекта: net_Spawn, условие, действие), заканчивалась std::terminate -- вылетом всей игры («terminate: вызван
        // без исключения»; ЗП, мод CGIM 2, level_weathers.script, бета-тест 28.10). Обратный вызов пишет ошибку в
        // журнал и возвращает управление (CScriptEngine::lua_error, ветка Android).
        luabind::set_error_callback(CScriptEngine::lua_error);
#endif

        luabind::set_pcall_callback([](lua_State* L) { lua_pushcfunction(L, CScriptEngine::lua_pcall_failed); });
    }
#if !XRAY_EXCEPTIONS
    luabind::set_cast_failed_callback(CScriptEngine::lua_cast_failed);
#endif
    lua_atpanic(lua(), CScriptEngine::lua_panic);
}

void CScriptEngine::lua_hook_call(lua_State* L, lua_Debug* dbg)
{
    CScriptEngine* scriptEngine = GetInstance(L);
    VERIFY(scriptEngine);

#ifdef DEBUG
    if (scriptEngine->current_thread())
        scriptEngine->current_thread()->script_hook(L, dbg);
#endif

    if (scriptEngine->m_profiler)
        scriptEngine->m_profiler->OnLuaHookCall(L, dbg);
}

int CScriptEngine::auto_load(lua_State* L)
{
    if (lua_gettop(L) < 2 || !lua_istable(L, 1) || !lua_isstring(L, 2))
    {
        lua_pushnil(L);
        return 1;
    }
    CScriptEngine* scriptEngine = GetInstance(L);
    VERIFY(scriptEngine);
    scriptEngine->process_file_if_exists(lua_tostring(L, 2), false);
    lua_rawget(L, 1);
    return 1;
}

void CScriptEngine::setup_auto_load()
{
    luaL_newmetatable(lua(), "XRAY_AutoLoadMetaTable");
    lua_pushstring(lua(), "__index");
    lua_pushcfunction(lua(), CScriptEngine::auto_load);
    lua_settable(lua(), -3);
    lua_pushstring(lua(), GlobalNamespace);
    lua_gettable(lua(), LUA_GLOBALSINDEX);
    luaL_getmetatable(lua(), "XRAY_AutoLoadMetaTable");
    lua_setmetatable(lua(), -2);
    //. ??????????
    // lua_settop(lua(), 0);
}

// initialize lua standard library functions
struct luajit
{
    static void open_lib(lua_State* L, pcstr module_name, lua_CFunction function)
    {
        lua_pushcfunction(L, function);
        lua_pushstring(L, module_name);
        lua_call(L, 1, 0);
    }

    static void allow_escape_sequences(bool allowed)
    {
        lj_allow_escape_sequences(allowed ? 1 : 0);
    }
};

#if defined(XR_PLATFORM_ANDROID)
// Стек Lua в журнал вылета (7.12): во время работы ничего не стоит, читается только при падении.

static void crash_dump_lua_state(int fd, const char* title, lua_State* L)
{
    if (!L)
        return;
    char line[320];
    int len = snprintf(line, sizeof line, "    --- Lua: %s ---\n", title);
    (void)!::write(fd, line, size_t(len));
    lua_Debug d;
    for (int i = 0; i < 14 && lua_getstack(L, i, &d); ++i)
    {
        lua_getinfo(L, "nSl", &d);
        len = snprintf(line, sizeof line, "    %2d [%s] %s:%d %s\n", i, d.what ? d.what : "?",
            d.short_src[0] ? d.short_src : "?", d.currentline, d.name ? d.name : "");
        if (len > 0)
            (void)!::write(fd, line, size_t(len < int(sizeof line) ? len : int(sizeof line) - 1));
    }
}

static void crash_dump_lua(int fd)
{
    CScriptEngine* e = g_crashLuaEngine;
    if (!e)
        return;
    if (CScriptThread* t = e->current_thread())
    {
        char title[160];
        snprintf(title, sizeof title, "скрипт %s", t->script_name().c_str());
        crash_dump_lua_state(fd, title, t->lua());
    }
    crash_dump_lua_state(fd, "главное состояние", e->lua());
}
#endif

void CScriptEngine::init(export_func exporter, bool loadGlobalNamespace)
{
    ZoneScoped;
#if defined(XR_PLATFORM_ANDROID)
    g_crashLuaEngine = this;
    xr_set_crash_context(crash_dump_lua);
#endif

    reinit();
    luabind::open(lua());

    // Workarounds to preserve backwards compatibility with game scripts
    {
        const bool nilConversion =
            pSettingsOpenXRay->read_if_exists<bool>("lua_scripting", "allow_nil_conversion", true);

        luabind::allow_nil_conversion(nilConversion);
        luabind::disable_super_deprecation();

        const bool escapeSequences =
            pSettingsOpenXRay->read_if_exists<bool>("lua_scripting", "allow_escape_sequences", false);
        luajit::allow_escape_sequences(escapeSequences);
    }

    luabind::bind_class_info(lua());
    setup_callbacks();
    if (exporter)
        exporter(lua());
#if defined(XR_PLATFORM_ANDROID)
    // Моды ТЧ (_win_info, «Повелитель Зоны» и др.) создают поле ввода как CUIEditBoxEx -- в оригинальном ТЧ класс так
    // назывался; у OpenXRay он CUIEditBox. Без имени мод падал при открытии окна (Redmi 13C, 25.10).
    luaL_dostring(lua(), "if CUIEditBoxEx == nil and CUIEditBox ~= nil then CUIEditBoxEx = CUIEditBox end");
#endif
    if (std::strstr(Core.Params, "-dump_bindings") && !bindingsDumped)
    {
        bindingsDumped = true;
        static int dumpId = 1;
        string_path filePath;
        xr_sprintf(filePath, "ScriptBindings_%d.txt", dumpId++);
        FS.update_path(filePath, "$app_data_root$", filePath);
        IWriter* writer = FS.w_open(filePath);
        BindingsDumper dumper;
        BindingsDumper::Options options = {};
        options.ShiftWidth = 4;
        options.IgnoreDerived = true;
        options.StripThis = true;
        dumper.Dump(lua(), writer, options);
        FS.w_close(writer);
    }

    luajit::open_lib(lua(), "", luaopen_base);
    luajit::open_lib(lua(), LUA_LOADLIBNAME, luaopen_package);
    luajit::open_lib(lua(), LUA_TABLIBNAME, luaopen_table);
    luajit::open_lib(lua(), LUA_IOLIBNAME, luaopen_io);
    luajit::open_lib(lua(), LUA_OSLIBNAME, luaopen_os);
    luajit::open_lib(lua(), LUA_MATHLIBNAME, luaopen_math);
    luajit::open_lib(lua(), LUA_STRLIBNAME, luaopen_string);
    luajit::open_lib(lua(), LUA_BITLIBNAME, luaopen_bit);
    luajit::open_lib(lua(), LUA_FFILIBNAME, luaopen_ffi);
#ifndef MASTER_GOLD
    luajit::open_lib(lua(), LUA_DBLIBNAME, luaopen_debug);
#endif

    luaopen_xrluafix(lua());

#if defined(XR_PLATFORM_ANDROID)
    lua_pushcfunction(lua(), android_vfs_path);
    lua_setglobal(lua(), "_android_vfs_path");
    luaL_dostring(lua(), "do local orig = io.open; io.open = function(path, mode) "
        "local f, e, c = orig(path, mode); "
        "if f or (type(mode) == 'string' and mode:find('[wa+]')) then return f, e, c end "
        "local t = _android_vfs_path(path); if t then return orig(t, mode) end return f, e, c end end");
#endif


    tracy::LuaRegister(lua());

    // Game scripts doesn't call randomize but use random
    // So, we should randomize in the engine.
    {
        pcstr randomSeed = "math.randomseed(os.time())";
        pcstr mathRandom = "math.random()";

        luaL_dostring(lua(), randomSeed);
        // It's a good practice to call random few times before using it
        for (int i = 0; i < 3; ++i)
            luaL_dostring(lua(), mathRandom);
#if defined(XR_PLATFORM_ANDROID)
        // _g.script и xr_s.script пересевают генератор временем игры (device():time_global()), а во время загрузки
        // оно почти всегда одно и то же: совет на экране загрузки был всегда один (№64, ЗП, 23.10). К их зерну
        // подмешиваются настоящие часы.
        luaL_dostring(lua(), "do local seed = math.randomseed; local clock = os.clock; local time = os.time; "
            "math.randomseed = function(s) seed(((tonumber(s) or 0) + time() * 1000 + math.floor(clock() * 1000000)) % 2147483647) end end");
#endif
    }

    // Adds gamedata folder as module root for lua `require` and allows usage of built-in lua module system.
    // Notes:
    // - Does not resolve files inside archived game files
    // Example:
    // `local example = require("scripts.folder.file")` tries to import `gamedata\scripts\folder\file.script`
    {
        string_path gamedataPath;
        string_path packagePath;

        FS.update_path(gamedataPath, "$game_data$", "?.script;");
        xr_sprintf(packagePath, "package.path = package.path .. [[%s]]", gamedataPath);

        luaL_dostring(lua(), packagePath);
     }

    // XXX nitrocaster: with vanilla scripts, '-nojit' option requires script profiler to be disabled. The reason
    // is that lua hooks somehow make 'super' global unavailable (is's used all over the vanilla scripts).
    // You can disable script profiler by commenting out the following lines in the beginning of _g.script:
    // if (jit == nil) then
    //     profiler.setup_hook()
    // end
    //
    // Update: '-nojit' option adds garbage to stack and luabind calls fail
    if (!strstr(Core.Params, ARGUMENT_ENGINE_NOJIT))
    {
        luajit::open_lib(lua(), LUA_JITLIBNAME, luaopen_jit);
        // Xottab_DUTY: commented this. Let's use default opt level, which is 3
        //RunJITCommand(lua(), "opt.start(2)");
#if defined(XR_PLATFORM_ANDROID)
        // Машинный код LuaJIT: по умолчанию не больше 512 КБ, областями по 32 КБ. Скрипты многих НПС (Скадовск)
        // в этот предел не помещаются: LuaJIT сбрасывал все трассы и компилировал их заново по кругу, а каждая
        // новая область на arm64 ищется перебором mmap/munmap рядом с кодом движка -- до 13% основного потока
        // (профиль 19.10, сохранение «Дверь Скадовск»). Предел 32 МБ, области по 2 МБ: на память это почти не
        // влияет (занимаются только записанные страницы), а сброс и поиск областей становятся редкостью.
        // С пулом в .bss библиотеки (lj_mcode.c, 8.11) предел 8 МБ при областях по 1 МБ: пул 12 МБ, до его исчерпания будет сброс
        // трасс, а не поиск памяти через mmap.
        RunJITCommand(lua(), "opt.start('maxmcode=8192', 'sizemcode=1024')");
#endif
    }
#if defined(XR_PLATFORM_ANDROID)
    // JIT LuaJIT на arm64 выключен (22.10): машинный код трассы должен лежать в пределах +-62 МБ от lj_vm, а эту
    // область почти целиком занимает сама библиотека движка (65 МБ кода). На каждую горячую трассу LuaJIT делал
    // 27 попыток mmap/munmap и сдавался (LJ_TRERR_MCODEAL) -- кода не выходило, а треть времени главного потока
    // уходила на эти попытки (профиль simpleperf, ЗП, Затон: проверки заданий и скрипты НПС). Интерпретатор LuaJIT
    // остаётся тем же, скрипты работают так же.
    // Выключаем после luaopen_jit: открытие библиотеки jit включает JIT заново.
    // 8.11: машинный код трасс берётся из пула в .bss самой библиотеки (Externals/LuaJIT/src/lj_mcode.c), пул в пределах
    // досягаемости переходов arm64 -- JIT работает. Если пул оказался слишком далеко от lj_vm, JIT остаётся выключенным.
    // Консоль: lua_jit_off 1 в user.ltx не нужен -- аварийное выключение: файл jit_off.txt рядом с gamedata (см. ниже).
    if (!lj_mcode_pool_usable() || FS.exist("$app_data_root$", "jit_off.txt"))
    {
        Msg("~ LuaJIT: JIT выключен (пул не достижим или есть jit_off.txt)");
        luaJIT_setmode(lua(), 0, LUAJIT_MODE_ENGINE | LUAJIT_MODE_OFF);
    }
    else
        Msg("~ LuaJIT: JIT включён (пул машинного кода в библиотеке)");
#endif
    setup_auto_load();

#if defined(DEBUG) && !defined(USE_LUA_STUDIO)
#if defined(USE_DEBUGGER)
    if (!debugger() || !debugger()->Active())
#endif
        lua_sethook(lua(), CScriptEngine::lua_hook_call, LUA_MASKLINE | LUA_MASKCALL | LUA_MASKRET, 0);
#endif
    if (loadGlobalNamespace)
    {
        bool save = m_reload_modules;
        m_reload_modules = true;
        process_file_if_exists(GlobalNamespace, false);
        m_reload_modules = save;
    }
    m_stack_level = lua_gettop(lua());
    setvbuf(stderr, g_ca_stdout, _IOFBF, sizeof(g_ca_stdout));
}

void CScriptEngine::remove_script_process(const ScriptProcessor& process_id)
{
    CScriptProcessStorage::iterator I = m_script_processes.find(process_id);
    if (I != m_script_processes.end())
    {
        xr_delete((*I).second);
        m_script_processes.erase(I);
    }
}

bool CScriptEngine::load_file(const char* scriptName, const char* namespaceName)
{
    if (!process_file(scriptName))
        return false;
    string1024 initializerName;
    xr_strcpy(initializerName, scriptName);
    xr_strcat(initializerName, "_initialize");
    if (object(namespaceName, initializerName, LUA_TFUNCTION))
    {
        // lua_dostring(lua(), xr_strcat(initializerName, "()"));
        luabind::functor<void> f;
        R_ASSERT(functor(initializerName, f));
        f();
    }
    return true;
}

bool CScriptEngine::process_file_if_exists(LPCSTR file_name, bool warn_if_not_exist)
{
    const size_t string_length = xr_strlen(file_name);
    if (!warn_if_not_exist && no_file_exists(file_name, string_length))
        return false;
    string_path S, S1;
    if (m_reload_modules || (*file_name && !namespace_loaded(file_name)))
    {
        FS.update_path(S, "$game_scripts$", strconcat(sizeof(S1), S1, file_name, ".script"));
        if (!warn_if_not_exist && !FS.exist(S))
        {
#ifdef DEBUG
            if (false) // XXX: restore (check script engine flags)
            {
                print_stack();
                Msg("! WARNING: Access to nonexistent variable '%s' or loading nonexistent script '%s'", file_name, S1);
            }
#endif
            add_no_file(file_name, string_length);
            return false;
        }
#if defined(XR_PLATFORM_ANDROID)
        // Скрипт, который не загрузился три раза подряд (ошибка компиляции или в главном блоке), больше не читаем и не
        // компилируем на каждое обращение: возвращаем ту же ошибку. Явная перезагрузка модуля (reload_modules) и
        // перезапуск движка скриптов (unload) счётчик сбрасывают -- горячая перезагрузка после смены мода работает.
        constexpr u32 max_failures = 3;
        if (m_reload_modules)
            m_script_failures.erase(file_name);
        else if (*file_name)
        {
            const auto it = m_script_failures.find(file_name);
            if (it != m_script_failures.end() && it->second >= max_failures)
            {
                if (it->second == max_failures)
                    Msg("! [LUA] скрипт %s не загрузился %u раза -- повторные попытки пропускаются", S1, max_failures);
                ++it->second;
                return false;
            }
        }
#endif
#ifndef MASTER_GOLD
        Msg("* Loading script: %s", S1);
#endif
        m_reload_modules = false;
        const bool loaded = load_file_into_namespace(S, *file_name ? file_name : GlobalNamespace);
#if defined(XR_PLATFORM_ANDROID)
        if (!loaded && *file_name)
            ++m_script_failures[file_name];
        else if (loaded && *file_name)
            m_script_failures.erase(file_name);
#endif
        return loaded;
    }
    return true;
}

bool CScriptEngine::process_file(LPCSTR file_name) { return process_file_if_exists(file_name, true); }
bool CScriptEngine::process_file(LPCSTR file_name, bool reload_modules)
{
    m_reload_modules = reload_modules;
    bool result = process_file_if_exists(file_name, true);
    m_reload_modules = false;
    return result;
}

bool CScriptEngine::function_object(LPCSTR function_to_call, luabind::object& object, int type)
{
    if (!xr_strlen(function_to_call))
        return false;
    string256 name_space = { 0 }, function = { 0 };
    parse_script_namespace(function_to_call, name_space, sizeof(name_space), function, sizeof(function));
    if (xr_strcmp(name_space, GlobalNamespace))
    {
        pstr file_name = strchr(name_space, '.');
        if (!file_name)
            process_file_if_exists(name_space, false);
        else
        {
            *file_name = 0;
            process_file_if_exists(name_space, false);
            *file_name = '.';
        }
    }
    if (!this->object(name_space, function, type))
        return false;
    luabind::object lua_namespace = this->name_space(name_space);
    object = lua_namespace[function];
    return true;
}

void CScriptEngine::add_script_process(const ScriptProcessor& process_id, CScriptProcess* script_process)
{
    VERIFY(m_script_processes.find(process_id) == m_script_processes.end());
    m_script_processes.emplace(process_id, script_process);
}

CScriptProcess* CScriptEngine::script_process(const ScriptProcessor& process_id) const
{
    auto it = m_script_processes.find(process_id);
    if (it != m_script_processes.end())
        return it->second;
    return nullptr;
}

void CScriptEngine::parse_script_namespace(pcstr name, pstr ns, size_t nsSize, pstr func, size_t funcSize)
{
    const char* p = strrchr(name, '.');
    if (!p)
    {
        xr_strcpy(ns, nsSize, GlobalNamespace);
        p = name - 1;
    }
    else
    {
        VERIFY(size_t(p - name + 1) <= nsSize);
        strncpy(ns, name, p - name);
        ns[p - name] = 0;
    }
    xr_strcpy(func, funcSize, p + 1);
}

#if defined(USE_DEBUGGER)
void CScriptEngine::stopDebugger()
{
    if (debugger())
    {
        xr_delete(m_scriptDebugger);
        Msg("Script debugger stopped.");
    }
    else
        Msg("Script debugger not present.");
}

void CScriptEngine::restartDebugger()
{
    if (debugger())
        stopDebugger();
    m_scriptDebugger = xr_new<CScriptDebugger>(this);
    debugger()->PrepareLuaBind();
    Msg("Script debugger restarted.");
}
#endif

std::atomic<unsigned> CScriptEngine::s_stateEpoch{ 1 };

unsigned CScriptEngine::StateEpoch() { return s_stateEpoch.load(std::memory_order_acquire); }

bool CScriptEngine::IsStateAlive(lua_State* state)
{
    stateMapLock.Enter();
    const bool alive = stateMap.find(state) != stateMap.end();
    stateMapLock.Leave();
    return alive;
}

// После lua_close все потоки этой машины освобождены -- убираем их из списка живых
// (иначе их адреса, занятые заново, выглядели бы живыми).
void CScriptEngine::UnregisterEngineStates(CScriptEngine* engine)
{
    stateMapLock.Enter();
    for (auto it = stateMap.begin(); it != stateMap.end();)
    {
        if (it->second == engine)
            it = stateMap.erase(it);
        else
            ++it;
    }
    stateMapLock.Leave();
}

CScriptEngine* CScriptEngine::GetInstance(lua_State* state)
{
    CScriptEngine* instance = nullptr;
    stateMapLock.Enter();
    auto it = stateMap.find(state);
    if (it != stateMap.end())
        instance = it->second;
#if defined(XR_PLATFORM_ANDROID)
    // Обработчик кнопки окна мода («Повелитель Зоны») выполняется в Lua-потоке (корутине), которого нет в таблице
    // состояний: автозагрузка скрипта оттуда получала nullptr и закрывала игру (вылет по адресу 0xb0 в no_file_exists).
    // Движок на Android один -- берём его.
    else if (!stateMap.empty())
        instance = stateMap.begin()->second;
#endif
    stateMapLock.Leave();
    return instance;
}

bool CScriptEngine::RegisterState(lua_State* state, CScriptEngine* scriptEngine)
{
    bool result = false;
    stateMapLock.Enter();
    auto it = stateMap.find(state);
    if (it == stateMap.end())
    {
        stateMap.insert({state, scriptEngine});
        result = true;
    }
    stateMapLock.Leave();
    return result;
}

bool CScriptEngine::UnregisterState(lua_State* state)
{
    if (!state)
        return true;
    bool result = false;
    stateMapLock.Enter();
    auto it = stateMap.find(state);
    if (it != stateMap.end())
    {
        stateMap.erase(it);
        result = true;
    }
    stateMapLock.Leave();
    return result;
}

bool CScriptEngine::no_file_exists(pcstr file_name, size_t string_length)
{
#if defined(XR_PLATFORM_ANDROID)
    // Скрипты то и дело спрашивают глобальные имена, которых нет, -- `weather`,
    // `light`, `ai_stalker` и ещё несколько, по кругу, каждый кадр. На каждое
    // автозагрузка ищет одноимённый .script, и в памяти у неё было только
    // последнее ненайденное имя: при чередовании промах шёл всегда.
    //
    // A miss is not cheap here. The file is looked up in the archives and then
    // on disk, and on Android the disk is a FUSE mount: strace on the primary
    // thread showed about 115 stat calls a second, every one failing, each a
    // round trip through the storage daemon. Remembering every name that has
    // no script turns all but the first into a hash lookup. The set is emptied
    // with the rest of the script state in unload().
    if (m_no_files.find(std::string(file_name, string_length)) != m_no_files.end())
        return true;
#endif
    if (m_last_no_file_length != string_length)
        return false;
    return !memcmp(m_last_no_file, file_name, string_length);
}

void CScriptEngine::add_no_file(pcstr file_name, size_t string_length)
{
#if defined(XR_PLATFORM_ANDROID)
    m_no_files.emplace(file_name, string_length);
#endif
    m_last_no_file_length = string_length;
    CopyMemory(m_last_no_file, file_name, string_length + 1);
}

void CScriptEngine::collect_all_garbage()
{
    lua_gc(lua(), LUA_GCCOLLECT, 0);
    lua_gc(lua(), LUA_GCCOLLECT, 0);
}

void CScriptEngine::on_error(lua_State* state)
{
    [[maybe_unused]] CScriptEngine* scriptEngine = GetInstance(state);
    VERIFY(scriptEngine);
}

CScriptProcess* CScriptEngine::CreateScriptProcess(shared_str name, shared_str scripts)
{
    return xr_new<CScriptProcess>(this, name, scripts);
}

CScriptThread* CScriptEngine::CreateScriptThread(LPCSTR caNamespaceName, bool do_string, bool reload)
{
    auto thread = xr_new<CScriptThread>(this, caNamespaceName, do_string, reload);
    lua_State* threadLua = thread->lua();
    if (threadLua)
        RegisterState(threadLua, this);
    else
        xr_delete(thread);
    return thread;
}

void CScriptEngine::DestroyScriptThread(const CScriptThread* thread)
{
#ifdef DEBUG
    Msg("* Destroying script thread %s", thread->script_name().c_str());
#endif
    try
    {
#ifndef LUABIND_HAS_BUGS_WITH_LUA_THREADS
        luaL_unref(lua(), LUA_REGISTRYINDEX, thread->thread_reference());
#endif
    }
    catch (...)
    {
    }
    UnregisterState(thread->lua());
}

bool CScriptEngine::is_editor()
{
    return m_is_editor;
}
