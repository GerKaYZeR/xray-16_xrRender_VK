#include "json.h"

#include <charconv>
#include <cmath>

namespace xrsdk
{
const Json& Json::operator[](std::string_view key) const
{
    static const Json none;
    for (const auto& [k, v] : object_items)
        if (k == key)
            return v;
    return none;
}

Json& Json::operator[](std::string_view key)
{
    if (kind == Type::null)
        kind = Type::object;
    for (auto& [k, v] : object_items)
        if (k == key)
            return v;
    object_items.emplace_back(std::string(key), Json());
    return object_items.back().second;
}

bool Json::has(std::string_view key) const
{
    for (const auto& [k, v] : object_items)
        if (k == key)
            return true;
    return false;
}

void Json::push(Json v)
{
    kind = Type::array;
    array_items.push_back(std::move(v));
}

static void write_text(std::string& o, const std::string& s)
{
    o += '"';
    for (const char c : s)
        switch (c)
        {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': o += "\\r"; break;
        case '\t': o += "\\t"; break;
        default:
            if (u8(c) < 32)
                o += format("\\u%04x", c);
            else
                o += c;
        }
    o += '"';
}

void Json::write(std::string& o, int indent, int level) const
{
    const auto line = [&](int n)
    {
        if (!indent)
            return;
        o += '\n';
        o.append(size_t(n * indent), ' ');
    };
    switch (kind)
    {
    case Type::null: o += "null"; break;
    case Type::boolean: o += flag ? "true" : "false"; break;
    case Type::number:
        if (std::isfinite(value))
        {
            char b[32];
            const auto r = std::floor(value) == value && std::fabs(value) < 1e15 ? std::to_chars(b, b + 32, (long long)value) : std::to_chars(b, b + 32, float(value));
            o.append(b, r.ptr);
        }
        else
            o += "0";
        break;
    case Type::string: write_text(o, text); break;
    case Type::array:
    {
        bool flat = true; // векторы -- в одну строку
        for (const Json& v : array_items)
            flat = flat && v.kind != Type::array && v.kind != Type::object && v.kind != Type::string;
        o += '[';
        for (size_t i = 0; i < array_items.size(); ++i)
        {
            if (i)
                o += flat && indent ? ", " : ",";
            if (!flat)
                line(level + 1);
            array_items[i].write(o, indent, level + 1);
        }
        if (!flat && !array_items.empty())
            line(level);
        o += ']';
        break;
    }
    case Type::object:
        o += '{';
        for (size_t i = 0; i < object_items.size(); ++i)
        {
            if (i)
                o += ',';
            line(level + 1);
            write_text(o, object_items[i].first);
            o += indent ? ": " : ":";
            object_items[i].second.write(o, indent, level + 1);
        }
        if (!object_items.empty())
            line(level);
        o += '}';
        break;
    }
}

std::string Json::dump(int indent) const
{
    std::string o;
    write(o, indent, 0);
    return o;
}

namespace
{
struct Parser
{
    std::string_view s;
    size_t at = 0;
    int depth = 0;

    void space()
    {
        while (at < s.size() && (s[at] == ' ' || s[at] == '\n' || s[at] == '\r' || s[at] == '\t'))
            ++at;
    }
    bool word(std::string_view w)
    {
        if (s.substr(at, w.size()) != w)
            return false;
        at += w.size();
        return true;
    }
    bool hex(u32& v)
    {
        v = 0;
        for (int i = 0; i < 4; ++i, ++at)
        {
            const char c = at < s.size() ? s[at] : 0;
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0)
                return false;
            v = v * 16 + u32(d);
        }
        return true;
    }
    bool text(std::string& o)
    {
        if (at >= s.size() || s[at] != '"')
            return false;
        for (++at; at < s.size() && s[at] != '"';)
        {
            char c = s[at++];
            if (c != '\\')
            {
                o += c;
                continue;
            }
            c = at < s.size() ? s[at++] : 0;
            if (c == 'u')
            {
                u32 v, low;
                if (!hex(v))
                    return false;
                if (v >= 0xD800 && v < 0xDC00 && word("\\u") && hex(low))
                    v = 0x10000 + ((v - 0xD800) << 10) + (low - 0xDC00);
                if (v < 0x80)
                    o += char(v);
                else if (v < 0x800)
                    (o += char(0xC0 | v >> 6)) += char(0x80 | (v & 63));
                else if (v < 0x10000)
                    ((o += char(0xE0 | v >> 12)) += char(0x80 | (v >> 6 & 63))) += char(0x80 | (v & 63));
                else
                    (((o += char(0xF0 | v >> 18)) += char(0x80 | (v >> 12 & 63))) += char(0x80 | (v >> 6 & 63))) += char(0x80 | (v & 63));
            }
            else
                o += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        }
        if (at >= s.size())
            return false;
        ++at;
        return true;
    }
    bool any(Json& o)
    {
        space();
        if (at >= s.size() || depth > 64)
            return false;
        const char c = s[at];
        if (c == '{' || c == '[')
        {
            const bool object = c == '{';
            const char close = object ? '}' : ']';
            o = object ? Json::object() : Json::array();
            ++at;
            ++depth;
            space();
            if (at < s.size() && s[at] == close)
            {
                ++at;
                --depth;
                return true;
            }
            for (;;)
            {
                space();
                Json v;
                std::string key;
                if (object)
                {
                    if (!text(key))
                        return false;
                    space();
                    if (at >= s.size() || s[at++] != ':')
                        return false;
                }
                if (!any(v))
                    return false;
                if (object)
                    o[key] = std::move(v);
                else
                    o.push(std::move(v));
                space();
                if (at >= s.size())
                    return false;
                const char e = s[at++];
                if (e == close)
                {
                    --depth;
                    return true;
                }
                if (e != ',')
                    return false;
            }
        }
        if (c == '"')
        {
            std::string t;
            if (!text(t))
                return false;
            o = Json(std::move(t));
            return true;
        }
        if (word("true")) { o = Json(true); return true; }
        if (word("false")) { o = Json(false); return true; }
        if (word("null")) { o = Json(); return true; }
        double v;
        const auto r = std::from_chars(s.data() + at, s.data() + s.size(), v);
        if (r.ec != std::errc())
            return false;
        at = size_t(r.ptr - s.data());
        o = Json(v);
        return true;
    }
};
} // namespace

bool Json::parse(std::string_view s, Json& out, std::string& error)
{
    Parser p{ s };
    if (p.any(out))
    {
        p.space();
        if (p.at == s.size())
            return true;
    }
    size_t line = 1;
    for (size_t i = 0; i < p.at && i < s.size(); ++i)
        line += s[i] == '\n';
    error = format("ошибка в JSON, строка %zu", line);
    return false;
}
} // namespace xrsdk
