// Стартовый экран: список проектов и новый проект. Как у Godot и Unity: папка игры нужна только моду.
#include "panels.h"

#include "imgui.h"

#include <algorithm>

namespace xrsdk
{
static void title(const char* text, float size)
{
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * size);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void Panels::open_path(const std::string& p)
{
    if (app.doc.dirty)
    {
        pending_open = p; // сначала спросить про несохранённое
        return;
    }
    if (ends_with(p, ".xrsdk"))
        app.open_project(utf8_path(p));
    else
    {
        app.project = {};
        app.open_game(utf8_path(p), {});
    }
    show_start = false;
}

void Panels::start_window()
{
    if (!start_ready)
    {
        start_ready = true;
        app.list_recent();
        if (create_where.empty())
            create_where = path_utf8(utf8_path(home_folder()) / "xrStudio");
    }
    const ImGuiViewport* v = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(v->Pos);
    ImGui::SetNextWindowSize(v->Size);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { em * 2, em * 1.5f });
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImGui::GetStyleColorVec4(ImGuiCol_MenuBarBg));
    ImGui::Begin("##старт", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    title("xrStudio", 1.8f);
    if (app.vfs)
    {
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - em * 8);
        if (ImGui::Button("Вернуться", { em * 8, 0 }))
            show_start = false;
    }
    ImGui::Spacing();
    const float right = std::min(em * 27, ImGui::GetContentRegionAvail().x * 0.48f);

    // ------------------------------------------------ слева: проекты
    ImGui::BeginChild("проекты", { ImGui::GetContentRegionAvail().x - right - em * 2, 0 });
    title("Проекты", 1.25f);
    ImGui::SameLine();
    if (ImGui::Button("Открыть с диска..."))
        picker.ask("Файл проекта", app.recent.empty() ? create_where : app.recent.front(), [](const std::string& n) { return ends_with(n, ".xrsdk"); },
            [this](const std::vector<std::string>& f) { open_path(f.front()); });
    ImGui::SameLine();
    if (ImGui::Button("Посмотреть файлы игры..."))
        picker.ask("Папка игры: там, где архивы .db", path_game, nullptr, [this](const std::vector<std::string>& f) { open_path(f.front()); });
    ImGui::Spacing();
    if (app.cards.empty())
    {
        ImGui::Spacing();
        ImGui::TextWrapped("Пока пусто. Создайте проект справа: для своей игры больше ничего не нужно.");
    }
    std::string gone;
    for (const Recent& c : app.cards)
    {
        ImGui::PushID(c.path.c_str());
        const ImVec2 at = ImGui::GetCursorScreenPos();
        const float w = ImGui::GetContentRegionAvail().x, h = em * 3.9f;
        ImGui::SetNextItemAllowOverlap();
        const bool hit = ImGui::InvisibleButton("##проект", { w, h });
        const bool over = ImGui::IsItemHovered();
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(at, { at.x + w, at.y + h }, ImGui::GetColorU32(over && !c.lost ? ImGuiCol_ButtonHovered : ImGuiCol_WindowBg), 4);
        draw->AddRectFilled(at, { at.x + 4, at.y + h }, ImGui::GetColorU32(c.lost ? ImGuiCol_Separator : c.project ? ImGuiCol_CheckMark : ImGuiCol_Border), 4);
        draw->AddText(nullptr, ImGui::GetFontSize() * 1.15f, { at.x + em, at.y + em * 0.35f }, ImGui::GetColorU32(c.lost ? ImGuiCol_TextDisabled : ImGuiCol_Text), c.name.c_str());
        draw->AddText({ at.x + em, at.y + em * 1.6f }, c.lost ? IM_COL32(230, 115, 90, 255) : ImGui::GetColorU32(ImGuiCol_CheckMark), c.about.c_str());
        draw->AddText({ at.x + em, at.y + em * 2.65f }, ImGui::GetColorU32(ImGuiCol_TextDisabled), c.path.c_str());
        ImGui::SetCursorScreenPos({ at.x + w - em * 2, at.y + em * 0.4f });
        if (over || ImGui::IsMouseHoveringRect(at, { at.x + w, at.y + h }))
        {
            if (ImGui::SmallButton("x"))
                gone = c.path;
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Убрать из списка. Файлы остаются на диске");
        }
        ImGui::SetCursorScreenPos({ at.x, at.y + h + em * 0.4f });
        ImGui::Dummy({ 1, 0 });
        ImGui::PopID();
        if (hit && !c.lost)
        {
            open_path(c.path);
            break;
        }
    }
    ImGui::EndChild();
    if (!gone.empty())
        app.forget(gone);

    // ------------------------------------------------ справа: новый
    ImGui::SameLine(0, em * 2);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImGui::GetStyleColorVec4(ImGuiCol_WindowBg));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { em, em });
    ImGui::BeginChild("новый", { right, 0 }, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    title("Новый проект", 1.25f);
    ImGui::Spacing();
    if (ImGui::RadioButton("Своя игра", !create_mod))
        create_mod = false;
    ImGui::SameLine(0, em * 1.5f);
    if (ImGui::RadioButton("Мод для Сталкера", create_mod))
        create_mod = true;
    ImGui::PushTextWrapPos(0);
    ImGui::TextDisabled(create_mod ? "Поверх файлов игры. Сама игра не меняется, из её папки только читаем." :
                                     "Пустой проект с первой сценой: свои модели, картинки, свет. Файлы Сталкера не нужны.");
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    const auto field = [&](const char* name, std::string& value, const char* hint, const char* button)
    {
        ImGui::TextUnformatted(name);
        ImGui::PushID(name);
        ImGui::SetNextItemWidth(button ? -em * 3 : -1);
        ImGui::InputTextWithHint("##поле", hint, value.data(), value.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &value);
        bool pick = false;
        if (button)
        {
            ImGui::SameLine();
            pick = ImGui::Button("...", { -1, 0 });
        }
        ImGui::PopID();
        return pick;
    };
    field("Название", create_name, create_mod ? "Мой мод" : "Моя игра", nullptr);
    if (field("Где создать", create_where, "папка, внутри появится папка проекта", "..."))
        picker.ask("Где создать проект", create_where, nullptr, [this](const std::vector<std::string>& f) { create_where = f.front(); });
    std::error_code ec;
    const fs::path game = utf8_path(trim(path_game));
    bool ready = !trim(create_name).empty() && !trim(create_where).empty();
    if (create_mod)
    {
        if (field("Папка игры", path_game, "там, где архивы .db", "..."))
            picker.ask("Папка игры: там, где архивы .db", path_game, nullptr, [this](const std::vector<std::string>& f) { path_game = f.front(); });
        const bool is = !path_game.empty() && fs::is_directory(game, ec);
        const Game kind = is ? detect_game(game) : Game::custom;
        ready = ready && is && kind != Game::custom;
        if (is && kind != Game::custom)
            ImGui::TextDisabled("Нашлось: %s", game_title(kind));
        else if (!path_game.empty())
            ImGui::TextColored({ 0.9f, 0.45f, 0.35f, 1 }, is ? "Архивов игры здесь нет" : "Такой папки нет");
    }
    // Имя папки -- как назвали, без того, чего не терпят файловые системы.
    std::string folder;
    for (const char c : trim(create_name))
        folder += std::strchr("\\/:*?\"<>|", c) ? '_' : c;
    while (!folder.empty() && (folder.back() == '.' || folder.back() == ' '))
        folder.pop_back();
    ready = ready && !folder.empty();
    const fs::path where = utf8_path(trim(create_where)) / utf8_path(folder);
    ImGui::Spacing();
    ImGui::BeginDisabled(!ready || app.jobs.busy());
    if (ImGui::Button("Создать", { -1, em * 2.2f }))
    {
        Project p;
        p.name = trim(create_name);
        p.folder = where;
        p.game = create_mod ? detect_game(game) : Game::custom;
        if (create_mod)
            p.base = fs::absolute(game, ec).lexically_normal();
        create_error.clear();
        if (app.new_project(p, create_error))
        {
            show_start = false;
            create_name.clear();
        }
    }
    ImGui::EndDisabled();
    ImGui::PushTextWrapPos(0);
    if (!folder.empty())
        ImGui::TextDisabled("Папка: %s", path_utf8(where).c_str());
    ImGui::PopTextWrapPos();
    if (!create_error.empty())
    {
        ImGui::PushStyleColor(ImGuiCol_Text, { 0.9f, 0.45f, 0.35f, 1 });
        ImGui::TextWrapped("%s", create_error.c_str());
        ImGui::PopStyleColor();
    }
    ImGui::EndChild();
    ImGui::End();
    if (!show_start)
        start_ready = false;
}

void Panels::import_window()
{
    if (import_list.empty())
        return;
    if (!ImGui::IsPopupOpen("Импорт"))
        ImGui::OpenPopup("Импорт");
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSize({ std::min(screen.x * 0.9f, em * 30), 0 });
    if (!ImGui::BeginPopupModal("Импорт", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
        return;
    bool model = false, sound = false;
    for (size_t i = 0; i < import_list.size(); ++i)
    {
        const ImportKind k = import_kind(import_list[i]);
        model = model || k == ImportKind::model;
        sound = sound || k == ImportKind::sound || k == ImportKind::video;
        if (i < 8)
            ImGui::BulletText("%s", file_name(import_list[i]).c_str());
    }
    if (import_list.size() > 8)
        ImGui::TextDisabled("и ещё %zu", import_list.size() - 8);
    ImGui::Spacing();
    ImGui::TextUnformatted("Подпапка");
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##подпапка", "необязательно: props", import_options.folder.data(), import_options.folder.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow,
        &import_options.folder);
    if (model)
    {
        ImGui::TextUnformatted("Масштаб");
        ImGui::SetNextItemWidth(em * 8);
        ImGui::DragFloat("##масштаб", &import_options.scale, 0.01f, 0.001f, 1000, "%.3f", ImGuiSliderFlags_AlwaysClamp);
        ImGui::SameLine();
        ImGui::TextDisabled("1 — в метрах, 0.01 — если в сантиметрах");
        ImGui::Checkbox("Предмет с физикой", &import_options.physics);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("В Сталкере его можно поставить как physic_object: он падает и толкается.\nБез галочки — простая неподвижная модель");
        if (import_options.physics)
        {
            ImGui::SetNextItemWidth(em * 8);
            ImGui::DragFloat("Масса, кг", &import_options.mass, 0.1f, 0.1f, 10000, "%.1f", ImGuiSliderFlags_AlwaysClamp);
        }
    }
    if (sound)
    {
        int channels = int(import_options.sound.channels);
        ImGui::TextUnformatted("Звук");
        ImGui::SetNextItemWidth(em * 16);
        if (ImGui::Combo("##звук", &channels, "Сам: короткий — из точки\0Из точки мира (моно)\0Отовсюду (стерео)\0"))
            import_options.sound.channels = Channels(channels);
        ImGui::SetNextItemWidth(em * 8);
        ImGui::DragFloat("Слышно, м", &import_options.sound.distance, 0.5f, 1, 1000, "%.0f", ImGuiSliderFlags_AlwaysClamp);
    }
    ImGui::Spacing();
    bool close = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
    if (ImGui::Button("Добавить в проект"))
    {
        app.import_files(import_list, import_options);
        close = true;
    }
    ImGui::SameLine();
    close = ImGui::Button("Отмена") || close;
    if (close)
    {
        import_list.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void Panels::offer_import(const std::vector<std::string>& files)
{
    if (app.project.folder.empty())
    {
        app.log("Чтобы добавить свои файлы, нужен проект", 1);
        return;
    }
    if (import_list.empty())
        import_options.physics = !app.project.own();
    for (const std::string& f : files)
        if (!can_import(f))
            app.log(file_name(f) + ": такой файл не добавить. Можно " + import_formats(), 1);
        else if (std::find(import_list.begin(), import_list.end(), f) == import_list.end())
            import_list.push_back(f);
}

// Несохранённое не теряется молча: ни при открытии другого файла или проекта, ни при выходе.
void Panels::unsaved_window()
{
    if (pending_open.empty())
        return;
    if (!app.doc.dirty)
    {
        const std::string p = std::move(pending_open);
        pending_open.clear();
        run_pending(p);
        return;
    }
    if (!ImGui::IsPopupOpen("Не сохранено"))
        ImGui::OpenPopup("Не сохранено");
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
    if (!ImGui::BeginPopupModal("Не сохранено", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove))
        return;
    ImGui::Text("%s изменён. Сохранить?", app.doc.path.c_str());
    ImGui::Spacing();
    bool go = false;
    if (ImGui::Button("Сохранить"))
    {
        app.save_document();
        go = !app.doc.dirty;
        if (!go)
            pending_open.clear();
    }
    ImGui::SameLine();
    if (ImGui::Button("Не сохранять"))
    {
        app.doc.dirty = false;
        go = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Отмена") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        pending_open.clear();
    if (go || pending_open.empty())
        ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
}

void Panels::run_pending(const std::string& what)
{
    if (what == "*выход")
        quit = true;
    else if (what.rfind("*файл ", 0) == 0)
        app.open_file(what.substr(strlen("*файл ")));
    else if (what.rfind("*уровень ", 0) == 0)
        app.open_level(what.substr(strlen("*уровень ")));
    else
        open_path(what);
}

void Panels::ask_quit()
{
    if (app.doc.dirty)
        pending_open = "*выход";
    else
        quit = true;
}

void Panels::open_file(const std::string& path)
{
    if (app.doc.dirty && path != app.doc.path)
        pending_open = "*файл " + path;
    else if (!app.doc.dirty)
        app.open_file(path);
}

void Panels::open_level(const std::string& folder)
{
    if (app.doc.dirty)
        pending_open = "*уровень " + folder;
    else
        app.open_level(folder);
}
} // namespace xrsdk
