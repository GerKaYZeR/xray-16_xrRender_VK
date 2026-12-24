#pragma once
// Перестановка треугольников внутри диапазона индексов каждой статической сетки уровня (Tipsify, Sander и др.)
// под кэш вершин: меньше запусков вершинного шейдера при той же картинке (порядок вершин в треугольнике и сами
// треугольники не меняются -- только их последовательность). Решение 4.10 (пункт «оптимизация сеток»).
// Прогрессивные сетки (SWI) не трогаем: окна уровней детализации завязаны на порядок индексов.
#include <algorithm>
#include "xrCore/xrCore.h"
#include "xrCore/FMesh.hpp"
#include "Common/LevelStructure.hpp"

struct IbRange
{
    u32 ib, base, count;
};
inline xr_vector<IbRange> g_ib_ranges;

// Разведка: до загрузки буферов узнаём диапазоны индексов всех обычных статических сеток.
inline void ib_prescan(IReader* levelFs)
{
    g_ib_ranges.clear();
    IReader* all = levelFs->open_chunk(fsL_VISUALS);
    if (!all)
        return;
    u32 index = 0;
    while (IReader* chunk = all->open_chunk(index))
    {
        if (!chunk->find_chunk(OGF_SWIDATA) && chunk->find_chunk(OGF_GCONTAINER))
        {
            chunk->r_u32(); // vb id
            chunk->r_u32(); // vBase
            chunk->r_u32(); // vCount
            IbRange r;
            r.ib = chunk->r_u32();
            r.base = chunk->r_u32();
            r.count = chunk->r_u32();
            if (r.count >= 3 && r.count % 3 == 0)
                g_ib_ranges.push_back(r);
        }
        chunk->close();
        ++index;
    }
    all->close();
    std::sort(g_ib_ranges.begin(), g_ib_ranges.end(), [](const IbRange& a, const IbRange& b) {
        return a.ib != b.ib ? a.ib < b.ib : (a.base != b.base ? a.base < b.base : a.count < b.count);
    });
    g_ib_ranges.erase(std::unique(g_ib_ranges.begin(), g_ib_ranges.end(),
                          [](const IbRange& a, const IbRange& b) { return a.ib == b.ib && a.base == b.base && a.count == b.count; }),
        g_ib_ranges.end());
}

inline void ib_tipsify(u16* indices, u32 indexCount, u32 cacheSize = 24)
{
    u32 vertexCount = 0;
    for (u32 i = 0; i < indexCount; ++i)
        vertexCount = std::max<u32>(vertexCount, indices[i] + 1u);
    const u32 triCount = indexCount / 3;

    xr_vector<u32> live(vertexCount, 0), offset(vertexCount + 1, 0), adj(indexCount);
    for (u32 i = 0; i < indexCount; ++i)
        ++live[indices[i]];
    for (u32 v = 0; v < vertexCount; ++v)
        offset[v + 1] = offset[v] + live[v];
    xr_vector<u32> fill(offset.begin(), offset.end() - 1);
    for (u32 t = 0; t < triCount; ++t)
        for (u32 k = 0; k < 3; ++k)
            adj[fill[indices[t * 3 + k]]++] = t;

    xr_vector<u32> cacheTime(vertexCount, 0);
    xr_vector<u8> emitted(triCount, 0);
    xr_vector<u32> deadEnd, candidates;
    xr_vector<u16> out;
    out.reserve(indexCount);
    deadEnd.reserve(64);
    u32 cursor = 0, timeStamp = cacheSize + 1;
    s64 f = 0;
    while (f >= 0)
    {
        candidates.clear();
        for (u32 a = offset[f]; a < offset[f + 1]; ++a)
        {
            const u32 t = adj[a];
            if (emitted[t])
                continue;
            emitted[t] = 1;
            for (u32 k = 0; k < 3; ++k)
            {
                const u16 v = indices[t * 3 + k];
                out.push_back(v);
                deadEnd.push_back(v);
                candidates.push_back(v);
                --live[v];
                if (timeStamp - cacheTime[v] > cacheSize)
                {
                    cacheTime[v] = timeStamp;
                    ++timeStamp;
                }
            }
        }
        s64 best = -1;
        s64 bestPriority = -1;
        for (const u32 v : candidates)
        {
            if (live[v] == 0)
                continue;
            s64 priority = 0;
            if (timeStamp + 2 * live[v] - cacheTime[v] <= cacheSize)
                priority = timeStamp - cacheTime[v];
            if (priority > bestPriority)
            {
                bestPriority = priority;
                best = v;
            }
        }
        if (best < 0)
        {
            while (!deadEnd.empty())
            {
                const u32 v = deadEnd.back();
                deadEnd.pop_back();
                if (live[v] > 0)
                {
                    best = v;
                    break;
                }
            }
        }
        if (best < 0)
        {
            while (cursor < vertexCount && live[cursor] == 0)
                ++cursor;
            if (cursor < vertexCount)
                best = cursor;
        }
        f = best;
    }
    if (out.size() == indexCount)
        std::copy(out.begin(), out.end(), indices);
}

// Показатель вершин на треугольник при кэше FIFO (для журнала).
inline float ib_acmr(const u16* idx, u32 n, u32 cache = 16)
{
    xr_vector<u32> fifo(cache, 0xffffffffu);
    u32 head = 0, miss = 0;
    for (u32 k = 0; k < n; ++k)
    {
        bool hit = false;
        for (u32 c = 0; c < cache; ++c)
            if (fifo[c] == idx[k])
            {
                hit = true;
                break;
            }
        if (!hit)
        {
            fifo[head] = idx[k];
            head = (head + 1) % cache;
            ++miss;
        }
    }
    return n ? float(miss) * 3.f / float(n) : 0.f;
}

// Оптимизировать все известные диапазоны буфера id в сырых данных.
inline void ib_optimize_buffer(u32 id, u16* data, u32 total, bool log)
{
    const float before = log ? ib_acmr(data, total) : 0.f;
    u32 done = 0;
    auto it = std::lower_bound(g_ib_ranges.begin(), g_ib_ranges.end(), id, [](const IbRange& r, u32 v) { return r.ib < v; });
    for (; it != g_ib_ranges.end() && it->ib == id; ++it)
    {
        if (it->base + it->count > total)
            continue;
        ib_tipsify(data + it->base, it->count);
        ++done;
    }
    if (log)
        Msg("* Сетки уровня: буфер %u, диапазонов %u, ACMR (FIFO 16) %.3f -> %.3f", id, done, before, ib_acmr(data, total));
}
