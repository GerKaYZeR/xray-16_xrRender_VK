#include "panels.h"

#include "scene_editor.h"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace xrsdk
{
ImFont* mono_font = nullptr;

bool load_fonts(float size)
{
    ImGuiIO& io = ImGui::GetIO();
    const auto first = [&](std::initializer_list<const char*> list) -> ImFont*
    {
        for (const char* p : list)
            if (fs::exists(p))
                return io.Fonts->AddFontFromFileTTF(p, size);
        return nullptr;
    };
    const ImFont* text = first({ "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "C:/Windows/Fonts/segoeui.ttf", "/System/Library/Fonts/Supplemental/Arial Unicode.ttf" });
    mono_font = first({ "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", "/usr/share/fonts/dejavu/DejaVuSansMono.ttf",
        "C:/Windows/Fonts/consola.ttf" });
    return text != nullptr;
}

void theme(float scale)
{
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowRounding = s.ChildRounding = s.FrameRounding = s.PopupRounding = s.GrabRounding = s.TabRounding = 3;
    s.WindowBorderSize = 0;
    s.FrameBorderSize = 1;
    s.FramePadding = { 8, 4 };
    s.ItemSpacing = { 8, 5 };
    s.WindowPadding = { 8, 8 };
    s.IndentSpacing = 16;
    s.ScrollbarSize = 13;
    s.TabBarOverlineSize = 2;
    ImVec4* c = s.Colors;
    const ImVec4 back{ 0.125f, 0.133f, 0.145f, 1 }, panel{ 0.160f, 0.170f, 0.184f, 1 }, field{ 0.095f, 0.102f, 0.112f, 1 }, line{ 0.235f, 0.248f, 0.268f, 1 };
    const ImVec4 accent{ 0.78f, 0.60f, 0.25f, 1 };
    c[ImGuiCol_WindowBg] = panel;
    c[ImGuiCol_ChildBg] = { 0, 0, 0, 0 };
    c[ImGuiCol_PopupBg] = { 0.13f, 0.14f, 0.15f, 0.98f };
    c[ImGuiCol_FrameBg] = field;
    c[ImGuiCol_FrameBgHovered] = { 0.14f, 0.15f, 0.165f, 1 };
    c[ImGuiCol_FrameBgActive] = { 0.17f, 0.18f, 0.20f, 1 };
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgActive] = c[ImGuiCol_MenuBarBg] = back;
    c[ImGuiCol_DockingEmptyBg] = back;
    c[ImGuiCol_Border] = { 0.30f, 0.32f, 0.35f, 0.7f };
    c[ImGuiCol_Separator] = line;
    c[ImGuiCol_Button] = { 0.215f, 0.230f, 0.250f, 1 };
    c[ImGuiCol_ButtonHovered] = { 0.28f, 0.30f, 0.33f, 1 };
    c[ImGuiCol_ButtonActive] = { 0.34f, 0.36f, 0.39f, 1 };
    c[ImGuiCol_Header] = { 0.26f, 0.28f, 0.31f, 1 };
    c[ImGuiCol_HeaderHovered] = { 0.23f, 0.25f, 0.28f, 1 };
    c[ImGuiCol_HeaderActive] = { 0.31f, 0.33f, 0.37f, 1 };
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = back;
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = panel;
    c[ImGuiCol_TabHovered] = { 0.25f, 0.27f, 0.30f, 1 };
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmedSelectedOverline] = line;
    c[ImGuiCol_CheckMark] = c[ImGuiCol_SliderGrab] = c[ImGuiCol_PlotHistogram] = accent;
    c[ImGuiCol_SliderGrabActive] = { 0.88f, 0.70f, 0.34f, 1 };
    c[ImGuiCol_DockingPreview] = { 0.78f, 0.60f, 0.25f, 0.5f };
    c[ImGuiCol_TextSelectedBg] = { 0.78f, 0.60f, 0.25f, 0.35f };
    s.ScaleAllSizes(scale);
}

int grow(ImGuiInputTextCallbackData* d)
{
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        auto* s = static_cast<std::string*>(d->UserData);
        s->resize(size_t(d->BufTextLen));
        d->Buf = s->data();
    }
    return 0;
}

static void row(const char* name, const std::string& value)
{
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextDisabled("%s", name);
    ImGui::TableNextColumn();
    ImGui::TextWrapped("%s", value.c_str());
}

static bool table(const char* id)
{
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp))
        return false;
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    return true;
}

// ---------------------------------------------------------------------------------------------------- окно целиком

void Panels::draw()
{
    hands.check();
    menu();
    const float status_height = ImGui::GetFrameHeight();
    const ImGuiViewport* v = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(v->WorkPos);
    ImGui::SetNextWindowSize({ v->WorkSize.x, v->WorkSize.y - status_height });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 0, 0 });
    ImGui::Begin("##главное", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
        ImGuiWindowFlags_NoNavFocus);
    ImGui::PopStyleVar();
    const ImGuiID dock = ImGui::GetID("dock");
    if (layout_reset || !ImGui::DockBuilderGetNode(dock))
    {
        layout_reset = false;
        ImGui::DockBuilderRemoveNode(dock);
        ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(dock, { v->WorkSize.x, v->WorkSize.y - status_height });
        ImGuiID centre = dock;
        const ImGuiID left = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Left, 0.23f, nullptr, &centre);
        ImGuiID files_node = left;
        const ImGuiID scene_node = ImGui::DockBuilderSplitNode(left, ImGuiDir_Up, 0.4f, nullptr, &files_node);
        const ImGuiID right = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Right, 0.27f, nullptr, &centre);
        const ImGuiID bottom = ImGui::DockBuilderSplitNode(centre, ImGuiDir_Down, 0.24f, nullptr, &centre);
        ImGui::DockBuilderDockWindow("Сцена", scene_node);
        ImGui::DockBuilderDockWindow("Файлы", files_node);
        ImGui::DockBuilderDockWindow("Просмотр", centre);
        ImGui::DockBuilderDockWindow("Сведения", right);
        ImGui::DockBuilderDockWindow("Проект", right);
        ImGui::DockBuilderDockWindow("Спаун", right);
        ImGui::DockBuilderDockWindow("Журнал", bottom);
        ImGui::DockBuilderDockWindow("Проверка", bottom);
        ImGui::DockBuilderFinish(dock);
    }
    ImGui::DockSpace(dock);
    ImGui::End();
    scene_panel();
    files();
    viewer();
    inspector(); // кто первый, та вкладка и открыта
    project_panel();
    spawn.draw();
    hands.draw();
    script.draw();
    log_panel();
    problems_panel();
    status(status_height);
    if (show_start || (!app.vfs && !app.jobs.busy()))
        start_window();
    picker.draw();
    import_window();
    unsaved_window();
}

void Panels::menu()
{
    if (!ImGui::BeginMainMenuBar())
        return;
    if (ImGui::BeginMenu("Файл"))
    {
        if (ImGui::MenuItem("Проекты..."))
            show_start = true;
        if (ImGui::MenuItem("Импорт своих файлов...", nullptr, false, !app.project.folder.empty()))
            picker.ask("Картинки, модели, звук, видео", home_folder(), [](const std::string& n) { return can_import(n); }, [this](const std::vector<std::string>& f) { offer_import(f); });
        ImGui::Separator();
        if (ImGui::MenuItem("Сохранить", "Ctrl+S", false, app.doc.dirty))
            app.save_document();
        if (ImGui::MenuItem("Взять в проект", nullptr, false, !app.doc.path.empty() && !app.project.folder.empty() && !app.doc.data.empty()))
            app.take_to_project(app.doc.path);
        ImGui::Separator();
        if (ImGui::MenuItem("Выход"))
            ask_quit();
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Уровень", !app.levels.empty()))
    {
        for (const std::string& l : app.levels)
            if (ImGui::MenuItem(file_name(l).c_str()))
                open_level(l);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Спаун", app.vfs != nullptr && !app.project.folder.empty() && !app.project.own()))
    {
        const bool ready = !app.jobs.busy();
        std::error_code ec;
        const bool have = fs::exists(app.project.spawn() / "all.ltx", ec);
        if (ImGui::MenuItem("Распаковать all.spawn", nullptr, false, ready && !have))
            app.spawn_unpack();
        if (have && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Уже распакован в %s.\nЧтобы начать заново, уберите эту папку", path_utf8(app.project.spawn()).c_str());
        if (ImGui::MenuItem("Собрать all.spawn", nullptr, false, ready && have))
        {
            if (spawn.flush())
                app.spawn_pack();
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Сборка", app.vfs != nullptr))
    {
        const bool ready = !app.project.folder.empty() && !app.jobs.busy();
        if (ImGui::MenuItem(app.project.own() ? "Ресурсы для ПК" : "Мод для ПК", nullptr, false, ready))
            app.build(Target::pc);
        if (ImGui::MenuItem(app.project.own() ? "Ресурсы для Android" : "Мод для Android", nullptr, false, ready))
            app.build(Target::android);
        if (ImGui::MenuItem(app.project.own() ? "Ресурсы для обеих платформ" : "Мод для обеих платформ", nullptr, false, ready))
        {
            app.build(Target::pc);
            app.build(Target::android);
        }
        ImGui::Separator();
        if (ImGui::MenuItem(app.project.own() ? "Запустить сцену в движке" : "Запустить игру с модом", "F5", false, ready))
            app.launch();
        if (app.project.own())
        {
            if (ImGui::MenuItem("Собрать готовую игру", nullptr, false, ready))
                app.export_game();
            std::error_code ec;
            const bool there = fs::exists(app.project.gamedata() / "scenes/poligon.xrscene", ec);
            if (ImGui::MenuItem(there ? "Открыть полигон шейдеров" : "Добавить полигон шейдеров", nullptr, false, ready && !app.doc.dirty))
                there ? open_file("scenes\\poligon.xrscene") : app.add_testground();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Проверить текстуры", nullptr, false, !app.jobs.busy()))
            app.check_files("textures\\");
        if (ImGui::MenuItem("Проверить модели", nullptr, false, !app.jobs.busy()))
            app.check_files("meshes\\");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Вид"))
    {
        ImGui::MenuItem("Четыре вида", "F4", &quad);
        ImGui::MenuItem("Сетка", nullptr, &app.view.grid);
        ImGui::MenuItem("Каркас", nullptr, &app.view.wire);
        ImGui::MenuItem("Кости", nullptr, &app.view.bones);
        ImGui::MenuItem("Показывать изнанку", nullptr, &app.view.backfaces);
        ImGui::Separator();
        if (ImGui::MenuItem("Расставить панели заново"))
            layout_reset = true;
        ImGui::EndMenu();
    }
    ImGui::EndMainMenuBar();
    const ImGuiIO& io = ImGui::GetIO();
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && app.doc.dirty)
        app.save_document();
    if (io.KeyCtrl && app.scene && !io.WantTextInput && !hands.active()) // у рук своя отмена
    {
        if (ImGui::IsKeyPressed(io.KeyShift ? ImGuiKey_Z : ImGuiKey_Y))
            app.scene->redo();
        else if (ImGui::IsKeyPressed(ImGuiKey_Z))
            app.scene->undo();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F4, false))
        quad = !quad;
    if (ImGui::IsKeyPressed(ImGuiKey_F5, false) && !app.jobs.busy())
        app.launch();
}

// ---------------------------------------------------------------------------------------------------- файлы

void Panels::file_menu(const std::string& path)
{
    if (!ImGui::BeginPopupContextItem())
        return;
    if (ImGui::MenuItem("Открыть"))
        open_file(path);
    if (ImGui::MenuItem("Взять в проект", nullptr, false, !app.project.folder.empty()))
        app.take_to_project(path);
    if (ImGui::MenuItem("Скопировать путь"))
        ImGui::SetClipboardText(path.c_str());
    ImGui::EndPopup();
}

// Файлы отсортированы, поэтому папка -- это просто отрезок списка.
void Panels::tree(size_t from, size_t to, size_t depth)
{
    const std::vector<File>& list = app.vfs->files();
    const auto index = [&](size_t i) -> const File& { return list[found.empty() ? i : found[i]]; };
    const u32 mine = app.vfs->sources.empty() || !app.vfs->sources.back().project ? ~0u : u32(app.vfs->sources.size() - 1);
    std::vector<size_t> plain;
    for (size_t i = from; i < to;)
    {
        const std::string& path = index(i).path;
        const size_t slash = path.find('\\', depth);
        if (slash == std::string::npos)
        {
            plain.push_back(i++);
            continue;
        }
        const std::string_view folder(path.data(), slash + 1);
        size_t low = i + 1, high = to; // конец отрезка -- делением пополам
        while (low < high)
        {
            const size_t mid = (low + high) / 2;
            if (std::string_view(index(mid).path).substr(0, folder.size()) == folder)
                low = mid + 1;
            else
                high = mid;
        }
        const std::string name = path.substr(depth, slash - depth);
        ImGui::PushID(path.data(), path.data() + slash);
        const bool open = ImGui::TreeNodeEx("##папка", search[0] && low - i < 60 ? ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth : ImGuiTreeNodeFlags_SpanAvailWidth,
            "%s", name.c_str());
        if (ImGui::GetContentRegionAvail().x > 0)
        {
            const std::string count = format("%zu", low - i);
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(count.c_str()).x);
            ImGui::TextDisabled("%s", count.c_str());
        }
        if (open)
        {
            const std::string level = std::string(folder.substr(0, folder.size() - 1));
            if (folder.rfind("levels\\", 0) == 0 && depth == 7 && ImGui::SmallButton("Показать уровень"))
                open_level(level);
            tree(i, low, slash + 1);
            ImGui::TreePop();
        }
        ImGui::PopID();
        i = low;
    }
    ImGuiListClipper clip; // в папке бывает по пять тысяч файлов
    clip.Begin(int(plain.size()));
    while (clip.Step())
        for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k)
        {
            const File& f = index(plain[size_t(k)]);
            ImGui::PushID(int(plain[size_t(k)]));
            const bool own = f.source == mine;
            if (own)
                ImGui::PushStyleColor(ImGuiCol_Text, { 0.90f, 0.74f, 0.40f, 1 });
            if (ImGui::Selectable(f.path.c_str() + depth, app.doc.path == f.path))
                open_file(f.path);
            if (own)
                ImGui::PopStyleColor();
            if (ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload("файл", f.path.data(), f.path.size());
                ImGui::TextUnformatted(file_name(f.path).c_str());
                ImGui::EndDragDropSource();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s\n%s, %s", f.path.c_str(), app.vfs->sources[f.source].title.c_str(), human_size(f.size).c_str());
            file_menu(f.path);
            ImGui::PopID();
        }
}

void Panels::files()
{
    if (ImGui::Begin("Файлы"))
    {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##поиск", "поиск: часть пути, можно несколько слов", search, sizeof search);
        if (app.vfs && !app.project.folder.empty())
            ImGui::Checkbox("Только файлы проекта", &only_project);
        if (!app.vfs)
            ImGui::TextDisabled("Проект не открыт");
        else if (app.vfs->files().empty())
            ImGui::TextWrapped("Пока пусто. Перетащите сюда картинки и модели или возьмите «Файл» — «Импорт своих файлов»");
        else
        {
            if (listed_version != app.files_version || listed_search != search || listed_project != only_project)
            {
                listed_version = app.files_version;
                listed_search = search;
                listed_project = only_project;
                found.clear();
                std::vector<std::string> words;
                std::string one;
                for (const char c : lower(search) + " ")
                    if (c == ' ')
                    {
                        if (!one.empty())
                            words.push_back(game_path(one));
                        one.clear();
                    }
                    else
                        one += c;
                if (!words.empty() || only_project)
                {
                    const u32 mine = u32(app.vfs->sources.size() - 1);
                    const auto& list = app.vfs->files();
                    for (u32 i = 0; i < list.size(); ++i)
                        if ((!only_project || (list[i].source == mine && app.vfs->sources[mine].project)) &&
                            std::all_of(words.begin(), words.end(), [&](const std::string& w) { return list[i].path.find(w) != std::string::npos; }))
                            found.push_back(i);
                }
            }
            const bool filtered = search[0] || only_project;
            ImGui::BeginChild("дерево");
            if (filtered && found.empty())
                ImGui::TextDisabled("Ничего не нашлось");
            else
                tree(0, filtered ? found.size() : app.vfs->files().size(), 0);
            ImGui::EndChild();
        }
    }
    ImGui::End();
}

// Сверху слева: дерево открытой сцены, а пока её нет -- что можно открыть.
void Panels::scene_panel()
{
    if (!ImGui::Begin("Сцена"))
    {
        ImGui::End();
        return;
    }
    if (!app.vfs)
        ImGui::TextDisabled("Проект не открыт");
    else if (app.scene)
    {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted((file_name(app.doc.path) + (app.doc.dirty ? " *" : "")).c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Сцены..."))
            ImGui::OpenPopup("сцены");
        if (ImGui::BeginPopup("сцены"))
        {
            for (const std::string& s : app.scenes)
                if (ImGui::MenuItem(s.c_str(), nullptr, s == app.doc.path))
                    open_file(s);
            ImGui::Separator();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 12);
            const bool enter = ImGui::InputTextWithHint("##новая", "название новой сцены", scene_name, sizeof scene_name, ImGuiInputTextFlags_EnterReturnsTrue);
            ImGui::SameLine();
            ImGui::BeginDisabled(trim(scene_name).empty() || app.doc.dirty);
            if ((ImGui::Button("Создать") || enter) && !trim(scene_name).empty() && !app.doc.dirty)
            {
                app.new_scene(scene_name);
                scene_name[0] = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            if (app.doc.dirty)
                ImGui::TextDisabled("сначала сохраните эту");
            ImGui::EndPopup();
        }
        if (app.scene)
            app.scene->hierarchy();
    }
    else
    {
        if (!app.project.folder.empty())
        {
            ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 5);
            ImGui::InputTextWithHint("##новая", "название новой сцены", scene_name, sizeof scene_name);
            ImGui::SameLine();
            ImGui::BeginDisabled(trim(scene_name).empty() || app.doc.dirty);
            if (ImGui::Button("Создать", { -1, 0 }))
            {
                app.new_scene(scene_name);
                scene_name[0] = 0;
            }
            ImGui::EndDisabled();
        }
        for (const std::string& s : app.scenes)
            if (ImGui::Selectable(s.c_str()))
                open_file(s);
        if (!app.levels.empty())
            ImGui::TextDisabled("Уровни игры");
        for (const std::string& l : app.levels)
            if (ImGui::Selectable(file_name(l).c_str(), app.doc.path == l))
                open_level(l);
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------------- просмотр

void Panels::viewport(int slot, float w, float h)
{
    Camera& camera = app.cameras[slot];
    const bool staged = app.scene != nullptr;
    if (hands.active() && slot == 3)
    {
        const GLuint picture = app.viewer.render(slot, int(w), int(h), camera, app.view, *app.textures);
        const ImVec2 corner = ImGui::GetCursorScreenPos();
        ImGui::Image(ImTextureRef(ImTextureID(picture)), { w, h }, { 0, 1 }, { 1, 0 });
        ImGui::SetCursorScreenPos(corner);
        ImGui::InvisibleButton("##руки", { w, h }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
        view_centre[0] = corner.x + w / 2;
        view_centre[1] = corner.y + h / 2;
        if (!app.scene)
            spawn.follow();
        hands.viewport(corner, { w, h }, ImGui::IsItemClicked(ImGuiMouseButton_Left), ImGui::IsItemClicked(ImGuiMouseButton_Right));
        return;
    }
    const GLuint image = app.viewer.render(slot, int(w), int(h), camera, app.view, *app.textures);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::Image(ImTextureRef(ImTextureID(image)), { w, h }, { 0, 1 }, { 1, 0 });
    ImGui::SetCursorScreenPos(at);
    ImGui::PushID(slot);
    ImGui::InvisibleButton("##вид", { w, h }, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
    ImGui::PopID();
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActive())
        active_view = slot;
    const bool taken = !staged && spawn.viewport(slot, at, { w, h }, ImGui::IsItemHovered());
    if (staged)
        app.scene->viewport(slot, at, { w, h });
    if (ImGui::IsItemActive() && !staged && !taken)
    {
        const bool pan = ImGui::IsMouseDown(ImGuiMouseButton_Middle) || (camera.axis != Axis::free) || (ImGui::IsMouseDown(ImGuiMouseButton_Left) && io.KeyShift);
        if (pan)
            camera.pan(io.MouseDelta.x, io.MouseDelta.y, h);
        else
            camera.look(camera.orbit ? io.MouseDelta.x : io.MouseDelta.x, io.MouseDelta.y);
    }
    if (ImGui::IsItemHovered() && !staged)
    {
        if (io.MouseWheel != 0)
            camera.zoom(io.MouseWheel);
        if (camera.axis == Axis::free && !io.WantTextInput)
        {
            const auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k) ? 1.f : 0.f; };
            const float r = key(ImGuiKey_D) - key(ImGuiKey_A), f = key(ImGuiKey_W) - key(ImGuiKey_S), u = key(ImGuiKey_E) - key(ImGuiKey_Q);
            if (r != 0 || f != 0 || u != 0)
            {
                camera.orbit = false;
                camera.fly(r, u, f, io.DeltaTime * (io.KeyShift ? 4.f : 1.f));
            }
        }
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && app.viewer.model())
            camera.frame(app.viewer.model()->box);
    }
    static const char* const names[] = { "X-Y спереди", "Y-Z сбоку", "X-Z сверху", "Камера" };
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddText({ at.x + 8, at.y + 6 }, IM_COL32(200, 205, 212, 200), names[slot]);
    if (quad)
        draw->AddRect(at, { at.x + w, at.y + h }, slot == active_view ? IM_COL32(200, 153, 64, 200) : IM_COL32(60, 64, 70, 255));
}

void Panels::viewer()
{
    if (!ImGui::Begin("Просмотр"))
    {
        ImGui::End();
        return;
    }
    Document& d = app.doc;
    if (d.kind == DocKind::none)
    {
        if (d.error.empty())
            ImGui::TextDisabled(app.project.own() ? "Откройте сцену или файл слева" : "Выберите файл слева или уровень в меню «Уровень»");
        else
            ImGui::TextColored({ 0.94f, 0.47f, 0.38f, 1 }, "%s: %s", d.path.c_str(), d.error.c_str());
        ImGui::End();
        return;
    }
    ImGui::AlignTextToFramePadding();
    if (d.kind != DocKind::scene) // у сцены имя -- над деревом узлов, здесь тесно
        ImGui::TextUnformatted((d.path + (d.dirty ? " *" : "")).c_str());
    if (d.kind == DocKind::scene)
    {
        ImGui::BeginDisabled(!d.dirty);
        if (ImGui::Button("Сохранить"))
            app.save_document();
        ImGui::EndDisabled();
        ImGui::SameLine();
        app.scene->toolbar();
        ImGui::SameLine();
        ImGui::Checkbox("Свет сцены", &app.viewer.lit);
    }
    if (d.kind == DocKind::model || d.kind == DocKind::scene)
    {
        static const char* const shades[] = { "Текстуры", "Без текстур", "Нормали", "Развёртка" };
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8);
        int shade = int(app.view.shade);
        if (ImGui::Combo("##вид материала", &shade, shades, 4))
            app.view.shade = Shade(shade);
        if (!app.scene)
        {
            ImGui::SameLine();
            ImGui::Checkbox("Каркас", &app.view.wire);
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(hands.active());
        ImGui::Checkbox("4 вида", &quad);
        ImGui::EndDisabled();
        HandsWorld* const world = app.scene ? static_cast<HandsWorld*>(app.scene.get()) : spawn.on_level() ? &spawn : nullptr;
        const bool level = d.path.rfind("levels\\", 0) == 0;
        if (app.scene || level)
        {
            ImGui::SameLine();
            ImGui::BeginDisabled(!world);
            if (ImGui::Button("Руки") || (world && !hands.active() && !script.is_open() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_H, false)))
                if (app.scene || spawn.flush())
                {
                    ImGui::SetWindowFocus(); // иначе Del и прочее ловило бы ещё и дерево
                    hands.begin(*world, level);
                }
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(world ? "H: ходить от первого лица, расставлять предметы, писать им скрипты" : "Сначала распакуйте all.spawn на панели «Спаун»");
        }
        if (app.scene && app.scene->want_script)
            script.open(*app.scene, std::exchange(app.scene->want_script, 0));
        if (d.model && !d.model->bones.empty())
        {
            ImGui::SameLine();
            ImGui::Checkbox("Кости", &app.view.bones);
        }
        ImVec2 space = ImGui::GetContentRegionAvail();
        const float help = ImGui::GetTextLineHeightWithSpacing();
        space.y -= help;
        if (space.x > 20 && space.y > 20)
        {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (quad && !hands.active())
            {
                const float w = std::floor((space.x - 2) / 2), h = std::floor((space.y - 2) / 2);
                for (int i = 0; i < 4; ++i)
                {
                    ImGui::SetCursorScreenPos({ at.x + float(i & 1) * (w + 2), at.y + float(i >> 1) * (h + 2) });
                    viewport(i, w, h);
                }
            }
            else
                viewport(3, std::floor(space.x), std::floor(space.y));
            ImGui::SetCursorScreenPos({ at.x, at.y + space.y });
            ImGui::TextDisabled(hands.active() ? "Руки: ходьба — WASD, Shift — бегом, пробел — прыжок" : app.scene ? "Правая кнопка — смотреть и лететь (WASD QE), колесо нажато — сдвиг, Alt — облёт, W E R — ручки, F — к узлу, Ctrl+D — копия, Del — удалить" :
                                            "Мышь — поворот, Shift или колесо нажато — сдвиг, колесо — ближе, WASD QE — полёт, F — показать целиком");
        }
    }
    else if (d.kind == DocKind::texture)
    {
        const Texture& t = d.texture;
        if (shown_texture != d.path)
        {
            shown_texture = d.path;
            texture_zoom = 0;
        }
        const ImVec2 space = ImGui::GetContentRegionAvail();
        const float fit = std::min(space.x / float(t.w), space.y / float(t.h));
        if (texture_zoom == 0)
        {
            texture_zoom = std::min(fit, 4.f);
            texture_x = texture_y = 0;
        }
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##картинка", { std::max(space.x, 1.f), std::max(space.y, 1.f) });
        const ImGuiIO& io = ImGui::GetIO();
        if (ImGui::IsItemActive())
        {
            texture_x += io.MouseDelta.x;
            texture_y += io.MouseDelta.y;
        }
        if (ImGui::IsItemHovered() && io.MouseWheel != 0)
            texture_zoom = std::clamp(texture_zoom * std::pow(1.15f, io.MouseWheel), 0.02f, 64.f);
        const float w = float(t.w) * texture_zoom, h = float(t.h) * texture_zoom;
        const ImVec2 a{ at.x + (space.x - w) / 2 + texture_x, at.y + (space.y - h) / 2 + texture_y };
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->PushClipRect(at, { at.x + space.x, at.y + space.y }, true);
        draw->AddRectFilled(a, { a.x + w, a.y + h }, IM_COL32(70, 72, 78, 255)); // прозрачное -- на сером
        draw->AddImage(ImTextureRef(ImTextureID(app.preview)), a, { a.x + w, a.y + h });
        draw->PopClipRect();
    }
    else if (d.kind == DocKind::text)
    {
        ImGui::SameLine();
        ImGui::BeginDisabled(!d.dirty || app.project.folder.empty());
        if (ImGui::SmallButton("Сохранить в проект"))
            app.save_document();
        ImGui::EndDisabled();
        if (app.project.folder.empty())
        {
            ImGui::SameLine();
            ImGui::TextDisabled("без проекта — только чтение");
        }
        if (d.too_big)
            ImGui::TextDisabled("Файл большой, показано начало; правка отключена");
        if (mono_font)
            ImGui::PushFont(mono_font, 0);
        ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput;
        if (app.project.folder.empty() || d.too_big)
            flags |= ImGuiInputTextFlags_ReadOnly;
        if (ImGui::InputTextMultiline("##текст", d.text.data(), d.text.capacity() + 1, ImGui::GetContentRegionAvail(), flags, grow, &d.text))
            d.dirty = true;
        if (mono_font)
            ImGui::PopFont();
    }
    else
    {
        if (!d.error.empty())
            ImGui::TextColored({ 0.9f, 0.45f, 0.35f, 1 }, "%s", d.error.c_str());
        if (mono_font)
            ImGui::PushFont(mono_font, 0);
        ImGui::BeginChild("байты");
        ImGuiListClipper clip;
        clip.Begin(int((d.data.size() + 15) / 16));
        while (clip.Step())
            for (int line = clip.DisplayStart; line < clip.DisplayEnd; ++line)
            {
                std::string hex = format("%08x  ", line * 16), chars;
                for (size_t i = size_t(line) * 16; i < size_t(line) * 16 + 16; ++i)
                {
                    hex += i < d.data.size() ? format("%02x ", d.data[i]) : "   ";
                    if (i < d.data.size())
                        chars += d.data[i] >= 32 && d.data[i] < 127 ? char(d.data[i]) : '.';
                }
                ImGui::TextUnformatted((hex + " " + chars).c_str());
            }
        ImGui::EndChild();
        if (mono_font)
            ImGui::PopFont();
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------------- справа

void Panels::inspector()
{
    if (!ImGui::Begin("Сведения"))
    {
        ImGui::End();
        return;
    }
    Document& d = app.doc;
    if (app.scene)
        app.scene->inspector();
    else if (d.kind == DocKind::none)
        ImGui::TextDisabled(d.error.empty() ? "Файл не выбран" : "Файл не открылся");
    else
    {
        if (table("общее"))
        {
            row("Имя", file_name(d.path));
            if (!d.data.empty())
                row("Размер", human_size(d.data.size()));
            if (d.kind == DocKind::texture)
            {
                const Texture& t = d.texture;
                row("Формат", t.format);
                row("Точек", format("%u x %u", t.w, t.h));
                row("Уровней", format("%u", t.mips));
                if (t.faces > 1)
                    row("Граней", format("%u", t.faces));
                row("Прозрачность", t.alpha ? "есть" : "нет");
            }
            if (d.kind == DocKind::model)
            {
                const Model& m = *d.model;
                row("Вид", m.kind);
                row("Треугольников", format("%u", m.triangles()));
                row("Вершин", format("%zu", m.vertices.size()));
                row("Частей", format("%zu", m.parts.size()));
                row("Размер, м", format("%.2f x %.2f x %.2f", m.box.max[0] - m.box.min[0], m.box.max[1] - m.box.min[1], m.box.max[2] - m.box.min[2]));
                row("На экране", format("частей %u, треугольников %u", app.viewer.drawn_parts, app.viewer.drawn_triangles));
                row("Текстуры", human_size(app.textures->memory) + (app.textures->waiting() ? format(", ждут %zu", app.textures->waiting()) : ""));
                if (!m.source.empty())
                    row("Собрана из", m.source);
                if (!m.author.empty())
                    row("Автор", m.author);
            }
            ImGui::EndTable();
        }
        if (!d.versions.empty() && app.vfs && ImGui::CollapsingHeader("Откуда файл", ImGuiTreeNodeFlags_DefaultOpen))
        {
            for (size_t i = 0; i < d.versions.size(); ++i)
            {
                const std::string text = app.vfs->sources[d.versions[i].first].title + ", " + human_size(d.versions[i].second);
                if (i)
                    ImGui::TextDisabled("перекрыт: %s", text.c_str());
                else
                    ImGui::TextWrapped("в игре: %s", text.c_str());
            }
        }
        if (d.kind == DocKind::model)
        {
            const Model& m = *d.model;
            if (ImGui::CollapsingHeader(format("Материалы (%zu)###материалы", m.materials.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
                for (size_t i = 0; i < m.materials.size(); ++i)
                {
                    const Material& k = m.materials[i];
                    ImGui::PushID(int(i));
                    const bool lost = std::find(app.textures->missing.begin(), app.textures->missing.end(), k.texture) != app.textures->missing.end();
                    if (lost)
                        ImGui::PushStyleColor(ImGuiCol_Text, { 0.9f, 0.45f, 0.35f, 1 });
                    if (ImGui::Selectable(k.texture.empty() ? "(без текстуры)" : k.texture.c_str(), app.view.only_material == int(i)))
                        app.view.only_material = app.view.only_material == int(i) ? -1 : int(i);
                    if (lost)
                        ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("%sшейдер %s\nдвойной щелчок — открыть текстуру", lost ? "текстуры в игре нет\n" : "", k.shader.c_str());
                    const bool open = ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0);
                    ImGui::PopID();
                    if (open)
                    {
                        open_file("textures\\" + k.texture + ".dds");
                        break;
                    }
                }
            if (!m.bones.empty() && ImGui::CollapsingHeader(format("Кости (%zu)###кости", m.bones.size()).c_str()))
                for (const Bone& b : m.bones)
                    ImGui::BulletText("%s%s%s", b.name.c_str(), b.parent.empty() ? "" : " <- ", b.parent.c_str());
            if (!m.motions.empty() && ImGui::CollapsingHeader(format("Анимации (%zu)###анимации", m.motions.size()).c_str()))
                for (const std::string& s : m.motions)
                    ImGui::BulletText("%s", s.c_str());
            if (!m.motion_refs.empty() && ImGui::CollapsingHeader("Файлы анимаций"))
                for (const std::string& s : m.motion_refs)
                    ImGui::BulletText("%s.omf", s.c_str());
            if (!m.user_data.empty() && ImGui::CollapsingHeader("Настройки в модели"))
                ImGui::TextWrapped("%s", m.user_data.c_str());
        }
        if (ImGui::CollapsingHeader("Сохранить копию"))
        {
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##куда", d.kind == DocKind::texture ? "путь/имя.png или .dds" : d.kind == DocKind::model ? "путь/имя.obj" : "путь/имя", path_export,
                sizeof path_export);
            ImGui::BeginDisabled(!path_export[0]);
            if (ImGui::Button("Сохранить"))
                app.export_document(utf8_path(trim(path_export)));
            ImGui::EndDisabled();
        }
    }
    ImGui::End();
}

void Panels::project_panel()
{
    if (!ImGui::Begin("Проект"))
    {
        ImGui::End();
        return;
    }
    Project& p = app.project;
    if (!app.vfs)
        ImGui::TextDisabled("Проект не открыт");
    else
    {
        if (table("проект"))
        {
            row("Вид", p.folder.empty() ? "просмотр файлов игры" : p.own() ? "своя игра" : std::string("мод: ") + game_title(p.game));
            if (!p.base.empty())
                row("Папка игры", path_utf8(p.base));
            row("Проект", p.folder.empty() ? "нет, только просмотр" : path_utf8(p.folder));
            ImGui::EndTable();
        }
        if (p.folder.empty())
        {
            if (ImGui::Button("Создать проект..."))
            {
                path_game = path_utf8(p.base);
                create_mod = show_start = true;
            }
        }
        else
        {
            const auto field = [&](const char* name, const char* hint, std::string& value)
            {
                ImGui::TextDisabled("%s", name);
                ImGui::SetNextItemWidth(-1);
                ImGui::PushID(name);
                ImGui::InputTextWithHint("##поле", hint, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &value);
                const bool changed = ImGui::IsItemDeactivatedAfterEdit();
                ImGui::PopID();
                return changed;
            };
            std::string engine = path_utf8(p.engine);
            bool save = field(p.own() ? "Название игры" : "Название мода", "", p.name);
            static std::string editing;
            if (!ImGui::IsAnyItemActive())
                editing = engine;
            static std::string moved;
            if (!ImGui::IsAnyItemActive())
                moved = path_utf8(p.base);
            if (!p.own() && field("Папка игры", "там, где архивы .db", moved) && utf8_path(trim(moved)) != p.base)
            {
                std::error_code ec;
                const fs::path to = utf8_path(trim(moved));
                if (!fs::is_directory(to, ec) || detect_game(to) == Game::custom)
                    app.log("Игры здесь нет: " + trim(moved), 2);
                else
                {
                    Project next = p;
                    next.base = fs::absolute(to, ec).lexically_normal();
                    next.game = detect_game(to);
                    std::string why;
                    if (next.save(why))
                        open_path(path_utf8(next.file()));
                    else
                        app.log(why, 2);
                }
            }
            if (!p.own() && field("Движок для запуска на ПК", "путь к xr_3da", editing))
            {
                p.engine = utf8_path(trim(editing));
                save = true;
            }
            save = (!p.own() && field("Параметры запуска", "-start server(...) client(localhost)", p.launch)) || save;
            std::string error;
            if (save && !p.save(error))
                app.log(error, 2);
            ImGui::Spacing();
            ImGui::BeginDisabled(app.jobs.busy());
            if (ImGui::Button("Собрать для ПК"))
                app.build(Target::pc);
            ImGui::SameLine();
            if (ImGui::Button("Собрать для Android"))
                app.build(Target::android);
            if (p.own())
                ImGui::TextWrapped("F5 собирает открытую сцену и запускает её в движке: настоящий свет, тени, лужи. Файлы Сталкера не нужны.");
            if (ImGui::Button(p.own() ? "Запустить сцену в движке" : "Запустить игру с модом"))
                app.launch();
            ImGui::Spacing();
            ImGui::EndDisabled();
        }
        if (!p.folder.empty() && !p.own())
        {
            ImGui::BeginDisabled(app.jobs.busy());
            if (ImGui::Button("Найти телефон"))
                app.find_phones();
            for (size_t i = 0; i < app.phones.size(); ++i)
                if (app.phones[i].ready && ImGui::Button(("Отправить мод на " + app.phones[i].model + format("###телефон%zu", i)).c_str()))
                    app.send_to_phone(app.phones[i]);
            ImGui::EndDisabled();
        }
        if (ImGui::CollapsingHeader(format("Источники файлов (%zu)###источники", app.vfs->sources.size()).c_str(), ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::TextDisabled("нижний перекрывает верхние");
            for (const Source& s : app.vfs->sources)
                ImGui::BulletText("%s: %zu", s.title.c_str(), s.files);
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------------------------------- снизу

void Panels::log_panel()
{
    if (ImGui::Begin("Журнал"))
    {
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
        ImGui::InputTextWithHint("##отбор", "отбор по словам", log_filter, sizeof log_filter);
        ImGui::SameLine();
        ImGui::Checkbox("Только замечания", &errors_only);
        ImGui::SameLine();
        if (ImGui::Button("Очистить"))
        {
            std::scoped_lock guard(app.log_lock);
            app.lines.clear();
        }
        ImGui::BeginChild("строки");
        {
            std::scoped_lock guard(app.log_lock);
            std::vector<const LogLine*> shown;
            for (const LogLine& l : app.lines)
                if ((!errors_only || l.level) && (!log_filter[0] || l.text.find(log_filter) != std::string::npos))
                    shown.push_back(&l);
            ImGuiListClipper clip;
            clip.Begin(int(shown.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                {
                    static const ImVec4 colors[] = { { 0.82f, 0.84f, 0.87f, 1 }, { 0.92f, 0.76f, 0.38f, 1 }, { 0.94f, 0.47f, 0.38f, 1 } };
                    ImGui::TextColored(colors[shown[size_t(i)]->level], "%s", shown[size_t(i)]->text.c_str());
                }
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4)
            ImGui::SetScrollHereY(1);
        ImGui::EndChild();
    }
    ImGui::End();
}

void Panels::problems_panel()
{
    if (ImGui::Begin(format("Проверка (%zu)###Проверка", app.problems.size()).c_str()))
    {
        if (app.problems.empty())
            ImGui::TextDisabled("Замечаний нет. Проверка запускается в меню «Сборка»");
        ImGuiListClipper clip;
        clip.Begin(int(app.problems.size()));
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                if (ImGui::Selectable((app.problems[size_t(i)] + format("##%d", i)).c_str()) && app.vfs && app.vfs->find(app.problems[size_t(i)].substr(0, app.problems[size_t(i)].find(':'))))
                    open_file(app.problems[size_t(i)].substr(0, app.problems[size_t(i)].find(':')));
    }
    ImGui::End();
}

void Panels::status(float height)
{
    const ImGuiViewport* v = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos({ v->Pos.x, v->Pos.y + v->Size.y - height });
    ImGui::SetNextWindowSize({ v->Size.x, height });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 8, 2 });
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, { 1, 1 });
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
    ImGui::Begin("##строка", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
    if (app.jobs.busy())
    {
        const u64 total = app.jobs.progress.total, done = app.jobs.progress.done;
        ImGui::TextUnformatted(app.jobs.current().c_str());
        ImGui::SameLine();
        ImGui::ProgressBar(total ? float(double(done) / double(total)) : -1.f * float(ImGui::GetTime()), { ImGui::GetFontSize() * 16, height - 6 });
        ImGui::SameLine();
        if (ImGui::SmallButton("Остановить"))
            app.jobs.progress.cancel = true;
    }
    else
        ImGui::TextDisabled("%s", app.vfs ? format("%s, файлов %zu%s", game_title(app.project.game), app.vfs->files().size(),
            app.project.folder.empty() ? "" : (", проект «" + app.project.name + "»").c_str()).c_str() : "Проект не открыт");
    ImGui::End();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}
} // namespace xrsdk
