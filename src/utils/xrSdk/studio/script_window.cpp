#include "hands.h"

#include "panels.h"
#include "sound.h"

#include "imgui.h"

#include <algorithm>

namespace xrsdk
{
std::string ScriptWindow::free_name(const std::string& t) const
{
    std::string base = asset_name(t);
    if (base.empty())
        base = "item";
    for (int n = 1;; ++n)
    {
        const std::string k = "my_" + base + (n > 1 ? format("_%d", n) : "");
        if (!app.vfs || !app.vfs->find("scripts\\" + k + ".script"))
            return k;
    }
}

void ScriptWindow::open(HandsWorld& w, u32 node)
{
    const Node* n = w.things().find(node);
    if (!n)
        return;
    world = &w;
    document = app.document;
    id = node;
    title = n->name;
    name = n->script;
    fresh = name.empty();
    error.clear();
    line = 0;
    allowed = w.scriptable(node, why);
    opening = true;
    if (fresh)
    {
        name = free_name(title);
        text = script_template(title);
        saved.clear();
        return;
    }
    bytes b;
    std::shared_lock guard(app.vfs_lock);
    text = app.vfs && app.vfs->read("scripts\\" + name + ".script", b) ? cp1251_to_utf8({ reinterpret_cast<const char*>(b.data()), b.size() }) : script_template(title);
    std::erase(text, '\r');
    saved = text;
}

bool ScriptWindow::save()
{
    if (!check_script(text, line, error))
        return false;
    fs::path to;
    std::string body, problem;
    for (const char c : utf8_to_cp1251(text))
    {
        if (c == '\n')
            body += '\r';
        body += c;
    }
    if (app.project.folder.empty() || !inside(app.project.gamedata(), "scripts\\" + name + ".script", to))
        error = "Скрипты пишутся только в проект";
    else if (write_file(to, body.data(), body.size(), problem))
    {
        std::shared_lock guard(app.vfs_lock);
        if (!app.vfs || !connect_scripts(*app.vfs, app.project, problem))
            error = problem;
    }
    else
        error = problem;
    if (!error.empty())
        return false;
    if (fresh)
        world->set_script(id, name);
    fresh = false;
    saved = text;
    app.log("Скрипт «" + title + "»: " + path_utf8(to));
    app.rescan();
    return true;
}

struct Typing
{
    std::string* text;
    int cursor;
};

static int typing(ImGuiInputTextCallbackData* d)
{
    auto* t = static_cast<Typing*>(d->UserData);
    if (d->EventFlag == ImGuiInputTextFlags_CallbackResize)
    {
        t->text->resize(size_t(d->BufTextLen));
        d->Buf = t->text->data();
    }
    else
        t->cursor = d->CursorPos;
    return 0;
}

// Команда -- отдельной строкой там, где курсор. Курсор вне функций -- в конец ближайшей из них.
static void insert_line(std::string& text, int& cursor, std::string what)
{
    size_t at = std::min(size_t(std::max(cursor, 0)), text.size()), near_end = std::string::npos;
    for (size_t line = 0, open = std::string::npos; line < text.size();)
    {
        const size_t next = std::min(text.find('\n', line), text.size()) + 1;
        if (text.compare(line, 8, "function") == 0)
            open = line;
        else if (open != std::string::npos && text.compare(line, 3, "end") == 0)
        {
            if (at >= open && at < line)
            {
                near_end = std::string::npos; // курсор внутри: место выбрал сам человек
                break;
            }
            if (near_end == std::string::npos || open < at)
                near_end = line - 1;
            open = std::string::npos;
        }
        line = next;
    }
    at = near_end == std::string::npos ? at : near_end;
    const size_t from = at ? text.rfind('\n', at - 1) + 1 : 0, to = std::min(text.find('\n', at), text.size());
    const std::string line = text.substr(from, to - from), plain = trim(line);
    std::string indent = line.substr(0, line.find_first_not_of(" \t"));
    if (plain.rfind("function", 0) == 0 || ends_with(plain, "then") || ends_with(plain, "do") || ends_with(plain, "else") || (plain.empty() && indent.empty()))
        indent += '\t';
    for (size_t k = 0; (k = what.find('\n', k)) != std::string::npos; k += 1 + indent.size())
        what.insert(k + 1, indent);
    if (plain.empty())
        text.replace(from, to - from, indent + what), at = from + indent.size();
    else
        text.insert(to, "\n" + indent + what), at = to + 1 + indent.size();
    cursor = int(at + what.size());
}

void ScriptWindow::draw()
{
    if (document != app.document)
        world = nullptr;
    if (!world)
        return;
    static Typing state;
    static std::string find, chosen;
    static std::vector<std::string> sounds;
    static std::unique_ptr<Sounds> player;
    if (opening)
    {
        ImGui::OpenPopup("Скрипт предмета");
        state.cursor = int(text.size());
    }
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSize({ std::min(screen.x * 0.9f, em * 62), std::min(screen.y * 0.86f, em * 40) });
    if (!ImGui::BeginPopupModal("Скрипт предмета", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
    {
        world = nullptr;
        return;
    }
    bool close = false;
    ImGui::AlignTextToFramePadding();
    ImGui::Text("%s", title.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("scripts\\%s.script%s", name.c_str(), text != saved ? " *" : "");
    if (!allowed)
    {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", why.c_str());
        if (ImGui::Button("Закрыть") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
            close = true;
    }
    else
    {
        const float side = em * 13, foot = ImGui::GetFrameHeightWithSpacing() * 2 + 4;
        state.text = &text;
        if (mono_font)
            ImGui::PushFont(mono_font, 0);
        if (opening)
            ImGui::SetKeyboardFocusHere();
        const bool escape = ImGui::IsKeyPressed(ImGuiKey_Escape, false);
        const std::string before = escape ? text : "";
        ImGui::InputTextMultiline("##скрипт", text.data(), text.capacity() + 1, { -side - 8, -foot },
            ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways | ImGuiInputTextFlags_AllowTabInput, typing, &state);
        if (escape)
            text = before; // по Esc поле возвращает то, что было до правки: набранное жалко
        if (mono_font)
            ImGui::PopFont();
        if (ImGui::IsItemEdited())
            error.clear();
        ImGui::SameLine();
        ImGui::BeginChild("вставки", { 0, -foot });
        ImGui::TextDisabled("Когда");
        for (const ScriptHint& h : script_events)
        {
            const bool there = text.find("function " + std::string(h.name) + "(") != std::string::npos;
            ImGui::BeginDisabled(there);
            if (ImGui::Selectable(h.about))
            {
                text += (text.empty() || text.back() == '\n' ? "\n" : "\n\n") + std::string(h.text);
                state.cursor = int(text.size());
            }
            ImGui::EndDisabled();
        }
        ImGui::Spacing();
        ImGui::TextDisabled("Что сделать");
        for (const ScriptHint& h : script_commands)
        {
            ImGui::PushID(h.name);
            if (ImGui::Selectable(h.name))
            {
                if (std::string(h.name) == "play")
                {
                    ImGui::PopID();
                    ImGui::OpenPopup("звук");
                    ImGui::PushID(h.name);
                }
                else
                    insert_line(text, state.cursor, h.text);
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s\n%s", h.about, h.text);
            ImGui::PopID();
        }
        ImGui::SetNextWindowSize({ em * 34, em * 26 });
        if (ImGui::BeginPopup("звук"))
        {
            if (ImGui::IsWindowAppearing())
            {
                ImGui::SetKeyboardFocusHere();
                sounds.clear();
                chosen.clear();
                if (app.vfs)
                    for (size_t i = app.vfs->first_in("sounds\\"); i < app.vfs->files().size() && app.vfs->files()[i].path.rfind("sounds\\", 0) == 0; ++i)
                        if (const std::string& p = app.vfs->files()[i].path; ends_with(p, ".ogg"))
                            sounds.push_back(p.substr(7, p.size() - 11));
            }
            ImGui::SetNextItemWidth(-1);
            ImGui::InputTextWithHint("##поиск", "поиск: часть пути", find.data(), find.capacity() + 1, ImGuiInputTextFlags_CallbackResize, grow, &find);
            ImGui::BeginChild("список", { 0, -ImGui::GetFrameHeightWithSpacing() });
            std::vector<const std::string*> fit;
            const std::string want = game_path(trim(find));
            for (const std::string& s : sounds)
                if (want.empty() || s.find(want) != std::string::npos)
                    fit.push_back(&s);
            if (sounds.empty())
                ImGui::TextWrapped("В проекте нет звуков .ogg");
            ImGuiListClipper clip;
            clip.Begin(int(fit.size()));
            while (clip.Step())
                for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                    if (const std::string& s = *fit[size_t(i)]; ImGui::Selectable(s.c_str(), s == chosen, ImGuiSelectableFlags_NoAutoClosePopups))
                    {
                        chosen = s;
                        bytes b;
                        std::string problem;
                        std::shared_lock guard(app.vfs_lock);
                        if (!player)
                            player = std::make_unique<Sounds>();
                        if (app.vfs->read("sounds\\" + s + ".ogg", b) && !player->play(1, s, b, 1, problem))
                            app.log(problem, 1);
                    }
            ImGui::EndChild();
            ImGui::BeginDisabled(chosen.empty());
            if (ImGui::Button("Вставить"))
            {
                std::string path; // в строке Lua обратная косая пишется дважды
                for (const char c : chosen)
                    path += c == '\\' ? std::string("\\\\") : std::string(1, c);
                insert_line(text, state.cursor, "self:play(\"" + path + "\")");
                player.reset();
                ImGui::CloseCurrentPopup();
            }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled("щелчок — послушать");
            ImGui::EndPopup();
        }
        else
            player.reset();
        ImGui::EndChild();
        if (!error.empty())
            ImGui::TextColored({ 0.94f, 0.47f, 0.38f, 1 }, line ? "Строка %d: %s" : "%.0d%s", line, error.c_str());
        else
            ImGui::TextDisabled("radius — с какого расстояния срабатывает near, self — сам предмет");
        const bool hot = ImGui::GetIO().KeyCtrl && (ImGui::IsKeyPressed(ImGuiKey_S, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false));
        if (ImGui::Button("Сохранить и закрыть") || hot)
            close = save();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Ctrl+S");
        ImGui::SameLine();
        if (ImGui::Button("Закрыть без сохранения"))
            close = true;
        if (!fresh)
        {
            ImGui::SameLine();
            if (ImGui::Button("Снять скрипт"))
            {
                world->set_script(id, "");
                close = true;
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Файл останется в проекте");
        }
    }
    opening = false;
    if (close)
    {
        world = nullptr;
        player.reset();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}
} // namespace xrsdk
