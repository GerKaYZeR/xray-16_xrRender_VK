#pragma once
// Сцена -> уровень, который грузит движок: level, level.geom, level.cform и level.ltx. Со всем остальным, что движок требует
// при запуске (шейдеры, шрифт, погода, настройки), своей игре не нужен ни один файл Сталкера.
#include "scene.h"

namespace xrsdk
{
struct LevelBuild
{
    bytes level, geom, cform;
    std::string ltx;      // камера, свет и небо -- их читает игровой модуль движка
    std::string weather;  // погода из солнца и рассеянного света сцены
    size_t triangles = 0, vertices = 0, pieces = 0;
    std::vector<std::string> notes; // что не попало и почему
};

// Свет неба и солнца считается в вершинах: крупные грани для этого дробятся. Лампы остаются живыми, их рисует движок.
bool build_level(const Scene& s, const SceneModel::Load& load, LevelBuild& out, std::string& error, const std::function<void(float)>& progress = {});

// Папка gamedata, с которой движок стартует без игры: общие настройки, шрифт, описания шейдеров. Свои файлы проекта не трогает.
bool write_engine_files(const fs::path& gamedata, const std::string& weather, std::string& error);

// Сцена целиком: levels/<имя> и всё, что к ней нужно движку. Запуск: xr_3da -scene -start server(<имя>) client(localhost)
bool write_level(const fs::path& gamedata, const std::string& name, const LevelBuild& level, std::string& error);

bytes shader_library(); // shaders.xr с двумя материалами уровня: сплошной и с вырезом
} // namespace xrsdk
