#pragma once
// Спаун: spawns\all.spawn <-> текст, который можно править. Один формат на все три части.
//   all.ltx               -- заголовок;
//   alife_<уровень>.ltx   -- объекты: кто, где стоит, с какими настройками;
//   way_<уровень>.ltx     -- пути, по которым ходят;
//   artefacts.bin, graph.bin -- точки артефактов и граф переходов, как есть.
// Всё, чего SDK не понял, пишется числами (raw_...) и возвращается на место байт в байт.
#include "ini.h"

#include <array>

namespace xrsdk
{
struct Issue
{
    int level = 1; // 1 -- предупреждение, 2 -- ошибка: собирать нельзя
    std::string file;
    int line = 0;
    std::string text;
};
std::string describe(const Issue& i);

// Какой класс сервера у секции: из конфигов, class_registrator.script и таблицы движка.
class SpawnClasses
{
public:
    bool load(const Vfs& vfs, std::string& error);
    std::string find(std::string_view section) const;  // «csealifehumanstalker», пусто -- неизвестен
    bool scripted(std::string_view section) const;     // класс написан на Lua и может дописывать своё
    bool known(std::string_view section) const { return ini.find(section) != nullptr; }
    const Ini& config() const { return ini; }

private:
    std::string clsid(std::string_view section) const;
    Ini ini;
    std::unordered_map<std::string, std::string> engine, scripts; // номер класса -> класс движка
};

// Граф переходов: к какому уровню относится вершина.
struct SpawnGraph
{
    struct Vertex
    {
        float local[3];
        u32 level_vertex;
        u8 level;
    };
    struct Level
    {
        std::string name;
        u8 id;
        std::array<u8, 16> guid;
    };
    std::vector<Vertex> vertices;
    std::vector<Level> levels;
    bool load(const bytes& graph);
    const char* level_of(u32 game_vertex) const; // nullptr -- такой вершины нет
};

struct SpawnStats
{
    size_t objects = 0, paths = 0, files = 0, raw = 0, unknown = 0;
    size_t scripts = 0; // предметов со своим скриптом: их надо подключить, connect_scripts
};

// Папка должна быть пустой или со старой распаковкой: её файлы заменяются. Собранное обратно сверяется здесь же.
bool spawn_unpack(const bytes& file, const bytes& game_graph, const SpawnClasses& classes, const fs::path& folder, SpawnStats& stats, std::string& error);

// Ошибки идут списком, с файлом и строкой; при любой ошибке out пуст. game_graph нужен только «Тени Чернобыля».
bool spawn_pack(const fs::path& folder, const bytes& game_graph, const SpawnClasses& classes, const Vfs* vfs, bytes& out, SpawnStats& stats,
    std::vector<Issue>& issues);
} // namespace xrsdk
