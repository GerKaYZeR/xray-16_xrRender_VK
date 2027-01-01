#pragma once
// Редактор сцены: дерево узлов, свойства, расстановка мышью, отмена.
#include "hands.h"

struct ImVec2;
struct ImDrawList;

namespace xrsdk
{
enum class Tool { move, rotate, scale };

class SceneEditor : public HandsWorld
{
public:
    Scene& things() override { return scene; }
    SceneModel& things_model() override { return shown; }
    void things_moved(u32 marked) override;
    u32 thing_put(const Thing& t) override;
    u32 thing_done(u32 id) override;
    void thing_drop(u32 id) override;
    void thing_erase(u32 id) override;
    void things_undo() override { undo(); }
    bool scriptable(u32, std::string&) const override { return true; }
    void set_script(u32 id, const std::string& name) override;

    SceneEditor(App& app, Scene s);
    void reload(); // файлы проекта поменялись
    void refresh(); // сцена -> просмотр

    void hierarchy();
    void inspector();
    void toolbar();
    // Мышь и клавиши в окне просмотра и всё, что рисуется поверх картинки.
    void viewport(int slot, const ImVec2& at, const ImVec2& size);

    u32 add(NodeKind kind, const std::string& name, const std::string& model = "");
    u32 drop(const std::string& file, int slot, const ImVec2& at, const ImVec2& size); // файл из дерева на сцену
    void undo();
    void redo();

    Scene scene;
    u32 selected = 0, want_script = 0; // want_script -- открыть окно скрипта этому узлу
    Tool tool = Tool::move;
    bool local = false, snap = false;

private:
    void commit(); // шаг для отмены
    void restore(Scene&& s);
    void act(u32 id, int what); // команды из меню узла
    void create_menu();
    void keys(int slot, bool commands);
    void branch(u32 parent);
    void gizmo(int slot, const ImVec2& at, const ImVec2& size, ImDrawList* draw, bool hovered);
    bool project(int slot, const ImVec2& at, const ImVec2& size, const float* p, ImVec2& out) const;
    void ray(int slot, const ImVec2& at, const ImVec2& size, float* origin, float* direction) const;
    void spot(int slot, float* out) const; // куда ставить новое

    App& app;
    SceneModel shown;
    std::vector<Scene> past, future;
    Scene last;
    std::string last_text;
    u32 rename = 0, scroll_to = 0;
    char name[256] = "";
    std::string dropped;
    int keys_frame = -1;

    struct Drag
    {
        int handle = -1, slot = -1; // 0..2 -- оси, 3..5 -- плоскости поперёк осей, 6 -- всё сразу
        Node start;
        Mat world{};
        float axis[3]{}, other[3]{}, from[3]{}, angle = 0;
        float mouse_x = 0, mouse_y = 0;
    } drag;
};
} // namespace xrsdk
