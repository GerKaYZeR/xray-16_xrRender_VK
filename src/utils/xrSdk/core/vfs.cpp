#include "vfs.h"

#include <algorithm>

namespace xrsdk
{
const char* game_title(Game g)
{
    static const char* const names[] = { "Тень Чернобыля", "Чистое небо", "Зов Припяти", "своя игра" };
    return names[int(g)];
}
const char* game_id(Game g)
{
    static const char* const ids[] = { "soc", "cs", "cop", "custom" };
    return ids[int(g)];
}
Game game_from_id(std::string_view id)
{
    for (const Game g : { Game::soc, Game::cs, Game::cop })
        if (id == game_id(g))
            return g;
    return Game::custom;
}

static bool is_archive(const fs::path& p)
{
    const std::string e = lower(file_ext(path_utf8(p.filename())));
    return (e.rfind(".db", 0) == 0 && e.size() <= 5) || e.rfind(".xdb", 0) == 0;
}

Game detect_game(const fs::path& base)
{
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(base, ec))
        if (e.is_regular_file(ec) && is_archive(e.path()))
            return Game::soc; // архивы прямо в корне -- только у неё
    for (const auto& e : fs::directory_iterator(base / "patches", ec))
        if (lower(path_utf8(e.path().filename())).rfind("xpatch_1", 0) == 0) // у «Чистого неба» патчи 03...10, у «Зова» 01 и 02
            return Game::cs;
    for (const auto& e : fs::directory_iterator(base / "mp", ec))
        if (lower(path_utf8(e.path().filename())) == "mp_pripyat.db")
            return Game::cop;
    if (fs::exists(base / "levels", ec) && fs::exists(base / "resources", ec))
        return fs::exists(base / "resources" / "resources.db2", ec) ? Game::cop : Game::cs;
    return Game::custom;
}

bool Vfs::mount(const fs::path& base_path, const fs::path& project_path, Progress& progress)
{
    *this = Vfs();
    base = base_path;
    project = project_path;
    std::error_code ec;

    // Порядок папок -- как в fsgame.ltx: следующий источник перекрывает прежний.
    std::vector<fs::path> archives;
    for (const char* folder : { "", "mp", "levels", "resources", "localization", "patches", "mods" })
    {
        if (base.empty())
            break; // своя игра: архивов нет, а "" / "mp" читало бы текущую папку
        std::vector<fs::path> here;
        for (const auto& e : fs::directory_iterator(*folder ? base / folder : base, ec))
            if (e.is_regular_file(ec) && is_archive(e.path()))
                here.push_back(e.path());
        std::sort(here.begin(), here.end(), [](const fs::path& a, const fs::path& b) { return lower(path_utf8(a)) < lower(path_utf8(b)); });
        archives.insert(archives.end(), here.begin(), here.end());
    }
    progress.total = archives.size() + 2;
    progress.done = 0;

    std::unordered_map<std::string, File> all;
    const auto add = [&](std::string path, u32 source, u32 index, u64 size)
    {
        File& f = all[path];
        if (f.path.empty())
            f.path = std::move(path);
        else
            f.hidden.push_back(f.source);
        f.source = source;
        f.index = index;
        f.size = size;
    };
    for (const fs::path& p : archives)
    {
        if (progress.cancel)
            return false;
        std::string error;
        auto a = Archive::open(p, error);
        ++progress.done;
        if (!a)
        {
            problems.push_back(error);
            continue;
        }
        const u32 source = u32(sources.size());
        std::string prefix = a->root;
        prefix = prefix.rfind("gamedata\\", 0) == 0 ? prefix.substr(9) : "..\\" + prefix;
        size_t count = 0;
        for (size_t i = 0; i < a->entries.size(); ++i)
        {
            const Entry& e = a->entries[i];
            const std::string name = game_path(cp1251_to_utf8(e.name));
            if (name.empty() || name.back() == '\\' || (!e.real && file_ext(name).empty()))
                continue; // запись о папке
            add(prefix + name, source, u32(i), e.real);
            ++count;
        }
        sources.push_back({ game_path(path_utf8(p.lexically_relative(base))), p, a, false, count });
        folder_files.emplace_back();
    }
    for (const auto& [title, path, mine] : { std::tuple{ "gamedata", base / "gamedata", false }, std::tuple{ "проект", project / "gamedata", true } })
    {
        ++progress.done;
        if ((mine ? project : base).empty() || (!mine && !fs::is_directory(path, ec)))
            continue;
        sources.push_back({ title, path, nullptr, mine, 0 });
        folder_files.emplace_back();
        scan_folder(u32(sources.size() - 1), all);
    }
    rebuild(std::move(all));
    return true;
}

void Vfs::scan_folder(u32 source, std::unordered_map<std::string, File>& all)
{
    Source& s = sources[source];
    std::vector<std::string>& names = folder_files[source];
    names.clear();
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(s.path, fs::directory_options::skip_permission_denied, ec);
         it != fs::recursive_directory_iterator(); it.increment(ec))
    {
        if (ec)
            break;
        if (!it->is_regular_file(ec) || ends_with(path_utf8(it->path()), ".tmp~"))
            continue;
        const std::string real = path_utf8(it->path().lexically_relative(s.path));
        const std::string path = game_path(real);
        File& f = all[path];
        if (f.path.empty())
            f.path = path;
        else
            f.hidden.push_back(f.source);
        f.source = source;
        f.index = u32(names.size());
        f.size = it->file_size(ec);
        names.push_back(real);
    }
    s.files = names.size();
}

void Vfs::rebuild(std::unordered_map<std::string, File>&& all)
{
    list.clear();
    list.reserve(all.size());
    for (auto& [path, f] : all)
        list.push_back(std::move(f));
    std::sort(list.begin(), list.end(), [](const File& a, const File& b) { return a.path < b.path; });
}

void Vfs::rescan_project()
{
    if (sources.empty() || !sources.back().project)
        return;
    const u32 mine = u32(sources.size() - 1);
    std::unordered_map<std::string, File> all;
    for (File& f : list)
    {
        if (f.source == mine)
        {
            if (f.hidden.empty())
                continue;
            f.source = f.hidden.back(); // вернуть то, что было под ним
            f.hidden.pop_back();
            if (const auto& a = sources[f.source].archive)
            {
                // Номер записи в архиве помнился только у верхнего: найти заново.
                for (size_t i = 0; i < a->entries.size(); ++i)
                {
                    std::string prefix = a->root.rfind("gamedata\\", 0) == 0 ? a->root.substr(9) : "..\\" + a->root;
                    if (prefix + game_path(cp1251_to_utf8(a->entries[i].name)) == f.path)
                    {
                        f.index = u32(i);
                        f.size = a->entries[i].real;
                    }
                }
            }
            else
            {
                const auto& names = folder_files[f.source];
                for (size_t i = 0; i < names.size(); ++i)
                    if (game_path(names[i]) == f.path)
                        f.index = u32(i);
                std::error_code ec;
                f.size = fs::file_size(disk_path(f), ec);
            }
        }
        std::string key = f.path;
        all.emplace(std::move(key), std::move(f));
    }
    scan_folder(mine, all);
    rebuild(std::move(all));
}

const File* Vfs::find(std::string_view path) const
{
    const std::string key = game_path(path);
    const auto it = std::lower_bound(list.begin(), list.end(), key, [](const File& f, const std::string& k) { return f.path < k; });
    return it != list.end() && it->path == key ? &*it : nullptr;
}

size_t Vfs::first_in(std::string_view folder) const
{
    return size_t(std::lower_bound(list.begin(), list.end(), folder, [](const File& f, std::string_view k) { return f.path < k; }) - list.begin());
}

fs::path Vfs::disk_path(const File& f) const
{
    return sources[f.source].archive ? fs::path() : sources[f.source].path / utf8_path(folder_files[f.source][f.index]);
}

bool Vfs::read(const File& f, bytes& out) const
{
    const Source& s = sources[f.source];
    return s.archive ? s.archive->read(f.index, out) : read_file(disk_path(f), out);
}

bool Vfs::read(std::string_view path, bytes& out) const
{
    const File* f = find(path);
    return f && read(*f, out);
}

bool Vfs::read_from(const File& f, u32 source, bytes& out) const
{
    if (source == f.source)
        return read(f, out);
    const Source& s = sources[source];
    if (!s.archive)
    {
        for (const std::string& name : folder_files[source])
            if (game_path(name) == f.path)
                return read_file(s.path / utf8_path(name), out);
        return false;
    }
    const std::string prefix = s.archive->root.rfind("gamedata\\", 0) == 0 ? s.archive->root.substr(9) : "..\\" + s.archive->root;
    for (size_t i = 0; i < s.archive->entries.size(); ++i)
        if (prefix + game_path(cp1251_to_utf8(s.archive->entries[i].name)) == f.path)
            return s.archive->read(i, out);
    return false;
}

size_t Vfs::read_head(const File& f, u8* out, size_t n) const
{
    const Source& s = sources[f.source];
    if (s.archive)
        return s.archive->read_head(f.index, out, n);
    FILE* file = fopen(disk_path(f).string().c_str(), "rb");
    if (!file)
        return 0;
    const size_t got = fread(out, 1, n, file);
    fclose(file);
    return got;
}
} // namespace xrsdk
