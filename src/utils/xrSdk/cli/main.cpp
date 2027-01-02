// xrsdk -- командная строка SDK: то же ядро, что у xrStudio, для сборок из скриптов.
#include "level_build.h"
#include "testground.h"
#include "import.h"
#include "model.h"
#include "process.h"
#include "project.h"
#include "script.h"
#include "spawn.h"
#include "texture.h"

#include <cstdio>

using namespace xrsdk;

static int fail(const std::string& why)
{
    fprintf(stderr, "ошибка: %s\n", why.c_str());
    return 1;
}

static int usage()
{
    fputs("xrsdk list АРХИВ [часть имени]        что внутри\n"
          "xrsdk extract АРХИВ ПАПКА [часть имени]\n"
          "xrsdk pack ПАПКА АРХИВ [ТОЧКА]        папка gamedata -> архив; точка подключения, по умолчанию $fs_root$\\gamedata\\\n"
          "xrsdk verify АРХИВ                    прочитать всё и сверить контрольные суммы\n"
          "xrsdk game ПАПКА                      какая игра, источники файлов, сколько чего\n"
          "xrsdk get ПАПКА ФАЙЛ КУДА             достать файл из игры; .png и .obj -- с переводом\n"
          "xrsdk check ПАПКА [часть имени]       открыть все текстуры и модели, показать негодные\n"
          "xrsdk new ПРОЕКТ                       своя игра: пустой проект, файлы Сталкера не нужны\n"
          "xrsdk new ИГРА ПРОЕКТ                  мод: проект поверх папки игры\n"
          "xrsdk import ПРОЕКТ ФАЙЛЫ...           картинки, модели, звук и видео -- в форматы движка;\n"
          "                                       --folder ПОДПАПКА; модели: --scale N, --item предмет с физикой, --static без неё;\n"
          "                                       звук: --mono из точки мира, --stereo отовсюду, --distance МЕТРОВ\n"
          "xrsdk take ПРОЕКТ ФАЙЛ...             взять файлы игры в проект, чтобы править\n"
          "xrsdk build ПРОЕКТ pc|android|both    собрать мод в архивы\n"
          "xrsdk stage ПРОЕКТ                    папка, из которой движок запускается с модом\n"
          "xrsdk play ПРОЕКТ [СЦЕНА] [--stage]   своя игра: собрать сцену и запустить в движке; --stage -- только собрать\n"
          "xrsdk export ПРОЕКТ [СЦЕНА]           готовая игра папкой в out/game: движок внутри, SDK для запуска не нужен\n"
          "xrsdk testground ПРОЕКТ/gamedata      полигон шейдеров: материалы, лужи, лампы, дерево, камыш, манекен\n"
          "xrsdk spawn unpack ИГРА [КУДА] [ФАЙЛ] all.spawn -> текст; ИГРА -- папка игры или проекта, у проекта текст ложится в spawn\n"
          "xrsdk spawn pack ИГРА [ОТКУДА] [ФАЙЛ] текст -> all.spawn, ошибки с файлом и строкой\n"
          "xrsdk phones                          какие телефоны подключены\n"
          "xrsdk send ПРОЕКТ [ТЕЛЕФОН]           собрать под Android и положить в папку игры на телефоне\n", stderr);
    return 2;
}

// Имя из архива -- чужие данные: «..» и диски наружу не пускаем.
static bool safe_path(const std::string& name, fs::path& out)
{
    std::string n = game_path(name);
    for (char& c : n)
        if (c == '\\')
            c = '/';
    out = utf8_path(n).lexically_normal();
    return !n.empty() && !out.is_absolute() && n.find(':') == std::string::npos && *out.begin() != "..";
}

int main(int argc, char** argv)
{
    const std::vector<std::string> a(argv + 1, argv + argc);
    std::string error;
    std::vector<Phone> list;
    if (!a.empty() && (a[0] == "phones" || a[0] == "send") && !phones(list, error))
        return fail(error);
    if (!a.empty() && a[0] == "phones")
    {
        for (const Phone& p : list)
            printf("%s  %s%s\n", p.id.c_str(), p.model.c_str(), p.ready ? "" : "отладка не разрешена");
        return 0;
    }
    if (a.size() < 2)
        return usage();
    Progress progress;
    if (a[0] == "pack" && a.size() >= 3)
    {
        std::vector<PackItem> items;
        const fs::path root = utf8_path(a[1]);
        std::error_code ec;
        for (const auto& e : fs::recursive_directory_iterator(root, ec))
            if (e.is_regular_file())
            {
                const fs::path p = e.path();
                items.push_back({ path_utf8(p.lexically_relative(root)), [p](bytes& b) { return read_file(p, b); }, e.file_size() });
            }
        if (ec)
            return fail(a[1] + ": " + ec.message());
        PackOptions options;
        if (a.size() > 3)
            options.entry_point = a[3];
        std::vector<fs::path> made;
        if (!pack(items, utf8_path(a[2]), options, progress, made, error))
            return fail(error);
        for (const fs::path& p : made)
            printf("%s  %s\n", path_utf8(p).c_str(), human_size(fs::file_size(p)).c_str());
        return 0;
    }
    if (a[0] == "new")
    {
        // new ПАПКА_ПРОЕКТА -- своя игра; new ПАПКА_ИГРЫ ПАПКА_ПРОЕКТА -- мод
        Project p;
        p.game = Game::custom;
        if (a.size() > 2)
        {
            p.base = fs::absolute(utf8_path(a[1]));
            if (!fs::is_directory(p.base))
                return fail("нет такой папки: " + a[1]);
            p.game = detect_game(p.base);
        }
        p.folder = fs::absolute(utf8_path(a[a.size() > 2 ? 2 : 1])).lexically_normal();
        if (p.folder.filename().empty())
            p.folder = p.folder.parent_path();
        p.name = path_utf8(p.folder.filename());
        if (!create_project(p, error))
            return fail(error);
        printf("%s: %s\n", game_title(p.game), path_utf8(p.file()).c_str());
        return 0;
    }
    if ((a[0] == "play" || a[0] == "export") && a.size() > 1)
    {
        // play ПРОЕКТ [СЦЕНА] [--stage] -- собрать сцену и запустить её в движке; --stage -- только собрать
        Project p;
        fs::path file = utf8_path(a[1]), where;
        if (fs::is_directory(file))
            file /= "project.xrsdk";
        if (!Project::load(file, p, error))
            return fail(error);
        const bool only = a.back() == "--stage";
        const std::string name = a.size() > 2 && a[2] != "--stage" ? a[2] : "main";
        bytes text;
        Scene scene;
        if (!read_file(p.gamedata() / "scenes" / utf8_path(name + ".xrscene"), text))
            return fail("нет сцены scenes/" + name + ".xrscene");
        Progress progress;
        if (!Scene::parse({ reinterpret_cast<const char*>(text.data()), text.size() }, scene, error) ||
            !(a[0] == "export" ? export_game : stage_scene)(p, scene, asset_name(name), progress, where, error) ||
            (!only && a[0] == "play" && !start_detached(scene_arguments(p, asset_name(name)), where, error)))
            return fail(error);
        printf("%s\n", path_utf8(where).c_str());
        return 0;
    }
    if (a[0] == "testground" && a.size() > 1)
    {
        // testground GAMEDATA -- полигон для шейдеров: scenes/poligon.xrscene со своими картинками и моделями
        if (!write_testground(utf8_path(a[1]), error))
            return fail(error);
        printf("готово: scenes/poligon.xrscene\n");
        return 0;
    }
    if (a[0] == "bake" && a.size() > 3)
    {
        // bake СЦЕНА.xrscene GAMEDATA ИМЯ -- уровень для движка без игры
        bytes file;
        if (!read_file(utf8_path(a[1]), file))
            return fail("не читается " + a[1]);
        Scene scene;
        if (!Scene::parse({ reinterpret_cast<const char*>(file.data()), file.size() }, scene, error))
            return fail(error);
        const fs::path gamedata = utf8_path(a[2]);
        const auto load = [&](const std::string& path, Model& out, std::string& why)
        {
            std::string name = path;
            for (char& c : name)
                c = c == '\\' ? '/' : c;
            bytes data;
            if (!read_file(gamedata / utf8_path(name), data))
            {
                why = "нет файла " + path;
                return false;
            }
            return load_ogf(data, out, why);
        };
        LevelBuild level;
        if (!build_level(scene, load, level, error) || !write_level(gamedata, a[3], level, error))
            return fail(error);
        for (const std::string& n : level.notes)
            printf("  %s\n", n.c_str());
        printf("%s: граней %zu, вершин %zu, кусков %zu\n", a[3].c_str(), level.triangles, level.vertices, level.pieces);
        return 0;
    }
    if (a[0] == "import" && a.size() > 2)
    {
        Project p;
        fs::path file = utf8_path(a[1]);
        if (fs::is_directory(file))
            file /= "project.xrsdk";
        if (!Project::load(file, p, error))
            return fail(error);
        ImportOptions o;
        o.physics = !p.own();
        std::vector<std::string> files;
        for (size_t i = 2; i < a.size(); ++i)
            if (a[i] == "--folder" && i + 1 < a.size())
                o.folder = a[++i];
            else if (a[i] == "--scale" && i + 1 < a.size())
                o.scale = float(atof(a[++i].c_str()));
            else if (a[i] == "--distance" && i + 1 < a.size())
                o.sound.distance = std::max(float(atof(a[++i].c_str())), 1.f);
            else if (a[i] == "--mono")
                o.sound.channels = Channels::mono;
            else if (a[i] == "--stereo")
                o.sound.channels = Channels::stereo;
            else if (a[i] == "--item")
                o.physics = true;
            else if (a[i] == "--static")
                o.physics = false;
            else
                files.push_back(a[i]);
        if (!(o.scale > 0))
            return fail("масштаб должен быть больше нуля");
        for (const std::string& f : files)
        {
            std::vector<std::string> made;
            if (!import_file(utf8_path(f), p.gamedata(), o, made, error))
                return fail(error);
            for (const std::string& m : made)
                printf("%s\n", m.c_str());
        }
        return 0;
    }
    if (a[0] == "take" || a[0] == "build" || a[0] == "stage" || a[0] == "send")
    {
        Project p;
        fs::path file = utf8_path(a[1]);
        if (fs::is_directory(file))
            file /= "project.xrsdk";
        if (!Project::load(file, p, error))
            return fail(error);
        progress.log = [](const std::string& s) { printf("%s\n", s.c_str()); };
        if (a[0] == "take" && a.size() > 2)
        {
            Vfs vfs;
            vfs.mount(p.base, p.folder, progress);
            for (size_t i = 2; i < a.size(); ++i)
            {
                const File* f = vfs.find(game_path(a[i]));
                fs::path where;
                if (!f)
                    return fail("нет такого файла: " + a[i]);
                if (!take(vfs, p, *f, where, error))
                    return fail(error);
                printf("%s\n", path_utf8(where).c_str());
            }
            return 0;
        }
        if (a[0] == "send")
        {
            const Phone* phone = nullptr;
            for (const Phone& x : list)
                if (x.ready && (a.size() > 2 ? x.id == a[2] : !phone))
                    phone = &x;
            if (!phone)
                return fail("телефон не найден; список -- xrsdk phones");
            std::vector<fs::path> made;
            if (!build(p, Target::android, progress, made, error))
                return fail(error);
            for (const fs::path& f : made)
            {
                if (!push_to_phone(phone->id, f, phone_folder(int(p.game)), error))
                    return fail(error);
                printf("%s: %s/%s\n", phone->model.c_str(), phone_folder(int(p.game)).c_str(), path_utf8(f.filename()).c_str());
            }
            return 0;
        }
        if (a[0] == "stage")
        {
            fs::path where;
            if (!stage(p, progress, where, error))
                return fail(error);
            printf("%s\n", path_utf8(where).c_str());
            return 0;
        }
        if (a[0] == "build" && a.size() > 2 && (a[2] == "pc" || a[2] == "android" || a[2] == "both"))
        {
            for (const Target t : { Target::pc, Target::android })
            {
                if ((t == Target::pc && a[2] == "android") || (t == Target::android && a[2] == "pc"))
                    continue;
                std::vector<fs::path> made;
                if (!build(p, t, progress, made, error))
                    return fail(error);
                for (const fs::path& f : made)
                    printf("%s  %s\n", path_utf8(f).c_str(), human_size(fs::file_size(f)).c_str());
            }
            return 0;
        }
        return usage();
    }
    if (a[0] == "spawn" && a.size() > 2 && (a[1] == "unpack" || a[1] == "pack"))
    {
        Project p;
        fs::path file = utf8_path(a[2]);
        if (fs::is_directory(file) && fs::exists(file / "project.xrsdk"))
            file /= "project.xrsdk";
        if (fs::is_directory(file))
            p.base = file;
        else if (!Project::load(file, p, error))
            return fail(error);
        if (p.folder.empty() && a.size() < (a[1] == "pack" ? 5 : 4))
            return usage();
        Vfs vfs;
        vfs.mount(p.base, p.folder, progress);
        SpawnClasses classes;
        if (!classes.load(vfs, error))
            return fail(error);
        const fs::path folder = a.size() > 3 ? utf8_path(a[3]) : p.spawn();
        const fs::path binary = a.size() > 4 ? utf8_path(a[4]) : p.folder.empty() ? fs::path() : p.gamedata() / "spawns" / "all.spawn";
        bytes data, graph;
        vfs.read("game.graph", graph);
        SpawnStats stats;
        if (a[1] == "unpack")
        {
            if (a.size() > 4 ? !read_file(binary, data) : !vfs.read("spawns\\all.spawn", data))
                return fail("не читается all.spawn");
            if (!spawn_unpack(data, graph, classes, folder, stats, error))
                return fail(error);
        }
        else
        {
            std::vector<Issue> issues;
            const bool ok = spawn_pack(folder, graph, classes, &vfs, data, stats, issues);
            size_t bad = 0;
            for (const Issue& i : issues)
            {
                bad += i.level == 2;
                printf("%s %s\n", i.level == 2 ? "ОШИБКА" : "!", describe(i).c_str());
            }
            if (!ok)
                return fail(format("не собрано, ошибок %zu", bad));
            if (!write_file(binary, data, error))
                return fail(error);
            if (stats.scripts && !p.folder.empty() && !connect_scripts(vfs, p, error))
                return fail(error);
        }
        printf("%s: объектов %zu, путей %zu, файлов %zu, не разобрано %zu\n", path_utf8(a[1] == "unpack" ? folder : binary).c_str(), stats.objects, stats.paths, stats.files, stats.raw);
        return 0;
    }
    if (a[0] == "game" || a[0] == "get" || a[0] == "check")
    {
        Vfs vfs;
        vfs.mount(utf8_path(a[1]), {}, progress);
        for (const std::string& p : vfs.problems)
            printf("! %s\n", p.c_str());
        if (a[0] == "game")
        {
            printf("%s\n", game_title(detect_game(utf8_path(a[1]))));
            for (const Source& s : vfs.sources)
                printf("  %7zu  %s\n", s.files, s.title.c_str());
            std::map<std::string, std::pair<size_t, u64>> kinds;
            for (const File& f : vfs.files())
            {
                auto& k = kinds[file_ext(f.path)];
                ++k.first;
                k.second += f.size;
            }
            printf("файлов %zu\n", vfs.files().size());
            for (const auto& [e, k] : kinds)
                if (k.first > 20)
                    printf("  %7zu  %10s  %s\n", k.first, human_size(k.second).c_str(), e.c_str());
            return 0;
        }
        if (a[0] == "get")
        {
            if (a.size() < 4)
                return usage();
            bytes data;
            const fs::path to = utf8_path(a[3]);
            const std::string ext = file_ext(a[3]), name = game_path(a[2]);
            if (name.rfind("levels\\", 0) == 0 && ext == ".obj")
            {
                LevelPaths level;
                Model m;
                if (!vfs.read(name + "\\level", level.level) || !vfs.read(name + "\\level.geom", level.geom))
                    return fail("нет такого уровня: " + name);
                if (!load_level(level, m, error) || !save_obj(to, m, "textures/", error))
                    return fail(error);
                printf("треугольников %u, частей %zu, материалов %zu\n", m.triangles(), m.parts.size(), m.materials.size());
                return 0;
            }
            if (!vfs.read(name, data))
                return fail("нет такого файла: " + name);
            Texture t;
            Model m;
            bytes rgba;
            if (ext == ".png" ? !load_texture(data, t, error) || !t.rgba(0, 0, rgba) || !save_png(to, t.levels[0].w, t.levels[0].h, rgba, error) :
                ext == ".obj" ? !load_ogf(data, m, error) || !save_obj(to, m, "textures/", error) : !write_file(to, data, error))
                return fail(error.empty() ? "не переводится" : error);
            return 0;
        }
        const std::string part = a.size() > 2 ? game_path(a[2]) : "";
        size_t good = 0, bad = 0;
        for (const File& f : vfs.files())
        {
            const std::string ext = file_ext(f.path);
            if ((ext != ".dds" && ext != ".ogf") || f.path.find(part) == std::string::npos)
                continue;
            bytes data;
            Texture t;
            Model m;
            error.clear();
            if (!vfs.read(f, data))
                error = "не читается";
            else if (ext == ".dds" ? load_texture(data, t, error) : load_ogf(data, m, error))
            {
                ++good;
                continue;
            }
            ++bad;
            printf("  %s: %s\n", f.path.c_str(), error.c_str());
        }
        printf("годных %zu, негодных %zu\n", good, bad);
        return 0;
    }
    const auto archive = Archive::open(utf8_path(a[1]), error);
    if (!archive)
        return fail(error);
    if (a[0] == "list")
    {
        const std::string part = a.size() > 2 ? game_path(a[2]) : "";
        u64 real = 0, packed = 0;
        size_t n = 0;
        for (const Entry& e : archive->entries)
        {
            const std::string name = cp1251_to_utf8(e.name);
            if (game_path(name).find(part) == std::string::npos)
                continue;
            printf("%10u %10u  %s\n", e.real, e.packed, name.c_str());
            real += e.real;
            packed += e.packed;
            ++n;
        }
        printf("файлов %zu, %s, в архиве %s; подключается в «%s»\n", n, human_size(real).c_str(), human_size(packed).c_str(), archive->root.c_str());
        return 0;
    }
    if (a[0] == "extract" && a.size() > 2)
    {
        const std::string part = a.size() > 3 ? game_path(a[3]) : "";
        bytes data;
        size_t n = 0;
        for (size_t i = 0; i < archive->entries.size(); ++i)
        {
            const std::string name = cp1251_to_utf8(archive->entries[i].name);
            fs::path p;
            if (game_path(name).find(part) == std::string::npos)
                continue;
            if (!safe_path(name, p))
                return fail("небезопасное имя в архиве: " + name);
            if (!archive->entries[i].real && fs::path(p).extension().empty())
                continue; // запись о папке
            if (!archive->read(i, data))
                return fail("не распаковывается: " + name);
            if (!write_file(utf8_path(a[2]) / p, data, error))
                return fail(error);
            ++n;
        }
        printf("извлечено %zu\n", n);
        return 0;
    }
    if (a[0] == "verify")
    {
        VerifyResult r;
        verify(*archive, progress, r);
        printf("цело %u, без суммы %u, плохих %u\n", r.good, r.no_crc, r.bad);
        for (const std::string& s : r.broken)
            printf("  %s\n", s.c_str());
        return r.bad ? 1 : 0;
    }
    return usage();
}
