#pragma once
// Проект мода: папка с project.xrsdk, своими файлами (gamedata) и сценами; сборка в архивы и запуск.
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
    fs::path base;        // папка игры, из неё только читаем
    fs::path engine;      // xr_3da для запуска на ПК
    std::string launch;   // добавка к строке запуска
    std::string renderer = "renderer_vk_r1p";

    fs::path file() const { return folder / "project.xrsdk"; }
    fs::path gamedata() const { return folder / "gamedata"; }
    fs::path out() const { return folder / "out"; }

    bool save(std::string& error) const;
    static bool load(const fs::path& file, Project& out, std::string& error);
};

// Путь внутри проекта: имя с «..», диском или пустое не проходит.
bool inside(const fs::path& root, std::string_view game_name, fs::path& out);

// Скопировать файл игры в проект, чтобы править; уже лежащий там не трогает.
bool take(const Vfs& vfs, const Project& p, const File& f, fs::path& where, std::string& error);

// out/pc/<имя>.db0 или out/android/<имя>.db0. Под Android текстуры переводятся в KTX2.
bool build(const Project& p, Target target, Progress& progress, std::vector<fs::path>& made, std::string& error);

// Папка, из которой движок запускается на ПК: ссылки на архивы игры и файлы проекта поверх. Сама игра не меняется.
bool stage(const Project& p, Progress& progress, fs::path& where, std::string& error);
} // namespace xrsdk
