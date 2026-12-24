#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "xrCore/lzhuf.h"
#include "xrCore/Crypto/trivial_encryptor.h"
#include "xrCore/Compression/rt_compressor.h"

#include <gli/gli.hpp>
#include <astcenc.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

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

// --- Распаковка исходных BC1..BC5 (1-в-1 как в vkTextureUtils.cpp) ---
static void expand565(u32 c, u8 out[3])
{
    const u32 r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = u8((r << 3) | (r >> 2));
    out[1] = u8((g << 2) | (g >> 4));
    out[2] = u8((b << 3) | (b >> 2));
}

static void bc1_color_block(const u8* b, bool four, u8 out[16][4])
{
    const u32 c0 = u32(b[0]) | (u32(b[1]) << 8);
    const u32 c1 = u32(b[2]) | (u32(b[3]) << 8);
    u8 pal[4][4];
    expand565(c0, pal[0]);
    expand565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (four || c0 > c1)
    {
        for (int i = 0; i < 3; ++i)
        {
            pal[2][i] = u8((2 * pal[0][i] + pal[1][i]) / 3);
            pal[3][i] = u8((pal[0][i] + 2 * pal[1][i]) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    }
    else
    {
        for (int i = 0; i < 3; ++i)
        {
            pal[2][i] = u8((pal[0][i] + pal[1][i]) / 2);
            pal[3][i] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    const u32 bits = u32(b[4]) | (u32(b[5]) << 8) | (u32(b[6]) << 16) | (u32(b[7]) << 24);
    for (int i = 0; i < 16; ++i)
        std::memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
}

static void bc4_block(const u8* b, u8 out[16])
{
    const u32 a0 = b[0], a1 = b[1];
    u8 pal[8];
    pal[0] = u8(a0);
    pal[1] = u8(a1);
    if (a0 > a1)
        for (u32 i = 1; i < 7; ++i)
            pal[1 + i] = u8(((7 - i) * a0 + i * a1) / 7);
    else
    {
        for (u32 i = 1; i < 5; ++i)
            pal[1 + i] = u8(((5 - i) * a0 + i * a1) / 5);
        pal[6] = 0;
        pal[7] = 255;
    }
    u64 bits = 0;
    for (int i = 0; i < 6; ++i)
        bits |= u64(b[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        out[i] = pal[(bits >> (3 * i)) & 7];
}

// kind: 1 = BC1_RGBA, 6 = BC1_RGB, 2 = BC2, 3 = BC3, 4 = BC4, 5 = BC5 -> всегда в RGBA8 для astcenc
static void decode_bc_to_rgba8(u8 kind, u32 w, u32 h, const void* src, size_t srcSize, u8* dst)
{
    const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
    const u32 blockBytes = (kind == 1 || kind == 4 || kind == 6) ? 8 : 16;
    const u8* in = static_cast<const u8*>(src);

    for (u32 by = 0; by < bh; ++by)
    {
        for (u32 bx = 0; bx < bw; ++bx)
        {
            const size_t offset = (size_t(by) * bw + bx) * blockBytes;
            u8 px[16][4] = {};
            if (offset + blockBytes <= srcSize)
            {
                const u8* b = in + offset;
                switch (kind)
                {
                case 1: bc1_color_block(b, false, px); break;
                case 6:
                    bc1_color_block(b, false, px);
                    for (int i = 0; i < 16; ++i) px[i][3] = 255;
                    break;
                case 2:
                    bc1_color_block(b + 8, true, px);
                    for (int i = 0; i < 16; ++i)
                        px[i][3] = u8(((b[i / 2] >> (4 * (i & 1))) & 15) * 17);
                    break;
                case 3:
                {
                    bc1_color_block(b + 8, true, px);
                    u8 a[16];
                    bc4_block(b, a);
                    for (int i = 0; i < 16; ++i) px[i][3] = a[i];
                    break;
                }
                case 4:
                {
                    u8 ch[16];
                    bc4_block(b, ch);
                    for (int i = 0; i < 16; ++i) { px[i][0] = ch[i]; px[i][3] = 255; }
                    break;
                }
                case 5:
                {
                    u8 ch1[16], ch2[16];
                    bc4_block(b, ch1);
                    bc4_block(b + 8, ch2);
                    for (int i = 0; i < 16; ++i) { px[i][0] = ch1[i]; px[i][1] = ch2[i]; px[i][3] = 255; }
                    break;
                }
                }
            }
            for (u32 y = 0; y < 4 && by * 4 + y < h; ++y)
            {
                for (u32 x = 0; x < 4 && bx * 4 + x < w; ++x)
                {
                    u8* d = dst + (size_t(by * 4 + y) * w + (bx * 4 + x)) * 4;
                    std::memcpy(d, px[y * 4 + x], 4);
                }
            }
        }
    }
}

// Выбор размера блока ASTC по пути текстуры
struct AstcPreset
{
    u32 bx, by;
    gli::format fmt_unorm;
    gli::format fmt_srgb;
    bool normal_map;
    bool skip;
};

static AstcPreset pick_preset(const std::string& ln)
{
    // Не трогаем лайтмапы и маски террейна (малый вес, критичны к точности градиентов)
    if (ln.find("lmap#") != std::string::npos || ln.find("_mask") != std::string::npos || ln.find("ed\\") != std::string::npos)
        return { 4, 4, gli::FORMAT_RGBA_ASTC_4X4_UNORM_BLOCK16, gli::FORMAT_RGBA_ASTC_4X4_SRGB_BLOCK16, false, true };

    // Бамп-карты -> 4x4 с нормализацией
    if (ln.find("_bump") != std::string::npos)
        return { 4, 4, gli::FORMAT_RGBA_ASTC_4X4_UNORM_BLOCK16, gli::FORMAT_RGBA_ASTC_4X4_SRGB_BLOCK16, true, false };

    // UI, шрифты, частицы, декали -> 4x4 без мыла
    if (ln.find("\\ui\\") != std::string::npos || ln.find("ui_") != std::string::npos ||
        ln.find("\\fonts\\") != std::string::npos || ln.find("\\intro\\") != std::string::npos ||
        ln.find("\\pfx\\") != std::string::npos || ln.find("\\fx\\") != std::string::npos ||
        ln.find("\\wm\\") != std::string::npos || ln.find("\\hud\\") != std::string::npos)
        return { 4, 4, gli::FORMAT_RGBA_ASTC_4X4_UNORM_BLOCK16, gli::FORMAT_RGBA_ASTC_4X4_SRGB_BLOCK16, false, false };

    // Крупные полотна неба и террейна -> 8x8 (экономия 75% VRAM)
    if (ln.find("\\terrain\\") != std::string::npos || ln.find("\\sky\\") != std::string::npos)
        return { 8, 8, gli::FORMAT_RGBA_ASTC_8X8_UNORM_BLOCK16, gli::FORMAT_RGBA_ASTC_8X8_SRGB_BLOCK16, false, false };

    // Всё остальное (персонажи, оружие, техника, архитектура, природа) -> 6x6 (экономия 55% VRAM)
    return { 6, 6, gli::FORMAT_RGBA_ASTC_6X6_UNORM_BLOCK16, gli::FORMAT_RGBA_ASTC_6X6_SRGB_BLOCK16, false, false };
}

static bool encode_astc_level(u32 bx, u32 by, bool srgb, bool normal_map, u32 w, u32 h, const u8* rgba, std::vector<u8>& out)
{
    astcenc_config config{};
    const astcenc_profile profile = srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR;
    const unsigned flags = normal_map ? ASTCENC_FLG_MAP_NORMAL : 0;

    if (astcenc_config_init(profile, bx, by, 1, ASTCENC_PRE_MEDIUM, flags, &config) != ASTCENC_SUCCESS)
        return false;

    const unsigned threads = std::max(1u, std::thread::hardware_concurrency());
    astcenc_context* ctx = nullptr;
    if (astcenc_context_alloc(&config, threads, &ctx) != ASTCENC_SUCCESS)
        return false;

    void* slices[1] = { const_cast<u8*>(rgba) };
    astcenc_image image{};
    image.dim_x = w;
    image.dim_y = h;
    image.dim_z = 1;
    image.data_type = ASTCENC_TYPE_U8;
    image.data = slices;

    const astcenc_swizzle swizzle = normal_map
        ? astcenc_swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A }
        : astcenc_swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };

    const size_t blocks_x = (w + bx - 1) / bx;
    const size_t blocks_y = (h + by - 1) / by;
    out.resize(blocks_x * blocks_y * 16);

    bool ok = true;
    if (threads > 1)
    {
        std::vector<std::thread> pool;
        for (unsigned t = 0; t < threads; ++t)
        {
            pool.emplace_back([&, t]() {
                if (astcenc_compress_image(ctx, &image, &swizzle, out.data(), out.size(), t) != ASTCENC_SUCCESS)
                    ok = false;
            });
        }
        for (auto& th : pool) th.join();
    }
    else
    {
        ok = (astcenc_compress_image(ctx, &image, &swizzle, out.data(), out.size(), 0) == ASTCENC_SUCCESS);
    }

    astcenc_compress_reset(ctx);
    astcenc_context_free(ctx);
    return ok;
}

static bool convert_dds_to_astc_ktx(const std::string& name, const std::vector<u8>& dds, std::vector<u8>& out)
{
    const std::string ln = to_lower(name);
    const AstcPreset preset = pick_preset(ln);
    if (preset.skip)
        return false;

    // Фикс битого счётчика мипов (как в vk_load_dds_safe)
    std::vector<u8> dds_fixed = dds;
    if (dds_fixed.size() >= 128 && std::memcmp(dds_fixed.data(), "DDS ", 4) == 0)
    {
        u32 fl = 0, mp = 0;
        std::memcpy(&fl, dds_fixed.data() + 8, 4);
        std::memcpy(&mp, dds_fixed.data() + 28, 4);
        if ((fl & 0x20000u) && (mp == 0 || mp > 32))
        {
            const u32 one = 1;
            std::memcpy(dds_fixed.data() + 28, &one, 4);
        }
    }

    gli::texture tex = gli::load(reinterpret_cast<const char*>(dds_fixed.data()), dds_fixed.size());
    if (tex.empty() || tex.target() != gli::TARGET_2D || tex.layers() != 1 || tex.faces() != 1)
        return false;

    u8 kind = 0;
    const gli::format fmt = tex.format();
    const bool srgb = gli::is_srgb(fmt);

    switch (fmt)
    {
    case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8:
    case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8:
        // Для частиц pfx/fx чёрный пиксель DXT1 обязан стать прозрачным (kind = 1), как делает движок
        kind = (ln.find("\\pfx\\") != std::string::npos || ln.find("\\fx\\") != std::string::npos) ? 1 : 6;
        break;
    case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8:
    case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8:
        kind = 1;
        break;
    case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16:
    case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16:
        kind = 2;
        break;
    case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16:
    case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16:
        kind = 3;
        break;
    case gli::FORMAT_R_ATI1N_UNORM_BLOCK8:
        kind = 4;
        break;
    case gli::FORMAT_RG_ATI2N_UNORM_BLOCK16:
        kind = 5;
        break;
    default:
        return false;
    }

    const gli::format dst_fmt = srgb ? preset.fmt_srgb : preset.fmt_unorm;
    gli::texture res(gli::TARGET_2D, dst_fmt, tex.extent(0), 1, 1, tex.levels());

    for (size_t level = 0; level < tex.levels(); ++level)
    {
        const auto le = tex.extent(level);
        const u32 lw = u32(std::max(le.x, 1));
        const u32 lh = u32(std::max(le.y, 1));

        std::vector<u8> rgba(size_t(lw) * lh * 4);
        decode_bc_to_rgba8(kind, lw, lh, tex.data(0, 0, level), tex.size(level), rgba.data());

        std::vector<u8> compressed;
        if (!encode_astc_level(preset.bx, preset.by, srgb, preset.normal_map, lw, lh, rgba.data(), compressed))
            return false;

        if (res.size(level) != compressed.size())
            return false;

        std::memcpy(res.data(0, 0, level), compressed.data(), compressed.size());
    }

    std::vector<char> mem;
    if (!gli::save_ktx(res, mem))
        return false;

    out.assign(reinterpret_cast<u8*>(mem.data()), reinterpret_cast<u8*>(mem.data()) + mem.size());
    return true;
}

// Перепаковка .db архива (логика из vkAstcRepack.h)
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
            if (src.size() != s) break;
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
            if (body.size() != s) break;
            std::vector<u8> chunk(8 + s);
            std::memcpy(chunk.data(), &t, 4);
            std::memcpy(chunk.data() + 4, &s, 4);
            std::memcpy(chunk.data() + 8, body.data(), s);
            keep.push_back(std::move(chunk));
        }
        pos += 8 + static_cast<long long>(s);
    }

    if (!found) { fclose(f); return false; }

    std::vector<Ent> ents;
    for (size_t p = 0; p + 18 <= toc.size();)
    {
        u16 sz;
        Ent e;
        std::memcpy(&sz, &toc[p], 2);
        if (sz < 16 || p + 2 + sz > toc.size()) break;
        std::memcpy(&e.real, &toc[p + 2], 4);
        std::memcpy(&e.compr, &toc[p + 6], 4);
        std::memcpy(&e.crc, &toc[p + 10], 4);
        const size_t nl = sz - 16;
        e.name.assign(reinterpret_cast<char*>(&toc[p + 14]), nl);
        std::memcpy(&e.ptr, &toc[p + 14 + nl], 4);
        p += 2 + sz;
        ents.push_back(std::move(e));
    }
    if (ents.empty()) { fclose(f); return false; }

    FILE* o = fopen(out_path.c_str(), "wb");
    if (!o) { fclose(f); return false; }

    bool ok = true;
    for (auto& c : keep)
        ok = ok && fwrite(c.data(), 1, c.size(), o) == c.size();

    const long long data_start = ftello(o);
    u32 dtype = 0, dsize = 0;
    ok = ok && fwrite(&dtype, 4, 1, o) == 1 && fwrite(&dsize, 4, 1, o) == 1;
    long long cur = ftello(o);

    std::vector<u32> new_real(ents.size()), new_compr(ents.size()), new_ptr(ents.size()), new_crc(ents.size());

    for (size_t i = 0; i < ents.size() && ok; ++i)
    {
        Ent& e = ents[i];
        new_ptr[i] = u32(cur);
        new_crc[i] = e.crc;
        new_real[i] = e.real;
        new_compr[i] = e.compr;

        const std::string ln = to_lower(e.name);
        const bool is_dds = ln.size() > 4 && ln.compare(ln.size() - 4, 4, ".dds") == 0;
        std::vector<u8> raw = read_at(f, e.ptr, e.compr);
        if (raw.size() != e.compr) { ok = false; break; }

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
            if (!dds.empty() && convert_dds_to_astc_ktx(e.name, dds, out))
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
                ++converted;
            }
        }

        ok = fwrite(raw.data(), 1, raw.size(), o) == raw.size();
        cur += static_cast<long long>(raw.size());
        if (cur >= 0xFFFFFFF0LL) ok = false;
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

int main(int argc, char** argv)
{
    if (argc < 3)
    {
        std::cout << "Usage: xrdb_astc <input_dir_or_db> <output_dir>\n";
        return 1;
    }

    Core.Initialize("xrdb_astc", nullptr, false);

    fs::path in_p(argv[1]);
    fs::path out_dir(argv[2]);
    fs::create_directories(out_dir);

    auto process_file = [&](const fs::path& file) {
        fs::path dst = out_dir / file.filename();
        u32 conv = 0, tot = 0;
        std::cout << "Repacking: " << file.filename().string() << " ... " << std::flush;
        if (repack_archive(file, dst, conv, tot))
            std::cout << "OK (" << conv << "/" << tot << " DDS -> ASTC KTX1)\n";
        else
            std::cout << "FAILED or skipped\n";
    };

    if (fs::is_regular_file(in_p))
    {
        process_file(in_p);
    }
    else if (fs::is_directory(in_p))
    {
        for (const auto& entry : fs::recursive_directory_iterator(in_p))
        {
            if (!entry.is_regular_file()) continue;
            std::string ext = to_lower(entry.path().extension().string());
            if (ext.rfind(".db", 0) == 0)
            {
                fs::path rel = fs::relative(entry.path(), in_p);
                fs::path dst = out_dir / rel;
                fs::create_directories(dst.parent_path());
                u32 conv = 0, tot = 0;
                std::cout << "Repacking: " << rel.string() << " ... " << std::flush;
                if (repack_archive(entry.path(), dst, conv, tot))
                    std::cout << "OK (" << conv << "/" << tot << " DDS -> ASTC KTX1)\n";
                else
                    std::cout << "FAILED or skipped\n";
            }
        }
    }

    Core._destroy();
    return 0;
}
