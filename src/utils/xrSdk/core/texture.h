#pragma once
// Текстуры игры. Файл всегда называется .dds, внутри -- DDS (ПК) или KTX2 с ASTC/ETC2 (телефоны).
#include "common.h"

namespace xrsdk
{
enum class Pixels { rgba8, bc1, bc2, bc3, bc4, bc5 };

struct Level
{
    u32 w = 0, h = 0;
    bytes data;
};

struct Texture
{
    std::string format; // как показать человеку: «DXT5», «ASTC 6x6 (KTX2)»
    Pixels pixels = Pixels::rgba8;
    u32 w = 0, h = 0, mips = 0, faces = 1;
    bool alpha = false;
    std::vector<Level> levels; // сначала все уровни первой грани, потом второй...

    // В RGBA8; у рельефа (DXT5 bump) каналы как лежат в файле.
    bool rgba(u32 level, u32 face, bytes& out) const;
};

// keep_blocks -- DXT отдать сжатым, как есть: видеокарта читает его сама. max_size -- пропустить уровни крупнее (0 -- все).
bool load_texture(const bytes& file, Texture& out, std::string& error, bool keep_blocks = true, u32 max_size = 0);
bool texture_info(const u8* head, size_t size, Texture& out); // по первым 128 байтам, без точек

bool save_png(const fs::path& path, u32 w, u32 h, const bytes& rgba, std::string& error);
bool encode_png(u32 w, u32 h, const bytes& rgba, bytes& out);
} // namespace xrsdk
