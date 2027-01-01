#pragma once
// Проект: папка с project.xrsdk и своими файлами в gamedata; сборка в архивы и запуск.
// Без папки игры (base пустой) это своя игра, с ней -- мод для Сталкера.
#include "json.h"
#include "vfs.h"

namespace xrsdk
{
enum class Target { pc, android };

struct Project
{
    std::string name;
    Game game = Game::cop;
    fs::path folder;      // папка проекта
    fs::path base;        // папка игры, из неё только читаем; пусто -- проект сам по себе
    fs::path engine;      // xr_3da для запуска на ПК
    std::string launch;   // добавка к строке запуска
    std::string renderer = "renderer_vk_r1p";

    fs::path file() const { return folder / "project.xrsdk"; }
    fs::path gamedata() const { return folder / "gamedata"; }
    fs::path spawn() const { return folder / "spawn"; } // распакованный all.spawn
    fs::path out() const { return folder / "out"; }

    bool own() const { return base.empty(); }

    bool save(std::string& error) const;
    static bool load(const fs::path& file, Project& out, std::string& error);
};

// Новый проект: папки под свои файлы, у своей игры ещё и первая сцена. Занятую папку не трогает.
bool create_project(const Project& p, std::string& error);

// Путь внутри проекта: имя с «..», диском или пустое не проходит.
bool inside(const fs::path& root, std::string_view game_name, fs::path& out);

// Скопировать файл игры в проект, чтобы править; уже лежащий там не трогает.
bool take(const Vfs& vfs, const Project& p, const File& f, fs::path& where, std::string& error);

// out/pc/<имя>.db0 или out/android/<имя>.db0. Под Android текстуры переводятся в KTX2.
bool build(const Project& p, Target target, Progress& progress, std::vector<fs::path>& made, std::string& error);

// Папка, из которой движок запускается на ПК: ссылки на архивы игры и файлы проекта поверх. Сама игра не меняется.
bool stage(const Project& p, Progress& progress, fs::path& where, std::string& error);

// То же для своей игры: сцена запекается в уровень, остальное -- файлы проекта и самого движка. Игра не нужна.
class Scene;
bool stage_scene(const Project& p, const Scene& scene, const std::string& name, Progress& progress, fs::path& where, std::string& error);
std::vector<std::string> scene_arguments(const Project& p, const std::string& name); // чем запускать

// Готовая игра: out/game/<имя> с движком и файлами внутри, открывается сама, без SDK. Компилятор не нужен: движок берётся
// собранным. Система та, под которую собран движок: у xr_3da.exe получится папка для Windows.
bool export_game(const Project& p, const Scene& scene, const std::string& name, Progress& progress, fs::path& where, std::string& error);
} // namespace xrsdk
