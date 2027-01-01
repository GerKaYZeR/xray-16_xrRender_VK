#include "stdafx.h"
#pragma hdrstop

#include "xrCDB.h"
#include "xrCDB_wide.h"
#include "xrCore/xr_file_backed.h"

#include <cmath>

namespace CDB
{
using namespace Opcode;

namespace
{
struct builder
{
    const AABBNoLeafNode* source;
    const TRI* tris;
    const Fvector* verts;
    xr_vector<WIDE_NODE> nodes;
    u32* order;
    u32 next_order{};
    float slack; // запас коробок на округление в проверке луча

    struct item
    {
        const AABBNoLeafNode* node; // nullptr -- треугольник
        u32 prim;
        Fvector lo, hi;
        float area() const
        {
            const float x = hi.x - lo.x, y = hi.y - lo.y, z = hi.z - lo.z;
            return x * y + y * z + z * x;
        }
    };

    item leaf(u32 prim) const
    {
        item it{ nullptr, prim };
        const TRI& T = tris[prim];
        it.lo = it.hi = verts[T.verts[0]];
        for (u32 k = 1; k < 3; ++k)
        {
            it.lo.min(verts[T.verts[k]]);
            it.hi.max(verts[T.verts[k]]);
        }
        return it;
    }
    static item inner(const AABBNoLeafNode* node)
    {
        item it{ node, 0 };
        const auto& c = node->mAABB.mCenter;
        const auto& e = node->mAABB.mExtents;
        it.lo.set(c.x - e.x, c.y - e.y, c.z - e.z);
        it.hi.set(c.x + e.x, c.y + e.y, c.z + e.z);
        return it;
    }
    item first(const AABBNoLeafNode* node) const { return node->HasLeaf() ? leaf(node->GetPrimitive()) : inner(node->GetPos()); }
    item second(const AABBNoLeafNode* node) const { return node->HasLeaf2() ? leaf(node->GetPrimitive2()) : inner(node->GetNeg()); }

    void number(const AABBNoLeafNode* node)
    {
        if (node->HasLeaf())
            order[node->GetPrimitive()] = next_order++;
        else
            number(node->GetPos());
        if (node->HasLeaf2())
            order[node->GetPrimitive2()] = next_order++;
        else
            number(node->GetNeg());
    }

    u32 build(const AABBNoLeafNode* node)
    {
        // Раскрываем самую крупную коробку, пока детей не станет четыре: её луч задел бы чаще всего.
        item items[4] = { first(node), second(node) };
        u32 count = 2;
        while (count < 4)
        {
            int best = -1;
            for (u32 i = 0; i < count; ++i)
                if (items[i].node && (best < 0 || items[i].area() > items[best].area()))
                    best = int(i);
            if (best < 0)
                break;
            const AABBNoLeafNode* open = items[best].node;
            items[best] = first(open);
            items[count++] = second(open);
        }

        Fvector lo = items[0].lo, hi = items[0].hi;
        for (u32 i = 1; i < count; ++i)
        {
            lo.min(items[i].lo);
            hi.max(items[i].hi);
        }
        WIDE_NODE N;
        for (u32 a = 0; a < 3; ++a)
        {
            N.origin[a] = lo[a] - slack;
            N.scale[a] = std::max((hi[a] - lo[a] + 2.f * slack) / 254.f, 1e-6f);
            for (u32 i = 0; i < 4; ++i)
            {
                if (i >= count)
                {
                    N.lo[a][i] = 255;
                    N.hi[a][i] = 0;
                    continue;
                }
                N.lo[a][i] = u8(clampr(std::floor((items[i].lo[a] - slack - N.origin[a]) / N.scale[a]), 0.f, 255.f));
                N.hi[a][i] = u8(clampr(std::ceil((items[i].hi[a] + slack - N.origin[a]) / N.scale[a]), 0.f, 255.f));
            }
        }
        const u32 index = u32(nodes.size());
        nodes.push_back(N);
        for (u32 i = 0; i < 4; ++i)
        {
            const u32 child = i >= count ? WIDE_NODE::EMPTY : items[i].node ? build(items[i].node) : WIDE_NODE::LEAF | items[i].prim;
            nodes[index].child[i] = child;
        }
        return index;
    }
};

template <class T>
void place(T*& to, size_t& mapped, const T* from, size_t count)
{
    const size_t bytes = count * sizeof(T);
    if (void* p = xr_file_backed::copy(from, bytes))
    {
        to = static_cast<T*>(p);
        mapped = bytes;
        return;
    }
    to = static_cast<T*>(xr_malloc(bytes));
    CopyMemory(to, from, bytes);
}
template <class T>
void drop(T*& data, size_t mapped)
{
    if (mapped)
        xr_file_backed::release(data, mapped);
    else
        xr_free(data);
    data = nullptr;
}
} // namespace

WIDE_TREE::~WIDE_TREE()
{
    drop(nodes, nodes_mapped);
    drop(order, order_mapped);
}

LEVEL_WIDE g_level_wide;
void wide_drop(const MODEL* model)
{
    if (g_level_wide.model != model)
        return;
    xr_delete(g_level_wide.tree);
    g_level_wide.model = nullptr;
}

void MODEL::build_wide()
{
    ZoneScoped;
    syncronize();
    wide_drop(g_level_wide.model);
    if (!tree || tris_count < 1024 || tris_count >= WIDE_NODE::LEAF)
        return;

    const auto* T = (const AABBNoLeafTree*)tree->GetTree();
    builder B{ T->GetNodes(), tris, verts };
    const auto& c = B.source->mAABB.mCenter;
    const auto& e = B.source->mAABB.mExtents;
    const float far_point = std::max({ _abs(c.x) + e.x, _abs(c.y) + e.y, _abs(c.z) + e.z });
    B.slack = std::max(far_point * 2e-6f, 1e-4f);

    xr_vector<u32> order(tris_count, 0);
    B.order = order.data();
    B.number(B.source);
    B.nodes.reserve(tris_count / 2);
    B.build(B.source);

    WIDE_TREE* wide = xr_new<WIDE_TREE>();
    wide->count = u32(B.nodes.size());
    place(wide->nodes, wide->nodes_mapped, B.nodes.data(), B.nodes.size());
    place(wide->order, wide->order_mapped, order.data(), order.size());
    g_level_wide = { this, wide };
    Msg("* CDB: широкое дерево -- %u узлов, %u КБ", wide->count, u32((wide->count * sizeof(WIDE_NODE) + tris_count * sizeof(u32)) / 1024));
}
} // namespace CDB
