#include "stdafx.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/IRenderable.h"

// Отражения «Улучшенного R1» (renderer_vk_r1p) для луж и воды; читают их r1p_reflect и r1p_world_refl в common.h.
//  1. Небо -- кубы погоды, всегда.
//  2. Зеркало (r1p_refl_world 1): мир снимает камера, отражённая в плоскости воды или земли у ближних луж. Статика и
//     подвижное (r_ssr_mode), в малую цель; в альфе -- глубина: по ней шейдер поправляет лужи выше и ниже плоскости.
//     Карта мира (r1p_refl_world 2) -- прежний способ: дешевле, но на бегу отражения прыгают и двоятся. Шесть граней вокруг камеры, за кадр снимается одна. Только статика. В атласе две карты:
//     готовая и снимаемая -- иначе на бегу грани с новой точки читались бы от старой, и отражение дёргалось.
//     В альфе -- расстояние (1 -- вплотную, 0 -- небо): по нему шейдер уточняет точку попадания.
//  3. Отражения с экрана (r_ssr_mode, при r1p_refl_world 0 и 2): уменьшенная копия прошлого кадра, в альфе -- глубина. Только подвижные предметы:
//     статику уже дала карта мира. Луч шагает лишь внутри их шаров (r1p_refl_dyn); нет таких в кадре -- нет и шагов.
//  4. Затенение углов и стыков (r1p_ao) -- не отражение, но лежит вместе с копией кадра: см. copy_r1p_ssr.
// Копии 2 и 3 нужны, только пока на экране мокро или есть вода: в сухую погоду ни проходов, ни сброса кадра из памяти
// тайлов нет.

namespace xray::render::RENDER_NAMESPACE
{
extern float r_ssaDISCARD, r_ssaLOD_A, r_ssaLOD_B, r_ssaGLOD_start, r_ssaGLOD_end;

namespace
{
constexpr u32 FACE = R1P_REFL_FACE;
constexpr float Z_NEAR = 0.3f;
constexpr float BLEND = 0.25f; // за сколько секунд новая карта сменяет прошлую
constexpr float STEP = 1.f; // и через сколько метров пути снимается
// Порядок и оси -- как у точечного источника в R1P_LightShadow.cpp.
const Fvector face_dir[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
const Fvector face_up[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };

// Зеркало рисует подвижное само (r_ssr_mode включает его и там): это дешевле шагов по прошлому кадру, ради которого мир
// к тому же нельзя рисовать сразу на экран. С картой мира подвижное дают отражения с экрана.
u32 r1p_screen_refl()
{
    return ps_r1p_refl_world == 1 ? 0 : ps_r_ssr_mode;
}
} // namespace

// x -- дальность луж, м; y -- карта мира: 0 нет, 1 + половина атласа, 3 -- зеркало; z -- шагов луча по экрану (0 -- выключено); w -- дальность карты мира
void cl_r1p_refl::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    if (R.r1p_mirror_pass) // альфа зеркала = w / дальность, а gl_FragCoord.w = 1 / w
    {
        cmd_list.set_c(C, ps_r1p_wet_dist, 0.f, 0.f, 1.f / R.r1p_mirror_dist);
        return;
    }
    cmd_list.set_c(C, ps_r1p_wet_dist, R.r1p_refl_pass ? 0.f : R.r1p_mirror_on ? 3.f : R.r1p_refl_ready ? 1.f + float(R.r1p_refl_front) : 0.f,
        R.r1p_ssr_ready && R.r1p_refl_dyn_count && r1p_screen_refl() && !R.r1p_refl_pass ? 4.f + 4.f * r1p_screen_refl() : 0.f,
        R.r1p_mirror_on ? R.r1p_mirror_dist : ps_r1p_refl_dist);
}
void cl_r1p_refl_pos::setup(CBackend& cmd_list, R_constant* C)
{
    const Fvector& p = RImplementation.r1p_refl_pos;
    cmd_list.set_c(C, p.x, p.y, p.z, ps_r1p_refl_power);
}
// xyz -- откуда снята прошлая карта мира, w -- какая доля точек ещё читает её
void cl_r1p_refl_prev::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    if (R.r1p_mirror_on) // у зеркала -- доля цели, занятая кадром, и её размер
    {
        cmd_list.set_c(C, R.r1p_mirror_u, R.r1p_mirror_v, float(R.Target->rt_r1p_refl->dwWidth), float(R.Target->rt_r1p_refl->dwHeight));
        return;
    }
    const Fvector& p = R.r1p_refl_prev_pos;
    cmd_list.set_c(C, p.x, p.y, p.z, R.r1p_refl_prev_part());
}
// x -- на какой глубине вода у берега становится полной, м (0 -- граница резкая); y, z -- карта дна (R1P_Shore.cpp). Без неё
// нужен прошлый кадр с глубиной.
void cl_r1p_water::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    const bool map = ps_r1p_shore_map && R.r1p_shore.ready && ps_r1p_water_shore > 0.f;
    constexpr float side = R.r1p_shore.SIZE * R.r1p_shore.CELL;
    cmd_list.set_c(C, (map || R.r1p_ssr_ready) && !R.r1p_refl_pass ? ps_r1p_water_shore : 0.f, map ? 1.f / side : 0.f, side * 0.5f - 2.f, 0.f);
}
// x -- щели текстур (r1p_cavity), y -- углы и стыки (r1p_corner_ao), zw -- тексель копии прошлого кадра
void cl_r1p_ao::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    if (R.r1p_refl_pass || !R.Target || !R.Target->rt_r1p_ssr)
    {
        cmd_list.set_c(C, 0.f, 0.f, 1.f, 1.f);
        return;
    }
    const auto& rt = R.Target->rt_r1p_ssr;
    cmd_list.set_c(C, ps_r1p_ao, R.r1p_ao_ready && !R.r1_in_scope_view ? ps_r1p_ao : 0.f, 1.f / float(rt->dwWidth), 1.f / float(rt->dwHeight));
}
void cl_r1p_ssr_matrix::setup(CBackend& cmd_list, R_constant* C) { cmd_list.set_c(C, RImplementation.r1p_ssr_matrix); }

void cl_r1p_mirror_matrix::setup(CBackend& cmd_list, R_constant* C) { cmd_list.set_c(C, RImplementation.r1p_mirror_matrix); }

void cl_r1p_refl_dyn::setup(CBackend& cmd_list, R_constant* C)
{
    for (u32 i = 0; i < R1P_REFL_DYNAMIC; ++i)
        cmd_list.set_ca(C, i, RImplementation.r1p_refl_dyn[i]);
}

float CRender::r1p_refl_prev_part() const
{
    const float age = Device.fTimeGlobal - r1p_refl_time;
    return r1p_refl_blend && age >= 0.f && age < BLEND ? 1.f - age / BLEND : 0.f;
}

void CRender::invalidate_r1p_reflections()
{
    r1p_refl_ready = r1p_ssr_ready = r1p_ao_ready = r1p_mirror_on = false;
    r1p_refl_faces = 0;
}

bool CRender::r1p_reflections_wanted() const
{
    // Лужи начинаются с влажности 0.35 (r1p_wetness_at); вода отмечается при отрисовке (render_sorted).
    return r1p_full() && !r1_in_scope_view && g_pGameLevel && !g_pGamePersistent->MainMenuActiveOrLevelNotExist() &&
        ((ps_r1p_wet && (r1p_wetness > 0.35f || ps_r1p_wet > 1)) || Device.dwFrame - r1p_water_frame < 30);
}

// Копия цвета с расстоянием в альфе. scale.xy -- доля источника, занятая кадром.
void CRender::r1p_refl_copy(ref_shader& shader, const ref_rt& target, float x, float y, float w, float h, const Fvector4& depth,
    const Fvector4& region)
{
    RCache.set_RT(target->pRT);
    RCache.set_ZB(0);
    RCache.SetViewport({ x, y, w, h, 0.f, 1.f });
    RCache.set_Stencil(FALSE);

    u32 offset;
    auto* pv = (FVF::TL*)Vertex.Lock(4, Target->g_r1p_copy.stride(), offset);
    // r1p_copy.vs берёт из вершин только углы: 0 или 1.
    pv[0].set(0.f, 0.f, 0.f, 1.f, 0xffffffff, 0.f, 0.f);
    pv[1].set(0.f, 1.f, 0.f, 1.f, 0xffffffff, 0.f, 1.f);
    pv[2].set(1.f, 0.f, 0.f, 1.f, 0xffffffff, 1.f, 0.f);
    pv[3].set(1.f, 1.f, 0.f, 1.f, 0xffffffff, 1.f, 1.f);
    Vertex.Unlock(4, Target->g_r1p_copy.stride());

    static shared_str s_depth = "r1p_copy_depth", s_region = "r1p_copy_region";
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Shader(shader);
    RCache.set_c(s_depth, depth);
    RCache.set_c(s_region, region);
    RCache.set_Geometry(Target->g_r1p_copy);
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

// Подвижные предметы, которые могут попасть в отражение: видимые камере, самые крупные на экране.
void CRender::collect_r1p_refl_dynamic()
{
    constexpr float RANGE = 40.f; // дальше сталкер в луже -- пара точек
    r1p_refl_dyn_count = 0;
    for (Fvector4& s : r1p_refl_dyn)
        s.set(0.f, 0.f, 0.f, 0.f); // радиус 0 -- конец списка
    if (!r1p_screen_refl() || !r1p_reflections_wanted())
        return;

    static xr_vector<ISpatial*> found;
    static xr_vector<std::pair<float, Fsphere>> best;
    best.clear();
    g_pGamePersistent->SpatialSpace.q_frustum(found, 0, STYPE_RENDERABLE, ViewBase);
    for (ISpatial* spatial : found)
    {
        const Fsphere& s = spatial->GetSpatialData().sphere;
        const float dist = Device.vCameraPosition.distance_to(s.P);
        if (s.R < 0.15f || dist < s.R || dist - s.R > RANGE) // мелочь; сам игрок
            continue;
        IRenderable* renderable = spatial->dcast_Renderable();
        if (!renderable || renderable->renderable_HUD())
            continue;
        IRenderVisual* visual = renderable->GetRenderData().visual;
        if (!visual || visual->dcast_ParticleCustom())
            continue;
        Fbox box;
        box.set(s.P, s.P);
        box.grow(s.R);
        if (HOM.visible(box))
            best.emplace_back(s.R / dist, s);
    }
    r1p_refl_dyn_count = std::min<u32>(u32(best.size()), R1P_REFL_DYNAMIC);
    std::partial_sort(best.begin(), best.begin() + r1p_refl_dyn_count, best.end(),
        [](const auto& a, const auto& b) { return a.first > b.first; });
    // Запас: картинка -- прошлого кадра, предмет с тех пор сдвинулся.
    for (u32 i = 0; i < r1p_refl_dyn_count; ++i)
        r1p_refl_dyn[i].set(best[i].second.P.x, best[i].second.P.y, best[i].second.P.z, best[i].second.R + 0.1f);
}

// Мир в rt_r1p_face: общая часть зеркала и карты мира; подвижное -- только в зеркале. cull -- чем отбирать видимое, project -- чем рисовать.
void CRender::render_r1p_refl_world(const Fmatrix& view, Fmatrix project, Fmatrix cull, const Fvector& pos, float w, float h, bool moving, const ref_rt& target, const float* water)
{
    auto& dsgraph = get_imm_context();
    const auto saved_options = dsgraph.o;
    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.o.is_main_pass = false;
    dsgraph.o.use_hom = false;
    dsgraph.o.precise_portals = false;
    dsgraph.o.portal_traverse_flags = 0;
    dsgraph.o.spatial_traverse_flags = 0;
    dsgraph.o.spatial_types = moving ? STYPE_RENDERABLE : 0;
    dsgraph.o.sector_id = last_sector_id != IRender_Sector::INVALID_SECTOR_ID ? last_sector_id : largest_sector_id;
    dsgraph.o.view_pos = pos;
    dsgraph.o.xform = cull;
    dsgraph.o.view_frustum.CreateFromMatrix(cull, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
    if (water && *water > -flt_max) // под плоскостью всё срежет ближняя плоскость: дно и низины незачем и обсчитывать
    {
        Fplane below;
        below.n.set(0.f, -1.f, 0.f);
        below.d = *water - 0.05f;
        dsgraph.o.view_frustum._add(below);
    }
    dsgraph.r_pmask(true, false);
    r1p_refl_pass = true;
    dsgraph.build_subspace();

    // Прозрачное и вода сюда не идут; их списки не должны достаться основному кадру.
    dsgraph.mapSorted.clear();
    dsgraph.mapDistort.clear();

#if defined(USE_VK)
    vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
#endif
    RCache.set_RT(target->pRT);
    RCache.set_ZB(Target->rt_r1p_face_zb->pRT);
    RCache.SetViewport({ 0.f, 0.f, w, h, 0.f, 1.f });
    RCache.ClearRT(target->pRT, Fcolor().set(0.f, 0.f, 0.f, water ? 2.f : 0.f)); // 2 -- небо
    RCache.ClearZB(Target->rt_r1p_face_zb, 1.f, 0);
    RCache.set_Stencil(FALSE);
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(view);
    RCache.set_xform_project(project);
    RCache.set_Constants((R_constant_table*)nullptr);
    dsgraph.render_graph(0);
    // Дальние деревья и постройки -- плоские замены; без них предметы появлялись в отражении, лишь когда к ним подойдёшь.
    dsgraph.render_lods(true, false);
    dsgraph.render_lods(false, true);
    r1p_refl_pass = false;
    dsgraph.o = saved_options;
}

// Высота плоскости зеркала: ближняя вода или земля вокруг игрока; bottom -- откуда начинать снимать.
float CRender::find_r1p_mirror_level(bool& water, float& bottom)
{
    // Высота зависит только от места: лучи вперёд по взгляду двигали плоскость при повороте, и отражения плыли.
    const Fvector& eye = Device.vCameraPosition;
    const float radius = ps_r1p_wet_dist; // дальше ни луж, ни мира в воде нет
    float near_water = -flt_max, near_dist = radius + 2.f * R1P_WATER_CELL;
    // Видна ли отражающая поверхность -- с запасом на поворот. На высоту плоскости это не влияет, только на «снимать или нет».
    constexpr float TURN = deg2rad(15.f);
    const float half_y = deg2rad(Device.fFOV) * 0.5f, half_x = atanf(tanf(half_y) / Device.fASPECT);
    const float half_view = _sqrt(_sqr(half_x) + _sqr(half_y)) + TURN;
    bool water_seen = false;
    const auto& map = r1p_water_map;
    if (!map.level.empty() && Device.dwFrame - r1p_water_frame < 30)
    {
        const int cx = iFloor((eye.x - map.x) / R1P_WATER_CELL), cz = iFloor((eye.z - map.z) / R1P_WATER_CELL), r = iCeil(near_dist / R1P_WATER_CELL);
        for (int z = std::max(cz - r, 0); z <= std::min(cz + r, int(map.h) - 1); ++z)
            for (int x = std::max(cx - r, 0); x <= std::min(cx + r, int(map.w) - 1); ++x)
            {
                const float level = map.level[size_t(z) * map.w + x];
                const float dist = R1P_WATER_CELL * _sqrt(float(_sqr(x - cx) + _sqr(z - cz)));
                if (level > -flt_max && level < eye.y && eye.y - level < 30.f && dist < near_dist)
                {
                    near_water = level;
                    near_dist = dist;
                }
            }
    }

    if (Device.dwFrame - r1p_water_frame < 30)
        for (const Fbox& box : r1p_water_boxes)
        {
            const float dx = std::max({ box.vMin.x - eye.x, eye.x - box.vMax.x, 0.f }), dz = std::max({ box.vMin.z - eye.z, eye.z - box.vMax.z, 0.f });
            const float level = box.vMax.y, dist = _sqrt(dx * dx + dz * dz);
            if (level >= eye.y || eye.y - level >= 30.f || dist >= radius)
                continue;
            if (dist < near_dist || (dist == near_dist && level > near_water))
            {
                near_water = level;
                near_dist = dist;
            }
            if (!water_seen)
            {
                Fvector to;
                float size;
                box.getsphere(to, size);
                to.sub(eye);
                const float length = to.magnitude();
                water_seen = length <= size || acosf(clampr(to.dotproduct(Device.vCameraDirection) / length, -1.f, 1.f)) - asinf(size / length) < half_view;
            }
        }

    // Земля: шестнадцать точек вокруг игрока, по две за снимок, и середина из них -- рельс или яма её не сдвигают.
    static CDB::COLLIDER xrc;
    const CDB::MODEL* model = g_pGameLevel->ObjectSpace.GetStaticModel();
    const bool restart = r1p_ground_pos.distance_to_sqr(eye) > _sqr(5.f);
    r1p_ground_pos = eye;
    constexpr u32 COUNT = R1P_GROUND_POINTS;
    for (u32 k = 0; k < (restart ? COUNT : 2u); ++k)
    {
        const u32 n = r1p_ground_next++ % COUNT;
        const float angle = PI_MUL_2 * float(n) / 8.f, d = n < 8 ? 2.f : 6.f;
        xrc.ray_query(CDB::OPT_CULL | CDB::OPT_ONLYNEAREST, model, { eye.x + d * _cos(angle), eye.y, eye.z + d * _sin(angle) }, { 0.f, -1.f, 0.f }, 15.f);
        r1p_ground[n] = xrc.r_count() ? eye.y - xrc.r_begin()->range : -flt_max;
    }
    float sorted[COUNT];
    u32 found = 0;
    for (const float y : r1p_ground)
        if (y > -flt_max)
            sorted[found++] = y;
    std::sort(sorted, sorted + found);
    const float ground = found ? sorted[found / 2] : -flt_max;

    // Луж нет -- плоскость достаётся воде; есть -- только той, что стоит над землёй вокруг игрока. Одной близости мало:
    // озеро заходит под берег и причал, и лужи наверху снимались бы с его уровня, на метры ниже.
    const bool puddles = r1p_wet_now.x > 0.01f;
    water = near_water > -flt_max && (!puddles || ground == -flt_max || (near_dist < 8.f && near_water > ground - (r1p_mirror_water ? 0.3f : 0.1f)));
    r1p_mirror_water = water;
    const float level = water ? near_water : ground;
    // Лужи видны, если нижний край кадра достаёт до земли в их радиусе.
    const bool puddles_seen = puddles && ground > -flt_max &&
        asinf(clampr(Device.vCameraDirection.y, -1.f, 1.f)) - half_y - TURN < -atanf((eye.y - ground) / radius);
    if (!water_seen && !puddles_seen)
        return -flt_max; // отражать нечему
    // Обрезка -- чуть ниже, если вода под берегом: отражается и сам берег. Но не больше полуметра: сваи под причалом
    // встали бы перед миром из луж.
    bottom = near_water > -flt_max ? std::min(level, std::max(near_water, level - 0.5f)) : level;
    return level;
}

void CRender::render_r1p_mirror()
{
    ZoneScoped;
    const Fvector& eye = Device.vCameraPosition;
    // Через кадр хватает: снимок хранит глубину и свою матрицу, и шаг камеры за кадр шейдер поправляет. Поворот быстрее
    // запаса поля зрения и прыжок -- снимаем сразу.
    // Камера стоит -- картинка та же, меняется только листва на ветру: хватает каждого третьего кадра.
    const u32 age = Device.dwFrame - r1p_mirror_frame;
    if (r1p_mirror_on && age < 3 && !ps_r_ssr_mode && r1p_mirror_eye.distance_to_sqr(eye) < _sqr(0.002f) &&
        r1p_mirror_dir.distance_to_sqr(Device.vCameraDirection) < _sqr(0.0005f))
        return;
    if (r1p_mirror_on && age == 1 && r1p_mirror_dir.dotproduct(Device.vCameraDirection) > 0.9998f &&
        r1p_mirror_eye.distance_to_sqr(eye) < _sqr(0.3f))
        return;
    r1p_mirror_frame = Device.dwFrame;
    r1p_mirror_eye = eye;
    r1p_mirror_dir = Device.vCameraDirection;

    bool water;
    float bottom;
    const float level = find_r1p_mirror_level(water, bottom);
    if (level == -flt_max || eye.y - level < 0.1f)
    {
        r1p_mirror_on = false;
        r1p_mirror_level = -flt_max;
        return;
    }
    // Плоскость едет плавно -- разницу высот поправляет шейдер; к уровню воды в конце встаёт точно.
    if (_abs(level - r1p_mirror_level) > 4.f || (water && _abs(level - r1p_mirror_level) < 0.05f))
        r1p_mirror_level = level;
    else
        r1p_mirror_level += (level - r1p_mirror_level) * std::min(Device.fTimeDelta * 5.f, 1.f);

    // Обычная камера под водой: она видит ровно то, что видит отражённый луч, поэтому стороны треугольников прежние.
    const Fvector pos = { eye.x, 2.f * r1p_mirror_level - eye.y, eye.z };
    const Fvector& d = Device.vCameraDirection;
    const Fvector& t = Device.vCameraTop;
    Fmatrix view, project, combine;
    view.build_camera_dir(pos, { d.x, -d.y, d.z }, { -t.x, t.y, -t.z });

    // Поле зрения -- с запасом: рябь и поправка высоты заглядывают за край кадра.
    // Дальность вдвое больше, чем у карты: снимается лишь одна сторона, и дальние краны и дома видны сразу.
    const float n = Z_NEAR, f = std::max(std::min(2.f * ps_r1p_refl_dist, g_pGamePersistent->Environment().CurrentEnv.far_plane), 50.f);
    r1p_mirror_dist = f;
    constexpr float MARGIN = 1.12f;
    project.identity();
    project._11 = Device.mProject._11 / MARGIN;
    project._22 = Device.mProject._22 / MARGIN;
    project._33 = f / (f - n);
    project._34 = 1.f;
    project._43 = -f * n / (f - n);
    project._44 = 0.f;
    combine.mul(project, view);

    // Ближняя плоскость -- сама вода: дно и всё, что под ней, в зеркало не попадает. Столбец глубины заменяется плоскостью,
    // растянутой так, чтобы дальний угол остался внутри (E. Lengyel, Oblique View Frustum).
    const float plane = std::min(r1p_mirror_level, bottom) - (water ? 0.02f : 0.25f);
    Fvector c;
    view.transform_dir(c, { 0.f, 1.f, 0.f });
    const float cw = pos.y - plane;
    const Fvector corner = { (c.x < 0.f ? -f : f) / project._11, (c.y < 0.f ? -f : f) / project._22, f };
    const float scale = f / (c.dotproduct(corner) + cw);
    // Камера над плоскостью обрезки (вода много ниже земли) -- обычная ближняя плоскость.
    const Fvector4 depth = cw < -0.05f ? Fvector4{ c.x * scale, c.y * scale, c.z * scale, cw * scale } :
        Fvector4{ 0.f, 0.f, project._33, project._43 };
    Fmatrix clipped = project;
    clipped._13 = depth.x;
    clipped._23 = depth.y;
    clipped._33 = depth.z;
    clipped._43 = depth.w;

    const float w = float(std::min<u32>(Device.dwWidth / 2, R1P_MIRROR_W));
    const float h = std::min(floorf(w * float(Device.dwHeight) / float(Device.dwWidth)), float(R1P_MIRROR_H));

    const Fmatrix saved_view = RCache.get_xform_view(), saved_project = RCache.get_xform_project();
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();
    // Пороги видимости и упрощения считаны для экрана, а зеркало мельче: деревья становятся плоскими и редеют на том же
    // размере в точках зеркала. В лесу они давали больше полумиллиона треугольников.
    float* const thresholds[] = { &r_ssaDISCARD, &r_ssaLOD_A, &r_ssaLOD_B, &r_ssaGLOD_start, &r_ssaGLOD_end };
    float saved_thresholds[std::size(thresholds)];
    const float smaller = std::max(_sqr(float(Device.dwWidth) / w), 3.f);
    for (u32 i = 0; i < std::size(thresholds); ++i)
    {
        saved_thresholds[i] = *thresholds[i];
        *thresholds[i] *= smaller;
    }
    // Сразу в цель отражений, без копии: цвет -- как был, расстояние в альфу пишет r1_ps_final (бит 4096), небо -- очистка.
    r1p_mirror_pass = true;
    const float above = cw < -0.05f ? plane : -flt_max;
    render_r1p_refl_world(view, clipped, combine, pos, w, h, ps_r_ssr_mode != 0, Target->rt_r1p_refl, &above);
    r1p_mirror_pass = false;
    for (u32 i = 0; i < std::size(thresholds); ++i)
        *thresholds[i] = saved_thresholds[i];

    RCache.set_ColorWriteEnable();
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(saved_view);
    RCache.set_xform_project(saved_project);
    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    rmNormal(RCache);
    RCache.set_Constants((R_constant_table*)nullptr);
    set_Object(nullptr, PHASE_NORMAL);

    const Fmatrix bias = { 0.5f, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.5f, 0.5f, 0.f, 1.f };
    r1p_mirror_matrix.mul(bias, combine);
    r1p_mirror_u = w / float(Target->rt_r1p_refl->dwWidth);
    r1p_mirror_v = h / float(Target->rt_r1p_refl->dwHeight);
    r1p_mirror_on = true;
}

void CRender::render_r1p_reflection_map()
{
    if (r1_in_scope_view)
        return;
    const bool shore = !ps_r1p_shore_map && ps_r1p_water_shore > 0.f && Device.dwFrame - r1p_water_frame < 30;
    collect_r1p_refl_dynamic();
    r1p_ssr_on = (r1p_refl_dyn_count || shore) && Target && Target->rt_r1p_ssr && r1p_reflections_wanted();
    r1p_ao_on = r1p_full() && ps_r1p_ao > 0.f && Target && Target->rt_r1p_shafts && g_pGameLevel &&
        !g_pGamePersistent->MainMenuActiveOrLevelNotExist();
    if (!ps_r1p_refl_world || !r1p_reflections_wanted() || !Target || !Target->rt_r1p_refl ||
        largest_sector_id == IRender_Sector::INVALID_SECTOR_ID)
    {
        r1p_refl_ready = r1p_mirror_on = false;
        r1p_refl_faces = 0;
        return;
    }
    Target->fit_r1p_refl();
    if (ps_r1p_refl_world == 1)
    {
        r1p_refl_ready = false;
        r1p_refl_faces = 0;
        render_r1p_mirror();
        return;
    }
    r1p_mirror_on = false;
    ZoneScoped;

    // Прыжок (загрузка, телепорт) -- карта снимается заново; до полного круга её не показываем. Сравнивать надо с точкой
    // начатого круга: r1p_refl_pos меняется лишь в его конце, и круг сбрасывался бы каждый кадр.
    if (r1p_refl_next_pos.distance_to_sqr(Device.vCameraPosition) > _sqr(15.f))
    {
        r1p_refl_ready = false;
        r1p_refl_faces = 0;
    }
    const u32 face = r1p_refl_faces % 6;
    if (face == 0)
    {
        // Карта переснимается через метр пути, а на месте -- раз в несколько секунд, ради смены освещения. Поправка на точку лужи
        // метр держит, а каждая смена точки сдвигает сетку карты: при съёмке без остановки края отражений на бегу дребезжали.
        // Пока новая карта сменяет прошлую, обе половины атласа заняты.
        const float age = Device.fTimeGlobal - r1p_refl_time;
        if (r1p_refl_ready && age >= 0.f &&
            (age < BLEND || (age < 4.f && r1p_refl_pos.distance_to_sqr(Device.vCameraPosition) < _sqr(STEP))))
            return;
        r1p_refl_next_pos = Device.vCameraPosition;
    }

    // Чем рисовался кадр до съёмки: после копии вернуть.
    const Fmatrix saved_view = RCache.get_xform_view(), saved_project = RCache.get_xform_project();
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();
    const auto restore = [&]
    {
        RCache.set_ColorWriteEnable();
        RCache.set_xform_world(Fidentity);
        RCache.set_xform_view(saved_view);
        RCache.set_xform_project(saved_project);
        RCache.set_RT(saved_rt);
        RCache.set_ZB(saved_zb);
        rmNormal(RCache);
        RCache.set_Constants((R_constant_table*)nullptr);
        set_Object(nullptr, PHASE_NORMAL);
    };

    const Fvector dir = face_dir[face];
    Fvector up = face_up[face], right;
    right.crossproduct(up, dir).normalize();
    up.crossproduct(dir, right).normalize();

    Fmatrix view, project, combine;
    view.build_camera_dir(r1p_refl_next_pos, dir, up);
    project.build_projection(PI_DIV_2, 1.f, Z_NEAR, ps_r1p_refl_dist);
    combine.mul(project, view);
    // Глубина карты -> расстояние: w = b / (a - z).
    const float n = Z_NEAR, f = ps_r1p_refl_dist;
    render_r1p_refl_world(view, project, combine, r1p_refl_next_pos, float(FACE), float(FACE), false, Target->rt_r1p_face, nullptr);
    r1p_refl_copy(Target->s_r1p_copy_face, Target->rt_r1p_refl, float((face % 3) * FACE),
        float((face / 3 + 2 * (r1p_refl_front ^ 1)) * FACE), float(FACE),
        float(FACE), { f / (f - n), f * n / (f - n), f, 1.f }, { float(FACE) / R1P_MIRROR_W, float(FACE) / R1P_MIRROR_H, 0.f, 0.f });
    restore();

    if (++r1p_refl_faces % 6 == 0)
    {
        r1p_refl_prev_pos = r1p_refl_pos;
        r1p_refl_blend = r1p_refl_ready;
        r1p_refl_pos = r1p_refl_next_pos;
        r1p_refl_time = Device.fTimeGlobal;
        r1p_refl_front ^= 1;
        r1p_refl_ready = true;
        r1p_refl_faces = 6;
    }
}

// После мира, до пост-обработки. В нижнюю половину малой цели -- цвет и глубина кадра: их прочтут лужи следующего кадра.
// В верхнюю -- затенение углов и стыков по той же глубине: его прочтёт сам мир (r1p_corner_ao), поэтому темнеет только
// рассеянный свет, а не солнце, лампы и туман, как при наложении на готовый кадр.
void CRender::copy_r1p_ssr()
{
    if (r1_in_scope_view)
        return;
    r1p_ssr_ready = r1p_ssr_on;
    r1p_ao_ready = r1p_ao_on;
    if (!r1p_ssr_on && !r1p_ao_on)
        return;
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();
    const auto& rt = Target->rt_r1p_ssr;
    const float tw = float(Target->world_color()->dwWidth), th = float(Target->world_color()->dwHeight);
    const float n = VIEWPORT_NEAR, f = g_pGamePersistent->Environment().CurrentEnv.far_plane;
    // Проекция камеры -- в стиле DX (0..1), а цель хранит [-1, 1], сжатое пополам: в буфере 0.5 + 0.5 * z.
    const Fvector4 depth{ 0.5f * (f / (f - n) + 1.f), 0.5f * f * n / (f - n), f, 0.f };
    Fvector4 region{ Target->region_width() / tw, Target->region_height() / th, 0.f, 0.f };
    const float w = float(rt->dwWidth), h = float(rt->dwHeight / 2);
    if (r1p_ao_on)
    {
        // Черновик -- в цели лучей солнца: они на мир уже легли, и до следующего кадра она свободна.
        const auto& draft = Target->rt_r1p_shafts;
        const float ty = tanf(deg2rad(Device.fFOV) * 0.5f);
        region.z = ty / Device.fASPECT;
        region.w = ty;
        RCache.ClearRT(draft->pRT, {}); // прежнее содержимое не нужно: иначе видеочип его загружает
        r1p_refl_copy(Target->s_r1p_ao, draft, 0.f, 0.f, w, h, depth, region);
    }
    RCache.ClearRT(rt->pRT, {});
    if (r1p_ssr_on)
        r1p_refl_copy(Target->s_r1p_copy_frame, rt, 0.f, 0.f, w, h, depth, region);
    if (r1p_ao_on)
        r1p_refl_copy(Target->s_r1p_ao_blur, rt, 0.f, h, w, h, depth, region);

    const Fmatrix bias = { 0.5f, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.5f, 0.5f, 0.f, 1.f };
    r1p_ssr_matrix.mul(bias, Device.mFullTransform);

    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    RCache.SetViewport({ 0.f, 0.f, float(Target->region_width()), float(Target->region_height()), 0.f, 1.f });
    RCache.set_Constants((R_constant_table*)nullptr);
}
} // namespace xray::render::RENDER_NAMESPACE
