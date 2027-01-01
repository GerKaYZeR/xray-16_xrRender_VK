#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "xrCore/lzhuf.h"
#include "xrCore/Crypto/trivial_encryptor.h"
#include "xrCore/Compression/rt_compressor.h"

#include "dds_to_ktx2.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <string_view>
#include <vector>

namespace fs = std::filesystem;

static dds_to_ktx2::Options g_options;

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
            for (size_t i; (i = next++) < dds.size();)
                ok[i] = encoders[t]->convert(names[i], dds[i], out[i]);
        });
    for (auto& th : pool)
        th.join();
}

// Перепаковка .db / .xdb архива (логика из vkAstcRepack.h)
static bool repack_archive(const fs::path& in_path, const fs::path& out_path, u32& converted, u32& total_dds)
{
    converted = total_dds = 0;
    FILE* f = fopen(in_path.c_str(), "rb");
    if (!f) return false;

    fseeko(f, 0, SEEK_END);
    const long long total = ftello(f);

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
    std::vector<Ent> ents;
    std::vector<std::vector<u8>> keep;
    bool toc_comp = false;
    int toc_attempt = 0;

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
            toc_comp = true;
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
                    toc_attempt = attempt;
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
            keep.push_back(std::move(chunk));
        }
        pos += 8 + static_cast<long long>(s);
    }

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
        for (; last < ents.size() && bytes < (64u << 20); ++last)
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

    fflush(o);
    fclose(o);
    fclose(f);
    if (!ok) fs::remove(out_path);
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

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::cout << "Usage: xrdb_astc <input_dir_or_db_or_dds> <output_dir> [--quality 0..100] [--no-zlib]\n"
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
        else
        {
            std::cout << "Unknown option: " << a << "\n";
            return 1;
        }
    }

    Core.Initialize("xrdb_astc", nullptr, false);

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
