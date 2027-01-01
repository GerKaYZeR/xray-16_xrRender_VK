#pragma once
// Свои картинки: PNG, TGA, JPEG -> точки, и точки -> DDS с уровнями, как ждёт движок.
#include "common.h"

namespace xrsdk
{
struct Image
{
    u32 w = 0, h = 0;
    bytes rgba;
    bool alpha = false; // есть хоть одна непрозрачная не до конца точка
};

bool load_image(const bytes& file, Image& out, std::string& error); // вид -- по содержимому, не по имени
bytes make_dds(Image image, u32 max_size = 4096); // DXT1, с прозрачностью -- DXT5; стороны доводятся до кратных четырём
} // namespace xrsdk
