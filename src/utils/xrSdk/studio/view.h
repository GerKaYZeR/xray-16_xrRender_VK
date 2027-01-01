#pragma once
// Трёхмерный просмотр: модель или уровень в видеопамяти, камера, картинка для панели.
#include "gl.h"
#include "model.h"

#include <unordered_map>

namespace xrsdk
{
struct Matrix
{
    float m[16]{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 }; // строками, вектор слева: так же, как в движке
};
Matrix operator*(const Matrix& a, const Matrix& b);

enum class Axis { free, front, side, top }; // Cam, X-Y, Y-Z, X-Z

struct Camera
{
    Axis axis = Axis::free;
    float pos[3]{ 0, 0, -5 }, yaw = 0, pitch = 0;
    float target[3]{}, distance = 5; // облёт вокруг точки
    bool orbit = true;
    float scale = 5;                 // плоские виды: сколько метров от центра до края по высоте
    float speed = 6, fov = 67;

    void frame(const Box& box); // поставить так, чтобы всё было видно
    void look(float dx, float dy);
    void pan(float dx, float dy, float height);
    void zoom(float steps);
    void fly(float right, float up, float forward, float seconds);
    void direction(float* out) const;
    Matrix view_projection(float aspect, float range) const;
};

enum class Shade { texture, clay, normals, uv };

struct ViewOptions
{
    Shade shade = Shade::texture;
    bool wire = false, grid = true, bones = false, backfaces = false;
    int only_material = -1; // выделенный материал
};

// Текстуры просит у владельца по имени и рисует шашечкой, пока их нет.
struct TextureSource
{
    virtual ~TextureSource() = default;
    virtual GLuint texture(const std::string& name) = 0;
};

class Viewer
{
public:
    bool init(std::string& error);
    void set_model(std::shared_ptr<const Model> m);
    const Model* model() const { return current.get(); }

    // Рисует в картинку нужного размера и возвращает её номер.
    GLuint render(int slot, int w, int h, const Camera& camera, const ViewOptions& options, TextureSource& textures);
    u32 drawn_parts = 0, drawn_triangles = 0;

private:
    struct Target
    {
        GLuint fbo = 0, color = 0, depth = 0;
        int w = 0, h = 0;
    };
    void lines(const std::vector<float>& points, const float* color, const Matrix& vp);
    Target targets[4];
    std::shared_ptr<const Model> current;
    std::vector<u32> order; // части по материалам
    GLuint program = 0, vao = 0, vbo = 0, ibo = 0, line_vao = 0, line_vbo = 0;
    int u_vp = -1, u_world = -1, u_mode = -1, u_color = -1, u_texture = -1, u_cutout = -1;
};
} // namespace xrsdk
