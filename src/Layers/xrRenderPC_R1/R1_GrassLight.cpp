#include "stdafx.h"

#include "R1_GrassLight.h"

// Лампы R1 рисуют мир заново поверх кадра, но без травы: она оставалась со светом неба и ночью стояла чёрной на земле,
// освещённой фонарём. Второй раз рисовать траву дорого, поэтому самые заметные лампы идут прямо в её вершинный шейдер
// (r1_grass_lamps в common.h) и ложатся тем же проходом.

namespace xray::render::RENDER_NAMESPACE
{
void r1_grass_light::collect(const xr_vector<light*>& spots, const xr_vector<light*>& points)
{
    constexpr float GRASS_DIST = 50.f; // дальше травы нет
    for (Fvector4& v : lamps)
        v.set(0.f, 0.f, 0.f, 0.f);

    const u32 limit = std::min<u32>(ps_vk_lite ? 1 : R1_GRASS_LAMPS, ps_r1_grass_lamps);
    if (!limit)
        return;

    struct item
    {
        float weight, scale;
        const light* L;
    };
    static xr_vector<item> found;
    found.clear();
    const Fvector& eye = Device.vCameraPosition;
    for (const auto* list : { &spots, &points })
        for (const light* L : *list)
        {
            if (L->range < 0.1f)
                continue;
            const float dist = eye.distance_to(L->position);
            if (dist - L->range > GRASS_DIST)
                continue;
            // Трава растёт на улице. Лампа из дома сквозь стены её не освещает; фонарь в руках -- всегда.
            const bool own = L->flags.type == IRender_Light::SPOT && dist < 1.5f;
            if (!own && RImplementation.largest_sector_id != IRender_Sector::INVALID_SECTOR_ID &&
                L->spatial.sector_id != RImplementation.largest_sector_id)
                continue;
            float scale = clampr(1.f - (eye.distance_to(L->spatial.sphere.P) - L->spatial.sphere.R) / ps_r1_dlights_clip, 0.f, 1.f);
            if (ps_r1p)
                scale *= L->r1p_fade;
            const float bright = std::max({ L->color.r, L->color.g, L->color.b }) * scale;
            if (bright < 0.01f)
                continue;
            found.push_back({ own ? flt_max : bright * _sqr(L->range / std::max(dist - 0.5f * L->range, 1.f)), scale, L });
        }

    const u32 count = std::min<u32>(limit, u32(found.size()));
    std::partial_sort(found.begin(), found.begin() + count, found.end(),
        [](const item& a, const item& b) { return a.weight > b.weight; });
    for (u32 i = 0; i < count; ++i)
    {
        const light& L = *found[i].L;
        const float scale = found[i].scale;
        float cone = 0.f;
        Fvector dir{ 0.f, -1.f, 0.f };
        if (L.flags.type == IRender_Light::SPOT)
        {
            cone = 1.f / _sqr(std::max(tanf(std::min(L.cone, 3.f) * .5f), 0.01f));
            dir.normalize(L.direction);
        }
        lamps[i * 3 + 0].set(L.position.x, L.position.y, L.position.z, 1.f / _sqr(L.range));
        lamps[i * 3 + 1].set(L.color.r * scale, L.color.g * scale, L.color.b * scale, cone);
        lamps[i * 3 + 2].set(dir.x, dir.y, dir.z, 0.f);
    }
}

void cl_r1_grass_lamps::setup(CBackend& cmd_list, R_constant* C)
{
    for (u32 i = 0; i < R1_GRASS_LAMPS * 3; ++i)
        cmd_list.set_ca(C, i, RImplementation.r1_grass.lamps[i]);
}
} // namespace xray::render::RENDER_NAMESPACE
