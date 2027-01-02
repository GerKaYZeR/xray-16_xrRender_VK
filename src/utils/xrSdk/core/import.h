#pragma once
// Свои файлы -- в вид, который понимает движок: картинки в DDS, модели в OGF, звук в OGG, видео в MP4 и OGM.
#include "image.h"
#include "media.h"
#include "model.h"

namespace xrsdk
{
struct ImportOptions
{
    std::string folder;             // подпапка внутри meshes и textures; пусто -- прямо в них
    float scale = 1;
    bool physics = true;            // предмет с одной костью: в игре его можно уронить и толкнуть
    float mass = 10;
    std::string material = "objects\\large_furniture"; // из чего сделан: звук и след от пули
    SoundOptions sound;
    const std::atomic<bool>* cancel = nullptr;
};

// Имя файла в игре -- латиницей: «Ящик №1» -> «yaschik_1».
std::string asset_name(std::string_view name);
bool can_import(std::string_view file_name);

// made -- пути от gamedata. Сам исходник не меняется и не копируется.
bool import_file(const fs::path& source, const fs::path& gamedata, const ImportOptions& options, std::vector<std::string>& made, std::string& error);

// Картинки, которые лежат внутри модели или рядом с ней; имя совпадает с Material::texture.
struct NamedImage
{
    std::string name;
    bytes file;
};
bool load_obj(const fs::path& path, Model& out, std::vector<NamedImage>& images, std::string& error);
bool load_gltf(const fs::path& path, Model& out, std::vector<NamedImage>& images, std::string& error); // .glb и .gltf
bool save_ogf(const fs::path& path, const Model& m, const ImportOptions& options, std::string& error);
} // namespace xrsdk
