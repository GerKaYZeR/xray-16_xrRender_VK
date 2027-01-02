#include "app.h"

#include "scene_editor.h"
#include "import.h"
#include "testground.h"

#include <algorithm>
#include <cstdlib>

namespace xrsdk
{
// ------------------------------------------------------------------------------------------------- задания

Jobs::Jobs() : thread([this] { run(); }) {}

Jobs::~Jobs()
{
    {
        std::scoped_lock guard(lock);
        stop = true;
        progress.cancel = true;
    }
    wake.notify_all();
    thread.join();
}

void Jobs::add(std::string title, Work work, Done done)
{
    {
        std::scoped_lock guard(lock);
        queue.push_back({ std::move(title), std::move(work), std::move(done) });
    }
    ++pending;
    wake.notify_all();
}

std::string Jobs::current() const
{
    std::scoped_lock guard(lock);
    return name;
}

void Jobs::run()
{
    for (;;)
    {
        Job job;
        {
            std::unique_lock guard(lock);
            wake.wait(guard, [&] { return stop || !queue.empty(); });
            if (stop)
                return;
            job = std::move(queue.front());
            queue.pop_front();
            name = job.name;
            progress.done = 0;
            progress.total = 0;
            progress.cancel = false;
        }
        job.work(progress);
        std::scoped_lock guard(lock);
        name.clear();
        finished.push_back(std::move(job));
    }
}

void Jobs::poll()
{
    for (;;)
    {
        Job job;
        {
            std::scoped_lock guard(lock);
            if (finished.empty())
                return;
            job = std::move(finished.front());
            finished.pop_front();
        }
        if (job.done)
            job.done();
        --pending;
    }
}

// ------------------------------------------------------------------------------------------------ текстуры

GLuint upload_texture(const Texture& t, u64* memory)
{
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    static const GLenum compressed[] = { 0, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT,
        GL_COMPRESSED_RED_RGTC1, GL_COMPRESSED_RG_RGTC2 };
    static const bool s3tc = SDL_GL_ExtensionSupported("GL_EXT_texture_compression_s3tc");
    const size_t per_face = t.levels.size() / std::max(t.faces, 1u);
    size_t count = 0;
    for (size_t i = 0; i < per_face; ++i)
    {
        const Level& l = t.levels[i];
        bytes rgba;
        if (t.pixels == Pixels::rgba8 || !s3tc)
        {
            const bytes* data = &l.data;
            if (t.pixels != Pixels::rgba8)
            {
                if (!t.rgba(u32(i), 0, rgba))
                    break;
                data = &rgba;
            }
            glTexImage2D(GL_TEXTURE_2D, GLint(i), GL_RGBA8, GLsizei(l.w), GLsizei(l.h), 0, GL_RGBA, GL_UNSIGNED_BYTE, data->data());
            if (memory)
                *memory += data->size();
        }
        else
        {
            gl::CompressedTexImage2D(GL_TEXTURE_2D, GLint(i), compressed[int(t.pixels)], GLsizei(l.w), GLsizei(l.h), 0, GLsizei(l.data.size()), l.data.data());
            if (memory)
                *memory += l.data.size();
        }
        ++count;
    }
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(std::max<size_t>(count, 1) - 1));
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, count > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    return id;
}

TextureCache::TextureCache(const App& a) : app(a)
{
    const u8 pixels[16] = { 90, 90, 96, 255, 130, 130, 138, 255, 130, 130, 138, 255, 90, 90, 96, 255 };
    glGenTextures(1, &checker);
    glBindTexture(GL_TEXTURE_2D, checker);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    const u8 grey[4] = { 176, 178, 182, 255 };
    glGenTextures(1, &plain);
    glBindTexture(GL_TEXTURE_2D, plain);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, grey);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    thread = std::thread([this] { run(); });
}

TextureCache::~TextureCache()
{
    {
        std::scoped_lock guard(lock);
        stop = true;
    }
    wake.notify_all();
    thread.join();
}

GLuint TextureCache::texture(const std::string& name)
{
    if (name.empty())
        return plain;
    const auto [it, fresh] = ready.try_emplace(name, 0);
    if (fresh)
    {
        std::scoped_lock guard(lock);
        queue.emplace_back(name, generation);
        wake.notify_one();
    }
    return it->second ? it->second : checker;
}

void TextureCache::clear(const std::string& level_folder)
{
    for (const auto& [name, id] : ready)
        if (id)
            glDeleteTextures(1, &id);
    ready.clear();
    missing.clear();
    memory = 0;
    std::scoped_lock guard(lock);
    queue.clear();
    done.clear();
    folder = level_folder;
    ++generation;
}

void TextureCache::retry()
{
    for (const std::string& m : missing)
        ready.erase(m);
    missing.clear();
}

size_t TextureCache::waiting() const
{
    std::scoped_lock guard(lock);
    return queue.size() + done.size();
}

void TextureCache::run()
{
    for (;;)
    {
        std::pair<std::string, u32> want;
        std::string level;
        {
            std::unique_lock guard(lock);
            wake.wait(guard, [&] { return stop || !queue.empty(); });
            if (stop)
                return;
            want = std::move(queue.front());
            queue.pop_front();
            level = folder;
        }
        Loaded l;
        l.name = want.first;
        l.generation = want.second;
        std::shared_ptr<Vfs> vfs;
        {
            std::shared_lock guard(app.vfs_lock);
            vfs = app.vfs;
        }
        bytes file;
        std::string error;
        if (vfs)
        {
            std::shared_lock guard(app.vfs_lock);
            // Как в движке: сначала папка уровня (там земля и карты света), потом общие.
            l.ok = (!level.empty() && vfs->read(level + "\\" + want.first + ".dds", file)) || vfs->read("textures\\" + want.first + ".dds", file);
        }
        l.ok = l.ok && load_texture(file, l.texture, error, true, max_size);
        std::scoped_lock guard(lock);
        done.push_back(std::move(l));
    }
}

void TextureCache::poll()
{
    size_t budget = 24 << 20; // за кадр, чтобы окно не дёргалось
    while (budget)
    {
        Loaded l;
        {
            std::scoped_lock guard(lock);
            if (done.empty())
                return;
            l = std::move(done.front());
            done.pop_front();
            if (l.generation != generation)
                continue;
        }
        if (!l.ok)
        {
            missing.push_back(l.name);
            continue;
        }
        const u64 before = memory;
        ready[l.name] = upload_texture(l.texture, &memory);
        budget -= std::min<size_t>(budget, size_t(memory - before));
    }
}

// ------------------------------------------------------------------------------------------------ редактор

App::~App() = default;

App::App()
{
    jobs.progress.log = [this](const std::string& s) { log(s); };
    cameras[0].axis = Axis::front;
    cameras[1].axis = Axis::side;
    cameras[2].axis = Axis::top;
    cameras[3].axis = Axis::free;
}

void App::log(const std::string& text, int level)
{
    std::scoped_lock guard(log_lock);
    lines.push_back({ level, text });
    if (lines.size() > 20000)
        lines.erase(lines.begin(), lines.begin() + 5000);
}

void App::load_settings()
{
    bytes b;
    Json j;
    std::string error;
    if (!read_file(settings, b) || !Json::parse({ reinterpret_cast<const char*>(b.data()), b.size() }, j, error))
        return;
    for (const Json& r : j["recent"].items())
        recent.push_back(r.string());
}

void App::save_settings()
{
    Json j = Json::object(), list = Json::array();
    for (const std::string& r : recent)
        list.push(r);
    j["recent"] = list;
    const std::string s = j.dump(2);
    std::error_code ec;
    std::string error;
    fs::create_directories(settings.parent_path(), ec);
    write_file(settings, s.data(), s.size(), error);
}

void App::open_game(const fs::path& base, const fs::path& folder)
{
    auto fresh = std::make_shared<Vfs>();
    jobs.add("Читаю файлы игры", [=](Progress& p) { fresh->mount(base, folder, p); },
        [=, this]
        {
            if (fresh->files().empty() && folder.empty())
            {
                log("В папке нет файлов игры: " + path_utf8(base), 2);
                return;
            }
            std::error_code gone;
            if (!base.empty() && !fs::is_directory(base, gone))
                log("Папки игры больше нет: " + path_utf8(base) + ". Видны только файлы проекта, новый путь задаётся в «Проекте»", 1);
            {
                std::unique_lock guard(vfs_lock);
                vfs = fresh;
            }
            project.base = base;
            project.folder = folder;
            if (project.name.empty())
            {
                project.game = detect_game(base);
                project.name = folder.empty() ? "" : path_utf8(folder.filename());
            }
            list_folders();
            ++files_version;
            set_document({});
            problems.clear();
            if (textures)
                textures->clear();
            if (base.empty())
                log(format("Проект «%s»: файлов %zu, сцен %zu", project.name.c_str(), fresh->files().size(), scenes.size()));
            else
                log(format("%s: файлов %zu, источников %zu, уровней %zu", game_title(project.game), fresh->files().size(), fresh->sources.size(), levels.size()));
            for (const std::string& s : fresh->problems)
                log(s, 1);
            const std::string entry = path_utf8(folder.empty() ? base : project.file());
            std::erase(recent, entry);
            recent.insert(recent.begin(), entry);
            if (recent.size() > 40)
                recent.resize(40);
            save_settings();
            if (base.empty() && !scenes.empty()) // своя игра открывается сразу сценой
                open_file(scenes.front());
        });
}

void App::list_folders()
{
    levels.clear();
    scenes.clear();
    for (const File& f : vfs->files())
        if (f.path.rfind("levels\\", 0) == 0 && ends_with(f.path, "\\level.geom"))
            levels.push_back(f.path.substr(0, f.path.size() - 11));
        else if (ends_with(f.path, ".xrscene"))
            scenes.push_back(f.path);
}

bool App::new_project(const Project& p, std::string& error)
{
    if (!create_project(p, error))
        return false;
    open_project(p.file());
    return true;
}

void App::forget(const std::string& path)
{
    std::erase(recent, path);
    save_settings();
    list_recent();
}

void App::list_recent()
{
    cards.clear();
    for (const std::string& r : recent)
    {
        Recent c;
        c.path = r;
        c.project = ends_with(r, ".xrsdk");
        std::error_code ec;
        std::string error;
        Project p;
        const fs::path where = utf8_path(r);
        c.lost = !fs::exists(where, ec);
        if (!c.project)
        {
            c.name = path_utf8(where.filename());
            c.about = c.lost ? "папки больше нет" : std::string("просмотр, ") + game_title(detect_game(where));
        }
        else if (Project::load(where, p, error))
        {
            c.name = p.name;
            c.about = p.own() ? "своя игра" : std::string("мод: ") + game_title(p.game);
        }
        else
        {
            c.name = path_utf8(where.parent_path().filename());
            c.about = c.lost ? "проекта здесь больше нет" : "не открывается: " + error;
        }
        cards.push_back(std::move(c));
    }
}

void App::new_scene(const std::string& name)
{
    const std::string file = "scenes\\" + asset_name(name) + ".xrscene";
    fs::path where;
    std::string error;
    std::error_code ec;
    if (project.folder.empty() || !inside(project.gamedata(), file, where))
        return;
    if (fs::exists(where, ec))
        log("Такая сцена уже есть: " + file, 1);
    else if (!Scene::sample().save(where, error))
    {
        log(error, 2);
        return;
    }
    rescan();
    open_file(file);
}

void App::import_files(const std::vector<std::string>& files, const ImportOptions& options)
{
    if (project.folder.empty() || files.empty())
    {
        log("Чтобы добавить свои файлы, нужен проект", 1);
        return;
    }
    const fs::path to = project.gamedata();
    auto made = std::make_shared<std::vector<std::string>>();
    auto errors = std::make_shared<std::vector<std::string>>();
    jobs.add("Импорт", [=](Progress& p)
        {
            p.total = files.size();
            for (const std::string& f : files)
            {
                if (p.cancel)
                    break;
                std::string error;
                ImportOptions o = options;
                o.cancel = &p.cancel;
                if (!import_file(utf8_path(f), to, o, *made, error))
                    errors->push_back(error);
                ++p.done;
            }
        },
        [=, this]
        {
            for (const std::string& m : *made)
                log("Импорт: " + m);
            for (const std::string& e : *errors)
                log(e, 2);
            rescan();
            if (!made->empty() && doc.kind != DocKind::scene && !doc.dirty)
                open_file(made->back()); // последняя -- сама модель, картинки идут перед ней
        });
}

// all.spawn: чей лежит в проекте, тот и распаковываем, иначе -- из игры.
void App::spawn_unpack()
{
    if (!vfs || project.folder.empty())
        return;
    const Project p = project;
    const auto files = vfs;
    auto error = std::make_shared<std::string>();
    auto stats = std::make_shared<SpawnStats>();
    jobs.add("Распаковываю all.spawn", [=, this](Progress&)
        {
            std::shared_lock guard(vfs_lock);
            bytes data, graph;
            SpawnClasses classes;
            if (!files->read("spawns\\all.spawn", data))
            {
                *error = "в игре нет all.spawn";
                return;
            }
            files->read("game.graph", graph);
            if (classes.load(*files, *error))
                xrsdk::spawn_unpack(data, graph, classes, p.spawn(), *stats, *error);
        },
        [=, this]
        {
            if (!error->empty())
                log("Спаун: " + *error, 2);
            else
                log(format("Спаун распакован в %s: объектов %zu, путей %zu, файлов %zu", path_utf8(p.spawn()).c_str(), stats->objects, stats->paths, stats->files));
            ++files_version;
        });
}

void App::spawn_pack()
{
    if (!vfs || project.folder.empty())
        return;
    const Project p = project;
    const auto files = vfs;
    auto issues = std::make_shared<std::vector<Issue>>();
    auto error = std::make_shared<std::string>();
    auto stats = std::make_shared<SpawnStats>();
    jobs.add("Собираю all.spawn", [=, this](Progress&)
        {
            std::shared_lock guard(vfs_lock);
            bytes data, graph;
            SpawnClasses classes;
            files->read("game.graph", graph);
            if (!classes.load(*files, *error))
                return;
            if (!xrsdk::spawn_pack(p.spawn(), graph, classes, files.get(), data, *stats, *issues))
                *error = "не собран, ошибки — во вкладке «Проверка»";
            else if (write_file(p.gamedata() / "spawns" / "all.spawn", data, *error) && stats->scripts)
                connect_scripts(*files, p, *error);
        },
        [=, this]
        {
            problems.clear();
            for (const Issue& i : *issues)
                problems.push_back((i.level == 2 ? "ОШИБКА " : "") + describe(i));
            if (!error->empty())
                log("Спаун: " + *error, 2);
            else
                log(format("all.spawn собран: объектов %zu, путей %zu, замечаний %zu. Действует с новой игры", stats->objects, stats->paths, issues->size()));
            rescan();
        });
}

void App::open_project(const fs::path& file)
{
    std::string error;
    Project p;
    if (!Project::load(file, p, error))
    {
        log(error, 2);
        return;
    }
    project = p;
    open_game(p.base, p.folder);
}

void App::rescan()
{
    if (!vfs || project.folder.empty())
        return;
    std::unique_lock guard(vfs_lock);
    vfs->rescan_project();
    guard.unlock();
    list_folders();
    ++files_version;
    if (textures)
        textures->retry();
    if (scene)
        scene->reload();
}

static bool looks_text(const bytes& b)
{
    const size_t n = std::min<size_t>(b.size(), 4096);
    size_t odd = 0;
    for (size_t i = 0; i < n; ++i)
        odd += b[i] == 0 || (b[i] < 32 && b[i] != '\n' && b[i] != '\r' && b[i] != '\t');
    return n && odd * 100 < n;
}

void App::set_document(Document d)
{
    if (preview)
        glDeleteTextures(1, &preview);
    preview = 0;
    doc = std::move(d);
    ++document;
    view.only_material = -1;
    if (!doc.error.empty())
        log(doc.path + ": " + doc.error, 2);
    if (doc.kind == DocKind::texture)
    {
        preview = upload_texture(doc.texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    }
    scene.reset();
    viewer.lit = false;
    viewer.least_range = 10;
    viewer.marked.clear();
    if (doc.kind != DocKind::model && doc.kind != DocKind::scene)
        viewer.set_model(nullptr);
    if (doc.kind == DocKind::scene)
    {
        textures->clear();
        scene = std::make_unique<SceneEditor>(*this, std::move(doc.scene));
    }
    if (doc.kind == DocKind::model)
    {
        textures->clear(doc.data.empty() ? doc.path : ""); // у уровня одного файла нет
        viewer.set_model(doc.model);
        for (Camera& c : cameras)
            c.frame(doc.model->box);
    }
}

void App::open_file(const std::string& path)
{
    if (!vfs)
        return;
    auto d = std::make_shared<Document>();
    const auto files = vfs;
    jobs.add("Открываю " + file_name(path), [=, this](Progress&)
        {
            std::shared_lock guard(vfs_lock);
            d->path = path;
            const File* f = files->find(path);
            if (!f || !files->read(*f, d->data))
            {
                d->error = "не читается";
                return;
            }
            d->versions.emplace_back(f->source, d->data.size());
            for (size_t i = f->hidden.size(); i-- > 0;)
            {
                bytes b;
                d->versions.emplace_back(f->hidden[i], files->read_from(*f, f->hidden[i], b) ? b.size() : 0);
            }
            const std::string ext = file_ext(path);
            if (ext == ".dds")
            {
                d->kind = load_texture(d->data, d->texture, d->error) ? DocKind::texture : DocKind::binary;
            }
            else if (ext == ".ogf")
            {
                auto m = std::make_shared<Model>();
                d->kind = load_ogf(d->data, *m, d->error) ? DocKind::model : DocKind::binary;
                d->model = m;
            }
            else if (ext == ".xrscene" && Scene::parse({ reinterpret_cast<const char*>(d->data.data()), d->data.size() }, d->scene, d->error))
                d->kind = DocKind::scene;
            else if (looks_text(d->data) || d->data.empty())
            {
                d->kind = DocKind::text;
                d->too_big = d->data.size() > 4 << 20;
                d->text = cp1251_to_utf8({ reinterpret_cast<const char*>(d->data.data()), std::min<size_t>(d->data.size(), 4 << 20) });
                std::erase(d->text, '\r');
            }
            else
                d->kind = DocKind::binary;
        },
        [=, this] { set_document(std::move(*d)); });
}

void App::open_level(const std::string& folder)
{
    if (!vfs)
        return;
    auto d = std::make_shared<Document>();
    const auto files = vfs;
    jobs.add("Открываю уровень " + file_name(folder), [=, this](Progress& p)
        {
            d->path = folder;
            LevelPaths in;
            auto m = std::make_shared<Model>();
            {
                std::shared_lock guard(vfs_lock);
                p.total = 3;
                if (!files->read(folder + "\\level", in.level) || !files->read(folder + "\\level.geom", in.geom))
                {
                    d->error = "не читаются файлы уровня";
                    return;
                }
            }
            p.done = 1;
            if (load_level(in, *m, d->error))
            {
                d->kind = DocKind::model;
                d->model = m;
            }
            p.done = 3;
        },
        [=, this] { set_document(std::move(*d)); });
}

void App::take_to_project(const std::string& path)
{
    if (!vfs || project.folder.empty())
    {
        log("Сначала создайте проект: править файлы самой игры нельзя", 1);
        return;
    }
    fs::path where;
    std::string error;
    bool ok;
    {
        std::shared_lock guard(vfs_lock);
        const File* f = vfs->find(path);
        ok = f && take(*vfs, project, *f, where, error);
    }
    if (!ok)
        log(error, 2);
    else
    {
        log("В проекте: " + path_utf8(where));
        rescan();
    }
}

void App::save_document()
{
    if (doc.kind == DocKind::scene && scene)
    {
        fs::path to;
        std::string why;
        if (project.folder.empty() || !inside(project.gamedata(), doc.path, to))
            log("Сцена сохраняется только в проект", 2);
        else if (!scene->scene.save(to, why))
            log(why, 2);
        else
        {
            doc.dirty = false;
            log("Сохранено: " + path_utf8(to));
        }
        return;
    }
    if (doc.kind != DocKind::text || doc.too_big)
        return;
    if (project.folder.empty())
    {
        log("Сначала создайте проект: править файлы самой игры нельзя", 1);
        return;
    }
    fs::path where;
    std::string error;
    if (!inside(project.gamedata(), doc.path, where))
    {
        log("Этот файл лежит вне gamedata, сохранить его в проект нельзя", 2);
        return;
    }
    // Концы строк -- как были в исходном файле.
    const bool crlf = doc.data.empty() || std::search(doc.data.begin(), doc.data.end(), "\r\n", "\r\n" + 2) != doc.data.end();
    std::string out;
    for (const char c : utf8_to_cp1251(doc.text))
    {
        if (c == '\n' && crlf)
            out += '\r';
        out += c;
    }
    if (!write_file(where, out.data(), out.size(), error))
    {
        log(error, 2);
        return;
    }
    doc.data.assign(out.begin(), out.end());
    doc.dirty = false;
    log("Сохранено: " + path_utf8(where));
    rescan();
}

void App::export_document(const fs::path& to)
{
    std::string error;
    const std::string ext = lower(path_utf8(to.extension()));
    bool ok;
    bytes rgba;
    if (doc.kind == DocKind::texture && ext == ".png")
        ok = doc.texture.rgba(0, 0, rgba) && save_png(to, doc.texture.levels[0].w, doc.texture.levels[0].h, rgba, error);
    else if (doc.kind == DocKind::model && ext == ".obj")
        ok = save_obj(to, *doc.model, "textures/", error);
    else
        ok = write_file(to, doc.data, error);
    log(ok ? "Сохранено: " + path_utf8(to) : "Не получилось сохранить: " + error, ok ? 0 : 2);
}

void App::check_files(const std::string& folder)
{
    if (!vfs)
        return;
    auto bad = std::make_shared<std::vector<std::string>>();
    auto good = std::make_shared<size_t>(0);
    const auto files = vfs;
    jobs.add("Проверяю текстуры и модели", [=, this](Progress& p)
        {
            std::shared_lock guard(vfs_lock);
            std::vector<const File*> list;
            for (size_t i = files->first_in(folder); i < files->files().size() && files->files()[i].path.rfind(folder, 0) == 0; ++i)
                if (const std::string ext = file_ext(files->files()[i].path); ext == ".dds" || ext == ".ogf")
                    list.push_back(&files->files()[i]);
            p.total = list.size();
            for (const File* f : list)
            {
                if (p.cancel)
                    break;
                bytes b;
                std::string error;
                Texture t;
                Model m;
                if (!files->read(*f, b))
                    error = "не читается";
                else if (file_ext(f->path) == ".dds")
                    load_texture(b, t, error);
                else if (load_ogf(b, m, error))
                {
                    for (const Material& k : m.materials)
                        if (!k.texture.empty() && !files->find("textures\\" + k.texture + ".dds"))
                            error = "нет текстуры " + k.texture;
                }
                ++p.done;
                if (error.empty())
                    ++*good;
                else
                    bad->push_back(f->path + ": " + error);
            }
        },
        [=, this]
        {
            problems = *bad;
            log(format("Проверка: годных %zu, с замечаниями %zu", *good, bad->size()), bad->empty() ? 0 : 1);
        });
}

void App::build(Target target)
{
    if (project.folder.empty())
    {
        log("Сначала создайте проект", 1);
        return;
    }
    const Project p = project;
    auto made = std::make_shared<std::vector<fs::path>>();
    auto error = std::make_shared<std::string>();
    jobs.add(target == Target::pc ? "Собираю мод для ПК" : "Собираю мод для Android", [=](Progress& progress) { xrsdk::build(p, target, progress, *made, *error); },
        [=, this]
        {
            for (const fs::path& f : *made)
            {
                std::error_code ec;
                log("Готово: " + path_utf8(f) + ", " + human_size(fs::file_size(f, ec)));
            }
            if (!error->empty())
                log(*error, 2);
        });
}

void App::find_phones()
{
    auto list = std::make_shared<std::vector<Phone>>();
    auto error = std::make_shared<std::string>();
    jobs.add("Ищу телефоны", [=](Progress&) { xrsdk::phones(*list, *error); },
        [=, this]
        {
            phones = *list;
            if (!error->empty())
                log(*error, 2);
            else if (phones.empty())
                log("Телефонов нет: включите на телефоне «Отладку по USB» и подключите его", 1);
            for (const Phone& p : phones)
                log(p.ready ? "Телефон: " + p.model : "Телефон " + p.id + ": разрешите отладку на его экране", p.ready ? 0 : 1);
        });
}

void App::send_to_phone(const Phone& phone)
{
    const Project p = project;
    auto error = std::make_shared<std::string>();
    auto sent = std::make_shared<int>(0);
    jobs.add("Отправляю мод на " + phone.model, [=](Progress& progress)
        {
            std::vector<fs::path> made;
            if (!xrsdk::build(p, Target::android, progress, made, *error))
                return;
            const std::string to = phone_folder(int(p.game));
            for (const fs::path& f : made)
                if (push_to_phone(phone.id, f, to, *error, &progress.cancel))
                    ++*sent;
                else
                    return;
        },
        [=, this]
        {
            if (!error->empty())
                log(*error, 2);
            else
                log(format("Мод на телефоне, файлов %d. Включите моды в лаунчере", *sent));
        });
}

void App::add_testground()
{
    const fs::path to = project.gamedata();
    auto error = std::make_shared<std::string>();
    jobs.add("Полигон шейдеров", [=](Progress&) { write_testground(to, *error); },
        [=, this]
        {
            if (!error->empty())
            {
                log(*error, 2);
                return;
            }
            rescan();
            if (!doc.dirty)
                open_file("scenes\\poligon.xrscene");
            log("Полигон готов: F5 запускает его в движке");
        });
}

// Что запускать и собирать в игру.
bool App::start_scene(Scene& scene_now, std::string& name)
{
    // Запускается то, что открыто, даже несохранённое; иначе -- главная сцена.
    std::string why;
    name = "main";
    if (scene)
    {
        scene_now = scene->scene;
        name = asset_name(path_utf8(utf8_path(file_name(doc.path)).stem()));
    }
    else if (bytes text; !read_file(project.gamedata() / "scenes/main.xrscene", text) ||
        !Scene::parse({ reinterpret_cast<const char*>(text.data()), text.size() }, scene_now, why))
    {
        log("Нет сцены scenes/main.xrscene: откройте свою сцену и запустите её", 1);
        return false;
    }
    return true;
}

void App::export_game()
{
    Scene scene_now;
    std::string name;
    if (!start_scene(scene_now, name))
        return;
    const Project own = project;
    auto problem = std::make_shared<std::string>();
    auto place = std::make_shared<fs::path>();
    jobs.add("Собираю игру", [=](Progress& progress) { xrsdk::export_game(own, scene_now, name, progress, *place, *problem); },
        [=, this]
        {
            if (problem->empty())
                log("Игра готова: " + path_utf8(*place));
            else
                log(*problem, 2);
        });
}

void App::launch()
{
    if (!project.folder.empty() && project.own())
    {
        Scene scene_now;
        std::string name;
        if (!start_scene(scene_now, name))
            return;
        const Project own = project;
        auto problem = std::make_shared<std::string>();
        auto place = std::make_shared<fs::path>();
        jobs.add("Собираю сцену", [=](Progress& progress) { stage_scene(own, scene_now, name, progress, *place, *problem); },
            [=, this]
            {
                if (problem->empty() && start_detached(scene_arguments(own, name), *place, *problem))
                    log("Сцена " + name + " запущена в движке. Летать: W A S D, мышь; выход -- Esc");
                else
                    log(*problem, 2);
            });
        return;
    }
    if (project.folder.empty() || project.engine.empty())
    {
        log("Для запуска нужен проект и путь к движку (xr_3da) в его настройках", 1);
        return;
    }
    const Project p = project;
    auto error = std::make_shared<std::string>();
    auto where = std::make_shared<fs::path>();
    jobs.add("Готовлю запуск", [=](Progress& progress) { stage(p, progress, *where, *error); },
        [=, this]
        {
            if (!error->empty())
            {
                log(*error, 2);
                return;
            }
            std::vector<std::string> args{ path_utf8(p.engine), "-nointro" };
            std::string one;
            for (const char c : p.launch + " ")
                if (c == ' ')
                {
                    if (!one.empty())
                        args.push_back(one);
                    one.clear();
                }
                else
                    one += c;
            if (start_detached(args, *where, *error))
                log("Игра запущена из " + path_utf8(*where));
            else
                log(*error, 2);
        });
}
} // namespace xrsdk
