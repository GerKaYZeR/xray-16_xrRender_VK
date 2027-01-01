#include "testground.h"
#include "import.h"
#include "scene.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace xrsdk
{
namespace
{
constexpr int N = 512;
constexpr float PI2 = 6.2831853f;

struct Random // одинаковый полигон на любой машине
{
    u32 s = 7;
    float operator()() { s ^= s << 13, s ^= s >> 17, s ^= s << 5; return float(s >> 8) / 16777216.f; }
    float in(float a, float b) { return a + (b - a) * (*this)(); }
};

using Field = std::vector<float>;
float& at(Field& f, int x, int y) { return f[size_t((y & (N - 1)) * N + (x & (N - 1)))]; }

Field noise(Random& r, int base, int octaves) // повторяется без шва
{
    Field out(N * N);
    float amp = 1, total = 0;
    for (int o = 0, k = base; o < octaves; ++o, k *= 2, amp *= 0.5f)
    {
        std::vector<float> g(size_t(k * k));
        for (float& v : g)
            v = r();
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
            {
                float u = float(x) * k / N, v = float(y) * k / N;
                const int i = int(u), j = int(v);
                u -= i, v -= j, u = u * u * (3 - 2 * u), v = v * v * (3 - 2 * v);
                const auto n = [&](int a, int b) { return g[size_t((b % k) * k + a % k)]; };
                out[size_t(y * N + x)] += amp * ((n(i, j) * (1 - u) + n(i + 1, j) * u) * (1 - v) + (n(i, j + 1) * (1 - u) + n(i + 1, j + 1) * u) * v);
            }
        total += amp;
    }
    for (float& v : out)
        v /= total;
    return out;
}

u8 tone(float v) { return u8(std::clamp(v, 0.f, 255.f) + 0.5f); }

struct Picture
{
    bytes rgba = bytes(N * N * 4);
    void set(int x, int y, float r, float g, float b, float a = 255)
    {
        if (x < 0 || y < 0 || x >= N || y >= N)
            return;
        u8* p = &rgba[size_t((y * N + x) * 4)];
        p[0] = tone(r), p[1] = tone(g), p[2] = tone(b), p[3] = tone(a);
    }
};

// Без сжатия и с уровнями: рельеф и вырез видно как есть.
bytes dds(bytes level)
{
    bytes out{ 'D', 'D', 'S', ' ' };
    u32 h[31]{};
    h[0] = 124, h[1] = 0x2100F, h[2] = h[3] = N, h[4] = N * 4, h[6] = 10;
    h[18] = 32, h[19] = 0x41, h[21] = 32, h[22] = 0xFF0000, h[23] = 0xFF00, h[24] = 0xFF, h[25] = 0xFF000000, h[26] = 0x401008;
    const u8* raw = reinterpret_cast<const u8*>(h);
    out.insert(out.end(), raw, raw + sizeof h);
    for (int side = N;; side /= 2)
    {
        for (size_t i = 0; i < level.size(); i += 4)
            for (int c : { 2, 1, 0, 3 })
                out.push_back(level[i + size_t(c)]);
        if (side == 1)
            return out;
        bytes half(size_t(side * side));
        for (int y = 0; y < side / 2; ++y)
            for (int x = 0; x < side / 2; ++x)
                for (int c = 0; c < 4; ++c)
                {
                    const auto p = [&](int a, int b) { return int(level[size_t(((y * 2 + b) * side + x * 2 + a) * 4 + c)]); };
                    half[size_t((y * side / 2 + x) * 4 + c)] = u8((p(0, 0) + p(1, 0) + p(0, 1) + p(1, 1) + 2) / 4);
                }
        level = std::move(half);
    }
}

// Листок бумаги с вырезом, с двух сторон.
void card(Model& m, const float* c, float angle, float tilt, float w, float h)
{
    const float u[3]{ std::cos(angle), 0, std::sin(angle) }, up[3]{ -std::sin(angle) * std::sin(tilt), std::cos(tilt), std::cos(angle) * std::sin(tilt) };
    const u32 k = u32(m.vertices.size());
    for (const auto& q : { std::pair{ -0.5f, 0.f }, { 0.5f, 0.f }, { 0.5f, 1.f }, { -0.5f, 1.f } })
    {
        Vertex v{ {}, { 0, 1, 0 }, { q.first + 0.5f, 1 - q.second } };
        for (int i = 0; i < 3; ++i)
            v.p[i] = c[i] + u[i] * q.first * w + up[i] * q.second * h;
        m.vertices.push_back(v);
    }
    for (u32 i : { 0, 1, 2, 0, 2, 3, 0, 2, 1, 0, 3, 2 })
        m.indices.push_back(k + i);
}

void finish(Model& m, u32 material, u32 first)
{
    Part p;
    p.material = material, p.first = first, p.count = u32(m.indices.size()) - first;
    m.parts.push_back(p);
}

// Грани -- той же стороной наружу, что у заготовок.
void face_outward(Model& m, u32 first)
{
    const auto side = [](const Model& q, u32 i)
    {
        const Vertex &a = q.vertices[q.indices[i]], &b = q.vertices[q.indices[i + 1]], &c = q.vertices[q.indices[i + 2]];
        float e[3], f[3];
        for (int k = 0; k < 3; ++k)
            e[k] = b.p[k] - a.p[k], f[k] = c.p[k] - a.p[k];
        return (e[1] * f[2] - e[2] * f[1]) * a.n[0] + (e[2] * f[0] - e[0] * f[2]) * a.n[1] + (e[0] * f[1] - e[1] * f[0]) * a.n[2] > 0;
    };
    const bool right = side(primitive("box", 1), 0);
    for (u32 i = first; i + 2 < m.indices.size(); i += 3)
        if (side(m, i) != right)
            std::swap(m.indices[i + 1], m.indices[i + 2]);
}

Model tree(Random& r)
{
    Model m;
    m.materials = { { "default", "poligon\\kora", false, false }, { "sdk\\tree_leaves", "poligon\\listva", true, false } };
    constexpr u32 SIDES = 10, RINGS = 7;
    for (u32 j = 0; j < RINGS; ++j)
        for (u32 s = 0; s <= SIDES; ++s)
        {
            const float q = float(j) / (RINGS - 1), a = float(s) / SIDES * PI2, rad = 0.2f - 0.13f * q;
            m.vertices.push_back({ { std::cos(a) * rad + 0.15f * std::sin(q * 3), 4.2f * q, std::sin(a) * rad }, { std::cos(a), 0, std::sin(a) }, { float(s) / SIDES * 2, q * 4 } });
        }
    for (u32 j = 0; j + 1 < RINGS; ++j)
        for (u32 s = 0; s < SIDES; ++s)
        {
            const u32 a = j * (SIDES + 1) + s;
            for (u32 i : { a, a + SIDES + 1, a + 1, a + 1, a + SIDES + 1, a + SIDES + 2 })
                m.indices.push_back(i);
        }
    face_outward(m, 0);
    finish(m, 0, 0);
    const u32 first = u32(m.indices.size());
    for (int i = 0; i < 80; ++i)
    {
        const float h = r(), a = r() * PI2, d = 1.9f * std::sqrt(r()) * (1 - 0.55f * std::fabs(h - 0.35f));
        const float c[3]{ std::cos(a) * d, 2.1f + 3 * h, std::sin(a) * d };
        card(m, c, r() * PI2, r.in(-0.6f, 0.6f), 1.6f, 1.4f);
    }
    for (size_t i = RINGS * (SIDES + 1); i < m.vertices.size(); ++i) // свет обтекает крону как шар
    {
        Vertex& v = m.vertices[i];
        const float d[3]{ v.p[0], v.p[1] - 2.6f, v.p[2] }, l = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) + 1e-4f;
        for (int k = 0; k < 3; ++k)
            v.n[k] = d[k] / l;
    }
    finish(m, 1, first);
    return m;
}

Model reeds(Random& r)
{
    Model m;
    m.materials = { { "sdk\\tree_reed", "poligon\\kamysh", true, false } };
    for (int i = 0; i < 16; ++i)
    {
        const float c[3]{ r.in(-1.2f, 1.2f), 0, r.in(-0.7f, 0.7f) };
        card(m, c, r() * PI2, r.in(-0.08f, 0.08f), 1.3f, 1.7f);
    }
    finish(m, 0, 0);
    return m;
}

// Манекен в рост человека: по нему видно отражение и тень того, что движется.
Model dummy()
{
    Model m;
    m.materials = { { "models\\model", "poligon\\kirpich", false, false }, { "models\\model", "poligon\\metall", false, false } };
    struct Piece { const char* form; u32 material; float p[3], size[3]; };
    const Piece pieces[]{ { "box", 0, { 0, 1.15f, 0 }, { 0.46f, 0.6f, 0.26f } }, { "sphere", 1, { 0, 1.63f, 0 }, { 0.26f, 0.3f, 0.26f } }, { "box", 1, { -0.3f, 1.12f, 0.05f }, { 0.12f, 0.62f, 0.14f } },
        { "box", 1, { 0.3f, 1.12f, 0.05f }, { 0.12f, 0.62f, 0.14f } }, { "box", 1, { -0.12f, 0.43f, 0.1f }, { 0.16f, 0.86f, 0.18f } }, { "box", 1, { 0.12f, 0.43f, -0.1f }, { 0.16f, 0.86f, 0.18f } } };
    for (const Piece& q : pieces)
    {
        const Model part = primitive(q.form, 1);
        const u32 base = u32(m.vertices.size()), first = u32(m.indices.size());
        for (Vertex v : part.vertices)
        {
            float l = 0;
            for (int i = 0; i < 3; ++i)
                v.p[i] = v.p[i] * q.size[i] + q.p[i], v.n[i] /= q.size[i], l += v.n[i] * v.n[i];
            for (float& n : v.n)
                n /= std::sqrt(l);
            m.vertices.push_back(v);
        }
        for (u32 i : part.indices)
            m.indices.push_back(base + i);
        finish(m, q.material, first);
    }
    return m;
}

void paint_leaves(Picture& p, Random& r)
{
    for (size_t i = 0; i < p.rgba.size(); i += 4)
        p.rgba[i] = 60, p.rgba[i + 1] = 86, p.rgba[i + 2] = 30;
    for (int n = 0; n < 260; ++n)
    {
        const float cx = r.in(34, N - 34), cy = r.in(34, N - 34), a = r() * PI2, l = r.in(16, 30), w = r.in(7, 12), s = r.in(0.6f, 1.3f);
        for (int y = int(cy) - 32; y <= int(cy) + 32; ++y)
            for (int x = int(cx) - 32; x <= int(cx) + 32; ++x)
            {
                const float dx = x - cx, dy = y - cy, u = dx * std::cos(a) + dy * std::sin(a), v = dy * std::cos(a) - dx * std::sin(a);
                if (u * u / (l * l) + v * v / (w * w) < 1)
                    std::fabs(v) < 1 ? p.set(x, y, 104 * s, 130 * s, 60 * s) : p.set(x, y, 70 * s, 104 * s, 34 * s);
            }
    }
}

void paint_reeds(Picture& p, Random& r)
{
    for (size_t i = 0; i < p.rgba.size(); i += 4)
        p.rgba[i] = 110, p.rgba[i + 1] = 112, p.rgba[i + 2] = 60;
    for (int n = 0; n < 46; ++n)
    {
        const float x0 = r.in(50, N - 50), top = r.in(10, 260), bend = r.in(-44, 44), s = r.in(0.6f, 1.2f);
        const bool head = r() < 0.35f;
        for (int y = int(top); y < N; ++y)
        {
            const float t = (N - 1 - y) / (N - 1 - top), c = x0 + bend * t * t;
            const bool brown = head && y > top + 8 && y < top + 68;
            const float w = brown ? 6.f : 1 + 5 * (1 - t);
            for (int x = int(c - w); x <= int(c + w); ++x)
                brown ? p.set(x, y, 86 * s, 52 * s, 26 * s) : p.set(x, y, 118 * s, 122 * s, 62 * s);
        }
    }
}
} // namespace

bool write_testground(const fs::path& gamedata, std::string& error)
{
    Random r;
    std::string names;
    const auto picture = [&](const std::string& name, const bytes& rgba) { return write_file(gamedata / "textures/poligon" / (name + ".dds"), dds(rgba), error); };
    // color(x, y, высота, rgb, блеск): высота 0..1. Рельеф -- как его хранит игра: блеск, z, y, x; высота -- в альфе второй карты.
    const auto material = [&](const std::string& name, float depth, float kind, const std::function<void(int, int, float&, float*, float&)>& color)
    {
        Picture base, bump, height;
        Field h(N * N), gloss(N * N);
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
            {
                float c[3]{};
                color(x, y, at(h, x, y), c, at(gloss, x, y));
                base.set(x, y, c[0], c[1], c[2]);
            }
        for (int y = 0; y < N; ++y)
            for (int x = 0; x < N; ++x)
            {
                const float dx = (at(h, x + 1, y) - at(h, x - 1, y)) * depth, dy = (at(h, x, y + 1) - at(h, x, y - 1)) * depth, l = std::sqrt(dx * dx + dy * dy + 1);
                const auto pack = [&](float v) { return (v / l * 0.5f + 0.5f) * 255; };
                bump.set(x, y, at(gloss, x, y) * 255, pack(1), pack(-dy), pack(-dx));
                height.set(x, y, 128, 128, 128, at(h, x, y) * 255);
            }
        names += "poligon\\" + name + " = bump_mode[use:poligon\\" + name + "_bump], material[" + format("%g", double(kind)) + "]\n";
        return picture(name, base.rgba) && picture(name + "_bump", bump.rgba) && picture(name + "_bump#", height.rgba);
    };

    Field big = noise(r, 4, 5), small = noise(r, 8, 6);
    float brick[8][4];
    for (auto& row : brick)
        for (float& v : row)
            v = r();
    const auto seam = [](int v, int step) { return float(std::min(v % step, step - v % step)); };
    bool ok = material("kirpich", 6, 0.25f, [&](int x, int y, float& h, float* c, float& gloss)
    {
        const int row = y / 64, sx = (x + (row & 1) * 64) % N;
        const float n = at(small, x, y), t = brick[row][sx / 128], face = std::clamp((std::min(seam(sx, 128), seam(y, 64)) - 4) / 7, 0.f, 1.f);
        h = face * (0.75f + 0.25f * n), gloss = 0.18f + 0.1f * n;
        const float red[3]{ 120 + 50 * t + 40 * n, 58 + 26 * t + 28 * n, 44 + 18 * t + 22 * n }, mortar = 128 + 40 * n;
        for (int i = 0; i < 3; ++i)
            c[i] = face > 0.4f ? red[i] : mortar * (1 - 0.04f * i);
    });
    ok = ok && material("beton", 2.5f, 0.3f, [&](int x, int y, float& h, float* c, float& gloss)
    {
        const float n = at(small, x, y), b = at(big, x, y);
        const bool crack = std::fabs(b - 0.5f) < 0.006f;
        h = crack ? 0.25f : 0.7f + 0.3f * n, gloss = 0.15f + 0.15f * b;
        for (int i = 0; i < 3; ++i)
            c[i] = (118 + 56 * b + 20 * n) * (1 - 0.02f * i) * (crack ? 0.5f : 1);
    });
    ok = ok && material("metall", 5, 0.6f, [&](int x, int y, float& h, float* c, float& gloss)
    {
        const float n = at(small, x, y), rust = std::clamp((at(big, x, y) - 0.52f) * 6, 0.f, 1.f), edge = std::min(seam(x, 256), seam(y, 256));
        const float rivet = std::hypot(float(x % 64 - 32), seam(y, 256) - 16);
        h = (edge < 3 ? 0.2f : 0.6f) + (rivet < 6 ? 0.35f : 0.f) - 0.1f * rust * n, gloss = 0.75f - 0.6f * rust;
        const float brown[3]{ 110 + 40 * n, 62 + 20 * n, 34 + 10 * n };
        for (int i = 0; i < 3; ++i)
            c[i] = (120 + 30 * n) * (1 - rust) + brown[i] * rust;
    });
    ok = ok && material("zemlya", 4, 0.1f, [&](int x, int y, float& h, float* c, float& gloss)
    {
        const float n = at(small, x, y);
        h = 0.4f + 0.6f * n * at(big, x, y), gloss = 0.1f + 0.1f * n;
        c[0] = 92 + 60 * n, c[1] = 76 + 48 * n, c[2] = 54 + 34 * n;
    });
    ok = ok && material("kora", 4, 0.1f, [&](int x, int y, float& h, float* c, float& gloss)
    {
        const float n = at(small, x, y), groove = std::fabs(std::sin((x + 40 * at(big, x, y)) * PI2 / 32));
        h = 0.3f + 0.5f * groove + 0.2f * n, gloss = 0.05f;
        c[0] = (60 + 50 * n) * (0.5f + 0.5f * groove), c[1] = c[0] * 0.8f, c[2] = c[0] * 0.6f;
    });
    Picture leaves, reed;
    paint_leaves(leaves, r);
    paint_reeds(reed, r);
    if (!ok || !picture("listva", leaves.rgba) || !picture("kamysh", reed.rgba))
        return false;

    const fs::path list = gamedata / "textures/textures.ltx";
    bytes old;
    std::error_code ec;
    if (fs::exists(list, ec) && !read_file(list, old))
    {
        error = "не читается textures/textures.ltx";
        return false;
    }
    std::string text(old.begin(), old.end());
    if (text.find("poligon\\") == std::string::npos)
    {
        const size_t section = text.find("[specification]");
        if (section == std::string::npos)
            text += (text.empty() ? "" : "\n") + std::string("[specification]\n") + names;
        else
            text.insert(std::min(text.find('\n', section), text.size() - 1) + 1, names);
        if (!write_file(list, text.data(), text.size(), error))
            return false;
    }
    ImportOptions still;
    still.physics = false;
    if (!save_ogf(gamedata / "meshes/poligon/derevo.ogf", tree(r), still, error) || !save_ogf(gamedata / "meshes/poligon/kamysh.ogf", reeds(r), still, error) || !save_ogf(gamedata / "meshes/poligon/maneken.ogf", dummy(), {}, error))
        return false;

    struct V { float x, y, z; };
    Scene s;
    s.wet = true;
    s.ambient[0] = 0.2f, s.ambient[1] = 0.22f, s.ambient[2] = 0.26f;
    const auto put = [&](NodeKind kind, const std::string& name, V p, V rot = {}) -> Node&
    {
        Node& n = s.add(kind, name);
        n.position[0] = p.x, n.position[1] = p.y, n.position[2] = p.z;
        n.rotation[0] = rot.x, n.rotation[1] = rot.y, n.rotation[2] = rot.z;
        return n;
    };
    const auto shape = [&](const std::string& name, const char* form, V p, V size, const std::string& texture, float tile = 0.5f, V rot = {})
    {
        Node& n = put(NodeKind::model, name, p, rot);
        n.scale[0] = size.x, n.scale[1] = size.y, n.scale[2] = size.z;
        n.model = std::string("primitive:") + form, n.texture = "poligon\\" + texture, n.tile = tile;
    };
    const auto lamp = [&](const std::string& name, V p, V c, float power, float range)
    {
        Node& n = put(NodeKind::light, name, p);
        n.color[0] = c.x, n.color[1] = c.y, n.color[2] = c.z, n.power = power, n.range = range;
    };
    shape("Земля", "box", { 0, -0.5f, 0 }, { 60, 1, 60 }, "zemlya", 20);
    shape("Площадка", "box", { 0, -0.45f, 2 }, { 22, 1, 22 }, "beton", 7);
    const std::pair<const char*, const char*> kinds[]{ { "kirpich", "Кирпич" }, { "beton", "Бетон" }, { "metall", "Металл" } };
    const V light[]{ { 1, 0.72f, 0.4f }, { 0.5f, 0.75f, 1 }, { 0.6f, 1, 0.6f } };
    for (int i = 0; i < 3; ++i)
    {
        const float x = -7.f + 7 * i;
        const std::string t = kinds[i].first, name = kinds[i].second;
        shape(name + ": стена", "box", { x, 1.55f, 9 }, { 5, 3, 0.4f }, t, 2);
        shape(name + ": куб", "box", { x - 1.4f, 0.55f, 6.2f }, { 1, 1, 1 }, t, 1, { 30, 0, 0 });
        shape(name + ": шар", "sphere", { x, 0.6f, 6.2f }, { 1.1f, 1.1f, 1.1f }, t, 1);
        shape(name + ": столб", "cylinder", { x + 1.4f, 0.8f, 6.2f }, { 0.7f, 1.5f, 0.7f }, t, 1);
        lamp(name + ": лампа", { x, 2.6f, 7.4f }, light[i], 0.5f, 6);
    }
    shape("Навес: крыша", "box", { -9, 3.05f, -3 }, { 5, 0.2f, 6 }, "beton", 2);
    for (float x : { -11.3f, -6.7f })
        for (float z : { -5.8f, -3.f, -0.2f })
            shape("Навес: опора", "box", { x, 1.5f, z }, { 0.3f, 3, 0.3f }, "metall");
    lamp("Навес: лампа", { -9, 2.5f, -3 }, { 1, 0.45f, 0.3f }, 0.6f, 7);
    for (int i = 0; i < 7; ++i)
        shape("Решётка под лучи", "box", { 6 + i * 0.7f, 2, -1 }, { 0.25f, 4, 0.25f }, "metall");
    shape("Наклонная плита", "box", { 9, 0.9f, 3 }, { 3, 0.2f, 4 }, "kirpich", 1.5f, { 0, -25, 0 });
    put(NodeKind::model, "Дерево у лужи", { 4, 0.05f, 2.5f }).model = "meshes\\poligon\\derevo.ogf";
    put(NodeKind::model, "Дерево у стены", { -11, 0, 6 }, { 70, 0, 0 }).model = "meshes\\poligon\\derevo.ogf";
    for (const V& p : { V{ 1.2f, 0.05f, 4.3f }, { 2.6f, 0.05f, 4.9f }, { -1.2f, 0.05f, 4.8f }, { 6.2f, 0.05f, 4.4f } })
        put(NodeKind::model, "Камыш", p, { p.x * 50, 0, 0 }).model = "meshes\\poligon\\kamysh.ogf";
    Node& walker = put(NodeKind::model, "Манекен ходит", { -2.2f, 0.05f, -0.6f });
    walker.model = "meshes\\poligon\\maneken.ogf", walker.spin = 35, walker.orbit = 1.6f;
    Node& sun = put(NodeKind::sun, "Солнце", { 0, 12, 0 }, { 215, 35, 0 });
    sun.color[0] = 1, sun.color[1] = 0.92f, sun.color[2] = 0.8f, sun.power = 0.55f;
    put(NodeKind::camera, "Камера", { 0, 1.9f, -7 }, { 0, 4, 0 }).fov = 67;
    return s.save(gamedata / "scenes/poligon.xrscene", error);
}
} // namespace xrsdk
