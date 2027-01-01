#include "stdafx.h"

#include "Layers/xrRender/FBasicVisual.h"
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
    const float rain = env.rain_density;
    float wet = ps_r1p_wet ? std::max(RImplementation.r1p_wetness, 0.f) : 0.f;
    if (ps_r1p_wet > 1)
        wet = 1.f; // круги от капель и потёки -- только в настоящий дождь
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
constexpr float WATER_CELL = R1P_WATER_CELL;
}

// Воду ищем в карте столкновений -- по материалу «жидкость». Один раз на уровень.
void CRender::build_r1p_water_map()
{
    auto& map = r1p_water_map;
    map.built = true;

    // То же условие, по которому поверхность попадает в искажения (r__dsgraph_build.cpp) -- так отмечена вода.
    r1p_water_boxes.clear();
    for (const dxRender_Visual* visual : Visuals)
    {
        const Shader* shader = visual ? visual->shader._get() : nullptr;
        const ShaderElement* special = shader ? shader->E[4]._get() : nullptr;
        const Fbox& box = visual ? visual->vis.box : Fbox{};
        if (special && special->flags.bDistort && box.vMax.y - box.vMin.y < 1.f)
            r1p_water_boxes.push_back(box);
    }
    Msg("* R1P: водных поверхностей %u", u32(r1p_water_boxes.size()));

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
        bounds.vMin.y, bounds.vMax.y, u32(timer.GetElapsed_ms()));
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

// Без карты теней солнцу ходить нельзя: тени на земле нарисованы в картах света раз и навсегда.
bool CRender::is_sun_static() { return !ps_r1p || !ps_r1p_sun_path || !ps_r1p_sun_shadow; }

// Солнце ходит по небу (CEnvDescriptorMixer::lerp), а карты света и картины неба сделаны под одно его место. Здесь --
// насколько оно оттуда ушло (r1p_sun_baked в common.h) и как повернуть небо, чтобы светлое пятно картины шло за солнцем.
void CRender::update_r1p_sun_path()
{
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    float turn[2] = { env.sky_rotation, env.sky_rotation };
    r1p_sun_path.set(0.f, 1.f, 0.f, 0.f);
    if (!is_sun_static() && env.use_dynamic_sun_dir)
    {
        const float azimuth = atan2f(-env.sun_dir.x, -env.sun_dir.z); // 0 -- север (+Z), 90 -- восток (+X)
        for (u32 i = 0; i < 2; ++i)
        {
            if (r1p_sky_glow[i] >= 0.f)
                turn[i] = azimuth - deg2rad(r1p_sky_glow[i]);
        }
        if (const light* sun = (const light*)Lights.sun._get())
        {
            Fvector baked;
            baked.set(sun->ldata.direction).normalize_safe();
            static const light* logged = nullptr;
            if (logged != sun)
            {
                logged = sun;
                Msg("* Солнце карт света: азимут %.0f, высота %.0f", rad2deg(angle_normalize(atan2f(-baked.x, -baked.z))), rad2deg(asinf(-baked.y)));
            }
            const float k = clampr((baked.dotproduct(env.sun_dir) - 0.82f) / (0.985f - 0.82f), 0.f, 1.f); // 35 и 10 градусов
            r1p_sun_path.x = 1.f - k * k * (3.f - 2.f * k);
        }
        r1p_sun_path.y = std::min(0.4f - 1.2f * env.sun_dir.y, 1.5f); // трава: низкое солнце землю почти не освещает
    }
    r1p_sky_rot.set(_sin(turn[0]), _cos(turn[0]), _sin(turn[1]), _cos(turn[1]));
}

void CRender::update_r1p_wetness()
{
    if (!r1p_full() || r1_in_scope_view)
        return;
    if (!r1p_water_map.built && g_pGameLevel && !g_pGamePersistent->MainMenuActiveOrLevelNotExist())
        build_r1p_water_map();
    update_r1p_water_window();
    update_r1p_shore();
    const float rain = g_pGamePersistent->Environment().CurrentEnv.rain_density;
    // Лужи собирает и слабый дождь: в погоде «Тени Чернобыля» его сила всего 0.05..0.2. Порог луж в шейдере -- 0.35..0.42,
    // сильный дождь (от 0.65) даёт полную влажность.
    const float target = rain > 0.01f ? std::min(0.62f + 0.58f * rain, 1.f) : 0.f;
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
    const float raining = clampr(rain * 10.f, 0.f, 1.f);
    const float full = clampr((wet - 0.35f) / 0.45f, 0.f, 1.f);
    r1p_wet_now.x = ps_r1p_wet ? wet * (wet + (1.f - wet) * raining) : 0.f;
    r1p_wet_now.y = 0.57f + 0.2f * (1.f - full * full * (3.f - 2.f * full));
    r1p_wet_now.z = r1p_drips_found && ps_r1p_wet ? raining : 0.f;
    r1p_wet_now.w = 0.05f; // рябь от ветра
    // Меньше 0,004 поверхности уровня уже сухие (r1p_wetness_at), модели -- туда же.
    if (!ps_r1p_wet || wet < 0.004f)
        r1p_wet_now.x = 0.f;
}

// Что верно для всего кадра -- видеочип получает шейдер без лишнего кода (r1p_known_* в common.h).
void CRender::update_r1p_hints() const
{
#if defined(USE_VK)
    u32 known = 0;
    if (ps_r1p && !r1_in_scope_view)
    {
        if (r1p_shadow_params.x <= 0.f)
            known |= R1P_HINT_NO_SUN;
        if (r1p_full())
        {
            if (r1p_wet_now.x <= 0.f)
                known |= R1P_HINT_DRY;
            // Зеркало (r1p_refl_world 1) и сухая погода обходятся без этого кода и так.
            if (!(known & R1P_HINT_DRY) || Device.dwFrame - r1p_water_frame < 30)
            {
                if (ps_r1p_refl_world == 2 && !ps_r_ssr_mode)
                    known |= R1P_HINT_NO_SSR;
                else if (!ps_r1p_refl_world)
                    known |= R1P_HINT_NO_WORLD | (ps_r_ssr_mode ? 0 : R1P_HINT_NO_SSR);
            }
            known |= ps_r1p_parallax == 0 ? 192 : ps_r1p_parallax == 1 ? 64 : 128;
        }
    }
    g_vk_r1p_hints = known;
#endif
}

// Тень предмета, протянутая по лучам солнца, может попасть в кадр.
static bool r1p_sun_shadow_visible(const CRender::r1p_caster& caster, const Fvector& dir)
{
    const CFrustum& view = RImplementation.ViewBase;
    Fvector end;
    end.mad(caster.pos, dir, 60.f);
    for (size_t i = 0; i < view.p_count; ++i)
    {
        if (view.planes[i].classify(caster.pos) > caster.radius && view.planes[i].classify(end) > caster.radius)
            return false;
    }
    return true;
}

static const CRender::r1p_sun_item* find_item(const xr_vector<CRender::r1p_sun_item>& items, const IRenderable* object)
{
    const auto it = std::lower_bound(items.begin(), items.end(), object,
        [](const CRender::r1p_sun_item& item, const IRenderable* o) { return item.object < o; });
    return it != items.end() && it->object == object ? &*it : nullptr;
}

// Подвижные предметы, которые с прошлой съёмки не шевельнулись, снимаются вместе с уровнем; остальные -- каждый кадр.
void CRender::bake_r1p_sun_items(r1p_sun_layer& layer, const Fvector& right, const Fvector& up, const Fvector& dir)
{
    gather_r1p_casters();
    static xr_vector<r1p_sun_item> items;
    items.clear();
    for (r1p_caster& caster : r1p_casters)
    {
        if (caster.viewer || _abs(caster.pos.dotproduct(right) - layer.center.x) > layer.half + caster.radius ||
            _abs(caster.pos.dotproduct(up) - layer.center.y) > layer.half + caster.radius ||
            !r1p_sun_shadow_visible(caster, dir))
            continue;
        const r1p_sun_item* old = find_item(layer.items, caster.object);
        const u32 pose = r1p_pose(caster);
        items.push_back({ caster.object, pose, old && old->pose == pose });
        if (items.back().baked)
            add_r1p_caster(caster);
    }
    std::sort(items.begin(), items.end(), [](const r1p_sun_item& a, const r1p_sun_item& b) { return a.object < b.object; });
    layer.items.swap(items);
}

// Предметы, сдвинувшиеся после съёмки неподвижного: их сумма поз, при add -- ещё и в список отрисовки.
u32 CRender::r1p_sun_moving(const r1p_sun_layer& layer, const Fvector& right, const Fvector& up, const Fvector& dir,
    const r1p_sun_layer* inner, bool add)
{
    gather_r1p_casters();
    u32 poses = 0;
    for (r1p_caster& caster : r1p_casters)
    {
        const float x = caster.pos.dotproduct(right), y = caster.pos.dotproduct(up);
        if (_abs(x - layer.center.x) > layer.half + caster.radius || _abs(y - layer.center.y) > layer.half + caster.radius)
            continue;
        // Тень лежит на той же точке карты, что и предмет: внутри ближней карты дальняя не читается (r1p_sun_mask).
        if (inner && std::max(_abs(x - inner->center.x), _abs(y - inner->center.y)) + caster.radius < inner->half * 0.8f)
            continue;
        if (!r1p_sun_shadow_visible(caster, dir))
            continue;
        const u32 pose = r1p_pose(caster);
        const r1p_sun_item* item = caster.viewer ? nullptr : find_item(layer.items, caster.object);
        if (item && item->baked && item->pose == pose)
            continue;
        poses += pose * 2654435761u;
        if (add)
            add_r1p_caster(caster);
    }
    return poses;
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
    // live: движущиеся -- каждый кадр поверх отдельно снятой неподвижной части каждой карты.
    const bool live = ps_r1p_shadow_live && Target->rt_r1p_smap_static && Target->rt_r1p_smap_static->pRT;
    bool turned = !valid || r1p_sun_far.half != ps_r1p_sun_dist || r1p_sun_live != live;
    r1p_sun_live = live;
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
    // раз в ps_r1p_sun_far_period кадров либо когда камера ушла или отвернулась; ближняя -- в другие кадры (live -- тоже
    // раз в столько же, без live -- в каждый из них).
    r1p_sun_layer &far_map = r1p_sun_far, &near_map = r1p_sun_close;
    const auto stale = [&](const r1p_sun_layer& layer, float shift) {
        return Device.dwFrame - layer.frame >= u32(ps_r1p_sun_far_period) ||
            layer.eye.distance_to(Device.vCameraPosition) > shift || layer.look.dotproduct(forward) < 0.85f;
    };
    const bool use_near = ps_r1p_sun_near >= 1.f && ps_r1p_sun_near < half * 0.7f;
    const bool draw_far = turned || !use_near || stale(far_map, 3.f);
    const bool draw_near = use_near &&
        (turned || r1p_shadow_near.x <= 0.f || ps_r1p_sun_far_period < 2 || near_map.half != ps_r1p_sun_near ||
            (live ? stale(near_map, 1.5f) && (!draw_far || Device.dwFrame - near_map.frame > u32(ps_r1p_sun_far_period)) : !draw_far));
    const auto place = [&](r1p_sun_layer& layer, float extent) {
        Fvector center;
        float x, y;
        square(extent, center, x, y);
        layer.center.set(x, y, &layer == &far_map ? floorf(center.dotproduct(dir) / texel) * texel : far_map.center.z);
        layer.eye = Device.vCameraPosition;
        layer.look = forward;
        layer.half = extent;
        layer.frame = Device.dwFrame;
    };
    if (draw_far)
        place(far_map, half);

    constexpr float back = 250.f; // запас к солнцу: высокие кастеры за пределами квадрата
    const float z_near = 1.f, z_far = back + 4.f * half;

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

    ref_rt& atlas = Target->rt_smap_depth; // дальняя карта слева, ближняя справа
    // Участок цели: проход ограничен им, соседняя карта не загружается в плитки видеочипа и не стирается.
    const auto begin = [&](ref_rt& target, u32 left, bool fresh) {
#if defined(USE_VK)
        vk_backend_next_depth_area(target->pRT, left, 0, size, size);
        RCache.set_RT(0);
        RCache.set_ZB(target->pRT);
        if (fresh)
            RCache.ClearZB(target, 1.f, 0);
#else
        RCache.set_RT(0);
        RCache.set_ZB(target->pRT);
        const Irect rect = { int(left), 0, int(left + size), int(size) };
        if (fresh)
            RCache.ClearZBRect(target->pRT, 1.f, 1, &rect);
#endif
    };
    const auto flush = [&](u32 left, const Fmatrix& view, const Fmatrix& project) {
        RCache.SetViewport({ float(left), 0.f, float(size), float(size), 0.f, 1.f });
        RCache.set_Stencil(FALSE);
        RCache.set_xform_view(view);
        RCache.set_xform_project(project);
        RCache.set_Constants((R_constant_table*)nullptr);
        dsgraph.render_graph(0);
        dsgraph.render_graph(1);
    };
    // Уровень (и подвижные, если moving) в квадрате карты; матрицы -- для отрисовки.
    const auto build = [&](r1p_sun_layer& layer, bool moving) {
        Fmatrix &view = layer.view, &project = layer.project;
        Fvector pos;
        pos.mul(right, layer.center.x).mad(up, layer.center.y).mad(dir, layer.center.z - back);
        Fmatrix combine;
        view.build_camera_dir(pos, dir, up);
        project.build_projection_ortho(2.f * layer.half, 2.f * layer.half, z_near, z_far);
        combine.mul(project, view);

        dsgraph.o.view_pos.mad(pos, dir, back - 1000.f);
        dsgraph.o.xform = combine;
        dsgraph.o.view_frustum.CreateFromMatrix(combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
        dsgraph.o.spatial_types = moving ? STYPE_RENDERABLE : 0;
        dsgraph.r_pmask(true, true);
        dsgraph.build_subspace();
#if defined(USE_VK)
        vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
#endif
    };

    if (draw_near)
        place(near_map, ps_r1p_sun_near);

    // Одна карта: неподвижное -- если пора, движущиеся -- поверх, когда шевельнулись. inner -- карта, что её заслоняет.
    const auto render = [&](r1p_sun_layer& layer, u32 left, bool fresh, const r1p_sun_layer* inner) {
        if (fresh)
        {
            build(layer, !live);
            if (live)
                bake_r1p_sun_items(layer, right, up, dir);
            begin(live ? Target->rt_r1p_smap_static : atlas, left, true);
            flush(left, layer.view, layer.project);
        }
        if (!live)
            return;
        const u32 top = r1p_sun_moving(layer, right, up, dir, inner, false);
        if (fresh || top != layer.top)
        {
#if defined(USE_VK)
            vk_backend_next_depth_area(0, 0, 0, 0, 0); // очистка и проход неподвижной части закончены
            const Irect area = { int(left), 0, int(left + size), int(size) };
            vk_backend_copy_depth_areas(Target->rt_r1p_smap_static->pRT, atlas->pRT, &area, 1);
#endif
            if (top)
            {
                dsgraph.marker++;
                dsgraph.r_pmask(true, true);
                r1p_sun_moving(layer, right, up, dir, inner, true);
                begin(atlas, left, false);
                flush(left, layer.view, layer.project);
            }
        }
        layer.top = top;
    };
    render(far_map, 0, draw_far, use_near ? &near_map : nullptr);
    if (use_near)
        render(near_map, size, draw_near, nullptr);
#if defined(USE_VK)
    vk_backend_next_depth_area(0, 0, 0, 0, 0);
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
    {
        Fmatrix combine;
        combine.mul(far_map.project, far_map.view);
        r1p_shadow_matrix.mul(bias, combine);
    }
    // Сдвиг ближней считается заново и тогда, когда обновилась одна дальняя.
    if (use_near)
    {
        const float extent = near_map.half, k = half / extent;
        r1p_shadow_near.set(k, 0.5f - 0.5f * k + (far_map.center.x - near_map.center.x) / (2.f * extent),
            0.5f - 0.5f * k + (far_map.center.y - near_map.center.y) / (2.f * extent),
            (far_map.center.z - near_map.center.z) / (z_far - z_near));
    }
    else
        r1p_shadow_near.set(0.f, 0.f, 0.f, 0.f);
    r1p_shadow_params.set(1.f, 1.f / float(size), texel * 1.5f, 0.03f / (z_far - z_near));
}
} // namespace xray::render::RENDER_NAMESPACE
