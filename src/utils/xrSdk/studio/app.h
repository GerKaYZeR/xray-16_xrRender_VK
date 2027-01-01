#pragma once
// Состояние редактора: проект, файлы игры, фоновые задания, журнал, открытый документ.
#include "process.h"
#include "import.h"
#include "project.h"
#include "scene.h"
#include "spawn.h"
#include "texture.h"
#include "view.h"

#include <condition_variable>
#include <deque>
#include <shared_mutex>
#include <thread>

namespace xrsdk
{
struct LogLine
{
    int level = 0; // 0 -- обычная, 1 -- предупреждение, 2 -- ошибка
    std::string text;
};

// Одно дело за раз в рабочем потоке; итог применяется в главном.
class Jobs
{
public:
    using Work = std::function<void(Progress&)>;
    using Done = std::function<void()>;
    Jobs();
    ~Jobs();
    void add(std::string name, Work work, Done done);
    void poll(); // каждый кадр в главном потоке
    bool busy() const { return pending != 0; }
    std::string current() const;
    Progress progress;

private:
    struct Job
    {
        std::string name;
        Work work;
        Done done;
    };
    void run();
    mutable std::mutex lock;
    std::condition_variable wake;
    std::deque<Job> queue, finished;
    std::string name;
    std::atomic<int> pending{ 0 };
    bool stop = false;
    std::thread thread;
};

// Текстуры для просмотра: читаются в своём потоке, в видеопамять -- понемногу за кадр.
class TextureCache : public TextureSource
{
public:
    explicit TextureCache(const class App& app);
    ~TextureCache() override;
    GLuint texture(const std::string& name) override; // имя из модели: «act\act_stalker»
    void clear(const std::string& level_folder = "");
    void retry(); // файлы поменялись: чего не было, могло появиться
    void poll();
    size_t waiting() const;
    u64 memory = 0;
    u32 max_size = 1024;
    std::vector<std::string> missing;

private:
    struct Loaded
    {
        std::string name;
        Texture texture;
        bool ok = false;
        u32 generation = 0;
    };
    void run();
    const App& app;
    std::unordered_map<std::string, GLuint> ready;
    mutable std::mutex lock;
    std::condition_variable wake;
    std::deque<std::pair<std::string, u32>> queue;
    std::deque<Loaded> done;
    std::string folder;
    u32 generation = 0;
    bool stop = false;
    GLuint checker = 0, plain = 0; // нет такой текстуры; текстура и не задана
    std::thread thread;
};

GLuint upload_texture(const Texture& t, u64* memory = nullptr);

enum class DocKind { none, text, texture, model, scene, binary };

struct Document
{
    DocKind kind = DocKind::none;
    std::string path, error;
    bytes data;
    std::string text; // utf-8
    bool dirty = false, too_big = false;
    Texture texture;
    std::shared_ptr<const Model> model;
    Scene scene; // только что прочитанная; дальше живёт в App::scene
    std::vector<std::pair<u32, u64>> versions; // источник и размер: сверху вниз
};

class SceneEditor;

// Строка в списке проектов на стартовом экране.
struct Recent
{
    std::string path, name, about;
    bool project = false, lost = false;
};

class App
{
public:
    App();
    ~App();
    void log(const std::string& text, int level = 0);
    void open_game(const fs::path& base, const fs::path& project_folder);
    void open_project(const fs::path& file);
    bool new_project(const Project& p, std::string& error); // создать и открыть
    void forget(const std::string& path); // убрать из списка; файлы остаются
    void list_recent();
    void new_scene(const std::string& name);
    void import_files(const std::vector<std::string>& files, const ImportOptions& options);
    void spawn_unpack();
    void spawn_pack();
    void open_file(const std::string& path);
    void open_level(const std::string& folder); // «levels\zaton»
    void save_document();
    void take_to_project(const std::string& path);
    void build(Target target);
    void launch();
    bool start_scene(Scene& scene, std::string& name);
    void export_game(); // готовая игра папкой
    void add_testground(); // полигон шейдеров в проект
    void find_phones();
    void send_to_phone(const Phone& phone); // собрать под Android и положить в папку игры
    void export_document(const fs::path& to);
    void check_files(const std::string& folder);
    void rescan();
    void load_settings();
    void save_settings();

    Jobs jobs;
    mutable std::shared_mutex vfs_lock;
    std::shared_ptr<Vfs> vfs;
    Project project;
    Document doc;
    Viewer viewer;
    std::unique_ptr<TextureCache> textures;
    Camera cameras[4];
    ViewOptions view;
    GLuint preview = 0;
    std::vector<std::string> recent, levels, scenes;
    std::vector<Recent> cards;
    std::unique_ptr<SceneEditor> scene; // открыта, пока doc.kind == scene
    std::vector<Phone> phones;
    std::vector<LogLine> lines;
    std::vector<std::string> problems; // пути файлов с ошибками и что с ними
    std::mutex log_lock;
    u32 files_version = 0, document = 0; // document -- который по счёту открытый документ
    fs::path settings;

private:
    void list_folders();
    void set_document(Document d);
};
} // namespace xrsdk
