#include "project.h"

#include "dds_to_ktx2.h"

#include <fstream>
#include <set>
#include <thread>

namespace xrsdk
{
bool Project::save(std::string& error) const
{
    Json j = Json::object();
    j["version"] = 1;
    j["name"] = name;
    j["game"] = game_id(game);
    j["base"] = path_utf8(base);
    j["engine"] = path_utf8(engine);
    j["launch"] = launch;
    j["renderer"] = renderer;
    std::error_code ec;
    fs::create_directories(gamedata(), ec);
    const std::string s = j.dump(2) + "\n";
    return write_file(file(), s.data(), s.size(), error);
}

bool Project::load(const fs::path& path, Project& out, std::string& error)
{
    bytes b;
    Json j;
    if (!read_file(path, b))
    {
        error = "не открывается " + path_utf8(path);
        return false;
    }
    if (!Json::parse({ reinterpret_cast<const char*>(b.data()), b.size() }, j, error))
        return false;
    out = {};
    out.folder = path.parent_path();
    out.name = j["name"].string(path_utf8(out.folder.filename()));
    out.game = game_from_id(j["game"].string());
    out.base = utf8_path(j["base"].string());
    out.engine = utf8_path(j["engine"].string());
    out.launch = j["launch"].string();
    out.renderer = j["renderer"].string("renderer_vk_r1p");
    return true;
}

bool inside(const fs::path& root, std::string_view game_name, fs::path& out)
{
    std::string n = game_path(game_name);
    if (n.empty() || n.find(':') != std::string::npos)
        return false;
    for (char& c : n)
        c = c == '\\' ? '/' : c;
    const fs::path rel = utf8_path(n).lexically_normal();
    if (rel.empty() || rel.is_absolute() || *rel.begin() == "..")
        return false;
    out = root / rel;
    return true;
}

bool take(const Vfs& vfs, const Project& p, const File& f, fs::path& where, std::string& error)
{
    if (!inside(p.gamedata(), f.path, where))
    {
        error = "этот файл лежит вне gamedata, в проект его не взять: " + f.path;
        return false;
    }
    std::error_code ec;
    if (fs::exists(where, ec))
        return true;
    bytes data;
    if (!vfs.read(f, data))
    {
        error = "не читается " + f.path;
        return false;
    }
    return write_file(where, data, error);
}

bool build(const Project& p, Target target, Progress& progress, std::vector<fs::path>& made, std::string& error)
{
    std::vector<PackItem> items;
    std::error_code ec;
    for (const auto& e : fs::recursive_directory_iterator(p.gamedata(), ec))
        if (e.is_regular_file(ec) && !ends_with(path_utf8(e.path()), ".tmp~"))
        {
            const fs::path path = e.path();
            const std::string name = path_utf8(path.lexically_relative(p.gamedata()));
            PackItem item{ name, [path](bytes& b) { return read_file(path, b); }, e.file_size(ec) };
            if (target == Target::android && file_ext(name) == ".dds")
                item.load = [path, name, &progress](bytes& b)
                {
                    static thread_local dds_to_ktx2::Encoder encoder{ dds_to_ktx2::Options{} };
                    if (!read_file(path, b))
                        return false;
                    bytes ktx;
                    if (encoder.convert(name, b, ktx))
                    {
                        progress.say(format("%s: %s -> %s", name.c_str(), human_size(b.size()).c_str(), human_size(ktx.size()).c_str()));
                        b.swap(ktx);
                    }
                    return true;
                };
            items.push_back(std::move(item));
        }
    if (items.empty())
    {
        error = "в проекте пока нет файлов: положите их в " + path_utf8(p.gamedata());
        return false;
    }
    PackOptions options;
    options.creator = p.name;
    std::string name = game_path(p.name);
    for (char& c : name)
        if (c == ' ' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            c = '_';
    const fs::path folder = p.out() / (target == Target::pc ? "pc" : "android");
    fs::create_directories(folder, ec);
    return pack(std::move(items), folder / utf8_path("x" + name + ".db0"), options, progress, made, error);
}

// Свои сохранения и настройки у запуска из проекта: мод не трогает то, что игрок наиграл в обычной игре.
// Корень данных в fsgame.ltx переписывается на папку рядом, настройки один раз берутся у игры.
static bool stage_user_data(const Project& p, const fs::path& where, std::string& error)
{
    std::ifstream in(p.base / "fsgame.ltx", std::ios::binary);
    if (!in)
    {
        error = "в папке игры нет fsgame.ltx";
        return false;
    }
    std::string out, line, old;
    while (std::getline(in, line))
    {
        if (line.rfind("$app_data_root$", 0) == 0)
        {
            const bool cr = !line.empty() && line.back() == '\r';
            size_t at = 0; // путь -- после второй черты; поля через неё же
            for (int i = 0; i < 2 && at != std::string::npos; ++i)
                at = line.find('|', at ? at + 1 : 0);
            if (at != std::string::npos)
                old = line.substr(at + 1);
            line = std::string("$app_data_root$ = true| false| $fs_root$| userdata\\") + (cr ? "\r" : "");
        }
        out += line;
        out += '\n';
    }
    std::error_code ec;
    fs::remove(where / "fsgame.ltx", ec); // прежняя могла быть ссылкой на файл игры: писать сквозь неё нельзя
    std::ofstream(where / "fsgame.ltx", std::ios::binary) << out;

    const fs::path own = where / "userdata";
    fs::create_directories(own, ec);
    if (fs::exists(own / "user.ltx", ec))
        return true;
    std::string path;
    for (const char c : old)
        if (c == '\\')
            path += '/';
        else if (c == '|' || c == '\r' || (c == ' ' && (path.empty() || path.back() == '/')))
            continue;
        else
            path += c;
    if (path.rfind("$fs_root$", 0) == 0)
        path.erase(0, 9);
    while (!path.empty() && path.back() == ' ')
        path.pop_back();
    for (const fs::path& from : { utf8_path(path), p.base / utf8_path(path) })
        if (fs::is_regular_file(from / "user.ltx", ec))
        {
            fs::copy_file(from / "user.ltx", own / "user.ltx", ec);
            break;
        }
    return true;
}

bool stage(const Project& p, Progress& progress, fs::path& where, std::string& error)
{
    where = p.out() / "stage";
    std::error_code ec;
    fs::create_directories(where, ec);
    // Всё из папки игры -- ссылками, кроме gamedata: она собирается из двух слоёв.
    const auto link = [&](const fs::path& from, const fs::path& to)
    {
        std::error_code e;
        if (fs::is_symlink(fs::symlink_status(to, e)))
            fs::remove(to, e);
        if (fs::exists(to, e))
            return true;
        fs::create_directories(to.parent_path(), e);
        fs::create_symlink(from, to, e);
        if (e && fs::is_regular_file(from))
        {
            e.clear();
            fs::create_hard_link(from, to, e); // Windows без прав на ссылки
        }
        return !e;
    };
    for (const auto& e : fs::directory_iterator(p.base, ec))
    {
        const std::string name = lower(path_utf8(e.path().filename()));
        if (name == "gamedata" || name == "fsgame.ltx" || name == "c:" || name == "_appdata_" || name == "userdata" || name == "user.ltx" || name == "logs" || name == "savedgames" || ends_with(name, ".so") || ends_with(name, ".dll"))
            continue;
        if (!link(fs::absolute(e.path()), where / e.path().filename()))
        {
            error = "не создаётся ссылка на " + path_utf8(e.path());
            return false;
        }
    }
    if (ec)
    {
        error = "не читается папка игры " + path_utf8(p.base);
        return false;
    }
    {
        std::error_code e;
        if (const fs::path link_c = where / "C:"; fs::is_symlink(fs::symlink_status(link_c, e)))
            fs::remove(link_c, e); // осталась от прежних сборок, вела в настоящие сохранения
    }
    if (!stage_user_data(p, where, error))
        return false;
    // gamedata: прежние ссылки убираются, чтобы удалённый из проекта файл не остался в игре.
    const fs::path target = where / "gamedata";
    fs::remove_all(target, ec); // здесь только ссылки, которые создали мы сами
    std::set<std::string> taken;
    for (const fs::path& layer : { p.gamedata(), p.base / "gamedata" })
    {
        std::error_code e;
        if (!fs::is_directory(layer, e))
            continue;
        for (const auto& f : fs::recursive_directory_iterator(layer, e))
            if (f.is_regular_file(e))
            {
                if (progress.cancel)
                {
                    error = "остановлено";
                    return false;
                }
                // Слой игры не перекрывает проект и с другим регистром букв, но само имя остаётся как есть: движку нужен «_G.s», а не «_g.s».
                const fs::path rel = f.path().lexically_relative(layer);
                if (taken.insert(lower(path_utf8(rel))).second)
                    link(fs::absolute(f.path()), target / rel);
            }
    }
    return true;
}
} // namespace xrsdk
