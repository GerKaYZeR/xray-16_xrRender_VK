#include "level_build.h"
#include "builtin.h"
#include "image.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <climits>
#include <cmath>
#include <map>
#include <thread>
#include <unordered_map>

namespace xrsdk
{
namespace
{
constexpr float EDGE = 2.f;            // грань длиннее дробится: свет неба живёт в вершинах
constexpr size_t MAX_TRIANGLES = 400000;
constexpr float CELL = 16.f;           // куски мира -- по клеткам, чтобы невидимое не рисовалось
constexpr u32 MAX_VERTICES = 65000;    // в куске, номера вершин -- 16 бит

struct V3
{
    float x = 0, y = 0, z = 0;
    V3 operator+(const V3& b) const { return { x + b.x, y + b.y, z + b.z }; }
    V3 operator-(const V3& b) const { return { x - b.x, y - b.y, z - b.z }; }
    V3 operator*(float k) const { return { x * k, y * k, z * k }; }
};
float dot(const V3& a, const V3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
V3 cross(const V3& a, const V3& b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
float length(const V3& a) { return std::sqrt(dot(a, a)); }
V3 normal(const V3& a)
{
    const float l = length(a);
    return l > 1e-12f ? a * (1 / l) : V3{ 0, 1, 0 };
}

struct Corner { V3 p, n; float u = 0, v = 0; };
struct Triangle { Corner c[3]; u32 material = 0; int plant = -1; }; // plant -- чьё это растение: листва качается на ветру

struct Out
{
    bytes data;
    void raw(const void* p, size_t n) { data.insert(data.end(), static_cast<const u8*>(p), static_cast<const u8*>(p) + n); }
    template <typename T> void put(const T& v) { raw(&v, sizeof v); }
    void text(std::string_view s) { raw(s.data(), s.size()); data.push_back(0); }
    void chunk(u32 id, const bytes& body)
    {
        put(id);
        put(u32(body.size()));
        raw(body.data(), body.size());
    }
};

// Дерево коробок для лучей: небо и солнце из каждой вершины.
class Rays
{
public:
    explicit Rays(const std::vector<Triangle>& t) : triangles(t), order(t.size())
    {
        for (u32 i = 0; i < order.size(); ++i)
            order[i] = i;
        nodes.reserve(t.size());
        if (!t.empty())
            build(0, u32(t.size()));
    }
    bool blocked(const V3& from, const V3& way, float range) const
    {
        if (nodes.empty())
            return false;
        const V3 inv = { 1 / (way.x ? way.x : 1e-20f), 1 / (way.y ? way.y : 1e-20f), 1 / (way.z ? way.z : 1e-20f) };
        u32 stack[64], top = 0;
        stack[top++] = 0;
        while (top)
        {
            const Node& n = nodes[stack[--top]];
            const V3 a = { (n.lo.x - from.x) * inv.x, (n.lo.y - from.y) * inv.y, (n.lo.z - from.z) * inv.z };
            const V3 b = { (n.hi.x - from.x) * inv.x, (n.hi.y - from.y) * inv.y, (n.hi.z - from.z) * inv.z };
            const float enter = std::max({ std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), 0.f });
            const float leave = std::min({ std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), range });
            if (enter > leave)
                continue;
            if (n.count)
            {
                for (u32 i = n.first; i < n.first + n.count; ++i)
                    if (hit(triangles[order[i]], from, way, range))
                        return true;
            }
            else if (top + 2 <= 64)
            {
                stack[top++] = n.first;
                stack[top++] = n.right;
            }
        }
        return false;
    }

private:
    struct Node { V3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX }; u32 first = 0, right = 0, count = 0; };
    const std::vector<Triangle>& triangles;
    std::vector<u32> order;
    std::vector<Node> nodes;

    static bool hit(const Triangle& t, const V3& from, const V3& way, float range)
    {
        const V3 a = t.c[1].p - t.c[0].p, b = t.c[2].p - t.c[0].p, p = cross(way, b);
        const float det = dot(a, p);
        if (std::fabs(det) < 1e-12f)
            return false;
        const V3 s = from - t.c[0].p;
        const float u = dot(s, p) / det;
        if (u < 0 || u > 1)
            return false;
        const V3 q = cross(s, a);
        const float v = dot(way, q) / det;
        if (v < 0 || u + v > 1)
            return false;
        const float d = dot(b, q) / det;
        return d > 0 && d < range;
    }
    u32 build(u32 first, u32 count)
    {
        const u32 at = u32(nodes.size());
        nodes.emplace_back();
        Node n;
        V3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX }; // по серединам
        const auto middle = [&](u32 i) { const Triangle& t = triangles[i]; return (t.c[0].p + t.c[1].p + t.c[2].p) * (1 / 3.f); };
        for (u32 i = first; i < first + count; ++i)
        {
            for (const Corner& c : triangles[order[i]].c)
            {
                n.lo = { std::min(n.lo.x, c.p.x), std::min(n.lo.y, c.p.y), std::min(n.lo.z, c.p.z) };
                n.hi = { std::max(n.hi.x, c.p.x), std::max(n.hi.y, c.p.y), std::max(n.hi.z, c.p.z) };
            }
            const V3 m = middle(order[i]);
            lo = { std::min(lo.x, m.x), std::min(lo.y, m.y), std::min(lo.z, m.z) };
            hi = { std::max(hi.x, m.x), std::max(hi.y, m.y), std::max(hi.z, m.z) };
        }
        const V3 size = hi - lo;
        if (count <= 4 || std::max({ size.x, size.y, size.z }) < 1e-6f)
        {
            n.first = first;
            n.count = count;
            nodes[at] = n;
            return at;
        }
        const auto along = [&](u32 i) { const V3 m = middle(i); return size.x >= size.y && size.x >= size.z ? m.x : size.y >= size.z ? m.y : m.z; };
        const u32 half = count / 2;
        std::nth_element(order.begin() + first, order.begin() + first + half, order.begin() + first + count, [&](u32 a, u32 b) { return along(a) < along(b); });
        n.first = build(first, half);
        n.right = build(first + half, count - half);
        nodes[at] = n;
        return at;
    }
};

Corner between(const Corner& a, const Corner& b)
{
    return { (a.p + b.p) * 0.5f, normal(a.n + b.n), (a.u + b.u) * 0.5f, (a.v + b.v) * 0.5f };
}

// Делит самую длинную сторону, пока она длиннее предела. Соседние грани делят общую сторону одинаково -- щелей нет.
void split(const Triangle& whole, std::vector<Triangle>& out, float edge)
{
    std::vector<Triangle> todo{ whole };
    while (!todo.empty())
    {
        const Triangle t = todo.back();
        todo.pop_back();
        float side[3];
        for (int i = 0; i < 3; ++i)
            side[i] = length(t.c[(i + 1) % 3].p - t.c[i].p);
        const int k = side[0] >= side[1] && side[0] >= side[2] ? 0 : side[1] >= side[2] ? 1 : 2;
        if (side[k] <= edge || todo.size() > 64 || out.size() > MAX_TRIANGLES)
        {
            out.push_back(t);
            continue;
        }
        const Corner m = between(t.c[k], t.c[(k + 1) % 3]);
        Triangle a = t, b = t;
        a.c[(k + 1) % 3] = m;
        b.c[k] = m;
        todo.push_back(a);
        todo.push_back(b);
    }
}

u32 color(float r, float g, float b, float a) // в памяти B G R A
{
    const auto byte = [](float v) { return u32(std::clamp(int(std::floor(v)), 0, 255)); };
    return byte(a) << 24 | byte(r) << 16 | byte(g) << 8 | byte(b);
}
u32 packed(const V3& n, float a) { return color((n.x + 1) * 127.5f, (n.y + 1) * 127.5f, (n.z + 1) * 127.5f, a); }

struct LevelVertex // r1v_vert движка
{
    float p[3];
    u32 n, t, b, c;
    s16 uv[2];
    bool operator==(const LevelVertex& o) const { return !std::memcmp(this, &o, sizeof o); }
};
static_assert(sizeof(LevelVertex) == 32);

struct PlantVertex // mu_model_decl движка: четвёрка -- развёртка, податливость ветру, запас
{
    float p[3];
    u32 n, t, b;
    s16 uv[4];
    bool operator==(const PlantVertex& o) const { return !std::memcmp(this, &o, sizeof o); }
};
static_assert(sizeof(PlantVertex) == 32);

std::pair<s16, u8> pack_uv(float v) // s24_tc_base
{
    const float k = v * 1024;
    const int whole = std::clamp(int(std::floor(k)), -32768, 32767);
    return { s16(whole), u8(std::clamp(int(std::floor(255.5f * (k - float(whole)))), 0, 255)) };
}

bytes header(u8 type, u16 shader, const Box& box)
{
    Out h;
    h.put(u8(4));
    h.put(type);
    h.put(shader);
    h.raw(box.min, 12);
    h.raw(box.max, 12);
    float c[3], r = 0;
    for (int i = 0; i < 3; ++i)
    {
        c[i] = (box.min[i] + box.max[i]) * 0.5f;
        r += (box.max[i] - c[i]) * (box.max[i] - c[i]);
    }
    h.raw(c, 12);
    h.put(std::sqrt(r) + 0.001f);
    return h.data;
}

std::string number(float v) { return format("%.5g", double(v)); }
std::string triple(const float* v) { return number(v[0]) + ", " + number(v[1]) + ", " + number(v[2]); }
} // namespace

// Живой предмет в уровень не запекается: его двигает и рисует движок.
static bool moves(const Node& n) { return n.kind == NodeKind::model && (n.spin != 0 || n.orbit != 0) && n.model.rfind("primitive:", 0) != 0; }

bool build_level(const Scene& s, const SceneModel::Load& load, LevelBuild& out, std::string& error, const std::function<void(float)>& progress)
{
    out = {};
    // 1. Все видимые модели -- треугольниками в мире.
    std::map<std::string, std::shared_ptr<Model>> files;
    enum Kind { SOLID, CUTOUT, PLANT };
    std::vector<std::pair<std::string, Kind>> materials;
    std::vector<V3> roots; // где растёт каждое растение: от корня считается высота для ветра
    std::vector<Triangle> rough;
    const auto material_of = [&](const std::string& texture, Kind kind)
    {
        const std::pair<std::string, Kind> key{ texture.empty() ? "sdk\\white" : texture, kind };
        const auto it = std::find(materials.begin(), materials.end(), key);
        if (it != materials.end())
            return u32(it - materials.begin());
        materials.push_back(key);
        return u32(materials.size() - 1);
    };
    for (const Node& n : s.nodes)
    {
        if (n.kind != NodeKind::model || n.model.empty() || !s.shown(n.id) || moves(n))
            continue;
        auto& file = files[n.model + format("|%g", double(n.tile))];
        if (!file)
        {
            file = std::make_shared<Model>();
            std::string why;
            if (n.model.rfind("primitive:", 0) == 0)
                *file = primitive(n.model.substr(10), n.tile);
            else if (!load(n.model, *file, why))
                out.notes.push_back(n.name + ": " + why);
        }
        const Mat world = s.world(n.id);
        Mat back;
        if (!invert(world, back))
            continue;
        // Нормаль -- через обратную транспонированную: масштаб по одной оси её не портит.
        const auto turn = [&](const float* v) { return normal({ back[0] * v[0] + back[1] * v[1] + back[2] * v[2], back[4] * v[0] + back[5] * v[1] + back[6] * v[2], back[8] * v[0] + back[9] * v[1] + back[10] * v[2] }); };
        const bool flipped = dot(cross({ world[0], world[1], world[2] }, { world[4], world[5], world[6] }), { world[8], world[9], world[10] }) < 0;
        for (const Part& p : file->parts)
        {
            if (p.lod_of || p.material >= file->materials.size())
                continue;
            const Material& k = file->materials[p.material];
            if (k.blend)
            {
                out.notes.push_back(n.name + ": прозрачный материал " + k.texture + " пока сплошной");
            }
            const Kind kind = !k.cutout ? SOLID : k.shader.find("tree") != std::string::npos ? PLANT : CUTOUT;
            const u32 material = material_of(n.texture.empty() ? k.texture : n.texture, kind);
            if (kind == PLANT)
                roots.push_back({ world[12], world[13], world[14] });
            const Mat local = p.matrix >= 0 ? multiply(file->matrices[size_t(p.matrix)], world) : world;
            for (u32 i = 0; i + 2 < p.count; i += 3)
            {
                Triangle t;
                t.material = material;
                t.plant = kind == PLANT ? int(roots.size()) - 1 : -1;
                bool valid = true;
                for (int j = 0; j < 3; ++j)
                {
                    const size_t at = size_t(file->indices[p.first + i + u32(flipped ? 2 - j : j)]) + p.base;
                    if (at >= file->vertices.size())
                    {
                        valid = false;
                        break;
                    }
                    const Vertex& v = file->vertices[at];
                    float w[3];
                    transform_point(local, v.p, w);
                    t.c[j] = { { w[0], w[1], w[2] }, turn(v.n), v.uv[0], v.uv[1] };
                }
                if (valid && length(cross(t.c[1].p - t.c[0].p, t.c[2].p - t.c[0].p)) > 1e-8f)
                    rough.push_back(t);
            }
        }
    }
    if (rough.size() < 2)
    {
        error = "в сцене нечего показать: нет ни одной видимой модели";
        return false;
    }

    // 2. Дробление под свет: на большой сцене -- крупнее.
    std::vector<Triangle> fine;
    for (float edge = EDGE;; edge *= 2)
    {
        fine.clear();
        for (const Triangle& t : rough)
            t.plant < 0 ? split(t, fine, edge) : fine.push_back(t);
        if (fine.size() <= MAX_TRIANGLES || edge > 1000)
            break;
    }

    // 3. Вершины: одинаковые -- один раз, свет считается по ним.
    struct Point { V3 p, n; float sky = 1, sun = 1; };
    std::vector<Point> points;
    std::vector<u32> point_of(fine.size() * 3);
    {
        struct Hash { size_t operator()(const std::array<int, 6>& k) const { size_t h = 0; for (int v : k) h = h * 1000003u ^ size_t(u32(v)); return h; } };
        std::unordered_map<std::array<int, 6>, u32, Hash> seen;
        for (size_t i = 0; i < fine.size(); ++i)
            for (int j = 0; j < 3; ++j)
            {
                const Corner& c = fine[i].c[j];
                const std::array<int, 6> key = { int(std::lround(c.p.x * 500)), int(std::lround(c.p.y * 500)), int(std::lround(c.p.z * 500)),
                    int(std::lround(c.n.x * 50)), int(std::lround(c.n.y * 50)), int(std::lround(c.n.z * 50)) };
                const auto [it, fresh] = seen.emplace(key, u32(points.size()));
                if (fresh)
                    points.push_back({ c.p, c.n });
                point_of[i * 3 + size_t(j)] = it->second;
            }
    }

    // Солнце светит вдоль оси Z своего узла.
    const Node* sun = nullptr;
    const Node* camera = nullptr;
    for (const Node& n : s.nodes)
    {
        if (n.kind == NodeKind::sun && !sun && s.shown(n.id))
            sun = &n;
        if (n.kind == NodeKind::camera && !camera)
            camera = &n;
    }
    float way[3] = { 0, -1, 0 };
    if (sun)
    {
        const float forward[3] = { 0, 0, 1 };
        transform_vector(s.world(sun->id), forward, way);
    }
    const V3 light = normal({ way[0], way[1], way[2] });

    {
        std::vector<Triangle> walls; // листва дырявая: её тень рисует движок, а не запекание
        std::copy_if(rough.begin(), rough.end(), std::back_inserter(walls), [](const Triangle& t) { return t.plant < 0; });
        const Rays rays(walls);
        std::vector<V3> sky; // равномерно по полусфере вокруг Y, дальше поворот к нормали не нужен: берутся лучи над гранью
        for (int i = 0; i < 64; ++i)
        {
            const float y = (float(i) + 0.5f) / 64, r = std::sqrt(1 - y * y), a = float(i) * 2.39996323f;
            sky.push_back({ r * std::cos(a), y, r * std::sin(a) });
        }
        std::atomic<size_t> next{ 0 };
        const unsigned workers = std::max(1u, std::thread::hardware_concurrency() > 1 ? std::thread::hardware_concurrency() - 1 : 1);
        const auto work = [&](bool report)
        {
            for (size_t from; (from = next.fetch_add(256)) < points.size();)
            {
                for (size_t i = from; i < std::min(from + 256, points.size()); ++i)
                {
                    Point& q = points[i];
                    const V3 start = q.p + q.n * 0.02f;
                    float open = 0, all = 0;
                    for (const V3& d : sky)
                    {
                        const float k = dot(d, q.n);
                        if (k <= 0.02f)
                            continue;
                        all += k;
                        if (!rays.blocked(start, d, 60))
                            open += k;
                    }
                    q.sky = all > 0 ? open / all : 0.f;
                    q.sun = sun && dot(q.n, light) < 0 && !rays.blocked(start, light * -1, 500) ? 1.f : 0.f;
                }
                if (report && progress)
                    progress(float(std::min(from + 256, points.size())) / float(points.size()));
            }
        };
        std::vector<std::thread> threads;
        for (unsigned i = 1; i < workers; ++i)
            threads.emplace_back(work, false);
        work(true);
        for (std::thread& t : threads)
            t.join();
    }

    // 4. Куски: материал и клетка мира.
    std::map<std::array<int, 4>, std::vector<u32>> cells;
    for (u32 i = 0; i < fine.size(); ++i)
    {
        if (fine[i].plant >= 0)
        {
            cells[{ int(fine[i].material), fine[i].plant, INT_MIN, 0 }].push_back(i);
            continue;
        }
        const V3 m = (fine[i].c[0].p + fine[i].c[1].p + fine[i].c[2].p) * (1 / 3.f);
        cells[{ int(fine[i].material), int(std::floor(m.x / CELL)), int(std::floor(m.y / CELL)), int(std::floor(m.z / CELL)) }].push_back(i);
    }
    Out visuals, vertices, indices, plants;
    u32 plant_total = 0, vertex_total = 0, index_total = 0, piece = 0;
    Box whole;
    for (const auto& [key, list] : cells)
    {
        size_t at = 0;
        while (key[2] == INT_MIN && at < list.size())
        {
            struct Hash { size_t operator()(const PlantVertex& v) const { return crc32(&v, sizeof v); } };
            std::unordered_map<PlantVertex, u16, Hash> seen;
            std::vector<PlantVertex> local;
            std::vector<u16> order;
            Box box;
            const V3 root = roots[size_t(key[1])];
            for (; at < list.size() && local.size() + 3 < MAX_VERTICES; ++at)
                for (int j = 0; j < 3; ++j)
                {
                    const Corner& c = fine[list[at]].c[j];
                    const Point& q = points[point_of[size_t(list[at]) * 3 + size_t(j)]];
                    const V3 from_root = c.p - root, side = normal(cross(c.n, { 0, 0, 1 }));
                    PlantVertex x{};
                    std::memcpy(x.p, &from_root, 12);
                    x.n = packed(c.n, std::max(q.sky, 0.35f) * 255);
                    x.t = packed(side, 0);
                    x.b = packed(cross(c.n, side), 0);
                    const float in[3] = { c.u, c.v, std::clamp(1 - c.v, 0.f, 1.f) }; // низ карточки держится, верх ходит
                    for (int i = 0; i < 3; ++i)
                        x.uv[i] = s16(std::clamp(in[i] * 2048, -32768.f, 32767.f));
                    const auto [it, fresh] = seen.emplace(x, u16(local.size()));
                    if (fresh)
                        local.push_back(x);
                    order.push_back(it->second);
                    box.add(&c.p.x);
                    whole.add(&c.p.x);
                }
            Out body, place, tree;
            body.chunk(1, header(7, u16(key[0] + 1), box));
            for (u32 v : { u32(1), plant_total, u32(local.size()), u32(0), index_total, u32(order.size()) })
                place.put(v);
            body.chunk(21, place.data);
            for (float v : { 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, root.x, root.y, root.z, 1.f })
                tree.put(v);
            for (float v : { 0.f, 0.f, 0.f, 1.1f, 1.1f, 0.f, 0.f, 0.f, 0.f, 0.f }) // запечённый цвет, небо, солнце -- множители и прибавки
                tree.put(v);
            body.chunk(12, tree.data);
            visuals.chunk(piece++, body.data);
            plants.raw(local.data(), local.size() * sizeof(PlantVertex));
            indices.raw(order.data(), order.size() * 2);
            plant_total += u32(local.size());
            index_total += u32(order.size());
        }
        while (at < list.size())
        {
            struct Hash { size_t operator()(const LevelVertex& v) const { return crc32(&v, sizeof v); } };
            std::unordered_map<LevelVertex, u16, Hash> seen;
            std::vector<LevelVertex> local;
            std::vector<u16> order;
            Box box;
            for (; at < list.size() && local.size() + 3 < MAX_VERTICES; ++at)
            {
                const Triangle& t = fine[list[at]];
                // Плитка большой плоскости уходит далеко за предел координат; целая часть на картинку не влияет.
                const float shift_u = std::floor(std::min({ t.c[0].u, t.c[1].u, t.c[2].u })), shift_v = std::floor(std::min({ t.c[0].v, t.c[1].v, t.c[2].v }));
                // Касательные -- по развёртке: от них зависит рельеф.
                const V3 a = t.c[1].p - t.c[0].p, b = t.c[2].p - t.c[0].p;
                const float du1 = t.c[1].u - t.c[0].u, dv1 = t.c[1].v - t.c[0].v, du2 = t.c[2].u - t.c[0].u, dv2 = t.c[2].v - t.c[0].v;
                const float det = du1 * dv2 - du2 * dv1;
                V3 tangent = std::fabs(det) > 1e-12f ? (a * dv2 - b * dv1) * (1 / det) : V3{ 1, 0, 0 };
                V3 second = std::fabs(det) > 1e-12f ? (b * du1 - a * du2) * (1 / det) : V3{ 0, 0, 1 };
                for (int j = 0; j < 3; ++j)
                {
                    const Corner& c = t.c[j];
                    const Point& q = points[point_of[size_t(list[at]) * 3 + size_t(j)]];
                    const auto [u, u_rest] = pack_uv(c.u - shift_u);
                    const auto [v, v_rest] = pack_uv(c.v - shift_v);
                    LevelVertex x{};
                    std::memcpy(x.p, &c.p, 12);
                    x.n = packed(c.n, q.sky * 255);
                    x.t = packed(normal(tangent - c.n * dot(tangent, c.n)), u_rest);
                    x.b = packed(normal(second - c.n * dot(second, c.n)), v_rest);
                    x.c = color(0, 0, 0, q.sun * 255);
                    x.uv[0] = u;
                    x.uv[1] = v;
                    const auto [it, fresh] = seen.emplace(x, u16(local.size()));
                    if (fresh)
                        local.push_back(x);
                    order.push_back(it->second);
                    box.add(x.p);
                    whole.add(x.p);
                }
            }
            Out body;
            body.chunk(1, header(0, u16(key[0] + 1), box));
            Out place;
            place.put(u32(0));
            place.put(vertex_total);
            place.put(u32(local.size()));
            place.put(u32(0));
            place.put(index_total);
            place.put(u32(order.size()));
            body.chunk(21, place.data);
            visuals.chunk(piece++, body.data);
            vertices.raw(local.data(), local.size() * sizeof(LevelVertex));
            indices.raw(order.data(), order.size() * 2);
            vertex_total += u32(local.size());
            index_total += u32(order.size());
        }
    }
    {
        Out body, children;
        body.chunk(1, header(1, 1, whole));
        children.put(piece);
        for (u32 i = 0; i < piece; ++i)
            children.put(i);
        body.chunk(10, children.data);
        visuals.chunk(piece, body.data);
    }

    // 5. Файл level.
    {
        Out level, head, shaders, sectors, sector, root, glow;
        head.put(u16(14));
        head.put(u16(1));
        level.chunk(1, head.data);
        shaders.put(u32(materials.size() + 1));
        shaders.text(""); // нулевой номер занят
        for (const auto& [texture, kind] : materials)
            shaders.text((kind == PLANT ? "sdk\\plant/" : kind == CUTOUT ? "sdk\\level_cut/" : "sdk\\level/") + utf8_to_cp1251(texture));
        level.chunk(2, shaders.data);
        level.chunk(3, visuals.data);
        level.chunk(4, {});
        // Солнце обязательно. Тип, цвет, отблеск, рассеянный, место, направление, дальность, затухание, конус -- Flight движка.
        Out lamp;
        const float tone[4] = { sun ? sun->color[0] * sun->power : 0.f, sun ? sun->color[1] * sun->power : 0.f, sun ? sun->color[2] * sun->power : 0.f, 1 };
        const float none[4]{};
        lamp.put(u32(0));
        lamp.put(u32(3));
        lamp.raw(tone, 16);
        lamp.raw(none, 16);
        lamp.raw(none, 16);
        lamp.raw(none, 12);
        lamp.raw(&light, 12);
        for (float v : { 1000.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f })
            lamp.put(v);
        level.chunk(6, lamp.data);
        // Движок требует хотя бы один блик; этот -- точка глубоко под землёй.
        const float below[4] = { 0, whole.min[1] - 1000, 0, 0.001f };
        glow.raw(below, 16);
        glow.put(u16(1));
        level.chunk(7, glow.data);
        sector.chunk(1, {});
        root.put(piece);
        sector.chunk(2, root.data);
        sectors.chunk(0, sector.data);
        level.chunk(8, sectors.data);
        out.level = std::move(level.data);
    }

    // 6. Вершины и индексы.
    {
        Out geom, vb, ib, swi;
        vb.put(u32(plant_total ? 2 : 1));
        struct Element { u16 stream, offset; u8 type, method, usage, index; };
        const Element layout[] = { { 0, 0, 2, 0, 0, 0 }, { 0, 12, 4, 0, 3, 0 }, { 0, 16, 4, 0, 6, 0 }, { 0, 20, 4, 0, 7, 0 }, { 0, 24, 4, 0, 10, 0 },
            { 0, 28, 6, 0, 5, 0 }, { 0xFF, 0, 17, 0, 0, 0 } };
        vb.raw(layout, sizeof layout);
        vb.put(vertex_total);
        vb.raw(vertices.data.data(), vertices.data.size());
        if (plant_total)
        {
            const Element plant[] = { { 0, 0, 2, 0, 0, 0 }, { 0, 12, 4, 0, 3, 0 }, { 0, 16, 4, 0, 6, 0 }, { 0, 20, 4, 0, 7, 0 }, { 0, 24, 7, 0, 5, 0 }, { 0xFF, 0, 17, 0, 0, 0 } };
            vb.raw(plant, sizeof plant);
            vb.put(plant_total);
            vb.raw(plants.data.data(), plants.data.size());
        }
        geom.chunk(9, vb.data);
        ib.put(u32(1));
        ib.put(index_total);
        ib.raw(indices.data.data(), indices.data.size());
        geom.chunk(10, ib.data);
        swi.put(u32(0));
        geom.chunk(11, swi.data);
        out.geom = std::move(geom.data);
    }

    // 7. Коллизия: исходные грани, без дробления.
    {
        std::erase_if(rough, [](const Triangle& t) { return t.plant >= 0; }); // сквозь листву проходят
        Out form;
        form.put(u32(4));
        form.put(u32(rough.size() * 3));
        form.put(u32(rough.size()));
        float lo[3], hi[3];
        for (int i = 0; i < 3; ++i)
        {
            lo[i] = whole.min[i] - 1;
            hi[i] = whole.max[i] + 1;
        }
        form.raw(lo, 12);
        form.raw(hi, 12);
        for (const Triangle& t : rough)
            for (const Corner& c : t.c)
                form.raw(&c.p, 12);
        for (u32 i = 0; i < rough.size(); ++i)
        {
            const u32 face[4] = { i * 3, i * 3 + 1, i * 3 + 2, 0 };
            form.raw(face, 16);
        }
        out.cform = std::move(form.data);
    }

    // 8. Камера, лампы, погода.
    std::string& ltx = out.ltx;
    ltx = "; Собрано из сцены в SDK: править лучше сцену.\n[scene]\n";
    float eye[3] = { 0, whole.max[1] + 1.7f, 0 }, look[3] = { 0, 0, 1 };
    if (camera)
    {
        const float zero[3] = { 0, 0, 0 }, forward[3] = { 0, 0, 1 };
        const Mat world = s.world(camera->id);
        transform_point(world, zero, eye);
        transform_vector(world, forward, look);
        const V3 d = normal({ look[0], look[1], look[2] });
        look[0] = d.x, look[1] = d.y, look[2] = d.z;
    }
    ltx += "camera_position = " + triple(eye) + "\ncamera_direction = " + triple(look) + "\nfov = " + number(camera ? camera->fov : 67.f) + "\n";
    const float sun_dir[3] = { light.x, light.y, light.z };
    ltx += "sun_direction = " + triple(sun_dir) + "\n";
    u32 lamps = 0;
    std::string list;
    for (const Node& n : s.nodes)
        if (n.kind == NodeKind::light && s.shown(n.id))
        {
            const float zero[3] = { 0, 0, 0 };
            float at[3], c[3];
            transform_point(s.world(n.id), zero, at);
            for (int i = 0; i < 3; ++i)
                c[i] = n.color[i] * n.power;
            list += format("\n[light_%u]\nposition = ", lamps++) + triple(at) + "\ncolor = " + triple(c) + "\nrange = " + number(n.range) + "\n";
        }
    u32 movers = 0;
    for (const Node& n : s.nodes)
        if (moves(n) && s.shown(n.id))
        {
            const Mat w = s.world(n.id);
            const size_t skip = n.model.rfind("meshes", 0) == 0 ? 7 : 0;
            list += format("\n[mover_%u]\nposition = ", movers++) + triple(&w[12]) + "\nvisual = " + utf8_to_cp1251(n.model.substr(skip)) +
                "\nspin = " + number(n.spin) + "\norbit = " + number(n.orbit) + "\n";
        }
    ltx += format("wet = %d\n", int(s.wet));
    ltx += format("lights = %u\nmovers = %u\n", lamps, movers) + list;

    const float power = sun ? sun->power : 0.f;
    float sun_color[3], hemi[3], sky_color[3], fog[3], ambient[3];
    for (int i = 0; i < 3; ++i)
    {
        sun_color[i] = std::min(sun ? sun->color[i] * power : 0.f, 1.5f);
        hemi[i] = s.ambient[i];
        ambient[i] = s.ambient[i] * 0.15f;
        sky_color[i] = std::min(s.ambient[i] * 1.6f, 1.f);
        fog[i] = std::min(s.ambient[i] * 1.5f, 1.f);
    }
    const float altitude = std::asin(std::clamp(light.y, -1.f, 1.f)) * 57.29578f, longitude = std::atan2(-light.x, light.z) * 57.29578f;
    for (const char* time : { "00:00:00", "12:00:00" })
        out.weather += format("[%s]\n", time) + "sky_texture = sdk\\sky\nsky_color = " + triple(sky_color) + "\nsky_rotation = 0\nclouds_texture = sdk\\clouds\nclouds_color = 1, 1, 1, 0, 1\n"
            "far_plane = 500\nfog_color = " + triple(fog) + "\nfog_density = 0.1\nfog_distance = 450\nrain_density = 0\nrain_color = 0.5, 0.5, 0.5\nwind_velocity = 50\nwind_direction = 0\n"
            "hemisphere_color = " + triple(hemi) + ", 1\nsun_color = " + triple(sun_color) + "\nambient_color = " + triple(ambient) +
            "\nsun_dir = " + number(longitude) + ", " + number(altitude) + "\nsun =\nthunderbolt_collection =\n\n";

    out.triangles = fine.size();
    out.vertices = vertex_total + plant_total;
    out.pieces = piece;
    return true;
}

namespace
{
// Запись одного материала, как её читает CBlender_Vertex / CBlender_Vertex_aref.
bytes blender(const char* clsid, const char* name, int kind) // 0 -- стены, 1 -- с вырезом, 2 -- растение, 3 -- модель, 4 -- тень под ней
{
    Out o;
    u64 id = 0;
    for (int i = 0; i < 8; ++i)
        id = id << 8 | u8(clsid[i]);
    o.put(id);
    char title[128]{}, computer[32]{}, text[64]{};
    std::strncpy(title, name, 127);
    o.raw(title, 128);
    o.raw(computer, 32);
    o.put(u32(0));
    o.put(u16(kind == 3 ? 2 : 1)); // версия
    o.put(u16(0)); // выравнивание
    const auto property = [&](u32 type, const char* label) { o.put(type); o.text(label); };
    enum { MARKER = 0, MATRIX = 1, TEXTURE = 3, INTEGER = 4, BOOL_ = 6, TOKEN = 7 };
    property(MARKER, "General");
    property(INTEGER, "Priority");
    for (int v : { 1, 0, 3 })
        o.put(v);
    property(BOOL_, "Strict sorting");
    o.put(0);
    property(MARKER, "Base Texture");
    property(TEXTURE, "Name");
    std::strcpy(text, "$base0");
    o.raw(text, 64);
    property(MATRIX, "Transform");
    std::memset(text, 0, 64);
    std::strcpy(text, "$null");
    o.raw(text, 64);
    if (kind == 4)
        return o.data;
    if (kind == 2)
    {
        for (const char* label : { "Alpha-blend", "Object LOD" })
        {
            property(BOOL_, label);
            o.put(0);
        }
        return o.data;
    }
    if (kind == 1)
    {
        property(INTEGER, "Alpha ref");
        for (int v : { 128, 0, 255 })
            o.put(v);
        property(BOOL_, "Alpha-blend");
        o.put(0);
        return o.data;
    }
    if (kind == 3)
    {
        property(BOOL_, "Use alpha-channel");
        o.put(0);
        property(INTEGER, "Alpha ref");
        for (int v : { 32, 0, 255 })
            o.put(v);
    }
    property(TOKEN, "Tessellation");
    o.put(u32(0));
    o.put(u32(4));
    const char* modes[] = { "NO_TESS", "TESS_PN", "TESS_HM", "TESS_PN+HM" };
    for (u32 i = 0; i < 4; ++i)
    {
        std::memset(text, 0, 64);
        std::strcpy(text, modes[i]);
        o.put(i);
        o.raw(text, 64);
    }
    return o.data;
}

bytes flat_dds(u8 r, u8 g, u8 b, u8 a, bool cube)
{
    Out o;
    constexpr u32 SIDE = 4;
    o.raw("DDS ", 4);
    u32 h[31]{};
    h[0] = 124;
    h[1] = 0x100F;
    h[2] = h[3] = SIDE;
    h[4] = SIDE * 4;
    h[18] = 32;
    h[19] = 0x41;
    h[21] = 32;
    h[22] = 0xFF0000, h[23] = 0xFF00, h[24] = 0xFF, h[25] = 0xFF000000;
    h[26] = cube ? 0x1008 : 0x1000;
    h[27] = cube ? 0xFE00 : 0;
    o.raw(h, sizeof h);
    for (u32 i = 0; i < SIDE * SIDE * (cube ? 6 : 1); ++i)
        for (u8 v : { b, g, r, a })
            o.put(v);
    return o.data;
}
// Служебные картинки движка: затухание света, шум и рябь. paint(u, v, точка) -- rgba от 0 до 1.
bytes drawn_dds(u32 w, u32 h, const std::function<void(float, float, float*)>& paint)
{
    Image i;
    i.w = w, i.h = h, i.alpha = true;
    for (u32 y = 0; y < h; ++y)
        for (u32 x = 0; x < w; ++x)
        {
            float c[4]{ 0, 0, 0, 1 };
            paint((float(x) + 0.5f) / float(w), (float(y) + 0.5f) / float(h), c);
            for (float v : c)
                i.rgba.push_back(u8(std::clamp(v, 0.f, 1.f) * 255 + 0.5f));
        }
    return make_dds(std::move(i));
}

// Всплеск дождевой капли: две скрещённые полоски.
bytes rain_splash()
{
    Out o;
    o.text("sdk\\level");
    o.text("sdk\\white");
    o.put(u32(0));
    o.put(1.f);
    o.put(1.f);
    o.put(u32(8));
    o.put(u32(12));
    for (int k = 0; k < 2; ++k)
        for (int i = 0; i < 4; ++i)
        {
            const float side = i & 1 ? 0.02f : -0.02f, up = i & 2 ? 0.04f : 0.f;
            o.put(k ? 0.f : side);
            o.put(up);
            o.put(k ? side : 0.f);
            o.put(i & 1 ? 1.f : 0.f);
            o.put(i & 2 ? 0.f : 1.f);
        }
    for (u16 i : { 0, 2, 1, 1, 2, 3, 4, 6, 5, 5, 6, 7 })
        o.put(i);
    return o.data;
}
// Из чего сделаны стены и предметы: без этого списка модель с костями не загрузится.
bytes material_library()
{
    Out file, version, last, list;
    version.put(u16(1));
    last.put(u32(8));
    last.put(u32(1));
    u32 id = 0;
    for (const char* name : { "default", "default_object", "objects\\large_furniture", "objects\\small_box", "objects\\metal_box", "objects\\barrel", "objects\\dead_body" })
    {
        Out one, main, flags, physics, factors, density, multiplayer;
        main.put(id);
        main.text(name);
        flags.put(u32(id ? 1u << 8 : 0u)); // всё, кроме стен, двигается
        for (float v : { 1.f, 1.f, 1.f, 0.f, 0.1f })
            physics.put(v);
        for (float v : { 0.f, 1.f, 0.f, 0.5f })
            factors.put(v);
        density.put(0.f);
        multiplayer.put(0.f);
        one.chunk(0x1000, main.data);
        one.chunk(0x1001, flags.data);
        one.chunk(0x1002, physics.data);
        one.chunk(0x1003, factors.data);
        one.chunk(0x1007, density.data);
        one.chunk(0x1008, multiplayer.data);
        list.chunk(id++, one.data);
    }
    file.chunk(0x1000, version.data);
    file.chunk(0x1001, last.data);
    file.chunk(0x1002, list.data);
    return file.data;
}
} // namespace

bytes shader_library()
{
    Out file, blenders;
    blenders.chunk(0, blender("V       ", "sdk\\level", 0));
    blenders.chunk(1, blender("V_AREF  ", "sdk\\level_cut", 1));
    blenders.chunk(2, blender("D_TREE  ", "sdk\\plant", 2));
    blenders.chunk(3, blender("MODEL   ", "models\\model", 3));
    blenders.chunk(4, blender("SH_WORLD", "effects\\shadow_world", 4));
    file.chunk(0, {});
    file.chunk(1, {});
    file.chunk(2, blenders.data);
    return file.data;
}

bool write_engine_files(const fs::path& gamedata, const std::string& weather, std::string& error)
{
    const auto text = [&](const char* name, const std::string& s) { return write_file(gamedata / name, s.data(), s.size(), error); };
    const auto file = [&](const char* name, const bytes& data) { return write_file(gamedata / name, data, error); };
    Image font;
    if (!load_image(builtin("ui_font_sdk.png"), font, error))
        return false;
    return write_file(gamedata / "shaders.xr", shader_library(), error) && write_file(gamedata / "gamemtl.xr", material_library(), error) &&
        write_file(gamedata / "meshes/dm/rain.dm", rain_splash(), error) &&
        file("configs/system.ltx", builtin("system.ltx")) && file("configs/game.ltx", builtin("game.ltx")) &&
        file("shaders/gl_r1/hud_default.s", builtin("hud_default.s")) && file("textures/ui/ui_font_sdk.ini", builtin("ui_font_sdk.ini")) &&
        file("textures/ui/ui_font_sdk.dds", make_dds(font)) &&
        file("textures/internal/internal_light_att.dds", drawn_dds(128, 128, [](float u, float v, float* c)
        {
            const float r = (u * 2 - 1) * (u * 2 - 1) + (v * 2 - 1) * (v * 2 - 1);
            c[0] = c[1] = c[2] = c[3] = r < 1 ? std::pow(1 - r, 0.7f) : 0.f;
        })) &&
        file("textures/internal/internal_light_attclip.dds", drawn_dds(128, 4, [](float u, float, float* c)
        {
            c[0] = c[1] = c[2] = c[3] = u < 0.01f ? 0.f : 0.5f + 0.5f * std::cos(u * 3.14159f); // за спиной лампы света нет
        })) &&
        file("textures/fx/fx_noise2.dds", drawn_dds(128, 128, [](float u, float v, float* c)
        {
            const float n = std::sin(u * 12.9898f * 128 + v * 78.233f * 128) * 43758.5453f;
            c[0] = c[1] = c[2] = n - std::floor(n);
        })) &&
        file("textures/water/water_flowing_nmap.dds", drawn_dds(128, 128, [](float u, float v, float* c)
        {
            const float a = u * 6.2831853f, b = v * 6.2831853f; // целое число волн: шва нет
            c[0] = 0.5f + 0.12f * std::cos(a * 3 + 2 * std::sin(b * 2)) + 0.06f * std::cos(a * 7 - b * 5);
            c[1] = 0.5f + 0.12f * std::cos(b * 2 + 2 * std::sin(a * 3)) + 0.06f * std::cos(b * 9 + a * 4);
            c[2] = 0.97f;
        })) &&
        text("configs/localization.ltx", "[string_table]\nlanguage = rus\nfont_prefix =\n") &&
        text("configs/text/rus/game.xml", "<?xml version=\"1.0\" encoding=\"windows-1251\"?>\n<string_table>\n\t<string id=\"sdk_game\"><text>SDK</text></string>\n</string_table>\n") &&
        write_file(gamedata / "textures/fx/fx_rain.dds", flat_dds(200, 215, 230, 60, false), error) &&
        write_file(gamedata / "textures/sdk/white.dds", flat_dds(200, 200, 200, 255, false), error) &&
        write_file(gamedata / "textures/sdk/clouds.dds", flat_dds(255, 255, 255, 0, false), error) &&
        write_file(gamedata / "textures/sdk/sky.dds", flat_dds(150, 180, 215, 255, true), error) &&
        write_file(gamedata / "textures/sdk/sky#small.dds", flat_dds(150, 180, 215, 255, true), error) &&
        text("configs/environment/weathers/default.ltx", weather) &&
        text("configs/environment/environment.ltx", "[environment]\naltitude = 30\ndelta_longitude = 20\nmin_dist_factor = 0.5\ntilt = 15\nsecond_propability = 0.5\nsky_color = 1\nsun_color = 1\nfog_color = 1\n");
}

bool write_level(const fs::path& gamedata, const std::string& name, const LevelBuild& level, std::string& error)
{
    const fs::path folder = gamedata / "levels" / utf8_path(name);
    return write_file(folder / "level", level.level, error) && write_file(folder / "level.geom", level.geom, error) &&
        write_file(folder / "level.cform", level.cform, error) && write_file(folder / "level.ltx", level.ltx.data(), level.ltx.size(), error) &&
        write_engine_files(gamedata, level.weather, error);
}
} // namespace xrsdk
