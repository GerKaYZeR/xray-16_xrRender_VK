#include "Ktx2.h"

#include <algorithm>
#include <cstring>

#include <zlib.h>

namespace ktx2
{
namespace
{
constexpr std::uint8_t magic[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
constexpr size_t header_size = 80, index_step = 24;
constexpr std::uint32_t max_side = 16384;

std::uint32_t get32(const std::uint8_t* p)
{
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::uint64_t get64(const std::uint8_t* p)
{
    std::uint64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

struct block
{
    std::uint32_t w, h, bytes;
};

// Размер блока по номеру VkFormat; bytes 0 -- формат не поддержан.
block block_of(std::uint32_t format)
{
    static constexpr std::uint8_t astc[14][2] = { { 4, 4 }, { 5, 4 }, { 5, 5 }, { 6, 5 }, { 6, 6 }, { 8, 5 }, { 8, 6 }, { 8, 8 },
        { 10, 5 }, { 10, 6 }, { 10, 8 }, { 10, 10 }, { 12, 10 }, { 12, 12 } };
    if (format >= 157 && format <= 184) // ASTC_4x4_UNORM .. ASTC_12x12_SRGB
        return { astc[(format - 157) / 2][0], astc[(format - 157) / 2][1], 16 };
    if (format >= 147 && format <= 156) // ETC2_R8G8B8 .. ETC2_R8G8B8A8, EAC_R11, EAC_R11G11
        return { 4, 4, format == 151 || format == 152 || format >= 155 ? 16u : 8u };
    if (format >= 131 && format <= 146) // BC1_RGB_UNORM .. BC7_SRGB
        return { 4, 4, format <= 134 || format == 139 || format == 140 ? 8u : 16u };
    switch (format)
    {
    case 9: return { 1, 1, 1 }; // R8_UNORM
    case 16: return { 1, 1, 2 }; // R8G8_UNORM
    case 37: // R8G8B8A8_UNORM
    case 43: // R8G8B8A8_SRGB
    case 44: // B8G8R8A8_UNORM
    case 50: return { 1, 1, 4 }; // B8G8R8A8_SRGB
    default: return { 1, 1, 0 };
    }
}
} // namespace

bool is_ktx2(const void* data, size_t size)
{
    return data && size >= header_size && std::memcmp(data, magic, sizeof magic) == 0;
}

const char* open(const void* data, size_t size, image& out)
{
    out = {};
    if (!is_ktx2(data, size))
        return "не KTX2";
    const auto* p = static_cast<const std::uint8_t*>(data);
    const std::uint32_t format = get32(p + 12), depth = get32(p + 28), layers = get32(p + 32), scheme = get32(p + 44);
    const std::uint32_t count = std::max(get32(p + 40), 1u); // 0 -- «уровни построить при загрузке»: берём один
    out.width = get32(p + 20);
    out.height = get32(p + 24);
    out.faces = get32(p + 36);
    out.format = format;
    out.zlib = scheme == 3;

    if (scheme != 0 && scheme != 3)
        return scheme == 1 ? "Basis Universal не поддерживается" : scheme == 2 ? "zstd не поддерживается" : "неизвестное сжатие уровней";
    const block b = block_of(format);
    if (!b.bytes)
        return "формат точек не поддерживается";
    if (!out.width || !out.height || out.width > max_side || out.height > max_side)
        return "неверный размер";
    if (depth || layers > 1)
        return "объёмные текстуры и массивы не поддерживаются";
    if (out.faces != 1 && !(out.faces == 6 && out.width == out.height))
        return "неверное число граней";
    std::uint32_t full = 1;
    while (std::max(out.width, out.height) >> full)
        ++full;
    if (count > full || size < header_size + size_t(count) * index_step)
        return "неверное число уровней";

    out.levels.resize(count);
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const std::uint8_t* e = p + header_size + size_t(i) * index_step;
        const std::uint64_t at = get64(e), packed = get64(e + 8), raw = get64(e + 16);
        if (at > size || packed > size - at || !packed)
            return "уровень за концом файла";
        const std::uint32_t w = std::max(out.width >> i, 1u), h = std::max(out.height >> i, 1u);
        level& l = out.levels[i];
        l.data = p + at;
        l.packed = size_t(packed);
        l.face = size_t((w + b.w - 1) / b.w) * ((h + b.h - 1) / b.h) * b.bytes;
        const std::uint64_t need = std::uint64_t(l.face) * out.faces;
        if (raw != need || (!out.zlib && packed != need))
            return "размер уровня не сходится с форматом";
    }
    return nullptr;
}

bool unpack(const image& img, size_t index, std::uint8_t* dst)
{
    const level& l = img.levels[index];
    const size_t need = l.face * img.faces;
    if (!img.zlib)
    {
        std::memcpy(dst, l.data, need);
        return true;
    }
    uLongf got = uLongf(need);
    return uncompress(dst, &got, l.data, uLong(l.packed)) == Z_OK && got == need;
}
} // namespace ktx2
