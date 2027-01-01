#include "hands.h"

#include "live.h"
#include "panels.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace xrsdk
{
constexpr float EYE = 1.7f, RAD = 3.14159265f / 180;

Hands::Hands(App& a, ScriptWindow& s) : app(a), script(s), catalog(a) {}
Hands::~Hands() = default;

// Ближайшее твёрдое на луче: предметы и сам уровень. id -- какой предмет, 0 -- не предмет.
float Hands::hit(const float* o, const float* d, u32& id, float* normal, u32 skip) const
{
    float best, far;
    id = world->things_model().pick(o, d, best, normal, skip);
    for (const Node& k : world->things().nodes) // у лампы геометрии нет: ловим шарик
        if (k.kind == NodeKind::light && k.id != skip)
        {
            const Mat w = world->things().world(k.id);
            const float p[3] = { w[12] - o[0], w[13] - o[1], w[14] - o[2] }, t = p[0] * d[0] + p[1] * d[1] + p[2] * d[2];
            if (t > 0 && t < best && p[0] * p[0] + p[1] * p[1] + p[2] * p[2] - t * t < 0.04f)
            {
                best = t;
                id = k.id;
            }
        }
    if (on_level && app.viewer.model())
    {
        float n[3]{};
        far = ray_model(*app.viewer.model(), o, d, n);
        if (far < best)
        {
            best = far;
            id = 0;
            if (normal)
                std::memcpy(normal, n, 12);
        }
    }
    return best;
}

void Hands::begin(HandsWorld& w, bool level)
{
    end();
    world = &w;
    document = app.document;
    on_level = level;
    Camera& c = app.cameras[3];
    c.orbit = false;
    // Стоим там, куда смотрела камера; если она и так у земли -- остаёмся на месте.
    const float down[3] = { 0, -1, 0 };
    float n[3], d[3];
    u32 id;
    c.direction(d);
    const float below = hit(c.pos, down, id, n, 0);
    fly = false;
    if (below < 6)
        c.pos[1] += EYE - below;
    else if (const float ahead = hit(c.pos, d, id, n, 0); ahead < 1e29f)
    {
        for (int i = 0; i < 3; ++i)
            c.pos[i] += d[i] * ahead - d[i] * std::min(ahead, 3.f) * (i != 1);
        float top[3] = { c.pos[0], c.pos[1] + 2, c.pos[2] };
        const float floor = hit(top, down, id, n, 0);
        c.pos[1] = (floor < 1e29f ? top[1] - floor : c.pos[1]) + EYE;
        c.pitch = -0.15f;
    }
    else
        fly = true;
    fall = 0;
    catalog.need(level);
}

void Hands::end()
{
    if (!world)
        return;
    cancel();
    live.reset();
    world->things_moved(0);
    world = nullptr;
    inventory = false;
}

void Hands::look(float dx, float dy)
{
    if (!captured())
        return;
    Camera& c = app.cameras[3];
    c.turn(dx * 0.55f, dy * 0.55f);
}

void Hands::walk(float dt)
{
    Camera& c = app.cameras[3];
    const auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k) ? 1.f : 0.f; };
    const float right = key(ImGuiKey_D) - key(ImGuiKey_A), ahead = key(ImGuiKey_W) - key(ImGuiKey_S), fast = ImGui::GetIO().KeyShift ? 2.2f : 1.f;
    if (fly)
    {
        const float was = c.speed;
        c.speed = 8;
        c.fly(right, key(ImGuiKey_Space) - key(ImGuiKey_LeftCtrl), ahead, dt * fast);
        c.speed = was;
        return;
    }
    const float l = std::hypot(right, ahead), speed = l > 0 ? 4.f * fast / l : 0;
    float move[3] = { (std::cos(c.yaw) * right + std::sin(c.yaw) * ahead) * speed * dt, 0, (std::cos(c.yaw) * ahead - std::sin(c.yaw) * right) * speed * dt };
    u32 id;
    float n[3];
    // Стены на высоте колена и груди: вдоль них скользим.
    for (int pass = 0; pass < 2; ++pass)
        for (const float height : { -1.1f, -0.4f })
        {
            const float length = std::hypot(move[0], move[2]);
            if (length < 1e-5f)
                break;
            const float from[3] = { c.pos[0], c.pos[1] + height, c.pos[2] }, d[3] = { move[0] / length, 0, move[2] / length };
            if (hit(from, d, id, n, held) > length + 0.35f || n[1] > 0.6f)
                continue;
            const float w = std::max(std::hypot(n[0], n[2]), 1e-4f), x = n[0] / w, z = n[2] / w, into = move[0] * x + move[2] * z;
            if (into < 0)
            {
                move[0] -= x * into;
                move[2] -= z * into;
            }
        }
    c.pos[0] += move[0];
    c.pos[2] += move[2];
    const float from[3] = { c.pos[0], c.pos[1] - EYE + 0.6f, c.pos[2] }, down[3] = { 0, -1, 0 };
    const float floor = hit(from, down, id, n, held); // ступенька до 0.6 м -- сама
    if (grounded && ImGui::IsKeyPressed(ImGuiKey_Space, false))
    {
        fall = 4.4f;
        grounded = false;
    }
    if (floor > 1e29f) // под ногами пустота: не падать же вечно
        fall = std::max(fall, 0.f);
    const float foot = from[1] - floor, step = fall * dt;
    if (floor < 1e29f && fall <= 0 && c.pos[1] - EYE + step <= foot + (grounded ? 0.3f : 0.f))
    {
        const float want = foot + EYE;
        c.pos[1] += (want - c.pos[1]) * std::min(1.f, dt * 18); // по ступенькам без рывков
        if (want - c.pos[1] > 0.5f || c.pos[1] - want > 0.35f)
            c.pos[1] = want;
        fall = 0;
        grounded = true;
    }
    else
    {
        c.pos[1] += step;
        fall -= floor < 1e29f || fall > 0 ? 9.81f * dt : 0;
        grounded = false;
    }
}

void Hands::take(const Thing& t)
{
    cancel();
    held = world->thing_put(t);
    if (!held)
        return;
    last = t;
    fresh = true;
    Node turn;
    turn.rotation[0] = app.cameras[3].yaw / RAD + 180; // лицом к нам
    pose = turn.local();
    carry();
}

// Предмет в руках: прижат к тому, на что смотрим, а если это далеко -- висит перед глазами.
void Hands::carry()
{
    const Camera& c = app.cameras[3];
    float d[3], n[3] = { 0, 1, 0 };
    c.direction(d);
    u32 id;
    const float far = hit(c.pos, d, id, n, held);
    pose[12] = pose[13] = pose[14] = 0;
    world->things().place(held, pose);
    world->things_moved(held);
    Box b;
    if (!world->things_model().bounds(world->things(), held, b))
        for (const float s : { -0.1f, 0.1f })
        {
            const float p[3] = { s, s, s };
            b.add(p);
        }
    const bool touch = far < reach + 1.5f;
    for (size_t i = 0; i < 3; ++i)
        pose[12 + i] = c.pos[i] + d[i] * (touch ? far : reach);
    if (touch)
    {
        float deep = 1e30f; // самый утопленный угол ящика должен лечь на плоскость
        for (int k = 0; k < 8; ++k)
            deep = std::min(deep, (k & 1 ? b.max[0] : b.min[0]) * n[0] + (k & 2 ? b.max[1] : b.min[1]) * n[1] + (k & 4 ? b.max[2] : b.min[2]) * n[2]);
        for (size_t i = 0; i < 3; ++i)
            pose[12 + i] -= n[i] * deep;
    }
    else
        for (size_t i = 0; i < 3; ++i)
            pose[12 + i] -= (b.min[i] + b.max[i]) / 2;
    world->things().place(held, pose);
    world->things_moved(held);
}

void Hands::release()
{
    Box b;
    if (falls && world->things_model().bounds(world->things(), held, b))
    {
        const float from[3] = { (b.min[0] + b.max[0]) / 2, b.min[1] + 0.05f, (b.min[2] + b.max[2]) / 2 }, down[3] = { 0, -1, 0 };
        float n[3];
        u32 id;
        if (const float far = hit(from, down, id, n, held); far < 1e29f)
        {
            pose[13] -= far - 0.05f;
            world->things().place(held, pose);
        }
    }
    const bool again = fresh && ImGui::GetIO().KeyShift;
    world->thing_done(held);
    held = 0;
    fresh = false;
    world->things_moved(0);
    if (again)
        take(Thing(last));
}

void Hands::cancel()
{
    if (!held)
        return;
    if (fresh)
        world->thing_drop(held);
    else
        world->things().place(held, start);
    held = 0;
    fresh = false;
    world->things_moved(0);
}

void Hands::play(bool on)
{
    cancel();
    live.reset();
    if (!on)
        return;
    live = std::make_unique<Live>(app, *world, [this](const float* o, const float* d, u32 skip)
        {
            u32 id;
            return hit(o, d, id, nullptr, skip);
        });
    if (!live->count())
    {
        if (!live->failed)
            app.log("Оживлять нечего: наведитесь на предмет и нажмите E, чтобы написать ему скрипт", 1);
        live.reset();
    }
}

void Hands::viewport(const ImVec2& at, const ImVec2& size, bool left, bool right)
{
    const ImGuiIO& io = ImGui::GetIO();
    const float dt = std::min(io.DeltaTime, 0.05f);
    Camera& c = app.cameras[3];
    const auto pressed = [&](ImGuiKey k) { return captured() && !io.WantTextInput && ImGui::IsKeyPressed(k, false); };
    const bool first = !was_free && captured(); // щелчок, которым закрыли окно, предмет не трогает
    was_free = !captured();
    if (captured())
        walk(dt);
    float d[3], n[3];
    c.direction(d);
    u32 id = 0;
    const float far = hit(c.pos, d, id, n, held);
    if (!id && !held) // сквозь ноги и ручки -- тоже попадание
        id = world->things_model().pick_loosely(c.pos, d, std::min(far, 12.f));
    aimed = held || (far > 12 && !id) ? 0 : id;
    if (live)
    {
        float f[3], r[3], u[3];
        c.basis(f, r, u);
        live->update(dt, c.pos, r);
    }
    const auto big = [&](u32 k)
    {
        Box b;
        if (!world->things_model().bounds(world->things(), k, b))
            return false;
        return b.max[0] - b.min[0] > 12 || b.max[1] - b.min[1] > 12 || b.max[2] - b.min[2] > 12;
    };

    if (pressed(ImGuiKey_V))
        fly = !fly, fall = 0;
    if (pressed(ImGuiKey_P))
        play(!live);
    else if (live)
    {
        if (pressed(ImGuiKey_E) && aimed)
            live->use(aimed);
        if (left && first && aimed)
            live->hit(aimed);
        if (pressed(ImGuiKey_Escape))
            play(false);
    }
    else
    {
        if (pressed(ImGuiKey_Q) || pressed(ImGuiKey_Tab))
        {
            cancel();
            inventory = opening = true;
        }
        if (pressed(ImGuiKey_G))
            falls = !falls;
        if (held)
        {
            if (io.MouseWheel != 0 && captured())
                reach = std::clamp(reach + io.MouseWheel * 0.5f, 1.f, 30.f);
            float turn[3]{};
            turn[0] = pressed(ImGuiKey_R) ? 15.f : 0;
            turn[1] = pressed(ImGuiKey_T) ? 15.f : 0;
            if (turn[0] != 0 || turn[1] != 0)
            {
                Node k;
                for (int i = 0; i < 3; ++i)
                    k.rotation[i] = io.KeyShift ? -turn[i] : turn[i];
                pose = multiply(pose, k.local());
            }
            carry();
            if (left && first)
                release();
            else if (right || pressed(ImGuiKey_Escape))
                cancel();
        }
        else
        {
            if (left && first && aimed && !big(aimed))
            {
                held = aimed;
                start = pose = world->things().world(held);
                reach = std::clamp(far, 1.5f, 30.f);
            }
            if (pressed(ImGuiKey_E) && aimed)
                script.open(*world, aimed);
            if (pressed(ImGuiKey_Delete) && aimed && !big(aimed))
                world->thing_erase(aimed);
            if (io.KeyCtrl && pressed(ImGuiKey_Z))
                world->things_undo();
            if (pressed(ImGuiKey_Escape))
            {
                end();
                return;
            }
        }
    }

    // Поверх картинки.
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 mid{ at.x + size.x / 2, at.y + size.y / 2 };
    const auto shadowed = [&](ImVec2 p, ImU32 color, const std::string& s, float scale = 1)
    {
        const float f = ImGui::GetFontSize() * scale;
        p.x -= ImGui::CalcTextSize(s.c_str()).x * scale / 2;
        draw->AddText(nullptr, f, { p.x + 1, p.y + 1 }, IM_COL32(0, 0, 0, 220), s.c_str());
        draw->AddText(nullptr, f, p, color, s.c_str());
    };
    draw->PushClipRect(at, { at.x + size.x, at.y + size.y }, true);
    const Matrix vp = c.view_projection(size.x / size.y, app.viewer.range());
    for (const Node& k : world->things().nodes)
        if (k.kind == NodeKind::light)
        {
            const Mat w = world->things().world(k.id);
            float p[4];
            for (int j = 0; j < 4; ++j)
                p[j] = w[12] * vp.m[j] + w[13] * vp.m[4 + j] + w[14] * vp.m[8 + j] + vp.m[12 + j];
            if (p[3] > 0.05f)
                draw->AddCircleFilled({ at.x + (p[0] / p[3] + 1) * size.x / 2, at.y + (1 - p[1] / p[3]) * size.y / 2 }, std::clamp(0.1f / p[3] * size.y, 3.f, 40.f), IM_COL32(250, 220, 120, 200));
        }
    const ImU32 cross = aimed && !big(aimed) ? IM_COL32(255, 214, 92, 255) : IM_COL32(235, 238, 242, 210);
    draw->AddCircleFilled(mid, 2.5f, cross);
    draw->AddCircle(mid, aimed || held ? 9.f : 6.f, cross);
    const float line = ImGui::GetTextLineHeightWithSpacing();
    const std::string place = format("%.1f  %.1f  %.1f", c.pos[0], c.pos[1] - (fly ? 0 : EYE), c.pos[2]); // где стоим: пригодится для спауна
    shadowed({ at.x + size.x - ImGui::CalcTextSize(place.c_str()).x / 2 - 9, at.y + 6 }, IM_COL32(200, 204, 210, 255), place);
    if (const Node* k = world->things().find(held ? held : aimed))
    {
        shadowed({ mid.x, mid.y + 16 }, cross, k->name);
        if (!k->script.empty())
            shadowed({ mid.x, mid.y + 16 + line }, IM_COL32(150, 205, 140, 255), "скрипт: " + k->script);
        if (live)
            if (const std::string tip = live->tip(k->id); !tip.empty())
                shadowed({ mid.x, mid.y + 16 + line * 2 }, IM_COL32(235, 238, 242, 255), tip + " [E]");
    }
    if (live)
    {
        if (live->line_left > 0)
            shadowed({ mid.x, at.y + size.y * 0.76f }, IM_COL32(240, 217, 182, 255), live->line, 1.4f);
        float y = at.y + 30;
        for (const std::string& s : live->playing())
        {
            draw->AddText({ at.x + 9, y }, IM_COL32(150, 205, 140, 255), ("звук: " + s).c_str());
            y += line;
        }
        draw->AddRect({ at.x + 1, at.y + 1 }, { at.x + size.x - 1, at.y + size.y - 1 }, IM_COL32(110, 180, 90, 255), 0, 0, 2);
    }
    const std::string help = live ? "Предметы живут. ЛКМ — ударить, E — использовать, P или Esc — остановить и вернуть как было" :
        held ? std::string("ЛКМ — поставить") + (fresh ? " (с Shift — и взять ещё)" : "") + ", ПКМ — вернуть, колесо — ближе и дальше, R и T — повернуть, G — " + (falls ? "падает на пол" : "висит в воздухе") :
               std::string("Q — инвентарь, ЛКМ — взять, E — скрипт, P — оживить, Del — удалить, Ctrl+Z — отменить, V — ") + (fly ? "ходить" : "летать") + ", Esc — выйти";
    const ImVec2 wide = ImGui::CalcTextSize(help.c_str());
    draw->AddRectFilled({ mid.x - wide.x / 2 - 8, at.y + size.y - line - 8 }, { mid.x + wide.x / 2 + 8, at.y + size.y - 4 }, IM_COL32(15, 17, 19, 170), 4);
    draw->AddText({ mid.x - wide.x / 2, at.y + size.y - line - 4 }, IM_COL32(225, 228, 232, 255), help.c_str());
    draw->PopClipRect();
}

void Hands::check()
{
    if (!world || document == app.document)
        return;
    world = nullptr; // его уже нет, трогать нельзя
    held = 0;
    inventory = false;
    if (live)
        live->abandon();
    live.reset();
}

void Hands::draw()
{
    if (!world)
        return;
    catalog.need(on_level);
    if (inventory)
        inventory_window();
}

void Hands::inventory_window()
{
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    const float em = ImGui::GetFontSize();
    if (opening)
        ImGui::OpenPopup("Инвентарь");
    ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSize({ std::min(screen.x * 0.8f, em * 62), std::min(screen.y * 0.82f, em * 42) });
    if (!ImGui::BeginPopupModal("Инвентарь", &inventory, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
    {
        inventory = opening;
        return;
    }
    if (opening)
        ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##поиск", "поиск: название, модель или секция", search.data(), search.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &search);
    const Thing* picked = nullptr;
    if (!catalog.ready())
        ImGui::TextDisabled("Собираю список...");
    else
    {
        ImGui::BeginChild("группы", { em * 13, 0 }, ImGuiChildFlags_Borders);
        if (ImGui::Selectable("Всё", group.empty()))
            group.clear();
        for (const std::string& g : catalog.groups)
            if (ImGui::Selectable(g.c_str(), group == g))
                group = g;
        ImGui::EndChild();
        ImGui::SameLine();
        ImGui::BeginChild("вещи", { 0, 0 }, ImGuiChildFlags_Borders);
        const std::string want = lower(trim(search));
        std::vector<const Thing*> fit;
        for (const Thing& t : catalog.list)
            if ((group.empty() || t.group == group) &&
                (want.empty() || lower(t.title).find(want) != std::string::npos || t.model.find(want) != std::string::npos || t.section.find(want) != std::string::npos))
                fit.push_back(&t);
        if (fit.empty())
            ImGui::TextWrapped(catalog.list.empty() ? "Пусто. Свои модели добавляются через «Файл» — «Импорт своих файлов» с галочкой «Предмет с физикой»" : "Ничего не нашлось");
        const float cell = 96 + 16, tall = 96 + ImGui::GetTextLineHeightWithSpacing() + 12;
        const int columns = std::max(1, int(ImGui::GetContentRegionAvail().x / cell));
        ImGuiListClipper clip;
        clip.Begin(int((fit.size() + size_t(columns) - 1) / size_t(columns)), tall);
        while (clip.Step())
            for (int r = clip.DisplayStart; r < clip.DisplayEnd; ++r)
                for (int k = 0; k < columns && size_t(r * columns + k) < fit.size(); ++k)
                {
                    const Thing& t = *fit[size_t(r * columns + k)];
                    if (k)
                        ImGui::SameLine(float(k) * cell);
                    ImGui::PushID(r * columns + k);
                    const ImVec2 p = ImGui::GetCursorScreenPos();
                    if (ImGui::Selectable("##вещь", false, 0, { cell - 8, tall - 8 }))
                        picked = &t;
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%s\n%s%s%s", t.title.c_str(), t.section.c_str(), t.section.empty() ? "" : "\n", t.model.c_str());
                    ImDrawList* d = ImGui::GetWindowDrawList();
                    d->AddRectFilled({ p.x + 4, p.y + 2 }, { p.x + 100, p.y + 98 }, IM_COL32(28, 30, 33, 255), 3);
                    if (const GLuint i = catalog.icon(t))
                        d->AddImage(ImTextureRef(ImTextureID(i)), { p.x + 4, p.y + 2 }, { p.x + 100, p.y + 98 }, { 0, 1 }, { 1, 0 });
                    else if (t.model == "light")
                        d->AddCircleFilled({ p.x + 52, p.y + 50 }, 16, IM_COL32(250, 220, 120, 255));
                    d->PushClipRect({ p.x, p.y }, { p.x + 102, p.y + tall }, true);
                    const float w = ImGui::CalcTextSize(t.title.c_str()).x;
                    d->AddText({ p.x + std::max(4.f, 52 - w / 2), p.y + 100 }, IM_COL32(215, 218, 223, 255), t.title.c_str());
                    d->PopClipRect();
                    ImGui::PopID();
                }
        ImGui::EndChild();
        catalog.poll();
    }
    const bool just = std::exchange(opening, false); // та же клавиша, что открыла, закрывать не должна
    if (picked || (!just && (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || (ImGui::IsKeyPressed(ImGuiKey_Q, false) && !ImGui::GetIO().WantTextInput))))
    {
        inventory = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (picked)
        take(Thing(*picked));
}
} // namespace xrsdk
