#pragma once
// Фоновая перепаковка архивов игры на устройстве (5.11): BC-текстуры (DXT1/3/5), которые движок и так без потерь перекладывает
// в ASTC при каждой загрузке на чипах без BC (Mali и др.), один раз переписываются в сами архивы -- и дальше читаются готовыми.
//   * идёт только на чипе без textureCompressionBC, на потоке с приоритетом SCHED_IDLE, по одному архиву;
//   * результат -- <архив>.astc рядом с оригиналом; оригинал не трогается, пока игра запущена;
//   * при следующем запуске (до чтения архивов) CLocatorAPI::android_apply_astc_pending подменяет архивы готовыми;
//   * формат архива сохраняется (заголовочные чанки, сжатие/шифр оглавления), файл .dds внутри -- KTX с блоками ASTC 4x4.
// Выключение: setprop debug.xray.astc_repack 0.
#if defined(XR_PLATFORM_ANDROID)
#include <sys/statvfs.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sched.h>
#include <unistd.h>
#include <dirent.h>
#include <atomic>
#include <string>
#include <vector>
#include "xrCore/lzhuf.h"
#include "xrCore/Crypto/trivial_encryptor.h"
#include "xrCore/Compression/rt_compressor.h"

namespace astc_repack
{
struct Ent
{
    std::string name;
    u32 real{}, compr{}, crc{}, ptr{};
};

inline std::string lower(std::string s)
{
    for (auto& c : s)
        c = char(tolower(static_cast<unsigned char>(c)));
    return s;
}

inline std::vector<u8> read_at(FILE* f, long long off, size_t n)
{
    std::vector<u8> v(n);
    if (fseeko(f, off, SEEK_SET) != 0 || fread(v.data(), 1, n, f) != n)
        v.clear();
    return v;
}

// Только то, что движок и так без потерь перекладывает в ASTC (те же правила, что в vk_texture_prepare).
inline bool convert_dds(const std::string& name, const std::vector<u8>& dds, std::vector<u8>& out)
{
    const std::string ln = lower(name);
    if (ln.find("\\pfx\\") != std::string::npos || ln.find("\\fx\\") != std::string::npos)
        return false;
    {
        // DDS с флагом мипов и нулевым счётчиком -- gli зацикливается; такие файлы не трогаем.
        u32 fl = 0, mp = 0;
        if (dds.size() >= 128)
        {
            memcpy(&fl, dds.data() + 8, 4);
            memcpy(&mp, dds.data() + 28, 4);
        }
        if ((fl & 0x20000u) && (mp == 0 || mp > 32))
            return false;
    }
    gli::texture tex = gli::load(reinterpret_cast<const char*>(dds.data()), dds.size());
    if (tex.empty() || tex.target() != gli::TARGET_2D || tex.layers() != 1 || tex.faces() != 1)
        return false;
    u8 kind = 0;
    switch (tex.format())
    {
    case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8: kind = 6; break;
    case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8: kind = 1; break;
    case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16: kind = 2; break;
    case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16: kind = 3; break;
    default: return false;
    }
    bc_astc::bc3_threshold = ln.find("_bump") != std::string::npos ? 24 : 0;
    gli::texture res(gli::TARGET_2D, gli::FORMAT_RGBA_ASTC_4X4_UNORM_BLOCK16, tex.extent(0), 1, 1, tex.levels());
    for (size_t level = 0; level < tex.levels(); ++level)
    {
        const auto le = tex.extent(level);
        const u32 lw = u32(std::max(le.x, 1)), lh = u32(std::max(le.y, 1));
        const size_t need = size_t((lw + 3) / 4) * ((lh + 3) / 4) * 16;
        if (res.size(level) != need)
            return false;
        std::vector<u8> lv(need);
        if (!bc_astc::level_to_astc(kind, lw, lh, tex.data(0, 0, level), tex.size(level), lv.data()))
            return false;
        memcpy(res.data(0, 0, level), lv.data(), need);
    }
    std::vector<char> mem;
    if (!gli::save_ktx(res, mem))
        return false;
    gli::texture back = gli::load(mem.data(), mem.size());
    if (back.empty() || back.format() != res.format() || back.levels() != res.levels() || back.extent(0) != res.extent(0))
        return false;
    out.assign(reinterpret_cast<u8*>(mem.data()), reinterpret_cast<u8*>(mem.data()) + mem.size());
    return true;
}

// Один архив -> out_path. true -- файл записан полностью (в нём есть хоть одна ASTC-текстура); converted -- сколько.
inline bool repack_archive(const char* in_path, const char* out_path, u32& converted, u32& total_dds)
{
    converted = total_dds = 0;
    FILE* f = fopen(in_path, "rb");
    if (!f)
        return false;
    fseeko(f, 0, SEEK_END);
    const long long total = ftello(f);
    // Есть ли у архива ini-заголовок (чанк 666): тогда оглавление не шифровано -- как и у движка (LoadArchive: без заголовка
    // «ТЧ-архив» расшифровывается). Пробовать шифр вслепую нельзя: LzHuf на мусоре падает.
    bool has_header = false;
    for (long long hp = 0; hp + 8 <= total;)
    {
        u32 ht = 0, hs = 0;
        if (fseeko(f, hp, SEEK_SET) != 0 || fread(&ht, 4, 1, f) != 1 || fread(&hs, 4, 1, f) != 1)
            break;
        if ((ht & 0x7fffffff) == 666)
            has_header = true;
        if ((ht & 0x7fffffff) == 1)
            break;
        hp += 8 + static_cast<long long>(hs);
    }
    long long pos = 0;
    std::vector<u8> toc;
    std::vector<std::vector<u8>> keep;
    bool found = false, toc_comp = false;
    int toc_attempt = 0;
    while (pos + 8 <= total && !found)
    {
        u32 t = 0, s = 0;
        if (fseeko(f, pos, SEEK_SET) != 0 || fread(&t, 4, 1, f) != 1 || fread(&s, 4, 1, f) != 1)
            break;
        const u32 id = t & 0x7fffffff;
        if (id == 1)
        {
            auto src = read_at(f, pos + 8, s);
            if (src.size() != s)
                break;
            if (!(t & 0x80000000))
            {
                toc = std::move(src);
                found = true;
            }
            else
            {
                toc_comp = true;
                static const int order_enc[2] = { 1, 2 }, order_plain[1] = { 0 };
                const int* order = has_header ? order_plain : order_enc;
                const int tries = has_header ? 1 : 2;
                for (int ai = 0; ai < tries && !found; ++ai)
                {
                    const int attempt = order[ai];
                    std::vector<u8> w = src;
                    if (attempt)
                        g_trivial_encryptor.decode(w.data(), u32(w.size()), w.data(),
                            attempt == 1 ? trivial_encryptor::key_flag::worldwide : trivial_encryptor::key_flag::russian);
                    u8* d = nullptr;
                    size_t ds = 0;
                    if (_decompressLZ(&d, &ds, w.data(), w.size(), size_t(total)) && ds)
                    {
                        toc.assign(d, d + ds);
                        xr_free(d);
                        found = true;
                        toc_attempt = attempt;
                    }
                }
            }
            break;
        }
        if (id != 0)
        {
            auto body = read_at(f, pos + 8, s);
            if (body.size() != s)
                break;
            std::vector<u8> chunk(8 + s);
            memcpy(chunk.data(), &t, 4);
            memcpy(chunk.data() + 4, &s, 4);
            memcpy(chunk.data() + 8, body.data(), s);
            keep.push_back(std::move(chunk));
        }
        pos += 8 + static_cast<long long>(s);
    }
    if (!found)
    {
        fclose(f);
        return false;
    }
    std::vector<Ent> ents;
    for (size_t p = 0; p + 18 <= toc.size();)
    {
        u16 sz;
        Ent e;
        memcpy(&sz, &toc[p], 2);
        if (sz < 16 || p + 2 + sz > toc.size())
            break;
        memcpy(&e.real, &toc[p + 2], 4);
        memcpy(&e.compr, &toc[p + 6], 4);
        memcpy(&e.crc, &toc[p + 10], 4);
        const size_t nl = sz - 16;
        e.name.assign(reinterpret_cast<char*>(&toc[p + 14]), nl);
        memcpy(&e.ptr, &toc[p + 14 + nl], 4);
        p += 2 + sz;
        ents.push_back(std::move(e));
    }
    if (ents.empty())
    {
        fclose(f);
        return false;
    }

    FILE* o = fopen(out_path, "wb");
    if (!o)
    {
        fclose(f);
        return false;
    }
    bool ok = true;
    for (auto& c : keep)
        ok = ok && fwrite(c.data(), 1, c.size(), o) == c.size();
    const long long data_start = ftello(o);
    u32 dtype = 0, dsize = 0;
    ok = ok && fwrite(&dtype, 4, 1, o) == 1 && fwrite(&dsize, 4, 1, o) == 1;
    long long cur = ftello(o);
    std::vector<u32> new_real(ents.size()), new_compr(ents.size()), new_ptr(ents.size()), new_crc(ents.size());
    std::vector<u8> buf;
    for (size_t i = 0; i < ents.size() && ok; ++i)
    {
        Ent& e = ents[i];
        new_ptr[i] = u32(cur);
        new_crc[i] = e.crc;
        new_real[i] = e.real;
        new_compr[i] = e.compr;
        const std::string ln = lower(e.name);
        const bool is_dds = ln.size() > 4 && ln.compare(ln.size() - 4, 4, ".dds") == 0;
        std::vector<u8> raw = read_at(f, e.ptr, e.compr);
        if (raw.size() != e.compr)
        {
            ok = false;
            break;
        }
        bool replaced = false;
        if (is_dds)
        {
            ++total_dds;
            std::vector<u8> dds;
            if (e.real == e.compr)
                dds = raw;
            else
            {
                dds.resize(e.real);
                if (rtc_decompress(dds.data(), dds.size(), raw.data(), raw.size()) != e.real)
                    dds.clear();
            }
            std::vector<u8> out;
            if (!dds.empty() && convert_dds(e.name, dds, out))
            {
                std::vector<u8> cbuf(rtc_csize(u32(out.size())));
                const size_t cl = rtc_compress(cbuf.data(), cbuf.size(), out.data(), out.size());
                if (cl && cl + 64 < out.size())
                {
                    cbuf.resize(cl);
                    raw = std::move(cbuf);
                    new_real[i] = u32(out.size());
                    new_compr[i] = u32(cl);
                }
                else
                {
                    raw = std::move(out);
                    new_real[i] = new_compr[i] = u32(raw.size());
                }
                new_crc[i] = 0;
                replaced = true;
                ++converted;
            }
        }
        (void)replaced;
        ok = fwrite(raw.data(), 1, raw.size(), o) == raw.size();
        cur += static_cast<long long>(raw.size());
        if (cur >= 0xFFFFFFF0LL)
            ok = false;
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
            memcpy(hdr, &sz, 2);
            memcpy(hdr + 2, &new_real[i], 4);
            memcpy(hdr + 6, &new_compr[i], 4);
            memcpy(hdr + 10, &new_crc[i], 4);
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
    ok = (fflush(o) == 0) && ok;
    if (ok)
        fsync(fileno(o));
    fclose(o);
    fclose(f);
    if (!ok)
        remove(out_path);
    return ok && converted > 0;
}

inline std::string state_path(const std::string& root) { return root + "astc_state.txt"; }

inline bool listed(const std::string& state, const std::string& key) { return state.find(key + "\n") != std::string::npos; }

inline std::string read_text(const std::string& p)
{
    std::string s;
    if (FILE* f = fopen(p.c_str(), "rb"))
    {
        char b[4096];
        size_t n;
        while ((n = fread(b, 1, sizeof b, f)) > 0)
            s.append(b, n);
        fclose(f);
    }
    return s;
}

inline void run(std::string root)
{
    // Только фоном: самый низкий приоритет, чтобы игра не замечала.
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 19);
    sched_param sp{};
    sched_setscheduler(0, SCHED_IDLE, &sp);
    static const char* const dirs[] = { "resources", "levels", "" }; // "" -- корень (архивы ТЧ: gamedata.db0...)
    std::string state = read_text(state_path(root));
    for (const char* sub : dirs)
    {
        const std::string dir = *sub ? root + sub + "/" : root;
        std::vector<std::string> files;
        if (DIR* d = opendir(dir.c_str()))
        {
            while (dirent* e = readdir(d))
            {
                const std::string n = e->d_name;
                const std::string ln = lower(n);
                const size_t dot = ln.rfind('.');
                if (dot == std::string::npos || ln.compare(dot, 3, ".db") != 0 || ln.find(".astc") != std::string::npos ||
                    ln.find(".orig") != std::string::npos)
                    continue;
                files.push_back(n);
            }
            closedir(d);
        }
        for (const std::string& n : files)
        {
            const std::string in = dir + n, out = in + ".astc", tmp = in + ".astc.tmp";
            struct stat st{};
            if (stat(in.c_str(), &st) != 0)
                continue;
            const std::string key = std::string(sub) + (*sub ? "/" : "") + n + " " + std::to_string(static_cast<long long>(st.st_size));
            struct stat st2{};
            if (listed(state, key) || stat(out.c_str(), &st2) == 0)
                continue;
            struct statvfs sv{};
            if (statvfs(dir.c_str(), &sv) != 0 ||
                static_cast<unsigned long long>(sv.f_bavail) * sv.f_frsize < static_cast<unsigned long long>(st.st_size) * 3 / 2 + (400ull << 20))
            {
                Msg("~ ASTC-перепаковка: мало места для %s", in.c_str());
                continue;
            }
            Msg("* ASTC-перепаковка: %s (%u МБ)", in.c_str(), u32(st.st_size >> 20));
            const u64 t0 = CPU::QPC();
            u32 converted = 0, total_dds = 0;
            if (repack_archive(in.c_str(), tmp.c_str(), converted, total_dds))
            {
                if (rename(tmp.c_str(), out.c_str()) == 0)
                    Msg("* ASTC-перепаковка: %s готов, текстур %u из %u, %u мс (применится при следующем запуске)", n.c_str(),
                        converted, total_dds, u32((CPU::QPC() - t0) * 1000ull / CPU::qpc_freq));
            }
            else
            {
                remove(tmp.c_str());
                // Нечего перекладывать -- запоминаем, чтобы не гонять архив каждый запуск.
                if (FILE* sf = fopen(state_path(root).c_str(), "ab"))
                {
                    fprintf(sf, "%s\n", key.c_str());
                    fclose(sf);
                }
                state += key + "\n";
            }
        }
    }
}
} // namespace astc_repack
#endif
