#include "scene.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace xrsdk
{
namespace
{
constexpr float RAD = 3.14159265f / 180;
const char* const kind_ids[] = { "group", "model", "light", "sun", "camera", "spawn" };

Json list3(const float* v)
{
    Json a = Json::array();
    for (int i = 0; i < 3; ++i)
        a.push(std::round(double(v[i]) * 1e5) / 1e5);
    return a;
}
void read3(const Json& j, float* v)
{
    for (size_t i = 0; i < 3 && i < j.size() && j.is(Json::Type::array); ++i)
        if (const double x = j.items()[i].number(v[i]); std::isfinite(x))
            v[i] = float(x);
}
float num(const Json& j, float other)
{
    const double x = j.number(other);
    return std::isfinite(x) ? float(x) : other;
}
} // namespace

const char* node_kind_title(NodeKind k)
{
    static const char* const t[] = { "Группа", "Модель", "Лампа", "Солнце", "Камера", "Спаун" };
    return t[int(k)];
}

// ---------------------------------------------------------------------------------------------------- матрицы

Mat multiply(const Mat& a, const Mat& b)
{
    Mat r{};
    for (size_t i = 0; i < 4; ++i)
        for (size_t j = 0; j < 4; ++j)
            for (size_t k = 0; k < 4; ++k)
                r[i * 4 + j] += a[i * 4 + k] * b[k * 4 + j];
    return r;
}

bool invert(const Mat& m, Mat& o)
{
    const double c[9] = { double(m[5]) * m[10] - double(m[6]) * m[9], double(m[2]) * m[9] - double(m[1]) * m[10], double(m[1]) * m[6] - double(m[2]) * m[5],
        double(m[6]) * m[8] - double(m[4]) * m[10], double(m[0]) * m[10] - double(m[2]) * m[8], double(m[2]) * m[4] - double(m[0]) * m[6],
        double(m[4]) * m[9] - double(m[5]) * m[8], double(m[1]) * m[8] - double(m[0]) * m[9], double(m[0]) * m[5] - double(m[1]) * m[4] };
    const double d = m[0] * c[0] + m[1] * c[3] + m[2] * c[6];
    if (std::fabs(d) < 1e-18)
        return false;
    o = {};
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j)
            o[i * 4 + j] = float(c[i * 3 + j] / d);
    for (size_t j = 0; j < 3; ++j)
        o[12 + j] = -(m[12] * o[j] + m[13] * o[4 + j] + m[14] * o[8 + j]);
    o[15] = 1;
    return true;
}

void transform_point(const Mat& m, const float* p, float* o)
{
    for (size_t i = 0; i < 3; ++i)
        o[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i] + m[12 + i];
}

void transform_vector(const Mat& m, const float* p, float* o)
{
    for (size_t i = 0; i < 3; ++i)
        o[i] = p[0] * m[i] + p[1] * m[4 + i] + p[2] * m[8 + i];
}

Mat Node::local() const
{
    const float cy = std::cos(rotation[0] * RAD), sy = std::sin(rotation[0] * RAD), cp = std::cos(rotation[1] * RAD), sp = std::sin(rotation[1] * RAD),
                cr = std::cos(rotation[2] * RAD), sr = std::sin(rotation[2] * RAD);
    // крен, потом наклон, потом рыскание
    const float r[9] = { cr * cy + sr * sp * sy, sr * cp, -cr * sy + sr * sp * cy, -sr * cy + cr * sp * sy, cr * cp, sr * sy + cr * sp * cy, cp * sy, -sp, cp * cy };
    Mat m{};
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j)
            m[i * 4 + j] = r[i * 3 + j] * scale[i];
    for (size_t i = 0; i < 3; ++i)
        m[12 + i] = position[i];
    m[15] = 1;
    return m;
}

static void split(const Mat& m, Node& n)
{
    float a[3][3];
    for (size_t i = 0; i < 3; ++i)
    {
        const float* v = &m[i * 4];
        n.scale[i] = std::max(std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]), 1e-5f);
        for (size_t j = 0; j < 3; ++j)
            a[i][j] = v[j] / n.scale[i];
        n.position[i] = m[12 + i];
    }
    const float det = a[0][0] * (a[1][1] * a[2][2] - a[1][2] * a[2][1]) - a[0][1] * (a[1][0] * a[2][2] - a[1][2] * a[2][0]) + a[0][2] * (a[1][0] * a[2][1] - a[1][1] * a[2][0]);
    if (det < 0) // зеркало -- через отрицательный масштаб
    {
        n.scale[0] = -n.scale[0];
        for (float& v : a[0])
            v = -v;
    }
    const float sp = std::clamp(-a[2][1], -1.f, 1.f);
    n.rotation[1] = std::asin(sp) / RAD;
    if (std::fabs(sp) < 0.9999f)
    {
        n.rotation[0] = std::atan2(a[2][0], a[2][2]) / RAD;
        n.rotation[2] = std::atan2(a[0][1], a[1][1]) / RAD;
    }
    else
    {
        n.rotation[0] = std::atan2(-a[0][2], a[0][0]) / RAD;
        n.rotation[2] = 0;
    }
}

// ---------------------------------------------------------------------------------------------------- файл

Scene Scene::sample()
{
    Scene s;
    Node& floor = s.add(NodeKind::model, "Пол");
    floor.model = "primitive:plane";
    floor.scale[0] = floor.scale[2] = 20;
    Node& box = s.add(NodeKind::model, "Ящик");
    box.model = "primitive:box";
    box.position[1] = 0.5f;
    Node& sun = s.add(NodeKind::sun, "Солнце");
    sun.position[1] = 6;
    sun.rotation[0] = 40;
    sun.rotation[1] = 50;
    sun.color[1] = 0.96f;
    sun.color[2] = 0.88f;
    Node& camera = s.add(NodeKind::camera, "Камера");
    camera.position[1] = 1.7f;
    camera.position[2] = -6;
    camera.rotation[1] = 8;
    return s;
}

std::string Scene::dump() const
{
    Json j = Json::object(), list = Json::array();
    j["version"] = 1;
    j["ambient"] = list3(ambient);
    if (wet)
        j["wet"] = true;
    for (const Node& n : nodes)
    {
        Json o = Json::object();
        o["id"] = n.id;
        if (n.parent)
            o["parent"] = n.parent;
        o["kind"] = kind_ids[int(n.kind)];
        o["name"] = n.name;
        if (!n.visible)
            o["visible"] = false;
        o["position"] = list3(n.position);
        o["rotation"] = list3(n.rotation);
        o["scale"] = list3(n.scale);
        const auto round = [](float v) { return std::round(double(v) * 1e5) / 1e5; };
        if (n.kind == NodeKind::model)
        {
            o["model"] = n.model;
            if (!n.texture.empty())
                o["texture"] = n.texture;
            if (n.spin != 0)
                o["spin"] = round(n.spin);
            if (n.orbit != 0)
                o["orbit"] = round(n.orbit);
            if (n.tile != 1)
                o["tile"] = round(n.tile);
        }
        if (n.kind == NodeKind::light || n.kind == NodeKind::sun)
        {
            o["color"] = list3(n.color);
            o["power"] = round(n.power);
            if (n.kind == NodeKind::light)
                o["range"] = round(n.range);
        }
        if (!n.script.empty())
            o["script"] = n.script;
        if (n.kind == NodeKind::camera)
            o["fov"] = round(n.fov);
        if (n.kind == NodeKind::spawn)
        {
            o["section"] = n.section;
            if (!n.data.empty())
                o["custom_data"] = n.data;
        }
        list.push(o);
    }
    j["nodes"] = list;
    return j.dump(1) + "\n";
}

bool Scene::parse(std::string_view text, Scene& s, std::string& error)
{
    Json j;
    s = {};
    if (!Json::parse(text, j, error))
        return false;
    if (!j.is(Json::Type::object) || !j.has("nodes"))
    {
        error = "это не сцена: нет списка узлов";
        return false;
    }
    if (j["version"].number(1) > 1)
    {
        error = "сцена сделана более новой версией xrStudio";
        return false;
    }
    read3(j["ambient"], s.ambient);
    s.wet = j["wet"].boolean();
    std::set<u32> ids;
    for (const Json& o : j["nodes"].items())
    {
        Node n;
        const double id = o["id"].number(), parent = o["parent"].number();
        n.id = id >= 1 && id < 4e9 ? u32(id) : 0;
        if (!n.id || !ids.insert(n.id).second)
        {
            error = format("узел «%s»: номер пустой или повторяется", o["name"].string().c_str());
            return false;
        }
        n.parent = parent >= 1 && parent < 4e9 ? u32(parent) : 0;
        const std::string kind = o["kind"].string();
        const auto k = std::find_if(std::begin(kind_ids), std::end(kind_ids), [&](const char* x) { return kind == x; });
        if (k == std::end(kind_ids))
        {
            error = "узел «" + o["name"].string() + "»: неизвестный вид «" + kind + "»";
            return false;
        }
        n.kind = NodeKind(k - std::begin(kind_ids));
        n.name = o["name"].string();
        n.visible = o["visible"].boolean(true);
        read3(o["position"], n.position);
        read3(o["rotation"], n.rotation);
        read3(o["scale"], n.scale);
        n.model = o["model"].string();
        n.texture = o["texture"].string();
        n.tile = num(o["tile"], 1);
        n.spin = num(o["spin"], 0);
        n.orbit = num(o["orbit"], 0);
        read3(o["color"], n.color);
        n.power = num(o["power"], 1);
        n.range = num(o["range"], 8);
        n.fov = num(o["fov"], 67);
        n.section = o["section"].string();
        n.data = o["custom_data"].string();
        n.script = o["script"].string();
        s.next = std::max(s.next, n.id + 1);
        s.nodes.push_back(std::move(n));
    }
    s.sort();
    return true;
}

bool Scene::save(const fs::path& path, std::string& error) const
{
    const std::string s = dump();
    return write_file(path, s.data(), s.size(), error);
}

// ---------------------------------------------------------------------------------------------------- дерево

Node* Scene::find(u32 id)
{
    const auto f = std::find_if(nodes.begin(), nodes.end(), [&](const Node& n) { return n.id == id; });
    return id && f != nodes.end() ? &*f : nullptr;
}

std::string Scene::free_name(const std::string& name) const
{
    const auto taken = [&](const std::string& s) { return std::any_of(nodes.begin(), nodes.end(), [&](const Node& n) { return n.name == s; }); };
    if (!taken(name))
        return name;
    std::string root = name;
    while (!root.empty() && isdigit(u8(root.back())))
        root.pop_back();
    root = trim(root);
    for (int i = 2;; ++i)
        if (const std::string s = format("%s %d", root.c_str(), i); !taken(s))
            return s;
}

Node& Scene::add(NodeKind kind, const std::string& name, u32 parent)
{
    Node n;
    n.id = next++;
    n.kind = kind;
    n.name = free_name(name);
    n.parent = find(parent) ? parent : 0;
    nodes.push_back(std::move(n));
    return nodes.back();
}

u32 Scene::copy(u32 id)
{
    std::map<u32, u32> fresh;
    const std::vector<Node> before = nodes;
    for (const Node& n : before)
    {
        if (!under(n.id, id))
            continue;
        Node c = n;
        c.id = next++;
        c.name = free_name(n.name);
        if (const auto f = fresh.find(n.parent); f != fresh.end())
            c.parent = f->second;
        fresh[n.id] = c.id;
        nodes.push_back(std::move(c));
    }
    return fresh.empty() ? 0 : fresh[id];
}

void Scene::remove(u32 id)
{
    std::set<u32> gone;
    for (const Node& n : nodes)
        if (under(n.id, id))
            gone.insert(n.id);
    std::erase_if(nodes, [&](const Node& n) { return gone.contains(n.id); });
}

bool Scene::under(u32 id, u32 top) const
{
    for (size_t guard = 0; id && guard <= nodes.size(); ++guard)
    {
        if (id == top)
            return true;
        const Node* n = find(id);
        id = n ? n->parent : 0;
    }
    return false;
}

bool Scene::shown(u32 id) const
{
    for (size_t guard = 0; id && guard <= nodes.size(); ++guard)
    {
        const Node* n = find(id);
        if (!n || !n->visible)
            return false;
        id = n->parent;
    }
    return true;
}

Mat Scene::world(u32 id) const
{
    Mat m{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    for (size_t guard = 0; id && guard <= nodes.size(); ++guard)
    {
        const Node* n = find(id);
        if (!n)
            break;
        m = multiply(m, n->local());
        id = n->parent;
    }
    return m;
}

void Scene::place(u32 id, const Mat& want)
{
    Node* n = find(id);
    Mat back;
    if (n && invert(world(n->parent), back))
        split(multiply(want, back), *n);
}

bool Scene::attach(u32 id, u32 parent)
{
    Node* n = find(id);
    if (!n || n->parent == parent || (parent && (!find(parent) || under(parent, id))))
        return false;
    const Mat was = world(id);
    n->parent = parent;
    place(id, was);
    sort();
    return true;
}

void Scene::sort()
{
    std::vector<Node> out;
    std::set<u32> done{ 0 };
    for (Node& n : nodes)
        if (n.parent == n.id || !find(n.parent))
            n.parent = 0; // родитель пропал -- узел остаётся в корне
    while (out.size() < nodes.size())
    {
        const size_t before = out.size();
        for (Node& n : nodes)
            if (!done.contains(n.id) && done.contains(n.parent))
            {
                done.insert(n.id);
                out.push_back(n);
            }
        if (out.size() == before) // кольцо родителей в испорченном файле
            for (Node& n : nodes)
                if (!done.contains(n.id))
                {
                    n.parent = 0;
                    break;
                }
    }
    nodes.swap(out);
}

// ---------------------------------------------------------------------------------------------------- заготовки

Model primitive(const std::string& name, float tile)
{
    Model m;
    m.kind = "заготовка";
    Material k;
    k.shader = "default";
    m.materials.push_back(k);
    const auto vertex = [&](float x, float y, float z, float nx, float ny, float nz, float u, float v)
    {
        m.vertices.push_back({ { x, y, z }, { nx, ny, nz }, { u * tile, v * tile } });
        return u32(m.vertices.size() - 1);
    };
    const auto quad = [&](u32 a, u32 b, u32 c, u32 d) { m.indices.insert(m.indices.end(), { a, b, c, a, c, d }); }; // по часовой, если смотреть снаружи
    if (name == "plane")
        quad(vertex(-0.5f, 0, -0.5f, 0, 1, 0, 0, 1), vertex(-0.5f, 0, 0.5f, 0, 1, 0, 0, 0), vertex(0.5f, 0, 0.5f, 0, 1, 0, 1, 0), vertex(0.5f, 0, -0.5f, 0, 1, 0, 1, 1));
    else if (name == "sphere")
    {
        constexpr u32 rings = 16, segments = 32;
        for (u32 i = 0; i <= rings; ++i)
            for (u32 j = 0; j <= segments; ++j)
            {
                const float a = float(i) / rings * 180 * RAD, b = float(j) / segments * 360 * RAD;
                const float x = std::sin(a) * std::sin(b), y = std::cos(a), z = std::sin(a) * std::cos(b);
                vertex(x / 2, y / 2, z / 2, x, y, z, float(j) / segments * 2, float(i) / rings);
            }
        for (u32 i = 0; i < rings; ++i)
            for (u32 j = 0; j < segments; ++j)
            {
                const u32 a = i * (segments + 1) + j;
                quad(a, a + 1, a + segments + 2, a + segments + 1);
            }
    }
    else if (name == "cylinder")
    {
        constexpr u32 segments = 32;
        for (u32 j = 0; j <= segments; ++j)
        {
            const float b = float(j) / segments * 360 * RAD, x = std::sin(b), z = std::cos(b), u = float(j) / segments * 3;
            vertex(x / 2, 0.5f, z / 2, x, 0, z, u, 0);
            vertex(x / 2, -0.5f, z / 2, x, 0, z, u, 1);
        }
        for (u32 j = 0; j < segments; ++j)
            quad(j * 2, j * 2 + 2, j * 2 + 3, j * 2 + 1);
        for (const float y : { 0.5f, -0.5f })
        {
            const u32 middle = vertex(0, y, 0, 0, y * 2, 0, 0.5f, 0.5f);
            for (u32 j = 0; j <= segments; ++j)
            {
                const float b = float(j) / segments * 360 * RAD;
                vertex(std::sin(b) / 2, y, std::cos(b) / 2, 0, y * 2, 0, 0.5f + std::sin(b) / 2, 0.5f - std::cos(b) / 2);
            }
            for (u32 j = 1; j <= segments; ++j)
                y > 0 ? m.indices.insert(m.indices.end(), { middle, middle + j, middle + j + 1 }) : m.indices.insert(m.indices.end(), { middle, middle + j + 1, middle + j });
        }
    }
    else // ящик
    {
        static const float sides[6][9] = { { 0, 0, -1, 1, 0, 0, 0, 1, 0 }, { 0, 0, 1, -1, 0, 0, 0, 1, 0 }, { -1, 0, 0, 0, 0, -1, 0, 1, 0 }, { 1, 0, 0, 0, 0, 1, 0, 1, 0 },
            { 0, 1, 0, 1, 0, 0, 0, 0, 1 }, { 0, -1, 0, 1, 0, 0, 0, 0, -1 } }; // куда смотрит, вправо, вверх
        for (const float* s : sides)
        {
            u32 id[4];
            static const float corners[4][2] = { { -1, -1 }, { -1, 1 }, { 1, 1 }, { 1, -1 } };
            for (int c = 0; c < 4; ++c)
            {
                float p[3];
                for (int i = 0; i < 3; ++i)
                    p[i] = (s[i] + s[3 + i] * corners[c][0] + s[6 + i] * corners[c][1]) / 2;
                id[c] = vertex(p[0], p[1], p[2], s[0], s[1], s[2], (corners[c][0] + 1) / 2, (1 - corners[c][1]) / 2);
            }
            quad(id[0], id[1], id[2], id[3]);
        }
    }
    Part p;
    p.count = u32(m.indices.size());
    for (const Vertex& v : m.vertices)
        p.box.add(v.p);
    m.parts.push_back(p);
    m.box = p.box;
    return m;
}

// ---------------------------------------------------------------------------------------------------- для показа

bool SceneModel::update(const Scene& s, const Load& load)
{
    const auto key_of = [](const Node& n) { return n.model.rfind("primitive:", 0) == 0 ? format("%s|%g", n.model.c_str(), n.tile) : n.model; };
    bool fresh = false;
    std::set<std::string> need;
    for (const Node& n : s.nodes)
        if (n.kind == NodeKind::model && !n.model.empty())
            need.insert(key_of(n));
    for (const std::string& k : need)
        fresh = fresh || (!used.contains(k) && !broken.contains(k));
    Model& m = *model;
    if (empty || (fresh && used.size() > 2 * need.size() + 64)) // накопилось лишнее -- собрать заново
    {
        m.vertices.clear();
        m.indices.clear();
        used.clear();
        broken.clear();
        empty = false;
        fresh = true;
    }
    if (fresh) // дописать только то, чего ещё нет
    {
        for (const std::string& k : need)
        {
            if (used.contains(k) || broken.contains(k))
                continue;
            Model one;
            std::string error;
            if (k.rfind("primitive:", 0) == 0)
            {
                const size_t bar = k.find('|');
                one = primitive(k.substr(10, bar - 10), float(atof(k.c_str() + bar + 1)));
            }
            else if (!load(k, one, error))
            {
                broken[k] = error.empty() ? "не открывается" : error;
                continue;
            }
            Piece& p = used[k];
            p.materials = one.materials;
            p.matrices.assign(one.matrices.begin(), one.matrices.end());
            for (Part q : one.parts)
            {
                if (q.lod_of)
                    continue;
                q.first += u32(m.indices.size());
                q.base += u32(m.vertices.size());
                p.parts.push_back(q);
            }
            m.vertices.insert(m.vertices.end(), one.vertices.begin(), one.vertices.end());
            m.indices.insert(m.indices.end(), one.indices.begin(), one.indices.end());
        }
    }
    m.kind = "сцена";
    m.parts.clear();
    m.matrices.clear();
    m.materials.clear();
    m.box = {};
    owner.clear();
    std::map<std::string, u32> first; // модель и текстура -> где начинаются её материалы
    for (const Node& n : s.nodes)
    {
        if (n.kind != NodeKind::model || !s.shown(n.id))
            continue;
        const auto f = used.find(key_of(n));
        if (f == used.end())
            continue;
        const Piece& p = f->second;
        const auto [at, added] = first.emplace(f->first + "|" + n.texture, u32(m.materials.size()));
        if (added)
            for (Material k : p.materials)
            {
                if (!n.texture.empty())
                    k.texture = n.texture;
                m.materials.push_back(k);
            }
        const Mat world = s.world(n.id);
        for (Part q : p.parts)
        {
            m.matrices.push_back(q.matrix >= 0 ? multiply(p.matrices[size_t(q.matrix)], world) : world);
            q.matrix = int(m.matrices.size() - 1);
            q.material += at->second;
            const Box local = q.box;
            q.box = {};
            for (int c = 0; c < 8; ++c)
            {
                const float v[3] = { c & 1 ? local.max[0] : local.min[0], c & 2 ? local.max[1] : local.min[1], c & 4 ? local.max[2] : local.min[2] };
                float w[3];
                transform_point(world, v, w);
                q.box.add(w);
            }
            m.box.add(q.box.min);
            m.box.add(q.box.max);
            m.parts.push_back(q);
            owner.push_back(n.id);
        }
    }
    return fresh;
}

static bool hit_box(const Box& b, const float* o, const float* d, float best)
{
    float near = 0, far = best;
    for (int i = 0; i < 3; ++i)
    {
        if (std::fabs(d[i]) < 1e-9f)
        {
            if (o[i] < b.min[i] - 1e-4f || o[i] > b.max[i] + 1e-4f)
                return false;
            continue;
        }
        float a = (b.min[i] - 1e-4f - o[i]) / d[i], c = (b.max[i] + 1e-4f - o[i]) / d[i];
        if (a > c)
            std::swap(a, c);
        near = std::max(near, a);
        far = std::min(far, c);
    }
    return near <= far;
}

// Ближайшая грань части; луч -- в мировых координатах.
static bool hit_part(const Model& m, const Part& p, const float* origin, const float* direction, float& best, float* normal = nullptr)
{
    float o[3], d[3];
    std::memcpy(o, origin, 12);
    std::memcpy(d, direction, 12);
    if (!hit_box(p.box, origin, direction, best))
        return false;
    if (p.matrix >= 0)
    {
        Mat back;
        if (!invert(m.matrices[size_t(p.matrix)], back))
            return false;
        transform_point(back, origin, o);
        transform_vector(back, direction, d); // не нормируем: тогда расстояние остаётся мировым
    }
    bool hit = false;
    for (u32 t = 0; t + 2 < p.count; t += 3)
    {
        const float* a = m.vertices[p.base + m.indices[p.first + t]].p;
        const float* b = m.vertices[p.base + m.indices[p.first + t + 1]].p;
        const float* c = m.vertices[p.base + m.indices[p.first + t + 2]].p;
        const float e[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] }, f[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
        const float q[3] = { d[1] * f[2] - d[2] * f[1], d[2] * f[0] - d[0] * f[2], d[0] * f[1] - d[1] * f[0] };
        const float det = e[0] * q[0] + e[1] * q[1] + e[2] * q[2];
        if (std::fabs(det) < 1e-12f)
            continue;
        const float s[3] = { o[0] - a[0], o[1] - a[1], o[2] - a[2] }, u = (s[0] * q[0] + s[1] * q[1] + s[2] * q[2]) / det;
        const float r[3] = { s[1] * e[2] - s[2] * e[1], s[2] * e[0] - s[0] * e[2], s[0] * e[1] - s[1] * e[0] };
        const float v = (d[0] * r[0] + d[1] * r[1] + d[2] * r[2]) / det, w = (f[0] * r[0] + f[1] * r[1] + f[2] * r[2]) / det;
        if (u >= 0 && v >= 0 && u + v <= 1 && w > 1e-4f && w < best)
        {
            best = w;
            hit = true;
            if (normal)
            {
                float n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] };
                if (p.matrix >= 0)
                    transform_vector(m.matrices[size_t(p.matrix)], std::array<float, 3>{ n[0], n[1], n[2] }.data(), n); // без перекоса по осям этого хватает
                const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), k = n[0] * direction[0] + n[1] * direction[1] + n[2] * direction[2] > 0 ? -1.f : 1.f;
                for (int i = 0; i < 3; ++i)
                    normal[i] = l > 0 ? n[i] / l * k : 0;
            }
        }
    }
    return hit;
}

float ray_model(const Model& m, const float* origin, const float* direction, float* normal)
{
    float best = 1e30f;
    for (const Part& p : m.parts)
        if (!p.lod_of && !m.materials[p.material].cutout && !m.materials[p.material].blend) // листва и стекло не опора
            hit_part(m, p, origin, direction, best, normal);
    return best;
}

u32 SceneModel::pick(const float* origin, const float* direction, float& best, float* normal, u32 skip) const
{
    u32 found = 0;
    best = 1e30f;
    for (size_t i = 0; i < model->parts.size(); ++i)
        if ((!skip || owner[i] != skip) && hit_part(*model, model->parts[i], origin, direction, best, normal))
            found = owner[i];
    return found;
}

u32 SceneModel::pick_loosely(const float* o, const float* d, float limit) const
{
    u32 found = 0;
    for (size_t i = 0; i < model->parts.size(); ++i)
    {
        const Box& b = model->parts[i].box;
        float from = 0, to = limit;
        for (int k = 0; k < 3 && from <= to; ++k)
        {
            if (b.max[k] - b.min[k] > 3)
                to = -1;
            else if (std::fabs(d[k]) < 1e-6f)
                to = o[k] < b.min[k] || o[k] > b.max[k] ? -1 : to;
            else
            {
                const float x = (b.min[k] - o[k]) / d[k], y = (b.max[k] - o[k]) / d[k];
                from = std::max(from, std::min(x, y));
                to = std::min(to, std::max(x, y));
            }
        }
        if (from <= to && from > 0) // изнутри рамки не берём
        {
            limit = from;
            found = owner[i];
        }
    }
    return found;
}

bool SceneModel::bounds(const Scene& s, u32 id, Box& b) const
{
    b = {};
    for (size_t i = 0; i < owner.size(); ++i)
        if (s.under(owner[i], id))
        {
            b.add(model->parts[i].box.min);
            b.add(model->parts[i].box.max);
        }
    return b.valid();
}
} // namespace xrsdk
