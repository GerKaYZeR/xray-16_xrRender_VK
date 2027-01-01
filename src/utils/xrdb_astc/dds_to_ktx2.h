#pragma once
// DDS (BC1..BC5, у частиц и несжатые) -> KTX2 с блоками ASTC или ETC2. Один вызов -- одна текстура, один поток: распараллеливание по текстурам делает
// вызывающий, контексты кодировщика живут в Encoder и переиспользуются (создание дороже самого сжатия мелкой текстуры).
// Мип-уровни берутся из исходного файла, не пересчитываются. От движка заголовок не зависит.
#include <gli/gli.hpp>
#include <astcenc.h>
#include <zlib.h>

#include "etc2_encode.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

namespace dds_to_ktx2
{
using bytes = std::vector<std::uint8_t>;

enum class Pack : std::uint32_t { none = 0, zlib = 3 }; // supercompressionScheme из спецификации KTX2

struct Options
{
    float quality = 10.f; // шкала astcenc: 10 -- fast, 60 -- medium
    Pack pack = Pack::zlib;
};

inline std::string preset_name(const std::string& name)
{
    std::string s = name;
    for (char& c : s)
        c = c == '/' ? '\\' : char(std::tolower(static_cast<unsigned char>(c)));
    if (s.empty() || s[0] != '\\')
        s.insert(s.begin(), '\\');
    return s;
}

// Сторона блока ASTC по виду текстуры. Замер на 103 текстурах ЗП (01.2027), PSNR цвета к распакованному DXT:
//   4x4 -- 45..60 дБ, 8 бит на точку; 5x5 -- 40..46, 5.12; 6x6 -- 38..44, 3.56; 8x8 -- 34..40, 2.
inline unsigned pick_block(const std::string& n, bool alpha)
{
    const auto has = [&](const char* s) { return n.find(s) != std::string::npos; };
    if (has("_bump#")) // поправка нормали и высота: значения плавные, 41 дБ и на 6x6
        return 6;
    // Нормали (на 5x5 уже 36 дБ), карты освещения и маски рельефа -- ошибка видна пятнами; интерфейс и частицы -- мылом.
    if (has("lmap#") || has("_bump") || has("_mask") || has("_hmap") || has("\\terrain\\") || has("\\ui\\") || has("\\ui_") ||
        has("\\fonts\\") || has("\\hud\\") || has("\\pfx\\") || has("\\fx\\") || has("\\wm\\"))
        return 4;
    // Вплотную к камере или с вырезом по альфе; карты уровней -- мелкие надписи.
    if (alpha || has("\\act\\") || has("\\wpn\\") || has("\\map\\") || has("\\intro\\"))
        return 5;
    return 6;
}

// Частицы: дым, взрывы, искры. Пустые точки обязаны остаться пустыми, иначе виден край квадрата, а мелкие мипы (дым вдали,
// низкое разрешение рендера) портятся первыми. Поэтому формат выбирается проверкой результата, см. convert_effect.
inline bool is_effect(const std::string& n)
{
    return n.find("\\pfx\\") != std::string::npos || n.find("\\fx\\") != std::string::npos;
}

// По заголовку DDS (128 байт): сколько в текстуре работы для Encoder::convert, в точках; 0 -- она останется как есть. Правила те
// же, что в convert; частицы считаются вшестеро дороже -- их кодируют тщательнее и проверяют.
inline std::uint64_t estimate(const std::string& name, const std::uint8_t* dds)
{
    const auto u32_at = [&](size_t at) { std::uint32_t v; std::memcpy(&v, dds + at, 4); return v; };
    const std::string n = preset_name(name);
    if (std::memcmp(dds, "DDS ", 4) != 0 || n.find("\\ed\\") != std::string::npos)
        return 0;
    const std::uint32_t h = u32_at(12), w = u32_at(16);
    const bool cube = (u32_at(112) & 0x200u) != 0;
    if (!w || !h || w > 16384 || h > 16384 || (cube && w <= 256))
        return 0;
    static const char codes[][5] = { "DXT1", "DXT3", "DXT5", "ATI1", "ATI2", "BC4U", "BC5U", "DX10" };
    bool known = false;
    for (const char* code : codes)
        known = known || std::memcmp(dds + 84, code, 4) == 0;
    const bool effect = is_effect(n);
    if (!known && !(effect && (u32_at(80) & 4) == 0 && u32_at(88) == 32 && n.find("dist") == std::string::npos))
        return 0;
    return std::uint64_t(w) * h * (cube ? 6 : 1) * (u32_at(28) > 1 ? 4 : 3) / 3 * (effect ? 6 : 1);
}

namespace detail
{
inline void expand565(unsigned c, std::uint8_t* o)
{
    const unsigned r = c >> 11 & 31, g = c >> 5 & 63, b = c & 31;
    o[0] = std::uint8_t(r << 3 | r >> 2);
    o[1] = std::uint8_t(g << 2 | g >> 4);
    o[2] = std::uint8_t(b << 3 | b >> 2);
    o[3] = 255;
}

// four -- всегда четыре цвета (BC2/BC3); black -- альфа чёрной точки трёхцветного блока BC1.
inline void color_block(const std::uint8_t* b, bool four, std::uint8_t black, std::uint8_t px[16][4])
{
    const unsigned c0 = b[0] | b[1] << 8, c1 = b[2] | b[3] << 8;
    std::uint8_t p[4][4];
    expand565(c0, p[0]);
    expand565(c1, p[1]);
    const bool full = four || c0 > c1;
    for (int i = 0; i < 3; ++i)
    {
        p[2][i] = std::uint8_t(full ? (2 * p[0][i] + p[1][i]) / 3 : (p[0][i] + p[1][i]) / 2);
        p[3][i] = std::uint8_t(full ? (p[0][i] + 2 * p[1][i]) / 3 : 0);
    }
    p[2][3] = 255;
    p[3][3] = full ? 255 : black;
    const std::uint32_t idx = b[4] | b[5] << 8 | b[6] << 16 | std::uint32_t(b[7]) << 24;
    for (int i = 0; i < 16; ++i)
        std::memcpy(px[i], p[idx >> (2 * i) & 3], 4);
}

inline void channel_block(const std::uint8_t* b, std::uint8_t out[16])
{
    std::uint8_t p[8] = { b[0], b[1] };
    if (b[0] > b[1])
        for (int i = 1; i < 7; ++i)
            p[i + 1] = std::uint8_t(((7 - i) * b[0] + i * b[1]) / 7);
    else
    {
        for (int i = 1; i < 5; ++i)
            p[i + 1] = std::uint8_t(((5 - i) * b[0] + i * b[1]) / 5);
        p[6] = 0;
        p[7] = 255;
    }
    std::uint64_t idx = 0;
    for (int i = 0; i < 6; ++i)
        idx |= std::uint64_t(b[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i)
        out[i] = p[idx >> (3 * i) & 7];
}

// kind: 1 -- BC1 с прозрачной точкой, 6 -- BC1 непрозрачный, 2..5 -- BC2..BC5.
inline bool decode_level(int kind, unsigned w, unsigned h, const std::uint8_t* src, size_t size, std::uint8_t* dst)
{
    const size_t step = kind == 1 || kind == 6 || kind == 4 ? 8 : 16;
    const unsigned bw = (w + 3) / 4, bh = (h + 3) / 4;
    if (size < size_t(bw) * bh * step)
        return false;
    for (unsigned by = 0; by < bh; ++by)
        for (unsigned bx = 0; bx < bw; ++bx, src += step)
        {
            std::uint8_t px[16][4], a[16], g[16];
            if (kind == 1 || kind == 6)
                color_block(src, false, kind == 6 ? 255 : 0, px);
            else if (kind == 2 || kind == 3)
            {
                color_block(src + 8, true, 255, px);
                if (kind == 3)
                    channel_block(src, a);
                for (int i = 0; i < 16; ++i)
                    px[i][3] = kind == 3 ? a[i] : std::uint8_t((src[i / 2] >> (4 * (i & 1)) & 15) * 17);
            }
            else
            {
                channel_block(src, a);
                if (kind == 5)
                    channel_block(src + 8, g);
                for (int i = 0; i < 16; ++i)
                {
                    px[i][0] = a[i];
                    px[i][1] = kind == 5 ? g[i] : 0;
                    px[i][2] = 0;
                    px[i][3] = 255;
                }
            }
            for (unsigned y = 0; y < 4 && by * 4 + y < h; ++y)
                std::memcpy(dst + (size_t(by * 4 + y) * w + bx * 4) * 4, px[y * 4], std::min(4u, w - bx * 4) * 4);
        }
    return true;
}

// astcenc 5.3 принимает 3 аргумента, более новые из исходников -- 4 (parent_context).
template <typename C, typename X>
auto context_alloc(C* c, X** x, int) -> decltype(astcenc_context_alloc(c, 1u, x, static_cast<const astcenc_context*>(nullptr)))
{
    return astcenc_context_alloc(c, 1u, x, static_cast<const astcenc_context*>(nullptr));
}
template <typename C, typename X>
auto context_alloc(C* c, X** x, long) -> decltype(astcenc_context_alloc(c, 1u, x))
{
    return astcenc_context_alloc(c, 1u, x);
}

// Все ли точки на месте: gli верит заголовку и у обрезанного файла читает дальше конца. Незнакомый формат -- «нет».
inline bool complete(const bytes& dds)
{
    const auto u32_at = [&](size_t at) { std::uint32_t v; std::memcpy(&v, &dds[at], 4); return v; };
    const auto code = [&](const char* c) { return std::memcmp(&dds[84], c, 4) == 0; };
    size_t at = 128, block = 0, bits = 0;
    if (code("DX10"))
    {
        if (dds.size() < 148)
            return false;
        at = 148;
        const std::uint32_t format = u32_at(128); // DXGI_FORMAT: BC1 и BC4 -- 8 байт на блок, BC2, BC3, BC5 -- 16
        block = (format >= 70 && format <= 72) || (format >= 79 && format <= 81) ? 8 :
            (format >= 73 && format <= 78) || (format >= 82 && format <= 84) ? 16 : 0;
    }
    else if (u32_at(80) & 4)
        block = code("DXT1") || code("ATI1") || code("BC4U") || code("BC4S") ? 8 :
            code("DXT2") || code("DXT3") || code("DXT4") || code("DXT5") || code("ATI2") || code("BC5U") || code("BC5S") ? 16 : 0;
    else
        bits = u32_at(88);
    const std::uint64_t h = u32_at(12), w = u32_at(16);
    if ((!block && (bits == 0 || bits > 128)) || !w || !h || w > 16384 || h > 16384)
        return false;
    const std::uint32_t levels = u32_at(8) & 0x20000u ? u32_at(28) : 1, sides = u32_at(112);
    std::uint64_t need = 0;
    for (std::uint32_t l = 0; l < levels && l < 32; ++l)
    {
        const std::uint64_t lw = std::max<std::uint64_t>(1, w >> l), lh = std::max<std::uint64_t>(1, h >> l);
        need += block ? (lw + 3) / 4 * ((lh + 3) / 4) * block : lw * lh * bits / 8;
    }
    unsigned faces = 0;
    for (std::uint32_t bit = 0x400; bit <= 0x8000; bit <<= 1)
        faces += (sides & bit) != 0;
    return dds.size() >= at + need * (sides & 0x200u ? std::max(1u, faces) : 1);
}

inline void put32(bytes& o, size_t at, std::uint32_t v) { std::memcpy(&o[at], &v, 4); }
inline void put64(bytes& o, size_t at, std::uint64_t v) { std::memcpy(&o[at], &v, 8); }
} // namespace detail

class Encoder
{
public:
    explicit Encoder(const Options& options) : opt(options) {}
    Encoder(const Encoder&) = delete;
    Encoder& operator=(const Encoder&) = delete;
    ~Encoder()
    {
        for (auto& c : contexts)
            astcenc_context_free(c.second);
    }

    // false -- текстуру лучше оставить как есть (не BC, служебная, повреждена), out не тронут.
    bool convert(const std::string& name, bytes dds, bytes& out)
    {
        const std::string n = preset_name(name);
        if (n.find("\\ed\\") != std::string::npos || dds.size() < 128 || std::memcmp(dds.data(), "DDS ", 4) != 0)
            return false;
        std::uint32_t flags, mips;
        std::memcpy(&flags, &dds[8], 4);
        std::memcpy(&mips, &dds[28], 4);
        if ((flags & 0x20000u) && (mips == 0 || mips > 32)) // gli зацикливается на таком заголовке
            detail::put32(dds, 28, 1);
        if (!detail::complete(dds))
            return false;

        const gli::texture tex = gli::load(reinterpret_cast<const char*>(dds.data()), dds.size());
        if (tex.empty() || tex.layers() != 1)
            return false;
        const bool cube = tex.target() == gli::TARGET_CUBE && tex.faces() == 6;
        if (!cube && !(tex.target() == gli::TARGET_2D && tex.faces() == 1))
            return false;
        const unsigned w = unsigned(tex.extent(0).x), h = unsigned(tex.extent(0).y);
        if (cube && w <= 256) // мелкие кубмапы окружения движок смешивает на процессоре: ему нужны исходные точки
            return false;

        int kind = 0; // 7 и 8 -- несжатые RGBA и BGRA, только у частиц
        switch (tex.format())
        {
        case gli::FORMAT_RGBA8_UNORM_PACK8:
        case gli::FORMAT_BGRA8_UNORM_PACK8:
            // Карты искажений (pfx_dist*) -- как есть: их ровный фон после сжатия сдвигается и искажает картинку квадратом.
            if (!is_effect(n) || n.find("dist") != std::string::npos)
                return false;
            kind = tex.format() == gli::FORMAT_RGBA8_UNORM_PACK8 ? 7 : 8;
            break;
        case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8:
        case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8: // у частиц чёрная точка прозрачна, как в движке
            kind = is_effect(n) ? 1 : 6;
            break;
        case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8:
        case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8: kind = 1; break;
        case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16:
        case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16: kind = 2; break;
        case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16:
        case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16: kind = 3; break;
        case gli::FORMAT_R_ATI1N_UNORM_BLOCK8: kind = 4; break;
        case gli::FORMAT_RG_ATI2N_UNORM_BLOCK16: kind = 5; break;
        default: return false;
        }
        const bool srgb = gli::is_srgb(tex.format());

        std::vector<bytes> levels(tex.levels()); // грани подряд, как хранит KTX2
        if (!cube && !srgb && is_effect(n))
            return convert_effect(tex, kind, levels, out);
        std::vector<std::uint64_t> raw(tex.levels());
        bytes rgba, back;
        unsigned block = 0;
        bool alpha = false;
        size_t points = 0, empty = 0, dirty = 0, moved = 0; // для проверки прозрачности на крупном блоке
        for (size_t l = 0; l < tex.levels(); ++l)
        {
            const unsigned lw = unsigned(std::max(tex.extent(l).x, 1)), lh = unsigned(std::max(tex.extent(l).y, 1));
            for (size_t f = 0; f < tex.faces(); ++f)
            {
                rgba.resize(size_t(lw) * lh * 4);
                if (!detail::decode_level(kind, lw, lh, static_cast<const std::uint8_t*>(tex.data(0, f, l)), tex.size(l), rgba.data()))
                    return false;
                if (!block)
                {
                    for (size_t i = 3; i < rgba.size() && !alpha; i += 4)
                        alpha = rgba[i] != 255;
                    block = pick_block(n, alpha);
                }
                const size_t at = levels[l].size(), size = size_t((lw + block - 1) / block) * ((lh + block - 1) / block) * 16;
                levels[l].resize(at + size);
                if (!encode(block, srgb, lw, lh, rgba.data(), levels[l].data() + at, size, opt.quality))
                    return false;
                if (!alpha || block == 4 || cube)
                    continue;
                back.resize(rgba.size());
                if (!decode(block, srgb, lw, lh, levels[l], back, opt.quality))
                    return false;
                points += rgba.size() / 4;
                for (size_t i = 3; i < rgba.size(); i += 4)
                {
                    empty += rgba[i] == 0;
                    dirty += rgba[i] == 0 && back[i] > 16;
                    moved += (rgba[i] >= 200) != (back[i] >= 200); // порог выреза у листвы и решёток
                }
            }
            raw[l] = levels[l].size();
            // Грязь на пустом месте или сдвинутый край выреза: вся текстура заново, блоком 4x4.
            if (l + 1 == tex.levels() && block != 4 && (dirty * 1000 > empty || moved * 100 > points))
            {
                block = 4;
                dirty = moved = 0;
                for (bytes& level : levels)
                    level.clear();
                l = size_t(-1);
            }
        }

        // Номера VkFormat: ASTC_4x4_UNORM 157, 5x5 161, 6x6 165; SRGB на единицу больше.
        return finish(levels, raw, w, h, unsigned(tex.faces()), (block == 4 ? 157u : block == 5 ? 161u : 165u) + (srgb ? 1u : 0u), out);
    }

private:
    Options opt;
    std::map<unsigned, astcenc_context*> contexts;

    // Ошибка по всем уровням: цвет, умноженный на прозрачность, и наибольший след на пустом месте (прозрачном или чёрном).
    struct Error
    {
        double sum = 0;
        size_t count = 0;
        int empty = 0;
        void add(const bytes& a, const bytes& b)
        {
            for (size_t i = 0; i < a.size(); i += 4)
            {
                int top = 0;
                for (int c = 0; c < 3; ++c)
                {
                    const double y = b[i + c] * b[i + 3] / 255., d = a[i + c] * a[i + 3] / 255. - y;
                    sum += d * d;
                    top = std::max(top, int(y + .5));
                }
                if (a[i + 3] == 0)
                    empty = std::max<int>(empty, b[i + 3]);
                else if (!a[i] && !a[i + 1] && !a[i + 2])
                    empty = std::max(empty, top);
            }
            count += a.size() / 4 * 3;
        }
        double psnr() const { return sum > 0 ? 10 * std::log10(255. * 255. * double(count) / sum) : 99; }
        bool good(double least) const { return empty <= 3 && psnr() >= least; }
    };

    // ASTC 4x4, если пустое осталось пустым; иначе ETC2 (прозрачность в нём точнее, цвет грубее); иначе текстура не трогается.
    // Замер на 111 несжатых частицах ЗП: 52 -- ASTC, 49 -- ETC2, 10 -- как есть, вместе 73 -> 20 МБ.
    bool convert_effect(const gli::texture& tex, int kind, std::vector<bytes>& levels, bytes& out)
    {
        std::vector<bytes> src(levels.size());
        std::vector<std::uint64_t> raw(levels.size());
        bool alpha = false;
        const auto side = [&](size_t l) { return std::pair{ unsigned(std::max(tex.extent(l).x, 1)), unsigned(std::max(tex.extent(l).y, 1)) }; };
        for (size_t l = 0; l < levels.size(); ++l)
        {
            const auto [w, h] = side(l);
            const auto* data = static_cast<const std::uint8_t*>(tex.data(0, 0, l));
            src[l].resize(size_t(w) * h * 4);
            if (kind < 7)
            {
                if (!detail::decode_level(kind, w, h, data, tex.size(l), src[l].data()))
                    return false;
            }
            else
            {
                if (tex.size(l) < src[l].size())
                    return false;
                std::memcpy(src[l].data(), data, src[l].size());
                for (size_t i = 0; kind == 8 && i < src[l].size(); i += 4)
                    std::swap(src[l][i], src[l][i + 2]);
            }
            for (size_t i = 3; i < src[l].size() && !alpha; i += 4)
                alpha = src[l][i] != 255;
        }
        const auto [w0, h0] = side(0);

        Error astc;
        bytes back;
        for (size_t l = 0; l < levels.size(); ++l)
        {
            const auto [w, h] = side(l);
            levels[l].resize(size_t((w + 3) / 4) * ((h + 3) / 4) * 16);
            raw[l] = levels[l].size();
            back.resize(src[l].size());
            if (!encode(4, false, w, h, src[l].data(), levels[l].data(), levels[l].size(), 60.f) || !decode(4, false, w, h, levels[l], back, 60.f))
                return false;
            astc.add(src[l], back);
        }
        if (astc.good(40))
            return finish(levels, raw, w0, h0, 1, 157, out);

        Error etc;
        const unsigned step = alpha ? 16 : 8;
        for (size_t l = 0; l < levels.size(); ++l)
        {
            const auto size = side(l);
            const unsigned w = size.first, h = size.second, bw = (w + 3) / 4, bh = (h + 3) / 4;
            levels[l].assign(size_t(bw) * bh * step, 0);
            raw[l] = levels[l].size();
            back.resize(src[l].size());
            for (unsigned b = 0; b < bw * bh; ++b)
            {
                std::uint8_t px[16][4], a[16], *to = &levels[l][size_t(b) * step];
                int weight[16]; // цвет прозрачных точек не виден
                const auto at = [&](unsigned i) { return (size_t(std::min(h - 1, b / bw * 4 + i / 4)) * w + std::min(w - 1, b % bw * 4 + i % 4)) * 4; };
                for (unsigned i = 0; i < 16; ++i)
                {
                    std::memcpy(px[i], &src[l][at(i)], 4);
                    a[i] = px[i][3];
                    weight[i] = alpha ? std::max(8, a[i] / 2) : 1;
                }
                if (alpha)
                {
                    etc2::eac_block(a, to);
                    etc2::eac_decode(to, a);
                }
                etc2::color_block(px, weight, to + step - 8);
                if (!etc2::color_decode(to + step - 8, px))
                    return false;
                for (unsigned i = 0; i < 16; ++i)
                {
                    px[i][3] = a[i];
                    if (b % bw * 4 + i % 4 < w && b / bw * 4 + i / 4 < h)
                        std::memcpy(&back[at(i)], px[i], 4);
                }
            }
            etc.add(src[l], back);
        }
        return etc.good(38) && finish(levels, raw, w0, h0, 1, alpha ? 151 : 147, out); // ETC2_R8G8B8A8_UNORM, ETC2_R8G8B8_UNORM
    }

    bool finish(std::vector<bytes>& levels, const std::vector<std::uint64_t>& raw, unsigned w, unsigned h, unsigned faces,
        std::uint32_t format, bytes& out)
    {
        Pack pack = opt.pack;
        if (pack == Pack::zlib)
        {
            std::vector<bytes> small(levels.size());
            size_t before = 0, after = 0;
            for (size_t l = 0; l < levels.size(); ++l)
            {
                uLongf n2 = compressBound(uLong(levels[l].size()));
                small[l].resize(n2);
                if (compress2(small[l].data(), &n2, levels[l].data(), uLong(levels[l].size()), 9) != Z_OK)
                    return false;
                small[l].resize(n2);
                before += levels[l].size();
                after += n2;
            }
            if (after < before - before / 20) // меньше 5 % -- не стоит распаковки
                levels.swap(small);
            else
                pack = Pack::none;
        }
        write(levels, raw, w, h, faces, format, pack, out);
        return true;
    }

    // Читает тем же контекстом, которым encode только что записал.
    bool decode(unsigned block, bool srgb, unsigned w, unsigned h, const bytes& in, bytes& rgba, float quality)
    {
        astcenc_context* ctx = contexts[key(block, srgb, quality)];
        void* slices[1] = { rgba.data() };
        astcenc_image image{};
        image.dim_x = w;
        image.dim_y = h;
        image.dim_z = 1;
        image.data_type = ASTCENC_TYPE_U8;
        image.data = slices;
        const astcenc_swizzle same{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
        const bool ok = astcenc_decompress_image(ctx, in.data(), in.size(), &image, &same, 0) == ASTCENC_SUCCESS;
        astcenc_decompress_reset(ctx);
        return ok;
    }

    static unsigned key(unsigned block, bool srgb, float quality) { return unsigned(quality) * 32 + block * 2 + (srgb ? 1 : 0); }

    bool encode(unsigned block, bool srgb, unsigned w, unsigned h, std::uint8_t* rgba, std::uint8_t* out, size_t size, float quality)
    {
        astcenc_context*& ctx = contexts[key(block, srgb, quality)];
        if (!ctx)
        {
            astcenc_config config{};
            if (astcenc_config_init(srgb ? ASTCENC_PRF_LDR_SRGB : ASTCENC_PRF_LDR, block, block, 1, quality, 0, &config) !=
                    ASTCENC_SUCCESS || detail::context_alloc(&config, &ctx, 0) != ASTCENC_SUCCESS)
            {
                ctx = nullptr;
                return false;
            }
        }
        void* slices[1] = { rgba };
        astcenc_image image{};
        image.dim_x = w;
        image.dim_y = h;
        image.dim_z = 1;
        image.data_type = ASTCENC_TYPE_U8;
        image.data = slices;
        const astcenc_swizzle same{ ASTCENC_SWZ_R, ASTCENC_SWZ_G, ASTCENC_SWZ_B, ASTCENC_SWZ_A };
        const bool ok = astcenc_compress_image(ctx, &image, &same, out, size, 0) == ASTCENC_SUCCESS;
        astcenc_compress_reset(ctx);
        return ok;
    }

    static void write(const std::vector<bytes>& levels, const std::vector<std::uint64_t>& raw, unsigned w, unsigned h,
        unsigned faces, std::uint32_t format, Pack pack, bytes& out)
    {
        using namespace detail;
        static const std::uint8_t magic[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
        const bool astc = format >= 157, srgb = astc && !(format & 1), two = format == 151; // two -- блок EAC перед блоком цвета
        const unsigned block = !astc ? 4 : 4 + (format - 157) / 4;
        const size_t dfd_at = 80 + levels.size() * 24, dfd_size = two ? 60 : 44;
        static const char writer[] = "KTXwriter\0xrdb_astc"; // с завершающим нулём
        const size_t kvd_at = dfd_at + dfd_size, kv_size = sizeof(writer), kvd_size = (4 + kv_size + 3) / 4 * 4;

        out.assign(kvd_at + kvd_size, 0);
        std::memcpy(out.data(), magic, 12);
        const std::uint32_t head[] = { format, 1, w, h, 0, 0, faces, std::uint32_t(levels.size()), std::uint32_t(pack),
            std::uint32_t(dfd_at), std::uint32_t(dfd_size), std::uint32_t(kvd_at), std::uint32_t(kvd_size) };
        std::memcpy(&out[12], head, sizeof head); // дальше sgdByteOffset и sgdByteLength -- нули

        // Описатель формата: модель ASTC (162) или ETC2 (161), байт на блок точек, затем каналы.
        put32(out, dfd_at, std::uint32_t(dfd_size));
        put32(out, dfd_at + 8, 2u | std::uint32_t(dfd_size - 4) << 16);
        put32(out, dfd_at + 12, (astc ? 162u : 161u) | 1u << 8 | (srgb ? 2u : 1u) << 16);
        put32(out, dfd_at + 16, (block - 1) | (block - 1) << 8);
        put32(out, dfd_at + 20, astc || two ? 16 : 8);
        put32(out, dfd_at + 28, astc ? 127u << 16 : 63u << 16 | (two ? 15u : 2u) << 24); // 15 -- прозрачность, 2 -- цвет
        put32(out, dfd_at + 40, 0xffffffffu);
        if (two)
        {
            put32(out, dfd_at + 44, 64u | 63u << 16 | 2u << 24);
            put32(out, dfd_at + 56, 0xffffffffu);
        }

        put32(out, kvd_at, std::uint32_t(kv_size));
        std::memcpy(&out[kvd_at + 4], writer, kv_size);

        // Уровни -- от мелкого к крупному: предпросмотру хватает начала файла.
        for (size_t l = levels.size(); l-- > 0;)
        {
            if (pack == Pack::none)
                out.resize((out.size() + 15) / 16 * 16);
            put64(out, 80 + l * 24, out.size());
            put64(out, 80 + l * 24 + 8, levels[l].size());
            put64(out, 80 + l * 24 + 16, raw[l]);
            out.insert(out.end(), levels[l].begin(), levels[l].end());
        }
    }
};
} // namespace dds_to_ktx2
