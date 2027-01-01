#include "picker.h"

#include "panels.h"

#include "imgui.h"

#include <algorithm>
#include <cstdlib>

namespace xrsdk
{
std::string home_folder()
{
#ifdef _WIN32
    const wchar_t* h = _wgetenv(L"USERPROFILE");
    return h ? path_utf8(fs::path(h)) : "C:\\";
#else
    const char* h = std::getenv("HOME");
    return h ? h : "/";
#endif
}

void Picker::ask(const std::string& t, const std::string& start, std::function<bool(const std::string&)> g, Done d)
{
    title = t;
    good = std::move(g);
    done = std::move(d);
    active = opening = true;
    std::error_code ec;
    fs::path p = utf8_path(trim(start));
    while (!p.empty() && !fs::is_directory(p, ec) && p != p.parent_path())
        p = p.parent_path();
    go(!start.empty() && !p.empty() && fs::is_directory(p, ec) ? p : utf8_path(home_folder()));
}

void Picker::go(const fs::path& p)
{
    std::error_code ec;
    std::vector<Item> list;
    fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec);
    if (ec)
    {
        problem = "не открывается: " + path_utf8(p);
        return;
    }
    for (; it != fs::directory_iterator(); it.increment(ec))
    {
        if (ec)
            break;
        const std::string name = path_utf8(it->path().filename());
        std::error_code e;
        const bool dir = it->is_directory(e);
        if (name.empty() || name[0] == '.' || (!dir && (!good || !good(name))))
            continue;
        list.push_back({ name, dir, dir ? 0 : it->file_size(e) });
    }
    std::sort(list.begin(), list.end(), [](const Item& a, const Item& b) { return a.folder != b.folder ? a.folder : lower(a.name) < lower(b.name); });
    problem.clear();
    folder = fs::absolute(p, ec).lexically_normal();
    if (folder.filename().empty() && folder != folder.root_path())
        folder = folder.parent_path();
    typed = path_utf8(folder);
    items = std::move(list);
    chosen.assign(items.size(), 0);
}

void Picker::draw()
{
    if (!active)
        return;
    if (opening)
        ImGui::OpenPopup("##выбор");
    opening = false;
    const ImVec2 screen = ImGui::GetMainViewport()->Size;
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({ screen.x / 2, screen.y / 2 }, ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSize({ std::min(screen.x * 0.9f, em * 46), std::min(screen.y * 0.9f, em * 34) });
    if (!ImGui::BeginPopupModal("##выбор", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove))
    {
        active = false;
        return;
    }
    ImGui::TextUnformatted(title.c_str());
    ImGui::Spacing();
    fs::path next;
    if (ImGui::Button("Вверх") || (ImGui::IsKeyPressed(ImGuiKey_Backspace, false) && !ImGui::GetIO().WantTextInput))
        next = folder.parent_path();
    ImGui::SameLine();
    if (ImGui::Button("Домой"))
        next = utf8_path(home_folder());
#ifdef _WIN32
    for (char d = 'C'; d <= 'Z'; ++d) // буква диска; A и B щёлкали бы дисководом
        if (std::error_code ec; fs::exists(std::string(1, d) + ":\\", ec))
        {
            ImGui::SameLine();
            if (ImGui::Button((std::string(1, d) + ":").c_str()))
                next = std::string(1, d) + ":\\";
        }
#else
    for (const char* m : { "/media", "/run/media", "/mnt" })
        if (std::error_code ec; fs::is_directory(m, ec) && !fs::is_empty(m, ec) && !ec)
        {
            ImGui::SameLine();
            if (ImGui::Button(m))
                next = m;
        }
#endif
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##путь", typed.data(), typed.capacity() + 1, ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll, grow, &typed))
        next = utf8_path(trim(typed));
    const float foot = ImGui::GetFrameHeightWithSpacing() + em * 0.5f;
    std::vector<std::string> result;
    bool finish = false;
    if (ImGui::BeginChild("список", { 0, -foot }, ImGuiChildFlags_Borders))
    {
        if (!problem.empty())
            ImGui::TextColored({ 0.9f, 0.45f, 0.35f, 1 }, "%s", problem.c_str());
        if (items.empty())
            ImGui::TextDisabled(good ? "Подходящих файлов здесь нет" : "Папок внутри нет");
        ImGuiListClipper clip;
        clip.Begin(int(items.size()));
        while (clip.Step())
            for (int k = clip.DisplayStart; k < clip.DisplayEnd; ++k)
            {
                const size_t i = size_t(k);
                ImGui::PushID(k);
                if (items[i].folder)
                {
                    if (ImGui::Selectable((items[i].name + "/").c_str()))
                        next = folder / utf8_path(items[i].name);
                }
                else
                {
                    bool on = chosen[i] != 0;
                    if (ImGui::Checkbox(items[i].name.c_str(), &on))
                        chosen[i] = on;
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", human_size(items[i].size).c_str());
                }
                ImGui::PopID();
            }
    }
    ImGui::EndChild();
    const size_t count = size_t(std::count(chosen.begin(), chosen.end(), 1));
    ImGui::BeginDisabled(good && !count);
    if (ImGui::Button(good ? format("Взять (%zu)###взять", count).c_str() : "Эта папка###взять"))
    {
        if (!good)
            result.push_back(path_utf8(folder));
        for (size_t i = 0; i < items.size(); ++i)
            if (chosen[i])
                result.push_back(path_utf8(folder / utf8_path(items[i].name)));
        finish = true;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Отмена") || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        finish = true;
    if (!good)
    {
        ImGui::SameLine();
        ImGui::TextDisabled("выбрана: %s", path_utf8(folder).c_str());
    }
    if (finish)
    {
        active = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
    if (!next.empty())
        go(next);
    if (!result.empty())
        done(result);
}
} // namespace xrsdk
