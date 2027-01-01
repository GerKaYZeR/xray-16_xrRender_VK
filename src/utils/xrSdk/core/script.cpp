#include "script.h"

#ifdef XRSDK_LUA
#include "lua.hpp"
#endif

#include <algorithm>

namespace xrsdk
{
const std::vector<ScriptHint> script_events = {
    { "near", "игрок подошёл", "function near(self)\n\tself:say(\"Не подходи!\")\nend\n" },
    { "far", "игрок отошёл", "function far(self)\n\tself:say(\"Вот и иди\")\nend\n" },
    { "use", "нажали «использовать»", "tip = \"Нажать\"\n\nfunction use(self)\n\tself:say(\"Ай!\")\nend\n" },
    { "hit", "ударили или выстрелили", "function hit(self, power)\n\tself:jump(4)\nend\n" },
    { "tick", "каждую секунду", "function tick(self)\n\t\nend\n" },
    { "start", "предмет появился", "function start(self)\n\t\nend\n" },
    { "update", "постоянно", "function update(self, dt)\n\t\nend\n" },
};
const std::vector<ScriptHint> script_commands = {
    { "say", "надпись: текст, секунды", "self:say(\"текст\", 3)" },
    { "play", "звук из предмета: файл, громкость", "self:play(\"\", 1)" },
    { "stop", "замолчать", "self:stop()" },
    { "jump", "подпрыгнуть: метров в секунду", "self:jump(5)" },
    { "push", "толкнуть: вправо, вверх, вперёд", "self:push(0, 3, 2)" },
    { "after", "сделать позже: секунды", "self:after(2, function(self)\n\t\nend)" },
    { "effect", "эффект частиц", "self:effect(\"\")" },
    { "give", "дать игроку вещь", "self:give(\"bread\")" },
    { "remove", "исчезнуть", "self:remove()" },
    { "distance", "сколько метров до игрока", "self:distance()" },
    { "data", "запомнить в сохранении", "self.data.count = (self.data.count or 0) + 1" },
};

std::string script_template(const std::string& title)
{
    return "-- " + title + "\n\nradius = 3 -- ближе скольких метров срабатывает near\n\nfunction near(self)\n\tself:say(\"Не подходи!\")\nend\n";
}

const char* const script_core = R"lua(
local item = {}
item.__index = item

-- Сломанная функция больше не зовётся: одна строка в журнале лучше тысячи.
local function run(me, what, f, ...)
	if me.off[what] or me.gone then return end
	local ok, text = pcall(f, me, ...)
	if not ok then
		me.off[what] = true
		host.log("! " .. me.script .. ".script, " .. what .. ": " .. tostring(text))
	end
end

function has(me, what)
	return type(rawget(me.code, what)) == "function"
end

function call(me, what, ...)
	if has(me, what) then run(me, what, rawget(me.code, what), ...) end
end

function make(script, code, name)
	return setmetatable({ script = script, code = code, name = name, off = {}, data = {}, timers = {}, inside = false, second = 0, now = 0 }, item)
end

function update(me, now, dt)
	me.now = now
	if not me.started then
		me.started = true
		call(me, "start")
	end
	local far = host.distance(me)
	local radius = tonumber(rawget(me.code, "radius")) or 3
	if not me.inside and far <= radius then
		me.inside = true
		call(me, "near", far)
	elseif me.inside and far > radius + 0.5 then -- полметра запаса: на границе не частит
		me.inside = false
		call(me, "far", far)
	end
	if now >= me.second then
		me.second = now + 1
		call(me, "tick")
	end
	call(me, "update", dt)
	for i = #me.timers, 1, -1 do
		local t = me.timers[i]
		if now >= t.at then
			table.remove(me.timers, i)
			run(me, "after", t.what)
		end
	end
end

function item:say(text, seconds) host.say(self, tostring(text), tonumber(seconds) or 3) end
function item:play(sound, volume) host.play(self, tostring(sound), tonumber(volume) or 1) end
function item:stop() host.stop(self) end
function item:push(x, y, z) host.push(self, tonumber(x) or 0, tonumber(y) or 0, tonumber(z) or 0) end
function item:jump(speed) host.push(self, 0, tonumber(speed) or 5, 0) end
function item:distance() return host.distance(self) end
function item:position() return host.position(self) end
function item:effect(name) host.effect(self, tostring(name)) end
function item:give(section) host.give(self, tostring(section)) end
function item:log(text) host.log(self.name .. ": " .. tostring(text)) end
function item:after(seconds, what)
	if type(what) ~= "function" then error("after: вторым нужна функция", 2) end
	table.insert(self.timers, { at = self.now + (tonumber(seconds) or 0), what = what })
end
function item:remove()
	host.remove(self)
	self.gone = true
end
)lua";

static const char* const game_part = R"lua(
-- ------------------------------------------------------------------- дальше -- только для игры

local LINE = "%LINE%" -- где на экране надпись
local quiet_at

local function sound_file(name)
	local f = getFS():exist("$game_sounds$", name .. ".ogg")
	return f ~= nil and f ~= false
end

local write = rawget(_G, "log1") or log -- просто log в сборках для игроков молчит
function host.log(text) write(text) end

function host.say(me, text, seconds)
	local hud = get_hud()
	local line = hud:GetCustomStatic(LINE)
	if line == nil then
		hud:AddCustomStatic(LINE, true)
		line = hud:GetCustomStatic(LINE)
	end
	if line == nil then return end
	local w = line:wnd()
	if not pcall(function() w:TextControl():SetText(text) end) then w:SetText(text) end
	quiet_at = time_global() + seconds * 1000
end

function host.stop(me)
	if me.sound ~= nil then me.sound:stop() end
	me.sound = nil
end

function host.play(me, name, volume)
	name = string.gsub(name, "/", "\\")
	if not sound_file(name) then
		host.log("! " .. me.script .. ".script: нет звука " .. name)
		return
	end
	host.stop(me)
	me.sound = sound_object(name)
	me.sound:play_at_pos(me.object, me.object:position(), 0, sound_object.s3d)
	me.sound.volume = volume
end

function host.position(me)
	local p = me.object:position()
	return p.x, p.y, p.z
end

function host.distance(me)
	return me.object:position():distance_to(db.actor:position())
end

-- Добавка к скорости, метров в секунду: вправо, вверх, вперёд от самого предмета.
function host.push(me, x, y, z)
	local shell = me.object:get_physics_shell()
	if shell == nil then return end
	local d = me.object:direction()
	local k = 0
	for i = 0, shell:get_elements_number() - 1 do k = k + shell:get_element_by_order(i):get_mass() end
	k = k * 100 -- сила действует один шаг физики, а их сто в секунду
	shell:apply_force((d.z * x + d.x * z) * k, y * k, (d.z * z - d.x * x) * k)
end

function host.effect(me, name)
	me.particles = particles_object(name)
	me.particles:play_at_pos(me.object:position())
end

function host.give(me, section)
	alife():create(section, db.actor:position(), db.actor:level_vertex_id(), db.actor:game_vertex_id(), db.actor:id())
end

function host.remove(me)
	host.stop(me)
	local one = alife():object(me.object:id())
	if one ~= nil then alife():release(one, true) end
end

-- Есть ли у предмета строка script в секции [sdk] его custom_data.
function wants(obj)
	local ini = obj:spawn_ini()
	return ini ~= nil and ini:section_exist("sdk") and ini:line_exist("sdk", "script")
end

function bind(obj)
	obj:bind_object(sdk_binder(obj))
end

class "sdk_binder" (object_binder)

function sdk_binder:__init(obj) super(obj) end

function sdk_binder:wake()
	local obj = self.object
	local name = obj:spawn_ini():r_string("sdk", "script")
	local code = _G[name]
	if type(code) ~= "table" then
		host.log("! у предмета " .. obj:name() .. " нет скрипта " .. tostring(name) .. ".script")
		code = {}
	end
	self.me = make(name, code, obj:name())
	self.me.object = obj
	self.me.data = self.saved or {}
	if has(self.me, "use") then
		obj:set_nonscript_usable(false)
		obj:set_tip_text(tostring(rawget(code, "tip") or ""))
		obj:set_callback(callback.use_object, self.on_use, self)
	end
	if has(self.me, "hit") then obj:set_callback(callback.hit, self.on_hit, self) end
end

function sdk_binder:update(delta)
	object_binder.update(self, delta)
	if db.actor == nil or self.dead then return end
	if self.me == nil then self:wake() end
	local now = time_global()
	update(self.me, now / 1000, delta / 1000)
	if self.me.gone then self.dead = true end
	if self.me.sound ~= nil and self.me.sound:playing() then self.me.sound:set_position(self.object:position()) end
	if quiet_at ~= nil and now > quiet_at then
		quiet_at = nil
		get_hud():RemoveCustomStatic(LINE)
	end
end

function sdk_binder:on_use(obj, who) call(self.me, "use") end
function sdk_binder:on_hit(obj, power, direction, who, bone) call(self.me, "hit", power) end

function sdk_binder:net_destroy()
	if self.me ~= nil then host.stop(self.me) end
	self.object:set_callback(callback.use_object, nil)
	self.object:set_callback(callback.hit, nil)
	object_binder.net_destroy(self)
end

function sdk_binder:net_save_relevant() return true end

-- self.data переживает сохранение: числа, строки, да и нет.
function sdk_binder:save(packet)
	object_binder.save(self, packet)
	local list = {}
	for k, v in pairs(self.me and self.me.data or self.saved or {}) do
		local kind = ({ number = 1, string = 2, boolean = 3 })[type(v)]
		if type(k) == "string" and kind then table.insert(list, { k, kind, tostring(v) }) end
	end
	packet:w_u16(#list)
	for _, v in ipairs(list) do
		packet:w_stringZ(v[1])
		packet:w_u8(v[2])
		packet:w_stringZ(v[3])
	end
end

function sdk_binder:load(reader)
	object_binder.load(self, reader)
	self.saved = {}
	for i = 1, reader:r_u16() do
		local k, kind, v = reader:r_stringZ(), reader:r_u8(), reader:r_stringZ()
		if kind == 1 then v = tonumber(v) elseif kind == 3 then v = v == "true" end
		self.saved[k] = v
	end
end
)lua";

static const char* const hook = R"lua(

-- xrStudio: у предметов со своим скриптом (секция [sdk] в custom_data) работает sdk_object.script, остальные -- как были
local game_init = init
function init(obj)
	if sdk_object.wants(obj) then sdk_object.bind(obj) else game_init(obj) end
end
)lua";

static bool put_text(const fs::path& to, const std::string& utf8, std::string& error)
{
    std::string out;
    for (const char c : utf8_to_cp1251(utf8))
    {
        if (c == '\r')
            continue;
        if (c == '\n')
            out += '\r';
        out += c;
    }
    bytes was;
    if (read_file(to, was) && std::string_view(reinterpret_cast<const char*>(was.data()), was.size()) == out)
        return true;
    return write_file(to, out.data(), out.size(), error);
}

static bool put_core(const Project& p, std::string& error)
{
    std::string text = std::string("-- Скрипты предметов. Этот файл ведёт xrStudio, правки здесь затрутся; свои скрипты лежат рядом.\n\nhost = {}\n") + script_core + game_part;
    const std::string mark = "%LINE%";
    text.replace(text.find(mark), mark.size(), p.game == Game::soc ? "main_task" : "cs_subtitles_object");
    return put_text(p.gamedata() / "scripts" / "sdk_object.script", text, error);
}

bool refresh_scripts(const Project& p, std::string& error)
{
    std::error_code ec;
    return p.own() || !fs::exists(p.gamedata() / "scripts" / "sdk_object.script", ec) || put_core(p, error);
}

bool connect_scripts(const Vfs& vfs, const Project& p, std::string& error)
{
    if (p.own())
        return true;
    if (!put_core(p, error))
        return false;
    bytes b;
    if (!vfs.read("scripts\\bind_physic_object.script", b))
    {
        error = "в игре нет scripts\\bind_physic_object.script: скрипты предметов подключить не к чему";
        return false;
    }
    const std::string was = cp1251_to_utf8({ reinterpret_cast<const char*>(b.data()), b.size() });
    return was.find("sdk_object.wants") != std::string::npos || put_text(p.gamedata() / "scripts" / "bind_physic_object.script", was + hook, error);
}

bool check_script([[maybe_unused]] const std::string& text, int& line, std::string& error)
{
    line = 0;
    error.clear();
#ifdef XRSDK_LUA
    lua_State* l = luaL_newstate();
    if (!l)
        return true;
    const bool good = luaL_loadbuffer(l, text.data(), text.size(), "=script") == 0;
    if (!good)
    {
        error = lua_tostring(l, -1) ? lua_tostring(l, -1) : "ошибка";
        if (error.rfind("script:", 0) == 0)
        {
            line = atoi(error.c_str() + 7);
            const size_t c = error.find(':', 7);
            error = c == std::string::npos ? error : trim(error.substr(c + 1));
        }
    }
    lua_close(l);
    return good;
#else
    return true;
#endif
}

// Кусок текста секции [sdk]: от заголовка до следующей секции.
static bool sdk_part(const std::string& t, size_t& from, size_t& to)
{
    from = t.rfind("[sdk]", 0) == 0 ? 0 : t.find("\n[sdk]");
    if (from == std::string::npos)
        return false;
    from += t[from] == '\n';
    to = t.find("\n[", from);
    to = to == std::string::npos ? t.size() : to + 1;
    return true;
}

std::string script_of(const std::string& t)
{
    size_t from, to;
    if (!sdk_part(t, from, to))
        return {};
    for (size_t at = from; at < to;)
    {
        const size_t end = std::min(t.find('\n', at), to);
        const std::string line = trim(t.substr(at, end - at));
        if (const size_t eq = line.find('='); eq != std::string::npos && trim(line.substr(0, eq)) == "script")
            return trim(line.substr(eq + 1));
        at = end + 1;
    }
    return {};
}

std::string with_script(const std::string& was, const std::string& script)
{
    std::string t = was;
    if (size_t from, to; sdk_part(t, from, to))
        t.erase(from, to - from);
    while (!t.empty() && (t.back() == '\n' || t.back() == '\r'))
        t.pop_back();
    if (script.empty())
        return t;
    return t + (t.empty() ? "" : "\n") + "[sdk]\nscript = " + script;
}
} // namespace xrsdk
