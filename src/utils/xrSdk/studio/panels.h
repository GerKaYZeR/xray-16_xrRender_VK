#pragma once
#include "app.h"
#include "picker.h"
#include "hands.h"
#include "spawn_panel.h"

struct ImFont;
struct ImGuiInputTextCallbackData;

namespace xrsdk
{
struct Panels
{
    App& app;
    char search[128] = "", log_filter[128] = "", path_export[1024] = "";
    std::string path_game;
    bool quad = false, show_start = true, errors_only = false, layout_reset = true, only_project = false, quit = false;
    Picker picker;
    SpawnPanel spawn;
    ScriptWindow script;
    Hands hands;
    float view_centre[2]{}; // середина просмотра: туда прячется мышь, пока работают руки

    explicit Panels(App& a) : app(a), spawn(a), script(a), hands(a, script) {}
    void draw();
    void offer_import(const std::vector<std::string>& files); // спросить, куда и как
    void open_path(const std::string& p); // проект или папка игры
    void open_file(const std::string& path);
    void open_level(const std::string& folder);
    void ask_quit();

private:
    void menu();
    void start_window();
    void import_window();
    void unsaved_window();
    void run_pending(const std::string& what);
    void scene_panel();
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
    bool start_ready = false, create_mod = false;
    std::string create_name, create_where, create_error, pending_open;
    std::vector<std::string> import_list;
    ImportOptions import_options;
    char scene_name[128] = "";
    int active_view = 3;
    float texture_zoom = 1, texture_x = 0, texture_y = 0;
    std::string shown_texture;
};
int grow(ImGuiInputTextCallbackData* d); // InputText прямо в std::string
void theme(float scale);
bool load_fonts(float size);
extern ImFont* mono_font;
} // namespace xrsdk
