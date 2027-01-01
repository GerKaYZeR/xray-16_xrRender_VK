#include "stdafx.h"
#include "vkTextureUtils.h"
#include "xrCore/Threading/ParallelFor.hpp"
#include "xrCore/Threading/TaskManager.hpp"

#include <gli/format.hpp>

#include <mutex>

namespace xray::render::RENDER_NAMESPACE
{
extern thread_local bool g_vk_tex_prepare_worker;
bool vk_format_supports(VkFormat format, VkFormatFeatureFlags features)
{
    if (!HW.gpu || format == VK_FORMAT_UNDEFINED)
        return false;

    static std::mutex lock;
    static xr_map<VkFormat, VkFormatFeatureFlags> cache;

    std::scoped_lock guard(lock);
    auto it = cache.find(format);
    if (it == cache.end())
    {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(HW.gpu, format, &properties);
        it = cache.emplace(format, properties.optimalTilingFeatures).first;
    }
    return (it->second & features) == features;
}

bool vk_format_has_depth(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

bool vk_format_has_stencil(VkFormat format)
{
    switch (format)
    {
    case VK_FORMAT_S8_UINT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

VkFormat vk_format_from_d3d(D3DFORMAT format)
{
    constexpr VkFormatFeatureFlags color = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT;
    const auto pick = [](VkFormat wanted, VkFormat fallback)
    {
        return vk_format_supports(wanted, color) ? wanted : fallback;
    };

    switch (format)
    {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
    case D3DFMT_A8B8G8R8:
    case D3DFMT_Q8W8V8U8:
    case D3DFMT_R5G6B5: // как у GL-рендера: цветовая поверхность теневой карты, содержимое не нужно
        return VK_FORMAT_R8G8B8A8_UNORM;

    case D3DFMT_L8: return VK_FORMAT_R8_UNORM;
    case D3DFMT_V8U8: return VK_FORMAT_R8G8_UNORM;

    case D3DFMT_G16R16:
    case D3DFMT_V16U16:
        return pick(VK_FORMAT_R16G16_UNORM, VK_FORMAT_R16G16_SFLOAT);
    case D3DFMT_A16B16G16R16:
        return pick(VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT);

    case D3DFMT_R16F: return VK_FORMAT_R16_SFLOAT;
    case D3DFMT_R32F: return VK_FORMAT_R32_SFLOAT;
    case D3DFMT_G16R16F: return VK_FORMAT_R16G16_SFLOAT;
    case D3DFMT_A16B16G16R16F: return VK_FORMAT_R16G16B16A16_SFLOAT;
    case D3DFMT_A32B32G32R32F: return VK_FORMAT_R32G32B32A32_SFLOAT;

    case D3DFMT_D16:
        // Карты теней R1P: вдвое меньше памяти и чтений. Годится, где чип сглаживает край тени и у этого формата.
        if (vk_format_supports(VK_FORMAT_D16_UNORM, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
            return VK_FORMAT_D16_UNORM;
        [[fallthrough]];
    case D3DFMT_D24S8:
    case D3DFMT_D24X8:
        return vk_format_supports(VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)
            ? VK_FORMAT_D24_UNORM_S8_UINT : VK_FORMAT_D32_SFLOAT_S8_UINT;
    case D3DFMT_D32F_LOCKABLE:
        return VK_FORMAT_D32_SFLOAT;

    default:
    {
        static std::mutex lock;
        static xr_vector<u32> reported;
        std::scoped_lock guard(lock);
        if (std::find(reported.begin(), reported.end(), u32(format)) == reported.end())
        {
            reported.push_back(u32(format));
            Msg("! Vulkan: D3D format 0x%x has no Vulkan counterpart, using RGBA8", u32(format));
        }
        return VK_FORMAT_R8G8B8A8_UNORM;
    }
    }
}


// ---------------------------------------------------------------------------
// BC1..BC5 на процессоре: запасной путь для видеочипов, которые сжатые BC не
// читают (Mali, часть PowerVR). Игра хранит почти все текстуры в BC (DXT1/3/5,
// ATI1/2), без них на таких чипах всё белое. Результат -- RGBA8/R8/RG8; сжатие
// теряется, и памяти уходит в 4-8 раз больше, зато картинка та же.
namespace
{
inline u32 expand565(u32 c, u8 out[3])
{
    const u32 r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = u8((r << 3) | (r >> 2));
    out[1] = u8((g << 2) | (g >> 4));
    out[2] = u8((b << 3) | (b >> 2));
    return 0;
}

// Цветовой блок BC1 (8 байт): 16 пикселей RGBA. four -- четыре цвета всегда (BC2/BC3).
void bc1_color_block(const u8* b, bool four, u8 out[16][4])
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
        memcpy(out[i], pal[(bits >> (2 * i)) & 3], 4);
}

// Блок одного канала BC4/BC3-альфа (8 байт): 16 значений.
void bc4_block(const u8* b, u8 out[16])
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
} // namespace

void vk_unpack16_level(u32 vkFormat, size_t pixels, const void* src, u8* dst)
{
    // Поля по Vulkan: первый компонент в имени формата -- старшие биты.
    const auto bits = [](u32 v, u32 shift, u32 width) -> u8
    {
        const u32 x = (v >> shift) & ((1u << width) - 1);
        return u8((x * 255 + ((1u << width) - 1) / 2) / ((1u << width) - 1));
    };
    const u16* in = static_cast<const u16*>(src);
    for (size_t i = 0; i < pixels; ++i, dst += 4)
    {
        const u32 v = in[i];
        u8 r = 0, g = 0, b = 0, a = 255;
        switch (VkFormat(vkFormat))
        {
        case VK_FORMAT_R5G6B5_UNORM_PACK16: r = bits(v, 11, 5); g = bits(v, 5, 6); b = bits(v, 0, 5); break;
        case VK_FORMAT_B5G6R5_UNORM_PACK16: b = bits(v, 11, 5); g = bits(v, 5, 6); r = bits(v, 0, 5); break;
        case VK_FORMAT_R4G4B4A4_UNORM_PACK16: r = bits(v, 12, 4); g = bits(v, 8, 4); b = bits(v, 4, 4); a = bits(v, 0, 4); break;
        case VK_FORMAT_B4G4R4A4_UNORM_PACK16: b = bits(v, 12, 4); g = bits(v, 8, 4); r = bits(v, 4, 4); a = bits(v, 0, 4); break;
        case VK_FORMAT_R5G5B5A1_UNORM_PACK16: r = bits(v, 11, 5); g = bits(v, 6, 5); b = bits(v, 1, 5); a = bits(v, 0, 1); break;
        case VK_FORMAT_B5G5R5A1_UNORM_PACK16: b = bits(v, 11, 5); g = bits(v, 6, 5); r = bits(v, 1, 5); a = bits(v, 0, 1); break;
        case VK_FORMAT_A1R5G5B5_UNORM_PACK16: a = bits(v, 15, 1); r = bits(v, 10, 5); g = bits(v, 5, 5); b = bits(v, 0, 5); break;
        default: break;
        }
        dst[0] = r;
        dst[1] = g;
        dst[2] = b;
        dst[3] = a;
    }
}

u32 vk_bc_decoded_bpp(u8 kind)
{
    return kind == 4 ? 1 : kind == 5 ? 2 : 4;
}

void vk_bc_decode_level(u8 kind, u32 w, u32 h, const void* src, size_t srcSize, u8* dst)
{
    const u32 bpp = vk_bc_decoded_bpp(kind);
    const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
    const u32 blockBytes = (kind == 1 || kind == 4 || kind == 6) ? 8 : 16;
    const u8* in = static_cast<const u8*>(src);
    const auto decode_rows = [&](u32 by0, u32 by1)
    {
    for (u32 by = by0; by < by1; ++by)
    {
        for (u32 bx = 0; bx < bw; ++bx)
        {
            const size_t offset = (size_t(by) * bw + bx) * blockBytes;
            u8 px[16][4] = {};
            u8 ch[16] = {}, ch2[16] = {};
            if (offset + blockBytes <= srcSize)
            {
                const u8* b = in + offset;
                switch (kind)
                {
                case 1: bc1_color_block(b, false, px); break;
                case 6:
                    bc1_color_block(b, false, px);
                    for (int i = 0; i < 16; ++i)
                        px[i][3] = 255;
                    break;
                case 2:
                {
                    bc1_color_block(b + 8, true, px);
                    for (int i = 0; i < 16; ++i)
                    {
                        const u32 a = (b[i / 2] >> (4 * (i & 1))) & 15;
                        px[i][3] = u8(a * 17);
                    }
                }
                break;
                case 3:
                {
                    bc1_color_block(b + 8, true, px);
                    u8 a[16];
                    bc4_block(b, a);
                    for (int i = 0; i < 16; ++i)
                        px[i][3] = a[i];
                }
                break;
                case 4: bc4_block(b, ch); break;
                case 5:
                    bc4_block(b, ch);
                    bc4_block(b + 8, ch2);
                    break;
                default: break;
                }
            }
            for (u32 y = 0; y < 4 && by * 4 + y < h; ++y)
            {
                for (u32 x = 0; x < 4 && bx * 4 + x < w; ++x)
                {
                    u8* d = dst + (size_t(by * 4 + y) * w + (bx * 4 + x)) * bpp;
                    const int i = int(y * 4 + x);
                    if (kind <= 3 || kind == 6)
                        memcpy(d, px[i], 4);
                    else if (kind == 4)
                        d[0] = ch[i];
                    else
                    {
                        d[0] = ch[i];
                        d[1] = ch2[i];
                    }
                }
            }
        }
    }
    };
#if defined(XR_PLATFORM_ANDROID)
    // На Mali (без BC) текстура распаковывается в момент первого показа -- взрыв гранаты в Лиманске подгружал
    // 46 текстур за кадр и давал рывок под 100 мс (pova 6, 22.10). Строки блоков независимы: крупные уровни
    // распаковываются на всех ядрах, результат тот же до бита.
    if (bh >= 64 && TaskScheduler && !g_vk_tex_prepare_worker)
    {
        xr_parallel_for(TaskRange<u32>(0, bh, 16), [&](const TaskRange<u32>& range)
        {
            decode_rows(range.begin(), range.end());
        });
        return;
    }
#endif
    decode_rows(0, bh);
}

bool vk_format_from_gli(int gliFormat, vk_texture_format& out, bool forceDecode)
{
    constexpr VkComponentSwizzle R = VK_COMPONENT_SWIZZLE_R;
    constexpr VkComponentSwizzle G = VK_COMPONENT_SWIZZLE_G;

    out = vk_texture_format{};
    switch (gli::format(gliFormat))
    {
    // Сжатые BC -- основная часть текстур игры; чип их читает сам, а если не читает
    // (или просят опыт), -- распаковка на процессоре в несжатый формат.
    case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8:
    case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8:
    case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8:
    case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8:
    case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16:
    case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16:
    case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16:
    case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16:
    case gli::FORMAT_R_ATI1N_UNORM_BLOCK8:
    case gli::FORMAT_RG_ATI2N_UNORM_BLOCK16:
        if (HW.hasTextureBC && !forceDecode)
        {
            switch (gli::format(gliFormat))
            {
            case gli::FORMAT_RGB_DXT1_UNORM_BLOCK8: out.format = VK_FORMAT_BC1_RGB_UNORM_BLOCK; break;
            case gli::FORMAT_RGB_DXT1_SRGB_BLOCK8: out.format = VK_FORMAT_BC1_RGB_SRGB_BLOCK; break;
            case gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8: out.format = VK_FORMAT_BC1_RGBA_UNORM_BLOCK; break;
            case gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8: out.format = VK_FORMAT_BC1_RGBA_SRGB_BLOCK; break;
            case gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16: out.format = VK_FORMAT_BC2_UNORM_BLOCK; break;
            case gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16: out.format = VK_FORMAT_BC2_SRGB_BLOCK; break;
            case gli::FORMAT_RGBA_DXT5_UNORM_BLOCK16: out.format = VK_FORMAT_BC3_UNORM_BLOCK; break;
            case gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16: out.format = VK_FORMAT_BC3_SRGB_BLOCK; break;
            case gli::FORMAT_R_ATI1N_UNORM_BLOCK8: out.format = VK_FORMAT_BC4_UNORM_BLOCK; break;
            default: out.format = VK_FORMAT_BC5_UNORM_BLOCK; break;
            }
        }
        else
        {
            const gli::format f = gli::format(gliFormat);
            const bool srgb = f == gli::FORMAT_RGB_DXT1_SRGB_BLOCK8 || f == gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8 ||
                f == gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16 || f == gli::FORMAT_RGBA_DXT5_SRGB_BLOCK16;
            if (f == gli::FORMAT_R_ATI1N_UNORM_BLOCK8)
            {
                out.bcDecode = 4;
                out.format = VK_FORMAT_R8_UNORM;
            }
            else if (f == gli::FORMAT_RG_ATI2N_UNORM_BLOCK16)
            {
                out.bcDecode = 5;
                out.format = VK_FORMAT_R8G8_UNORM;
            }
            else
            {
                // DXT1 без альфы (RGB) -- свой вид 6: в трёхцветном блоке (c0 <= c1) четвёртый цвет чёрный, но с альфой
                // 255, как у аппаратного BC1_RGB. Раньше альфа там была 0, и на Mali (BC распаковываются здесь)
                // динамическое освещение читало нулевую альфу -- пересвет мира, оружия и света фонаря (21.10).
                out.bcDecode = (f == gli::FORMAT_RGB_DXT1_UNORM_BLOCK8 || f == gli::FORMAT_RGB_DXT1_SRGB_BLOCK8) ? 6
                    : (f == gli::FORMAT_RGBA_DXT1_UNORM_BLOCK8 || f == gli::FORMAT_RGBA_DXT1_SRGB_BLOCK8)        ? 1
                    : (f == gli::FORMAT_RGBA_DXT3_UNORM_BLOCK16 || f == gli::FORMAT_RGBA_DXT3_SRGB_BLOCK16)      ? 2
                                                                                                                 : 3;
                out.format = srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
            }
        }
        break;

    // 8 бит на канал.
    case gli::FORMAT_RGBA8_UNORM_PACK8: out.format = VK_FORMAT_R8G8B8A8_UNORM; break;
    case gli::FORMAT_RGBA8_SRGB_PACK8: out.format = VK_FORMAT_R8G8B8A8_SRGB; break;
    case gli::FORMAT_BGRA8_UNORM_PACK8: out.format = VK_FORMAT_B8G8R8A8_UNORM; break;
    case gli::FORMAT_BGRA8_SRGB_PACK8: out.format = VK_FORMAT_B8G8R8A8_SRGB; break;
    case gli::FORMAT_RGBA8_UNORM_PACK32: out.format = VK_FORMAT_R8G8B8A8_UNORM; break;
    case gli::FORMAT_BGR8_UNORM_PACK32: // X8R8G8B8: четвёртый байт -- не альфа
        out.format = VK_FORMAT_B8G8R8A8_UNORM;
        out.mapping.a = VK_COMPONENT_SWIZZLE_ONE;
        break;
    case gli::FORMAT_RGB8_UNORM_PACK8:
        out.format = VK_FORMAT_R8G8B8A8_UNORM;
        out.expandRGB = true;
        break;
    case gli::FORMAT_BGR8_UNORM_PACK8:
        out.format = VK_FORMAT_B8G8R8A8_UNORM;
        out.expandRGB = true;
        break;

    // Одноканальные. Как у GL-рендера: у форматов, которые GL выгружал как RED,
    // перестановка каналов не применялась (шрифты в оттенках серого читают .r),
    // и здесь её тоже нет.
    case gli::FORMAT_R8_UNORM_PACK8:
    case gli::FORMAT_L8_UNORM_PACK8:
    case gli::FORMAT_A8_UNORM_PACK8:
        out.format = VK_FORMAT_R8_UNORM;
        break;
    case gli::FORMAT_RG8_UNORM_PACK8: out.format = VK_FORMAT_R8G8_UNORM; break;
    case gli::FORMAT_LA8_UNORM_PACK8:
        out.format = VK_FORMAT_R8G8_UNORM;
        out.mapping = { R, R, R, G };
        break;

    case gli::FORMAT_R16_UNORM_PACK16:
    case gli::FORMAT_L16_UNORM_PACK16:
    case gli::FORMAT_A16_UNORM_PACK16:
        out.format = VK_FORMAT_R16_UNORM;
        break;
    case gli::FORMAT_RG16_UNORM_PACK16: out.format = VK_FORMAT_R16G16_UNORM; break;
    case gli::FORMAT_LA16_UNORM_PACK16:
        out.format = VK_FORMAT_R16G16_UNORM;
        out.mapping = { R, R, R, G };
        break;
    case gli::FORMAT_RGBA16_UNORM_PACK16: out.format = VK_FORMAT_R16G16B16A16_UNORM; break;

    // С плавающей точкой.
    case gli::FORMAT_R16_SFLOAT_PACK16: out.format = VK_FORMAT_R16_SFLOAT; break;
    case gli::FORMAT_RG16_SFLOAT_PACK16: out.format = VK_FORMAT_R16G16_SFLOAT; break;
    case gli::FORMAT_RGBA16_SFLOAT_PACK16: out.format = VK_FORMAT_R16G16B16A16_SFLOAT; break;
    case gli::FORMAT_R32_SFLOAT_PACK32: out.format = VK_FORMAT_R32_SFLOAT; break;
    case gli::FORMAT_RG32_SFLOAT_PACK32: out.format = VK_FORMAT_R32G32_SFLOAT; break;
    case gli::FORMAT_RGBA32_SFLOAT_PACK32: out.format = VK_FORMAT_R32G32B32A32_SFLOAT; break;
    case gli::FORMAT_RG11B10_UFLOAT_PACK32: out.format = VK_FORMAT_B10G11R11_UFLOAT_PACK32; break;

    // Упакованные.
    case gli::FORMAT_RGB10A2_UNORM_PACK32: out.format = VK_FORMAT_A2B10G10R10_UNORM_PACK32; break;
    case gli::FORMAT_BGR10A2_UNORM_PACK32: out.format = VK_FORMAT_A2R10G10B10_UNORM_PACK32; break;
    case gli::FORMAT_R5G6B5_UNORM_PACK16: out.format = VK_FORMAT_R5G6B5_UNORM_PACK16; break;
    case gli::FORMAT_B5G6R5_UNORM_PACK16: out.format = VK_FORMAT_B5G6R5_UNORM_PACK16; break;
    case gli::FORMAT_RGBA4_UNORM_PACK16: out.format = VK_FORMAT_R4G4B4A4_UNORM_PACK16; break;
    case gli::FORMAT_BGRA4_UNORM_PACK16: out.format = VK_FORMAT_B4G4R4A4_UNORM_PACK16; break;
    case gli::FORMAT_RGB5A1_UNORM_PACK16: out.format = VK_FORMAT_R5G5B5A1_UNORM_PACK16; break;
    case gli::FORMAT_BGR5A1_UNORM_PACK16: out.format = VK_FORMAT_B5G5R5A1_UNORM_PACK16; break;
    case gli::FORMAT_A1RGB5_UNORM_PACK16: out.format = VK_FORMAT_A1R5G5B5_UNORM_PACK16; break;

        // Текстуры, заранее переложенные в ASTC при сборке архивов (xrdb_astc, 5.11): файл .dds содержит KTX с блоками 4x4.
    case gli::FORMAT_RGBA_ASTC_4X4_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_4x4_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_4X4_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_4x4_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_5X4_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_5x4_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_5X4_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_5x4_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_5X5_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_5x5_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_5X5_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_5x5_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_6X5_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_6x5_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_6X5_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_6x5_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_6X6_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_6x6_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_6X6_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_6x6_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X5_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_8x5_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X5_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_8x5_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X6_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_8x6_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X6_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_8x6_SRGB_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X8_UNORM_BLOCK16:  out.format = VK_FORMAT_ASTC_8x8_UNORM_BLOCK; break;
    case gli::FORMAT_RGBA_ASTC_8X8_SRGB_BLOCK16:   out.format = VK_FORMAT_ASTC_8x8_SRGB_BLOCK; break;


    default:
        return false;
    }

    switch (out.format)
    {
    case VK_FORMAT_R5G6B5_UNORM_PACK16:
    case VK_FORMAT_B5G6R5_UNORM_PACK16:
    case VK_FORMAT_R4G4B4A4_UNORM_PACK16:
    case VK_FORMAT_B4G4R4A4_UNORM_PACK16:
    case VK_FORMAT_R5G5B5A1_UNORM_PACK16:
    case VK_FORMAT_B5G5R5A1_UNORM_PACK16:
    case VK_FORMAT_A1R5G5B5_UNORM_PACK16:
        if (forceDecode || !vk_format_supports(out.format, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT))
        {
            out.unpack16 = u32(out.format);
            out.format = VK_FORMAT_R8G8B8A8_UNORM;
        }
        break;
    default: break;
    }

    return vk_format_supports(out.format, VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT);
}
} // namespace xray::render::RENDER_NAMESPACE
