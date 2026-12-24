#pragma once

namespace xray::render::RENDER_NAMESPACE
{
// Формат цели рендера по формату D3D, которым его задаёт R2. Если нужного формата
// нет на этом чипе, берётся ближайший с той же точностью.
VkFormat vk_format_from_d3d(D3DFORMAT format);

bool vk_format_has_depth(VkFormat format);
bool vk_format_has_stencil(VkFormat format);
bool vk_format_supports(VkFormat format, VkFormatFeatureFlags features);

struct vk_texture_format
{
    VkFormat format{ VK_FORMAT_UNDEFINED };
    VkComponentMapping mapping{};
    // 24 бита на пиксель: таких форматов у чипа нет, при загрузке -- в 32 бита.
    bool expandRGB{};
    // Сжатый BC, а чип его не читает (Mali и др.) или опыт vk_bc_decode: текстуру
    // распаковываем на процессоре, format -- уже несжатый. 0 -- нет; иначе вид BC1..BC5.
    u8 bcDecode{};
    // Упакованный 16-битный формат (R5G6B5, RGBA4, RGB5A1...), которого нет у чипа: распаковка на процессоре в
    // RGBA8. Значение -- VkFormat исходника; 0 -- нет. Без этого текстура становилась белой заглушкой 1x1:
    // fxx_noise2 (B5G6R5) у Honor 70 / Poco F5 -- белый шум постэффекта взрыва (24.10).
    u32 unpack16{};
};

// Распаковка одного уровня 16-битной текстуры (vk_texture_format::unpack16) в RGBA8.
void vk_unpack16_level(u32 vkFormat, size_t pixels, const void* src, u8* dst);

// Формат текстуры DDS (gli::format). false -- у Vulkan на этом чипе такого нет.
// forceDecode -- распаковать BC на процессоре, даже если чип их читает (опыт).
bool vk_format_from_gli(int gliFormat, vk_texture_format& out, bool forceDecode = false);

// Распаковка одного уровня BC1..BC5 (kind 1..5) в RGBA8 (1-3), R8 (4) или RG8 (5):
// dst -- w*h*vk_bc_decoded_bpp(kind) байт, строки подряд.
u32 vk_bc_decoded_bpp(u8 kind);
void vk_bc_decode_level(u8 kind, u32 w, u32 h, const void* src, size_t srcSize, u8* dst);
} // namespace xray::render::RENDER_NAMESPACE
