#pragma once
// Геометрия игры: модели .ogf и уровни (level + level.geom). Ось Y -- вверх, координаты как в игре, левая тройка.
#include "common.h"

#include <array>

namespace xrsdk
{
struct Vertex
{
    float p[3], n[3], uv[2];
};

struct Box
{
    float min[3]{ 1e30f, 1e30f, 1e30f }, max[3]{ -1e30f, -1e30f, -1e30f };
    void add(const float* p)
    {
        for (int i = 0; i < 3; ++i)
        {
            min[i] = p[i] < min[i] ? p[i] : min[i];
            max[i] = p[i] > max[i] ? p[i] : max[i];
        }
    }
    bool valid() const { return min[0] <= max[0]; }
};

struct Material
{
    std::string shader;  // «default», «models\\model», «details\\set»
    std::string texture; // без папки textures и расширения: «act\\act_stalker»
    bool cutout = false; // вырез по прозрачности: листва, решётки
    bool blend = false;  // стекло, вода, эффекты
};

struct Part
{
    u32 material = 0;         // номер в Model::materials
    u32 first = 0, count = 0; // индексы
    u32 base = 0;             // прибавка к номерам вершин
    int matrix = -1;          // номер в Model::matrices (деревья уровня стоят копиями), -1 -- на месте
    u32 lod_of = 0;           // уровень детализации: 0 -- полная модель
    Box box;                  // в координатах мира
};

struct Bone
{
    std::string name, parent;
    int up = -1;              // номер родителя
    float position[3]{};      // в координатах модели, поза привязки
    bool placed = false;
};

struct Model
{
    std::vector<Vertex> vertices;
    std::vector<u32> indices;
    std::vector<Material> materials;
    std::vector<Part> parts;
    std::vector<std::array<float, 16>> matrices; // по строкам, как в движке: вектор слева
    std::vector<Bone> bones;
    std::vector<std::string> motions;            // имена анимаций внутри файла
    std::vector<std::string> motion_refs;        // и ссылки на .omf
    std::string user_data;                       // ini из модели
    std::string source, author;                  // откуда собрана
    std::string kind;                            // как показать человеку
    bool solid = false;                          // есть формы для физики: такая модель может лежать и падать
    Box box;
    u32 triangles() const;
};

bool load_ogf(const bytes& file, Model& out, std::string& error);

struct LevelPaths
{
    bytes level, geom; // файлы level и level.geom
};
bool load_level(const LevelPaths& in, Model& out, std::string& error);

// Wavefront OBJ + MTL: открывается в Blender и в любом другом редакторе. textures -- где искать .png рядом с моделью.
bool save_obj(const fs::path& path, const Model& m, const std::string& textures, std::string& error);
} // namespace xrsdk
