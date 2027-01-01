#include "image.h"

#include <zlib.h>

#include <algorithm>
#include <cmath>

#ifdef XRSDK_JPEG
#include <csetjmp>
#include <cstdio>
#include <jpeglib.h>
#endif

namespace xrsdk
{
namespace
{
constexpr u32 LIMIT = 16384;

u32 be32(const u8* p) { return u32(p[0]) << 24 | u32(p[1]) << 16 | u32(p[2]) << 8 | p[3]; }

bool load_png(const bytes& f, Image& o, std::string& error)
{
    bytes packed, palette, clear;
    u32 depth = 0, type = 0;
    bool first = true;
    for (size_t at = 8; at + 12 <= f.size();)
    {
        const u32 n = be32(&f[at]);
        const u8* body = &f[at] + 8;
        if (n > f.size() - at - 12)
            break;
        const std::string_view id(reinterpret_cast<const char*>(&f[at + 4]), 4);
        if (id == "IHDR" && n >= 13)
        {
            o.w = be32(body);
            o.h = be32(body + 4);
            depth = body[8];
            type = body[9];
            if (body[12])
            {
                error = "PNG с чересстрочной развёрткой не поддерживается: сохраните без неё";
                return false;
            }
            first = false;
        }
        else if (id == "PLTE")
            palette.assign(body, body + n);
        else if (id == "tRNS")
            clear.assign(body, body + n);
        else if (id == "IDAT")
            packed.insert(packed.end(), body, body + n);
        else if (id == "IEND")
            break;
        at += size_t(n) + 12;
    }
    const u32 channels = type == 0 || type == 3 ? 1 : type == 2 ? 3 : type == 4 ? 2 : type == 6 ? 4 : 0;
    if (first || !channels || !o.w || !o.h || o.w > LIMIT || o.h > LIMIT || (depth != 8 && depth != 16 && !(channels == 1 && (depth == 1 || depth == 2 || depth == 4))))
    {
        error = "PNG повреждён или слишком большой";
        return false;
    }
    const size_t bits = size_t(channels) * depth, row = (size_t(o.w) * bits + 7) / 8, step = std::max<size_t>(bits / 8, 1);
    bytes raw((row + 1) * o.h);
    uLongf got = uLongf(raw.size());
    const int z = uncompress(raw.data(), &got, packed.data(), uLong(packed.size()));
    if ((z != Z_OK && z != Z_BUF_ERROR) || got != raw.size())
    {
        error = "PNG обрезан или повреждён";
        return false;
    }
    o.rgba.resize(size_t(o.w) * o.h * 4);
    for (u32 y = 0; y < o.h; ++y)
    {
        u8* s = &raw[(row + 1) * y] + 1;
        const u8* up = y ? s - row - 1 : nullptr;
        const u8 filter = s[-1];
        for (size_t i = 0; i < row; ++i)
        {
            const int a = i >= step ? s[i - step] : 0, b = up ? up[i] : 0, c = up && i >= step ? up[i - step] : 0;
            int add = 0;
            switch (filter)
            {
            case 1: add = a; break;
            case 2: add = b; break;
            case 3: add = (a + b) / 2; break;
            case 4:
            {
                const int p = a + b - c, pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
                add = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            default: break;
            }
            s[i] = u8(s[i] + add);
        }
        for (u32 x = 0; x < o.w; ++x)
        {
            u32 v[4]{};
            for (u32 k = 0; k < channels; ++k)
                if (depth == 8)
                    v[k] = s[size_t(x) * channels + k];
                else if (depth == 16)
                    v[k] = s[(size_t(x) * channels + k) * 2];
                else
                    v[k] = u32(s[x * depth / 8] >> (8 - depth - x * depth % 8)) & ((1u << depth) - 1);
            u8* d = &o.rgba[(size_t(y) * o.w + x) * 4];
            d[3] = 255;
            if (type == 3)
            {
                if (size_t(v[0]) * 3 + 2 < palette.size())
                    std::memcpy(d, &palette[size_t(v[0]) * 3], 3);
                if (v[0] < clear.size())
                    d[3] = clear[v[0]];
                continue;
            }
            const u32 grey = depth < 8 ? v[0] * 255 / ((1u << depth) - 1) : v[0];
            d[0] = u8(grey);
            d[1] = u8(channels >= 3 ? v[1] : grey);
            d[2] = u8(channels >= 3 ? v[2] : grey);
            if (channels == 4 || channels == 2)
                d[3] = u8(v[channels - 1]);
            else if (clear.size() >= channels * 2)
            {
                bool same = true;
                for (u32 k = 0; k < channels; ++k)
                    same = same && (depth == 16 ? clear[k * 2] : clear[k * 2 + 1]) == v[k];
                if (same)
                    d[3] = 0;
            }
        }
    }
    return true;
}

bool load_tga(const bytes& f, Image& o, std::string& error)
{
    error = "не распознан: нужны PNG, TGA или JPEG";
    if (f.size() < 18)
        return false;
    const u32 type = f[2], bits = f[16];
    o.w = f[12] | u32(f[13]) << 8;
    o.h = f[14] | u32(f[15]) << 8;
    const bool packed = type == 10 || type == 11, grey = type == 3 || type == 11;
    if (f[1] || (!packed && type != 2 && type != 3) || !o.w || !o.h || o.w > LIMIT || o.h > LIMIT || (grey ? bits != 8 : bits != 24 && bits != 32))
        return false;
    const size_t step = bits / 8, total = size_t(o.w) * o.h;
    Reader r(f);
    r.skip(18 + size_t(f[0]));
    o.rgba.resize(total * 4);
    const auto put = [&](size_t i, const u8* s)
    {
        const size_t x = i % o.w, y = i / o.w;
        u8* d = &o.rgba[((f[17] & 0x20 ? y : o.h - 1 - y) * o.w + (f[17] & 0x10 ? o.w - 1 - x : x)) * 4];
        d[0] = s[grey ? 0 : 2];
        d[1] = s[grey ? 0 : 1];
        d[2] = s[0];
        d[3] = step == 4 ? s[3] : 255;
    };
    for (size_t i = 0; i < total;)
    {
        size_t run = 1;
        bool same = false;
        if (packed)
        {
            const u8 h = r.get<u8>();
            run = (h & 127) + 1u;
            same = h & 128;
        }
        const u8* s = nullptr;
        for (size_t k = 0; k < run && i < total; ++k, ++i)
        {
            if (!k || !same)
                s = r.skip(step);
            if (!s)
            {
                error = "TGA обрезан";
                return false;
            }
            put(i, s);
        }
    }
    error.clear();
    return true;
}

#ifdef XRSDK_JPEG
struct JpegError
{
    jpeg_error_mgr base;
    std::jmp_buf back;
    char text[JMSG_LENGTH_MAX];
};
bool load_jpeg(const bytes& f, Image& o, std::string& error)
{
    jpeg_decompress_struct c{};
    JpegError e;
    bytes row;
    c.err = jpeg_std_error(&e.base);
    e.base.output_message = [](j_common_ptr) {};
    e.base.error_exit = [](j_common_ptr p)
    {
        auto* x = reinterpret_cast<JpegError*>(p->err);
        p->err->format_message(p, x->text);
        std::longjmp(x->back, 1);
    };
    if (setjmp(e.back))
    {
        error = std::string("JPEG: ") + e.text;
        jpeg_destroy_decompress(&c);
        return false;
    }
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, const_cast<u8*>(f.data()), static_cast<unsigned long>(f.size()));
    jpeg_read_header(&c, TRUE);
    c.out_color_space = JCS_RGB;
    if (c.image_width > LIMIT || c.image_height > LIMIT)
    {
        error = "JPEG слишком большой";
        jpeg_destroy_decompress(&c);
        return false;
    }
    jpeg_start_decompress(&c);
    o.w = c.output_width;
    o.h = c.output_height;
    o.rgba.resize(size_t(o.w) * o.h * 4);
    row.resize(size_t(o.w) * 3);
    while (c.output_scanline < c.output_height)
    {
        u8* d = &o.rgba[size_t(c.output_scanline) * o.w * 4];
        JSAMPROW p = row.data();
        jpeg_read_scanlines(&c, &p, 1);
        for (size_t x = 0; x < o.w; ++x)
        {
            std::memcpy(d + x * 4, &row[x * 3], 3);
            d[x * 4 + 3] = 255;
        }
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    return true;
}
#endif

Image resize(const Image& s, u32 w, u32 h)
{
    Image o;
    o.w = w;
    o.h = h;
    o.alpha = s.alpha;
    o.rgba.resize(size_t(w) * h * 4);
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
        {
            const float fx = std::max((float(x) + 0.5f) * float(s.w) / float(w) - 0.5f, 0.f), fy = std::max((float(y) + 0.5f) * float(s.h) / float(h) - 0.5f, 0.f);
            const u32 x0 = std::min(u32(fx), s.w - 1), y0 = std::min(u32(fy), s.h - 1), x1 = std::min(x0 + 1, s.w - 1), y1 = std::min(y0 + 1, s.h - 1);
            const float tx = fx - float(x0), ty = fy - float(y0);
            for (size_t k = 0; k < 4; ++k)
            {
                const auto at = [&](u32 px, u32 py) { return float(s.rgba[(size_t(py) * s.w + px) * 4 + k]); };
                o.rgba[(size_t(y) * w + x) * 4 + k] = u8((at(x0, y0) * (1 - tx) + at(x1, y0) * tx) * (1 - ty) + (at(x0, y1) * (1 - tx) + at(x1, y1) * tx) * ty + 0.5f);
            }
        }
    return o;
}

Image half(const Image& s)
{
    Image o;
    o.w = std::max(s.w / 2, 1u);
    o.h = std::max(s.h / 2, 1u);
    o.alpha = s.alpha;
    o.rgba.resize(size_t(o.w) * o.h * 4);
    for (u32 y = 0; y < o.h; ++y)
        for (u32 x = 0; x < o.w; ++x)
        {
            // Цвет взвешен прозрачностью: иначе по краям листвы вылезает цвет пустого места.
            u32 sum[4]{}, weight = 0;
            for (u32 k = 0; k < 4; ++k)
            {
                const u8* p = &s.rgba[(size_t(std::min(y * 2 + (k >> 1), s.h - 1)) * s.w + std::min(x * 2 + (k & 1), s.w - 1)) * 4];
                const u32 a = p[3] + 1u;
                for (int c = 0; c < 3; ++c)
                    sum[c] += p[c] * a;
                sum[3] += p[3];
                weight += a;
            }
            u8* d = &o.rgba[(size_t(y) * o.w + x) * 4];
            for (int c = 0; c < 3; ++c)
                d[c] = u8((sum[c] + weight / 2) / weight);
            d[3] = u8((sum[3] + 2) / 4);
        }
    return o;
}

// Цвет блока 4x4: концы -- по главной оси разброса цветов, потом одна подгонка по методу наименьших квадратов.
void color_block(const u8 (&p)[16][4], u8* out)
{
    float mean[3]{}, cov[6]{};
    for (const auto& c : p)
        for (int i = 0; i < 3; ++i)
            mean[i] += c[i] / 16.f;
    for (const auto& c : p)
    {
        const float r = c[0] - mean[0], g = c[1] - mean[1], b = c[2] - mean[2];
        cov[0] += r * r, cov[1] += r * g, cov[2] += r * b, cov[3] += g * g, cov[4] += g * b, cov[5] += b * b;
    }
    float axis[3] = { 1, 1, 1 };
    for (int k = 0; k < 6; ++k)
    {
        const float v[3] = { cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2], cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2], cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2] };
        const float l = std::max({ std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2]) });
        if (l < 1e-4f)
            break;
        for (int i = 0; i < 3; ++i)
            axis[i] = v[i] / l;
    }
    float low = 1e9f, high = -1e9f, ends[2][3];
    const float len = axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2];
    for (const auto& c : p)
    {
        const float t = ((c[0] - mean[0]) * axis[0] + (c[1] - mean[1]) * axis[1] + (c[2] - mean[2]) * axis[2]) / len;
        low = std::min(low, t);
        high = std::max(high, t);
    }
    for (int i = 0; i < 3; ++i)
    {
        ends[0][i] = mean[i] + axis[i] * high;
        ends[1][i] = mean[i] + axis[i] * low;
    }
    u32 best = ~0u;
    for (int pass = 0; pass < 2; ++pass)
    {
        u16 c[2];
        int pal[4][3];
        for (int e = 0; e < 2; ++e)
        {
            const auto q = [&](int i, float top) { return u16(std::clamp(ends[e][i] * top / 255.f + 0.5f, 0.f, top)); };
            c[e] = u16(q(0, 31) << 11 | q(1, 63) << 5 | q(2, 31));
        }
        if (c[0] < c[1])
            std::swap(c[0], c[1]);
        for (int e = 0; e < 2; ++e)
        {
            const int r = c[e] >> 11, g = c[e] >> 5 & 63, b = c[e] & 31;
            pal[e][0] = r << 3 | r >> 2, pal[e][1] = g << 2 | g >> 4, pal[e][2] = b << 3 | b >> 2;
        }
        for (int i = 0; i < 3; ++i)
        {
            pal[2][i] = (2 * pal[0][i] + pal[1][i]) / 3;
            pal[3][i] = (pal[0][i] + 2 * pal[1][i]) / 3;
        }
        u32 index = 0, error = 0;
        float aa = 0, ab = 0, bb = 0, ax[3]{}, bx[3]{};
        for (int k = 0; k < 16; ++k)
        {
            u32 near = ~0u;
            u32 pick = 0;
            for (u32 j = 0; j < (c[0] == c[1] ? 1u : 4u); ++j)
            {
                const int r = p[k][0] - pal[j][0], g = p[k][1] - pal[j][1], b = p[k][2] - pal[j][2];
                if (const u32 d = u32(r * r + g * g + b * b); d < near)
                    near = d, pick = j;
            }
            index |= pick << (k * 2);
            error += near;
            static const float weight[4] = { 1, 0, 2 / 3.f, 1 / 3.f };
            const float a = weight[pick], b = 1 - a;
            aa += a * a, ab += a * b, bb += b * b;
            for (int i = 0; i < 3; ++i)
                ax[i] += a * p[k][i], bx[i] += b * p[k][i];
        }
        if (error < best)
        {
            best = error;
            std::memcpy(out, c, 4);
            std::memcpy(out + 4, &index, 4);
        }
        const float det = aa * bb - ab * ab;
        if (std::fabs(det) < 1e-4f)
            break;
        for (int i = 0; i < 3; ++i)
        {
            ends[0][i] = (ax[i] * bb - bx[i] * ab) / det;
            ends[1][i] = (bx[i] * aa - ax[i] * ab) / det;
        }
    }
}

void alpha_block(const u8 (&p)[16][4], u8* out)
{
    int a = 0, b = 255;
    for (const auto& c : p)
        a = std::max<int>(a, c[3]), b = std::min<int>(b, c[3]);
    int pal[8] = { a, b };
    for (int i = 1; i < 7; ++i)
        pal[i + 1] = ((7 - i) * a + i * b) / 7;
    u64 index = 0;
    for (int k = 0; k < 16; ++k)
    {
        int near = 999, pick = 0;
        for (int j = 0; j < (a == b ? 1 : 8); ++j)
            if (const int d = std::abs(p[k][3] - pal[j]); d < near)
                near = d, pick = j;
        index |= u64(pick) << (k * 3);
    }
    out[0] = u8(a);
    out[1] = u8(b);
    std::memcpy(out + 2, &index, 6);
}
} // namespace

bool load_image(const bytes& f, Image& o, std::string& error)
{
    o = {};
    error.clear();
    static const u8 png[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    bool ok;
    if (f.size() > 8 && !std::memcmp(f.data(), png, 8))
        ok = load_png(f, o, error);
    else if (f.size() > 3 && f[0] == 0xFF && f[1] == 0xD8)
#ifdef XRSDK_JPEG
        ok = load_jpeg(f, o, error);
#else
        ok = false, error = "JPEG в этой сборке не поддерживается: сохраните в PNG";
#endif
    else
        ok = load_tga(f, o, error);
    if (ok)
        for (size_t i = 3; i < o.rgba.size() && !o.alpha; i += 4)
            o.alpha = o.rgba[i] < 250;
    return ok;
}

bytes make_dds(Image image, u32 max_size)
{
    while (std::max(image.w, image.h) > max_size)
        image = half(image);
    if (image.w % 4 || image.h % 4)
        image = resize(image, std::max((image.w + 2) / 4 * 4, 4u), std::max((image.h + 2) / 4 * 4, 4u));
    u32 mips = 1;
    while ((image.w | image.h) >> mips)
        ++mips;
    const size_t block = image.alpha ? 16 : 8;
    bytes out(128);
    const auto put = [&](size_t at, u32 v) { std::memcpy(&out[at], &v, 4); };
    std::memcpy(out.data(), "DDS ", 4);
    put(4, 124);
    put(8, 0xA1007); // размеры, вид, уровни, длина
    put(12, image.h);
    put(16, image.w);
    put(20, u32(size_t(image.w / 4) * (image.h / 4) * block));
    put(28, mips);
    put(76, 32);
    put(80, 4);
    std::memcpy(&out[84], image.alpha ? "DXT5" : "DXT1", 4);
    put(108, 0x401008);
    for (u32 m = 0; m < mips; ++m)
    {
        if (m)
            image = half(image);
        for (u32 y = 0; y < image.h; y += 4)
            for (u32 x = 0; x < image.w; x += 4)
            {
                u8 p[16][4];
                for (u32 k = 0; k < 16; ++k)
                    std::memcpy(p[k], &image.rgba[(size_t(std::min(y + k / 4, image.h - 1)) * image.w + std::min(x + k % 4, image.w - 1)) * 4], 4);
                const size_t at = out.size();
                out.resize(at + block);
                if (image.alpha)
                    alpha_block(p, &out[at]);
                color_block(p, &out[at + block - 8]);
            }
    }
    return out;
}
} // namespace xrsdk
