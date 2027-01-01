#include "spawn.h"
#include "script.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdarg>
#include <limits>
#include <map>
#include <optional>
#include <set>

namespace xrsdk
{
std::string describe(const Issue& i)
{
    return (i.file.empty() ? "" : i.file + (i.line ? format(":%d: ", i.line) : ": ")) + i.text;
}

// ---------------------------------------------------------------------------------------------------- текст

namespace
{
struct Value
{
    std::string text; // cp1251
    int line = 0;
    mutable bool used = false;
};

struct Section
{
    std::string name, file;
    int line = 0;
    std::vector<std::pair<std::string, Value>> keys;
    const Value* find(std::string_view key) const
    {
        for (const auto& [k, v] : keys)
            if (k == key)
                return &v;
        return nullptr;
    }
    void set(const std::string& key, std::string text)
    {
        for (auto& [k, v] : keys)
            if (k == key)
            {
                v.text = std::move(text);
                return;
            }
        keys.emplace_back(key, Value{ std::move(text), line, false });
    }
};

bool plain(const std::string& s)
{
    if (s.empty())
        return true;
    if (s.front() == ' ' || s.back() == ' ' || s.front() == '"' || s.rfind("<<", 0) == 0)
        return false;
    return std::none_of(s.begin(), s.end(), [](char c) { return u8(c) < 32 || c == ';' || u8(c) == 127; });
}

// Многострочное -- <<END ... END, одной строкой с особыми знаками -- "..." с \n, \" и \x1f.
void write_value(std::string& out, const std::string& key, const std::string& s)
{
    out += key + " =";
    if (plain(s))
    {
        out += (s.empty() ? "" : " ") + s + "\r\n";
        return;
    }
    bool strange = false;
    size_t breaks = 0;
    for (size_t i = 0; i < s.size(); ++i)
    {
        const bool pair = s[i] == '\r' && i + 1 < s.size() && s[i + 1] == '\n';
        breaks += pair;
        strange |= (s[i] == '\r' && !pair) || (s[i] == '\n' && (!i || s[i - 1] != '\r')) || (u8(s[i]) < 32 && s[i] != '\r' && s[i] != '\n' && s[i] != '\t');
    }
    std::string tag = "END";
    while (("\r\n" + s + "\r\n").find("\r\n" + tag + "\r\n") != std::string::npos)
        tag += "_";
    if (breaks && !strange)
    {
        out += " <<" + tag + "\r\n" + s + "\r\n" + tag + "\r\n";
        return;
    }
    out += " \"";
    for (const char c : s)
        if (c == '"' || c == '\\')
            out += std::string("\\") + c;
        else if (c == '\n')
            out += "\\n";
        else if (c == '\r')
            out += "\\r";
        else if (u8(c) < 32 || u8(c) == 127)
            out += format("\\x%02x", u8(c));
        else
            out += c;
    out += "\"\r\n";
}

void write_section(std::string& out, const Section& s)
{
    out += "[" + s.name + "]\r\n";
    for (const auto& [k, v] : s.keys)
        write_value(out, k, v.text);
    out += "\r\n";
}

void read_text(const bytes& data, const std::string& file, std::vector<Section>& out, std::vector<Issue>& issues)
{
    std::vector<std::string> lines(1);
    for (const u8 c : data)
        if (c == '\n')
            lines.emplace_back();
        else if (c != '\r')
            lines.back() += char(c);
    const auto bad = [&](size_t i, const std::string& text) { issues.push_back({ 2, file, int(i + 1), text }); };
    for (size_t i = 0; i < lines.size(); ++i)
    {
        const std::string s = trim(lines[i]);
        if (s.empty() || s[0] == ';')
            continue;
        if (s[0] == '[')
        {
            const size_t e = s.find(']');
            if (e == std::string::npos)
                bad(i, "нет закрывающей скобки «]»");
            out.push_back({ trim(s.substr(1, e == std::string::npos ? std::string::npos : e - 1)), file, int(i + 1), {} });
            continue;
        }
        const size_t eq = s.find('=');
        if (eq == std::string::npos)
        {
            bad(i, "непонятная строка «" + cp1251_to_utf8(s.substr(0, 60)) + "»: должно быть «поле = значение»");
            continue;
        }
        if (out.empty())
        {
            bad(i, "поле стоит до первой секции");
            continue;
        }
        const std::string key = trim(s.substr(0, eq));
        Value v{ trim(s.substr(eq + 1)), int(i + 1), false };
        if (v.text.rfind("<<", 0) == 0)
        {
            const std::string tag = trim(v.text.substr(2));
            std::string text;
            size_t k = i + 1;
            for (; k < lines.size() && trim(lines[k]) != tag; ++k)
                text += (k > i + 1 ? "\r\n" : "") + lines[k];
            if (k == lines.size())
                bad(i, "не закончен многострочный текст поля " + key + ": в конце должна стоять строка " + tag);
            v.text = text;
            i = k;
        }
        else if (!v.text.empty() && v.text[0] == '"')
        {
            std::string text;
            size_t k = 1;
            for (; k < v.text.size() && v.text[k] != '"'; ++k)
                if (v.text[k] != '\\' || k + 1 == v.text.size())
                    text += v.text[k];
                else if (const char c = v.text[++k]; c == 'n')
                    text += '\n';
                else if (c == 'r')
                    text += '\r';
                else if (c == 'x' && k + 2 < v.text.size())
                {
                    text += char(strtoul(v.text.substr(k + 1, 2).c_str(), nullptr, 16));
                    k += 2;
                }
                else
                    text += c;
            if (k >= v.text.size())
                bad(i, "не закрыта кавычка в поле " + key);
            v.text = text;
        }
        else if (const size_t c = v.text.find(';'); c != std::string::npos)
            v.text = trim(v.text.substr(0, c));
        if (const Value* old = out.back().find(key))
            bad(i, format("поле %s уже задано в строке %d", key.c_str(), old->line));
        else
            out.back().keys.emplace_back(key, std::move(v));
    }
}

std::string number(float f)
{
    char b[48];
    const auto r = std::to_chars(b, b + sizeof b, f);
    float back = 0;
    std::from_chars(b, r.ptr, back);
    u32 x, y;
    std::memcpy(&x, &f, 4);
    std::memcpy(&y, &back, 4);
    return x == y ? std::string(b, r.ptr) : format("bits%08x", x); // не число или бесконечность
}

bool number(const std::string& s, float& out)
{
    if (s.rfind("bits", 0) == 0 && s.size() == 12)
    {
        const u32 x = u32(strtoul(s.c_str() + 4, nullptr, 16));
        std::memcpy(&out, &x, 4);
        return true;
    }
    const char* b = s.c_str() + (s[0] == '+');
    const auto r = std::from_chars(b, s.c_str() + s.size(), out);
    return !s.empty() && r.ec == std::errc() && r.ptr == s.c_str() + s.size();
}

std::vector<std::string> split(const std::string& s)
{
    std::vector<std::string> out;
    if (trim(s).empty())
        return out;
    std::string one;
    for (const char c : s + ",")
        if (c == ',')
        {
            out.push_back(trim(one));
            one.clear();
        }
        else
            one += c;
    return out;
}

std::string hex(const u8* p, size_t n)
{
    std::string s;
    for (size_t i = 0; i < n; ++i)
        s += format("%02x", p[i]);
    return s;
}

size_t distance(const std::string& a, const std::string& b) // сколько букв исправить
{
    std::vector<size_t> row(b.size() + 1);
    for (size_t i = 0; i <= b.size(); ++i)
        row[i] = i;
    for (size_t i = 1; i <= a.size(); ++i)
    {
        size_t before = row[0];
        row[0] = i;
        for (size_t k = 1; k <= b.size(); ++k)
        {
            const size_t keep = row[k];
            row[k] = std::min({ row[k] + 1, row[k - 1] + 1, before + (a[i - 1] != b[k - 1]) });
            before = keep;
        }
    }
    return row[b.size()];
}

// ---------------------------------------------------------------------------------------------------- поля

constexpr std::int64_t must = std::numeric_limits<std::int64_t>::min(); // у поля нет обычного значения: его надо указать

// Одно описание класса на обе стороны: из двоичного в текст и обратно. Обычные значения в текст не пишутся.
struct Io
{
    Section& s;
    std::vector<Issue>* issues = nullptr;
    Reader in;
    bytes out;
    std::string prefix;
    std::vector<std::string> asked;
    std::map<std::string, std::string> seen; // всё прочитанное, и обычное тоже
    const Io* first = nullptr; // обновление: поле, которого нет, повторяет такое же из состояния
    u16 v = 0;
    bool reading;

    Io(Section& to, const u8* data, size_t size) : s(to), in(data, size), reading(true) {}
    Io(Section& from, std::vector<Issue>& list) : s(from), issues(&list), reading(false) {}

    void fail(const Value* at, const std::string& text) const
    {
        if (issues)
            issues->push_back({ 2, s.file, at ? at->line : s.line, "[" + cp1251_to_utf8(s.name) + "] " + text });
    }
    const Value* look(const std::string& key)
    {
        asked.push_back(prefix + key);
        const Value* f = s.find(prefix + key);
        if (f)
            f->used = true;
        return f;
    }
    std::string used_text, twin_text; // одноразовая замена обычного значения
    const std::string* same(const std::string& key)
    {
        if (!twin_text.empty())
        {
            used_text.swap(twin_text);
            twin_text.clear();
            return &used_text;
        }
        if (!first)
            return nullptr;
        const auto f = first->seen.find(key);
        return f == first->seen.end() ? nullptr : &f->second;
    }
    void put(const void* p, size_t n) { out.insert(out.end(), static_cast<const u8*>(p), static_cast<const u8*>(p) + n); }
    void show(const std::string& key, std::string text) { s.keys.emplace_back(prefix + key, Value{ std::move(text), 0, false }); }

    std::int64_t number_(const std::string& key, size_t size, bool sign, bool hexed, std::int64_t usual)
    {
        std::int64_t x = 0;
        if (const std::string* t = same(key))
            usual = std::strtoll(t->c_str(), nullptr, 10);
        if (reading)
        {
            if (const u8* p = in.skip(size))
                std::memcpy(&x, p, size);
            if (sign && size < 8)
                x = std::int64_t(u64(x) << (64 - size * 8)) >> (64 - size * 8);
            if (x != usual && in.ok)
                show(key, hexed ? format("0x%llx", (unsigned long long)x) : format("%lld", (long long)x));
            seen[key] = std::to_string(x);
            return x;
        }
        const Value* f = look(key);
        if (!f && usual == must)
            fail(nullptr, "нет поля " + prefix + key);
        x = usual == must ? 0 : usual;
        if (f)
        {
            const bool minus = f->text[0] == '-', base16 = f->text.size() > 2 + size_t(minus) && lower(f->text).compare(size_t(minus), 2, "0x") == 0;
            const char *b = f->text.data() + minus + (base16 ? 2 : 0), *e = f->text.data() + f->text.size();
            u64 n = 0;
            const auto r = std::from_chars(b, e, n, base16 ? 16 : 10);
            const u64 top = size == 8 ? ~u64(0) : (u64(1) << (size * 8)) - 1;
            if (b >= e || r.ec != std::errc() || r.ptr != e)
                fail(f, prefix + key + ": «" + cp1251_to_utf8(f->text) + "» -- не целое число");
            else if (minus ? n > top / 2 + 1 : n > top)
                fail(f, format("%s%s: %s не помещается, можно от 0 до %llu", prefix.c_str(), key.c_str(), f->text.c_str(), (unsigned long long)top));
            x = minus ? -std::int64_t(n) : std::int64_t(n);
        }
        seen[key] = std::to_string(x);
        put(&x, size);
        return x;
    }
    u32 u8_(const std::string& key, std::int64_t usual = 0) { return u32(number_(key, 1, false, false, usual)); }
    u32 u16_(const std::string& key, std::int64_t usual = 0) { return u32(number_(key, 2, false, false, usual)); }
    u32 u32_(const std::string& key, std::int64_t usual = 0) { return u32(number_(key, 4, false, false, usual)); }
    void s32_(const std::string& key, std::int64_t usual) { number_(key, 4, true, false, usual); }
    void u64_(const std::string& key) { number_(key, 8, false, false, 0); }
    u32 flags(const std::string& key, size_t size, std::int64_t usual) { return u32(number_(key, size, false, true, usual)); }

    std::string str(const std::string& key, const char* usual = "")
    {
        std::string t;
        if (reading)
        {
            const size_t from = in.pos;
            while (in.pos < in.size && in.data[in.pos])
                ++in.pos;
            t.assign(reinterpret_cast<const char*>(in.data + from), in.pos - from);
            if (in.pos < in.size)
                ++in.pos;
            else
                in.ok = false;
            if (in.ok && (!usual || t != usual))
                show(key, t);
            return t;
        }
        const Value* f = look(key);
        if (!f && !usual)
            fail(nullptr, "нет поля " + prefix + key);
        t = f ? f->text : usual ? usual : "";
        if (t.find('\0') != std::string::npos)
            fail(f, prefix + key + ": внутри нулевой знак");
        put(t.c_str(), t.size() + 1);
        return t;
    }

    // Несколько дробных в строку через запятую.
    void floats(const std::string& key, size_t n, std::optional<float> usual)
    {
        std::vector<float> x(n, usual.value_or(0.f));
        const std::string* twin = same(key);
        const auto text = [&]
        {
            std::string t;
            for (const float f : x)
                t += (t.empty() ? "" : ", ") + number(f);
            return t;
        };
        if (reading)
        {
            if (const u8* p = in.skip(n * 4))
                std::memcpy(x.data(), p, n * 4);
            bool common = usual.has_value();
            for (const float f : x)
                common = common && std::memcmp(&f, &*usual, 4) == 0;
            const std::string t = text();
            if (twin ? t != *twin : !common)
                if (in.ok)
                    show(key, t);
            seen[key] = t;
        }
        else
        {
            const Value* f = look(key);
            if (!f && !usual && !twin)
                fail(nullptr, "нет поля " + prefix + key);
            if (f || twin)
            {
                const std::vector<std::string> parts = split(f ? f->text : *twin);
                if (parts.size() != n)
                    fail(f, format("%s%s: чисел %zu, а нужно %zu через запятую", prefix.c_str(), key.c_str(), parts.size(), n));
                else
                    for (size_t i = 0; i < n; ++i)
                        if (!number(parts[i], x[i]))
                            fail(f, prefix + key + ": «" + cp1251_to_utf8(parts[i]) + "» -- не число");
            }
            seen[key] = text();
            put(x.data(), n * 4);
        }
    }
    void f32(const std::string& key, std::optional<float> usual = 0.f) { floats(key, 1, usual); }
    void vec3(const std::string& key, std::optional<float> usual = 0.f) { floats(key, 3, usual); }

    // Счётчик (size байт) и числа по item байт.
    void list(const std::string& key, size_t item, size_t size = 4)
    {
        u32 n = 0;
        if (reading)
        {
            if (const u8* p = in.skip(size))
                std::memcpy(&n, p, size);
            std::string t;
            for (u32 i = 0; i < n && in.ok; ++i)
            {
                u32 x = 0;
                if (const u8* p = in.skip(item))
                    std::memcpy(&x, p, item);
                t += (i ? ", " : "") + std::to_string(x);
            }
            if (n && in.ok)
                show(key, t);
            return;
        }
        const Value* f = look(key);
        const std::vector<std::string> parts = f ? split(f->text) : std::vector<std::string>();
        n = u32(parts.size());
        put(&n, size);
        for (const std::string& p : parts)
        {
            u32 x = 0;
            const auto r = std::from_chars(p.data(), p.data() + p.size(), x);
            if (r.ec != std::errc() || r.ptr != p.data() + p.size() || (item < 4 && x >> (item * 8)))
                fail(f, prefix + key + ": «" + cp1251_to_utf8(p) + "» не подходит");
            put(&x, item);
        }
    }
    void strings(const std::string& key)
    {
        if (reading)
        {
            const u32 n = in.get<u32>();
            std::string t;
            for (u32 i = 0; i < n && in.ok; ++i)
                t += (i ? ", " : "") + in.text();
            if (n && in.ok)
                show(key, t);
            return;
        }
        const Value* f = look(key);
        const std::vector<std::string> parts = f ? split(f->text) : std::vector<std::string>();
        const u32 n = u32(parts.size());
        put(&n, 4);
        for (const std::string& p : parts)
            put(p.c_str(), p.size() + 1);
    }
    // Остаток как есть.
    void raw(const std::string& key, size_t n)
    {
        if (reading)
        {
            if (const u8* p = in.skip(n); p && n)
                show(key, hex(p, n));
            return;
        }
        const Value* f = look(key);
        if (!f)
            return;
        std::string t;
        for (const char c : f->text)
            if (c != ' ' && c != ',')
                t += c;
        if (t.size() % 2 || t.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
            fail(f, prefix + key + ": должны быть шестнадцатеричные цифры парами");
        else
            for (size_t i = 0; i < t.size(); i += 2)
                out.push_back(u8(strtoul(t.substr(i, 2).c_str(), nullptr, 16)));
    }
    void rest(const std::string& key) { raw(key, reading ? in.left() : 0); }
};

// Классы сервера: порядок и условия по версии -- как в STATE_Write и UPDATE_Write движка (xrServer_Objects_*.cpp), версии от 112.
using Fn = void (*)(Io&);

void shape(Io& io)
{
    u32 n = 0;
    if (io.reading)
        n = io.in.get<u8>();
    else
    {
        while (io.s.find(format("shape%u", n)))
            ++n;
        const u8 b = u8(n);
        io.put(&b, 1);
    }
    for (u32 i = 0; i < n && io.in.ok; ++i)
    {
        const std::string key = format("shape%u", i);
        // «sphere, x, y, z, радиус» или «box, три оси и середина»
        if (io.reading)
        {
            const u32 kind = io.in.get<u8>(), count = kind == 0 ? 4 : 12;
            if (kind > 1)
            {
                io.in.ok = false;
                return;
            }
            std::string t = kind ? "box" : "sphere";
            for (u32 k = 0; k < count; ++k)
                t += ", " + number(io.in.get<float>());
            io.show(key, t);
            continue;
        }
        const Value* f = io.look(key);
        std::vector<std::string> p = split(f->text);
        const u8 kind = !p.empty() && p[0] == "box";
        if (p.empty() || (p[0] != "box" && p[0] != "sphere") || p.size() != (kind ? 13 : 5))
        {
            io.fail(f, key + ": должно быть «sphere, x, y, z, радиус» или «box, » и 12 чисел");
            continue;
        }
        io.put(&kind, 1);
        for (size_t k = 1; k < p.size(); ++k)
        {
            float x = 0;
            if (!number(p[k], x))
                io.fail(f, key + ": «" + cp1251_to_utf8(p[k]) + "» -- не число");
            io.put(&x, 4);
        }
    }
}
void visual(Io& io)
{
    io.str("visual_name");
    io.flags("visual_flags", 1, 0);
}
void skeleton(Io& io)
{
    io.str("skeleton_name", "$editor");
    const u32 f = io.flags("skeleton_flags", 1, 0);
    io.u16_("source_id", 65535);
    if (f & 4) // дальше сохранённые кости
        io.rest("raw_bones");
}
void object(Io& io)
{
    io.u16_("game_vertex_id", must);
    io.f32("distance");
    io.u32_("direct_control", 1);
    io.u32_("level_vertex_id", must);
    io.flags("object_flags", 4, 0xffffffff);
    io.str("custom_data");
    io.s32_("story_id", -1);
    io.s32_("spawn_story_id", -1);
}
void object_visual(Io& io) { object(io), visual(io); }
void ph_skeleton(Io& io) { object_visual(io), skeleton(io); }
void restrictor(Io& io)
{
    object(io), shape(io);
    io.u8_("restrictor_type", 3);
}
void level_changer(Io& io)
{
    restrictor(io);
    io.u16_("dest_game_vertex_id");
    io.u32_("dest_level_vertex_id");
    io.vec3("dest_position");
    io.vec3("dest_direction");
    io.str("dest_level_name");
    io.str("dest_graph_point");
    if (io.v > 116)
        io.u8_("silent_mode");
}
void physic(Io& io)
{
    ph_skeleton(io);
    io.u32_("physic_type", 3); // скелет
    io.f32("mass", 10);
    io.str("fixed_bones");
}
void lamp(Io& io)
{
    ph_skeleton(io);
    io.flags("main_color", 4, 0xffffffff);
    io.f32("main_brightness");
    io.str("main_color_animator");
    io.f32("main_range");
    io.flags("light_flags", 2, 0);
    io.str("startup_animation");
    io.str("lamp_fixed_bones");
    io.f32("health", 1.f);
    io.f32("virtual_size", 0.1f);
    io.f32("ambient_radius");
    io.f32("ambient_power");
    io.str("ambient_texture");
    io.str("light_texture");
    io.str("light_bone");
    io.f32("spot_cone_angle");
    io.str("glow_texture");
    io.f32("glow_radius");
    io.str("light_ambient_bone");
    if (io.v > 118)
    {
        io.f32("volumetric_quality");
        io.f32("volumetric_intensity");
        io.f32("volumetric_distance");
    }
}
void helicopter(Io& io)
{
    object_visual(io);
    io.str("motion_name");
    skeleton(io);
    io.str("startup_animation");
    io.str("engine_sound");
}
void car(Io& io) { ph_skeleton(io), io.f32("health", 1.f); }
void breakable(Io& io) { object_visual(io), io.f32("health", 1.f); }
void climable(Io& io)
{
    object(io), shape(io);
    if (io.v > 126)
        io.str("material");
}
void team_base(Io& io) { restrictor(io), io.u8_("team"); }
void inventory_box(Io& io)
{
    object_visual(io);
    if (io.v > 124)
    {
        io.u8_("can_take", 1);
        io.u8_("closed");
        io.str("tip_text", "inventory_box_use");
    }
}
void item_only(Io& io)
{
    io.f32("condition", 1.f);
    if (io.v > 123)
        io.strings("upgrades");
}
void item(Io& io) { object_visual(io), item_only(io); }
void ammo(Io& io) { item(io), io.u16_("ammo_left"); }
void weapon(Io& io)
{
    item(io);
    io.u16_("ammo_current", 90);
    io.u16_("ammo_elapsed");
    io.u8_("weapon_state");
    io.flags("addon_flags", 1, 0);
    io.u8_("ammo_type");
    if (io.v > 122)
        io.u8_("ammo_elapsed_grenades");
}
void pda(Io& io)
{
    item(io);
    io.u16_("original_owner");
    io.str("specific_character");
    io.str("info_portion");
}
void document(Io& io) { item(io), io.str("info_portion"); }
void trader_only(Io& io)
{
    io.u32_("money");
    io.str("specific_character");
    io.flags("trader_flags", 4, 1);
    io.str("character_profile", "default");
    io.s32_("community_index", -1);
    io.s32_("rank", std::numeric_limits<std::int32_t>::min());
    io.s32_("reputation", std::numeric_limits<std::int32_t>::min());
    io.str("character_name");
    if (io.v > 124)
    {
        io.u8_("deadbody_can_take", 1);
        io.u8_("deadbody_closed");
    }
}
void trader(Io& io) { object_visual(io), trader_only(io); }
void zone(Io& io)
{
    restrictor(io);
    io.f32("max_power");
    if (io.v < 113)
        io.f32("old_attenuation"), io.u32_("old_period");
    if (io.v < 118)
        io.u32_("old_time");
    io.s32_("owner_id", -1);
    io.u32_("enabled_time");
    io.u32_("disabled_time");
    io.u32_("start_time_shift");
}
void anomalous(Io& io)
{
    zone(io);
    io.f32("offline_interactive_radius", 30.f);
    io.u16_("artefact_spawn_count", 32);
    io.u32_("artefact_position_offset");
}
void torrid(Io& io) { zone(io), io.str("motion_name"); }
void zone_visual(Io& io)
{
    anomalous(io), visual(io);
    io.str("startup_animation", "idle");
    io.str("attack_animation", "idle");
}
void creature(Io& io)
{
    object_visual(io);
    io.u8_("team");
    io.u8_("squad");
    io.u8_("group");
    io.f32("health", 1.f);
    io.list("dynamic_out_restrictions", 2);
    io.list("dynamic_in_restrictions", 2);
    io.u16_("killer_id", 65535);
    if (io.v > 115)
        io.u64_("game_death_time");
}
void monster(Io& io)
{
    creature(io);
    io.str("out_space_restrictors");
    io.str("in_space_restrictors");
    io.u16_("smart_terrain_id", 65535);
    if (io.v > 113)
        io.u8_("smart_terrain_task_active");
}
void monster_base(Io& io)
{
    monster(io), skeleton(io);
    io.u16_("spec_object_id", 65535);
}
void human(Io& io)
{
    trader_only(io), monster(io);
    if (io.v < 118)
        io.list("old_group_members", 2);
    io.list("equipment_preferences", 1);
    io.list("main_weapon_preferences", 1);
    skeleton(io);
}
void actor(Io& io)
{
    creature(io), trader_only(io), skeleton(io);
    io.u16_("holder_id", 65535);
}
void rat(Io& io)
{
    monster(io);
    for (const char* k : { "eye_fov", "eye_range", "min_speed", "max_speed", "attack_speed", "max_pursuit_radius", "max_home_radius", "morale_success_attack", "morale_death",
             "morale_fear", "morale_restore" })
        io.f32(k);
    io.u16_("morale_restore_interval");
    for (const char* k : { "morale_min", "morale_max", "morale_normal", "hit_power" })
        io.f32(k);
    io.u16_("hit_interval");
    for (const char* k : { "attack_distance", "attack_angle", "attack_success_probability" })
        io.f32(k);
    item_only(io);
}
void group(Io& io) { object(io), io.list("members", 2); }
void smart_cover(Io& io)
{
    object(io), shape(io);
    io.str("description");
    io.f32("hold_position_time");
    if (io.v >= 120)
    {
        io.f32("enter_min_enemy_distance");
        io.f32("exit_min_enemy_distance");
    }
    if (io.v >= 122)
        io.u8_("is_combat_cover");
    if (io.v >= 128)
        io.u8_("can_fire");
}
void graph_point(Io& io)
{
    io.str("connection_point_name");
    io.str("connection_level_name");
    for (const char* k : { "location0", "location1", "location2", "location3" })
        io.u8_(k);
}
void nothing(Io&) {}
void temporary(Io& io) { io.u32_("level_vertex_id", 0xffffffff); }

// Второй пакет: положение тела, патроны в стволе и прочее на ходу.
void up_item(Io& io)
{
    const u32 n = io.flags("num_items", 1, 0), skip = n >> 5;
    if (!n)
        return;
    const bool full = io.v >= 122;
    if (full)
        io.vec3("force"), io.vec3("torque");
    io.vec3("position", std::nullopt);
    if (full)
        io.floats("quaternion", 4, std::nullopt);
    else
        io.raw("raw_quaternion", 4);
    if (!(skip & 2))
        full ? io.vec3("angular_velocity") : io.raw("raw_angular_velocity", 3);
    if (!(skip & 4))
        full ? io.vec3("linear_velocity") : io.raw("raw_linear_velocity", 3);
    if (full)
        io.u8_("awake", 1);
}
void up_physic(Io& io) // у «Тени Чернобыля» этот пакет пустой
{
    if (io.v >= 122)
        up_item(io);
}
void up_torch(Io& io) { up_item(io), io.flags("torch_flags", 1, 0); }
void up_ammo(Io& io) { up_item(io), io.u16_("ammo_left"); }
void up_condition(Io& io) // то же состояние предмета, но одним байтом
{
    up_item(io);
    float f = 1;
    if (io.first && io.first->seen.contains("condition"))
        number(io.first->seen.at("condition"), f);
    io.u8_("condition_byte", std::int64_t(std::floor(std::clamp(f, 0.f, 1.f) * 255.f + 0.5f)));
}
void up_weapon(Io& io)
{
    up_condition(io);
    io.flags("weapon_flags", 1, 0);
    io.u16_("ammo_elapsed");
    io.flags("addon_flags", 1, 0);
    io.u8_("ammo_type");
    io.u8_("weapon_state");
    io.u8_("zoom");
}
void up_magazined(Io& io) { up_weapon(io), io.u8_("fire_mode"); }
void up_launcher(Io& io) { io.u8_("grenade_mode"), up_magazined(io); }
void up_shotgun(Io& io) { up_magazined(io), io.list("ammo_ids", 1, 1); }
void up_creature(Io& io)
{
    io.f32("health", 1.f);
    io.u32_("timestamp");
    io.flags("creature_flags", 1, 0);
    io.vec3("position", std::nullopt);
    io.f32("model_yaw");
    // Куда смотрит: поворот, наклон, крен. Обычно -- туда же, куда и direction.
    std::vector<std::string> d = io.first && io.first->seen.contains("direction") ? split(io.first->seen.at("direction")) : std::vector<std::string>();
    d.resize(3, "0");
    io.twin_text = d[1] + ", " + d[0] + ", 0";
    io.vec3("torso");
    io.u8_("team");
    io.u8_("squad");
    io.u8_("group");
}
void up_monster(Io& io)
{
    up_creature(io);
    io.u16_("next_game_vertex_id", 65535);
    io.u16_("prev_game_vertex_id", 65535);
    io.f32("distance_from_point");
    io.f32("distance_to_point");
}
void up_rat(Io& io) { up_monster(io), up_item(io); }
void up_human(Io& io) { up_monster(io), io.str("start_dialog"); }
void up_actor(Io& io)
{
    up_creature(io);
    io.flags("actor_state", 2, 0);
    io.flags("accel_direction", 2, 0);
    io.f32("accel");
    io.flags("velocity_direction", 2, 0);
    io.f32("velocity");
    io.f32("radiation");
    io.u8_("weapon");
    if (io.u16_("num_items"))
        io.rest("raw_body");
}
void up_mgun(Io& io) { io.u8_("working"), io.vec3("enemy_direction"); }

struct Class
{
    const char* name;
    Fn state, update;
    const char* ids; // номера класса из object_factory_register.cpp
};
const Class classes[] = {
    { "csealifeanomalouszone", anomalous, nothing, "Z_MBALD|Z_MINCER|Z_ACIDF|Z_GALANT|Z_RADIO|Z_DEAD|Z_NOGRAV|Z_CFIRE|ZS_MBALD|ZS_GALAN|ZS_MINCE|ZS_RADIO|ZS_NGRAV" },
    { "csealifecar", car, nothing, "C_NIVA" },
    { "csealifecreatureactor", actor, up_actor, "O_ACTOR" },
    { "csealifecreatureabstract", creature, up_creature, "" },
    { "csealifecreaturecrow", creature, up_creature, "AI_CROW" },
    { "csealifecreaturephantom", creature, up_creature, "AI_PHANT" },
    { "csealifecustomzone", zone, nothing, "Z_ZONE" },
    { "csealifedynamicobject", object, nothing, "" },
    { "csealifedynamicobjectvisual", object_visual, nothing, "SCRPTOBJ|O_HLDR_E" },
    { "csealifegraphpoint", graph_point, nothing, "AI_GRAPH" },
    { "csealifehelicopter", helicopter, nothing, "C_HLCPTR" },
    { "csealifehumanstalker", human, up_human, "AI_STL" },
    { "csealifeinventorybox", inventory_box, nothing, "O_INVBOX" },
    { "csealifeitem", item, up_item, "W_SCOPE|W_SILENC|W_GLAUNC|II_MEDKI|II_BANDG|II_ANTIR|II_FOOD|II_BOTTL|II_ATTCH|EQ_HLMET|EQ_BAKPK|MP_PLBAG|D_FLARE|WP_SCOPE" },
    { "csealifeitemammo", ammo, up_ammo, "AMMO|A_VOG25|A_OG7B|A_M209" },
    { "csealifeitemartefact", item, up_item,
        "AF_MBALL|AF_BDROP|AF_NEEDL|AF_BAST|AF_BGRAV|AF_DUMMY|AF_ZUDA|AF_THORN|AF_FBALL|AF_EBALL|AF_RHAIR|AF_GALAN|AF_GRAVI|ARTEFACT|AF_CTA|SCRPTART" },
    { "csealifeitembolt", item, up_item, "II_BOLT" },
    { "csealifeitemcustomoutfit", item, up_condition, "EQU_SCIE|EQU_STLK|EQU_MLTR|EQU_EXO|E_STLK" },
    { "csealifeitemdetector", item, up_item, "D_SIMDET|D_ADVANC|D_ELITE|D_SCIENT|DET_FLSH" },
    { "csealifeitemdocument", document, up_item, "II_DOC" },
    { "csealifeitemexplosive", item, up_item, "II_EXPLO" },
    { "csealifeitemgrenade", item, up_item, "G_F1|G_RGD5" },
    { "csealifeitemhelmet", item, up_condition, "" },
    { "csealifeitempda", pda, up_item, "D_PDA" },
    { "csealifeitemtorch", item, up_torch, "D_TORCH|TORCH_S" },
    { "csealifeitemweapon", weapon, up_weapon, "W_KNIFE|WP_KNIFE" },
    { "csealifeitemweaponmagazined", weapon, up_magazined,
        "W_WMAGAZ|W_LR300|W_HPSA|W_PM|W_FORT|W_BINOC|W_SVD|W_SVU|W_RPG7|W_VAL|W_VINT|W_WALTHR|W_USP45|WP_LR300|WP_BINOC|WP_SVD|WP_GAUSS|WP_HPSA|WP_PM|WP_RPG7|WP_SVU|WP_USP45|WP_VAL|"
        "WP_VINT|WP_WALTH" },
    { "csealifeitemweaponmagazinedwgl", weapon, up_launcher, "W_WMAGGL|W_FN2000|W_AK74|W_GROZA|WP_AK74|WP_GROZA" },
    { "csealifeitemweaponshotgun", weapon, up_shotgun, "W_SHOTGN|W_BM16|W_RG6|WP_BM16|WP_RG6|WP_SHOTG" },
    { "csealifeitemweaponautoshotgun", weapon, up_shotgun, "" },
    { "csealifelevelchanger", level_changer, nothing, "LVL_CHNG|LVLCHNGR" },
    { "csealifemonsterabstract", monster, up_monster, "" },
    { "csealifemonsterbase", monster_base, up_monster,
        "AI_FLESH|AI_HIMER|AI_DOG_R|AI_BLOOD|AI_BOAR|AI_DOG_B|AI_DOG_P|AI_BURER|AI_GIANT|AI_CONTR|AI_POLTR|AI_ZOM|AI_FRACT|AI_SNORK|AI_CAT|AI_TUSH" },
    { "csealifemonsterrat", rat, up_rat, "AI_RAT" },
    { "csealifemountedweapon", object_visual, nothing, "" },
    { "csealifeobject", object, nothing, "" },
    { "csealifeobjectbreakable", breakable, nothing, "O_BRKBL" },
    { "csealifeobjectclimable", climable, nothing, "O_CLMBL" },
    { "csealifeobjecthanginglamp", lamp, nothing, "O_HLAMP|SO_HLAMP" },
    { "csealifeobjectphysic", physic, up_physic, "O_PHYSIC|P_DSTRBL" },
    { "csealifeobjectprojector", object_visual, nothing, "O_SEARCH" },
    { "csealifeonlineofflinegroup", group, nothing, "ON_OFF_G" },
    { "csealifephskeletonobject", ph_skeleton, nothing, "P_SKELET" },
    { "csealifepsydogphantom", monster_base, up_monster, "AI_DOG_F" },
    { "csealifesmartzone", restrictor, nothing, "SMRTZONE" },
    { "csealifespacerestrictor", restrictor, nothing, "SCRIPTZN|SPACE_RS|SPC_RS_S" },
    { "csealifestationarymgun", object_visual, up_mgun, "W_STMGUN" },
    { "csealifeteambasezone", team_base, nothing, "Z_TEAMBS" },
    { "csealifetorridzone", torrid, nothing, "Z_TORRID" },
    { "csealifetrader", trader, nothing, "AI_TRADE" },
    { "csealifezonevisual", zone_visual, nothing, "Z_BFUZZ|Z_RUSTYH|Z_AMEBA|ZS_BFUZZ|ZS_AMEBA" },
    { "csesmartcover", smart_cover, nothing, "SMRTCOVR" },
    { "csespectator", nothing, nothing, "SPECT" },
    { "csetemporary", temporary, nothing, "G_RPG7|G_FAKE" },
};
const Class* class_by_name(const std::string& name)
{
    for (const Class& c : classes)
        if (name == c.name)
            return &c;
    return nullptr;
}

// Целый объект: заголовок пакета, состояние, обновление.
constexpr u16 oldest = 112;

void head(Io& io, int id)
{
    io.str("section_name", nullptr);
    io.str("name");
    io.u8_("game_id");
    io.u8_("rp", 254);
    io.vec3("position", std::nullopt);
    io.vec3("direction");
    io.u16_("respawn_time");
    io.u16_("object_id", 65535);
    io.u16_("parent_id", 65535);
    io.u16_("phantom_id", 65535);
    io.flags("spawn_flags", 2, 0x21);
    if (io.reading)
        io.v = u16(io.in.left() >= 2 ? io.in.data[io.in.pos] | io.in.data[io.in.pos + 1] << 8 : 0);
    else if (const Value* f = io.s.find("version"))
        io.v = u16(atoi(f->text.c_str()));
    io.u16_("version", must);
    if (io.v > 120)
        io.flags("game_type", 2, 0xffff);
    io.u16_("script_version", must);
    u32 n = 0;
    if (io.reading)
    {
        n = io.in.get<u16>();
        io.raw("raw_client_data", n);
    }
    else
    {
        const size_t at = io.out.size();
        io.put(&n, 2);
        io.raw("raw_client_data", 0);
        const u16 size = u16(io.out.size() - at - 2);
        std::memcpy(&io.out[at], &size, 2);
    }
    io.u16_("spawn_id", id);
}

// false -- разобрать не вышло, в секции мусор.
bool object_to_text(const u8* state, size_t state_size, const u8* update, size_t update_size, const Class* c, int id, Section& s)
{
    Io io(s, state, state_size);
    if (io.in.get<u16>() != 1) // M_SPAWN
        return false;
    head(io, id);
    if (!io.in.ok || io.v < oldest || io.in.get<u16>() != io.in.left() + 2)
        return false;
    const size_t body = io.in.pos;
    if (c)
        c->state(io);
    if (!c || !io.in.ok)
        return false;
    io.rest("raw_script_state");
    Io up(s, update, update_size);
    up.first = &io;
    up.prefix = "upd:";
    up.v = io.v;
    if (up.in.get<u16>() != 0) // M_UPDATE
        return false;
    c->update(up);
    if (!up.in.ok)
        return false;
    up.rest("raw_script_update");
    return body <= io.in.size;
}

void object_to_bytes(Section& s, const Class* c, int id, std::vector<Issue>& issues, bytes& state, bytes& update)
{
    if (s.find("raw_state")) // объект, который не разобрался: оба пакета целиком
    {
        Io a(s, issues), b(s, issues);
        a.raw("raw_state", 0);
        b.raw("raw_update", 0);
        s.find("section_name")->used = true;
        if (const Value* n = s.find("name"))
            n->used = true;
        state = a.out;
        update = b.out;
        return;
    }
    Io io(s, issues);
    const u16 spawn = 1, zero = 0;
    io.put(&spawn, 2);
    head(io, id);
    const size_t at = io.out.size();
    io.put(&zero, 2);
    std::vector<std::string> asked = io.asked;
    Io up(s, issues);
    up.prefix = "upd:";
    up.v = io.v;
    up.put(&zero, 2);
    up.first = &io;
    if (c)
    {
        c->state(io);
        io.raw("raw_script_state", 0);
        c->update(up);
        up.raw("raw_script_update", 0);
    }
    const u16 size = u16(io.out.size() - at);
    std::memcpy(&io.out[at], &size, 2);
    for (const auto& [k, v] : s.keys)
        if (!v.used && c)
        {
            std::string best;
            size_t near_ = 3;
            for (const std::vector<std::string>* l : { &io.asked, &up.asked })
                for (const std::string& a : *l)
                    if (const size_t d = distance(k, a); d < near_)
                    {
                        near_ = d;
                        best = a;
                    }
            io.fail(&v, "у этого объекта нет поля «" + cp1251_to_utf8(k) + "»" + (best.empty() ? "" : ", может быть, " + best + "?"));
        }
    state = std::move(io.out);
    update = std::move(up.out);
}
} // namespace

// ---------------------------------------------------------------------------------------------------- классы секций

static std::string squeeze(std::string_view s) // «cse_alife_human_stalker» и «CSE_ALifeHumanStalker» -> одно и то же
{
    std::string r;
    for (const char c : lower(s))
        if (c != '_' && c != ' ')
            r += c;
    return r;
}

bool SpawnClasses::load(const Vfs& vfs, std::string& error)
{
    engine.clear();
    scripts.clear();
    const std::string path = vfs.find("configs\\system.ltx") ? "configs\\system.ltx" : "config\\system.ltx";
    if (!vfs.find(path))
    {
        error = "нет файла configs\\system.ltx: без настроек игры не узнать, какого класса объекты";
        return false;
    }
    ini.load(vfs, path);
    for (const Class& c : classes)
        for (std::string all = std::string(c.ids) + "|"; !all.empty(); all.erase(0, all.find('|') + 1))
            if (all[0] != '|')
                engine.emplace(all.substr(0, all.find('|')), c.name);

    // class "имя" (родитель) -- во всех скриптах; какой класс у какого номера -- в class_registrator.script.
    std::unordered_map<std::string, std::string> parents;
    const auto code = [&](const File& f)
    {
        bytes b;
        vfs.read(f, b);
        std::string s;
        for (size_t i = 0; i < b.size();)
            if (b[i] == '-' && i + 1 < b.size() && b[i + 1] == '-')
            {
                if (i + 3 < b.size() && b[i + 2] == '[' && b[i + 3] == '[')
                    while (i + 1 < b.size() && !(b[i] == ']' && b[i + 1] == ']'))
                        ++i;
                else
                    while (i < b.size() && b[i] != '\n')
                        ++i;
            }
            else
                s += char(b[i++]);
        return s;
    };
    const auto quoted = [](const std::string& s, size_t& at) // следующая строка в кавычках
    {
        const size_t a = s.find_first_of("\"'", at);
        if (a == std::string::npos)
            return std::string();
        const size_t b = s.find(s[a], a + 1);
        at = b == std::string::npos ? s.size() : b + 1;
        return s.substr(a + 1, at - a - 2);
    };
    for (size_t i = vfs.first_in("scripts\\"); i < vfs.files().size() && vfs.files()[i].path.rfind("scripts\\", 0) == 0; ++i)
    {
        if (!ends_with(vfs.files()[i].path, ".script"))
            continue;
        const std::string s = code(vfs.files()[i]);
        for (size_t at = s.find("class"); at != std::string::npos; at = s.find("class", at + 5))
        {
            size_t p = at + 5;
            while (p < s.size() && (s[p] == ' ' || s[p] == '\t'))
                ++p;
            if (p >= s.size() || s[p] != '"')
                continue;
            const std::string name = quoted(s, p);
            while (p < s.size() && u8(s[p]) <= ' ')
                ++p;
            if (p < s.size() && s[p] == '(')
                parents[name] = trim(s.substr(p + 1, s.find(')', p) - p - 1));
        }
    }
    if (const File* f = vfs.find("scripts\\class_registrator.script"))
    {
        const std::string s = code(*f);
        for (size_t at = s.find("cs_register"); at != std::string::npos; at = s.find("cs_register", at + 11))
        {
            const size_t end = s.find(')', at);
            size_t p = at;
            quoted(s, p); // класс клиента
            std::string cls = quoted(s, p);
            const std::string id = trim(quoted(s, p));
            if (p > end || id.empty())
                continue;
            std::string found;
            for (int i = 0; i < 16; ++i)
            {
                if (const size_t dot = cls.rfind('.'); dot != std::string::npos)
                    cls = cls.substr(dot + 1);
                std::string n = squeeze(cls);
                for (const auto& [lua, cpp] : { std::pair{ "csecustomzone", "csealifecustomzone" }, std::pair{ "cseanomalouszone", "csealifeanomalouszone" },
                         std::pair{ "csetorridzone", "csealifetorridzone" }, std::pair{ "csezonevisual", "csealifezonevisual" } })
                    if (n == lua)
                        n = cpp;
                if (class_by_name(n))
                {
                    found = n;
                    break;
                }
                const auto up = parents.find(cls);
                if (up == parents.end())
                    break;
                cls = up->second;
            }
            scripts[id] = found;
        }
    }
    return true;
}

std::string SpawnClasses::clsid(std::string_view section) const
{
    const std::string* v = ini.value(section, "class");
    if (!v)
        return {};
    std::string s = trim(*v);
    std::erase(s, '"');
    return trim(s);
}

std::string SpawnClasses::find(std::string_view section) const
{
    const std::string id = clsid(section);
    if (const auto s = scripts.find(id); s != scripts.end())
        return s->second;
    const auto e = engine.find(id);
    return e == engine.end() ? std::string() : e->second;
}

bool SpawnClasses::scripted(std::string_view section) const { return scripts.contains(clsid(section)); }

// ---------------------------------------------------------------------------------------------------- граф и сетка

bool SpawnGraph::load(const bytes& graph)
{
    vertices.clear();
    levels.clear();
    Reader r(graph);
    const u32 version = r.get<u8>(), count = r.get<u16>();
    r.skip(8 + 16); // рёбра, точки артефактов, номер графа
    const u32 level_count = r.get<u8>();
    if (!r.ok || version < 8 || version > 10)
        return false;
    for (u32 i = 0; i < level_count && r.ok; ++i)
    {
        Level l;
        l.name = lower(r.text());
        r.skip(12);
        l.id = r.get<u8>();
        r.text();
        if (const u8* p = r.skip(16))
            std::memcpy(l.guid.data(), p, 16);
        levels.push_back(l);
    }
    for (u32 i = 0; i < count && r.ok; ++i)
    {
        Vertex v{};
        for (float& f : v.local)
            f = r.get<float>();
        r.skip(12);
        const u32 n = r.get<u32>();
        v.level = u8(n);
        v.level_vertex = n >> 8;
        r.skip(4 + 4 + 4 + 2);
        vertices.push_back(v);
    }
    return r.ok;
}

const char* SpawnGraph::level_of(u32 game_vertex) const
{
    if (game_vertex < vertices.size())
        for (const Level& l : levels)
            if (l.id == vertices[game_vertex].level)
                return l.name.c_str();
    return nullptr;
}

namespace
{
// Сетка, по которой ходят (level.ai), и к какой вершине графа относится каждая её клетка.
struct AiMap
{
    bool ok = false;
    std::string why;
    float cell = 0.7f;
    struct Node
    {
        float x, y, z;
    };
    std::vector<Node> nodes;
    std::vector<std::pair<u16, float>> cross;

    void load(const Vfs& vfs, const std::string& level, const bytes& graph, const SpawnGraph& g)
    {
        bytes b;
        if (!vfs.read("levels\\" + level + "\\level.ai", b))
        {
            why = "нет файла levels\\" + level + "\\level.ai";
            return;
        }
        Reader r(b);
        const u32 version = r.get<u32>(), count = r.get<u32>();
        cell = r.get<float>();
        const float high = r.get<float>();
        float box[6];
        for (float& f : box)
            f = r.get<float>();
        r.skip(16);
        const size_t size = version <= 9 ? 21 : version == 10 ? 23 : 0; // дальше у Borsht и SkyLoader другая упаковка
        const u32 row = u32(std::floor((box[5] - box[2]) / cell + 1e-5f + 1.5f));
        if (!r.ok || !size || r.left() < size_t(count) * size || !row)
        {
            why = format("level.ai версии %u не понимаю", version);
            return;
        }
        nodes.reserve(count);
        for (u32 i = 0; i < count; ++i)
        {
            const u8* p = r.skip(size) + size - 5;
            const u32 xz = p[0] | p[1] << 8 | p[2] << 16, y = p[3] | p[4] << 8;
            nodes.push_back({ float(xz / row) * cell + box[0], float(y) / 65535.f * high + box[1], float(xz % row) * cell + box[2] });
        }
        // Связь с графом: у «Тени Чернобыля» рядом лежит level.gct, у остальных она внутри графа спауна, по уровню подряд.
        bytes gct;
        Reader t;
        if (vfs.read("levels\\" + level + "\\level.gct", gct))
        {
            Reader whole(gct);
            if (!whole.chunk(1, t))
                t = {};
            Reader h;
            if (!whole.chunk(0, h) || h.size < 12)
                t = {};
        }
        else
            t = inside(graph, g, level);
        for (u32 i = 0; i < count && t.left() >= 6; ++i)
        {
            const u16 v = t.get<u16>();
            cross.emplace_back(v, t.get<float>());
        }
        if (cross.size() != count)
            why = "не нашлась связь сетки уровня с графом";
        ok = cross.size() == count;
    }

    static Reader inside(const bytes& graph, const SpawnGraph& g, const std::string& level)
    {
        Reader r(graph);
        r.get<u8>();
        const u32 vertices = r.get<u16>(), edges = r.get<u32>(), points = r.get<u32>();
        r.skip(16);
        const u32 levels = r.get<u8>();
        for (u32 i = 0; i < levels; ++i)
            r.text(), r.skip(13), r.text(), r.skip(16);
        r.skip(size_t(vertices) * 42 + size_t(edges) * 6 + size_t(points) * 20);
        for (u32 i = 0; i < levels && r.ok; ++i)
        {
            const u32 size = r.get<u32>(); // вместе с самим числом
            if (size < 4 + 44)
                break;
            const u8* p = r.skip(size - 4);
            if (!p)
                break;
            Reader t(p, size - 4);
            t.skip(12);
            const u8* guid = t.skip(16);
            t.skip(16);
            for (const SpawnGraph::Level& l : g.levels)
                if (l.name == level && std::memcmp(l.guid.data(), guid, 16) == 0)
                    return Reader(p + 44, size - 48);
        }
        return {};
    }

    // Ближайшая клетка: по горизонтали своя или соседняя, по высоте -- под ногами.
    bool nearest(const float* p, u32& node, float& off) const
    {
        float best = 1e30f;
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const float x = nodes[i].x - p[0], y = nodes[i].y - p[1], z = nodes[i].z - p[2], d = x * x + z * z + y * y * (y > 0.5f ? 9.f : 1.f);
            if (d < best)
            {
                best = d;
                node = u32(i);
            }
        }
        off = std::sqrt(best);
        return best < 1e30f;
    }
};

struct Point
{
    std::string name;
    float p[3];
    u32 flags, level_vertex;
    u16 game_vertex;
};

void chunk(bytes& out, u32 id, const bytes& body)
{
    const u32 h[2] = { id, u32(body.size()) };
    out.insert(out.end(), reinterpret_cast<const u8*>(h), reinterpret_cast<const u8*>(h + 2));
    out.insert(out.end(), body.begin(), body.end());
}
bytes word(u32 x)
{
    bytes b(4);
    std::memcpy(b.data(), &x, 4);
    return b;
}

// Путь: имя, точки, связи между ними.
bool path_to_text(const bytes& data, Section& s, u32& game_vertex)
{
    Reader in(data), name, body, a, points, edges;
    if (!in.chunk(0, name) || !in.chunk(1, body) || !body.chunk(0, a) || !body.chunk(1, points))
        return false;
    body.chunk(2, edges);
    s.name = name.text();
    const u32 count = a.get<u32>();
    Reader one;
    u32 id, n = 0;
    std::vector<u32> ids;
    while (points.next_chunk(id, one))
    {
        Reader i, d;
        if (id != n++ || !one.chunk(0, i) || !one.chunk(1, d))
            return false;
        ids.push_back(i.get<u32>());
        Io io(s, d.data, d.size);
        io.prefix = format("p%u:", ids.back());
        io.str("name", nullptr);
        io.vec3("position", std::nullopt);
        io.flags("flags", 4, 0);
        io.u32_("level_vertex_id", must);
        const u32 g = io.u16_("game_vertex_id", must);
        if (n == 1)
            game_vertex = g;
        if (!io.in.ok || !io.in.eof())
            return false;
    }
    while (!edges.eof() && edges.ok)
    {
        const u32 from = edges.get<u32>(), many = edges.get<u32>();
        std::string t;
        for (u32 i = 0; i < many && edges.ok; ++i)
        {
            const u32 to = edges.get<u32>();
            const float w = edges.get<float>();
            t += format("%sp%u(%s)", i ? ", " : "", to, number(w).c_str());
        }
        s.keys.emplace_back(format("p%u:links", from), Value{ t, 0, false });
    }
    // Связи -- рядом со своей точкой.
    std::stable_sort(s.keys.begin(), s.keys.end(), [](const auto& x, const auto& y) { return atoi(x.first.c_str() + 1) < atoi(y.first.c_str() + 1); });
    return n == count && edges.ok && name.ok;
}

bytes path_to_bytes(Section& s, std::vector<Issue>& issues)
{
    bytes out, body, points, edges;
    Io top(s, issues);
    if (s.find("raw_path"))
    {
        top.raw("raw_path", 0);
        return top.out;
    }
    std::vector<u32> ids;
    for (const auto& [k, v] : s.keys)
        if (k.size() > 2 && k[0] == 'p' && isdigit(u8(k[1])) && k.find(':') != std::string::npos)
            if (const u32 id = u32(atoi(k.c_str() + 1)); std::find(ids.begin(), ids.end(), id) == ids.end())
                ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    if (ids.empty())
        top.fail(nullptr, "у пути нет ни одной точки");
    for (size_t i = 0; i < ids.size(); ++i)
    {
        Io io(s, issues);
        io.prefix = format("p%u:", ids[i]);
        io.str("name", nullptr);
        io.vec3("position", std::nullopt);
        io.flags("flags", 4, 0);
        io.u32_("level_vertex_id", must);
        io.u16_("game_vertex_id", must);
        bytes one;
        chunk(one, 0, word(ids[i]));
        chunk(one, 1, io.out);
        chunk(points, u32(i), one);
        if (const Value* f = io.look("links"))
        {
            const std::vector<std::string> parts = split(f->text);
            const bytes a = word(ids[i]), b = word(u32(parts.size()));
            edges.insert(edges.end(), a.begin(), a.end());
            edges.insert(edges.end(), b.begin(), b.end());
            for (const std::string& p : parts)
            {
                const size_t open = p.find('(');
                const u32 to = p.size() > 1 && p[0] == 'p' ? u32(atoi(p.c_str() + 1)) : ~0u;
                float w = 1;
                if (open != std::string::npos && (p.back() != ')' || !number(trim(p.substr(open + 1, p.size() - open - 2)), w)))
                    io.fail(f, "связь «" + cp1251_to_utf8(p) + "» должна выглядеть так: p1(1)");
                if (std::find(ids.begin(), ids.end(), to) == ids.end())
                    io.fail(f, "связь ведёт в точку, которой нет: " + cp1251_to_utf8(p));
                const bytes c = word(to);
                edges.insert(edges.end(), c.begin(), c.end());
                edges.insert(edges.end(), reinterpret_cast<u8*>(&w), reinterpret_cast<u8*>(&w) + 4);
            }
        }
    }
    for (const auto& [k, v] : s.keys)
        if (!v.used && k != "index")
            top.fail(&v, "у точки пути нет поля «" + cp1251_to_utf8(k) + "»");
    chunk(body, 0, word(u32(ids.size())));
    chunk(body, 1, points);
    chunk(body, 2, edges);
    bytes name(s.name.begin(), s.name.end());
    name.push_back(0);
    chunk(out, 0, name);
    chunk(out, 1, body);
    return out;
}

std::string file_part(std::string level)
{
    for (char& c : level)
        if (!isalnum(u8(c)) && c != '_' && c != '-')
            c = '_';
    return level.empty() ? "unknown" : level;
}
} // namespace

// ---------------------------------------------------------------------------------------------------- распаковка

bool spawn_unpack(const bytes& file, const bytes& game_graph, const SpawnClasses& table, const fs::path& folder, SpawnStats& stats, std::string& error)
{
    stats = {};
    const Reader in(file);
    Reader h, body, count, list, edges, art, ways, graph;
    if (!in.chunk(0, h) || !in.chunk(1, body) || !in.chunk(2, art) || !in.chunk(3, ways) || h.size != 44 || !body.chunk(1, list))
    {
        error = "это не all.spawn: нет нужных частей";
        return false;
    }
    body.chunk(2, edges);
    const bool own_graph = in.chunk(4, graph);
    SpawnGraph map;
    map.load(own_graph ? bytes(graph.data, graph.data + graph.size) : game_graph);

    Section top;
    top.name = "all";
    const u32 version = h.get<u32>();
    const u8 *guid = h.skip(16), *graph_guid = h.skip(16);
    h.get<u32>();
    const u32 levels = h.get<u32>();
    for (const auto& [k, v] : { std::pair<const char*, std::string>{ "version", std::to_string(version) }, { "guid", hex(guid, 16) }, { "graph_guid", hex(graph_guid, 16) },
             { "level_count", std::to_string(levels) } })
        top.keys.emplace_back(k, Value{ v, 0, false });

    std::map<std::string, std::string> texts; // имя файла -> содержимое
    std::map<std::string, size_t> strangers;  // секции, у которых не узнали класс
    std::vector<Issue> bad;
    u32 number_ = 0;
    Reader one;
    for (u32 next = 0; list.next_chunk(number_, one); ++next)
    {
        Reader i, data, a, b;
        if (number_ != next || !one.chunk(0, i) || !one.chunk(1, data) || !data.chunk(0, a) || !data.chunk(1, b) || a.size < 2 || b.size < 2)
        {
            error = format("объект %u повреждён", next);
            return false;
        }
        const u32 id = i.get<u16>();
        const u8 *state = a.data + 2, *update = b.data + 2;
        const size_t sn = a.size - 2, un = b.size - 2;
        Section s;
        s.name = std::to_string(id);
        // Секция и имя стоят первыми: по ним находится класс.
        Reader peek(state, sn);
        peek.get<u16>();
        const std::string section = peek.text(), name = peek.text();
        const Class* c = class_by_name(table.find(section));
        bool good = object_to_text(state, sn, update, un, c, int(id), s);
        if (good) // собрать обратно и сверить
        {
            Section copy = s;
            bytes x, y;
            bad.clear();
            object_to_bytes(copy, c, int(id), bad, x, y);
            good = bad.empty() && x.size() == sn && y.size() == un && !std::memcmp(x.data(), state, sn) && !std::memcmp(y.data(), update, un);
        }
        std::string level;
        if (!good)
        {
            ++stats.raw;
            if (!c)
                ++strangers[section];
            s.keys.clear();
            for (const auto& [k, v] : { std::pair<const char*, std::string>{ "section_name", section }, { "name", name }, { "raw_state", hex(state, sn) }, { "raw_update", hex(update, un) } })
                s.keys.emplace_back(k, Value{ v, 0, false });
        }
        else if (const Value* g = s.find("game_vertex_id"))
            if (const char* l = map.level_of(u32(atoi(g->text.c_str()))))
                level = l;
        write_section(texts["alife_" + file_part(level) + ".ltx"], s);
        ++stats.objects;
    }
    stats.unknown = strangers.size();

    Reader paths;
    if (ways.chunk(1, paths))
        for (u32 next = 0; paths.next_chunk(number_, one); ++next)
        {
            const bytes data(one.data, one.data + one.size);
            Section s;
            u32 vertex = ~0u;
            bool good = number_ == next && path_to_text(data, s, vertex);
            if (good)
            {
                Section copy = s;
                bad.clear();
                good = path_to_bytes(copy, bad) == data && bad.empty() && s.name.find(']') == std::string::npos;
            }
            if (!good)
            {
                ++stats.raw;
                s.name = s.name.empty() ? format("path%u", next) : s.name;
                s.keys = { { "raw_path", Value{ hex(data.data(), data.size()), 0, false } } };
            }
            s.keys.insert(s.keys.begin(), { "index", Value{ std::to_string(next), 0, false } });
            const char* l = good ? map.level_of(vertex) : nullptr;
            write_section(texts["way_" + file_part(l ? l : "") + ".ltx"], s);
            ++stats.paths;
        }

    std::error_code ec;
    fs::create_directories(folder, ec);
    for (const auto& e : fs::directory_iterator(folder, ec)) // прошлая распаковка
        if (const std::string n = path_utf8(e.path().filename()); (n.rfind("alife_", 0) == 0 || n.rfind("way_", 0) == 0) && ends_with(n, ".ltx"))
            fs::remove(e.path(), ec);
    const auto put = [&](const std::string& name, const std::string& text)
    {
        ++stats.files;
        return write_file(folder / name, text.data(), text.size(), error);
    };
    std::string head_text = utf8_to_cp1251("; Спаун игры текстом. Собрать обратно: «Спаун > Собрать» в xrStudio или xrsdk spawn pack.\r\n"
                                           "; Новый объект -- секция [+любое имя], номер даст сборка. level_vertex_id = auto и game_vertex_id = auto -- место найдётся по position.\r\n"
                                           "; Поле, которого нет в объекте, имеет обычное значение.\r\n\r\n");
    write_section(head_text, top);
    if (!put("all.ltx", head_text))
        return false;
    for (const auto& [name, text] : texts)
        if (!put(name, text))
            return false;
    const auto binary = [&](const char* name, const Reader& r, bool keep)
    {
        if (!keep)
            fs::remove(folder / name, ec);
        return !keep || write_file(folder / name, r.data, r.size, error);
    };
    if (!binary("artefacts.bin", art, true) || !binary("graph.bin", graph, own_graph) || !binary("edges.bin", edges, edges.size > 0))
        return false;

    // Последняя проверка -- по готовым файлам: собранное должно совпасть с исходным.
    bytes back;
    SpawnStats again;
    bad.clear();
    spawn_pack(folder, game_graph, table, nullptr, back, again, bad);
    if (back != file)
    {
        size_t at = 0;
        while (at < back.size() && at < file.size() && back[at] == file[at])
            ++at;
        error = bad.empty() ? format("распаковалось, но обратно собирается иначе с байта %zu: пришлите этот файл разработчикам", at) : describe(bad[0]);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------- сборка

bool spawn_pack(const fs::path& folder, const bytes& game_graph, const SpawnClasses& table, const Vfs* vfs, bytes& out, SpawnStats& stats, std::vector<Issue>& issues)
{
    stats = {};
    out.clear();
    std::vector<fs::path> files;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(folder, ec))
        if (ends_with(path_utf8(e.path()), ".ltx"))
            files.push_back(e.path());
    std::sort(files.begin(), files.end());
    std::vector<Section> top, objects, ways;
    std::map<std::string, std::string> level_of_file;
    for (const fs::path& f : files)
    {
        bytes b;
        const std::string name = path_utf8(f.filename());
        if (!read_file(f, b))
            issues.push_back({ 2, name, 0, "не читается" });
        const bool way = name.rfind("way_", 0) == 0, alife = name.rfind("alife_", 0) == 0;
        if (!way && !alife && name != "all.ltx")
            continue;
        if (way || alife)
            level_of_file[name] = name.substr(way ? 4 : 6, name.size() - (way ? 8 : 10));
        read_text(b, name, way ? ways : alife ? objects : top, issues);
        ++stats.files;
    }
    const auto all = std::find_if(top.begin(), top.end(), [](const Section& s) { return s.name == "all"; });
    if (all == top.end())
    {
        issues.push_back({ 2, "all.ltx", 0, "нет файла или секции [all]: папка не похожа на распакованный спаун" });
        return false;
    }
    bytes art, edges, graph;
    if (!read_file(folder / "artefacts.bin", art))
        issues.push_back({ 2, "artefacts.bin", 0, "не читается" });
    const bool own_graph = read_file(folder / "graph.bin", graph);
    read_file(folder / "edges.bin", edges);
    const bytes& g = own_graph ? graph : game_graph;
    SpawnGraph map;
    const bool mapped = map.load(g);
    if (!mapped && vfs)
        issues.push_back({ 1, "", 0, "граф переходов не прочитан: места объектов не проверяются" });

    // Место по координатам.
    std::map<std::string, AiMap> maps;
    const auto place = [&](Section& s, const std::string& prefix, const std::string& way_off)
    {
        const Value *lv = s.find(prefix + "level_vertex_id"), *gv = s.find(prefix + "game_vertex_id"), *pos = s.find(prefix + "position");
        const auto automatic = [](const Value* v) { return !v || v->text == "auto" || v->text == "-"; };
        if ((!automatic(lv) && !automatic(gv)) || !pos || s.find("raw_state") || s.find("raw_path"))
            return;
        const auto fail = [&](const std::string& t) { issues.push_back({ 2, s.file, lv ? lv->line : s.line, "[" + cp1251_to_utf8(s.name) + "] " + t }); };
        float p[3]{};
        const std::vector<std::string> parts = split(pos->text);
        if (parts.size() != 3 || !number(parts[0], p[0]) || !number(parts[1], p[1]) || !number(parts[2], p[2]))
            return; // про саму position скажет разбор
        const std::string level = level_of_file[s.file];
        AiMap& m = maps[level];
        if (!m.ok && m.why.empty())
        {
            if (vfs)
                m.load(*vfs, level, g, map);
            else
                m.why = "не открыты файлы игры";
        }
        u32 node = 0;
        float off = 0;
        if (!m.ok || !m.nearest(p, node, off))
        {
            fail("место по координатам не найти: " + m.why);
            return;
        }
        if (off > 3.f)
            issues.push_back({ 1, s.file, pos->line, format("[%s] до ближайшего места, где ходят, %.1f м: проверьте координаты", cp1251_to_utf8(s.name).c_str(), off) });
        s.set(prefix + "level_vertex_id", std::to_string(node));
        s.set(prefix + "game_vertex_id", std::to_string(m.cross[node].first));
        if (!way_off.empty())
            s.set(way_off, number(m.cross[node].second));
    };

    // Номера: прежние остаются, новым -- следующие по порядку.
    std::map<int, Section*> order;
    std::vector<Section*> fresh;
    for (Section& s : objects)
    {
        const bool numeric = !s.name.empty() && std::all_of(s.name.begin(), s.name.end(), [](char c) { return isdigit(u8(c)); });
        if (!numeric && (s.name.empty() || s.name[0] != '+'))
            issues.push_back({ 2, s.file, s.line, "[" + cp1251_to_utf8(s.name) + "]: объект -- это номер или [+имя] для нового" });
        else if (!numeric)
            fresh.push_back(&s);
        else if (const auto [it, ok] = order.emplace(atoi(s.name.c_str()), &s); !ok)
            issues.push_back({ 2, s.file, s.line, format("объект [%s] уже есть: %s:%d. Для копии напишите [+имя]", s.name.c_str(), it->second->file.c_str(), it->second->line) });
    }
    for (Section* s : fresh)
        order.emplace(order.empty() ? 0 : order.rbegin()->first + 1, s);
    if (!order.empty() && order.rbegin()->first > 65534)
        issues.push_back({ 2, "", 0, "объектов больше, чем бывает в игре (65535)" });

    std::map<std::string, const Section*> stories, zones;
    std::map<std::string, std::string> tails; // чем кончаются объекты этой секции
    for (const auto& [id, s] : order)
        if (const Value *t = s->find("raw_script_state"), *n = s->find("section_name"); t && n)
            tails.emplace(n->text, t->text);
    // Флаги нового объекта -- как у большинства таких же: у ящика они не те, что у сталкера.
    std::map<std::string, std::map<std::string, int>> flags;
    for (const auto& [id, s] : order)
        if (const Value *f = s->find("object_flags"), *n = s->find("section_name"); n && !s->find("raw_state") && s->name[0] != '+')
        {
            const std::string v = f ? f->text : "0xffffffff";
            ++flags[n->text][v];
            if (const Class* c = class_by_name(table.find(n->text)))
                ++flags[std::string("*") + c->name][v];
        }
    bytes list;
    u32 index = 0;
    const Value* common_version = nullptr;
    const Value* common_script = nullptr;
    for (const auto& [id, s] : order)
        if (s->find("version") && s->find("script_version"))
        {
            common_version = s->find("version");
            common_script = s->find("script_version");
            break;
        }
    const Value cv = common_version ? *common_version : Value{ "128", 0, false }, cs = common_script ? *common_script : Value{ "12", 0, false };
    for (const auto& [id, s] : order)
    {
        const auto note = [&](int level, const Value* at, const std::string& t) { issues.push_back({ level, s->file, at ? at->line : s->line, "[" + cp1251_to_utf8(s->name) + "] " + t }); };
        const Value* section = s->find("section_name");
        if (!section)
        {
            note(2, nullptr, "нет поля section_name");
            continue;
        }
        const Class* c = class_by_name(table.find(section->text));
        const bool raw = s->find("raw_state") != nullptr;
        if (!raw && !table.known(section->text))
        {
            std::string t = "в настройках игры нет секции «" + cp1251_to_utf8(section->text) + "»: игра вылетит";
            note(2, section, t);
            continue;
        }
        if (!raw && !c)
        {
            note(2, section, "у секции «" + cp1251_to_utf8(section->text) + "» нет класса сервера: такой объект не поставить");
            continue;
        }
        if (!s->find("version"))
            s->set("version", cv.text);
        if (!s->find("script_version"))
            s->set("script_version", cs.text);
        if (!raw && s->name[0] == '+' && !s->find("object_flags"))
        {
            auto f = flags.find(section->text);
            f = f == flags.end() ? flags.find(std::string("*") + c->name) : f;
            if (f != flags.end())
                s->set("object_flags", std::max_element(f->second.begin(), f->second.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first);
        }
        place(*s, "", "distance");
        if (!raw && table.scripted(section->text) && !s->find("raw_script_state"))
            if (const auto t = tails.find(section->text); t != tails.end() && s->name[0] == '+')
                s->set("raw_script_state", t->second); // без своего хвоста скрипт прочтёт чужое
        bytes state, update, a, b, data, one;
        object_to_bytes(*s, c, id, issues, state, update);
        if (state.size() > 65535 || update.size() > 65535)
            note(2, nullptr, "объект больше 64 КБ");
        const u16 x = u16(state.size()), y = u16(update.size());
        a.assign(reinterpret_cast<const u8*>(&x), reinterpret_cast<const u8*>(&x) + 2);
        a.insert(a.end(), state.begin(), state.end());
        b.assign(reinterpret_cast<const u8*>(&y), reinterpret_cast<const u8*>(&y) + 2);
        b.insert(b.end(), update.begin(), update.end());
        chunk(data, 0, a);
        chunk(data, 1, b);
        chunk(one, 0, bytes{ u8(id), u8(id >> 8) });
        chunk(one, 1, data);
        chunk(list, index++, one);
        ++stats.objects;
        stats.raw += raw;

        // То, от чего игра падает уже при запуске.
        if (raw || !vfs)
            continue;
        if (const Value* v = s->find("story_id"); v && v->text != "-1" && v->text != "4294967295")
            if (const auto [it, ok] = stories.emplace(v->text, s); !ok)
                note(2, v, format("story_id %s уже занят: %s:%d. Игра вылетит при начале", v->text.c_str(), it->second->file.c_str(), it->second->line));
        if (const Value* v = s->find("name"); v && c->state == restrictor)
            if (const auto [it, ok] = zones.emplace(s->file + v->text, s); !ok)
                note(1, v, format("зона с таким именем уже есть: %s:%d", it->second->file.c_str(), it->second->line));
        if (const Value* v = s->find("game_vertex_id"); v && mapped)
        {
            const char* l = map.level_of(u32(strtoul(v->text.c_str(), nullptr, 0)));
            if (!l)
                note(2, v, "вершины графа " + v->text + " нет");
            else if (file_part(l) != level_of_file[s->file] && level_of_file[s->file] != "unknown")
                note(1, v, std::string("вершина графа -- с уровня ") + l + ", а объект лежит в файле другого уровня");
        }
        if (const Value* v = s->find("visual_name"); v && !v->text.empty())
        {
            const std::string m = game_path("meshes\\" + v->text + (ends_with(lower(v->text), ".ogf") ? "" : ".ogf"));
            // Свои модели уровня («meshes\brkbl#0.ogf») лежат рядом с ним, а не в общей папке.
            if (v->text.find('#') == std::string::npos && !vfs->find(m))
                note(1, v, "нет модели " + cp1251_to_utf8(m));
        }
        if (const Value* v = s->find("custom_data"))
        {
            if (const std::string script = script_of(v->text); !script.empty())
            {
                ++stats.scripts;
                const Value* section = s->find("section_name");
                const std::string* bind = section ? table.config().value(section->text, "script_binding") : nullptr;
                if (!vfs->find(lower("scripts\\" + script + ".script")))
                    note(1, v, "нет скрипта scripts\\" + cp1251_to_utf8(script) + ".script");
                if (!bind || bind->find("bind_physic_object") == std::string::npos)
                    note(1, v, "скрипт из секции [sdk] работает только у physic_object и physic_destroyable_object");
            }
            std::set<std::string> seen;
            int line = v->line;
            for (size_t at = 0; at < v->text.size(); ++line)
            {
                const size_t e = std::min(v->text.find('\n', at), v->text.size());
                const std::string t = trim(v->text.substr(at, e - at));
                at = e + 1;
                if (!t.empty() && t[0] == '[')
                {
                    const size_t z = t.find(']');
                    if (z == std::string::npos)
                        issues.push_back({ 2, s->file, line + 1, "в custom_data не закрыта скобка «]»" });
                    else if (!seen.insert(lower(t.substr(0, z))).second)
                        issues.push_back({ 2, s->file, line + 1, "в custom_data секция " + cp1251_to_utf8(t.substr(0, z + 1)) + " стоит дважды: игра вылетит" });
                }
            }
        }
    }

    // Пути: прежний порядок, новые в конце.
    std::map<std::string, const Section*> names;
    std::stable_sort(ways.begin(), ways.end(), [](const Section& a, const Section& b)
        {
            const Value *x = a.find("index"), *y = b.find("index");
            return (x ? u32(atoi(x->text.c_str())) : ~0u) < (y ? u32(atoi(y->text.c_str())) : ~0u);
        });
    bytes way_list;
    u32 way_count = 0;
    for (Section& s : ways)
    {
        if (const auto [it, ok] = names.emplace(s.name, &s); !ok)
            issues.push_back({ 2, s.file, s.line, "путь [" + cp1251_to_utf8(s.name) + format("] уже есть: %s:%d", it->second->file.c_str(), it->second->line) });
        std::set<std::string> points;
        for (const auto& [k, v] : s.keys)
            if (k.size() > 2 && k[0] == 'p' && isdigit(u8(k[1])) && k.find(':') != std::string::npos)
                points.insert(k.substr(0, k.find(':') + 1));
        for (const std::string& p : points)
            place(s, p, "");
        const bytes one = path_to_bytes(s, issues);
        chunk(way_list, way_count++, one);
        ++stats.paths;
    }

    const auto value = [&](const char* k) -> const Value&
    {
        static const Value none;
        const Value* v = all->find(k);
        if (!v)
            issues.push_back({ 2, all->file, all->line, std::string("нет поля ") + k });
        return v ? *v : none;
    };
    bytes h;
    const auto add = [&](const bytes& b) { h.insert(h.end(), b.begin(), b.end()); };
    add(word(u32(atoi(value("version").text.c_str()))));
    for (const char* k : { "guid", "graph_guid" })
    {
        Section t;
        t.keys.emplace_back(k, value(k));
        t.file = all->file;
        Io io(t, issues);
        io.raw(k, 0);
        io.out.resize(16);
        add(io.out);
    }
    add(word(u32(order.size())));
    add(word(u32(atoi(value("level_count").text.c_str()))));
    if (std::any_of(issues.begin(), issues.end(), [](const Issue& i) { return i.level == 2; }))
        return false;
    bytes body, w;
    chunk(body, 0, word(u32(order.size())));
    chunk(body, 1, list);
    chunk(body, 2, edges);
    chunk(w, 0, word(way_count));
    chunk(w, 1, way_list);
    chunk(out, 0, h);
    chunk(out, 1, body);
    chunk(out, 2, art);
    chunk(out, 3, w);
    if (own_graph)
        chunk(out, 4, graph);
    return true;
}
} // namespace xrsdk
