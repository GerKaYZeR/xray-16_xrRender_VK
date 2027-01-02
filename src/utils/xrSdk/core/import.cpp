#include "import.h"

#include "json.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace xrsdk
{
namespace
{
using Mat = std::array<double, 16>; // столбцами, как в glTF

float clean(double v) { return std::isfinite(v) ? float(v) : 0.f; }

void finish(Model& m, const char* kind)
{
    m.kind = kind;
    m.box = {};
    for (Part& p : m.parts)
    {
        p.box = {};
        for (u32 i = 0; i < p.count; ++i)
            p.box.add(m.vertices[p.base + m.indices[p.first + i]].p);
        m.box.add(p.box.min);
        m.box.add(p.box.max);
    }
}

// Нормали по граням там, где в файле их нет.
void make_normals(Model& m, const Part& p, u32 vertices)
{
    for (u32 i = 0; i < vertices; ++i)
        std::memset(m.vertices[p.base + i].n, 0, 12);
    for (u32 t = 0; t + 2 < p.count; t += 3)
    {
        Vertex* v[3];
        for (u32 k = 0; k < 3; ++k)
            v[k] = &m.vertices[p.base + m.indices[p.first + t + k]];
        float e[3], f[3];
        for (int i = 0; i < 3; ++i)
            e[i] = v[1]->p[i] - v[0]->p[i], f[i] = v[2]->p[i] - v[0]->p[i];
        const float n[3] = { e[1] * f[2] - e[2] * f[1], e[2] * f[0] - e[0] * f[2], e[0] * f[1] - e[1] * f[0] };
        for (Vertex* x : v)
            for (int i = 0; i < 3; ++i)
                x->n[i] += n[i];
    }
    for (u32 i = 0; i < vertices; ++i)
    {
        float* n = m.vertices[p.base + i].n;
        const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        for (int k = 0; k < 3; ++k)
            n[k] = l > 0 ? n[k] / l : k == 1 ? 1.f : 0.f;
    }
}

std::string image_name(const std::string& file)
{
    const std::string n = file_name(file);
    return asset_name(n.substr(0, n.size() - file_ext(n).size()));
}

// Путь из чужого файла: только рядом с ним и глубже, наружу не ходим.
bool beside(const fs::path& model, std::string name, fs::path& out)
{
    for (char& c : name)
        c = c == '\\' ? '/' : c;
    const fs::path rel = utf8_path(name).lexically_normal();
    if (rel.empty() || rel.is_absolute() || *rel.begin() == ".." || name.find(':') != std::string::npos)
        return false;
    out = model.parent_path() / rel;
    return true;
}

std::string unescape(const std::string& s) // %20 в ссылках glTF
{
    std::string o;
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i] == '%' && i + 2 < s.size() && isxdigit(u8(s[i + 1])) && isxdigit(u8(s[i + 2])))
        {
            o += char(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        }
        else
            o += s[i];
    return o;
}

bytes base64(std::string_view s)
{
    bytes o;
    u32 acc = 0;
    int bits = 0;
    for (const char c : s)
    {
        const int v = c >= 'A' && c <= 'Z' ? c - 'A' : c >= 'a' && c <= 'z' ? c - 'a' + 26 : c >= '0' && c <= '9' ? c - '0' + 52 : c == '+' ? 62 : c == '/' ? 63 : -1;
        if (v < 0)
            continue;
        acc = acc << 6 | u32(v);
        if ((bits += 6) >= 8)
            o.push_back(u8(acc >> (bits -= 8)));
    }
    return o;
}
} // namespace

std::string asset_name(std::string_view name)
{
    static const char* const letters[] = { "a", "b", "v", "g", "d", "e", "zh", "z", "i", "y", "k", "l", "m", "n", "o", "p", "r", "s", "t", "u", "f", "h", "ts", "ch",
        "sh", "sch", "", "y", "", "e", "yu", "ya" };
    std::string o;
    for (const char ch : utf8_to_cp1251(name))
    {
        const u8 c = u8(ch);
        if (isalnum(c) && c < 128)
            o += char(tolower(c));
        else if (c >= 0xC0)
            o += letters[(c - 0xC0) & 31];
        else if (c == 0xA8 || c == 0xB8)
            o += "e";
        else if (!o.empty() && o.back() != '_')
            o += '_';
    }
    while (!o.empty() && o.back() == '_')
        o.pop_back();
    return o.empty() ? "file" : o;
}

bool can_import(std::string_view name) { return import_kind(name) != ImportKind::none; }

// ---------------------------------------------------------------------------------------------------- OBJ

// «-s 2 2 1 -bm 0.5 wall.png» -> «wall.png»: перед именем бывают настройки, у каждой своё число значений.
static std::string map_file(std::string s)
{
    while (s.size() > 1 && s[0] == '-')
    {
        const size_t space = s.find(' ');
        if (space == std::string::npos)
            break;
        const std::string key = s.substr(0, space);
        s = trim(s.substr(space));
        const bool three = key == "-o" || key == "-s" || key == "-t";
        for (int i = 0; i < (three ? 3 : key == "-mm" ? 2 : 1); ++i)
        {
            const size_t e = s.find(' ');
            char* end;
            if (e == std::string::npos || (three && i && (std::strtod(s.c_str(), &end), end != s.c_str() + e)))
                break; // второе и третье число можно не писать
            s = trim(s.substr(e));
        }
    }
    return s;
}

bool load_obj(const fs::path& path, Model& m, std::vector<NamedImage>& images, std::string& error)
{
    bytes file;
    if (!read_file(path, file))
    {
        error = "не читается " + path_utf8(path);
        return false;
    }
    m = {};
    std::vector<std::array<float, 3>> p, n;
    std::vector<std::array<float, 2>> t;
    std::map<std::string, std::string> pictures; // материал -> файл картинки
    std::map<std::string, u32> materials;
    struct Group { std::vector<u32> index; std::vector<Vertex> vertex; std::map<std::array<int, 3>, u32> seen; bool bare = false; };
    std::vector<Group> groups;
    u32 now = ~0u;
    const auto use = [&](const std::string& name)
    {
        const auto [it, fresh] = materials.emplace(name, u32(groups.size()));
        if (fresh)
        {
            groups.emplace_back();
            Material k;
            k.shader = "models\\model";
            m.materials.push_back(k);
        }
        now = it->second;
    };
    const auto each_line = [](const bytes& b, const auto& fn)
    {
        for (size_t at = 0; at < b.size();)
        {
            size_t e = at;
            while (e < b.size() && b[e] != '\n')
                ++e;
            fn(trim(std::string_view(reinterpret_cast<const char*>(&b[at]), e - at)));
            at = e + 1;
        }
    };
    size_t number = 0;
    each_line(file, [&](const std::string& line)
        {
            ++number;
            if (!error.empty() || line.empty() || line[0] == '#')
                return;
            const size_t space = line.find_first_of(" \t");
            const std::string key = line.substr(0, space), rest = space == std::string::npos ? "" : trim(line.substr(space));
            const auto floats = [&](float* o, int count)
            {
                const char* s = rest.c_str();
                for (int i = 0; i < count; ++i)
                {
                    char* e;
                    o[i] = clean(std::strtod(s, &e));
                    s = e;
                }
            };
            if (key == "v")
                floats(p.emplace_back().data(), 3), p.back()[2] = -p.back()[2];
            else if (key == "vn")
                floats(n.emplace_back().data(), 3), n.back()[2] = -n.back()[2];
            else if (key == "vt")
                floats(t.emplace_back().data(), 2), t.back()[1] = 1 - t.back()[1];
            else if (key == "usemtl")
                use(rest);
            else if (key == "mtllib")
            {
                fs::path where;
                bytes lib;
                std::string one;
                if (beside(path, rest, where) && read_file(where, lib))
                    each_line(lib, [&](const std::string& l)
                        {
                            if (l.rfind("newmtl", 0) == 0)
                                one = trim(l.substr(6));
                            else if (l.rfind("map_Kd", 0) == 0)
                                pictures[one] = map_file(trim(l.substr(6)));
                        });
            }
            else if (key == "f")
            {
                if (now == ~0u)
                    use("");
                Group& g = groups[now];
                std::vector<u32> face;
                const char* s = rest.c_str();
                while (*s)
                {
                    std::array<int, 3> id{};
                    for (int i = 0; i < 3; ++i)
                    {
                        char* e;
                        id[size_t(i)] = int(std::strtol(s, &e, 10));
                        s = e;
                        if (*s != '/')
                            break;
                        ++s;
                    }
                    const auto pick = [](int v, size_t total) { return v < 0 ? int(total) + v : v - 1; };
                    const int a = pick(id[0], p.size()), b = pick(id[1], t.size()), c = pick(id[2], n.size());
                    if (a < 0 || size_t(a) >= p.size())
                    {
                        error = format("%s:%zu: грань ссылается на вершину, которой нет", path_utf8(path.filename()).c_str(), number);
                        return;
                    }
                    const auto [it, fresh] = g.seen.emplace(std::array<int, 3>{ a, b, c }, u32(g.vertex.size()));
                    if (fresh)
                    {
                        Vertex v{};
                        std::memcpy(v.p, p[size_t(a)].data(), 12);
                        if (b >= 0 && size_t(b) < t.size())
                            std::memcpy(v.uv, t[size_t(b)].data(), 8);
                        if (c >= 0 && size_t(c) < n.size())
                            std::memcpy(v.n, n[size_t(c)].data(), 12);
                        else
                            g.bare = true;
                        g.vertex.push_back(v);
                    }
                    face.push_back(it->second);
                    while (*s && !isspace(u8(*s)))
                        ++s;
                    while (isspace(u8(*s)))
                        ++s;
                }
                for (size_t i = 2; i < face.size(); ++i)
                    g.index.insert(g.index.end(), { face[0], face[i], face[i - 1] }); // зеркало по Z выворачивает грани
            }
        });
    if (!error.empty())
        return false;
    for (const auto& [name, id] : materials)
        if (const auto f = pictures.find(name); f != pictures.end())
        {
            NamedImage i;
            fs::path where;
            i.name = image_name(f->second);
            if (beside(path, f->second, where) && read_file(where, i.file))
            {
                m.materials[id].texture = i.name;
                if (std::none_of(images.begin(), images.end(), [&](const NamedImage& x) { return x.name == i.name; }))
                    images.push_back(std::move(i));
            }
        }
    for (u32 i = 0; i < groups.size(); ++i)
    {
        const Group& g = groups[i];
        if (g.index.empty())
            continue;
        Part q;
        q.material = i;
        q.base = u32(m.vertices.size());
        q.first = u32(m.indices.size());
        q.count = u32(g.index.size());
        m.vertices.insert(m.vertices.end(), g.vertex.begin(), g.vertex.end());
        m.indices.insert(m.indices.end(), g.index.begin(), g.index.end());
        if (g.bare)
            make_normals(m, q, u32(g.vertex.size()));
        m.parts.push_back(q);
    }
    finish(m, "OBJ");
    if (m.parts.empty())
        error = "в файле нет граней";
    return !m.parts.empty();
}

// ---------------------------------------------------------------------------------------------------- glTF

bool load_gltf(const fs::path& path, Model& m, std::vector<NamedImage>& images, std::string& error)
{
    bytes file, inside;
    if (!read_file(path, file))
    {
        error = "не читается " + path_utf8(path);
        return false;
    }
    m = {};
    std::string_view text(reinterpret_cast<const char*>(file.data()), file.size());
    if (file.size() >= 20 && text.substr(0, 4) == "glTF")
    {
        Reader r(file);
        r.skip(12);
        text = {};
        while (r.left() >= 8)
        {
            const u32 n = r.get<u32>(), kind = r.get<u32>();
            const u8* d = r.skip(n);
            if (!d)
                break;
            if (kind == 0x4E4F534A)
                text = { reinterpret_cast<const char*>(d), n };
            else if (kind == 0x004E4942 && inside.empty())
                inside.assign(d, d + n);
        }
    }
    Json j;
    if (!Json::parse(text, j, error))
    {
        error = "это не glTF: " + error;
        return false;
    }
    const auto at = [](const Json& list, const Json& index) -> const Json&
    {
        static const Json none;
        const double i = index.number(-1);
        return i >= 0 && i < double(list.items().size()) ? list.items()[size_t(i)] : none;
    };
    const auto size = [](const Json& v, size_t other = 0) { const double x = v.number(double(other)); return x >= 0 && x < 4e9 ? size_t(x) : 0; };
    const auto load_uri = [&](const std::string& uri, bytes& out)
    {
        if (uri.rfind("data:", 0) == 0)
        {
            const size_t comma = uri.find(',');
            out = comma == std::string::npos ? bytes() : base64(std::string_view(uri).substr(comma + 1));
            return !out.empty();
        }
        fs::path where;
        return beside(path, unescape(uri), where) && read_file(where, out);
    };
    for (const Json& e : j["extensionsRequired"].items())
        if (e.string() != "KHR_mesh_quantization" && e.string() != "KHR_texture_transform" && e.string() != "KHR_materials_unlit")
        {
            error = "нужно расширение " + e.string() + ": при сохранении из Blender отключите сжатие";
            return false;
        }
    std::vector<bytes> buffers;
    for (const Json& b : j["buffers"].items())
    {
        bytes d;
        if (!b.has("uri"))
            d = inside;
        else if (!load_uri(b["uri"].string(), d))
        {
            error = "нет файла с данными: " + b["uri"].string().substr(0, 80);
            return false;
        }
        buffers.push_back(std::move(d));
    }
    const auto view = [&](const Json& index, size_t offset, size_t need) -> const u8*
    {
        const Json& v = at(j["bufferViews"], index);
        const size_t b = size(v["buffer"], ~size_t(0) >> 1), from = size(v["byteOffset"]) + offset;
        return b < buffers.size() && from <= buffers[b].size() && need <= buffers[b].size() - from ? buffers[b].data() + from : nullptr;
    };
    // Числа одного набора -- дробными, width штук на вершину.
    const auto numbers = [&](const Json& index, size_t width, std::vector<double>& out)
    {
        const Json& a = at(j["accessors"], index);
        static const std::map<std::string, size_t> widths{ { "SCALAR", 1 }, { "VEC2", 2 }, { "VEC3", 3 }, { "VEC4", 4 } };
        const auto w = widths.find(a["type"].string());
        const int kind = int(a["componentType"].number());
        const size_t one = kind == 5120 || kind == 5121 ? 1 : kind == 5122 || kind == 5123 ? 2 : kind == 5125 || kind == 5126 ? 4 : 0;
        const size_t count = size(a["count"]);
        if (w == widths.end() || w->second < width || !one || !count || count > 50'000'000 || a.has("sparse"))
            return false;
        const size_t tight = one * w->second, step = size(at(j["bufferViews"], a["bufferView"])["byteStride"], tight);
        const u8* d = view(a["bufferView"], size(a["byteOffset"]), (count - 1) * std::max(step, tight) + tight);
        if (!d)
            return false;
        const bool norm = a["normalized"].boolean();
        out.resize(count * width);
        for (size_t i = 0; i < count; ++i)
            for (size_t k = 0; k < width; ++k)
            {
                const u8* s = d + i * std::max(step, tight) + k * one;
                const auto get = [&](auto v) { std::memcpy(&v, s, sizeof v); return double(v); };
                double v = 0;
                switch (kind)
                {
                case 5120: v = get(std::int8_t{}) / (norm ? 127 : 1); break;
                case 5121: v = get(u8{}) / (norm ? 255 : 1); break;
                case 5122: v = get(s16{}) / (norm ? 32767 : 1); break;
                case 5123: v = get(u16{}) / (norm ? 65535 : 1); break;
                case 5125: v = get(u32{}); break;
                default: v = get(float{});
                }
                out[i * width + k] = v;
            }
        return true;
    };

    std::vector<std::string> names; // картинки по номерам
    std::set<std::string> taken;
    for (const Json& i : j["images"].items())
    {
        NamedImage k;
        const std::string uri = i["uri"].string();
        std::string root = i.has("name") ? asset_name(i["name"].string()) : uri.empty() || uri.rfind("data:", 0) == 0 ? "" : image_name(unescape(uri));
        if (root.empty() || root == "file")
            root = asset_name(path_utf8(path.stem())) + format("_%zu", names.size());
        k.name = root;
        for (int n = 2; !taken.insert(k.name).second; ++n)
            k.name = root + format("_%d", n);
        if (!uri.empty())
            load_uri(uri, k.file);
        else if (const size_t n = size(at(j["bufferViews"], i["bufferView"])["byteLength"]))
            if (const u8* d = view(i["bufferView"], 0, n))
                k.file.assign(d, d + n);
        names.push_back(k.file.empty() ? "" : k.name);
        if (!k.file.empty())
            images.push_back(std::move(k));
    }
    std::set<std::string> used;
    for (const Json& g : j["materials"].items())
    {
        Material k;
        const Json& t = at(j["textures"], g["pbrMetallicRoughness"]["baseColorTexture"]["index"]);
        const size_t source = size(t["source"], ~size_t(0) >> 1);
        k.texture = source < names.size() ? names[source] : "";
        const std::string alpha = g["alphaMode"].string();
        k.cutout = alpha == "MASK";
        k.blend = alpha == "BLEND";
        k.shader = k.cutout ? "models\\model_aref" : k.blend ? "models\\window" : "models\\model";
        used.insert(k.texture);
        m.materials.push_back(k);
    }
    std::erase_if(images, [&](const NamedImage& i) { return !used.contains(i.name); }); // карты нормалей и прочее движку в таком виде не нужны
    const u32 plain = u32(m.materials.size());
    bool bare_used = false;

    const auto node_matrix = [&](const Json& n)
    {
        Mat o{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        const auto list = [&](const char* key, size_t count, double* to)
        {
            const Json& l = n[key];
            for (size_t i = 0; i < count && l.is(Json::Type::array) && i < l.size(); ++i)
                to[i] = clean(l.items()[i].number(to[i]));
        };
        if (n.has("matrix"))
        {
            list("matrix", 16, o.data());
            return o;
        }
        double t[3]{}, q[4]{ 0, 0, 0, 1 }, s[3]{ 1, 1, 1 };
        list("translation", 3, t);
        list("rotation", 4, q);
        list("scale", 3, s);
        const double x = q[0], y = q[1], z = q[2], w = q[3];
        o = { (1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y + z * w) * s[0], 2 * (x * z - y * w) * s[0], 0, 2 * (x * y - z * w) * s[1], (1 - 2 * (x * x + z * z)) * s[1],
            2 * (y * z + x * w) * s[1], 0, 2 * (x * z + y * w) * s[2], 2 * (y * z - x * w) * s[2], (1 - 2 * (x * x + y * y)) * s[2], 0, t[0], t[1], t[2], 1 };
        return o;
    };
    const auto times = [](const Mat& a, const Mat& b) // a * b, столбцами
    {
        Mat o{};
        for (size_t c = 0; c < 4; ++c)
            for (size_t r = 0; r < 4; ++r)
                for (size_t k = 0; k < 4; ++k)
                    o[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k];
        return o;
    };
    const auto mesh = [&](const Json& g, const Mat& w)
    {
        const double det = w[0] * (w[5] * w[10] - w[6] * w[9]) - w[4] * (w[1] * w[10] - w[2] * w[9]) + w[8] * (w[1] * w[6] - w[2] * w[5]);
        for (const Json& p : g["primitives"].items())
        {
            if (p["mode"].number(4) != 4)
                continue; // линии и точки
            std::vector<double> pos, nor, uv, index;
            const Json& a = p["attributes"];
            if (!numbers(a["POSITION"], 3, pos))
                return false;
            const size_t count = pos.size() / 3;
            if (!numbers(a["NORMAL"], 3, nor) || nor.size() != pos.size())
                nor.clear();
            if (!numbers(a["TEXCOORD_0"], 2, uv) || uv.size() != count * 2)
                uv.assign(count * 2, 0);
            if (!p.has("indices"))
                for (size_t i = 0; i < count; ++i)
                    index.push_back(double(i));
            else if (!numbers(p["indices"], 1, index))
                return false;
            Part q;
            const size_t material = size(p["material"], ~size_t(0) >> 1);
            q.material = material < plain ? u32(material) : plain;
            bare_used = bare_used || q.material == plain;
            q.base = u32(m.vertices.size());
            q.first = u32(m.indices.size());
            for (size_t i = 0; i < count; ++i)
            {
                Vertex v{};
                const double *s = &pos[i * 3];
                for (size_t k = 0; k < 3; ++k)
                    v.p[k] = clean((s[0] * w[k] + s[1] * w[4 + k] + s[2] * w[8 + k] + w[12 + k]) * (k == 2 ? -1 : 1)); // в игре тройка осей левая
                if (!nor.empty())
                {
                    // Обратная транспонированная: при неравном масштабе нормаль иначе уходит вбок.
                    const double* n = &nor[i * 3];
                    double o[3];
                    const double c00 = w[5] * w[10] - w[9] * w[6], c01 = w[9] * w[2] - w[1] * w[10], c02 = w[1] * w[6] - w[5] * w[2];
                    const double c10 = w[8] * w[6] - w[4] * w[10], c11 = w[0] * w[10] - w[8] * w[2], c12 = w[4] * w[2] - w[0] * w[6];
                    const double c20 = w[4] * w[9] - w[8] * w[5], c21 = w[8] * w[1] - w[0] * w[9], c22 = w[0] * w[5] - w[4] * w[1];
                    o[0] = c00 * n[0] + c01 * n[1] + c02 * n[2];
                    o[1] = c10 * n[0] + c11 * n[1] + c12 * n[2];
                    o[2] = c20 * n[0] + c21 * n[1] + c22 * n[2];
                    const double l = std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]) * (det < 0 ? -1 : 1);
                    for (size_t k = 0; k < 3; ++k)
                        v.n[k] = l != 0 ? clean(o[k] / l * (k == 2 ? -1 : 1)) : 0.f;
                }
                v.uv[0] = clean(uv[i * 2]);
                v.uv[1] = clean(uv[i * 2 + 1]);
                m.vertices.push_back(v);
            }
            for (size_t i = 0; i + 2 < index.size(); i += 3)
            {
                u32 t[3];
                for (size_t k = 0; k < 3; ++k)
                {
                    if (!(index[i + k] < double(count)))
                        return false;
                    t[k] = u32(index[i + k]);
                }
                if (det >= 0) // зеркало по Z выворачивает грани; если узел и сам зеркальный, они уже на месте
                    std::swap(t[1], t[2]);
                m.indices.insert(m.indices.end(), t, t + 3);
            }
            q.count = u32(m.indices.size()) - q.first;
            if (!q.count)
                continue;
            if (nor.empty())
                make_normals(m, q, u32(count));
            m.parts.push_back(q);
        }
        return true;
    };
    std::vector<std::pair<size_t, Mat>> queue;
    const Mat one{ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
    const std::vector<Json>& nodes = j["nodes"].items();
    if (const Json& s = at(j["scenes"], j.has("scene") ? j["scene"] : Json(0)); s.has("nodes"))
        for (const Json& n : s["nodes"].items())
            queue.emplace_back(size(n), one);
    else
        for (size_t i = 0; i < nodes.size(); ++i)
            queue.emplace_back(i, one);
    for (size_t i = 0; i < queue.size() && i < 100000; ++i)
    {
        const auto [id, up] = queue[i];
        if (id >= nodes.size())
            continue;
        const Json& n = nodes[id];
        const Mat w = times(up, node_matrix(n));
        if (n.has("mesh") && !mesh(at(j["meshes"], n["mesh"]), w))
        {
            error = "сетка «" + at(j["meshes"], n["mesh"])["name"].string() + "» не читается";
            return false;
        }
        for (const Json& c : n["children"].items())
            queue.emplace_back(size(c), w);
    }
    if (bare_used)
    {
        Material k;
        k.shader = "models\\model";
        m.materials.push_back(k);
    }
    finish(m, "glTF");
    if (m.parts.empty())
        error = "в файле нет моделей";
    return !m.parts.empty();
}

// ---------------------------------------------------------------------------------------------------- OGF

namespace
{
struct Writer
{
    bytes out;
    template <typename T>
    void put(const T& v) { raw(&v, sizeof v); }
    void raw(const void* p, size_t n) { out.insert(out.end(), static_cast<const u8*>(p), static_cast<const u8*>(p) + n); }
    void text(const std::string& s) { raw(s.c_str(), s.size() + 1); }
    void floats(std::initializer_list<float> l) { for (const float f : l) put(f); }
    void chunk(u32 id, const bytes& body) { put(id); put(u32(body.size())); raw(body.data(), body.size()); }
};

void header(Writer& w, u8 type, const Box& b)
{
    Writer h;
    h.put(u8(4));
    h.put(type);
    h.put(u16(0));
    h.raw(b.min, 12);
    h.raw(b.max, 12);
    float r = 0;
    for (int i = 0; i < 3; ++i)
    {
        h.put((b.min[i] + b.max[i]) / 2);
        r += (b.max[i] - b.min[i]) * (b.max[i] - b.min[i]) / 4;
    }
    h.put(std::sqrt(r));
    w.chunk(1, h.out);
}
} // namespace

bool save_ogf(const fs::path& path, const Model& source, const ImportOptions& o, std::string& error)
{
    // Номера вершин в файле -- 16 бит: большая сетка делится на части.
    struct Piece { u32 material; std::vector<Vertex> v; std::vector<u16> i; Box box; };
    std::vector<Piece> pieces;
    Box all;
    for (const Part& p : source.parts)
    {
        std::map<u32, u16> seen;
        pieces.push_back({ p.material, {}, {}, {} });
        for (u32 t = 0; t + 2 < p.count; t += 3)
        {
            if (pieces.back().v.size() > 65000)
            {
                pieces.push_back({ p.material, {}, {}, {} });
                seen.clear();
            }
            Piece& q = pieces.back();
            for (u32 k = 0; k < 3; ++k)
            {
                const u32 id = p.base + source.indices[p.first + t + k];
                const auto [it, fresh] = seen.emplace(id, u16(q.v.size()));
                if (fresh)
                {
                    Vertex v = source.vertices[id];
                    for (float& f : v.p)
                        f *= o.scale;
                    q.v.push_back(v);
                    q.box.add(v.p);
                    all.add(v.p);
                }
                q.i.push_back(it->second);
            }
        }
    }
    std::erase_if(pieces, [](const Piece& q) { return q.i.empty(); });
    if (pieces.empty())
    {
        error = "в модели нет граней";
        return false;
    }
    Writer list;
    for (size_t n = 0; n < pieces.size(); ++n)
    {
        const Piece& q = pieces[n];
        const Material& k = source.materials[q.material];
        Writer w, t, v, x;
        header(w, o.physics ? 5 : 0, q.box);
        t.text(k.texture);
        t.text(k.shader);
        w.chunk(2, t.out);
        v.put(u32(o.physics ? 0x12071980 : 0x112));
        v.put(u32(q.v.size()));
        std::vector<std::array<float, 6>> tangent(o.physics ? q.v.size() : 0);
        for (size_t i = 0; i + 2 < q.i.size() && o.physics; i += 3)
        {
            const Vertex &a = q.v[q.i[i]], &b = q.v[q.i[i + 1]], &c = q.v[q.i[i + 2]];
            const float u1 = b.uv[0] - a.uv[0], v1 = b.uv[1] - a.uv[1], u2 = c.uv[0] - a.uv[0], v2 = c.uv[1] - a.uv[1], r = u1 * v2 - u2 * v1;
            if (std::fabs(r) < 1e-12f)
                continue;
            for (size_t s = 0; s < 3; ++s)
                for (size_t d = 0; d < 3; ++d)
                {
                    const float e = b.p[d] - a.p[d], f = c.p[d] - a.p[d];
                    tangent[q.i[i + s]][d] += (e * v2 - f * v1) / r;
                    tangent[q.i[i + s]][3 + d] += (f * u1 - e * u2) / r;
                }
        }
        for (size_t i = 0; i < q.v.size(); ++i)
        {
            const Vertex& s = q.v[i];
            v.raw(s.p, 12);
            v.raw(s.n, 12);
            if (o.physics)
            {
                float* a = tangent[i].data();
                for (size_t e = 0; e < 2; ++e, a += 3)
                {
                    const float l = std::sqrt(a[0] * a[0] + a[1] * a[1] + a[2] * a[2]);
                    if (l > 0)
                        for (size_t d = 0; d < 3; ++d)
                            a[d] /= l;
                    else // без развёртки -- любое направление поперёк нормали
                        a[std::fabs(s.n[e]) < 0.7f ? e : 2] = 1;
                }
                v.raw(tangent[i].data(), 24);
            }
            v.raw(s.uv, 8);
            if (o.physics)
                v.put(u32(0)); // кость
        }
        w.chunk(3, v.out);
        x.put(u32(q.i.size()));
        x.raw(q.i.data(), q.i.size() * 2);
        w.chunk(4, x.out);
        if (pieces.size() == 1 && !o.physics)
        {
            return write_file(path, w.out, error);
        }
        list.chunk(u32(n), w.out);
    }
    Writer w;
    header(w, o.physics ? 10 : 1, all);
    w.chunk(9, list.out);
    if (o.physics)
    {
        float c[3], h[3];
        for (int i = 0; i < 3; ++i)
        {
            c[i] = (all.min[i] + all.max[i]) / 2;
            h[i] = std::max((all.max[i] - all.min[i]) / 2, 0.01f);
        }
        const auto box = [&](Writer& b) { b.floats({ 1, 0, 0, 0, 1, 0, 0, 0, 1, c[0], c[1], c[2], h[0], h[1], h[2] }); };
        Writer names, ik;
        names.put(u32(1));
        names.text("link");
        names.text("");
        box(names);
        w.chunk(13, names.out);
        ik.put(u32(1));
        ik.text(utf8_to_cp1251(o.material));
        ik.put(u16(1)); // ящик
        ik.put(u16(0));
        box(ik);
        ik.floats({ c[0], c[1], c[2], std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]) });
        ik.floats({ c[0], c[1], c[2], 0, 1, 0, h[1] * 2, std::max(h[0], h[2]) });
        ik.put(u32(0)); // сустав жёсткий
        for (int i = 0; i < 3; ++i)
            ik.floats({ 0, 0, 1, 1 });
        ik.floats({ 1, 1 });
        ik.put(u32(0));
        ik.floats({ 0, 0, 0 });
        ik.floats({ 0, 0, 0, 0, 0, 0 }); // место кости
        ik.floats({ std::max(o.mass, 0.01f), c[0], c[1], c[2] });
        w.chunk(16, ik.out);
    }
    return write_file(path, w.out, error);
}

// ---------------------------------------------------------------------------------------------------- файл в проект

// Что не читаем сами (WebP, TIFF, редкие виды PNG), то переводит ffmpeg.
static bool any_image(const bytes& file, Image& out, std::string& error)
{
    if (load_image(file, out, error))
        return true;
    bytes png;
    std::string why;
    return make_png(file, png, why) ? load_image(png, out, error) : (error = why, false);
}

bool import_file(const fs::path& source, const fs::path& gamedata, const ImportOptions& o, std::vector<std::string>& made, std::string& error)
{
    const std::string file = path_utf8(source.filename()), ext = file_ext(file), name = asset_name(file.substr(0, file.size() - ext.size()));
    std::string sub = game_path(o.folder);
    while (!sub.empty() && sub.back() == '\\')
        sub.pop_back();
    if (sub.find("..") != std::string::npos || sub.find(':') != std::string::npos || (!sub.empty() && sub[0] == '\\'))
    {
        error = "подпапка задаётся внутри проекта: " + o.folder;
        return false;
    }
    if (!sub.empty())
        sub += '\\';
    const auto put = [&](const std::string& where, const auto& data)
    {
        std::string disk = where;
        std::replace(disk.begin(), disk.end(), '\\', '/');
        if (!write_file(gamedata / utf8_path(disk), data.data(), data.size(), error))
            return false;
        made.push_back(where);
        return true;
    };
    bytes data;
    if (!read_file(source, data))
    {
        error = "не читается " + path_utf8(source);
        return false;
    }
    const ImportKind kind = import_kind(file);
    if (kind == ImportKind::picture)
    {
        Image image;
        bytes png;
        const bool own = ext == ".png" || ext == ".tga" || ext == ".jpg" || ext == ".jpeg";
        if (!(own ? any_image(data, image, error) : make_png(source, png, error, o.cancel) && load_image(png, image, error)))
        {
            error = file + ": " + error;
            return false;
        }
        return put("textures\\" + sub + name + ".dds", make_dds(std::move(image)));
    }
    if (kind == ImportKind::sound)
    {
        // Готовый Vorbis не пережимаем, только дописываем метку движка.
        if (!(ext == ".ogg" && tag_sound(data, o.sound.distance)) && !make_sound(source, o.sound, data, error, o.cancel))
        {
            error = file + ": " + error;
            return false;
        }
        return put("sounds\\" + sub + name + ".ogg", data);
    }
    if (kind == ImportKind::video)
    {
        Movie v;
        Image poster;
        if (!make_movie(source, o.sound, v, error, o.cancel) || (!v.poster.empty() && !load_image(v.poster, poster, error)))
        {
            error = file + ": " + error;
            return false;
        }
        const std::string to = "textures\\" + sub + name, mark = "; Ролик для предметов: движок отдаёт его цвета готовыми (RGB).\r\n";
        return (v.sound.empty() || put("sounds\\" + sub + name + ".ogg", v.sound)) &&
            (v.mp4.empty() || (put(to + ".mp4", v.mp4) && put(to + ".ogm", v.ogm) && put(to + ".video", utf8_to_cp1251(mark)) && put(to + ".dds", make_dds(std::move(poster)))));
    }
    if (kind == ImportKind::model)
    {
        Model m;
        std::vector<NamedImage> images;
        const auto blender = [&]
        {
            Model again;
            TempFolder temp;
            images.clear();
            const bool ok = make_obj(source, temp.folder, error, o.cancel) && load_obj(temp.folder / "model.obj", again, images, error);
            m = std::move(again);
            return ok;
        };
        const bool gltf = ext == ".glb" || ext == ".gltf";
        bool ok = ext == ".obj" ? load_obj(source, m, images, error) : gltf ? load_gltf(source, m, images, error) : blender();
        if (const std::string why = error; !ok && gltf) // например, сжатая геометрия: её разберёт Blender
        {
            error.clear();
            ok = blender();
            if (!ok)
                error = why + "; " + error;
        }
        if (!ok)
        {
            error = file + ": " + error;
            return false;
        }
        std::set<std::string> good;
        for (const NamedImage& i : images)
        {
            Image image;
            std::string why;
            if (!any_image(i.file, image, why))
            {
                error = file + ", картинка " + i.name + ": " + why;
                return false;
            }
            if (!put("textures\\" + sub + i.name + ".dds", make_dds(std::move(image))))
                return false;
            good.insert(i.name);
        }
        for (Material& k : m.materials)
            k.texture = good.contains(k.texture) ? sub + k.texture : "";
        const std::string where = "meshes\\" + sub + name + ".ogf";
        std::string disk = where;
        std::replace(disk.begin(), disk.end(), '\\', '/');
        if (!save_ogf(gamedata / utf8_path(disk), m, o, error))
            return false;
        made.push_back(where);
        return true;
    }
    static const std::map<std::string, std::string> folders{ { ".dds", "textures" }, { ".ogf", "meshes" }, { ".ltx", "configs" }, { ".xml", "configs" },
        { ".script", "scripts" } };
    const auto f = folders.find(ext);
    if (f == folders.end())
    {
        error = file + ": такой файл не ввезти. Можно " + import_formats();
        return false;
    }
    return put(f->second + "\\" + sub + name + ext, data);
}
} // namespace xrsdk
