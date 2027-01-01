#pragma once
// Файлы игры так, как их видит движок: архивы в своём порядке, поверх папка gamedata, поверх папка проекта.
#include "archive.h"

#include <unordered_map>

namespace xrsdk
{
enum class Game { soc, cs, cop, custom };
const char* game_title(Game g);
const char* game_id(Game g); // «soc», «cs», «cop», «custom»
Game game_from_id(std::string_view id);
Game detect_game(const fs::path& base); // по тому, что лежит в папке

struct Source
{
    std::string title; // «resources\resources.db0», «gamedata», «проект»
    fs::path path;
    std::shared_ptr<Archive> archive; // пусто -- папка
    bool project = false;
    size_t files = 0;
};

struct File
{
    std::string path; // от gamedata: «textures\act\act_stalker.dds», utf-8, строчными
    u32 source = 0, index = 0;
    u64 size = 0;
    std::vector<u32> hidden; // источники, где такой же файл есть, но до игры он не доходит
};

class Vfs
{
public:
    // Пустым может быть и project (только смотрим игру), и base (своя игра без файлов Сталкера). Архивы, которые не открылись, попадают в problems, остальное работает.
    bool mount(const fs::path& base, const fs::path& project, Progress& progress);
    void rescan_project(); // после правок в папке проекта

    const File* find(std::string_view path) const;
    bool read(const File& f, bytes& out) const;
    bool read(std::string_view path, bytes& out) const;
    bool read_from(const File& f, u32 source, bytes& out) const; // и из перекрытого источника
    size_t read_head(const File& f, u8* out, size_t n) const;
    fs::path disk_path(const File& f) const; // пусто, если файл в архиве

    const std::vector<File>& files() const { return list; } // по алфавиту
    size_t first_in(std::string_view folder) const;         // номер первого файла папки («textures\»)

    std::vector<Source> sources;
    std::vector<std::string> problems;
    fs::path base, project;

private:
    void scan_folder(u32 source, std::unordered_map<std::string, File>& all);
    void rebuild(std::unordered_map<std::string, File>&& all);
    std::vector<File> list;
    std::vector<std::vector<std::string>> folder_files; // для папок: index -> путь на диске от корня источника
};
} // namespace xrsdk
