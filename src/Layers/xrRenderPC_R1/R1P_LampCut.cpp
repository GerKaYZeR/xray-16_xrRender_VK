#include "stdafx.h"

#include "R1P_LampCut.h"
#include "Layers/xrRender/FVisual.h"

// Лампа R1 рисует мир заново поверх кадра, а куски уровня большие: лампа с дальностью в метр перебирала 78 тысяч треугольников
// ради двух десятков. Для неподвижной лампы здесь один раз собираются только те треугольники уровня, до которых она достаёт и
// которые повёрнуты к ней: полушарие вместо шара. Шейдер гасит свет там, где нормаль вершины отвёрнута от лампы
// (r1p_grazing), поэтому на картинку отбор не влияет.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr float MARGIN = 0.25f; // лампа может качаться в этих пределах
constexpr float STEADY = 0.5f; // столько секунд стоит -- можно собирать
constexpr u32 FRAME_BUDGET = 120000; // индексов за кадр: у входа в посёлок ламп сразу десятки
constexpr u32 LIFETIME = 1800; // кадров без лампы -- и списки освобождаются
} // namespace

void r1p_lamp_cut::add_vertices(u32 id, const void* data, u32 count, u32 stride)
{
    if (vertices.size() <= id)
        vertices.resize(id + 1);
    auto& to = vertices[id];
    to.resize(count);
    const u8* from = static_cast<const u8*>(data);
    for (u32 i = 0; i < count; ++i, from += stride)
        CopyMemory(&to[i], from, sizeof(vertex)); // место, затем нормаль -- начало любой вершины уровня
}

void r1p_lamp_cut::add_indices(u32 id, const u16* data, u32 count)
{
    if (indices.size() <= id)
        indices.resize(id + 1);
    indices[id].assign(data, data + count);
}

void r1p_lamp_cut::clear()
{
    lamps.clear();
    current = nullptr;
}

void r1p_lamp_cut::unload()
{
    clear();
    vertices.clear();
    indices.clear();
    vertices.shrink_to_fit();
    indices.shrink_to_fit();
}

void r1p_lamp_cut::begin(const light& L)
{
    current = nullptr;
    if (!ps_r1p || !ps_r1p_lamp_cut || vertices.empty() || indices.empty())
        return;
    if (frame != Device.dwFrame)
    {
        frame = Device.dwFrame;
        budget = FRAME_BUDGET;
        if (frame % 600 == 0)
        {
            for (auto it = lamps.begin(); it != lamps.end();)
                it = frame - it->second.frame > LIFETIME ? lamps.erase(it) : std::next(it);
        }
    }
    const bool spot = L.flags.type == IRender_Light::SPOT;
    lamp& S = lamps[&L];
    S.frame = frame;
    if (S.pos.distance_to_sqr(L.position) > _sqr(MARGIN) || L.range > S.range || S.spot != spot ||
        (spot && S.dir.dotproduct(L.direction) < 0.98f))
    {
        S.parts.clear();
        S.list.clear();
        S.pos = L.position;
        S.dir = L.direction;
        S.range = L.range * 1.05f;
        S.spot = spot;
        S.since = Device.fTimeGlobal;
    }
    if (Device.fTimeGlobal - S.since >= STEADY)
        current = &S;
}

const r1p_lamp_cut::part* r1p_lamp_cut::get(const Fvisual& V, u32 start, u32 count)
{
    if (!current)
        return nullptr;
    const key id{ &V, start, count };
    const auto it = current->parts.find(id);
    if (it != current->parts.end())
        return it->second.whole ? nullptr : &it->second;

    const ptrdiff_t vb = V.p_rm_Vertices - RImplementation.nVB.data(), ib = V.p_rm_Indices - RImplementation.nIB.data();
    part P{};
    if (vb < 0 || vb >= ptrdiff_t(vertices.size()) || ib < 0 || ib >= ptrdiff_t(indices.size()) ||
        V.vBase + V.vCount > vertices[vb].size() || start + count > indices[ib].size() || (V.m_fast && ps_r1_force_geomx))
    {
        P.whole = true; // не геометрия уровня
        current->parts.emplace(id, P);
        return nullptr;
    }
    if (count > budget)
    {
        budget = 0;
        return nullptr; // остальное -- в следующих кадрах
    }
    budget -= count;

    const vertex* v = vertices[vb].data() + V.vBase;
    const u16* from = indices[ib].data() + start;
    auto& list = current->list;
    P.first = u32(list.size());
    const Fvector S = current->pos;
    const float reach = current->range + MARGIN;
    for (u32 i = 0; i + 2 < count; i += 3)
    {
        const u16 t[3] = { from[i], from[i + 1], from[i + 2] };
        if (t[0] >= V.vCount || t[1] >= V.vCount || t[2] >= V.vCount)
            continue;
        Fvector to[3], normal[3]; // к лампе; нормали -- как их распакует шейдер
        Fbox box;
        box.invalidate();
        for (u32 k = 0; k < 3; ++k)
        {
            const vertex& p = v[t[k]];
            box.modify(p.pos);
            to[k].sub(S, p.pos);
            normal[k].set(p.normal[2] / 127.5f - 1.f, p.normal[1] / 127.5f - 1.f, p.normal[0] / 127.5f - 1.f);
        }
        Fvector near_point = S;
        near_point.max(box.vMin).min(box.vMax);
        if (near_point.distance_to_sqr(S) > _sqr(reach))
            continue;
        Fvector plane;
        plane.mknormal_non_normalized(v[t[0]].pos, v[t[1]].pos, v[t[2]].pos);
        if (_abs(plane.dotproduct(to[0])) > reach * plane.magnitude())
            continue;
        bool lit = false;
        for (u32 n = 0; n < 3 && !lit; ++n)
            for (u32 k = 0; k < 3 && !lit; ++k)
                lit = normal[n].dotproduct(to[k]) > -MARGIN;
        if (!lit)
            continue;
        if (current->spot)
        {
            bool front = false;
            for (u32 k = 0; k < 3; ++k)
                front |= to[k].dotproduct(current->dir) < MARGIN + 0.25f * to[k].magnitude();
            if (!front)
                continue;
        }
        list.insert(list.end(), t, t + 3);
    }
    P.count = u32(list.size()) - P.first;
    return &current->parts.emplace(id, P).first->second;
}

bool r1p_lamp_cut::unlit(const dxRender_Visual* V)
{
    if (!current || (V->Type != MT_NORMAL && V->Type != MT_PROGRESSIVE))
        return false;
    const auto* mesh = static_cast<const Fvisual*>(V);
    const part* P = get(*mesh, mesh->iBase, mesh->iCount); // у MT_PROGRESSIVE здесь все уровни детализации сразу
    return P && !P->count;
}

bool r1p_lamp_cut::draw(CBackend& cmd_list, Fvisual& V, u32 start, u32 count)
{
    const part* P = get(V, start, count);
    if (!P)
        return false;
    if (!P->count)
        return true;
    if (P->count * 4 > count * 3 || P->count > 60000) // почти всё -- лишняя копия ни к чему
        return false;
    u32 offset;
    u16* to = RImplementation.Index.Lock(P->count, offset);
    CopyMemory(to, current->list.data() + P->first, P->count * sizeof(u16));
    RImplementation.Index.Unlock(P->count);
    cmd_list.set_Geometry(V.rm_geom);
    cmd_list.set_Indices(RImplementation.Index.Buffer());
    cmd_list.Render(D3DPT_TRIANGLELIST, V.vBase, 0, V.vCount, offset, P->count / 3);
    cmd_list.stat.r.s_static.add(V.vCount);
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
