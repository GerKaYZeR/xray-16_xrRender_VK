#pragma once
// Распакованный all.spawn в окне: список с поиском, правка текста объекта, точки на открытом уровне, перенос и копия щелчком.
#include "hands.h"
#include "ini.h"

struct ImVec2;

namespace xrsdk
{
class SpawnPanel : public HandsWorld
{
public:
    Scene& things() override { return props; }
    SceneModel& things_model() override { return props_model; }
    void things_moved(u32 marked) override;
    void things_hold(bool on) override { frozen = on; }
    u32 thing_put(const Thing& t) override;
    u32 thing_done(u32 id) override;
    void thing_drop(u32 id) override;
    void thing_erase(u32 id) override;
    void things_undo() override { undo(); }
    bool scriptable(u32 id, std::string& why) const override;
    void set_script(u32 id, const std::string& name) override;
    void follow() { sync(); }
    bool on_level() const; // открыт уровень, и его спаун распакован

    explicit SpawnPanel(App& a) : app(a) {}
    void draw();
    // Поверх картинки уровня; true -- щелчок достался нам.
    bool viewport(int slot, const ImVec2& at, const ImVec2& size, bool hovered);
    bool flush(); // правка текста -- на диск; false -- в ней ошибка, остаёмся на объекте

private:
    struct Entry
    {
        u32 file;
        size_t from, to; // кусок файла от «[» до следующей секции
        std::string id, section, name, visual, script, data; // data -- custom_data
        float position[3]{}, direction[3]{};
        bool placed = false;
    };
    struct TextFile
    {
        std::string name, level, text; // cp1251, как на диске
    };
    void load();
    void scan();
    void change(u32 file, const std::string& text, const std::string& select); // сразу на диск, с отменой
    void select(int i);
    bool under_mouse(int slot, const ImVec2& at, const ImVec2& size, float* point) const;
    std::string moved(const Entry& e, const float* to, const float* direction, bool copy) const;
    void undo();
    void sync(); // объекты рядом с камерой -- моделями на уровне
    std::string key(const Entry& e) const { return files[e.file].name + "/" + e.id; }
    int entry_of(u32 node) const;

    App& app;
    fs::path folder;
    u32 version = ~0u;
    std::vector<TextFile> files;
    std::vector<Entry> list;
    std::vector<int> shown;
    std::vector<std::pair<u32, std::string>> past;
    int current = -1;
    std::string filter, listed_filter = "?", edited, origin;
    bool here_only = false, listed_here = false, scroll = false;
    float reach = 80;
    Scene props;
    SceneModel props_model;
    std::map<std::string, u32> ids; // объект -> номер узла, пока открыт проект
    u32 next_id = 1, synced_document = ~0u;
    float synced_at[3]{};
    bool dirty = true, frozen = false;
    mutable Ini ini;
    mutable u32 ini_version = ~0u;
};
} // namespace xrsdk
