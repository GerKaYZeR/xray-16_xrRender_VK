#include "stdafx.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"

// Тени солнца «Улучшенного R1» (renderer_vk_r1p). Две ортогональные карты глубины в одном атласе: дальняя вокруг камеры
// (левая половина) и ближняя с текселем в сантиметры (правая) -- край тени тот же, что у фонаря и ламп; рисуются до
// основного обхода сцены, читается пиксельными шейдерами уровня, деревьев и моделей (r1p_sun_shadow в common.h).

namespace xray::render::RENDER_NAMESPACE
{
void cl_r1p_shadow_matrix::setup(CBackend& cmd_list, R_constant* C)
{
    cmd_list.set_c(C, RImplementation.r1p_shadow_matrix);
}
void cl_r1p_shadow_params::setup(CBackend& cmd_list, R_constant* C)
{
    cmd_list.set_c(C, RImplementation.r1p_shadow_params);
}

void cl_r1p_shadow_near::setup(CBackend& cmd_list, R_constant* C)
{
    cmd_list.set_c(C, RImplementation.r1p_shadow_near);
}

// Влажность под открытым небом (r1p_wetness_at в common.h): x -- влажность, y -- сила дождя, z -- время для кругов
// на лужах, w -- поворот неба.
void cl_r1p_wet::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    float rain = env.rain_density;
    float wet = ps_r1p_wet ? std::max(RImplementation.r1p_wetness, 0.f) : 0.f;
    if (ps_r1p_wet > 1)
    {
        rain = std::max(rain, 0.5f);
        wet = 1.f;
    }
    cmd_list.set_c(C, wet, rain, fmodf(Device.fTimeGlobal, 600.f), env.sky_rotation);
}
void cl_r1p_wet_sky::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    cmd_list.set_c(C, env.sky_color.x, env.sky_color.y, env.sky_color.z, env.weight);
}

void CRender::update_r1p_wetness()
{
    if (!ps_r1p || r1_in_scope_view)
        return;
    const float rain = g_pGamePersistent->Environment().CurrentEnv.rain_density;
    const float target = rain > 0.01f ? std::min(sqrtf(rain * 1.5f), 1.f) : 0.f;
    if (r1p_wetness < 0.f)
        r1p_wetness = target; // загрузка в дождь: всё уже мокрое
    else if (target > r1p_wetness)
        r1p_wetness = std::min(r1p_wetness + Device.fTimeDelta / 30.f, target); // намокает за полминуты
    else
        r1p_wetness = std::max(r1p_wetness - Device.fTimeDelta / 180.f, target); // сохнет за три
}

void CRender::render_r1p_sun_shadow()
{
    // Для второго вида оптики карту не трогаем: он читает прошлую вместе с её матрицей.
    if (!ps_r1p || r1_in_scope_view)
        return;

    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    if (!ps_r1p_sun_shadow || !Target || !Target->rt_smap_depth || !Target->rt_smap_depth->pRT || !Lights.sun ||
        largest_sector_id == IRender_Sector::INVALID_SECTOR_ID || g_pGamePersistent->MainMenuActiveOrLevelNotExist() ||
        std::max({ env.sun_color.x, env.sun_color.y, env.sun_color.z }) <= EPS_L)
    {
        invalidate_r1p_sun_shadow();
        return;
    }

    const bool valid = r1p_shadow_params.x > 0.f;
    if (valid && Device.dwFrame - r1p_shadow_frame < u32(ps_r1p_sun_period))
        return; // карта и её матрица -- с прошлых кадров
    r1p_shadow_frame = Device.dwFrame;

    ZoneScoped;

    // Направление -- то же, которым светят шейдеры (L_sun_dir_w). Совсем низкое солнце чуть приподнимаем: иначе тень
    // тянулась бы на сотни метров, а кастеры уходили бы за ближнюю плоскость.
    Fvector dir;
    dir.set(env.sun_dir).normalize();
    constexpr float min_height = 0.2f;
    if (dir.y > -min_height)
    {
        dir.y = 0.f;
        if (dir.magnitude() < EPS_L)
            dir.set(1.f, 0.f, 0.f);
        dir.normalize().mul(_sqrt(1.f - _sqr(min_height)));
        dir.y = -min_height;
    }
    // Солнце ползёт каждый кадр, и вместе с ним мерцал бы край теней: поворачиваем карту шагами в доли градуса.
    if (!valid || r1p_sun_dir.distance_to(dir) > 0.002f)
        r1p_sun_dir = dir;
    dir = r1p_sun_dir;

    Fvector right, up;
    right.set(1.f, 0.f, 0.f);
    if (_abs(right.dotproduct(dir)) > .99f)
        right.set(0.f, 0.f, 1.f);
    up.crossproduct(dir, right).normalize();
    right.crossproduct(up, dir).normalize();

    // Квадрат карты сдвинут вперёд по взгляду, его центр -- по сетке текселей (иначе край теней дрожит при движении).
    const u32 size = Target->rt_smap_depth->dwHeight; // сторона одной карты
    const float half = ps_r1p_sun_dist;
    const float texel = 2.f * half / float(size);
    Fvector forward;
    forward.set(Device.vCameraDirection.x, 0.f, Device.vCameraDirection.z);
    if (forward.magnitude() > EPS_L)
        forward.normalize();
    // Глубина у обеих карт общая -- ближняя отличается от дальней только сдвигом и масштабом в плоскости.
    const auto square = [&](float extent, Fvector& center, float& cx, float& cy) {
        const float step = 2.f * extent / float(size);
        center.mad(Device.vCameraPosition, forward, extent * 0.6f);
        cx = floorf(center.dotproduct(right) / step) * step;
        cy = floorf(center.dotproduct(up) / step) * step;
    };
    Fvector center;
    float cx, cy;
    square(half, center, cx, cy);
    const float cz = floorf(center.dotproduct(dir) / texel) * texel;

    constexpr float back = 250.f; // запас к солнцу: высокие кастеры за пределами квадрата
    const float z_near = 1.f, z_far = back + 4.f * half;
    const bool use_near = ps_r1p_sun_near >= 1.f && ps_r1p_sun_near < half * 0.7f;
    Fmatrix far_combine;

    auto& dsgraph = get_imm_context();
    const auto saved_options = dsgraph.o;
    const Fmatrix saved_view = RCache.get_xform_view(), saved_project = RCache.get_xform_project();
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();

    dsgraph.o.phase = PHASE_SUN_SMAP;
    dsgraph.o.is_main_pass = false;
    dsgraph.o.use_hom = false;
    dsgraph.o.precise_portals = false;
    dsgraph.o.portal_traverse_flags = 0;
    dsgraph.o.spatial_traverse_flags = 0;
    dsgraph.o.spatial_types = STYPE_RENDERABLE;
    dsgraph.o.sector_id = largest_sector_id;

    RCache.set_RT(0);
    RCache.set_ZB(Target->rt_smap_depth->pRT);
    RCache.ClearZB(Target->rt_smap_depth, 1.f, 0);

    r1p_shadow_near.set(0.f, 0.f, 0.f, 0.f);
    for (u32 map = 0; map < (use_near ? 2u : 1u); ++map)
    {
        const float extent = map ? ps_r1p_sun_near : half;
        float x = cx, y = cy;
        if (map)
        {
            square(extent, center, x, y);
            const float k = half / extent;
            r1p_shadow_near.set(k, 0.5f - 0.5f * k + (cx - x) / (2.f * extent), 0.5f - 0.5f * k + (cy - y) / (2.f * extent), 0.f);
        }
        Fvector pos;
        pos.mul(right, x).mad(up, y).mad(dir, cz - back);

        Fmatrix view, project, combine;
        view.build_camera_dir(pos, dir, up);
        project.build_projection_ortho(2.f * extent, 2.f * extent, z_near, z_far);
        combine.mul(project, view);

        dsgraph.o.view_pos.mad(center, dir, -1000.f);
        dsgraph.o.xform = combine;
        dsgraph.o.view_frustum.CreateFromMatrix(combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
        dsgraph.r_pmask(true, true);
        dsgraph.build_subspace();

#if defined(USE_VK)
        vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
        combine.mul(project, view);
#endif
        if (!map)
            far_combine = combine;

        RCache.SetViewport({ float(map * size), 0.f, float(size), float(size), 0.f, 1.f });
        RCache.set_Stencil(FALSE);
        RCache.set_xform_view(view);
        RCache.set_xform_project(project);
        RCache.set_Constants((R_constant_table*)nullptr);
        dsgraph.render_graph(0);
        dsgraph.render_graph(1);
    }

    // Возврат состояния: дальше -- обычный обход и проектор моделей.
    dsgraph.o = saved_options;
    RCache.set_ColorWriteEnable();
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(saved_view);
    RCache.set_xform_project(saved_project);
    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    rmNormal(RCache);
    RCache.set_Constants((R_constant_table*)nullptr); // матрица карты сменилась
    set_Object(nullptr, PHASE_NORMAL);

    const Fmatrix bias = { 0.5f, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f, 0.5f, 0.5f, 0.5f, 1.f };
    r1p_shadow_matrix.mul(bias, far_combine);
    r1p_shadow_params.set(1.f, 1.f / float(size), texel * 1.5f, 0.03f / (z_far - z_near));
}
} // namespace xray::render::RENDER_NAMESPACE
