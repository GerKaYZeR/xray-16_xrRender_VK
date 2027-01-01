#include "hands.h"
#include "ini.h"

#include <algorithm>

namespace xrsdk
{
static const char* group_title(const std::string& g)
{
    static const std::map<std::string, const char*> names = { { "stalkers", "Люди" }, { "monsters", "Звери" }, { "weapons", "Оружие" }, { "ammo", "Патроны" }, { "outfit", "Броня" },
        { "food and drugs", "Еда и аптечки" }, { "equipment", "Приборы" }, { "devices", "Приборы" }, { "artifacts", "Артефакты" }, { "artefacts", "Артефакты" }, { "physics", "Предметы" },
        { "dynamic_objects", "Предметы" }, { "objects", "Предметы" }, { "quest items", "Сюжетные вещи" }, { "quest_items", "Сюжетные вещи" }, { "vehicles", "Техника" }, { "vehicle", "Техника" } };
    const auto f = names.find(g);
    return f == names.end() ? "Прочее" : f->second;
}

// Названия вещей по-русски: <string id="..."><text>...</text>.
static std::unordered_map<std::string, std::string> read_names(const Vfs& vfs)
{
    std::unordered_map<std::string, std::string> r;
    for (const std::string folder : { "configs\\text\\rus\\", "config\\text\\rus\\" })
        for (size_t i = vfs.first_in(folder); i < vfs.files().size() && vfs.files()[i].path.rfind(folder, 0) == 0; ++i)
        {
            bytes b;
            if (!ends_with(vfs.files()[i].path, ".xml") || !vfs.read(vfs.files()[i], b))
                continue;
            const std::string_view t(reinterpret_cast<const char*>(b.data()), b.size());
            for (size_t at = 0; (at = t.find("<string id=\"", at)) != std::string_view::npos;)
            {
                at += 12;
                const size_t q = t.find('"', at), a = t.find("<text>", q), z = t.find("</text>", a);
                if (q == std::string_view::npos || a == std::string_view::npos || z == std::string_view::npos)
                    break;
                r.emplace(lower(t.substr(at, q - at)), cp1251_to_utf8(t.substr(a + 6, z - a - 6)));
                at = z;
            }
        }
    return r;
}

static std::string stem(const std::string& path)
{
    const std::string n = file_name(path);
    return n.substr(0, n.rfind('.'));
}

// meshes\\dynamics\\box\\part\\... -> «Вещи: box»
static std::string folder_title(const std::string& path)
{
    const size_t from = path.find('\\', 7) + 1, to = path.find('\\', from);
    return to == std::string::npos ? "Вещи" : "Вещи: " + path.substr(from, to - from);
}

static std::vector<Thing> collect(const Vfs& vfs, bool level, bool own, Progress& progress)
{
    std::vector<Thing> mine, game, solid;
    const auto& files = vfs.files();
    const u32 project = !vfs.sources.empty() && vfs.sources.back().project ? u32(vfs.sources.size() - 1) : ~0u;
    if (!level)
    {
        for (const auto& [title, model] : { std::pair{ "Ящик", "primitive:box" }, { "Шар", "primitive:sphere" }, { "Цилиндр", "primitive:cylinder" }, { "Плоскость", "primitive:plane" } })
            mine.push_back({ title, "Заготовки", "", model });
        mine.push_back({ "Лампа", "Заготовки", "", "light" });
    }
    const size_t from = vfs.first_in("meshes\\");
    for (size_t i = from; i < files.size() && files[i].path.rfind("meshes\\", 0) == 0 && !progress.cancel; ++i)
    {
        const std::string& p = files[i].path;
        const bool ours = files[i].source == project, prop = p.rfind("meshes\\dynamics\\", 0) == 0 || p.rfind("meshes\\physics\\", 0) == 0;
        if (!ends_with(p, ".ogf") || (!ours && !prop))
            continue;
        Model m;
        bytes b;
        std::string error;
        if (level && (!vfs.read(files[i], b) || !load_ogf(b, m, error) || !m.solid))
            continue; // без физики на уровне стоять не может
        if (ours)
            mine.push_back({ stem(p), level ? "Мои предметы" : "Мои модели", "physic_object", p });
        else
            solid.push_back({ stem(p), folder_title(p), "physic_object", p });
    }
    if (level && !own)
    {
        Ini ini;
        for (const char* p : { "configs\\system.ltx", "config\\system.ltx" })
            if (vfs.find(p))
                ini.load(vfs, p);
        const auto names = read_names(vfs);
        for (const IniSection& s : ini.all())
        {
            const auto own_key = std::find_if(s.keys.begin(), s.keys.end(), [](const auto& k) { return k.first == "$spawn"; });
            const std::string* visual = ini.value(s.name, "visual");
            if (own_key == s.keys.end() || !visual || visual->empty() || s.name == "physic_object" || s.name.rfind("mp_", 0) == 0)
                continue;
            std::string where = cp1251_to_utf8(own_key->second);
            std::erase(where, '"');
            where = trim(where);
            std::string model = game_path("meshes\\" + trim(*visual));
            if (!ends_with(model, ".ogf"))
                model += ".ogf";
            if (!vfs.find(model))
                continue;
            std::string title;
            if (const std::string* n = ini.value(s.name, "inv_name"))
                if (const auto f = names.find(lower(trim(*n))); f != names.end())
                    title = f->second;
            const size_t slash = where.find_first_of("\\/");
            game.push_back({ title.empty() ? s.name : title, group_title(lower(trim(where.substr(0, slash)))), s.name, model });
        }
    }
    const auto order = [](const Thing& a, const Thing& b) { return a.group != b.group ? a.group < b.group : a.title < b.title; };
    std::stable_sort(game.begin(), game.end(), order);
    std::stable_sort(solid.begin(), solid.end(), order);
    mine.insert(mine.end(), game.begin(), game.end());
    mine.insert(mine.end(), solid.begin(), solid.end());
    return mine;
}

Catalog::~Catalog()
{
    for (const auto& [key, i] : icons)
        if (i.texture)
            glDeleteTextures(1, &i.texture);
}

void Catalog::need(bool level)
{
    if (!app.vfs || asked || (built && version == app.files_version && for_level == level))
        return;
    asked = true;
    version = app.files_version;
    for_level = level;
    auto found = std::make_shared<std::vector<Thing>>();
    const auto files = app.vfs;
    const bool own = app.project.own();
    app.jobs.add("Собираю инвентарь", [=, this](Progress& p)
        {
            std::shared_lock guard(app.vfs_lock);
            *found = collect(*files, level, own, p);
        },
        [=, this]
        {
            asked = false;
            built = true;
            list = std::move(*found);
            groups.clear();
            for (const Thing& t : list)
                if (std::find(groups.begin(), groups.end(), t.group) == groups.end())
                    groups.push_back(t.group);
            for (auto& [key, i] : icons) // модель могла смениться
                if (i.broken)
                    i = {};
        });
}

GLuint Catalog::icon(const Thing& t)
{
    if (t.model == "light")
        return 0;
    Icon& i = icons[t.model];
    if (!i.settled && !i.broken && std::find(queue.begin(), queue.end(), t.model) == queue.end())
        queue.push_back(t.model);
    return i.texture;
}

void Catalog::poll()
{
    if (queue.empty() || !app.vfs)
        return;
    std::string error;
    if (!viewer)
    {
        viewer = std::make_unique<Viewer>();
        viewer->init(error);
        textures = std::make_unique<TextureCache>(app);
        textures->max_size = 128;
    }
    textures->poll();
    const std::string key = queue.front();
    Icon& i = icons[key];
    Camera camera;
    ViewOptions options;
    options.grid = false;
    const auto draw = [&]
    {
        camera.frame(viewer->model()->box);
        camera.yaw = -2.5f;
        camera.look(0, 0);
        viewer->render(0, 96, 96, camera, options, *textures);
    };
    if (!viewer->model())
    {
        auto m = std::make_shared<Model>();
        bytes b;
        bool good;
        if (key.rfind("primitive:", 0) == 0)
        {
            *m = primitive(key.substr(10), 1);
            good = true;
        }
        else
        {
            std::shared_lock guard(app.vfs_lock);
            good = app.vfs->read(key, b) && load_ogf(b, *m, error);
        }
        if (!good || m->parts.empty() || !m->box.valid())
        {
            i.broken = true;
            queue.pop_front();
            return;
        }
        viewer->set_model(m);
        draw(); // текстуры попрошены, картинка -- когда придут
        return;
    }
    if (textures->waiting())
        return;
    draw();
    i.texture = viewer->snapshot(0);
    i.settled = true;
    viewer->set_model(nullptr);
    queue.pop_front();
    if (textures->memory > u64(48) << 20)
        textures->clear();
}
} // namespace xrsdk
