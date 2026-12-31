#include "stdafx.h"

#include "xrEngine/Environment.h"
#include "xrEngine/IGame_Persistent.h"

// Отражения «Улучшенного R1» (renderer_vk_r1p) для луж и воды; читают их r1p_reflect и r1p_world_refl в common.h.
//  1. Небо -- кубы погоды, всегда.
//  2. Карта мира (r1p_refl_world): шесть граней вокруг камеры, за кадр снимается одна. Только статика. В атласе две карты:
//     готовая и снимаемая -- иначе на бегу грани с новой точки читались бы от старой, и отражение дёргалось.
//     В альфе -- расстояние (1 -- вплотную, 0 -- небо): по нему шейдер уточняет точку попадания.
//  3. Отражения с экрана (r_ssr_mode): уменьшенная копия прошлого кадра, в альфе -- глубина.
// Копии 2 и 3 нужны, только пока на экране мокро или есть вода: в сухую погоду ни проходов, ни сброса кадра из памяти
// тайлов нет.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr u32 FACE = R1P_REFL_FACE;
constexpr float Z_NEAR = 0.3f;
constexpr float BLEND = 0.25f; // за сколько секунд новая карта сменяет прошлую
constexpr float STEP = 1.f; // и через сколько метров пути снимается
// Порядок и оси -- как у точечного источника в R1P_LightShadow.cpp.
const Fvector face_dir[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
const Fvector face_up[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };

// На телефонах в отражениях только статика уровня: предметы и сталкеров дают лишь отражения с экрана.
u32 r1p_screen_refl()
{
#if defined(XR_PLATFORM_ANDROID)
    return 0;
#else
    return ps_r_ssr_mode;
#endif
}
} // namespace

// x -- дальность луж, м; y -- карта мира: 0 нет, иначе 1 + половина атласа; z -- шагов луча по экрану (0 -- выключено); w -- дальность карты мира
void cl_r1p_refl::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    cmd_list.set_c(C, ps_r1p_wet_dist, R.r1p_refl_ready && !R.r1p_refl_pass ? 1.f + float(R.r1p_refl_front) : 0.f,
        R.r1p_ssr_ready && r1p_screen_refl() && !R.r1p_refl_pass ? 4.f + 4.f * r1p_screen_refl() : 0.f,
        ps_r1p_refl_dist);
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
    const Fvector& p = R.r1p_refl_prev_pos;
    cmd_list.set_c(C, p.x, p.y, p.z, R.r1p_refl_prev_part());
}
// x -- на какой глубине вода у берега становится полной, м (0 -- граница резкая); нужен прошлый кадр с глубиной
void cl_r1p_water::setup(CBackend& cmd_list, R_constant* C)
{
    const auto& R = RImplementation;
    cmd_list.set_c(C, R.r1p_ssr_ready && !R.r1p_refl_pass ? ps_r1p_water_shore : 0.f, 0.f, 0.f, 0.f);
}
void cl_r1p_ssr_matrix::setup(CBackend& cmd_list, R_constant* C) { cmd_list.set_c(C, RImplementation.r1p_ssr_matrix); }

float CRender::r1p_refl_prev_part() const
{
    const float age = Device.fTimeGlobal - r1p_refl_time;
    return r1p_refl_blend && age >= 0.f && age < BLEND ? 1.f - age / BLEND : 0.f;
}

void CRender::invalidate_r1p_reflections()
{
    r1p_refl_ready = r1p_ssr_ready = false;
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

void CRender::render_r1p_reflection_map()
{
    if (r1_in_scope_view)
        return;
    const bool shore = ps_r1p_water_shore > 0.f && Device.dwFrame - r1p_water_frame < 30;
    r1p_ssr_on = (r1p_screen_refl() || shore) && Target && Target->rt_r1p_ssr && r1p_reflections_wanted();
    if (!ps_r1p_refl_world || !r1p_reflections_wanted() || !Target || !Target->rt_r1p_refl ||
        largest_sector_id == IRender_Sector::INVALID_SECTOR_ID)
    {
        r1p_refl_ready = false;
        r1p_refl_faces = 0;
        return;
    }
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

    auto& dsgraph = get_imm_context();
    const auto saved_options = dsgraph.o;
    const Fmatrix saved_view = RCache.get_xform_view(), saved_project = RCache.get_xform_project();
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();

    const Fvector dir = face_dir[face];
    Fvector up = face_up[face], right;
    right.crossproduct(up, dir).normalize();
    up.crossproduct(dir, right).normalize();

    Fmatrix view, project, combine;
    view.build_camera_dir(r1p_refl_next_pos, dir, up);
    project.build_projection(PI_DIV_2, 1.f, Z_NEAR, ps_r1p_refl_dist);
    combine.mul(project, view);

    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.o.is_main_pass = false;
    dsgraph.o.use_hom = false;
    dsgraph.o.precise_portals = false;
    dsgraph.o.portal_traverse_flags = 0;
    dsgraph.o.spatial_traverse_flags = 0;
    // Только статика уровня. Карта снята из точки камеры, и у мелких подвижных фигур поправка на точку лужи не сходится:
    // сталкер отражался бы не перевёрнутым и со сдвигом. Их даёт прошлый кадр (r_ssr_mode, только ПК).
    dsgraph.o.spatial_types = 0;
    dsgraph.o.sector_id = last_sector_id != IRender_Sector::INVALID_SECTOR_ID ? last_sector_id : largest_sector_id;
    dsgraph.o.view_pos = r1p_refl_next_pos;
    dsgraph.o.xform = combine;
    dsgraph.o.view_frustum.CreateFromMatrix(combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
    dsgraph.r_pmask(true, false);
    r1p_refl_pass = true;
    dsgraph.build_subspace();

    // Прозрачное, вода и дальние щиты сюда не идут; их списки не должны достаться основному кадру.
    dsgraph.mapSorted.clear();
    dsgraph.mapDistort.clear();
    dsgraph.mapLOD.clear();

#if defined(USE_VK)
    vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
#endif
    RCache.set_RT(Target->rt_r1p_face->pRT);
    RCache.set_ZB(Target->rt_r1p_face_zb->pRT);
    RCache.SetViewport({ 0.f, 0.f, float(FACE), float(FACE), 0.f, 1.f });
    RCache.ClearRT(Target->rt_r1p_face, Fcolor().set(0.f, 0.f, 0.f, 0.f));
    RCache.ClearZB(Target->rt_r1p_face_zb, 1.f, 0);
    RCache.set_Stencil(FALSE);
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(view);
    RCache.set_xform_project(project);
    RCache.set_Constants((R_constant_table*)nullptr);
    dsgraph.render_graph(0);
    r1p_refl_pass = false;

    // Глубина карты -> расстояние: w = b / (a - z).
    const float n = Z_NEAR, f = ps_r1p_refl_dist;
    r1p_refl_copy(Target->s_r1p_copy_face, Target->rt_r1p_refl, float((face % 3) * FACE),
        float((face / 3 + 2 * (r1p_refl_front ^ 1)) * FACE), float(FACE),
        float(FACE), { f / (f - n), f * n / (f - n), f, 1.f }, { 1.f, 1.f, 0.f, 0.f });

    dsgraph.o = saved_options;
    RCache.set_ColorWriteEnable();
    RCache.set_xform_world(Fidentity);
    RCache.set_xform_view(saved_view);
    RCache.set_xform_project(saved_project);
    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    rmNormal(RCache);
    RCache.set_Constants((R_constant_table*)nullptr);
    set_Object(nullptr, PHASE_NORMAL);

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

// После мира, до пост-обработки: цвет и глубина кадра -- в малую цель, её прочтут лужи следующего кадра.
void CRender::copy_r1p_ssr()
{
    if (r1_in_scope_view)
        return;
    if (!r1p_ssr_on)
    {
        r1p_ssr_ready = false;
        return;
    }
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();
    const auto& rt = Target->rt_r1p_ssr;
    const float tw = float(Target->world_color()->dwWidth), th = float(Target->world_color()->dwHeight);
    const float n = VIEWPORT_NEAR, f = g_pGamePersistent->Environment().CurrentEnv.far_plane;
    // Проекция камеры -- в стиле DX (0..1), а цель хранит [-1, 1], сжатое пополам: в буфере 0.5 + 0.5 * z.
    r1p_refl_copy(Target->s_r1p_copy_frame, rt, 0.f, 0.f, float(rt->dwWidth), float(rt->dwHeight),
        { 0.5f * (f / (f - n) + 1.f), 0.5f * f * n / (f - n), f, 0.f }, { Target->region_width() / tw, Target->region_height() / th, 0.f, 0.f });

    const Fmatrix bias = { 0.5f, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.5f, 0.5f, 0.f, 1.f };
    r1p_ssr_matrix.mul(bias, Device.mFullTransform);
    r1p_ssr_ready = true;

    RCache.set_RT(saved_rt);
    RCache.set_ZB(saved_zb);
    RCache.SetViewport({ 0.f, 0.f, float(Target->region_width()), float(Target->region_height()), 0.f, 1.f });
    RCache.set_Constants((R_constant_table*)nullptr);
}
} // namespace xray::render::RENDER_NAMESPACE
