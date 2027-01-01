#include "archive.h"

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#if defined(_WIN32)
#define seek64 _fseeki64
#define tell64 _ftelli64
#else
#define seek64 fseeko
#define tell64 ftello
#endif

namespace xrsdk
{
static FILE* open_binary(const fs::path& path, bool write)
{
#if defined(_WIN32)
    return _wfopen(path.c_str(), write ? L"wb" : L"rb");
#else
    return fopen(path.c_str(), write ? "wb" : "rb");
#endif
}

Archive::~Archive()
{
    if (file)
        fclose(file);
}

bool Archive::read_raw(u64 at, void* out, size_t n) const
{
    const std::lock_guard hold(lock);
    return file && seek64(file, (long long)at, SEEK_SET) == 0 && fread(out, 1, n, file) == n;
}

bool Archive::parse_toc(const bytes& toc)
{
    entries.clear();
    Reader r(toc);
    while (!r.eof())
    {
        const u16 n = r.get<u16>();
        Entry e;
        e.real = r.get<u32>();
        e.packed = r.get<u32>();
        e.crc = r.get<u32>();
        if (!r.ok || n <= 16 || n > 16 + 520)
            return false;
        const u8* name = r.skip(n - 16u);
        e.at = r.get<u32>();
        if (!r.ok || u64(e.at) + e.packed > size)
            return false;
        e.name.assign(reinterpret_cast<const char*>(name), n - 16u);
        if (std::any_of(e.name.begin(), e.name.end(), [](char c) { return u8(c) < 32; }))
            return false;
        entries.push_back(std::move(e));
    }
    return !entries.empty();
}

std::shared_ptr<Archive> Archive::open(const fs::path& path, std::string& error)
{
    auto a = std::make_shared<Archive>();
    a->path = path;
    a->file = open_binary(path, false);
    const std::string name = path_utf8(path.filename());
    if (!a->file)
    {
        error = name + ": не открывается";
        return nullptr;
    }
    seek64(a->file, 0, SEEK_END);
    a->size = u64(std::max<long long>(0, tell64(a->file)));
    bool found = false;
    for (u64 at = 0; at + 8 <= a->size;)
    {
        u32 head[2];
        if (!a->read_raw(at, head, 8))
            break;
        const u32 id = head[0] & 0x7FFFFFFF;
        const bool packed = head[0] >> 31;
        if (at + 8 + head[1] > a->size)
            break;
        if (id == 666)
        {
            bytes text(head[1]), plain;
            a->read_raw(at + 8, text.data(), text.size());
            if (packed && codec::lzhuf_unpack(text.data(), text.size(), plain, 1 << 20))
                text.swap(plain);
            std::string line;
            for (const u8 c : text)
                if (c == '\n' || c == '\r')
                {
                    const size_t eq = line.find('=');
                    if (eq != std::string::npos)
                        a->header[lower(trim(line.substr(0, eq)))] = trim(line.substr(eq + 1));
                    line.clear();
                }
                else
                    line += char(c);
        }
        else if (id == 1)
        {
            bytes src(head[1]), plain;
            a->read_raw(at + 8, src.data(), src.size());
            if (!packed)
            {
                found = a->parse_toc(src);
                break;
            }
            // Ключ зависит от издания, в самом архиве о нём ничего нет: подходит тот, с которым получился правильный список.
            const bool clear_first = !a->header.empty() || lower(file_ext(name)).rfind(".xdb", 0) == 0;
            const codec::Key order[3] = { clear_first ? codec::Key::none : codec::Key::worldwide,
                clear_first ? codec::Key::worldwide : codec::Key::russian, clear_first ? codec::Key::russian : codec::Key::none };
            for (const codec::Key key : order)
            {
                bytes w = src;
                codec::decrypt(w, key);
                if (codec::lzhuf_unpack(w.data(), w.size(), plain, size_t(std::min<u64>(a->size, 1u << 28))) && a->parse_toc(plain))
                {
                    a->key = key;
                    found = true;
                    break;
                }
            }
            break;
        }
        at += 8 + u64(head[1]);
    }
    if (!found)
    {
        error = name + ": нет оглавления, это не архив игры или неизвестный шифр";
        return nullptr;
    }
    std::string point = game_path(a->header.count("entry_point") ? a->header["entry_point"] : "gamedata");
    if (!point.empty() && point[0] == '$')
        point = point.find('\\') == std::string::npos ? std::string() : point.substr(point.find('\\') + 1);
    if (!point.empty() && point.back() != '\\')
        point += '\\';
    a->root = point;
    const std::string load = lower(a->header.count("auto_load") ? a->header["auto_load"] : "true");
    a->auto_load = load == "true" || load == "on" || load == "yes" || load == "1";
    return a;
}

bool Archive::read(size_t index, bytes& out) const
{
    const Entry& e = entries[index];
    bytes raw(e.packed);
    if (e.packed && !read_raw(e.at, raw.data(), raw.size()))
        return false;
    if (e.packed == e.real)
    {
        out.swap(raw);
        return true;
    }
    return codec::lzo_unpack(raw.data(), raw.size(), out, e.real);
}

size_t Archive::read_head(size_t index, u8* out, size_t n) const
{
    const Entry& e = entries[index];
    n = std::min<size_t>(n, e.real);
    bytes raw(std::min<size_t>(e.packed, e.packed == e.real ? n : n + n / 8 + 64));
    if (raw.empty() || !read_raw(e.at, raw.data(), raw.size()))
        return 0;
    if (e.packed != e.real)
        return codec::lzo_unpack_head(raw.data(), raw.size(), out, n);
    std::memcpy(out, raw.data(), n);
    return n;
}

namespace
{
// Такое сжимать незачем: внутри уже сжатые данные.
bool store_only(const std::string& name, const bytes& data)
{
    const std::string e = file_ext(name);
    if (e == ".ogg" || e == ".ogm" || e == ".mp4" || e == ".png" || e == ".jpg")
        return true;
    return data.size() >= 12 && !std::memcmp(data.data(), "\xABKTX 20", 7);
}

class Volume
{
public:
    Volume(const fs::path& target, const PackOptions& options) : path(target), tmp(target)
    {
        tmp += ".tmp~";
        file = open_binary(tmp, true);
        std::string head = "[header]\r\nauto_load = true\r\nentry_point = " + options.entry_point + "\r\n";
        if (!options.creator.empty())
            head += "creator = \"" + utf8_to_cp1251(options.creator) + "\"\r\n";
        put32(666);
        put32(u32(head.size()));
        write(head.data(), head.size());
        data_at = at;
        put32(0);
        put32(0);
    }
    ~Volume()
    {
        if (file)
        {
            fclose(file);
            std::error_code ec;
            fs::remove(tmp, ec);
        }
    }
    bool write(const void* p, size_t n)
    {
        ok = ok && file && (!n || fwrite(p, 1, n, file) == n);
        at += n;
        return ok;
    }
    void put32(u32 v) { write(&v, 4); }

    bool add(const std::string& name, const bytes& raw, const bytes& packed, u32 crc)
    {
        // Одинаковые файлы лежат в архиве один раз, записи ссылаются на одно место.
        const u64 hash = std::hash<std::string_view>{}({ reinterpret_cast<const char*>(raw.data()), raw.size() }) ^ u64(raw.size()) << 32 ^ crc;
        u32 place = u32(at), n = u32(packed.size());
        const auto seen = same.find(hash);
        if (!raw.empty() && seen != same.end())
        {
            place = seen->second.first;
            n = seen->second.second;
        }
        else
        {
            write(packed.data(), packed.size());
            same[hash] = { place, n };
        }
        const u16 len = u16(16 + name.size());
        const auto put = [&](const void* p, size_t k) { toc.insert(toc.end(), static_cast<const u8*>(p), static_cast<const u8*>(p) + k); };
        const u32 real = u32(raw.size());
        put(&len, 2);
        put(&real, 4);
        put(&n, 4);
        put(&crc, 4);
        put(name.data(), name.size());
        put(&place, 4);
        return ok;
    }
    bool finish(std::string& error)
    {
        const u32 body = u32(at - data_at - 8);
        put32(1);
        put32(u32(toc.size()));
        write(toc.data(), toc.size());
        ok = ok && seek64(file, (long long)data_at + 4, SEEK_SET) == 0 && fwrite(&body, 4, 1, file) == 1;
        ok = file && fclose(file) == 0 && ok;
        file = nullptr;
        std::error_code ec;
        if (ok)
            fs::rename(tmp, path, ec);
        if (!ok || ec)
        {
            fs::remove(tmp, ec);
            error = "архив не записан: " + path_utf8(path);
            return false;
        }
        return true;
    }

    fs::path path;
    u64 at = 0;
    bytes toc;

private:
    fs::path tmp;
    FILE* file = nullptr;
    u64 data_at = 0;
    bool ok = true;
    std::unordered_map<u64, std::pair<u32, u32>> same;
};
} // namespace

bool pack(std::vector<PackItem> items, const fs::path& out, const PackOptions& options, Progress& progress, std::vector<fs::path>& made,
    std::string& error)
{
    made.clear();
    std::sort(items.begin(), items.end(), [](const PackItem& a, const PackItem& b) { return game_path(a.name) < game_path(b.name); });
    progress.total = 0;
    progress.done = 0;
    for (const PackItem& i : items)
        progress.total += i.size;
    if (items.empty())
    {
        error = "класть в архив нечего";
        return false;
    }
    std::unique_ptr<Volume> volume;
    const auto next_path = [&]
    {
        if (made.empty())
            return out;
        fs::path p = out;
        p.replace_extension(format(".db%d", int(made.size())));
        return p;
    };
    bytes raw, packed;
    for (const PackItem& i : items)
    {
        if (progress.cancel)
        {
            volume.reset();
            error = "остановлено";
            return false;
        }
        if (!i.load(raw))
        {
            error = "не читается: " + i.name;
            return false;
        }
        const u32 crc = crc32(raw.data(), raw.size());
        packed = raw;
        if (options.compress && !store_only(i.name, raw) && raw.size() > 64)
        {
            bytes z = codec::lzo_pack(raw.data(), raw.size());
            if (z.size() + raw.size() / 32 < raw.size())
                packed.swap(z);
        }
        if (volume && volume->at + packed.size() + volume->toc.size() > options.volume)
        {
            if (!volume->finish(error))
                return false;
            made.push_back(volume->path);
            volume.reset();
        }
        if (!volume)
            volume = std::make_unique<Volume>(next_path(), options);
        if (!volume->add(utf8_to_cp1251(game_path(i.name)), raw, packed, crc))
        {
            error = "не записывается (кончилось место?): " + path_utf8(volume->path);
            return false;
        }
        progress.done += i.size;
    }
    if (!volume->finish(error))
        return false;
    made.push_back(volume->path);
    return true;
}

bool verify(const Archive& archive, Progress& progress, VerifyResult& result)
{
    result = {};
    progress.done = 0;
    progress.total = archive.entries.size();
    bytes data;
    for (size_t i = 0; i < archive.entries.size() && !progress.cancel; ++i, ++progress.done)
    {
        const Entry& e = archive.entries[i];
        if (!archive.read(i, data))
        {
            ++result.bad;
            result.broken.push_back(cp1251_to_utf8(e.name) + ": не распаковывается");
        }
        else if (!e.crc && e.real)
            ++result.no_crc; // переведённые в KTX2 текстуры: контрольной суммы у них нет
        else if (crc32(data.data(), data.size()) != e.crc)
        {
            ++result.bad;
            result.broken.push_back(cp1251_to_utf8(e.name) + ": не сошлась контрольная сумма");
        }
        else
            ++result.good;
    }
    return !progress.cancel;
}
} // namespace xrsdk
