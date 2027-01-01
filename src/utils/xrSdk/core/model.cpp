#include "model.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace xrsdk
{
namespace
{
enum Kind : u8 { normal, hierarchy, progressive, skeleton_anim, skeleton_pm, skeleton_st, lod, tree_st, particle_effect, particle_group,
    skeleton_rigid, tree_pm };
enum Chunk : u32 { c_header = 1, c_texture = 2, c_vertices = 3, c_indices = 4, c_swi = 6, c_children = 9, c_children_link = 10, c_lod = 11,
    c_tree = 12, c_bones = 13, c_motions = 14, c_params = 15, c_ik = 16, c_user = 17, c_desc = 18, c_refs = 19, c_swi_link = 20,
    c_geometry = 21, c_refs2 = 24 };

void look(Material& m)
{
    const std::string s = lower(m.shader);
    const auto has = [&](const char* k) { return s.find(k) != std::string::npos; };
    m.cutout = has("aref") || has("trans") || has("detail") || has("tree") || has("branch") || has("lod") || has("_atest");
    m.blend = has("glass") || has("water") || has("effects\\") || has("blend") || has("lightplanes") || has("glow") || has("lplanes");
    if (m.blend)
        m.cutout = false;
}

u32 material(Model& m, const std::string& texture, const std::string& shader)
{
    for (size_t i = m.materials.size(); i-- > 0;)
        if (m.materials[i].texture == texture && m.materials[i].shader == shader)
            return u32(i);
    Material n;
    n.texture = texture;
    n.shader = shader;
    look(n);
    m.materials.push_back(n);
    return u32(m.materials.size() - 1);
}

void transform(const std::array<float, 16>& m, const float* p, float* o)
{
    for (int i = 0; i < 3; ++i)
        o[i] = p[0] * m[size_t(i)] + p[1] * m[size_t(4 + i)] + p[2] * m[size_t(8 + i)] + m[size_t(12 + i)];
}

bool read_vertices(Reader r, Model& m, std::string& error)
{
    const u32 type = r.get<u32>(), count = r.get<u32>();
    struct Layout { size_t step, p, n, uv; };
    Layout l{};
    switch (type)
    {
    case 0x12071980: case 1: l = { 60, 0, 12, 48 }; break;      // P N T B uv кость
    case 2 * 0x12071980: case 2: l = { 64, 4, 16, 56 }; break;  // 2 кости, P N T B, вес, uv
    case 4u * 0x12071980: case 3: l = { 70, 6, 18, 62 }; break; // 3 кости
    case 5u * 0x12071980: case 4: l = { 76, 8, 20, 68 }; break; // 4 кости
    case 0x112: l = { 32, 0, 12, 24 }; break;                   // обычная: P N uv
    default:
        error = format("неизвестный формат вершин %x", type);
        return false;
    }
    if (r.left() / l.step < count)
    {
        error = "вершины обрезаны";
        return false;
    }
    const size_t at = m.vertices.size();
    m.vertices.resize(at + count);
    for (u32 i = 0; i < count; ++i)
    {
        const u8* s = r.skip(l.step);
        Vertex& v = m.vertices[at + i];
        std::memcpy(v.p, s + l.p, 12);
        std::memcpy(v.n, s + l.n, 12);
        std::memcpy(v.uv, s + l.uv, 8);
    }
    return true;
}

bool visual(Reader r, Model& m, std::string& error, int depth)
{
    Reader c;
    if (depth > 8 || !r.chunk(c_header, c))
    {
        error = "нет заголовка, это не OGF";
        return false;
    }
    const u8 version = c.get<u8>(), type = c.get<u8>();
    if (version != 4 && version != 3)
    {
        error = format("версия OGF %u не поддерживается", version);
        return false;
    }
    if (!depth)
    {
        static const char* const kinds[] = { "статичная", "составная", "с упрощением вдали", "скелет с анимацией", "часть скелета",
            "часть скелета", "LOD", "дерево", "эффект", "группа эффектов", "скелет без анимации", "дерево" };
        m.kind = type < 12 ? kinds[type] : format("вид %u", type);
    }
    Reader list;
    if (r.chunk(c_children, list))
    {
        u32 id;
        for (Reader child; list.next_chunk(id, child);)
            if (!visual(child, m, error, depth + 1))
                return false;
        return true;
    }
    std::string texture, shader;
    if (r.chunk(c_texture, c))
    {
        texture = game_path(c.text());
        shader = c.text();
    }
    Reader v, ix;
    if (!r.chunk(c_vertices, v) || !r.chunk(c_indices, ix))
        return true; // пустая часть
    Part part;
    part.material = material(m, texture, shader);
    part.base = u32(m.vertices.size());
    part.first = u32(m.indices.size());
    if (!read_vertices(v, m, error))
        return false;
    const u32 total = ix.get<u32>();
    const u8* data = ix.skip(size_t(total) * 2);
    if (!data)
    {
        error = "индексы обрезаны";
        return false;
    }
    u32 from = 0, count = total;
    if (r.chunk(c_swi, c)) // упрощения вдали: первое окно -- полная модель
    {
        c.skip(16);
        if (c.get<u32>())
        {
            const u32 offset = c.get<u32>();
            const u16 tris = c.get<u16>();
            if (c.ok && u64(offset) + u32(tris) * 3 <= total)
            {
                from = offset;
                count = u32(tris) * 3;
            }
        }
    }
    const u32 vertices = u32(m.vertices.size()) - part.base;
    for (u32 i = 0; i < count; ++i)
    {
        u16 k;
        std::memcpy(&k, data + size_t(from + i) * 2, 2);
        if (k >= vertices)
        {
            error = "индекс указывает мимо вершин";
            return false;
        }
        m.indices.push_back(k);
        part.box.add(m.vertices[part.base + k].p);
    }
    part.count = count;
    if (count)
        m.parts.push_back(part);
    return true;
}

// Поза привязки: у каждой кости поворот и сдвиг относительно родителя.
void place_bones(Model& m, Reader ik)
{
    struct Pose { float rotation[3], offset[3]; };
    std::vector<Pose> pose(m.bones.size());
    for (Pose& p : pose)
    {
        const u32 version = ik.get<u32>();
        ik.text();                            // материал
        m.solid = ik.get<u16>() != 0 || m.solid; // форма: вид (0 -- нет), флаги, ящик, шар, цилиндр
        ik.skip(2 + 60 + 16 + 32);
        ik.skip(4 + 3 * 16 + 8);              // сустав: вид, пределы по трём осям, пружина и гашение
        ik.skip(4 + 4 + 4);                   // флаги, сила и момент разрыва
        if (version > 0)
            ik.skip(4);                       // трение
        std::memset(&p, 0, sizeof p);
        if (const u8* d = ik.skip(24))
            std::memcpy(&p, d, 24);
        ik.skip(4 + 12);                      // масса и её центр
        if (!ik.ok)
            return;
    }
    std::vector<std::array<float, 16>> world(m.bones.size());
    std::vector<char> ready(m.bones.size(), 0);
    for (size_t pass = 0; pass < m.bones.size(); ++pass)
    {
        bool moved = false;
        for (size_t i = 0; i < m.bones.size(); ++i)
        {
            const int up = m.bones[i].up;
            if (ready[i] || (up >= 0 && !ready[size_t(up)]))
                continue;
            // Fmatrix::setXYZi: поворот по осям X, Y, Z с обратными знаками.
            const float* a = pose[i].rotation;
            const float sh = std::sin(-a[1]), ch = std::cos(-a[1]), sp = std::sin(-a[0]), cp = std::cos(-a[0]), sb = std::sin(-a[2]), cb = std::cos(-a[2]);
            const float cc = ch * cb, cs = ch * sb, sc = sh * cb, ss = sh * sb;
            const std::array<float, 16> l = { cc - sp * ss, -cp * sb, sp * cs + sc, 0, sp * sc + cs, cp * cb, ss - sp * cc, 0, -cp * sh, sp, cp * ch, 0,
                pose[i].offset[0], pose[i].offset[1], pose[i].offset[2], 1 };
            if (up < 0)
                world[i] = l;
            else
            {
                const auto& p = world[size_t(up)];
                for (size_t row = 0; row < 4; ++row)
                    for (size_t col = 0; col < 4; ++col)
                        world[i][row * 4 + col] = l[row * 4] * p[col] + l[row * 4 + 1] * p[4 + col] + l[row * 4 + 2] * p[8 + col] + l[row * 4 + 3] * p[12 + col];
            }
            ready[i] = 1;
            moved = true;
            std::memcpy(m.bones[i].position, &world[i][12], 12);
            m.bones[i].placed = true;
        }
        if (!moved)
            break;
    }
}
} // namespace

u32 Model::triangles() const
{
    u64 n = 0;
    for (const Part& p : parts)
        n += p.count / 3;
    return u32(n);
}

bool load_ogf(const bytes& file, Model& m, std::string& error)
{
    m = {};
    const Reader r(file);
    if (!visual(r, m, error, 0))
        return false;
    Reader c;
    if (r.chunk(c_bones, c))
    {
        const u32 n = c.get<u32>();
        for (u32 i = 0; i < n && c.ok && i < 1024; ++i)
        {
            Bone b;
            b.name = cp1251_to_utf8(c.text());
            b.parent = cp1251_to_utf8(c.text());
            c.skip(60);
            m.bones.push_back(b);
        }
        for (Bone& b : m.bones)
            for (size_t i = 0; i < m.bones.size(); ++i)
                if (!b.parent.empty() && m.bones[i].name == b.parent)
                    b.up = int(i);
        if (r.chunk(c_ik, c))
            place_bones(m, c);
    }
    if (r.chunk(c_motions, c))
    {
        u32 id;
        for (Reader one; c.next_chunk(id, one);)
            if (id)
                m.motions.push_back(cp1251_to_utf8(one.text()));
    }
    if (r.chunk(c_refs2, c))
    {
        const u32 n = c.get<u32>();
        for (u32 i = 0; i < n && c.ok; ++i)
            m.motion_refs.push_back(cp1251_to_utf8(c.text()));
    }
    else if (r.chunk(c_refs, c))
    {
        std::string one;
        for (const char ch : c.text() + ",")
            if (ch == ',')
            {
                if (!trim(one).empty())
                    m.motion_refs.push_back(cp1251_to_utf8(trim(one)));
                one.clear();
            }
            else
                one += ch;
    }
    if (r.chunk(c_user, c))
        m.user_data = cp1251_to_utf8(c.text());
    if (r.chunk(c_desc, c))
    {
        m.source = cp1251_to_utf8(c.text());
        c.text();
        c.get<u32>();
        m.author = cp1251_to_utf8(c.text());
    }
    for (const Part& p : m.parts)
    {
        m.box.add(p.box.min);
        m.box.add(p.box.max);
    }
    if (m.parts.empty())
    {
        error = "в модели нет видимых частей";
        return false;
    }
    return true;
}

bool load_level(const LevelPaths& in, Model& m, std::string& error)
{
    m = {};
    m.kind = "уровень";
    const Reader level(in.level), geom(in.geom);
    Reader c;

    std::vector<std::pair<std::string, std::string>> shaders; // шейдер, текстура
    if (!level.chunk(2, c))
    {
        error = "в файле level нет списка материалов";
        return false;
    }
    const u32 shader_count = c.get<u32>();
    for (u32 i = 0; i < shader_count && c.ok; ++i)
    {
        const std::string s = c.text();
        const size_t slash = s.find('/');
        std::string texture = slash == std::string::npos ? std::string() : s.substr(slash + 1);
        texture = texture.substr(0, texture.find(','));
        shaders.emplace_back(s.substr(0, slash), game_path(texture));
    }

    // Вершины: раскладка каждого буфера описана в файле (D3DVERTEXELEMENT9).
    struct Buffer { u32 base = 0, count = 0; bool tree = false; };
    std::vector<Buffer> vb;
    std::vector<std::pair<u32, u32>> ib; // начало в indices, сколько
    if (!geom.chunk(9, c))
    {
        error = "в level.geom нет вершин";
        return false;
    }
    const u32 vb_count = c.get<u32>();
    for (u32 b = 0; b < vb_count && c.ok; ++b)
    {
        struct Element { u16 stream, offset; u8 type, method, usage, index; };
        static_assert(sizeof(Element) == 8);
        static const u8 sizes[] = { 4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8 };
        int p = -1, n = -1, uv = -1, t = -1, bi = -1, uv_type = 0;
        size_t step = 0;
        for (Element e = c.get<Element>(); c.ok && e.stream != 0xFF; e = c.get<Element>())
        {
            step = std::max<size_t>(step, e.offset + (e.type < sizeof sizes ? sizes[e.type] : 0));
            if (e.usage == 0) p = e.offset;
            else if (e.usage == 3) n = e.offset;
            else if (e.usage == 6) t = e.offset;
            else if (e.usage == 7) bi = e.offset;
            else if (e.usage == 5 && e.index == 0) { uv = e.offset; uv_type = e.type; }
        }
        const u32 count = c.get<u32>();
        if (!c.ok || p < 0 || !step || c.left() / step < count)
        {
            error = "вершины уровня обрезаны";
            return false;
        }
        Buffer buffer{ u32(m.vertices.size()), count, uv_type == 7 };
        m.vertices.resize(m.vertices.size() + count);
        for (u32 i = 0; i < count; ++i)
        {
            const u8* s = c.skip(step);
            Vertex& v = m.vertices[buffer.base + i];
            std::memcpy(v.p, s + p, 12);
            if (n >= 0) // D3DCOLOR: в памяти B G R A
                for (int k = 0; k < 3; ++k)
                    v.n[k] = float(s[n + 2 - k]) / 127.5f - 1.f;
            if (uv < 0)
                continue;
            if (uv_type == 1)
                std::memcpy(v.uv, s + uv, 8);
            else
            {
                s16 q[2];
                std::memcpy(q, s + uv, 4);
                const float scale = buffer.tree ? 1.f / 2048 : 1.f / 1024;
                const float du = !buffer.tree && t >= 0 ? float(s[t + 3]) / 255 : 0, dv = !buffer.tree && bi >= 0 ? float(s[bi + 3]) / 255 : 0;
                v.uv[0] = (float(q[0]) + du) * scale;
                v.uv[1] = (float(q[1]) + dv) * scale;
            }
        }
        vb.push_back(buffer);
    }
    if (!geom.chunk(10, c))
    {
        error = "в level.geom нет индексов";
        return false;
    }
    const u32 ib_count = c.get<u32>();
    for (u32 b = 0; b < ib_count && c.ok; ++b)
    {
        const u32 count = c.get<u32>();
        const u8* s = c.skip(size_t(count) * 2);
        if (!s)
        {
            error = "индексы уровня обрезаны";
            return false;
        }
        const size_t at = m.indices.size();
        m.indices.resize(at + count);
        for (u32 i = 0; i < count; ++i)
        {
            u16 k;
            std::memcpy(&k, s + size_t(i) * 2, 2);
            m.indices[at + i] = k;
        }
        ib.emplace_back(u32(at), count);
    }
    struct Window { u32 offset = 0; u16 tris = 0, verts = 0; };
    std::vector<Window> swi; // от каждого набора упрощений нужно только полное
    if (geom.chunk(11, c))
    {
        const u32 n = c.get<u32>();
        for (u32 i = 0; i < n && c.ok; ++i)
        {
            c.skip(16);
            const u32 k = c.get<u32>();
            Window w;
            for (u32 j = 0; j < k && c.ok; ++j)
            {
                const Window one = c.get<Window>();
                if (!j)
                    w = one;
            }
            swi.push_back(w);
        }
    }

    Reader visuals;
    if (!level.chunk(3, visuals))
    {
        error = "в файле level нет кусков мира";
        return false;
    }
    u32 id;
    for (Reader v; visuals.next_chunk(id, v);)
    {
        if (!v.chunk(c_header, c))
            continue;
        c.get<u8>();
        const u8 type = c.get<u8>();
        const u16 shader = c.get<u16>();
        if (type != normal && type != progressive && type != tree_st && type != tree_pm)
            continue; // составные куски и LOD: их части есть в списке сами по себе
        Reader g;
        if (!v.chunk(c_geometry, g))
            continue;
        const u32 vb_id = g.get<u32>(), v_base = g.get<u32>(), v_count = g.get<u32>(), ib_id = g.get<u32>();
        u32 i_base = g.get<u32>(), i_count = g.get<u32>();
        if (!g.ok || vb_id >= vb.size() || ib_id >= ib.size() || u64(v_base) + v_count > vb[vb_id].count)
            continue;
        if (type == progressive && v.chunk(c_swi, c))
        {
            c.skip(16);
            if (c.get<u32>())
            {
                i_base += c.get<u32>();
                i_count = u32(c.get<u16>()) * 3;
            }
        }
        else if (type == tree_pm && v.chunk(c_swi_link, c))
        {
            const u32 k = c.get<u32>();
            if (k < swi.size())
            {
                i_base += swi[k].offset;
                i_count = u32(swi[k].tris) * 3;
            }
        }
        if (!i_count || u64(i_base) + i_count > ib[ib_id].second)
            continue;
        Part part;
        part.first = ib[ib_id].first + i_base;
        part.count = i_count;
        part.base = vb[vb_id].base + v_base;
        bool good = true;
        for (u32 i = 0; i < i_count && good; ++i)
            good = m.indices[part.first + i] < v_count;
        if (!good)
            continue;
        static const std::pair<std::string, std::string> none;
        const auto& s = shader < shaders.size() ? shaders[shader] : none;
        part.material = material(m, s.second, s.first);
        if (type == tree_st || type == tree_pm)
        {
            if (!v.chunk(c_tree, c))
                continue;
            m.matrices.push_back(c.get<std::array<float, 16>>());
            part.matrix = int(m.matrices.size() - 1);
            m.materials[part.material].cutout = m.materials[part.material].cutout || !m.materials[part.material].blend;
        }
        for (u32 i = 0; i < i_count; ++i)
        {
            const float* q = m.vertices[part.base + m.indices[part.first + i]].p;
            float world[3];
            if (part.matrix >= 0)
                transform(m.matrices.back(), q, world);
            else
                std::memcpy(world, q, 12);
            part.box.add(world);
        }
        m.box.add(part.box.min);
        m.box.add(part.box.max);
        m.parts.push_back(part);
    }
    if (m.parts.empty())
    {
        error = "в уровне не нашлось геометрии";
        return false;
    }
    return true;
}

bool save_obj(const fs::path& path, const Model& m, const std::string& textures, std::string& error)
{
    std::string obj = "# xrSdk\n", mtl = "# xrSdk\n";
    fs::path mtl_path = path;
    mtl_path.replace_extension(".mtl");
    obj += "mtllib " + path_utf8(mtl_path.filename()) + "\n";
    for (size_t i = 0; i < m.materials.size(); ++i)
    {
        mtl += format("newmtl m%zu\nKd 1 1 1\n", i);
        if (!m.materials[i].texture.empty())
        {
            std::string t = m.materials[i].texture;
            for (char& c : t)
                c = c == '\\' ? '/' : c;
            mtl += "# " + m.materials[i].shader + "\nmap_Kd " + textures + t + ".png\n";
        }
    }
    u32 at = 1;
    for (size_t k = 0; k < m.parts.size(); ++k)
    {
        const Part& p = m.parts[k];
        u32 top = 0;
        for (u32 i = 0; i < p.count; ++i)
            top = std::max(top, m.indices[p.first + i] + 1);
        for (u32 i = 0; i < top; ++i)
        {
            const Vertex& v = m.vertices[p.base + i];
            float w[3] = { v.p[0], v.p[1], v.p[2] };
            if (p.matrix >= 0)
                transform(m.matrices[size_t(p.matrix)], v.p, w);
            // В игре тройка осей левая, в OBJ правая: Z с обратным знаком.
            obj += format("v %.5f %.5f %.5f\nvt %.5f %.5f\nvn %.4f %.4f %.4f\n", w[0], w[1], -w[2], v.uv[0], 1 - v.uv[1], v.n[0], v.n[1], -v.n[2]);
        }
        obj += format("g part%zu\nusemtl m%u\n", k, p.material);
        for (u32 i = 0; i + 2 < p.count; i += 3)
        {
            const u32 a = at + m.indices[p.first + i], b = at + m.indices[p.first + i + 1], c = at + m.indices[p.first + i + 2];
            obj += format("f %u/%u/%u %u/%u/%u %u/%u/%u\n", a, a, a, c, c, c, b, b, b); // и обход граней в обратную сторону
        }
        at += top;
    }
    return write_file(path, obj.data(), obj.size(), error) && write_file(mtl_path, mtl.data(), mtl.size(), error);
}
} // namespace xrsdk
