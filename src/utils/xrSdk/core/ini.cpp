#include "ini.h"

#include <algorithm>

namespace xrsdk
{
static bool mask(std::string_view text, std::string_view pattern)
{
    if (pattern.empty())
        return text.empty();
    if (pattern[0] == '*')
        return mask(text, pattern.substr(1)) || (!text.empty() && mask(text.substr(1), pattern));
    return !text.empty() && (pattern[0] == '?' || pattern[0] == text[0]) && mask(text.substr(1), pattern.substr(1));
}

void Ini::load(const Vfs& vfs, const std::string& path)
{
    sections.clear();
    index.clear();
    problems.clear();
    parse(vfs, game_path(path), 0);
}

void Ini::parse(const Vfs& vfs, const std::string& path, int depth)
{
    bytes data;
    if (depth > 32 || !vfs.read(path, data))
    {
        problems.push_back("не читается " + path);
        return;
    }
    const size_t slash = path.rfind('\\');
    const std::string folder = slash == std::string::npos ? "" : path.substr(0, slash + 1);
    size_t current = ~size_t(0);
    int line = 0;
    for (size_t at = 0; at < data.size();)
    {
        const auto end = std::find(data.begin() + std::ptrdiff_t(at), data.end(), u8('\n'));
        std::string text(data.begin() + std::ptrdiff_t(at), end);
        at = size_t(end - data.begin()) + 1;
        ++line;
        // Примечание -- «;» или «//» вне кавычек.
        bool quoted = false;
        for (size_t i = 0; i < text.size(); ++i)
        {
            quoted ^= text[i] == '"';
            if (!quoted && (text[i] == ';' || (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')))
            {
                text.resize(i);
                break;
            }
        }
        text = trim(text);
        if (text.empty())
            continue;
        if (text[0] == '#')
        {
            const size_t a = text.find('"'), b = text.find('"', a + 1);
            if (lower(text).rfind("#include", 0) != 0 || a == std::string::npos || b == std::string::npos)
                continue;
            const std::string name = game_path(folder + text.substr(a + 1, b - a - 1));
            if (name.find('*') == std::string::npos)
                parse(vfs, name, depth + 1);
            else
            {
                const size_t cut = name.rfind('\\');
                const std::string where = cut == std::string::npos ? "" : name.substr(0, cut + 1);
                std::vector<std::string> found;
                for (size_t i = vfs.first_in(where); i < vfs.files().size() && vfs.files()[i].path.rfind(where, 0) == 0; ++i)
                    if (const std::string& p = vfs.files()[i].path; p.find('\\', where.size()) == std::string::npos && mask(p, name))
                        found.push_back(p);
                for (const std::string& p : found)
                    parse(vfs, p, depth + 1);
            }
            continue;
        }
        const bool again = text[0] == '!' && text.size() > 1 && text[1] == '['; // правка секции поверх прежней (DLTX)
        if (text[0] == '[' || again)
        {
            const size_t a = again ? 2 : 1, b = text.find(']');
            if (b == std::string::npos)
            {
                problems.push_back(format("%s:%d: нет «]»", path.c_str(), line));
                continue;
            }
            const std::string name = lower(trim(text.substr(a, b - a)));
            const auto [it, fresh] = index.emplace(name, sections.size());
            if (fresh)
                sections.push_back({ name, path, line, {}, {} });
            else if (!again)
                problems.push_back(format("%s:%d: секция [%s] уже есть в %s:%d", path.c_str(), line, name.c_str(), sections[it->second].file.c_str(),
                    sections[it->second].line));
            current = it->second;
            if (const size_t colon = text.find(':', b); colon != std::string::npos)
            {
                sections[current].parents.clear();
                std::string one;
                for (const char c : text.substr(colon + 1) + ",")
                    if (c == ',')
                    {
                        if (one = lower(trim(one)); !one.empty())
                            sections[current].parents.push_back(one);
                        one.clear();
                    }
                    else
                        one += c;
            }
            continue;
        }
        if (current == ~size_t(0))
            continue;
        const size_t eq = text.find('=');
        const std::string key = lower(trim(text.substr(0, eq))), val = eq == std::string::npos ? "" : trim(text.substr(eq + 1));
        auto& keys = sections[current].keys;
        const auto old = std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return k.first == key; });
        if (old == keys.end())
            keys.emplace_back(key, val);
        else
            old->second = val;
    }
}

const IniSection* Ini::find(std::string_view name) const
{
    const auto it = index.find(lower(name));
    return it == index.end() ? nullptr : &sections[it->second];
}

const std::string* Ini::value(std::string_view section, std::string_view key, int depth) const
{
    const IniSection* s = find(section);
    if (!s || depth > 32)
        return nullptr;
    for (const auto& [k, v] : s->keys)
        if (k == key)
            return &v;
    for (size_t i = s->parents.size(); i-- > 0;)
        if (const std::string* v = value(s->parents[i], key, depth + 1))
            return v;
    return nullptr;
}
} // namespace xrsdk
