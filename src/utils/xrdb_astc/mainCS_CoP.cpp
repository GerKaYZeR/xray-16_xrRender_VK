#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "xrCore/lzhuf.h"
#include "xrCore/Crypto/trivial_encryptor.h"
#include "xrCore/Compression/rt_compressor.h"

#include "dds_to_ktx2.h"
#include "lzo/lzo1x.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

static dds_to_ktx2::Options g_options;
static size_t g_batch = 64u << 20; // исходников архива в памяти за раз

// Работа под управлением лаунчера (--job, вкладка «Конвертер»): строки «@...» в выводе -- для него, команды приходят во
// вход: pause, resume, threads N, go, next, quit. Закрылся вход -- лаунчера больше нет, работать не для кого.
namespace remote
{
static bool on = false;
static std::mutex lock;
static std::condition_variable changed;
static bool paused = false;
static size_t threads = ~size_t(0);
static unsigned permits = 0;
static std::atomic<u64> work{ 0 };
static std::atomic<u32> textures{ 0 };
static std::unordered_set<std::string> skip; // на этих текстурах программа в прошлый раз упала
static thread_local char current[256] = "";  // что сейчас в работе у потока -- для crash()

static void say(const char* format, ...)
{
    static std::mutex out;
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof line, format, args);
    va_end(args);
    const std::lock_guard<std::mutex> hold(out);
    fputs(line, stdout);
    fputc('\n', stdout);
    fflush(stdout);
}

static void listen()
{
    char line[64];
    while (fgets(line, sizeof line, stdin))
    {
        const std::lock_guard<std::mutex> hold(lock);
        if (!strncmp(line, "pause", 5))
            paused = true;
        else if (!strncmp(line, "resume", 6))
            paused = false;
        else if (!strncmp(line, "threads ", 8))
            threads = size_t(std::max(1, atoi(line + 8)));
        else if (!strncmp(line, "go", 2) || !strncmp(line, "next", 4))
            ++permits;
        else if (!strncmp(line, "quit", 4))
            _exit(3);
        changed.notify_all();
    }
    _exit(4);
}

// Пауза и лишние потоки ждут здесь, между текстурами; finished -- работы не осталось, ждать нечего.
template <typename Finished>
static void gate(size_t thread, Finished&& finished)
{
    if (!on)
        return;
    std::unique_lock<std::mutex> hold(lock);
    while ((paused || thread >= threads) && !finished())
        changed.wait_for(hold, std::chrono::milliseconds(200));
}

static void wait_permit()
{
    std::unique_lock<std::mutex> hold(lock);
    changed.wait(hold, [] { return permits > 0; });
    --permits;
}

static void report()
{
    u64 last = ~u64(0);
    for (;;)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const u64 now = work;
        if (now != last)
            say("@p\t%llu\t%u", static_cast<unsigned long long>(now), textures.load());
        last = now;
    }
}

static void crash(int)
{
    char line[300] = "\n@crash\t";
    size_t n = strlen(line);
    for (const char* c = current; *c && n < sizeof line - 2; ++c)
        line[n++] = *c;
    line[n++] = '\n';
    if (write(1, line, n)) {}
    _exit(5);
}
} // namespace remote

static u64 texture_cost(u64 points) { return points * 4; } // точка стоит примерно столько же времени, сколько столько байт диска

struct Ent
{
    std::string name;
    u32 real{}, compr{}, crc{}, ptr{};
};

static std::string to_lower(std::string s)
{
    for (auto& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static std::vector<u8> read_at(FILE* f, long long off, size_t n)
{
    std::vector<u8> v(n);
    if (fseeko(f, off, SEEK_SET) != 0 || fread(v.data(), 1, n, f) != n)
        v.clear();
    return v;
}

static bool read_file_all(const fs::path& path, std::vector<u8>& out)
{
    out.clear();
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    if (fseeko(f, 0, SEEK_END) != 0)
    {
        fclose(f);
        return false;
    }
    const long long n = ftello(f);
    if (n < 0)
    {
        fclose(f);
        return false;
    }
    out.resize(size_t(n));
    const bool ok = n == 0 || (fseeko(f, 0, SEEK_SET) == 0 && fread(out.data(), 1, size_t(n), f) == size_t(n));
    fclose(f);
    if (!ok)
        out.clear();
    return ok;
}

static bool write_file_all(const fs::path& path, const std::vector<u8>& data)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f)
        return false;
    const bool ok = data.empty() || fwrite(data.data(), 1, data.size(), f) == data.size();
    const bool closed = fclose(f) == 0;
    if (!ok || !closed)
    {
        fs::remove(path);
        return false;
    }
    return true;
}

// Перевод DDS в KTX2 на всех ядрах: по кодировщику на поток, порядок результатов прежний. ok[i] == 0 -- файл лучше оставить как есть.
static void convert_all(const std::vector<std::string>& names, std::vector<std::vector<u8>>& dds, std::vector<std::vector<u8>>& out,
    std::vector<char>& ok)
{
    static std::vector<std::unique_ptr<dds_to_ktx2::Encoder>> encoders;
    if (encoders.empty())
        for (unsigned i = 0; i < std::max(1u, std::thread::hardware_concurrency()); ++i)
            encoders.push_back(std::make_unique<dds_to_ktx2::Encoder>(g_options));
    out.assign(dds.size(), {});
    ok.assign(dds.size(), 0);
    std::atomic<size_t> next{ 0 };
    std::vector<std::thread> pool;
    for (size_t t = 0; t < std::min(encoders.size(), dds.size()); ++t)
        pool.emplace_back([&, t]
        {
            for (;;)
            {
                remote::gate(t, [&] { return next >= dds.size(); });
                const size_t i = next++;
                if (i >= dds.size())
                    break;
                const u64 points = dds[i].size() < 128 ? 0 : dds_to_ktx2::estimate(names[i], dds[i].data());
                if (!remote::skip.count(to_lower(names[i])))
                {
                    snprintf(remote::current, sizeof remote::current, "%s", names[i].c_str());
                    ok[i] = encoders[t]->convert(names[i], dds[i], out[i]);
                    remote::current[0] = 0;
                }
                remote::work += texture_cost(points);
                remote::textures += points ? 1 : 0;
            }
        });
    for (auto& th : pool)
        th.join();
}

struct Toc
{
    std::vector<Ent> ents;
    std::vector<std::vector<u8>> keep; // прочие блоки архива, переносятся как есть
    bool packed = false;
    int attempt = 0; // шифр оглавления: 0 -- нет, 1 -- мировой ключ, 2 -- русский
};

static bool read_toc(FILE* f, const fs::path& in_path, Toc& out)
{
    fseeko(f, 0, SEEK_END);
    const long long total = ftello(f);
    std::vector<Ent>& ents = out.ents;

    bool has_header = false;
    for (long long hp = 0; hp + 8 <= total;)
    {
        u32 ht = 0, hs = 0;
        if (fseeko(f, hp, SEEK_SET) != 0 || fread(&ht, 4, 1, f) != 1 || fread(&hs, 4, 1, f) != 1)
            break;
        if ((ht & 0x7fffffff) == 666) has_header = true;
        if ((ht & 0x7fffffff) == 1) break;
        hp += 8 + static_cast<long long>(hs);
    }

    // Оглавление: у ЧН, ЗП и модов без шифра, у ТЧ зашифровано -- мировым ключом (en-US и другие), русским или никаким (.xdb,
    // сборки). Подходит тот вариант, из которого получился правильный список файлов; ни один не подошёл -- архив не трогаем.
    const auto parse_toc = [total](const std::vector<u8>& toc, std::vector<Ent>& ents)
    {
        ents.clear();
        size_t p = 0;
        while (p + 18 <= toc.size())
        {
            u16 sz;
            Ent e;
            std::memcpy(&sz, &toc[p], 2);
            if (sz <= 16 || sz > 16 + 520 || p + 2 + sz > toc.size())
                return false;
            std::memcpy(&e.real, &toc[p + 2], 4);
            std::memcpy(&e.compr, &toc[p + 6], 4);
            std::memcpy(&e.crc, &toc[p + 10], 4);
            const size_t nl = sz - 16;
            e.name.assign(reinterpret_cast<const char*>(&toc[p + 14]), nl);
            std::memcpy(&e.ptr, &toc[p + 14 + nl], 4);
            if (static_cast<long long>(e.ptr) + e.compr > total ||
                std::any_of(e.name.begin(), e.name.end(), [](char c) { return static_cast<unsigned char>(c) < 32; }))
                return false;
            p += 2 + sz;
            ents.push_back(std::move(e));
        }
        return p == toc.size() && !ents.empty();
    };

    long long pos = 0;
    while (pos + 8 <= total)
    {
        u32 t = 0, s = 0;
        if (fseeko(f, pos, SEEK_SET) != 0 || fread(&t, 4, 1, f) != 1 || fread(&s, 4, 1, f) != 1)
            break;
        const u32 id = t & 0x7fffffff;
        if (id == 1)
        {
            const auto src = read_at(f, pos + 8, s);
            if (src.size() != s) break;
            if (!(t & 0x80000000))
            {
                if (!parse_toc(src, ents))
                    ents.clear();
                break;
            }
            out.packed = true;
            static const int plain_first[3] = { 0, 1, 2 }, keys_first[3] = { 1, 2, 0 };
            const bool xdb = to_lower(in_path.extension().string()).rfind(".xdb", 0) == 0;
            for (const int attempt : has_header || xdb ? plain_first : keys_first)
            {
                std::vector<u8> w = src;
                if (attempt)
                    g_trivial_encryptor.decode(w.data(), u32(w.size()), w.data(),
                        attempt == 1 ? trivial_encryptor::key_flag::worldwide : trivial_encryptor::key_flag::russian);
                u8* d = nullptr;
                size_t ds = 0;
                if (!_decompressLZ(&d, &ds, w.data(), w.size(), size_t(total)))
                    continue;
                const bool good = ds && parse_toc(std::vector<u8>(d, d + ds), ents);
                xr_free(d);
                if (good)
                {
                    out.attempt = attempt;
                    break;
                }
                ents.clear();
            }
            break;
        }
        if (id != 0)
        {
            auto body = read_at(f, pos + 8, s);
            if (body.size() != s) break;
            std::vector<u8> chunk(8 + s);
            std::memcpy(chunk.data(), &t, 4);
            std::memcpy(chunk.data() + 4, &s, 4);
            std::memcpy(chunk.data() + 8, body.data(), s);
            out.keep.push_back(std::move(chunk));
        }
        pos += 8 + static_cast<long long>(s);
    }
    return !ents.empty();
}

// Что есть в архиве, без чтения его целиком: у каждой .dds хватает заголовка.
struct Look
{
    u32 dds = 0, ready = 0, plain = 0, effects = 0; // всего, уже KTX2, обычных к переводу, частиц к переводу
    u64 points = 0;
    // Частицы, для которых не нашлось формата, остаются .dds и после перевода: ради них одних архив не переписывается.
    bool needed() const { return plain || (effects && !ready); }
};

static void look_at(Look& look, const std::string& name, const std::vector<u8>& head)
{
    if (head.size() >= 12 && (!std::memcmp(head.data(), "\xABKTX 20", 7) || !std::memcmp(head.data(), "\xABKTX 11", 7)))
        ++look.ready;
    else if (head.size() >= 128)
        if (const u64 points = dds_to_ktx2::estimate(name, head.data()))
        {
            ++(dds_to_ktx2::is_effect(dds_to_ktx2::preset_name(name)) ? look.effects : look.plain);
            look.points += points;
        }
}

static bool is_dds_name(const std::string& name)
{
    return name.size() > 4 && to_lower(name.substr(name.size() - 4)) == ".dds";
}

static Look look_archive(FILE* f, const Toc& toc)
{
    Look look;
    std::vector<u8> head(4096);
    for (const Ent& e : toc.ents)
    {
        if (!is_dds_name(e.name))
            continue;
        ++look.dds;
        std::vector<u8> part = read_at(f, e.ptr, std::min<size_t>(e.compr, 1024));
        if (e.real == e.compr)
        {
            look_at(look, e.name, part);
            continue;
        }
        // Распаковка обрывается, как только кончится прочитанное начало: заголовку его хватает (в нём одни нули и числа).
        lzo_uint done = head.size();
        const int code = lzo1x_decompress_safe(part.data(), part.size(), head.data(), &done, nullptr);
        if (code == LZO_E_OK || done >= 128)
        {
            look_at(look, e.name, std::vector<u8>(head.begin(), head.begin() + std::min<size_t>(done, 128)));
            continue;
        }
        std::vector<u8> all(e.real);
        part = read_at(f, e.ptr, e.compr);
        if (!part.empty() && rtc_decompress(all.data(), all.size(), part.data(), part.size()) == e.real)
            look_at(look, e.name, all);
    }
    return look;
}

// Новый архив читается с диска: список файлов тот же, всё внутри, переведённые текстуры -- на своих местах.
static bool verify_archive(const fs::path& path, const std::vector<Ent>& ents, const std::vector<u32>& ptr, const std::vector<u32>& compr,
    const std::vector<char>& is_new)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f)
        return false;
    Toc toc;
    bool ok = read_toc(f, path, toc) && toc.ents.size() == ents.size();
    for (size_t i = 0; ok && i < ents.size(); ++i)
    {
        const Ent& e = toc.ents[i];
        ok = e.name == ents[i].name && e.ptr == ptr[i] && e.compr == compr[i];
        if (ok && is_new[i])
        {
            const auto head = read_at(f, e.ptr, 12);
            ok = head.size() == 12 && !std::memcmp(head.data(), "\xABKTX 20", 7);
        }
    }
    fclose(f);
    return ok;
}

// Перепаковка .db / .xdb архива (логика из vkAstcRepack.h)
static bool repack_archive(const fs::path& in_path, const fs::path& out_path, u32& converted, u32& total_dds)
{
    converted = total_dds = 0;
    FILE* f = fopen(in_path.c_str(), "rb");
    if (!f) return false;

    Toc toc;
    read_toc(f, in_path, toc);
    const std::vector<Ent>& ents = toc.ents;
    const std::vector<std::vector<u8>>& keep = toc.keep;
    const bool toc_comp = toc.packed;
    const int toc_attempt = toc.attempt;

    if (ents.empty()) { fclose(f); return false; }

    FILE* o = fopen(out_path.c_str(), "w+b");
    if (!o) { fclose(f); return false; }

    bool ok = true;
    for (auto& c : keep)
        ok = ok && fwrite(c.data(), 1, c.size(), o) == c.size();

    const long long data_start = ftello(o);
    u32 dtype = 0, dsize = 0;
    ok = ok && fwrite(&dtype, 4, 1, o) == 1 && fwrite(&dsize, 4, 1, o) == 1;
    long long cur = ftello(o);

    std::vector<u32> new_real(ents.size()), new_compr(ents.size()), new_ptr(ents.size()), new_crc(ents.size());
    std::vector<char> is_ktx(ents.size(), 0);

    // Одинаковые файлы архив хранит один раз, записи ссылаются на одно место (в ТЧ так лежит озвучка группировок, 200 МБ).
    std::unordered_multimap<size_t, std::pair<u32, u32>> written; // хэш -> место и размер
    const auto find_same = [&](const std::vector<u8>& data, size_t hash) -> long long
    {
        const auto range = written.equal_range(hash);
        for (auto it = range.first; it != range.second; ++it)
            if (it->second.second == data.size() && read_at(o, it->second.first, data.size()) == data)
                return it->second.first;
        return -1;
    };

    // Пачками: исходники пачки читаются подряд, переводятся на всех ядрах, пишутся в прежнем порядке.
    for (size_t first = 0; first < ents.size() && ok;)
    {
        std::vector<std::vector<u8>> raw, dds, made;
        std::vector<std::string> names;
        std::vector<size_t> at; // номер записи внутри пачки
        std::vector<char> converted_ok;
        size_t bytes = 0, last = first;
        remote::gate(0, [] { return false; });
        for (; last < ents.size() && bytes < g_batch; ++last)
        {
            const Ent& e = ents[last];
            raw.push_back(read_at(f, e.ptr, e.compr));
            if (raw.back().size() != e.compr)
            {
                ok = false;
                break;
            }
            bytes += e.real;
            const std::string ln = to_lower(e.name);
            if (ln.size() <= 4 || ln.compare(ln.size() - 4, 4, ".dds") != 0)
                continue;
            ++total_dds;
            std::vector<u8> d;
            if (e.real == e.compr)
                d = raw.back();
            else
            {
                d.resize(e.real);
                if (rtc_decompress(d.data(), d.size(), raw.back().data(), raw.back().size()) != e.real)
                    continue;
            }
            at.push_back(last - first);
            names.push_back(e.name);
            dds.push_back(std::move(d));
        }
        if (!ok)
            break;
        convert_all(names, dds, made, converted_ok);
        std::vector<char> replaced(raw.size(), 0);
        for (size_t i = 0; i < at.size(); ++i)
            if (converted_ok[i])
            {
                raw[at[i]] = std::move(made[i]); // уровни уже сжаты: LZO поверх ничего не даёт
                replaced[at[i]] = 1;
                ++converted;
            }

        for (size_t i = first; i < last && ok; ++i)
        {
            const std::vector<u8>& data = raw[i - first];
            const bool is_new = replaced[i - first] != 0;
            is_ktx[i] = is_new;
            remote::work += ents[i].compr;
            new_ptr[i] = u32(cur);
            new_crc[i] = is_new ? 0 : ents[i].crc;
            new_real[i] = is_new ? u32(data.size()) : ents[i].real;
            new_compr[i] = is_new ? u32(data.size()) : ents[i].compr;
            if (!data.empty())
            {
                const size_t hash = std::hash<std::string_view>{}({ reinterpret_cast<const char*>(data.data()), data.size() });
                const long long same = find_same(data, hash);
                if (same >= 0)
                {
                    new_ptr[i] = u32(same);
                    continue;
                }
                written.emplace(hash, std::make_pair(u32(cur), u32(data.size())));
            }
            ok = fseeko(o, cur, SEEK_SET) == 0 && fwrite(data.data(), 1, data.size(), o) == data.size();
            cur += static_cast<long long>(data.size());
            if (cur >= 0xFFFFFFF0LL)
                ok = false;
        }
        first = last;
    }

    if (ok)
    {
        dsize = u32(cur - data_start - 8);
        ok = fseeko(o, data_start, SEEK_SET) == 0 && fwrite(&dtype, 4, 1, o) == 1 && fwrite(&dsize, 4, 1, o) == 1 &&
            fseeko(o, cur, SEEK_SET) == 0;

        std::vector<u8> ntoc;
        for (size_t i = 0; i < ents.size(); ++i)
        {
            const Ent& e = ents[i];
            const u16 sz = u16(e.name.size() + 16);
            u8 hdr[14];
            std::memcpy(hdr, &sz, 2);
            std::memcpy(hdr + 2, &new_real[i], 4);
            std::memcpy(hdr + 6, &new_compr[i], 4);
            std::memcpy(hdr + 10, &new_crc[i], 4);
            ntoc.insert(ntoc.end(), hdr, hdr + 14);
            ntoc.insert(ntoc.end(), e.name.begin(), e.name.end());
            const u8* pp = reinterpret_cast<const u8*>(&new_ptr[i]);
            ntoc.insert(ntoc.end(), pp, pp + 4);
        }

        u32 ttype = 1;
        std::vector<u8> tdata = ntoc;
        if (toc_comp)
        {
            u8* d = nullptr;
            size_t ds = 0;
            _compressLZ(&d, &ds, ntoc.data(), ntoc.size());
            tdata.assign(d, d + ds);
            xr_free(d);
            if (toc_attempt)
                g_trivial_encryptor.encode(tdata.data(), u32(tdata.size()), tdata.data(),
                    toc_attempt == 1 ? trivial_encryptor::key_flag::worldwide : trivial_encryptor::key_flag::russian);
            ttype |= 0x80000000u;
        }
        const u32 tsize = u32(tdata.size());
        ok = ok && fwrite(&ttype, 4, 1, o) == 1 && fwrite(&tsize, 4, 1, o) == 1 &&
            fwrite(tdata.data(), 1, tdata.size(), o) == tdata.size();
    }

    ok = fflush(o) == 0 && ok;
    ok = (!remote::on || fsync(fileno(o)) == 0) && ok; // исходный архив уйдёт сразу после этого
    ok = fclose(o) == 0 && ok;
    fclose(f);
    ok = ok && verify_archive(out_path, ents, new_ptr, new_compr, is_ktx);
    if (!ok)
    {
        std::error_code ec;
        fs::remove(out_path, ec);
    }
    return ok;
}

static bool is_xr_archive_ext(const std::string& ext)
{
    return ext.rfind(".db", 0) == 0 || ext.rfind(".xdb", 0) == 0;
}

static bool is_dds_ext(const std::string& ext)
{
    return ext == ".dds";
}

enum class LooseDdsResult
{
    Failed,
    Skipped,
    Converted
};

// Отдельный (разархивированный) .dds: BCn -> ASTC в KTX2, файл остаётся .dds в выходном дереве.
// Контейнер (.db) при этом не трогается; неподходящие/уже перекодированные файлы копируются как есть.
static LooseDdsResult convert_loose_dds(dds_to_ktx2::Encoder& encoder, const fs::path& in_path, const fs::path& out_path,
    const std::string& name)
{
    std::vector<u8> dds;
    if (!read_file_all(in_path, dds))
        return LooseDdsResult::Failed;

    std::vector<u8> out;
    const bool is_astc = encoder.convert(name, dds, out);
    std::error_code ec;
    if (!out_path.parent_path().empty())
    {
        fs::create_directories(out_path.parent_path(), ec);
        if (ec)
            return LooseDdsResult::Failed;
    }

    if (is_astc)
        return write_file_all(out_path, out) ? LooseDdsResult::Converted : LooseDdsResult::Failed;

    ec.clear();
    if (fs::exists(out_path, ec) && fs::equivalent(in_path, out_path, ec))
        return LooseDdsResult::Skipped; // тот же файл, менять нечего
    return write_file_all(out_path, dds) ? LooseDdsResult::Skipped : LooseDdsResult::Failed;
}

// Задание лаунчера: строки «вход<TAB>выход<TAB>имя». Сначала архивы по одному, потом отдельные текстуры. Исходные файлы не
// меняются: на их место новые ставит лаунчер, по строке @done (у архивов программа ждёт от него «next»).
//   @scan n всего | @need номер байт частиц+текстур готовых | @total работа текстур | @file номер | @p работа текстур
//   @done номер итог переведено всего было стало; итог: ok, none (нечего), bad (не разобрать), fail (ошибка записи)
static int run_job(const char* path)
{
    using remote::say;
    struct Item
    {
        fs::path in, out;
        std::string name;
        bool archive = false;
        Look look;
        u64 size = 0;
    };
    std::vector<Item> items;
    if (FILE* f = fopen(path, "rb"))
    {
        char line[4096];
        while (fgets(line, sizeof line, f))
        {
            std::string s(line);
            while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
                s.pop_back();
            const size_t a = s.find('\t'), b = a == std::string::npos ? a : s.find('\t', a + 1);
            if (b == std::string::npos)
                continue;
            Item item;
            item.in = s.substr(0, a);
            item.out = s.substr(a + 1, b - a - 1);
            item.name = s.substr(b + 1);
            item.archive = is_xr_archive_ext(to_lower(item.in.extension().string()));
            items.push_back(std::move(item));
        }
        fclose(f);
    }

    for (const int signal_no : { SIGSEGV, SIGBUS, SIGABRT, SIGFPE, SIGILL })
        signal(signal_no, remote::crash);
    setpriority(PRIO_PROCESS, 0, 10);
    std::thread(remote::listen).detach();

    u64 work = 0;
    u32 textures = 0;
    std::vector<size_t> archives, loose;
    for (size_t i = 0; i < items.size(); ++i)
    {
        Item& item = items[i];
        remote::gate(0, [] { return false; });
        if (item.archive || i % 200 == 0)
            say("@scan\t%zu\t%zu", i, items.size());
        FILE* f = fopen(item.in.c_str(), "rb");
        if (!f)
        {
            say("@done\t%zu\tfail\t0\t0\t0\t0", i);
            continue;
        }
        fseeko(f, 0, SEEK_END);
        item.size = u64(ftello(f));
        const unsigned long long size = item.size;
        if (!item.archive)
        {
            look_at(item.look, item.name, read_at(f, 0, std::min<size_t>(size, 128)));
            item.look.dds = 1;
        }
        else
        {
            Toc toc;
            if (read_toc(f, item.in, toc))
                item.look = look_archive(f, toc);
            else
            {
                say("@done\t%zu\tbad\t0\t0\t%llu\t%llu", i, size, size);
                fclose(f);
                continue;
            }
        }
        fclose(f);
        if (!item.look.needed())
        {
            if (item.archive)
                say("@done\t%zu\tnone\t%u\t%u\t%llu\t%llu", i, item.look.ready, item.look.dds, size, size);
            continue;
        }
        const u32 count = item.look.plain + item.look.effects;
        work += item.size + texture_cost(item.look.points);
        textures += count;
        (item.archive ? archives : loose).push_back(i);
        say("@need\t%zu\t%llu\t%u\t%u", i, size, count, item.look.ready);
    }
    say("@total\t%llu\t%u", static_cast<unsigned long long>(work), textures);
    remote::wait_permit();
    std::thread(remote::report).detach();

    for (const size_t i : archives)
    {
        say("@file\t%zu", i);
        std::error_code ec;
        fs::create_directories(items[i].out.parent_path(), ec);
        u32 converted = 0, total = 0;
        const bool ok = repack_archive(items[i].in, items[i].out, converted, total);
        const unsigned long long before = items[i].size, after = ok ? u64(fs::file_size(items[i].out, ec)) : before;
        if (ok && !converted)
            fs::remove(items[i].out, ec);
        say("@done\t%zu\t%s\t%u\t%u\t%llu\t%llu", i, !ok ? "fail" : converted ? "ok" : "none", converted, total, before,
            converted ? after : before);
        remote::wait_permit();
    }

    std::atomic<size_t> next{ 0 };
    std::vector<std::thread> pool;
    for (size_t t = 0; t < std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), loose.size()); ++t)
        pool.emplace_back([&, t]
        {
            dds_to_ktx2::Encoder encoder(g_options);
            for (;;)
            {
                remote::gate(t, [&] { return next >= loose.size(); });
                const size_t k = next++;
                if (k >= loose.size())
                    break;
                const size_t i = loose[k];
                const Item& item = items[i];
                std::vector<u8> dds, out;
                const char* result = "fail";
                if (remote::skip.count(to_lower(item.name)))
                    result = "none";
                else if (read_file_all(item.in, dds))
                {
                    snprintf(remote::current, sizeof remote::current, "%s", item.name.c_str());
                    const bool good = encoder.convert(item.name, std::move(dds), out);
                    remote::current[0] = 0;
                    std::error_code ec;
                    fs::create_directories(item.out.parent_path(), ec);
                    result = !good ? "none" : write_file_all(item.out, out) ? "ok" : "fail";
                }
                const bool ok = result[0] == 'o';
                say("@done\t%zu\t%s\t%d\t1\t%llu\t%llu", i, result, int(ok), static_cast<unsigned long long>(item.size),
                    static_cast<unsigned long long>(ok ? out.size() : item.size));
                remote::work += item.size + texture_cost(item.look.points);
                ++remote::textures;
            }
        });
    for (auto& th : pool)
        th.join();
    say("@p\t%llu\t%u", static_cast<unsigned long long>(work), textures);
    say("@end");
    fflush(stdout);
    _exit(0);
}

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::cout << "Usage: xrdb_astc <input_dir_or_db_or_dds> <output_dir> [--quality 0..100] [--no-zlib]\n"
                     "       xrdb_astc --job <list> [--threads N] [--batch MB] [--skip <list>]  (used by the launcher)\n"
                     "  --quality  astcenc effort: 10 fast (default), 60 medium, 98 thorough\n"
                     "  --no-zlib  keep mip levels uncompressed inside KTX2\n";
        return 1;
    }
    for (int i = 3; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--no-zlib")
            g_options.pack = dds_to_ktx2::Pack::none;
        else if (a == "--quality" && i + 1 < argc)
            g_options.quality = std::min(100.f, std::max(0.f, float(std::atof(argv[++i]))));
        else if (a == "--threads" && i + 1 < argc)
            remote::threads = size_t(std::max(1, std::atoi(argv[++i])));
        else if (a == "--batch" && i + 1 < argc)
            g_batch = size_t(std::max(4, std::atoi(argv[++i]))) << 20;
        else if (a == "--skip" && i + 1 < argc)
        {
            std::vector<u8> list;
            read_file_all(argv[++i], list);
            std::string line;
            for (const u8 c : list)
                if (c == '\n')
                    remote::skip.insert(to_lower(std::move(line))), line.clear();
                else
                    line += char(c);
        }
        else
        {
            std::cout << "Unknown option: " << a << "\n";
            return 1;
        }
    }

    Core.Initialize("xrdb_astc", nullptr, false);

    if (!strcmp(argv[1], "--job"))
    {
        remote::on = true;
        return run_job(argv[2]);
    }

    fs::path in_p(argv[1]);
    fs::path out_dir(argv[2]);
    fs::create_directories(out_dir);

    auto process_file = [&](const fs::path& file, const fs::path& dst) {
        fs::create_directories(dst.parent_path());
        u32 conv = 0, tot = 0;
        std::cout << "Repacking: " << file.filename().string() << " ... " << std::flush;
        if (repack_archive(file, dst, conv, tot))
            std::cout << "OK (" << conv << "/" << tot << " DDS -> KTX2)\n";
        else
            std::cout << "FAILED or skipped\n";
    };

    std::mutex print;
    auto process_dds = [&](dds_to_ktx2::Encoder& encoder, const fs::path& file, const fs::path& dst, const std::string& name) {
        const LooseDdsResult res = convert_loose_dds(encoder, file, dst, name);
        const std::lock_guard<std::mutex> lock(print);
        std::cout << "Converting: " << name << " ... " << (res == LooseDdsResult::Failed ? "FAILED" :
            res == LooseDdsResult::Converted ? "OK (KTX2)" : "SKIPPED (copied as is)") << std::endl;
        return res;
    };

    if (fs::is_regular_file(in_p))
    {
        const std::string ext = to_lower(in_p.extension().string());
        if (is_xr_archive_ext(ext))
            process_file(in_p, out_dir / in_p.filename());
        else if (is_dds_ext(ext))
        {
            dds_to_ktx2::Encoder encoder(g_options);
            process_dds(encoder, in_p, out_dir / in_p.filename(), in_p.filename().string());
        }
        else
            std::cout << "Unsupported input file: " << in_p.string() << "\n";
    }
    else if (fs::is_directory(in_p))
    {
        // Архивы по одному (каждый переводится на всех ядрах сам), отдельные текстуры -- по штуке на поток.
        std::vector<fs::path> archives, textures;
        for (const auto& entry : fs::recursive_directory_iterator(in_p))
        {
            if (!entry.is_regular_file()) continue;
            const std::string ext = to_lower(entry.path().extension().string());
            if (is_xr_archive_ext(ext))
                archives.push_back(entry.path());
            else if (is_dds_ext(ext))
                textures.push_back(entry.path());
        }
        std::sort(archives.begin(), archives.end());
        std::sort(textures.begin(), textures.end());

        for (const fs::path& file : archives)
            process_file(file, out_dir / fs::relative(file, in_p));

        std::atomic<size_t> next{ 0 };
        std::atomic<u32> dds_conv{ 0 }, dds_skip{ 0 }, dds_fail{ 0 };
        std::vector<std::thread> pool;
        for (size_t t = 0; t < std::min<size_t>(std::max(1u, std::thread::hardware_concurrency()), textures.size()); ++t)
            pool.emplace_back([&]
            {
                dds_to_ktx2::Encoder encoder(g_options);
                for (size_t i; (i = next++) < textures.size();)
                {
                    const fs::path rel = fs::relative(textures[i], in_p);
                    // Имя с прямыми слэшами; кодировщик сам приводит их к обратным для пресетов.
                    const LooseDdsResult res = process_dds(encoder, textures[i], out_dir / rel, rel.generic_string());
                    ++(res == LooseDdsResult::Converted ? dds_conv : res == LooseDdsResult::Skipped ? dds_skip : dds_fail);
                }
            });
        for (auto& th : pool)
            th.join();
        if (dds_conv + dds_skip + dds_fail)
            std::cout << "DDS: converted " << dds_conv << ", skipped " << dds_skip << ", failed " << dds_fail << "\n";
    }

    Core._destroy();
    return 0;
}
