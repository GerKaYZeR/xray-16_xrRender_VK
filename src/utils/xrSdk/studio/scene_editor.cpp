#include "scene_editor.h"

#include "app.h"
#include "panels.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>

namespace xrsdk
{
namespace
{
constexpr float RAD = 3.14159265f / 180;
float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
void cross(const float* a, const float* b, float* o)
{
    const float r[3] = { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
    std::memcpy(o, r, 12);
}
bool unit(float* v)
{
    const float l = std::sqrt(dot(v, v));
    for (int i = 0; i < 3 && l > 1e-9f; ++i)
        v[i] /= l;
    return l > 1e-9f;
}
float to_segment(const ImVec2& p, const ImVec2& a, const ImVec2& b)
{
    const float x = b.x - a.x, y = b.y - a.y, l = x * x + y * y, t = l > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / l, 0.f, 1.f) : 0;
    return std::hypot(p.x - a.x - x * t, p.y - a.y - y * t);
}
// Где на прямой (c, axis) ближе всего к лучу.
float along(const float* c, const float* axis, const float* o, const float* d)
{
    const float w[3] = { c[0] - o[0], c[1] - o[1], c[2] - o[2] }, b = dot(axis, d), e = dot(axis, w), f = dot(d, w), k = dot(axis, axis) * dot(d, d) - b * b;
    return std::fabs(k) < 1e-6f ? 0 : (b * f - dot(d, d) * e) / k;
}
bool on_plane(const float* c, const float* n, const float* o, const float* d, float* out)
{
    const float k = dot(n, d);
    if (std::fabs(k) < 1e-4f)
        return false;
    const float w[3] = { c[0] - o[0], c[1] - o[1], c[2] - o[2] }, t = dot(n, w) / k;
    for (int i = 0; i < 3; ++i)
        out[i] = o[i] + d[i] * t;
    return t > 0;
}
const ImU32 colors[] = { IM_COL32(222, 84, 74, 255), IM_COL32(112, 190, 82, 255), IM_COL32(82, 140, 232, 255), IM_COL32(220, 220, 225, 255) };
const ImU32 bright = IM_COL32(255, 214, 92, 255);
const char* const primitives[][2] = { { "Ящик", "primitive:box" }, { "Шар", "primitive:sphere" }, { "Цилиндр", "primitive:cylinder" }, { "Плоскость", "primitive:plane" } };
} // namespace

SceneEditor::SceneEditor(App& a, Scene s) : scene(std::move(s)), app(a)
{
    last = scene;
    last_text = scene.dump();
    app.viewer.lit = true;
    app.viewer.least_range = 250;
    refresh();
    Box all = shown.model->box;
    if (!all.valid())
        for (const float x : { -3.f, 3.f })
        {
            const float p[3] = { x, x / 3, x };
            all.add(p);
        }
    for (Camera& c : app.cameras)
    {
        c.frame(all);
        c.orbit = true;
        if (c.axis == Axis::free)
        {
            c.distance = std::min(c.distance, 14.f); // пол на сто метров не должен уводить камеру за горизонт
            c.pitch = -0.45f;
            c.yaw = 0.6f;
            c.look(0, 0);
        }
        else
            c.scale = std::min(c.scale, 10.f);
    }
    for (const auto& [model, why] : shown.broken)
        app.log(model + ": " + why, 2);
}

void SceneEditor::reload()
{
    shown.forget();
    refresh();
}

void SceneEditor::refresh()
{
    const auto load = [&](const std::string& path, Model& m, std::string& error)
    {
        bytes b;
        std::shared_lock guard(app.vfs_lock);
        if (!app.vfs || !app.vfs->read(path, b))
        {
            error = "нет такого файла";
            return false;
        }
        return load_ogf(b, m, error);
    };
    if (shown.update(scene, load) || app.viewer.model() != shown.model.get())
        app.viewer.set_model(shown.model);
    else
        app.viewer.refresh();
    std::vector<ViewLight> suns, lamps;
    for (const Node& n : scene.nodes)
    {
        if ((n.kind != NodeKind::light && n.kind != NodeKind::sun) || !scene.shown(n.id))
            continue;
        const Mat w = scene.world(n.id);
        ViewLight l;
        l.range = n.kind == NodeKind::sun ? 0 : std::max(n.range, 0.01f);
        std::memcpy(l.at, n.kind == NodeKind::sun ? &w[8] : &w[12], 12);
        if (n.kind == NodeKind::sun)
            unit(l.at);
        for (int i = 0; i < 3; ++i)
            l.color[i] = n.color[i] * n.power;
        (n.kind == NodeKind::sun ? suns : lamps).push_back(l);
    }
    suns.insert(suns.end(), lamps.begin(), lamps.end());
    app.viewer.lights = suns;
    std::memcpy(app.viewer.ambient, scene.ambient, 12);
    app.viewer.marked.assign(shown.owner.size(), 0);
    for (size_t i = 0; i < shown.owner.size() && selected; ++i)
        app.viewer.marked[i] = scene.under(shown.owner[i], selected);
}

// ---------------------------------------------------------------------------------------------------- руки

void SceneEditor::things_moved(u32 marked)
{
    selected = marked;
    refresh();
}

u32 SceneEditor::thing_put(const Thing& t)
{
    Node& n = scene.add(t.model == "light" ? NodeKind::light : NodeKind::model, t.title);
    if (t.model != "light")
        n.model = t.model;
    return n.id;
}

u32 SceneEditor::thing_done(u32 id)
{
    commit();
    return id;
}

void SceneEditor::thing_drop(u32 id)
{
    scene.remove(id);
    things_moved(0);
}

void SceneEditor::thing_erase(u32 id) { act(id, 1); }

void SceneEditor::set_script(u32 id, const std::string& file)
{
    if (Node* n = scene.find(id))
    {
        n->script = file;
        commit();
    }
}

// ---------------------------------------------------------------------------------------------------- отмена

void SceneEditor::commit()
{
    std::string text = scene.dump();
    if (text != last_text)
    {
        past.push_back(std::move(last));
        if (past.size() > 200)
            past.erase(past.begin());
        future.clear();
        last = scene;
        last_text = std::move(text);
        app.doc.dirty = true;
    }
    refresh();
}

void SceneEditor::restore(Scene&& s)
{
    scene = std::move(s);
    last = scene;
    last_text = scene.dump();
    if (!scene.find(selected))
        selected = 0;
    app.doc.dirty = true;
    drag.handle = -1;
    refresh();
}

void SceneEditor::undo()
{
    if (past.empty())
        return;
    future.push_back(scene);
    Scene s = std::move(past.back());
    past.pop_back();
    restore(std::move(s));
}

void SceneEditor::redo()
{
    if (future.empty())
        return;
    past.push_back(scene);
    Scene s = std::move(future.back());
    future.pop_back();
    restore(std::move(s));
}

// ---------------------------------------------------------------------------------------------------- узлы

void SceneEditor::spot(int slot, float* out) const
{
    const Camera& c = app.cameras[slot];
    float o[3], d[3], t = 0;
    c.ray(0, 0, 1, app.viewer.range(), o, d);
    if (!shown.pick(o, d, t) || t > 60)
    {
        // Мимо всего: на землю, если она впереди, иначе -- перед собой.
        t = d[1] < -0.02f ? -o[1] / d[1] : c.distance;
        if (!(t > 0) || t > 60)
            t = c.distance;
    }
    for (int i = 0; i < 3; ++i)
        out[i] = o[i] + d[i] * t;
}

u32 SceneEditor::add(NodeKind kind, const std::string& title, const std::string& model)
{
    float at[3];
    spot(3, at);
    Node& n = scene.add(kind, title, 0);
    n.model = model;
    std::memcpy(n.position, at, 12);
    if (model == "primitive:box" || model == "primitive:sphere" || model == "primitive:cylinder")
        n.position[1] += 0.5f;
    if (kind == NodeKind::light || kind == NodeKind::camera)
        n.position[1] += 2;
    if (kind == NodeKind::light)
        n.power = 2;
    if (kind == NodeKind::sun)
        n.rotation[0] = 40, n.rotation[1] = 50, n.position[1] += 6;
    for (float& v : n.position)
        v = std::round(v * 100) / 100;
    selected = scroll_to = n.id;
    commit();
    return n.id;
}

u32 SceneEditor::drop(const std::string& file, int slot, const ImVec2& at, const ImVec2& size)
{
    const std::string ext = file_ext(file);
    float o[3], d[3], t;
    ray(slot, at, size, o, d);
    const u32 hit = shown.pick(o, d, t);
    if (ext == ".dds" && file.rfind("textures\\", 0) == 0)
    {
        if (Node* n = scene.find(hit))
        {
            n->texture = file.substr(9, file.size() - 13);
            selected = scroll_to = hit;
            commit();
        }
        return hit;
    }
    if (ext != ".ogf")
    {
        app.log("На сцену кладутся модели .ogf и картинки .dds из textures", 1);
        return 0;
    }
    if (!hit)
        t = d[1] < -0.02f && o[1] > 0 ? -o[1] / d[1] : app.cameras[slot].distance;
    const std::string title = file_name(file);
    Node& n = scene.add(NodeKind::model, title.substr(0, title.size() - 4));
    n.model = file;
    for (int i = 0; i < 3; ++i)
        n.position[i] = std::round((o[i] + d[i] * std::min(t, 200.f)) * 100) / 100;
    selected = scroll_to = n.id;
    const u32 id = n.id;
    commit();
    if (const auto f = shown.broken.find(file); f != shown.broken.end())
        app.log(file + ": " + f->second, 2);
    return id;
}

void SceneEditor::act(u32 id, int what)
{
    if (!scene.find(id))
        return;
    if (what == 0) // копия
    {
        selected = scroll_to = scene.copy(id);
        if (Node* n = scene.find(selected))
            n->position[0] += 1;
    }
    else if (what == 1)
    {
        if (scene.under(selected, id))
            selected = 0;
        scene.remove(id);
    }
    else if (what == 2) // в новую группу
    {
        const u32 up = scene.find(id)->parent;
        const Mat w = scene.world(id);
        const u32 group = scene.add(NodeKind::group, "Группа", up).id;
        Mat place{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, w[12], w[13], w[14], 1 };
        scene.place(group, place);
        scene.attach(id, group);
        selected = scroll_to = group;
    }
    else if (what == 3) // на землю: нижняя точка -- на ближайшую поверхность под ней
    {
        Box b;
        Node* n = scene.find(id);
        const Mat w = scene.world(id);
        if (!shown.bounds(scene, id, b))
            b.add(&w[12]);
        const bool was = n->visible;
        n->visible = false;
        refresh();
        const float o[3] = { (b.min[0] + b.max[0]) / 2, b.min[1] + 0.02f, (b.min[2] + b.max[2]) / 2 }, d[3] = { 0, -1, 0 };
        float t;
        const bool hit = shown.pick(o, d, t) != 0;
        n->visible = was;
        Mat to = w;
        to[13] += (hit ? o[1] - t : 0) - b.min[1];
        scene.place(id, to);
    }
    commit();
}

void SceneEditor::create_menu()
{
    if (ImGui::MenuItem("Пустая группа"))
        add(NodeKind::group, "Группа");
    ImGui::Separator();
    for (const auto& p : primitives)
        if (ImGui::MenuItem(p[0]))
            add(NodeKind::model, p[0], p[1]);
    ImGui::Separator();
    for (const NodeKind k : { NodeKind::light, NodeKind::sun, NodeKind::camera, NodeKind::spawn })
        if (ImGui::MenuItem(node_kind_title(k)))
            add(k, node_kind_title(k));
    ImGui::Separator();
    ImGui::TextDisabled("Свою модель — перетащить\nиз дерева файлов на сцену");
}

void SceneEditor::branch(u32 parent)
{
    static const char* const marks[] = { "  ", "М ", "Л ", "С ", "К ", "Т " };
    const std::vector<Node> copy = scene.nodes; // команды меню меняют список на ходу
    for (const Node& n : copy)
    {
        if (n.parent != parent)
            continue;
        const bool leaf = std::none_of(copy.begin(), copy.end(), [&](const Node& x) { return x.parent == n.id; });
        ImGui::PushID(int(n.id));
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
        flags |= leaf ? ImGuiTreeNodeFlags_Leaf : 0;
        flags |= selected == n.id ? ImGuiTreeNodeFlags_Selected : 0;
        bool open = false;
        const bool renaming = rename == n.id;
        if (renaming)
        {
            ImGui::SetNextItemWidth(-1);
            if (!ImGui::IsAnyItemActive())
                ImGui::SetKeyboardFocusHere();
            const bool enter = ImGui::InputText("##имя", name, sizeof name, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
            if (enter || ImGui::IsItemDeactivated())
            {
                if (Node* x = scene.find(n.id); x && !trim(name).empty() && !ImGui::IsKeyPressed(ImGuiKey_Escape))
                    x->name = trim(name);
                rename = 0;
                commit();
            }
            open = true;
            ImGui::Indent(ImGui::GetStyle().IndentSpacing);
        }
        else
        {
            const bool hidden = !scene.shown(n.id), lost = n.kind == NodeKind::model && shown.broken.contains(n.model);
            if (hidden || lost)
                ImGui::PushStyleColor(ImGuiCol_Text, lost ? ImVec4(0.9f, 0.45f, 0.35f, 1) : ImVec4(0.5f, 0.52f, 0.55f, 1));
            open = ImGui::TreeNodeEx("##узел", flags, "%s%s", marks[int(n.kind)], n.name.c_str());
            if (hidden || lost)
                ImGui::PopStyleColor();
            if (scroll_to == n.id)
            {
                ImGui::SetScrollHereY();
                scroll_to = 0;
            }
            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
            {
                selected = n.id;
                refresh();
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0))
            {
                rename = n.id;
                snprintf(name, sizeof name, "%s", n.name.c_str());
            }
            if (ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload("узел", &n.id, sizeof n.id);
                ImGui::TextUnformatted(n.name.c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::BeginDragDropTarget())
            {
                if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("узел"))
                {
                    u32 id;
                    std::memcpy(&id, p->Data, sizeof id);
                    if (scene.attach(id, n.id))
                        commit();
                }
                ImGui::EndDragDropTarget();
            }
            if (ImGui::BeginPopupContextItem("##меню"))
            {
                int what = -1;
                if (ImGui::MenuItem("Переименовать", "F2"))
                {
                    rename = n.id;
                    snprintf(name, sizeof name, "%s", n.name.c_str());
                }
                if (ImGui::MenuItem("Копия", "Ctrl+D"))
                    what = 0;
                if (ImGui::MenuItem("Поставить на землю", "End"))
                    what = 3;
                if (ImGui::MenuItem("Положить в новую группу"))
                    what = 2;
                if (n.parent && ImGui::MenuItem("Вынести из группы") && scene.attach(n.id, 0))
                    commit();
                ImGui::Separator();
                if (ImGui::MenuItem("Удалить", "Del"))
                    what = 1;
                ImGui::EndPopup();
                if (what >= 0)
                    act(n.id, what);
            }
        }
        if (open)
        {
            if (!leaf)
                branch(n.id);
            renaming ? ImGui::Unindent(ImGui::GetStyle().IndentSpacing) : ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

void SceneEditor::hierarchy()
{
    if (ImGui::Button("+ Добавить"))
        ImGui::OpenPopup("добавить");
    if (ImGui::BeginPopup("добавить"))
    {
        create_menu();
        ImGui::EndPopup();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(past.empty());
    if (ImGui::Button("Отменить"))
        undo();
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(future.empty());
    if (ImGui::Button("Вернуть"))
        redo();
    ImGui::EndDisabled();
    ImGui::BeginChild("узлы");
    branch(0);
    // Пустое место внизу: снять выделение или вынести узел в корень.
    const ImVec2 rest = ImGui::GetContentRegionAvail();
    ImGui::InvisibleButton("##пусто", { std::max(rest.x, 1.f), std::max(rest.y, 24.f) });
    if (ImGui::IsItemClicked())
    {
        selected = 0;
        refresh();
    }
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("узел"))
        {
            u32 id;
            std::memcpy(&id, p->Data, sizeof id);
            if (scene.attach(id, 0))
                commit();
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem("##создать"))
    {
        create_menu();
        ImGui::EndPopup();
    }
    if (ImGui::IsWindowFocused())
        keys(3, true);
    ImGui::EndChild();
}

// ---------------------------------------------------------------------------------------------------- свойства

void SceneEditor::inspector()
{
    const auto caption = [](const char* t)
    {
        ImGui::TextDisabled("%s", t);
        ImGui::SetNextItemWidth(-1);
    };
    bool changed = false;
    const auto after = [&](bool moved)
    {
        if (moved)
            refresh();
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
    };
    Node* n = scene.find(selected);
    if (!n)
    {
        ImGui::TextDisabled("Узлов %zu, треугольников %u", scene.nodes.size(), shown.model->triangles());
        ImGui::Spacing();
        caption("Свет в тени");
        after(ImGui::ColorEdit3("##тень", scene.ambient, ImGuiColorEditFlags_Float));
        if (ImGui::Checkbox("Мокро: лужи и блеск (видно в движке)", &scene.wet))
            commit();
        ImGui::Spacing();
        ImGui::TextWrapped("Щёлкните узел слева или прямо на сцене, чтобы увидеть его свойства.");
        if (changed)
            commit();
        return;
    }
    const auto text = [&](const char* title, const char* hint, std::string& value, const char* payload_ext = nullptr)
    {
        caption(title);
        ImGui::PushID(title);
        ImGui::InputTextWithHint("##поле", hint, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &value);
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
        if (payload_ext && ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("файл"))
                if (std::string f(static_cast<const char*>(p->Data), size_t(p->DataSize)); ends_with(f, payload_ext))
                {
                    if (!std::strcmp(payload_ext, ".dds") && f.rfind("textures\\", 0) == 0)
                        f = f.substr(9, f.size() - 13);
                    value = f;
                    changed = true;
                }
            ImGui::EndDragDropTarget();
        }
        ImGui::PopID();
    };
    ImGui::TextUnformatted(node_kind_title(n->kind));
    ImGui::SameLine();
    if (ImGui::Checkbox("виден", &n->visible))
        changed = true;
    text("Имя", "", n->name);
    caption("Место, м");
    after(ImGui::DragFloat3("##место", n->position, 0.02f, 0, 0, "%.2f"));
    caption("Поворот, градусы: вокруг Y, наклон, крен");
    after(ImGui::DragFloat3("##поворот", n->rotation, 0.5f, 0, 0, "%.1f"));
    if (n->kind == NodeKind::model || n->kind == NodeKind::group)
    {
        caption("Размер");
        after(ImGui::DragFloat3("##размер", n->scale, 0.01f, 0, 0, "%.3f"));
        for (float& v : n->scale)
            v = std::fabs(v) < 0.001f ? 0.001f : v; // ноль сплющил бы модель безвозвратно
    }
    ImGui::Spacing();
    switch (n->kind)
    {
    case NodeKind::model:
    {
        text("Модель", "перетащите .ogf из дерева файлов", n->model, ".ogf");
        if (const auto f = shown.broken.find(n->model); f != shown.broken.end())
            ImGui::TextColored({ 0.9f, 0.45f, 0.35f, 1 }, "%s", f->second.c_str());
        for (const auto& p : primitives)
        {
            if (&p != &primitives[0])
                ImGui::SameLine();
            if (ImGui::SmallButton(p[0]))
                n->model = p[1], changed = true;
        }
        text("Картинка вместо своей", "из textures, без .dds", n->texture, ".dds");
        if (n->model.rfind("primitive:", 0) == 0)
        {
            caption("Повторов картинки");
            ImGui::DragFloat("##повтор", &n->tile, 0.05f, 0.01f, 1000, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            changed = changed || ImGui::IsItemDeactivatedAfterEdit();
        }
        else if (!n->model.empty())
        {
            caption("В движке ходит по кругу");
            ImGui::DragFloat("##скорость", &n->spin, 1, -360, 360, "%.0f град/с", ImGuiSliderFlags_AlwaysClamp);
            changed = changed || ImGui::IsItemDeactivatedAfterEdit();
            ImGui::DragFloat("##круг", &n->orbit, 0.05f, 0, 100, "радиус %.2f м", ImGuiSliderFlags_AlwaysClamp);
            changed = changed || ImGui::IsItemDeactivatedAfterEdit();
        }
        Box b;
        if (shown.bounds(scene, n->id, b))
            ImGui::TextDisabled("%.2f x %.2f x %.2f м", b.max[0] - b.min[0], b.max[1] - b.min[1], b.max[2] - b.min[2]);
        break;
    }
    case NodeKind::light:
    case NodeKind::sun:
        caption("Цвет");
        after(ImGui::ColorEdit3("##цвет", n->color, ImGuiColorEditFlags_Float));
        caption("Сила");
        after(ImGui::DragFloat("##сила", &n->power, 0.02f, 0, 100, "%.2f", ImGuiSliderFlags_AlwaysClamp));
        if (n->kind == NodeKind::light)
        {
            caption("Дальность, м");
            after(ImGui::DragFloat("##дальность", &n->range, 0.1f, 0.1f, 1000, "%.1f", ImGuiSliderFlags_AlwaysClamp));
        }
        break;
    case NodeKind::camera:
    {
        caption("Угол обзора, градусы");
        after(ImGui::DragFloat("##угол", &n->fov, 0.2f, 10, 150, "%.0f", ImGuiSliderFlags_AlwaysClamp));
        Camera& c = app.cameras[3];
        if (ImGui::Button("Посмотреть отсюда"))
        {
            const Mat w = scene.world(n->id);
            float d[3] = { w[8], w[9], w[10] };
            unit(d);
            std::memcpy(c.pos, &w[12], 12);
            c.yaw = std::atan2(d[0], d[2]);
            c.pitch = std::asin(std::clamp(d[1], -1.f, 1.f));
            c.turn(0, 0);
        }
        if (ImGui::Button("Поставить туда, где я"))
        {
            Mat w = Node().local();
            Node here;
            here.rotation[0] = c.yaw / RAD;
            here.rotation[1] = -c.pitch / RAD;
            std::memcpy(here.position, c.pos, 12);
            w = here.local();
            scene.place(n->id, w);
            changed = true;
        }
        break;
    }
    case NodeKind::spawn:
        text("Секция настроек", "например stalker", n->section);
        caption("custom_data");
        ImGui::InputTextMultiline("##данные", n->data.data(), n->data.capacity() + 1, { -1, ImGui::GetTextLineHeight() * 8 }, ImGuiInputTextFlags_CallbackResize, grow, &n->data);
        changed = changed || ImGui::IsItemDeactivatedAfterEdit();
        break;
    default: break;
    }
    if (n->kind == NodeKind::model || n->kind == NodeKind::group || n->kind == NodeKind::light)
    {
        caption("Скрипт");
        if (ImGui::Button(n->script.empty() ? "Написать..." : (n->script + "...").c_str(), { -1, 0 }))
            want_script = n->id;
    }
    if (changed)
        commit();
}

void SceneEditor::toolbar()
{
    const auto button = [&](const char* title, const char* hint, Tool t)
    {
        const bool on = tool == t;
        if (on)
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        if (ImGui::Button(title))
            tool = t;
        if (on)
            ImGui::PopStyleColor();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", hint);
        ImGui::SameLine();
    };
    button("Двигать", "W", Tool::move);
    button("Вращать", "E", Tool::rotate);
    button("Размер", "R", Tool::scale);
    ImGui::Checkbox("Свои оси", &local);
    ImGui::SameLine();
    ImGui::Checkbox("Шагами", &snap);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("по 0.5 м, 15 градусов, 0.1 размера; на время — с зажатым Ctrl");
}

// ---------------------------------------------------------------------------------------------------- окно просмотра

bool SceneEditor::project(int slot, const ImVec2& at, const ImVec2& size, const float* p, ImVec2& out) const
{
    const Matrix vp = app.cameras[slot].view_projection(size.x / size.y, app.viewer.range());
    float c[4];
    for (int j = 0; j < 4; ++j)
        c[j] = p[0] * vp.m[j] + p[1] * vp.m[4 + j] + p[2] * vp.m[8 + j] + vp.m[12 + j];
    if (c[3] < 0.01f)
        return false;
    out = { at.x + (c[0] / c[3] + 1) * size.x / 2, at.y + (1 - c[1] / c[3]) * size.y / 2 };
    return true;
}

void SceneEditor::ray(int slot, const ImVec2& at, const ImVec2& size, float* o, float* d) const
{
    const ImVec2 m = ImGui::GetIO().MousePos;
    app.cameras[slot].ray((m.x - at.x) / size.x * 2 - 1, 1 - (m.y - at.y) / size.y * 2, size.x / size.y, app.viewer.range(), o, d);
}

void SceneEditor::gizmo(int slot, const ImVec2& at, const ImVec2& size, ImDrawList* draw, bool hovered)
{
    Node* n = scene.find(selected);
    if (!n)
        return;
    const Camera& camera = app.cameras[slot];
    const Mat w = scene.world(n->id);
    const float* centre = &w[12];
    float d[3], r[3], u[3];
    camera.basis(d, r, u);
    const float away = (centre[0] - camera.pos[0]) * d[0] + (centre[1] - camera.pos[1]) * d[1] + (centre[2] - camera.pos[2]) * d[2];
    const float length = 95 * 2 / size.y * (camera.axis == Axis::free ? away * std::tan(camera.fov * RAD / 2) : camera.scale); // на экране всегда одинаковый
    ImVec2 mid;
    if (!(length > 0) || !project(slot, at, size, centre, mid))
        return;
    float axes[3][3]{ { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
    if (local || tool == Tool::scale)
        for (size_t i = 0; i < 3; ++i)
        {
            std::memcpy(axes[i], &w[i * 4], 12);
            unit(axes[i]);
        }
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const bool free_now = drag.handle < 0;
    int over = -1;
    float nearest = 9;
    const auto point = [&](float a, int i, float b, int j, ImVec2& out)
    {
        float p[3];
        for (int k = 0; k < 3; ++k)
            p[k] = centre[k] + (axes[i][k] * a + axes[j][k] * b) * length;
        return project(slot, at, size, p, out);
    };
    const auto shade = [&](int h, int color) { return (free_now ? over : drag.slot == slot ? drag.handle : -1) == h ? bright : colors[color]; };
    if (tool == Tool::rotate)
    {
        ImVec2 ring[3][49];
        bool front[3][49];
        int have[3]{};
        for (int i = 0; i < 3; ++i)
            for (int k = 0; k <= 48; ++k)
            {
                const float a = float(k) / 48 * 360 * RAD;
                const int x = (i + 1) % 3, y = (i + 2) % 3;
                if (!point(std::cos(a), x, std::sin(a), y, ring[i][k]))
                    break;
                float side = 0;
                for (int j = 0; j < 3; ++j)
                    side += (axes[x][j] * std::cos(a) + axes[y][j] * std::sin(a)) * d[j];
                front[i][k] = side < 0.05f;
                have[i] = k + 1;
                if (k && front[i][k] && hovered && free_now)
                    if (const float l = to_segment(mouse, ring[i][k - 1], ring[i][k]); l < nearest)
                        nearest = l, over = i;
            }
        for (int i = 0; i < 3; ++i)
            for (int k = 1; k < have[i]; ++k)
                draw->AddLine(ring[i][k - 1], ring[i][k], front[i][k] ? shade(i, i) : (colors[i] & 0x00FFFFFF) | 0x38000000, front[i][k] ? 2.5f : 1.f);
    }
    else
    {
        ImVec2 tip[3], quad[3][4];
        bool good[3], flat[3];
        for (int i = 0; i < 3; ++i)
        {
            good[i] = point(1, i, 0, i, tip[i]) && std::hypot(tip[i].x - mid.x, tip[i].y - mid.y) > 8; // смотрит прямо на нас -- не взять
            const int x = (i + 1) % 3, y = (i + 2) % 3;
            flat[i] = tool == Tool::move && std::fabs(dot(axes[i], d)) > 0.15f && point(0.28f, x, 0.28f, y, quad[i][0]) && point(0.5f, x, 0.28f, y, quad[i][1]) &&
                point(0.5f, x, 0.5f, y, quad[i][2]) && point(0.28f, x, 0.5f, y, quad[i][3]);
            if (!hovered || !free_now)
                continue;
            if (good[i])
                if (const float l = to_segment(mouse, mid, tip[i]); l < nearest)
                    nearest = l, over = i;
            if (flat[i] && (ImTriangleContainsPoint(quad[i][0], quad[i][1], quad[i][2], mouse) || ImTriangleContainsPoint(quad[i][0], quad[i][2], quad[i][3], mouse)))
                nearest = 0, over = 3 + i;
        }
        if (hovered && free_now && tool == Tool::scale && std::hypot(mouse.x - mid.x, mouse.y - mid.y) < 11)
            over = 6;
        for (int i = 0; i < 3; ++i)
        {
            if (flat[i])
            {
                const ImU32 c = shade(3 + i, i);
                draw->AddQuadFilled(quad[i][0], quad[i][1], quad[i][2], quad[i][3], (c & 0x00FFFFFF) | 0x70000000);
                draw->AddQuad(quad[i][0], quad[i][1], quad[i][2], quad[i][3], c);
            }
            if (!good[i])
                continue;
            const ImU32 c = shade(i, i);
            draw->AddLine(mid, tip[i], c, 2.5f);
            if (tool == Tool::scale)
                draw->AddRectFilled({ tip[i].x - 5, tip[i].y - 5 }, { tip[i].x + 5, tip[i].y + 5 }, c);
            else
            {
                const float l = std::hypot(tip[i].x - mid.x, tip[i].y - mid.y), x = (tip[i].x - mid.x) / l, y = (tip[i].y - mid.y) / l;
                draw->AddTriangleFilled({ tip[i].x + x * 13, tip[i].y + y * 13 }, { tip[i].x - y * 6, tip[i].y + x * 6 }, { tip[i].x + y * 6, tip[i].y - x * 6 }, c);
            }
        }
        if (tool == Tool::scale)
            draw->AddRectFilled({ mid.x - 6, mid.y - 6 }, { mid.x + 6, mid.y + 6 }, shade(6, 3));
    }

    float o[3], m[3];
    ray(slot, at, size, o, m);
    if (over >= 0 && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        drag = {};
        drag.handle = over;
        drag.slot = slot;
        drag.start = *n;
        drag.world = w;
        drag.mouse_x = mouse.x;
        drag.mouse_y = mouse.y;
        std::memcpy(drag.axis, axes[over % 3], 12);
        std::memcpy(drag.other, axes[(over + 1) % 3], 12);
        if (tool == Tool::rotate || over >= 3)
            on_plane(centre, drag.axis, o, m, drag.from);
        else
            drag.angle = along(centre, drag.axis, o, m);
        if (tool == Tool::rotate)
        {
            float v[3], side[3];
            for (int i = 0; i < 3; ++i)
                v[i] = drag.from[i] - centre[i];
            cross(drag.axis, drag.other, side);
            drag.angle = std::atan2(dot(v, side), dot(v, drag.other));
        }
        return;
    }
    if (drag.handle < 0 || drag.slot != slot)
        return;
    const bool step = snap != ImGui::GetIO().KeyCtrl;
    const auto stepped = [&](float v, float s) { return step ? std::round(v / s) * s : v; };
    const float* start = &drag.world[12];
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) // передумали
    {
        *n = drag.start;
        drag.handle = -1;
        refresh();
        return;
    }
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
    {
        drag.handle = -1;
        commit();
        return;
    }
    if (tool == Tool::move)
    {
        float shift[3]{};
        if (drag.handle < 3)
        {
            const float t = stepped(along(start, drag.axis, o, m) - drag.angle, 0.5f);
            for (int i = 0; i < 3; ++i)
                shift[i] = drag.axis[i] * t;
        }
        else if (float p[3]; on_plane(start, drag.axis, o, m, p))
        {
            float side[3], v[3];
            cross(drag.axis, drag.other, side);
            for (int i = 0; i < 3; ++i)
                v[i] = p[i] - drag.from[i];
            const float a = stepped(dot(v, drag.other), 0.5f), b = stepped(dot(v, side), 0.5f);
            for (int i = 0; i < 3; ++i)
                shift[i] = drag.other[i] * a + side[i] * b;
        }
        Mat back;
        if (invert(scene.world(n->parent), back)) // поворот и размер не трогаем, чтобы не накапливалась ошибка
        {
            const float p[3] = { start[0] + shift[0], start[1] + shift[1], start[2] + shift[2] };
            transform_point(back, p, n->position);
        }
    }
    else if (tool == Tool::rotate)
    {
        float p[3], a;
        if (std::fabs(dot(drag.axis, m)) > 0.12f && on_plane(start, drag.axis, o, m, p))
        {
            float v[3], side[3];
            for (int i = 0; i < 3; ++i)
                v[i] = p[i] - start[i];
            cross(drag.axis, drag.other, side);
            a = std::atan2(dot(v, side), dot(v, drag.other)) - drag.angle;
        }
        else // кольцо ребром к нам: крутим сдвигом мыши
            a = (mouse.x - drag.mouse_x + mouse.y - drag.mouse_y) * 0.01f;
        a = stepped(a / RAD, 15) * RAD;
        Mat to = drag.world;
        for (size_t i = 0; i < 3; ++i) // Родриг: поворот вокруг оси через центр узла
        {
            const float* v = &drag.world[i * 4];
            float c[3];
            cross(drag.axis, v, c);
            const float along_axis = dot(drag.axis, v) * (1 - std::cos(a));
            for (size_t k = 0; k < 3; ++k)
                to[i * 4 + k] = v[k] * std::cos(a) + c[k] * std::sin(a) + drag.axis[k] * along_axis;
        }
        scene.place(n->id, to);
        if (!scene.find(n->parent)) // без наклонённых родителей масштаб обязан остаться прежним
            std::memcpy(n->scale, drag.start.scale, 12);
    }
    else
    {
        float k = drag.handle == 6 ? 1 + (mouse.x - drag.mouse_x - mouse.y + drag.mouse_y) * 0.01f :
            std::fabs(drag.angle) > 1e-5f ? along(start, drag.axis, o, m) / drag.angle : 1;
        k = std::max(k, 0.01f);
        for (int i = 0; i < 3; ++i)
            if (drag.handle == 6 || drag.handle == i)
                n->scale[i] = std::max(stepped(std::fabs(drag.start.scale[i]) * k, 0.1f), 0.01f) * (drag.start.scale[i] < 0 ? -1.f : 1.f);
    }
    refresh();
}

void SceneEditor::viewport(int slot, const ImVec2& at, const ImVec2& size)
{
    Camera& camera = app.cameras[slot];
    ImGuiIO& io = ImGui::GetIO();
    const bool hovered = ImGui::IsItemHovered(), right = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* p = ImGui::AcceptDragDropPayload("файл"))
            dropped.assign(static_cast<const char*>(p->Data), size_t(p->DataSize));
        ImGui::EndDragDropTarget();
        if (!dropped.empty())
            drop(dropped, slot, at, size);
        dropped.clear();
    }

    // Камера.
    if (ImGui::IsItemActive() && drag.handle < 0)
    {
        const bool middle = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        if (middle || (camera.axis != Axis::free && right))
            camera.pan(io.MouseDelta.x, io.MouseDelta.y, size.y);
        else if (right)
            camera.turn(io.MouseDelta.x, io.MouseDelta.y);
        else if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyAlt && camera.axis == Axis::free)
            camera.look(io.MouseDelta.x, io.MouseDelta.y);
    }
    if (hovered && io.MouseWheel != 0)
        camera.zoom(io.MouseWheel);
    if (right && camera.axis == Axis::free)
    {
        const auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k) ? 1.f : 0.f; };
        camera.fly(key(ImGuiKey_D) - key(ImGuiKey_A), key(ImGuiKey_E) - key(ImGuiKey_Q), key(ImGuiKey_W) - key(ImGuiKey_S), io.DeltaTime * (io.KeyShift ? 4.f : 1.f));
    }

    draw->PushClipRect(at, { at.x + size.x, at.y + size.y }, true);
    // Чего не видно само: свет, камеры, точки спауна.
    u32 icon = 0;
    for (const Node& n : scene.nodes)
    {
        if (n.kind == NodeKind::model || n.kind == NodeKind::group || !scene.shown(n.id))
            continue;
        const Mat w = scene.world(n.id);
        ImVec2 p, q;
        if (!project(slot, at, size, &w[12], p))
            continue;
        const bool on = n.id == selected;
        const ImU32 c = on ? bright : n.kind == NodeKind::camera ? IM_COL32(150, 190, 240, 255) : n.kind == NodeKind::spawn ? IM_COL32(140, 210, 130, 255) : IM_COL32(245, 220, 130, 255);
        if (hovered && std::hypot(io.MousePos.x - p.x, io.MousePos.y - p.y) < 12)
            icon = n.id;
        const auto shift = [&](float x, float y, float z, ImVec2& out)
        {
            const float l[3] = { x, y, z };
            float world[3];
            transform_point(w, l, world);
            return project(slot, at, size, world, out);
        };
        if (n.kind == NodeKind::camera)
        {
            const float k = std::tan(n.fov * RAD / 2) * 0.8f;
            ImVec2 corner[4];
            if (shift(-k * 1.6f, k, 0.8f, corner[0]) && shift(k * 1.6f, k, 0.8f, corner[1]) && shift(k * 1.6f, -k, 0.8f, corner[2]) && shift(-k * 1.6f, -k, 0.8f, corner[3]))
                for (int i = 0; i < 4; ++i)
                {
                    draw->AddLine(p, corner[i], c);
                    draw->AddLine(corner[i], corner[(i + 1) % 4], c);
                }
        }
        else if (n.kind == NodeKind::spawn)
        {
            if (shift(0, 1.8f, 0, q))
                draw->AddLine(p, q, c, 2);
            if (shift(0, 0, 0.7f, q))
                draw->AddLine(p, q, c, 2);
        }
        else if (n.kind == NodeKind::sun && shift(0, 0, 1.5f, q))
            draw->AddLine(p, q, c, 2);
        draw->AddCircleFilled(p, 6, c);
        draw->AddCircle(p, 6, IM_COL32(20, 22, 24, 255));
        if (n.kind == NodeKind::light && on) // докуда светит
        {
            ImVec2 ring[49];
            for (int a = 0; a < 3; ++a)
            {
                int have = 0;
                for (int k = 0; k <= 48; ++k)
                {
                    float v[3]{};
                    v[(a + 1) % 3] = n.range * std::cos(float(k) / 48 * 360 * RAD);
                    v[(a + 2) % 3] = n.range * std::sin(float(k) / 48 * 360 * RAD);
                    for (size_t i = 0; i < 3; ++i)
                        v[i] += w[12 + i];
                    if (!project(slot, at, size, v, ring[have]))
                        break;
                    ++have;
                }
                if (have == 49)
                    draw->AddPolyline(ring, have, IM_COL32(245, 220, 130, 90), 0, 1);
            }
        }
    }
    if (Box b; selected && shown.bounds(scene, selected, b))
        for (int a = 0; a < 8; ++a)
            for (int bit = 1; bit < 8; bit <<= 1)
                if (!(a & bit))
                {
                    const auto corner = [&](int c, ImVec2& out)
                    {
                        const float v[3] = { c & 1 ? b.max[0] : b.min[0], c & 2 ? b.max[1] : b.min[1], c & 4 ? b.max[2] : b.min[2] };
                        return project(slot, at, size, v, out);
                    };
                    if (ImVec2 x, y; corner(a, x) && corner(a | bit, y))
                        draw->AddLine(x, y, IM_COL32(255, 214, 92, 120));
                }
    const bool was = drag.handle >= 0;
    if (!right)
        gizmo(slot, at, size, draw, hovered);
    draw->PopClipRect();

    // Выделение -- щелчком, если не взялись за ручку.
    if (hovered && !was && drag.handle < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !io.KeyAlt)
    {
        float o[3], d[3], t;
        ray(slot, at, size, o, d);
        selected = scroll_to = icon ? icon : shown.pick(o, d, t);
        refresh();
    }
    if (io.WantTextInput || right || drag.handle >= 0 || !(hovered || ImGui::IsWindowFocused()))
        return;
    keys(slot, hovered); // команды -- один раз, в том виде, где мышь
}

// Клавиши сцены: над картинкой и в дереве узлов.
void SceneEditor::keys(int slot, bool commands)
{
    const ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput)
        return;
    const auto pressed = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    if (!io.KeyCtrl)
    {
        if (pressed(ImGuiKey_W))
            tool = Tool::move;
        if (pressed(ImGuiKey_E))
            tool = Tool::rotate;
        if (pressed(ImGuiKey_R))
            tool = Tool::scale;
    }
    if (!commands || keys_frame == ImGui::GetFrameCount())
        return;
    keys_frame = ImGui::GetFrameCount();
    Camera& camera = app.cameras[slot];
    if (pressed(ImGuiKey_Delete))
        act(selected, 1);
    if (pressed(ImGuiKey_End))
        act(selected, 3);
    if (io.KeyCtrl && pressed(ImGuiKey_D))
        act(selected, 0);
    if (pressed(ImGuiKey_F))
    {
        Box b = shown.model->box;
        if (const Node* n = scene.find(selected); n && !shown.bounds(scene, selected, b))
        {
            const Mat w = scene.world(selected);
            b = {};
            for (const float k : { -0.5f, 0.5f })
            {
                const float p[3] = { w[12] + k, w[13] + k, w[14] + k };
                b.add(p);
            }
        }
        const float yaw = camera.yaw, pitch = camera.pitch;
        camera.frame(b);
        camera.orbit = true;
        camera.yaw = yaw;
        camera.pitch = pitch;
        camera.look(0, 0);
    }
}
} // namespace xrsdk
