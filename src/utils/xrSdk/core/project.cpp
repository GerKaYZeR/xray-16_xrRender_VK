#include "project.h"
#include "script.h"

#include "dds_to_ktx2.h"
#include "scene.h"
#include "level_build.h"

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

bool create_project(const Project& p, std::string& error)
{
    std::error_code ec;
    if (p.folder.empty() || p.name.empty())
    {
        error = "нужны имя и папка проекта";
        return false;
    }
    if (fs::exists(p.folder, ec) && (!fs::is_directory(p.folder, ec) || !fs::is_empty(p.folder, ec)))
    {
        error = "папка занята: " + path_utf8(p.folder);
        return false;
    }
    if (!p.save(error))
        return false;
    for (const char* f : { "configs", "meshes", "scenes", "scripts", "sounds", "textures" })
        if (p.own() || !std::strcmp(f, "scenes"))
            fs::create_directories(p.gamedata() / f, ec);
    return !p.own() || Scene::sample().save(p.gamedata() / "scenes" / "main.xrscene", error);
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
    if (!refresh_scripts(p, error))
        return false;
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

// Файлы самого движка (шейдеры, тексты): gamedata рядом с xr_3da или res/gamedata в исходниках, откуда он собран.
static bool engine_files(const fs::path& engine, fs::path& out)
{
    std::error_code ec;
    for (fs::path at = fs::absolute(engine, ec).parent_path(); !at.empty(); at = at.parent_path())
    {
        for (const char* name : { "gamedata", "res/gamedata" })
            if (fs::is_directory(at / name / "shaders/gl_r1", ec) && fs::is_regular_file((at / name).parent_path() / "fsgame.ltx", ec))
            {
                out = at / name;
                return true;
            }
        if (at == at.root_path())
            break;
    }
    return false;
}

std::vector<std::string> scene_arguments(const Project& p, const std::string& name)
{
    return { path_utf8(fs::absolute(p.engine)), "-nointro", "-nosplash", "-scene", "-start", "server(" + name + ")", "client(localhost)" };
}

bool stage_scene(const Project& p, const Scene& scene, const std::string& name, Progress& progress, fs::path& where, std::string& error)
{
    where = p.out() / "scene";
    fs::path engine;
    std::error_code ec;
    if (!fs::is_regular_file(p.engine, ec))
    {
        error = "в настройках проекта не указан движок: файл xr_3da";
        return false;
    }
    if (!engine_files(p.engine, engine))
    {
        error = "рядом с движком нет его папки gamedata с шейдерами";
        return false;
    }
    const auto load = [&](const std::string& path, Model& out, std::string& why)
    {
        fs::path file;
        bytes data;
        if (!inside(p.gamedata(), path, file) || !read_file(file, data))
        {
            why = "нет файла " + path;
            return false;
        }
        return load_ogf(data, out, why);
    };
    LevelBuild level;
    const fs::path target = where / "gamedata", made = p.out() / "scene_files";
    fs::remove_all(made, ec);
    fs::remove_all(target, ec); // обе папки создаём только мы
    if (!build_level(scene, load, level, error, [&](float f) { progress.total = 1000, progress.done = u64(f * 1000); }) || !write_level(made, name, level, error))
        return false;
    for (const std::string& n : level.notes)
        progress.say(n);
    std::set<std::string> taken;
    for (const fs::path& layer : { p.gamedata(), made, engine })
    {
        std::error_code e;
        for (const auto& f : fs::recursive_directory_iterator(layer, e))
        {
            if (!f.is_regular_file(e))
                continue;
            if (progress.cancel)
            {
                error = "остановлено";
                return false;
            }
            const fs::path rel = f.path().lexically_relative(layer);
            if (!taken.insert(lower(path_utf8(rel))).second)
                continue;
            fs::create_directories((target / rel).parent_path(), e);
            e.clear();
            fs::create_symlink(fs::absolute(f.path()), target / rel, e);
            if (e)
            {
                e.clear();
                fs::copy_file(f.path(), target / rel, e); // Windows без прав на ссылки
            }
            if (e)
            {
                error = "не пишется " + path_utf8(target / rel);
                return false;
            }
        }
    }
    fs::copy_file(engine.parent_path() / "fsgame.ltx", where / "fsgame.ltx", fs::copy_options::overwrite_existing, ec);
    const fs::path settings = where / "_appdata_" / "user.ltx";
    if (!fs::exists(settings, ec))
    {
        const std::string text = "renderer " + p.renderer + "\nvid_mode 1280x720\nrs_fullscreen off\n";
        return write_file(settings, text.data(), text.size(), error);
    }
    return true;
}

bool export_game(const Project& p, const Scene& scene, const std::string& name, Progress& progress, fs::path& where, std::string& error)
{
    fs::path from;
    if (!stage_scene(p, scene, name, progress, from, error))
        return false;
    std::string title;
    for (const char c : p.name)
        title += strchr("/\\:*?\"<>|\n\r\t", c) ? '_' : c;
    if (title.empty() || title[0] == '.')
        title = "game" + title;
    where = p.out() / "game" / utf8_path(title);
    std::error_code ec;
    fs::remove_all(where, ec); // папку создаём только мы
    const fs::path bin = where / "bin", engine = fs::absolute(p.engine).parent_path();
    const bool windows = lower(path_utf8(p.engine.extension())) == ".exe";
    const auto copy = [&](const fs::path& a, const fs::path& b)
    {
        std::error_code e;
        fs::create_directories(b.parent_path(), e);
        e.clear();
        fs::copy_file(a, b, fs::copy_options::overwrite_existing, e); // по ссылке берётся сам файл
        if (e)
            error = "не копируется " + path_utf8(a);
        return !e;
    };
    for (const auto& f : fs::recursive_directory_iterator(from / "gamedata", ec))
    {
        if (progress.cancel)
        {
            error = "остановлено";
            return false;
        }
        if (f.is_regular_file(ec) && !copy(f.path(), where / "gamedata" / f.path().lexically_relative(from / "gamedata")))
            return false;
    }
    for (const auto& f : fs::directory_iterator(engine, ec))
    {
        const std::string n = lower(path_utf8(f.path().filename()));
        if (f.is_regular_file(ec) && n.find(windows ? ".dll" : ".so") != std::string::npos && !copy(f.path(), bin / f.path().filename()))
            return false;
    }
    if (!copy(p.engine, bin / p.engine.filename()) || !copy(from / "fsgame.ltx", where / "fsgame.ltx"))
        return false;
    const std::string settings = "renderer " + p.renderer + "\nvid_mode 1280x720\n";
    const std::string exe = path_utf8(p.engine.filename()), rest = " -nointro -nosplash -scene -start \"server(" + name + ")\" \"client(localhost)\"";
    const std::string run = windows ? "@echo off\r\ncd /d \"%~dp0\"\r\nstart \"\" \"bin\\" + exe + "\"" + rest + "\r\n" :
        "#!/bin/sh\ncd \"$(dirname \"$(readlink -f \"$0\")\")\" || exit 1\nexport LD_LIBRARY_PATH=\"$PWD/bin${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}\"\nexec \"./bin/" + exe + "\"" + rest + "\n";
    const fs::path start = where / utf8_path(title + (windows ? ".bat" : ".sh"));
    if (!write_file(where / "_appdata_" / "user.ltx", settings.data(), settings.size(), error) || !write_file(start, run.data(), run.size(), error))
        return false;
    if (!windows)
        for (const fs::path& f : { start, bin / p.engine.filename() })
            fs::permissions(f, fs::perms::owner_exec | fs::perms::group_exec | fs::perms::others_exec, fs::perm_options::add, ec);
    return true;
}

bool stage(const Project& p, Progress& progress, fs::path& where, std::string& error)
{
    where = p.out() / "stage";
    std::error_code ec;
    if (p.own())
    {
        error = "своя игра запускается сценой";
        return false;
    }
    if (!refresh_scripts(p, error))
        return false;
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
