#include "texture.h"

#include "dds_to_ktx2.h"

#include <mutex>

namespace xrsdk
{
namespace
{
constexpr char ktx2_mark[] = "\xABKTX 20\xBB\r\n\x1A\n";

u32 at32(const u8* p, size_t at)
{
    u32 v;
    std::memcpy(&v, p + at, 4);
    return v;
}
u64 at64(const u8* p, size_t at)
{
    u64 v;
    std::memcpy(&v, p + at, 8);
    return v;
}

size_t block_size(Pixels p) { return p == Pixels::bc1 || p == Pixels::bc4 ? 8 : 16; }

struct AstcSize { u32 x, y; };
bool astc_of(u32 vk, AstcSize& s)
{
    static const AstcSize sizes[] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 }, { 8, 8 }, { 10, 5 }, { 10, 6 },
        { 10, 8 }, { 10, 10 }, { 12, 10 }, { 12, 12 } };
    if (vk < 157 || vk > 184)
        return false;
    s = sizes[(vk - 157) / 2];
    return true;
}

bool dds_header(const u8* d, size_t size, Texture& t, size_t& at, u32& bits)
{
    if (size < 128 || std::memcmp(d, "DDS ", 4) != 0)
        return false;
    t.h = at32(d, 12);
    t.w = at32(d, 16);
    t.mips = at32(d, 8) & 0x20000 ? std::max(1u, at32(d, 28)) : 1;
    t.faces = at32(d, 112) & 0x200 ? 6 : 1;
    at = 128;
    bits = 0;
    const auto code = [&](const char* c) { return std::memcmp(d + 84, c, 4) == 0; };
    if (!(at32(d, 80) & 4))
    {
        bits = at32(d, 88);
        t.pixels = Pixels::rgba8;
        t.alpha = (at32(d, 80) & 1) != 0;
        t.format = format(t.alpha ? "без сжатия, %u бит, с прозрачностью" : "без сжатия, %u бит", bits);
        return t.w && t.h && t.w <= 16384 && t.h <= 16384 && bits && bits <= 32 && bits % 8 == 0;
    }
    if (code("DXT1")) { t.pixels = Pixels::bc1; t.format = "DXT1"; }
    else if (code("DXT3") || code("DXT2")) { t.pixels = Pixels::bc2; t.format = "DXT3"; t.alpha = true; }
    else if (code("DXT5") || code("DXT4")) { t.pixels = Pixels::bc3; t.format = "DXT5"; t.alpha = true; }
    else if (code("ATI1") || code("BC4U")) { t.pixels = Pixels::bc4; t.format = "ATI1 (BC4)"; }
    else if (code("ATI2") || code("BC5U")) { t.pixels = Pixels::bc5; t.format = "ATI2 (BC5)"; }
    else
    {
        t.format = "DDS, формат не поддерживается: " + std::string(reinterpret_cast<const char*>(d + 84), 4);
        return false;
    }
    return t.w && t.h && t.w <= 16384 && t.h <= 16384;
}

bool load_dds(const bytes& f, Texture& t, std::string& error, bool keep, u32 max_size)
{
    size_t at = 0;
    u32 bits = 0;
    if (!dds_header(f.data(), f.size(), t, at, bits))
    {
        error = t.format.empty() ? "повреждённый заголовок DDS" : t.format;
        return false;
    }
    const Pixels source = t.pixels;
    const u32 mips = std::min(t.mips, 15u);
    for (u32 face = 0; face < t.faces; ++face)
        for (u32 i = 0; i < mips; ++i)
        {
            Level l;
            l.w = std::max(1u, t.w >> i);
            l.h = std::max(1u, t.h >> i);
            const size_t n = bits ? size_t(l.w) * l.h * bits / 8 : size_t((l.w + 3) / 4) * ((l.h + 3) / 4) * block_size(source);
            if (at + n > f.size())
            {
                if (face == 0 && i > 0) // заявлено больше уровней, чем есть
                {
                    t.mips = i;
                    return true;
                }
                error = "файл обрезан";
                return false;
            }
            const u8* src = f.data() + at;
            at += n;
            if (max_size && std::max(l.w, l.h) > max_size && i + 1 < mips)
                continue;
            if (!bits && keep)
                l.data.assign(src, src + n);
            else if (!bits)
            {
                static const int kinds[] = { 0, 1, 2, 3, 4, 5 };
                l.data.resize(size_t(l.w) * l.h * 4);
                dds_to_ktx2::detail::decode_level(kinds[int(source)], l.w, l.h, src, n, l.data.data());
            }
            else
            {
                u32 mask[4] = { at32(f.data(), 92), at32(f.data(), 96), at32(f.data(), 100), at32(f.data(), 104) };
                if (!mask[0] && !mask[1] && !mask[2])
                    mask[0] = mask[1] = mask[2] = 255;
                const u32 step = bits / 8;
                l.data.resize(size_t(l.w) * l.h * 4);
                for (size_t p = 0; p < size_t(l.w) * l.h; ++p)
                {
                    u32 v = 0;
                    std::memcpy(&v, src + p * step, step);
                    for (int c = 0; c < 4; ++c)
                    {
                        u32 value = c == 3 ? 255 : 0;
                        if (mask[c])
                        {
                            const int shift = __builtin_ctz(mask[c]);
                            const u32 top = mask[c] >> shift;
                            value = u32((u64((v & mask[c]) >> shift) * 255 + top / 2) / top);
                        }
                        l.data[p * 4 + size_t(c)] = u8(value);
                    }
                }
            }
            t.levels.push_back(std::move(l));
        }
    if (!keep || bits)
        t.pixels = Pixels::rgba8;
    return !t.levels.empty();
}

bool ktx2_header(const u8* d, size_t size, Texture& t)
{
    if (size < 80 || std::memcmp(d, ktx2_mark, 12) != 0)
        return false;
    const u32 vk = at32(d, 12);
    t.w = at32(d, 20);
    t.h = at32(d, 24);
    t.faces = std::max(1u, at32(d, 36));
    t.mips = std::max(1u, at32(d, 40));
    AstcSize s;
    if (astc_of(vk, s))
        t.format = format("ASTC %ux%u (KTX2)", s.x, s.y);
    else if (vk == 147 || vk == 148)
        t.format = "ETC2 (KTX2)";
    else if (vk == 151 || vk == 152)
        t.format = "ETC2 с прозрачностью (KTX2)";
    else
        t.format = format("KTX2, формат %u", vk);
    return t.w && t.h && t.w <= 16384 && t.h <= 16384;
}

bool load_ktx2(const bytes& f, Texture& t, std::string& error, u32 max_size)
{
    if (!ktx2_header(f.data(), f.size(), t))
    {
        error = "повреждённый заголовок KTX2";
        return false;
    }
    const u32 vk = at32(f.data(), 12), pack = at32(f.data(), 44);
    AstcSize s{ 4, 4 };
    const bool astc = astc_of(vk, s), etc = vk == 147 || vk == 148 || vk == 151 || vk == 152, two = vk >= 151;
    if ((!astc && !etc) || (pack != 0 && pack != 3) || f.size() < 80 + size_t(t.mips) * 24)
    {
        error = t.format + ": не поддерживается";
        return false;
    }
    astcenc_context* context = nullptr;
    if (astc)
    {
        astcenc_config config;
        astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
        (void)swizzle;
        if (astcenc_config_init(ASTCENC_PRF_LDR, s.x, s.y, 1, ASTCENC_PRE_FASTEST, ASTCENC_FLG_DECOMPRESS_ONLY, &config) != ASTCENC_SUCCESS ||
            dds_to_ktx2::detail::context_alloc(&config, &context, 0) != ASTCENC_SUCCESS)
        {
            error = "не запускается распаковщик ASTC";
            return false;
        }
    }
    std::vector<std::vector<Level>> faces(t.faces);
    bool good = true;
    for (u32 i = 0; i < t.mips && good; ++i)
    {
        const u8* record = f.data() + 80 + size_t(i) * 24;
        const u64 at = at64(record, 0), n = at64(record, 8), plain = at64(record, 16);
        const u32 w = std::max(1u, t.w >> i), h = std::max(1u, t.h >> i);
        if (max_size && std::max(w, h) > max_size && i + 1 < t.mips)
            continue;
        const size_t one = size_t((w + s.x - 1) / s.x) * ((h + s.y - 1) / s.y) * (astc || two ? 16 : 8);
        if (at > f.size() || n > f.size() - at || plain > (1u << 30) || (pack ? plain : n) < one * t.faces)
        {
            good = false;
            break;
        }
        bytes raw;
        const u8* src = f.data() + at;
        if (pack)
        {
            raw.resize(size_t(plain));
            uLongf got = uLongf(plain);
            if (uncompress(raw.data(), &got, src, uLong(n)) != Z_OK || got != plain)
            {
                good = false;
                break;
            }
            src = raw.data();
        }
        for (u32 face = 0; face < t.faces && good; ++face, src += one)
        {
            Level l;
            l.w = w;
            l.h = h;
            l.data.resize(size_t(w) * h * 4);
            if (astc)
            {
                void* slice = l.data.data();
                astcenc_image image{ w, h, 1, ASTCENC_TYPE_U8, &slice };
                const astcenc_swizzle swizzle{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
                good = astcenc_decompress_image(context, src, one, &image, &swizzle, 0) == ASTCENC_SUCCESS;
                astcenc_decompress_reset(context);
            }
            else
                for (u32 by = 0, k = 0; by < (h + 3) / 4; ++by)
                    for (u32 bx = 0; bx < (w + 3) / 4; ++bx, ++k)
                    {
                        u8 px[16][4], a[16];
                        const u8* b = src + size_t(k) * (two ? 16 : 8);
                        std::memset(a, 255, sizeof a);
                        if (two)
                            etc2::eac_decode(b, a);
                        etc2::color_decode(b + (two ? 8 : 0), px);
                        for (u32 y = 0; y < 4 && by * 4 + y < h; ++y)
                            for (u32 x = 0; x < 4 && bx * 4 + x < w; ++x)
                            {
                                u8* d = &l.data[(size_t(by * 4 + y) * w + bx * 4 + x) * 4];
                                std::memcpy(d, px[y * 4 + x], 3);
                                d[3] = a[y * 4 + x];
                            }
                    }
            faces[face].push_back(std::move(l));
        }
    }
    if (context)
        astcenc_context_free(context);
    if (!good)
    {
        error = "повреждённые данные KTX2";
        return false;
    }
    for (auto& face : faces)
        for (Level& l : face)
            t.levels.push_back(std::move(l));
    t.pixels = Pixels::rgba8;
    if (!t.levels.empty())
        for (size_t i = 3; i < t.levels[0].data.size() && !t.alpha; i += 4)
            t.alpha = t.levels[0].data[i] < 250;
    return !t.levels.empty();
}
} // namespace

bool Texture::rgba(u32 level, u32 face, bytes& out) const
{
    const size_t per_face = faces ? levels.size() / faces : 0;
    const size_t i = face * per_face + level;
    if (level >= per_face || i >= levels.size())
        return false;
    const Level& l = levels[i];
    if (pixels == Pixels::rgba8)
    {
        out = l.data;
        return true;
    }
    out.resize(size_t(l.w) * l.h * 4);
    return dds_to_ktx2::detail::decode_level(int(pixels), l.w, l.h, l.data.data(), l.data.size(), out.data());
}

bool load_texture(const bytes& file, Texture& out, std::string& error, bool keep_blocks, u32 max_size)
{
    out = {};
    if (file.size() >= 12 && !std::memcmp(file.data(), ktx2_mark, 12))
        return load_ktx2(file, out, error, max_size);
    if (file.size() >= 4 && !std::memcmp(file.data(), "DDS ", 4))
        return load_dds(file, out, error, keep_blocks, max_size);
    error = "это не DDS и не KTX2";
    return false;
}

bool texture_info(const u8* head, size_t size, Texture& out)
{
    out = {};
    size_t at;
    u32 bits;
    return ktx2_header(head, size, out) || dds_header(head, size, out, at, bits);
}

bool encode_png(u32 w, u32 h, const bytes& rgba, bytes& out)
{
    if (rgba.size() < size_t(w) * h * 4)
        return false;
    bytes rows;
    rows.reserve((size_t(w) * 4 + 1) * h);
    for (u32 y = 0; y < h; ++y)
    {
        rows.push_back(0);
        rows.insert(rows.end(), rgba.begin() + std::ptrdiff_t(size_t(y) * w * 4), rgba.begin() + std::ptrdiff_t(size_t(y + 1) * w * 4));
    }
    uLongf n = compressBound(uLong(rows.size()));
    bytes z(n);
    if (compress2(z.data(), &n, rows.data(), uLong(rows.size()), 6) != Z_OK)
        return false;
    z.resize(n);
    const auto be = [](bytes& o, u32 v) { for (int i = 3; i >= 0; --i) o.push_back(u8(v >> (8 * i))); };
    const auto chunk = [&](const char* id, const bytes& body)
    {
        be(out, u32(body.size()));
        const size_t from = out.size();
        out.insert(out.end(), id, id + 4);
        out.insert(out.end(), body.begin(), body.end());
        be(out, xrsdk::crc32(out.data() + from, out.size() - from));
    };
    static const u8 mark[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    out.assign(mark, mark + 8);
    bytes head;
    be(head, w);
    be(head, h);
    head.insert(head.end(), { 8, 6, 0, 0, 0 });
    chunk("IHDR", head);
    chunk("IDAT", z);
    chunk("IEND", {});
    return true;
}

bool save_png(const fs::path& path, u32 w, u32 h, const bytes& rgba, std::string& error)
{
    bytes out;
    if (!encode_png(w, h, rgba, out))
    {
        error = "картинка не кодируется";
        return false;
    }
    return write_file(path, out, error);
}
} // namespace xrsdk
