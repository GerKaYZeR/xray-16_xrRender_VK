#include "spawn_panel.h"

#include "panels.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace xrsdk
{
static std::string level_of_document(const App& app)
{
    return app.doc.kind == DocKind::model && app.doc.path.rfind("levels\\", 0) == 0 ? file_name(app.doc.path) : std::string();
}

void SpawnPanel::load()
{
    version = app.files_version;
    const std::string kept = current >= 0 && size_t(current) < list.size() ? files[list[size_t(current)].file].name + "/" + list[size_t(current)].id : "";
    const std::string text = edited, was = origin;
    folder = app.project.folder.empty() ? fs::path() : app.project.spawn();
    files.clear();
    list.clear();
    std::error_code ec;
    if (folder.empty() || !fs::is_directory(folder, ec))
    {
        current = -1;
        past.clear();
        return;
    }
    std::vector<fs::path> names;
    for (const auto& e : fs::directory_iterator(folder, ec))
        if (const std::string n = path_utf8(e.path().filename()); n.rfind("alife_", 0) == 0 && ends_with(n, ".ltx"))
            names.push_back(e.path());
    std::sort(names.begin(), names.end());
    for (const fs::path& p : names)
    {
        bytes b;
        if (!read_file(p, b))
            continue;
        const std::string n = path_utf8(p.filename());
        files.push_back({ n, n.substr(6, n.size() - 10), std::string(b.begin(), b.end()) });
    }
    current = -1;
    scan();
    for (size_t i = 0; i < list.size() && !kept.empty(); ++i)
        if (files[list[i].file].name + "/" + list[i].id == kept)
        {
            select(int(i));
            if (text != was && origin == was)
                edited = text; // недописанное переживает перечитывание
            break;
        }
}

void SpawnPanel::scan()
{
    const std::string keep = current >= 0 && size_t(current) < list.size() ? files[list[size_t(current)].file].name + list[size_t(current)].id : "";
    list.clear();
    for (u32 f = 0; f < files.size(); ++f)
    {
        const std::string& t = files[f].text;
        bool verbatim = false, custom = false; // внутри <<END ... END: там тоже бывают [секции]
        for (size_t at = 0; at < t.size();)
        {
            const size_t end = std::min(t.find('\n', at), t.size());
            std::string_view line(&t[at], end - at);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.remove_suffix(1);
            if (verbatim)
            {
                verbatim = line != "END";
                if (verbatim && custom)
                    list.back().data += std::string(line) + "\n";
            }
            else if (!line.empty() && line[0] == '[')
            {
                if (!list.empty() && list.back().file == f)
                    list.back().to = at;
                const size_t close = line.find(']');
                Entry e;
                e.file = f;
                e.from = at;
                e.to = t.size();
                e.id = std::string(line.substr(1, close == std::string_view::npos ? close : close - 1));
                list.push_back(std::move(e));
            }
            else if (line.size() > 5 && line.substr(line.size() - 5) == "<<END")
            {
                verbatim = true;
                custom = line.rfind("custom_data =", 0) == 0 && !list.empty() && list.back().file == f;
            }
            else if (!list.empty() && list.back().file == f)
            {
                Entry& e = list.back();
                const auto value = [&](std::string_view key) { return line.substr(0, key.size()) == key ? trim(line.substr(key.size())) : std::string(); };
                if (std::string v = value("section_name ="); !v.empty())
                    e.section = v;
                else if (v = value("name ="); !v.empty())
                    e.name = cp1251_to_utf8(v);
                else if (v = value("visual_name ="); !v.empty())
                    e.visual = v;
                else if (v = value("custom_data ="); !v.empty())
                    e.data = v;
                else if (v = value("direction ="); !v.empty())
                    std::sscanf(v.c_str(), "%f , %f , %f", &e.direction[0], &e.direction[1], &e.direction[2]);
                else if (v = value("position ="); !v.empty())
                    e.placed = std::sscanf(v.c_str(), "%f , %f , %f", &e.position[0], &e.position[1], &e.position[2]) == 3;
            }
            at = end + 1;
        }
    }
    for (Entry& e : list)
        e.script = script_of(e.data);
    dirty = true;
    current = -1;
    for (size_t i = 0; i < list.size() && !keep.empty(); ++i)
        if (files[list[i].file].name + list[i].id == keep)
            current = int(i);
    listed_filter = "?";
}

void SpawnPanel::select(int i)
{
    current = i;
    scroll = true;
    if (i < 0)
        return;
    const Entry& e = list[size_t(i)];
    origin = cp1251_to_utf8(std::string_view(files[e.file].text).substr(e.from, e.to - e.from));
    std::erase(origin, '\r');
    while (!origin.empty() && origin.back() == '\n')
        origin.pop_back();
    edited = origin;
}

void SpawnPanel::change(u32 f, const std::string& text, const std::string& id)
{
    std::string error;
    if (!write_file(folder / utf8_path(files[f].name), text.data(), text.size(), error))
    {
        app.log(error, 2);
        return;
    }
    past.emplace_back(f, std::move(files[f].text));
    if (past.size() > 20)
        past.erase(past.begin());
    files[f].text = text;
    scan();
    select(-1);
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].file == f && list[i].id == id)
            select(int(i));
}

void SpawnPanel::undo()
{
    if (past.empty())
        return;
    const auto [f, text] = std::move(past.back());
    past.pop_back();
    std::string error;
    if (!write_file(folder / utf8_path(files[f].name), text.data(), text.size(), error))
    {
        app.log(error, 2);
        return;
    }
    files[f].text = text;
    scan();
    select(current);
}

bool SpawnPanel::flush()
{
    if (current < 0 || edited == origin)
        return true;
    const Entry e = list[size_t(current)];
    const size_t close = edited.find(']');
    if (edited.empty() || edited[0] != '[' || close == std::string::npos || close < 2)
    {
        app.log("Первая строка объекта — его номер в скобках: [" + e.id + "]", 1);
        return false;
    }
    std::string body;
    for (const char c : utf8_to_cp1251(edited) + "\n\n")
        body += c == '\n' ? std::string("\r\n") : std::string(1, c);
    const std::string& t = files[e.file].text;
    change(e.file, t.substr(0, e.from) + body + t.substr(e.to), utf8_to_cp1251(edited.substr(1, close - 1)));
    return true;
}

// Секция объекта с новым местом. Клетка и вершина графа -- auto: их по координатам найдёт сборка.
std::string SpawnPanel::moved(const Entry& e, const float* to, const float* direction, bool copy) const
{
    const std::string was = files[e.file].text.substr(e.from, e.to - e.from);
    std::string fresh_id, fresh_name;
    if (copy)
        for (int n = 1;; ++n)
        {
            fresh_name = utf8_to_cp1251(e.name) + format("_%d", n);
            fresh_id = "+" + fresh_name;
            if (std::none_of(list.begin(), list.end(), [&](const Entry& x) { return x.name == cp1251_to_utf8(fresh_name) || x.id == fresh_id; }))
                break;
        }
    std::string out;
    bool verbatim = false;
    for (size_t at = 0; at < was.size();)
    {
        const size_t end = std::min(was.find('\n', at), was.size() - 1) + 1;
        std::string line = was.substr(at, end - at);
        at = end;
        const std::string plain = trim(line);
        if (verbatim)
            verbatim = plain != "END";
        else if (ends_with(plain, "<<END"))
            verbatim = true;
        else if (copy && !plain.empty() && plain[0] == '[')
            line = "[" + fresh_id + "]\r\n";
        else if (copy && plain.rfind("name =", 0) == 0)
            line = "name = " + fresh_name + "\r\n";
        else if (plain.rfind("position =", 0) == 0)
            line = format("position = %.3f, %.3f, %.3f\r\n", to[0], to[1], to[2]) + (direction ? format("direction = %.5f, %.5f, %.5f\r\n", direction[0], direction[1], direction[2]) : "");
        else if (direction && plain.rfind("direction =", 0) == 0)
            continue;
        else if (plain.rfind("level_vertex_id =", 0) == 0)
            line = "level_vertex_id = auto\r\n";
        else if (plain.rfind("game_vertex_id =", 0) == 0)
            line = "game_vertex_id = auto\r\n";
        else if (plain.rfind("distance =", 0) == 0 || plain.rfind("upd:position =", 0) == 0 || (copy && (plain.rfind("story_id =", 0) == 0 || plain.rfind("spawn_story_id =", 0) == 0)))
            continue; // номер в сюжете у двух объектов разом -- вылет
        out += line;
    }
    return out;
}

// ---------------------------------------------------------------------------------------------------- панель

void SpawnPanel::draw()
{
    if (version != app.files_version || folder != (app.project.folder.empty() ? fs::path() : app.project.spawn()))
        load();
    if (!ImGui::Begin("Спаун"))
    {
        ImGui::End();
        return;
    }
    if (app.project.folder.empty() || app.project.own())
    {
        ImGui::TextWrapped("Спаун — всё, что стоит на уровнях Сталкера: люди, звери, предметы, зоны. Он есть у мода.");
        ImGui::End();
        return;
    }
    if (files.empty())
    {
        ImGui::TextWrapped("all.spawn — всё, что стоит на уровнях: люди, звери, предметы, зоны. Распакуйте его в текст, правьте здесь или в любом редакторе и соберите обратно.");
        ImGui::BeginDisabled(app.jobs.busy());
        if (ImGui::Button("Распаковать all.spawn"))
            app.spawn_unpack();
        ImGui::EndDisabled();
        ImGui::End();
        return;
    }
    const std::string level = level_of_document(app);
    ImGui::BeginDisabled(app.jobs.busy());
    if (ImGui::Button("Собрать all.spawn") && flush())
        app.spawn_pack();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(past.empty());
    if (ImGui::Button("Отменить"))
        undo();
    ImGui::EndDisabled();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##поиск", "поиск: имя, секция или номер", filter.data(), filter.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &filter);
    if (!level.empty())
    {
        ImGui::Checkbox("Только открытый уровень", &here_only);
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 9);
        ImGui::SliderFloat("метров вокруг##видно", &reach, 10, 500, "%.0f");
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("В просмотре: щелчок — выбрать, P — перенести под мышь, N — копия под мышь");
        ImGui::PopStyleColor();
    }
    const bool here = here_only && !level.empty();
    if (listed_filter != filter || listed_here != here)
    {
        listed_filter = filter;
        listed_here = here;
        shown.clear();
        const std::string want = lower(trim(filter));
        for (size_t i = 0; i < list.size(); ++i)
            if ((!here || files[list[i].file].level == level) &&
                (want.empty() || list[i].id == want || lower(list[i].name).find(want) != std::string::npos || lower(list[i].section).find(want) != std::string::npos))
                shown.push_back(int(i));
    }
    const float all = ImGui::GetContentRegionAvail().y, button = ImGui::GetFrameHeightWithSpacing();
    if (ImGui::BeginTable("объекты", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp, { 0, current < 0 ? 0 : all * 0.42f }))
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Имя", 0, 0.5f);
        ImGui::TableSetupColumn("Секция", 0, 0.32f);
        ImGui::TableSetupColumn("Уровень", 0, 0.18f);
        ImGui::TableHeadersRow();
        ImGuiListClipper clip;
        clip.Begin(int(shown.size()));
        if (scroll && current >= 0)
            if (const auto f = std::find(shown.begin(), shown.end(), current); f != shown.end())
                clip.IncludeItemByIndex(int(f - shown.begin()));
        int picked = -1;
        while (clip.Step())
            for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k)
            {
                const int i = shown[size_t(k)];
                const Entry& e = list[size_t(i)];
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(i);
                if (ImGui::Selectable(e.name.empty() ? e.id.c_str() : e.name.c_str(), i == current, ImGuiSelectableFlags_SpanAllColumns))
                    picked = i;
                if (i == current && scroll)
                {
                    ImGui::SetScrollHereY();
                    scroll = false;
                }
                ImGui::PopID();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", e.section.c_str());
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", files[e.file].level.c_str());
            }
        ImGui::EndTable();
        if (picked >= 0 && picked != current)
        {
            const std::string id = list[size_t(picked)].id;
            const u32 f = list[size_t(picked)].file;
            if (flush()) // после записи номера строк другие
                for (size_t i = 0; i < list.size(); ++i)
                    if (list[i].file == f && list[i].id == id)
                        select(int(i));
        }
    }
    if (current >= 0)
    {
        const Entry e = list[size_t(current)];
        const bool touched = edited != origin;
        ImGui::BeginDisabled(!touched);
        const bool save = ImGui::Button("Применить");
        ImGui::EndDisabled();
        ImGui::SameLine();
        const bool remove = ImGui::Button("Удалить");
        ImGui::SameLine();
        ImGui::BeginDisabled(level != files[e.file].level || !e.placed || !app.viewer.model());
        if (ImGui::Button("Показать"))
        {
            Camera& c = app.cameras[3];
            float d[3];
            c.orbit = false;
            c.pitch = -0.45f;
            c.direction(d);
            for (int i = 0; i < 3; ++i)
                c.pos[i] = e.position[i] - d[i] * 7 + (i == 1 ? 1.f : 0.f);
        }
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) && level != files[e.file].level)
            ImGui::SetTooltip("Откройте уровень %s", files[e.file].level.c_str());
        if (mono_font)
            ImGui::PushFont(mono_font, 0);
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const std::string before = escape ? edited : "";
        ImGui::InputTextMultiline("##объект", edited.data(), edited.capacity() + 1, { -1, std::max(ImGui::GetContentRegionAvail().y, button) },
            ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput, grow, &edited);
        if (escape)
            edited = before; // по Esc поле возвращает то, что было до правки: набранное жалко
        if (mono_font)
            ImGui::PopFont();
        if (save)
            flush();
        else if (remove)
        {
            const std::string& t = files[e.file].text;
            change(e.file, t.substr(0, e.from) + t.substr(e.to), "");
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------------- на уровне

bool SpawnPanel::under_mouse(int slot, const ImVec2& at, const ImVec2& size, float* point) const
{
    const Model* m = app.viewer.model();
    if (!m)
        return false;
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    float o[3], d[3];
    app.cameras[slot].ray((mouse.x - at.x) / size.x * 2 - 1, 1 - (mouse.y - at.y) / size.y * 2, size.x / size.y, app.viewer.range(), o, d);
    const float t = ray_model(*m, o, d);
    for (int i = 0; i < 3; ++i)
        point[i] = o[i] + d[i] * t;
    return t < 1e29f;
}

bool SpawnPanel::on_level() const { return !files.empty() && !level_of_document(app).empty() && app.viewer.model(); }

int SpawnPanel::entry_of(u32 node) const
{
    for (size_t i = 0; i < list.size(); ++i)
        if (const auto f = ids.find(key(list[i])); f != ids.end() && f->second == node)
            return int(i);
    return -1;
}

void SpawnPanel::sync()
{
    const float* eye = app.cameras[3].pos;
    const float far = std::hypot(eye[0] - synced_at[0], eye[1] - synced_at[1], eye[2] - synced_at[2]);
    if (frozen || (!dirty && far < 15 && synced_document == app.document))
        return;
    dirty = false;
    synced_document = app.document;
    std::memcpy(synced_at, eye, 12);
    const std::string level = level_of_document(app);
    props.nodes.clear();
    for (const Entry& e : list)
    {
        if (!e.placed || e.visual.empty() || files[e.file].level != level || std::hypot(e.position[0] - eye[0], e.position[1] - eye[1], e.position[2] - eye[2]) > reach + 15)
            continue;
        Node n;
        const auto [id, added] = ids.try_emplace(key(e), next_id);
        next_id += added;
        n.id = id->second;
        n.kind = NodeKind::model;
        n.name = e.name;
        n.section = e.section;
        n.script = e.script;
        n.model = game_path("meshes\\" + e.visual);
        if (!ends_with(n.model, ".ogf"))
            n.model += ".ogf";
        std::memcpy(n.position, e.position, 12);
        for (int i = 0; i < 3; ++i) // в игре углы (наклон, рыскание, крен) в радианах и в другую сторону
            n.rotation[i] = -e.direction[i == 0 ? 1 : i == 1 ? 0 : 2] * 57.29578f;
        props.nodes.push_back(n);
    }
    things_moved(0);
}

void SpawnPanel::things_moved(u32 marked)
{
    const auto load = [&](const std::string& path, Model& m, std::string& error)
    {
        bytes b;
        std::shared_lock guard(app.vfs_lock);
        return app.vfs && app.vfs->read(path, b) && load_ogf(b, m, error);
    };
    if (props_model.update(props, load) || app.viewer.props() != props_model.model.get())
        app.viewer.set_props(props_model.model);
    else
        app.viewer.refresh_props();
    app.viewer.props_marked.assign(props_model.owner.size(), 0);
    for (size_t i = 0; i < props_model.owner.size() && marked; ++i)
        app.viewer.props_marked[i] = props_model.owner[i] == marked;
}

u32 SpawnPanel::thing_put(const Thing& t)
{
    Node n;
    n.id = next_id++;
    n.kind = NodeKind::model;
    const std::string base = asset_name(t.title).empty() ? "item" : asset_name(t.title);
    for (int k = 1;; ++k)
        if (n.name = base + format("_%d", k); std::none_of(list.begin(), list.end(), [&](const Entry& e) { return e.name == n.name || e.id == "+" + n.name; }))
            break;
    n.section = t.section;
    n.model = t.model;
    props.nodes.push_back(n);
    frozen = true;
    return n.id;
}

u32 SpawnPanel::thing_done(u32 id)
{
    frozen = false;
    const Node* n = props.find(id);
    const std::string level = level_of_document(app);
    if (!n)
        return 0;
    const float direction[3] = { 0 - n->rotation[1] / 57.29578f, 0 - n->rotation[0] / 57.29578f, 0 - n->rotation[2] / 57.29578f };
    if (const int i = entry_of(id); i >= 0)
    {
        const Entry e = list[size_t(i)];
        const std::string& t = files[e.file].text;
        change(e.file, t.substr(0, e.from) + moved(e, n->position, direction, false) + t.substr(e.to), e.id);
        return id;
    }
    u32 f = 0;
    while (f < files.size() && files[f].level != level)
        ++f;
    if (f == files.size())
        return 0;
    const std::string name = utf8_to_cp1251(n->name), visual = n->model.substr(7, n->model.size() - 11);
    std::string body = "[+" + name + "]\r\nsection_name = " + n->section + "\r\nname = " + name + format("\r\nposition = %.3f, %.3f, %.3f\r\ndirection = %.5f, %.5f, %.5f\r\n", n->position[0],
        n->position[1], n->position[2], direction[0], direction[1], direction[2]) + "level_vertex_id = auto\r\ngame_vertex_id = auto\r\nvisual_name = " + visual + "\r\n";
    if (n->section == "physic_object")
        body += "skeleton_flags = 0x1\r\n"; // живая физика: падает сразу, а не после удара
    ids[files[f].name + "/+" + name] = id;
    const std::string& t = files[f].text;
    change(f, t + (ends_with(t, "\n\r\n") || t.empty() ? "" : "\r\n") + body + "\r\n", "+" + name);
    return id;
}

void SpawnPanel::thing_drop(u32 id)
{
    frozen = false;
    std::erase_if(props.nodes, [&](const Node& n) { return n.id == id; });
    things_moved(0);
}

void SpawnPanel::thing_erase(u32 id)
{
    if (const int i = entry_of(id); i >= 0)
    {
        const Entry e = list[size_t(i)];
        const std::string& t = files[e.file].text;
        change(e.file, t.substr(0, e.from) + t.substr(e.to), "");
        app.log("Удалён " + e.name + ", Ctrl+Z — вернуть");
    }
}

bool SpawnPanel::scriptable(u32 id, std::string& why) const
{
    const int i = entry_of(id);
    if (i < 0)
        return false;
    const Entry& e = list[size_t(i)];
    if (ini_version != app.files_version && app.vfs)
    {
        ini_version = app.files_version;
        ini = {};
        std::shared_lock guard(app.vfs_lock);
        for (const char* p : { "configs\\system.ltx", "config\\system.ltx" })
            if (app.vfs->find(p))
                ini.load(*app.vfs, p);
    }
    const std::string* bind = ini.value(e.section, "script_binding");
    if (!bind || bind->find("bind_physic_object") == std::string::npos)
        why = "Свой скрипт пока бывает только у предметов (physic_object). У людей, зверей и вещей из рюкзака своя логика игры, её правят секцией [logic] в тексте объекта на панели «Спаун».";
    else if (e.script.empty() && ("\n" + e.data).find("\n[logic]") != std::string::npos)
        why = "У этого предмета уже есть логика игры, секция [logic]. Свой скрипт её отключит, поэтому xrStudio его сюда не пишет: поставьте рядом новый предмет.";
    else
        return true;
    return false;
}

void SpawnPanel::set_script(u32 id, const std::string& file)
{
    const int i = entry_of(id);
    if (i < 0)
        return;
    const Entry e = list[size_t(i)];
    const std::string& t = files[e.file].text;
    std::string out;
    bool inside = false, ours = false;
    for (size_t at = e.from; at < e.to;) // всё, кроме прежней custom_data
    {
        const size_t end = std::min(t.find('\n', at), e.to - 1) + 1;
        const std::string line = t.substr(at, end - at), plain = trim(line);
        at = end;
        if (inside)
        {
            inside = plain != "END";
            out += ours ? "" : line;
            continue;
        }
        ours = plain.rfind("custom_data =", 0) == 0;
        inside = ends_with(plain, "<<END");
        // Про удары движок сообщает скрипту только у разрушаемых предметов. Без секции destroyed в модели они не ломаются.
        if (!file.empty() && plain == "section_name = physic_object")
            out += "section_name = physic_destroyable_object\r\n";
        else
            out += ours ? "" : line;
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r'))
        out.pop_back();
    out += "\r\n";
    std::string data;
    for (const char c : with_script(e.data, file))
        data += c == '\n' ? std::string("\r\n") : std::string(1, c);
    if (!data.empty())
        out += "custom_data = <<END\r\n" + data + "\r\nEND\r\n";
    change(e.file, t.substr(0, e.from) + out + "\r\n" + t.substr(e.to), e.id);
}

bool SpawnPanel::viewport(int slot, const ImVec2& at, const ImVec2& size, bool hovered)
{
    const std::string level = level_of_document(app);
    if (files.empty() || level.empty())
        return false;
    sync();
    const Camera& camera = app.cameras[slot];
    const Matrix vp = camera.view_projection(size.x / size.y, app.viewer.range());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImGuiIO& io = ImGui::GetIO();
    int over = -1;
    float nearest = 10;
    draw->PushClipRect(at, { at.x + size.x, at.y + size.y }, true);
    for (size_t i = 0; i < list.size(); ++i)
    {
        const Entry& e = list[i];
        if (!e.placed || files[e.file].level != level)
            continue;
        const float* from = camera.axis == Axis::free ? camera.pos : camera.target;
        float away = 0, c[4];
        for (int k = 0; k < 3; ++k)
            if (camera.axis == Axis::free || k != (camera.axis == Axis::front ? 2 : camera.axis == Axis::side ? 0 : 1))
                away += (e.position[k] - from[k]) * (e.position[k] - from[k]);
        const bool mine = int(i) == current;
        if (away > reach * reach && !mine)
            continue;
        for (int j = 0; j < 4; ++j)
            c[j] = e.position[0] * vp.m[j] + e.position[1] * vp.m[4 + j] + e.position[2] * vp.m[8 + j] + vp.m[12 + j];
        if (c[3] < 0.05f)
            continue;
        const ImVec2 p{ at.x + (c[0] / c[3] + 1) * size.x / 2, at.y + (1 - c[1] / c[3]) * size.y / 2 };
        if (p.x < at.x || p.y < at.y || p.x > at.x + size.x || p.y > at.y + size.y)
            continue;
        const auto has = [&](const char* k) { return e.section.find(k) != std::string::npos; };
        const ImU32 color = mine ? IM_COL32(255, 214, 92, 255) : has("stalker") || has("actor") ? IM_COL32(120, 205, 110, 230) : has("zone") || has("restrictor") || has("smart") ? IM_COL32(190, 130, 225, 190) :
            has("physic") || has("breakable") || has("door") || has("box") ? IM_COL32(150, 175, 205, 200) : has("light") || has("lamp") || has("campfire") ? IM_COL32(240, 190, 90, 220) : IM_COL32(220, 120, 95, 230);
        const float r = mine ? 6.f : std::clamp(5.5f - std::sqrt(away) / reach * 3, 2.f, 5.f);
        draw->AddCircleFilled(p, r, color);
        draw->AddCircle(p, r, IM_COL32(15, 17, 19, 220));
        if (mine)
            draw->AddText({ p.x + 9, p.y - 8 }, color, e.name.c_str());
        if (const float l = std::hypot(io.MousePos.x - p.x, io.MousePos.y - p.y); hovered && l < nearest)
            nearest = l, over = int(i);
    }
    draw->PopClipRect();
    if (over >= 0 && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        ImGui::SetTooltip("%s\n%s, %s", list[size_t(over)].name.c_str(), list[size_t(over)].section.c_str(), list[size_t(over)].id.c_str());
    if (!hovered)
        return false;
    if (over >= 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        if (edited == origin)
            select(over);
        else
            app.log("Сначала примените правку текста объекта", 1);
        return true;
    }
    const bool move = ImGui::IsKeyPressed(ImGuiKey_P, false), copy = ImGui::IsKeyPressed(ImGuiKey_N, false);
    float point[3];
    if (current >= 0 && (move || copy) && !io.WantTextInput && !io.KeyCtrl)
    {
        const Entry e = list[size_t(current)];
        if (edited != origin)
            app.log("Сначала примените правку текста объекта", 1);
        else if (files[e.file].level != level)
            app.log("Этот объект с другого уровня", 1);
        else if (under_mouse(slot, at, size, point))
        {
            const std::string& t = files[e.file].text;
            if (move)
                change(e.file, t.substr(0, e.from) + moved(e, point, nullptr, false) + t.substr(e.to), e.id);
            else
            {
                const std::string body = moved(e, point, nullptr, true);
                change(e.file, t + (ends_with(t, "\n\r\n") || t.empty() ? "" : "\r\n") + body, body.substr(1, body.find(']') - 1));
            }
        }
    }
    return false;
}
} // namespace xrsdk
