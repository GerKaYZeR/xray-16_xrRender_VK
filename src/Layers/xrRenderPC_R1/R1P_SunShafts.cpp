#include "stdafx.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"

// Лучи солнца «Улучшенного R1» (renderer_vk_r1p), настройка r2_sun_shafts. G-буфер не нужен: луч взгляда идёт шагами по
// карте теней солнца (R1P_SunShadow.cpp) до глубины кадра. Считается в четверть разрешения (на высоком -- вполовину), на
// мир ложится сглаженным по глубине.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
// Сила лучей из погоды подобрана под R2 и часто нулевая, а у «Тени Чернобыля» её нет вовсе: берём не меньше постоянной.
// В пасмурную погоду лучи гасит сам цвет солнца.
float shafts_power()
{
    return std::max(g_pGamePersistent->Environment().CurrentEnv.m_fSunShaftsIntensity, 1.f) * ps_r1p_shafts_power;
}
} // namespace

// До Begin(): лучам нужны цвет и глубина мира в своих целях (CRenderTarget::Perform).
void CRender::update_r1p_sun_shafts()
{
    if (r1_in_scope_view)
        return;
    // Невидимый луч стоит дорого: ради него мир рисуется в свою цель, а не сразу на экран.
    const Fvector& sun = g_pGamePersistent->Environment().CurrentEnv.sun_color;
    r1p_shafts_on = r1p_full() && ps_r_sun_shafts && r1p_shadow_params.x > 0.f && Target && Target->rt_r1p_shafts &&
        shafts_power() * std::max({ sun.x, sun.y, sun.z }) > 0.004f;
}

void CRender::render_r1p_sun_shafts()
{
    if (!r1p_shafts_on || r1_in_scope_view)
        return;

    ZoneScoped;
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    const float power = shafts_power();
    static constexpr float steps[] = { 0.f, 8.f, 14.f, 20.f };
    const u32 level = std::min<u32>(ps_r_sun_shafts, 3);
    const float part = level < 3 ? 0.5f : 1.f; // занятая доля цели лучей
    // Дальше карты теней всё считается освещённым, поэтому луч кончается вместе с ней.
    const float reach = ps_r1p_sun_dist * 1.5f;
    const float ty = tanf(deg2rad(Device.fFOV) * 0.5f), tx = ty / Device.fASPECT;

    const Fvector &p = Device.vCameraPosition, &d = Device.vCameraDirection;
    Fvector right = Device.vCameraRight, up = Device.vCameraTop;
    right.mul(tx);
    up.mul(ty);
    r1p_shafts[0].set(p.x, p.y, p.z, steps[level]);
    r1p_shafts[1].set(right.x, right.y, right.z, reach);
    r1p_shafts[2].set(up.x, up.y, up.z, 0.f);
    r1p_shafts[3].set(d.x, d.y, d.z, 0.f);
    r1p_shafts[4].set(env.sun_color.x * power, env.sun_color.y * power, env.sun_color.z * power, part);

    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();
    const auto& rt = Target->rt_r1p_shafts;
    const auto& world = Target->world_color();
    const float w = float(Target->region_width()), h = float(Target->region_height());
    const float n = VIEWPORT_NEAR, f = env.far_plane;
    // Глубина -- как в copy_r1p_ssr.
    const Fvector4 depth{ 0.5f * (f / (f - n) + 1.f), 0.5f * f * n / (f - n), f, 0.f };
    const Fvector4 region{ w / float(world->dwWidth), h / float(world->dwHeight), 1.f / float(rt->dwWidth), 1.f / float(rt->dwHeight) };

    RCache.ClearRT(rt->pRT, {}); // прежнее содержимое не нужно: иначе видеочип его загружает
    r1p_refl_copy(Target->s_r1p_shafts, rt, 0.f, 0.f, float(rt->dwWidth) * part, float(rt->dwHeight) * part, depth, region);
    r1p_refl_copy(Target->s_r1p_shafts_add, world, 0.f, 0.f, w, h, depth, region);

    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    RCache.SetViewport({ 0.f, 0.f, w, h, 0.f, 1.f });
    RCache.set_Constants((R_constant_table*)nullptr);
}
} // namespace xray::render::RENDER_NAMESPACE
