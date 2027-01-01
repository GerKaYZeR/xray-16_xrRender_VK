#pragma once
#include "app.h"

struct ImFont;

namespace xrsdk
{
struct Panels
{
    App& app;
    char search[128] = "", log_filter[128] = "", path_game[1024] = "", path_project[1024] = "", path_export[1024] = "";
    bool quad = false, show_start = true, errors_only = false, layout_reset = true, only_project = false;

    explicit Panels(App& a) : app(a) {}
    void draw();

private:
    void menu();
    void start_window();
    void files();
    void viewer();
    void inspector();
    void project_panel();
    void log_panel();
    void problems_panel();
    void status(float height);
    void tree(size_t from, size_t to, size_t depth);
    void viewport(int slot, float w, float h);
    void file_menu(const std::string& path);
    u32 listed_version = ~0u;
    std::string listed_search;
    bool listed_project = false;
    std::vector<u32> found;
    int active_view = 3;
    float texture_zoom = 1, texture_x = 0, texture_y = 0;
    std::string shown_texture;
};
void theme(float scale);
bool load_fonts(float size);
extern ImFont* mono_font;
} // namespace xrsdk
