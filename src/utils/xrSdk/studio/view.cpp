#include "view.h"

#include <algorithm>
#include <cmath>

namespace gl
{
#define F(type, name) type name = nullptr;
XRSDK_GL(F)
#undef F

bool load()
{
    bool ok = true;
#define F(type, name) ok = (name = reinterpret_cast<type>(SDL_GL_GetProcAddress("gl" #name))) != nullptr && ok;
    XRSDK_GL(F)
#undef F
    return ok;
}
} // namespace gl

namespace xrsdk
{
constexpr float PI = 3.14159265f;

Matrix operator*(const Matrix& a, const Matrix& b)
{
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
        {
            float s = 0;
            for (int k = 0; k < 4; ++k)
                s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}

static void cross(const float* a, const float* b, float* o)
{
    o[0] = a[1] * b[2] - a[2] * b[1];
    o[1] = a[2] * b[0] - a[0] * b[2];
    o[2] = a[0] * b[1] - a[1] * b[0];
}
static float dot(const float* a, const float* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static void unit(float* v)
{
    const float l = std::sqrt(dot(v, v));
    for (int i = 0; i < 3 && l > 0; ++i)
        v[i] /= l;
}

void Camera::direction(float* d) const
{
    d[0] = std::sin(yaw) * std::cos(pitch);
    d[1] = std::sin(pitch);
    d[2] = std::cos(yaw) * std::cos(pitch);
}

void Camera::frame(const Box& box)
{
    if (!box.valid())
        return;
    float size = 0;
    for (int i = 0; i < 3; ++i)
    {
        target[i] = (box.min[i] + box.max[i]) / 2;
        size = std::max(size, box.max[i] - box.min[i]);
    }
    size = std::max(size, 0.05f);
    scale = size * 0.6f;
    distance = size * 1.3f;
    speed = std::clamp(size * 0.4f, 0.5f, 40.f);
    orbit = size < 60; // предмет облетаем, по уровню летаем
    if (orbit)
    {
        yaw = -2.5f; // лицом к нам: модели в игре смотрят вдоль +Z
        pitch = -0.25f;
    }
    else
    {
        yaw = 0.6f;
        pitch = -0.5f;
    }
    float d[3];
    direction(d);
    for (int i = 0; i < 3; ++i)
        pos[i] = target[i] - d[i] * (orbit ? distance : distance * 0.5f);
}

void Camera::look(float dx, float dy)
{
    yaw += dx * 0.005f;
    pitch = std::clamp(pitch - dy * 0.005f, -1.55f, 1.55f);
    if (orbit)
    {
        float d[3];
        direction(d);
        for (int i = 0; i < 3; ++i)
            pos[i] = target[i] - d[i] * distance;
    }
}

void Camera::turn(float dx, float dy)
{
    yaw += dx * 0.005f;
    pitch = std::clamp(pitch - dy * 0.005f, -1.55f, 1.55f);
    float d[3];
    direction(d);
    for (int i = 0; i < 3; ++i)
        target[i] = pos[i] + d[i] * distance;
}

void Camera::basis(float* d, float* r, float* u) const
{
    float up[3] = { 0, 1, 0 };
    switch (axis)
    {
    case Axis::free: direction(d); break;
    case Axis::front: d[0] = 0, d[1] = 0, d[2] = 1; break;
    case Axis::side: d[0] = 1, d[1] = 0, d[2] = 0; break;
    case Axis::top: d[0] = 0, d[1] = -1, d[2] = 0; up[1] = 0, up[2] = 1; break;
    }
    cross(up, d, r);
    unit(r);
    cross(d, r, u);
}

void Camera::ray(float x, float y, float aspect, float range, float* o, float* dir) const
{
    float d[3]{}, r[3]{}, u[3]{};
    basis(d, r, u);
    if (axis == Axis::free)
    {
        const float k = std::tan(fov * PI / 360);
        for (int i = 0; i < 3; ++i)
        {
            o[i] = pos[i];
            dir[i] = d[i] + r[i] * x * aspect * k + u[i] * y * k;
        }
        unit(dir);
    }
    else
        for (int i = 0; i < 3; ++i)
        {
            o[i] = target[i] - d[i] * range + (r[i] * x * aspect + u[i] * y) * scale;
            dir[i] = d[i];
        }
}

void Camera::pan(float dx, float dy, float height)
{
    if (axis != Axis::free)
    {
        const float k = 2 * scale / height;
        const int right = axis == Axis::side ? 2 : 0, up = axis == Axis::top ? 2 : 1;
        target[right] -= dx * k * (axis == Axis::side ? -1.f : 1.f);
        target[up] += dy * k;
        return;
    }
    float d[3], r[3], u[3];
    const float world_up[3] = { 0, 1, 0 };
    direction(d);
    cross(world_up, d, r);
    unit(r);
    cross(d, r, u);
    const float k = (orbit ? distance : speed) * 1.2f / height;
    for (int i = 0; i < 3; ++i)
    {
        const float move = (-dx * r[i] + dy * u[i]) * k;
        pos[i] += move;
        target[i] += move;
    }
}

void Camera::zoom(float steps)
{
    const float k = std::pow(0.88f, steps);
    if (axis != Axis::free)
        scale = std::clamp(scale * k, 0.01f, 5000.f);
    else if (orbit)
    {
        distance = std::clamp(distance * k, 0.02f, 5000.f);
        look(0, 0);
    }
    else
        speed = std::clamp(speed / k, 0.2f, 200.f);
}

void Camera::fly(float right, float up, float forward, float seconds)
{
    float d[3], r[3];
    const float world_up[3] = { 0, 1, 0 };
    direction(d);
    cross(world_up, d, r);
    unit(r);
    for (int i = 0; i < 3; ++i)
    {
        const float move = (r[i] * right + world_up[i] * up + d[i] * forward) * speed * seconds;
        pos[i] += move;
        target[i] += move;
    }
}

Matrix Camera::view_projection(float aspect, float range) const
{
    float d[3]{}, eye[3], r[3]{}, u[3]{};
    basis(d, r, u);
    for (int i = 0; i < 3; ++i)
        eye[i] = axis == Axis::free ? pos[i] : target[i] - d[i] * range;
    Matrix v;
    for (int i = 0; i < 3; ++i)
    {
        v.m[i * 4] = r[i];
        v.m[i * 4 + 1] = u[i];
        v.m[i * 4 + 2] = d[i];
    }
    v.m[12] = -dot(r, eye);
    v.m[13] = -dot(u, eye);
    v.m[14] = -dot(d, eye);
    Matrix p;
    if (axis == Axis::free)
    {
        // Ближняя плоскость растёт с размером сцены, чтобы глубины хватало и на пистолет, и на Затон.
        const float n = std::clamp(range * 0.0005f, 0.005f, 0.2f), f = range * 4 + 10, k = 1 / std::tan(fov * PI / 360);
        p.m[0] = k / aspect;
        p.m[5] = k;
        p.m[10] = (f + n) / (f - n);
        p.m[11] = 1;
        p.m[14] = -2 * f * n / (f - n);
        p.m[15] = 0;
    }
    else
    {
        p.m[0] = 1 / (scale * aspect);
        p.m[5] = 1 / scale;
        p.m[10] = 1 / (range + 1);
        p.m[14] = -1 * range / (range + 1);
    }
    return v * p;
}

static const char* const VS = R"(#version 330 core
layout(location = 0) in vec3 P; layout(location = 1) in vec3 N; layout(location = 2) in vec2 T;
uniform mat4 vp; uniform mat4 world; out vec3 n; out vec3 w; out vec2 t;
void main() { vec4 q = world * vec4(P, 1.0); gl_Position = vp * q; w = q.xyz; n = transpose(inverse(mat3(world))) * N; t = T; })";
static const char* const FS = R"(#version 330 core
in vec3 n; in vec3 w; in vec2 t; out vec4 o; uniform int mode; uniform int cutout; uniform vec4 color; uniform sampler2D s;
uniform int lights; uniform vec4 at[8]; uniform vec3 light[8]; uniform vec3 ambient; // lights < 0 -- дежурный свет
void main() {
    if (mode == 4) { o = color; return; }
    vec4 c = mode == 0 ? texture(s, t) : vec4(0.47, 0.46, 0.44, 1.0);
    if (cutout == 1 && mode == 0 && c.a < 0.5) discard;
    vec3 v = dot(n, n) > 0.0001 ? normalize(n) : vec3(0.0, 1.0, 0.0);
    if (mode == 2) { o = vec4(v * 0.5 + 0.5, 1.0); return; }
    if (mode == 3) { vec2 k = floor(t * 8.0); float q = mod(k.x + k.y, 2.0); c = vec4(mix(vec3(0.25, 0.45, 0.75), vec3(0.85), q), 1.0); }
    vec3 sum = vec3(0.62 + 0.25 * v.y + 0.75 * max(dot(v, normalize(vec3(0.45, 0.75, -0.5))), 0.0));
    if (lights >= 0) {
        sum = ambient * (1.0 + 0.3 * v.y);
        for (int i = 0; i < lights; ++i) {
            if (at[i].w == 0.0) { sum += light[i] * max(dot(v, -at[i].xyz), 0.0); continue; }
            vec3 d = at[i].xyz - w; float r = length(d), k = clamp(1.0 - r / at[i].w, 0.0, 1.0);
            sum += light[i] * k * k * max(dot(v, d / max(r, 0.001)), 0.0);
        }
    }
    o = vec4(c.rgb * sum * color.rgb, cutout == 2 ? max(c.a, 0.15) : 1.0);
})";

bool Viewer::init(std::string& error)
{
    const auto compile = [&](GLenum kind, const char* text)
    {
        const GLuint s = gl::CreateShader(kind);
        gl::ShaderSource(s, 1, &text, nullptr);
        gl::CompileShader(s);
        GLint ok = 0;
        gl::GetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok)
        {
            char log[1024] = "";
            gl::GetShaderInfoLog(s, sizeof log, nullptr, log);
            error = log;
        }
        return s;
    };
    program = gl::CreateProgram();
    gl::AttachShader(program, compile(GL_VERTEX_SHADER, VS));
    gl::AttachShader(program, compile(GL_FRAGMENT_SHADER, FS));
    if (!error.empty())
        return false;
    gl::LinkProgram(program);
    u_vp = gl::GetUniformLocation(program, "vp");
    u_world = gl::GetUniformLocation(program, "world");
    u_mode = gl::GetUniformLocation(program, "mode");
    u_color = gl::GetUniformLocation(program, "color");
    u_texture = gl::GetUniformLocation(program, "s");
    u_cutout = gl::GetUniformLocation(program, "cutout");
    u_lights = gl::GetUniformLocation(program, "lights");
    u_at = gl::GetUniformLocation(program, "at");
    u_light = gl::GetUniformLocation(program, "light");
    u_ambient = gl::GetUniformLocation(program, "ambient");
    gl::GenVertexArrays(1, &line_vao);
    gl::GenBuffers(1, &line_vbo);
    gl::BindVertexArray(line_vao);
    gl::BindBuffer(GL_ARRAY_BUFFER, line_vbo);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
    gl::BindVertexArray(0);
    return true;
}

void Viewer::upload(Mesh& mesh, std::shared_ptr<const Model> m)
{
    if (mesh.vao)
    {
        gl::DeleteVertexArrays(1, &mesh.vao);
        gl::DeleteBuffers(1, &mesh.vbo);
        gl::DeleteBuffers(1, &mesh.ibo);
        mesh.vao = mesh.vbo = mesh.ibo = 0;
    }
    mesh.model = std::move(m);
    if (mesh.model)
    {
        gl::GenVertexArrays(1, &mesh.vao);
        gl::GenBuffers(1, &mesh.vbo);
        gl::GenBuffers(1, &mesh.ibo);
        gl::BindVertexArray(mesh.vao);
        gl::BindBuffer(GL_ARRAY_BUFFER, mesh.vbo);
        gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(mesh.model->vertices.size() * sizeof(Vertex)), mesh.model->vertices.data(), GL_STATIC_DRAW);
        gl::BindBuffer(GL_ELEMENT_ARRAY_BUFFER, mesh.ibo);
        gl::BufferData(GL_ELEMENT_ARRAY_BUFFER, GLsizeiptr(mesh.model->indices.size() * 4), mesh.model->indices.data(), GL_STATIC_DRAW);
        for (const auto& [slot, count, at] : { std::tuple{ 0u, 3, 0 }, std::tuple{ 1u, 3, 12 }, std::tuple{ 2u, 2, 24 } })
        {
            gl::EnableVertexAttribArray(slot);
            gl::VertexAttribPointer(slot, count, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<const void*>(intptr_t(at)));
        }
        gl::BindVertexArray(0);
    }
    sort(mesh);
}

void Viewer::set_model(std::shared_ptr<const Model> m)
{
    if (meshes[1].model)
        upload(meshes[1], nullptr);
    props_marked.clear();
    upload(meshes[0], std::move(m));
}

void Viewer::set_props(std::shared_ptr<const Model> m) { upload(meshes[1], std::move(m)); }

float Viewer::range() const
{
    float r = least_range;
    if (const Model* m = model(); m && m->box.valid())
        for (int i = 0; i < 3; ++i)
            r = std::max(r, m->box.max[i] - m->box.min[i]);
    return r;
}

void Viewer::sort(Mesh& mesh)
{
    mesh.order.clear();
    if (!mesh.model)
        return;
    const Model& k = *mesh.model;
    for (u32 i = 0; i < k.parts.size(); ++i)
        mesh.order.push_back(i);
    std::stable_sort(mesh.order.begin(), mesh.order.end(), [&](u32 a, u32 b)
        {
            const Part &x = k.parts[a], &y = k.parts[b];
            const bool bx = k.materials[x.material].blend, by = k.materials[y.material].blend;
            return bx != by ? by : x.material < y.material; // прозрачное -- последним
        });
}

void Viewer::refresh() { sort(meshes[0]); }
void Viewer::refresh_props() { sort(meshes[1]); }

void Viewer::lines(const std::vector<float>& points, const float* color, const Matrix& vp)
{
    if (points.empty())
        return;
    static const Matrix one;
    gl::BindVertexArray(line_vao);
    gl::BindBuffer(GL_ARRAY_BUFFER, line_vbo);
    gl::BufferData(GL_ARRAY_BUFFER, GLsizeiptr(points.size() * 4), points.data(), GL_STREAM_DRAW);
    gl::UniformMatrix4fv(u_vp, 1, GL_FALSE, vp.m);
    gl::UniformMatrix4fv(u_world, 1, GL_FALSE, one.m);
    gl::Uniform1i(u_mode, 4);
    gl::Uniform4f(u_color, color[0], color[1], color[2], color[3]);
    glDrawArrays(GL_LINES, 0, GLsizei(points.size() / 3));
}

GLuint Viewer::render(int slot, int w, int h, const Camera& camera, const ViewOptions& options, TextureSource& textures)
{
    Target& t = targets[slot];
    w = std::max(w, 8);
    h = std::max(h, 8);
    if (t.w != w || t.h != h)
    {
        if (!t.fbo)
        {
            gl::GenFramebuffers(1, &t.fbo);
            glGenTextures(1, &t.color);
            gl::GenRenderbuffers(1, &t.depth);
        }
        t.w = w;
        t.h = h;
        glBindTexture(GL_TEXTURE_2D, t.color);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        gl::BindRenderbuffer(GL_RENDERBUFFER, t.depth);
        gl::RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        gl::BindFramebuffer(GL_FRAMEBUFFER, t.fbo);
        gl::FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t.color, 0);
        gl::FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t.depth);
    }
    gl::BindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearColor(0.11f, 0.12f, 0.13f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDisable(GL_BLEND);

    const Matrix vp = camera.view_projection(float(w) / float(h), range());
    gl::UseProgram(program);
    gl::Uniform1i(u_texture, 0);
    gl::ActiveTexture(GL_TEXTURE0);

    if (options.grid)
    {
        const int a = camera.axis == Axis::side ? 2 : 0, b = camera.axis == Axis::front || camera.axis == Axis::side ? 1 : 2;
        const float view = camera.axis == Axis::free ? (camera.orbit ? camera.distance : 50.f) : camera.scale;
        const float step = std::pow(10.f, std::floor(std::log10(std::max(view, 0.01f))));
        const float ca = std::floor(camera.target[a] / step) * step, cb = std::floor(camera.target[b] / step) * step;
        std::vector<float> grid, main;
        for (int i = -20; i <= 20; ++i)
            for (int side = 0; side < 2; ++side)
            {
                const int x = side ? b : a, y = side ? a : b;
                const float at = (side ? cb : ca) + float(i) * step, mid = side ? ca : cb;
                float p[6]{};
                p[x] = p[3 + x] = at;
                p[y] = mid - 20 * step;
                p[3 + y] = mid + 20 * step;
                auto& to = std::fabs(at) < step * 0.01f ? main : grid;
                to.insert(to.end(), p, p + 6);
            }
        const float dim[4] = { 0.22f, 0.24f, 0.26f, 1 }, bright[4] = { 0.42f, 0.45f, 0.48f, 1 };
        lines(grid, dim, vp);
        lines(main, bright, vp);
    }

    drawn_parts = drawn_triangles = 0;
    for (const Mesh& mesh : meshes)
    {
        if (!mesh.vao)
            continue;
        const Model& k = *mesh.model;
        const std::vector<char>& picked = &mesh == meshes ? marked : props_marked;
        gl::BindVertexArray(mesh.vao);
        gl::UniformMatrix4fv(u_vp, 1, GL_FALSE, vp.m);
        static const Matrix one;
        if (options.backfaces)
            glDisable(GL_CULL_FACE);
        else
        {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
            glFrontFace(GL_CW); // порядок вершин в игре -- по часовой
        }
        const int mode = options.wire ? 1 : int(options.shade), count = int(std::min<size_t>(lights.size(), 8));
        gl::Uniform1i(u_lights, lit ? count : -1);
        float at[8][4], light[8][3];
        for (int i = 0; i < count; ++i)
        {
            std::memcpy(at[i], lights[size_t(i)].at, 12);
            at[i][3] = lights[size_t(i)].range;
            std::memcpy(light[i], lights[size_t(i)].color, 12);
        }
        if (count)
        {
            gl::Uniform4fv(u_at, count, at[0]);
            gl::Uniform3fv(u_light, count, light[0]);
        }
        gl::Uniform3fv(u_ambient, 1, ambient);
        glPolygonMode(GL_FRONT_AND_BACK, options.wire ? GL_LINE : GL_FILL);
        gl::Uniform1i(u_mode, mode);
        u32 material = ~0u;
        char mark = 0;
        int matrix = -2;
        for (const u32 id : mesh.order)
        {
            const Part& p = k.parts[id];
            // Ящик целиком за одной из плоскостей обзора -- не рисуем.
            bool outside = false;
            float clip[8][4];
            for (int c = 0; c < 8; ++c)
            {
                const float v[3] = { c & 1 ? p.box.max[0] : p.box.min[0], c & 2 ? p.box.max[1] : p.box.min[1], c & 4 ? p.box.max[2] : p.box.min[2] };
                for (int j = 0; j < 4; ++j)
                    clip[c][j] = v[0] * vp.m[j] + v[1] * vp.m[4 + j] + v[2] * vp.m[8 + j] + vp.m[12 + j];
            }
            for (int plane = 0; plane < 6 && !outside; ++plane)
            {
                outside = true;
                for (int c = 0; c < 8 && outside; ++c)
                    outside = (plane & 1 ? -clip[c][plane / 2] : clip[c][plane / 2]) > clip[c][3];
            }
            if (outside)
                continue;
            const char own = id < picked.size() ? picked[id] : 0;
            if (p.material != material || own != mark)
            {
                material = p.material;
                mark = own;
                const Material& m = k.materials[material];
                const bool dim = options.only_material >= 0 && options.only_material != int(material);
                if (mark)
                    gl::Uniform4f(u_color, 1.25f, 1.1f, 0.8f, 1);
                else
                    gl::Uniform4f(u_color, dim ? 0.3f : 1, dim ? 0.3f : 1, dim ? 0.34f : 1, 1);
                gl::Uniform1i(u_cutout, m.blend ? 2 : m.cutout ? 1 : 0);
                if (m.blend && !options.wire && options.shade == Shade::texture)
                {
                    glEnable(GL_BLEND);
                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    glDepthMask(GL_FALSE);
                }
                else
                {
                    glDisable(GL_BLEND);
                    glDepthMask(GL_TRUE);
                }
                if (mode == 0)
                    glBindTexture(GL_TEXTURE_2D, textures.texture(m.texture));
            }
            if (p.matrix != matrix)
            {
                matrix = p.matrix;
                gl::UniformMatrix4fv(u_world, 1, GL_FALSE, matrix >= 0 ? k.matrices[size_t(matrix)].data() : one.m);
            }
            gl::DrawElementsBaseVertex(GL_TRIANGLES, GLsizei(p.count), GL_UNSIGNED_INT, reinterpret_cast<const void*>(size_t(p.first) * 4), GLint(p.base));
            ++drawn_parts;
            drawn_triangles += p.count / 3;
        }
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);

        if (options.bones && !k.bones.empty())
        {
            std::vector<float> points;
            for (const Bone& b : k.bones)
                if (b.up >= 0 && b.placed)
                {
                    const float* q = k.bones[size_t(b.up)].position;
                    points.insert(points.end(), q, q + 3);
                    points.insert(points.end(), b.position, b.position + 3);
                }
            glDisable(GL_DEPTH_TEST);
            const float yellow[4] = { 1, 0.8f, 0.2f, 1 };
            lines(points, yellow, vp);
            glEnable(GL_DEPTH_TEST);
        }
    }
    gl::BindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    return t.color;
}

GLuint Viewer::snapshot(int slot)
{
    const Target& t = targets[slot];
    GLuint copy = 0;
    glGenTextures(1, &copy);
    gl::BindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glBindTexture(GL_TEXTURE_2D, copy);
    glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 0, 0, t.w, t.h, 0);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    gl::BindFramebuffer(GL_FRAMEBUFFER, 0);
    return copy;
}
} // namespace xrsdk
