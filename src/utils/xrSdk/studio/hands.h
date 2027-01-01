#pragma once
// «Руки»: ходить по сцене или уровню от первого лица, доставать предметы из инвентаря, ставить, двигать и писать им скрипты.
#include "app.h"
#include "script.h"

struct ImVec2;

namespace xrsdk
{
// Что можно достать из инвентаря.
struct Thing
{
    std::string title, group, section, model; // model -- «meshes\...», «primitive:box» или «light»
};

// Мир, в котором работают руки: своя сцена или уровень игры с распакованным спауном.
class HandsWorld
{
public:
    virtual ~HandsWorld() = default;
    virtual Scene& things() = 0;           // узлы, которые можно брать
    virtual SceneModel& things_model() = 0;
    virtual void things_moved(u32 marked) = 0; // узлы сдвинулись: показать и подсветить этот
    virtual void things_hold(bool) {}      // список предметов пока не менять
    virtual u32 thing_put(const Thing& t) = 0;  // новый узел, пока только в руках
    virtual u32 thing_done(u32 id) = 0;    // поставили: записать, шаг для отмены; возвращает его номер теперь
    virtual void thing_drop(u32 id) = 0;   // новый узел так и не поставили
    virtual void thing_erase(u32 id) = 0;
    virtual void things_undo() = 0;
    virtual bool scriptable(u32 id, std::string& why) const = 0;
    virtual void set_script(u32 id, const std::string& name) = 0;
};

// Всё, что есть в инвентаре, и картинки к нему.
class Catalog
{
public:
    explicit Catalog(App& a) : app(a) {}
    ~Catalog();
    void need(bool level); // собрать список, если проект или его файлы поменялись
    bool ready() const { return built; }
    GLuint icon(const Thing& t); // 0 -- ещё рисуется
    void poll();                 // по картинке за кадр
    std::vector<Thing> list;
    std::vector<std::string> groups;

private:
    struct Icon
    {
        GLuint texture = 0;
        bool settled = false, broken = false;
    };
    App& app;
    bool built = false, asked = false, for_level = false;
    u32 version = ~0u;
    std::unique_ptr<TextureCache> textures;
    std::unique_ptr<Viewer> viewer;
    std::map<std::string, Icon> icons;
    std::deque<std::string> queue;
};

class Live;

// Окно со скриптом предмета.
class ScriptWindow
{
public:
    explicit ScriptWindow(App& a) : app(a) {}
    void open(HandsWorld& w, u32 id);
    void draw();
    bool is_open() const { return world != nullptr; }

private:
    bool save();
    std::string free_name(const std::string& title) const;
    App& app;
    HandsWorld* world = nullptr;
    u32 id = 0;
    std::string title, name, text, saved, error, why;
    int line = 0;
    u32 document = 0;
    bool opening = false, allowed = true, fresh = false;
};

class Hands
{
public:
    Hands(App& a, ScriptWindow& s);
    ~Hands();
    bool active() const { return world != nullptr; }
    bool captured() const { return active() && !inventory && !script.is_open(); } // мышь отдана взгляду
    void begin(HandsWorld& w, bool level);
    void end();
    void look(float dx, float dy);
    void viewport(const ImVec2& at, const ImVec2& size, bool clicked_left, bool clicked_right);
    void check(); // раз в кадр, раньше всего: документ сменился -- рук больше нет
    void draw();  // инвентарь
    std::unique_ptr<Live> live;

private:
    float hit(const float* o, const float* d, u32& id, float* normal, u32 skip) const;
    void walk(float dt);
    void carry();
    void take(const Thing& t);
    void release();
    void cancel();
    void play(bool on);
    void inventory_window();

    App& app;
    ScriptWindow& script;
    Catalog catalog;
    HandsWorld* world = nullptr;
    bool on_level = false, inventory = false, opening = false, fly = false, grounded = false, falls = true;
    float fall = 0, reach = 4;
    u32 held = 0, aimed = 0, document = 0;
    bool fresh = false, was_free = false;
    Thing last;
    Mat pose{}, start{};
    std::string search, group;
};
} // namespace xrsdk
