#pragma once
// Чтение контейнера KTX2 (Khronos). От движка и Vulkan не зависит: на входе память, на выходе описание и байты уровней в том
// виде, в каком они уходят в видеопамять. Номер формата -- VkFormat, как в самом файле.
//   * блочные форматы ASTC LDR, ETC2/EAC и BC1..BC7, несжатые R8, RG8, RGBA8, BGRA8;
//   * 2D и кубмапы, без массивов и объёмных; сжатие уровней -- нет или zlib;
//   * Basis Universal и zstd не поддерживаются: open вернёт причину, вызывающий берёт запасной путь.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ktx2
{
struct level
{
    const std::uint8_t* data{}; // внутри исходной памяти
    size_t packed{}; // байт в файле
    size_t face{}; // байт одной грани после распаковки
};

struct image
{
    std::uint32_t format{}; // VkFormat
    std::uint32_t width{}, height{}, faces{};
    bool zlib{};
    std::vector<level> levels; // 0 -- самый крупный
};

bool is_ktx2(const void* data, size_t size);

// nullptr -- разобрано, иначе причина отказа. Все смещения и размеры проверены: файл может быть обрезан или испорчен.
const char* open(const void* data, size_t size, image& out);

// Все грани уровня подряд; dst не меньше face * faces. false -- данные повреждены.
bool unpack(const image& img, size_t index, std::uint8_t* dst);
} // namespace ktx2
