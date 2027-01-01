#include "common.h"

#include <cstdarg>
#include <cstdio>
#include <fstream>

namespace xrsdk
{
std::string lower(std::string_view s)
{
    std::string o(s);
    for (char& c : o)
        if (c >= 'A' && c <= 'Z')
            c = char(c + 32);
    return o;
}

std::string game_path(std::string_view s)
{
    std::string o = lower(s);
    for (char& c : o)
        if (c == '/')
            c = '\\';
    size_t i = 0;
    while (i < o.size() && o[i] == '\\')
        ++i;
    return o.substr(i);
}

std::string trim(std::string_view s)
{
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && blank(s.front()))
        s.remove_prefix(1);
    while (!s.empty() && blank(s.back()))
        s.remove_suffix(1);
    return std::string(s);
}

bool ends_with(std::string_view s, std::string_view tail)
{
    return s.size() >= tail.size() && s.substr(s.size() - tail.size()) == tail;
}

std::string file_name(std::string_view name)
{
    const size_t p = name.find_last_of("\\/");
    return std::string(p == std::string_view::npos ? name : name.substr(p + 1));
}

std::string file_ext(std::string_view name)
{
    const std::string n = file_name(name);
    const size_t p = n.rfind('.');
    return p == std::string::npos ? std::string() : lower(n.substr(p));
}

std::string format(const char* text, ...)
{
    va_list a, b;
    va_start(a, text);
    va_copy(b, a);
    const int n = vsnprintf(nullptr, 0, text, a);
    va_end(a);
    std::string s(size_t(n > 0 ? n : 0), 0);
    vsnprintf(s.data(), s.size() + 1, text, b);
    va_end(b);
    return s;
}

std::string human_size(u64 size)
{
    if (size < 1024)
        return format("%llu Б", static_cast<unsigned long long>(size));
    if (size < 1024 * 1024)
        return format("%.1f КБ", double(size) / 1024);
    if (size < 1024ull * 1024 * 1024)
        return format("%.1f МБ", double(size) / (1024 * 1024));
    return format("%.2f ГБ", double(size) / (1024.0 * 1024 * 1024));
}

// Верхняя половина cp1251.
static const u16 table_1251[128] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
    0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x0098, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
    0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
    0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7, 0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457,
    0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
    0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
    0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
    0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, 0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F };

static void put_utf8(std::string& o, u32 c)
{
    if (c < 0x80)
        o += char(c);
    else if (c < 0x800)
    {
        o += char(0xC0 | c >> 6);
        o += char(0x80 | (c & 63));
    }
    else
    {
        o += char(0xE0 | c >> 12);
        o += char(0x80 | (c >> 6 & 63));
        o += char(0x80 | (c & 63));
    }
}

std::string cp1251_to_utf8(std::string_view s)
{
    std::string o;
    o.reserve(s.size() + s.size() / 2);
    for (const char ch : s)
    {
        const u8 c = u8(ch);
        put_utf8(o, c < 128 ? c : table_1251[c - 128]);
    }
    return o;
}

std::string utf8_to_cp1251(std::string_view s)
{
    std::string o;
    for (size_t i = 0; i < s.size();)
    {
        const u8 c = u8(s[i]);
        const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        u32 v = c < 0x80 ? c : c & (0xFF >> (n + 1));
        for (size_t k = 1; k < n && i + k < s.size(); ++k)
            v = v << 6 | (u8(s[i + k]) & 63);
        i += n;
        if (v < 128)
        {
            o += char(v);
            continue;
        }
        char found = '?';
        for (int k = 0; k < 128; ++k)
            if (table_1251[k] == v)
                found = char(k + 128);
        o += found;
    }
    return o;
}

std::string path_utf8(const fs::path& p)
{
    const auto s = p.u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

fs::path utf8_path(std::string_view s)
{
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

bool read_file(const fs::path& path, bytes& out)
{
    out.clear();
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f)
        return false;
    const std::streamoff n = f.tellg();
    if (n < 0)
        return false;
    out.resize(size_t(n));
    f.seekg(0);
    if (n && !f.read(reinterpret_cast<char*>(out.data()), n))
    {
        out.clear();
        return false;
    }
    return true;
}

bool write_file(const fs::path& path, const void* data, size_t size, std::string& error)
{
    std::error_code ec;
    if (path.has_parent_path())
        fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp~";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (f && size)
            f.write(static_cast<const char*>(data), std::streamsize(size));
        f.close();
        if (!f)
        {
            fs::remove(tmp, ec);
            error = "не записывается: " + path_utf8(path);
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec)
    {
        error = "не записывается: " + path_utf8(path) + " (" + ec.message() + ")";
        std::error_code ignored;
        fs::remove(tmp, ignored);
        return false;
    }
    return true;
}

u32 crc32(const void* data, size_t size)
{
    static const auto table = []
    {
        std::vector<u32> t(256);
        for (u32 i = 0; i < 256; ++i)
        {
            u32 c = i;
            for (int k = 0; k < 8; ++k)
                c = c & 1 ? c >> 1 ^ 0xEDB88320u : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    u32 c = ~0u;
    const u8* p = static_cast<const u8*>(data);
    for (size_t i = 0; i < size; ++i)
        c = table[(c ^ p[i]) & 255] ^ c >> 8;
    return ~c;
}

bool Reader::next_chunk(u32& id, Reader& out)
{
    if (left() < 8)
        return false;
    id = get<u32>();
    const u32 n = get<u32>();
    const u8* p = skip(n);
    if (!p && n)
        return false;
    out = Reader(p, n);
    return true;
}

bool Reader::chunk(u32 id, Reader& out) const
{
    Reader r(data, size);
    for (u32 i; r.next_chunk(i, out);)
        if (i == id)
            return true;
    out = Reader();
    return false;
}
} // namespace xrsdk
