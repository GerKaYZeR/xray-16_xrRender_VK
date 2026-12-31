#include "stdafx.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrMaterialSystem/GameMtlLib.h"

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
    const float k = ShadowOfChernobylMode ? 2.f : 1.f; // небо «Тени Чернобыля» вдвое ярче (sky2.ps)
    cmd_list.set_c(C, env.sky_color.x * k, env.sky_color.y * k, env.sky_color.z * k, env.weight);
}

void cl_r1p_water_grid::setup(CBackend& cmd_list, R_constant* C) { cmd_list.set_c(C, RImplementation.r1p_water_grid); }
void cl_r1p_water_level::setup(CBackend& cmd_list, R_constant* C)
{
    const float* v = RImplementation.r1p_water_level;
    for (u32 i = 0; i < std::size(RImplementation.r1p_water_level) / 4; ++i, v += 4)
        cmd_list.set_ca(C, i, v[0], v[1], v[2], v[3]);
}

namespace
{
constexpr float WATER_CELL = 4.f; // клетка сетки уровня, м
}

// Воду ищем в карте столкновений -- по материалу «жидкость». Один раз на уровень.
void CRender::build_r1p_water_map()
{
    auto& map = r1p_water_map;
    map.built = true;

    CTimer timer;
    timer.Start();
    const CDB::MODEL* model = g_pGameLevel->ObjectSpace.GetStaticModel();
    const CDB::TRI* tris = g_pGameLevel->ObjectSpace.GetStaticTris();
    const Fvector* verts = g_pGameLevel->ObjectSpace.GetStaticVerts();
    const u32 count = u32(model->get_tris_count());

    xr_vector<u32> water;
    Fbox bounds;
    bounds.invalidate();
    for (u32 i = 0; i < count; ++i)
    {
        const SGameMtl* mtl = GMLib.GetMaterialByIdx(tris[i].material);
        // Одного признака мало: он стоит и у напольной плитки.
        if (!mtl || !mtl->Flags.test(SGameMtl::flLiquid) || !strstr(mtl->m_Name.c_str(), "water"))
            continue;
        water.push_back(i);
        for (const u32 v : tris[i].verts)
            bounds.modify(verts[v]);
    }
    if (water.empty())
        return;

    map.x = floorf(bounds.vMin.x / WATER_CELL) * WATER_CELL;
    map.z = floorf(bounds.vMin.z / WATER_CELL) * WATER_CELL;
    map.w = std::min(u32((bounds.vMax.x - map.x) / WATER_CELL) + 1, 2048u);
    map.h = std::min(u32((bounds.vMax.z - map.z) / WATER_CELL) + 1, 2048u);
    map.level.assign(size_t(map.w) * map.h, -flt_max);

    for (const u32 i : water)
    {
        const Fvector p[3] = { verts[tris[i].verts[0]], verts[tris[i].verts[1]], verts[tris[i].verts[2]] };
        const float top = std::max({ p[0].y, p[1].y, p[2].y });
        const auto cell = [](float v, float origin, u32 size) { return u32(clampr((v - origin) / WATER_CELL, 0.f, float(size - 1))); };
        const u32 x1 = cell(std::max({ p[0].x, p[1].x, p[2].x }), map.x, map.w);
        const u32 z1 = cell(std::max({ p[0].z, p[1].z, p[2].z }), map.z, map.h);
        for (u32 z = cell(std::min({ p[0].z, p[1].z, p[2].z }), map.z, map.h); z <= z1; ++z)
            for (u32 x = cell(std::min({ p[0].x, p[1].x, p[2].x }), map.x, map.w); x <= x1; ++x)
            {
                // Клетка целиком снаружи одной из сторон -- треугольник её не задевает.
                const float cx = map.x + (float(x) + 0.5f) * WATER_CELL, cz = map.z + (float(z) + 0.5f) * WATER_CELL;
                bool outside = false;
                for (u32 e = 0; e < 3 && !outside; ++e)
                {
                    const Fvector &a = p[e], &b = p[(e + 1) % 3], &c = p[(e + 2) % 3];
                    float nx = b.z - a.z, nz = a.x - b.x;
                    if (nx * (c.x - a.x) + nz * (c.z - a.z) > 0.f)
                        nx = -nx, nz = -nz; // наружу
                    outside = nx * (cx - a.x) + nz * (cz - a.z) > (_abs(nx) + _abs(nz)) * WATER_CELL * 0.5f;
                }
                float& level = map.level[size_t(z) * map.w + x];
                if (!outside)
                    level = std::max(level, top);
            }
    }
    Msg("* R1P: вода -- треугольников %u, сетка %ux%u, высота %.1f..%.1f, %u мс", u32(water.size()), map.w, map.h,
        bounds.vMin.y, bounds.vMax.y, timer.GetElapsed_ms());
}

// Окно вокруг камеры: клетка окна -- наибольший уровень воды среди своих клеток сетки. Охватывает дальность луж.
void CRender::update_r1p_water_window()
{
    const auto& map = r1p_water_map;
    r1p_water_grid = {};
    if (map.level.empty() || !ps_r1p_wet)
        return;

    const int step = std::max(iCeil(2.f * ps_r1p_wet_dist / float(R1P_WATER_WINDOW - 1) / WATER_CELL), 1);
    const float size = float(step) * WATER_CELL;
    const Fvector& eye = Device.vCameraPosition;
    const int x0 = (iFloor((eye.x - map.x) / size + 0.5f) - int(R1P_WATER_WINDOW / 2)) * step;
    const int z0 = (iFloor((eye.z - map.z) / size + 0.5f) - int(R1P_WATER_WINDOW / 2)) * step;
    bool any = false;
    for (u32 i = 0; i < std::size(r1p_water_level); ++i)
    {
        const int cx = x0 + int(i % R1P_WATER_WINDOW) * step, cz = z0 + int(i / R1P_WATER_WINDOW) * step;
        float level = -flt_max;
        for (int z = std::max(cz, 0); z < std::min(cz + step, int(map.h)); ++z)
            for (int x = std::max(cx, 0); x < std::min(cx + step, int(map.w)); ++x)
                level = std::max(level, map.level[size_t(z) * map.w + x]);
        any |= level > -flt_max;
        r1p_water_level[i] = std::max(level, -10000.f);
    }
    r1p_water_grid.set(map.x + float(x0) * WATER_CELL, map.z + float(z0) * WATER_CELL, 1.f / size, any ? 1.f : 0.f);
}

void CRender::update_r1p_wetness()
{
    if (!r1p_full() || r1_in_scope_view)
        return;
    if (!r1p_water_map.built && g_pGameLevel && !g_pGamePersistent->MainMenuActiveOrLevelNotExist())
        build_r1p_water_map();
    update_r1p_water_window();
    const float rain = g_pGamePersistent->Environment().CurrentEnv.rain_density;
    const float target = rain > 0.01f ? std::min(sqrtf(rain * 1.5f), 1.f) : 0.f;
    // Высыхание -- по игровому времени: лужи (влажность от 0.35) держатся около двух с половиной часов и под конец
    // сжимаются. Перемотка времени и сон тоже сушат.
    constexpr float DRY_TIME = 4.f * 3600.f;
    const float now = g_pGamePersistent->Environment().GetGameTime();
    float passed = now - r1p_wet_time;
    if (passed < 0.f)
        passed += 24.f * 3600.f; // полночь
    r1p_wet_time = now;
    if (r1p_wetness < 0.f)
    {
        r1p_wetness = target; // загрузка в дождь: всё уже мокрое
        string_path fn;
        r1p_drips_found = FS.exist(fn, "$game_textures$", "water\\water_flowing_nmap.dds");
    }
    else if (target > r1p_wetness)
        r1p_wetness = std::min(r1p_wetness + Device.fTimeDelta / 30.f, target); // намокает за полминуты
    else
        r1p_wetness = std::max(r1p_wetness - passed / DRY_TIME, target);

    // Дождь кончился -- потёков нет, плёнка на стенах сохнет быстрее луж.
    const bool forced = ps_r1p_wet > 1;
    const float wet = forced ? 1.f : r1p_wetness;
    const float raining = forced ? 1.f : clampr(rain * 10.f, 0.f, 1.f);
    const float full = clampr((wet - 0.35f) / 0.45f, 0.f, 1.f);
    r1p_wet_now.x = ps_r1p_wet ? wet * (wet + (1.f - wet) * raining) : 0.f;
    r1p_wet_now.y = 0.57f + 0.2f * (1.f - full * full * (3.f - 2.f * full));
    r1p_wet_now.z = r1p_drips_found && ps_r1p_wet ? raining : 0.f;
#if defined(XR_PLATFORM_ANDROID)
    r1p_wet_now.w = 0.f;
#else
    r1p_wet_now.w = 0.05f;
#endif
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
    bool turned = !valid || r1p_sun_half != ps_r1p_sun_dist;
    if (turned || r1p_sun_dir.distance_to(dir) > 0.002f)
    {
        r1p_sun_dir = dir;
        turned = true;
    }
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
    // Дальняя карта -- основная доля треугольников кадра (весь лес вокруг), а меняется в ней мало: она перерисовывается
    // раз в ps_r1p_sun_far_period кадров либо когда камера ушла или отвернулась; ближняя -- в остальные кадры.
    const bool use_near = ps_r1p_sun_near >= 1.f && ps_r1p_sun_near < half * 0.7f;
    const bool draw_far = turned || !use_near || Device.dwFrame - r1p_sun_far_frame >= u32(ps_r1p_sun_far_period) ||
        r1p_sun_eye.distance_to(Device.vCameraPosition) > 3.f || r1p_sun_look.dotproduct(forward) < 0.85f;
    const bool draw_near = use_near && (!draw_far || ps_r1p_sun_far_period < 2 || r1p_shadow_near.x <= 0.f || turned);
    Fvector center;
    float cx, cy;
    if (draw_far)
    {
        square(half, center, cx, cy);
        r1p_sun_center.set(cx, cy, floorf(center.dotproduct(dir) / texel) * texel);
        r1p_sun_eye = Device.vCameraPosition;
        r1p_sun_look = forward;
        r1p_sun_half = half;
        r1p_sun_far_frame = Device.dwFrame;
    }
    cx = r1p_sun_center.x;
    cy = r1p_sun_center.y;
    const float cz = r1p_sun_center.z;

    constexpr float back = 250.f; // запас к солнцу: высокие кастеры за пределами квадрата
    const float z_near = 1.f, z_far = back + 4.f * half;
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

    const bool whole = draw_far && (draw_near || !use_near);
#if defined(USE_VK)
    // Вторая половина атласа в этом кадре не трогается: проход ограничен своей, чужая не загружается в плитки.
    if (!whole)
        vk_backend_set_depth_area(RCache.context_id, Target->rt_smap_depth->pRT, draw_far ? 0 : size, 0, size, size);
#endif
    RCache.set_RT(0);
    RCache.set_ZB(Target->rt_smap_depth->pRT);
    if (whole)
        RCache.ClearZB(Target->rt_smap_depth, 1.f, 0);
    else
    {
        const int left = draw_far ? 0 : int(size);
        const Irect rect = { left, 0, left + int(size), int(size) };
        RCache.ClearZBRect(Target->rt_smap_depth->pRT, 1.f, 1, &rect);
    }

    // Дальняя обновилась без ближней: сдвиг ближней -- уже от нового центра, сама она прежняя.
    if (!use_near)
        r1p_shadow_near.set(0.f, 0.f, 0.f, 0.f);
    const auto set_near = [&](float x, float y) {
        const float extent = ps_r1p_sun_near, k = half / extent;
        r1p_shadow_near.set(k, 0.5f - 0.5f * k + (cx - x) / (2.f * extent), 0.5f - 0.5f * k + (cy - y) / (2.f * extent),
            (cz - r1p_sun_near_center.z) / (z_far - z_near));
    };
    for (u32 map = 0; map < 2; ++map)
    {
        if (map ? !draw_near : !draw_far)
            continue;
        const float extent = map ? ps_r1p_sun_near : half;
        float x = cx, y = cy;
        if (map)
        {
            square(extent, center, x, y);
            r1p_sun_near_center.set(x, y, cz);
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

#if defined(USE_VK)
    if (!whole)
        vk_backend_set_depth_area(RCache.context_id, 0, 0, 0, 0, 0);
#endif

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
    if (draw_far)
        r1p_shadow_matrix.mul(bias, far_combine);
    if (use_near)
        set_near(r1p_sun_near_center.x, r1p_sun_near_center.y);
    r1p_shadow_params.set(1.f, 1.f / float(size), texel * 1.5f, 0.03f / (z_far - z_near));
}
} // namespace xray::render::RENDER_NAMESPACE
