#pragma once
// Сцена проекта: дерево узлов с местом, моделью, светом, камерой. Файл .xrscene -- JSON, его видно в git и можно править руками.
// Оси как в игре: Y вверх, Z вперёд, тройка левая. Поворот -- в градусах: рыскание (вокруг Y), наклон (X), крен (Z).
#include "json.h"
#include "model.h"

#include <map>

namespace xrsdk
{
using Mat = std::array<float, 16>; // строками, вектор слева

enum class NodeKind { group, model, light, sun, camera, spawn };
const char* node_kind_title(NodeKind k);

struct Node
{
    u32 id = 0, parent = 0; // 0 -- в корне
    NodeKind kind = NodeKind::group;
    std::string name;
    bool visible = true;
    float position[3]{}, rotation[3]{}, scale[3]{ 1, 1, 1 };
    std::string model;   // «primitive:box» или путь в gamedata: «meshes\props\crate.ogf»
    std::string texture; // заменить текстуру модели; пусто -- как в модели
    float spin = 0, orbit = 0; // живой предмет: градусов в секунду и радиус круга вокруг своего места; 0 и 0 -- стоит
    float tile = 1;      // повторов текстуры на метр, только у заготовок
    float color[3]{ 1, 1, 1 }, power = 1, range = 8; // свет
    float fov = 67;      // камера
    std::string section, data; // спаун: секция настроек и custom_data
    std::string script;  // свой скрипт предмета: имя файла в scripts, без расширения

    Mat local() const;
};

class Scene
{
public:
    std::vector<Node> nodes; // родитель всегда раньше детей
    float ambient[3]{ 0.30f, 0.32f, 0.36f };
    bool wet = false; // после дождя: лужи и мокрый блеск

    static Scene sample(); // пол, ящик, солнце и камера
    static bool parse(std::string_view text, Scene& out, std::string& error);
    std::string dump() const;
    bool save(const fs::path& path, std::string& error) const;

    Node* find(u32 id);
    const Node* find(u32 id) const { return const_cast<Scene*>(this)->find(id); }
    Node& add(NodeKind kind, const std::string& name, u32 parent = 0); // имя станет единственным
    u32 copy(u32 id);  // вместе с детьми, рядом; номер копии
    void remove(u32 id); // вместе с детьми
    bool attach(u32 id, u32 parent); // место в мире сохраняется; под своего же ребёнка не повесит
    bool under(u32 id, u32 top) const; // id -- это top или лежит под ним
    Mat world(u32 id) const;
    void place(u32 id, const Mat& world); // поставить узел так, чтобы в мире получилось это
    bool shown(u32 id) const; // и сам виден, и все родители

private:
    std::string free_name(const std::string& name) const;
    void sort();
    u32 next = 1;
};

Mat multiply(const Mat& a, const Mat& b);
bool invert(const Mat& m, Mat& out);
void transform_point(const Mat& m, const float* p, float* out);
void transform_vector(const Mat& m, const float* v, float* out);

// Расстояние по лучу до твёрдого в модели; мимо -- 1e30. normal -- куда смотрит грань, навстречу лучу.
float ray_model(const Model& m, const float* origin, const float* direction, float* normal = nullptr);

// Заготовки: «box», «sphere», «cylinder», «plane». Размер -- метр.
Model primitive(const std::string& name, float tile);

// Всё видимое -- одной моделью для показа. Геометрия складывается один раз на каждый файл, сдвиг узла меняет только матрицу.
class SceneModel
{
public:
    using Load = std::function<bool(const std::string& path, Model& out, std::string& error)>;
    // true -- поменялась геометрия, её надо заново отдать видеокарте; false -- только места.
    bool update(const Scene& s, const Load& load);
    std::shared_ptr<Model> model = std::make_shared<Model>();
    std::vector<u32> owner;                     // узел каждой части
    std::map<std::string, std::string> broken;  // модель -> почему не открылась
    void forget() { empty = true; } // файлы поменялись

    // Ближайший узел на луче; 0 -- мимо. Узел skip луч не замечает.
    u32 pick(const float* origin, const float* direction, float& distance, float* normal = nullptr, u32 skip = 0) const;
    u32 pick_loosely(const float* origin, const float* direction, float limit) const; // по рамкам небольших предметов
    bool bounds(const Scene& s, u32 id, Box& world) const; // узел с детьми

private:
    struct Piece
    {
        std::vector<Part> parts;
        std::vector<Mat> matrices;
        std::vector<Material> materials;
    };
    std::map<std::string, Piece> used;
    bool empty = true;
};
} // namespace xrsdk
