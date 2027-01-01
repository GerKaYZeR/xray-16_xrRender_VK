#include "stdafx.h"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/IGame_Level.h"
#include "xrCore/Threading/TaskManager.hpp"
#include "xrMaterialSystem/GameMtlLib.h"

// Карта дна для мягкого берега «Улучшенного R1». Раньше глубину воды давала копия прошлого кадра: из-за неё мир рисовался в
// свою цель вместо картинки экрана, стоило воде появиться в кадре. Дно неподвижно, поэтому глубину считает процессор --
// лучами по столкновениям уровня, клетка полметра, окно 128 м вокруг камеры. Точка карты -- клетка мира по модулю стороны:
// игрок идёт, и пересчитывается лишь новая кромка окна. Лучи -- в рабочем потоке, вода без карты рисуется полной.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
using shore = CRender::r1p_shore_map;
constexpr u32 BATCH = 4096; // клеток за одно задание
constexpr float TOP = 1.5f, BOTTOM = 1.5f; // насколько выше и ниже воды ищется дно
constexpr u8 FULL = 255;

u8 pack(float depth) { return u8(clampr(iFloor((depth + 0.5f) * 0.5f * 255.f + 0.5f), 0, 255)); }

// Уровень воды над точкой; поверхностей может быть несколько (река и лужа выше) -- ближняя к треугольнику воды из столкновений.
float water_level(const CRender& R, float x, float z)
{
    const auto& map = R.r1p_water_map;
    float known = -flt_max;
    if (!map.level.empty())
    {
        const int cx = iFloor((x - map.x) / R1P_WATER_CELL), cz = iFloor((z - map.z) / R1P_WATER_CELL);
        if (cx >= 0 && cz >= 0 && cx < int(map.w) && cz < int(map.h))
            known = map.level[size_t(cz) * map.w + cx];
    }
    float best = -flt_max;
    for (const Fbox& box : R.r1p_water_boxes)
    {
        constexpr float EDGE = shore::CELL * 2.f;
        if (x < box.vMin.x - EDGE || x > box.vMax.x + EDGE || z < box.vMin.z - EDGE || z > box.vMax.z + EDGE)
            continue;
        const float level = box.vMax.y;
        if (best == -flt_max || (known > -flt_max ? _abs(level - known) < _abs(best - known) : level > best))
            best = level;
    }
    return best;
}

u8 depth_at(CDB::COLLIDER& xrc, const CDB::MODEL* model, const CRender& R, const shore::cell& c)
{
    const float x = (float(c.x) + 0.5f) * shore::CELL, z = (float(c.z) + 0.5f) * shore::CELL;
    const float level = water_level(R, x, z);
    if (level == -flt_max)
        return FULL;
    xrc.ray_query(CDB::OPT_CULL, model, { x, level + TOP, z }, { 0.f, -1.f, 0.f }, TOP + BOTTOM);
    // Поверхности, обращённые вверх. Ближнее ко дну под водой важнее всего, что над ней: причал берегом не считается.
    float below = -flt_max, above = flt_max;
    const size_t count = xrc.r_count();
    for (size_t i = 0; i < count; ++i)
    {
        const CDB::RESULT& hit = xrc.r_begin()[i];
        const SGameMtl* material = GMLib.GetMaterialByIdx(hit.material);
        if (material && (material->Flags.test(SGameMtl::flLiquid) || material->Flags.test(SGameMtl::flPassable)))
            continue; // сама вода, кусты
        const float y = TOP - hit.range; // относительно воды
        if (y <= 0.f)
            below = std::max(below, y);
        else
            above = std::min(above, y);
    }
    if (below > -flt_max)
        return pack(-below);
    return above < flt_max ? pack(-above) : FULL;
}
} // namespace

void CRender::invalidate_r1p_shore()
{
    while (r1p_shore.state.load(std::memory_order_acquire) == 1)
        if (!TaskScheduler->ExecuteOneTask())
            Sleep(0);
    r1p_shore.state = 0;
    r1p_shore.owner.clear();
    r1p_shore.ready = false;
    r1p_shore.x = 0x7fffffff;
}

void CRender::update_r1p_shore()
{
    auto& S = r1p_shore;
    constexpr int SIZE = shore::SIZE;
    if (!ps_r1p_shore_map || ps_r1p_water_shore <= 0.f || !r1p_water_map.built || r1p_water_boxes.empty() || !g_pGameLevel || !Target)
        return;
    const u32 state = S.state.load(std::memory_order_acquire);
    if (state == 1)
        return;
    if (S.owner.empty())
    {
        S.owner.assign(SIZE * SIZE, { 0x7fffffff, 0x7fffffff });
        S.depth.assign(SIZE * SIZE, FULL);
        S.x = 0x7fffffff;
    }
    const auto address = [](const shore::cell& c) { return size_t(c.z & (SIZE - 1)) * SIZE + size_t(c.x & (SIZE - 1)); };
    if (state == 2)
    {
        bool changed = !Target->r1p_shore;
        for (size_t i = 0; i < S.job.size(); ++i)
        {
            const size_t at = address(S.job[i]);
            S.owner[at] = S.job[i];
            changed |= S.depth[at] != S.result[i];
            S.depth[at] = S.result[i];
        }
        S.state.store(0, std::memory_order_relaxed);
        if (changed)
            Target->upload_r1p_shore(S.depth.data(), SIZE);
        S.ready = Target->r1p_shore != 0;
    }
    else if (S.ready && !Target->r1p_shore) // цели созданы заново (vid_restart)
    {
        Target->upload_r1p_shore(S.depth.data(), SIZE);
        S.ready = Target->r1p_shore != 0;
    }

    const int x = iFloor(Device.vCameraPosition.x / shore::CELL), z = iFloor(Device.vCameraPosition.z / shore::CELL);
    if (x == S.x && z == S.z)
        return;
    S.job.clear();
    bool all = true;
    for (int dz = -SIZE / 2; dz < SIZE / 2 && all; ++dz)
        for (int dx = -SIZE / 2; dx < SIZE / 2; ++dx)
        {
            const shore::cell c{ x + dx, z + dz };
            const shore::cell& has = S.owner[address(c)];
            if (has.x == c.x && has.z == c.z)
                continue;
            if (S.job.size() >= BATCH)
            {
                all = false;
                break;
            }
            S.job.push_back(c);
        }
    if (all)
    {
        S.x = x;
        S.z = z;
    }
    if (S.job.empty())
        return;
    S.result.resize(S.job.size());
    S.state.store(1, std::memory_order_release);
    const CDB::MODEL* model = g_pGameLevel->ObjectSpace.GetStaticModel();
    TaskScheduler->AddTask([this, model]
    {
        ZoneScopedN("r1p shore");
        CDB::COLLIDER xrc;
        for (size_t i = 0; i < r1p_shore.job.size(); ++i)
            r1p_shore.result[i] = depth_at(xrc, model, *this, r1p_shore.job[i]);
        r1p_shore.state.store(2, std::memory_order_release);
    });
}
} // namespace xray::render::RENDER_NAMESPACE
