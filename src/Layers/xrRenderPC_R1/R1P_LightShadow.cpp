#include "stdafx.h"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/xr_object.h"

// Тени фонаря игрока и ближайших ламп «Улучшенного R1» (renderer_vk_r1p). Один атлас глубины $user$r1p_lsmap, рисуется
// до основного обхода сцены, читается проходами света add_spot/add_point (r1p_light_shadow в common.h).
// Место 0 -- фонарь, каждый кадр. Остальные -- лампы: за кадр обновляется одна, у точечной шесть граней. Лампа, только что
// попавшая в список, ждать очереди не должна -- без карты она светит сквозь стены: таких за кадр до двух.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr u32 TORCH_SIZE = 768; // место фонаря
constexpr u32 FACE_SIZE = 256; // грань точечной лампы (место лампы -- 3x2 грани)
constexpr u32 LAMP_SPOT_SIZE = 512; // прожектор на месте лампы
constexpr float PAD = 2.f; // поле плитки в текселях: выборка края тени не заходит к соседям
constexpr u32 LAMP_REFRESH = 3; // не чаще, кадров на лампу

// Оси граней те же, что в r1p_light_shadow.
const Fvector face_dir[6] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
const Fvector face_up[6] = { { 0, 1, 0 }, { 0, 1, 0 }, { 0, 0, -1 }, { 0, 0, 1 }, { 0, 1, 0 }, { 0, 1, 0 } };

struct tile
{
    u32 x, y, size;
};

tile slot_tile(u32 slot, bool point, u32 face)
{
    static constexpr u32 origin[CRender::R1P_LIGHT_SLOTS][2] = { { 0, 0 }, { 768, 0 }, { 1536, 0 },
        { 768, 512 }, { 1536, 512 }, { 0, 1024 }, { 768, 1024 }, { 1536, 1024 }, { 0, 1536 }, { 768, 1536 }, { 1536, 1536 } };
    const u32 x = origin[slot][0], y = origin[slot][1];
    if (point)
        return { x + (face % 3) * FACE_SIZE, y + (face / 3) * FACE_SIZE, FACE_SIZE };
    return { x, y, slot ? LAMP_SPOT_SIZE : TORCH_SIZE };
}

// Пирамида грани касается взгляда камеры: иначе её тени в кадр не попадут.
bool pyramid_visible(const Fvector& pos, const Fvector& dir, const Fvector& up, const Fvector& right, float range, float tn)
{
    Fbox box;
    box.invalidate();
    box.modify(pos);
    for (u32 i = 0; i < 4; ++i)
    {
        Fvector p;
        p.mad(pos, dir, range);
        p.mad(right, (i & 1) ? range * tn : -range * tn);
        p.mad(up, (i & 2) ? range * tn : -range * tn);
        box.modify(p);
    }
    u32 mask = RImplementation.ViewBase.getMask();
    return RImplementation.ViewBase.testAABB(box.data(), mask) != fcvNone;
}
} // namespace

void cl_r1p_lshadow_matrix::setup(CBackend& cmd_list, R_constant* C)
{
    const auto* slot = RImplementation.r1p_current_light_slot();
    cmd_list.set_c(C, slot ? slot->matrix : Fidentity);
}
void cl_r1p_lshadow_params::setup(CBackend& cmd_list, R_constant* C)
{
    const auto* slot = RImplementation.r1p_current_light_slot();
    if (slot)
        cmd_list.set_c(C, slot->params);
    else
        cmd_list.set_c(C, 0.f, 0.f, 0.f, 0.f);
}
void cl_r1p_lshadow_depth::setup(CBackend& cmd_list, R_constant* C)
{
    const auto* slot = RImplementation.r1p_current_light_slot();
    if (slot)
        cmd_list.set_c(C, slot->depth);
    else
        cmd_list.set_c(C, 0.f, 0.f, 0.f, 0.f);
}
void cl_r1p_lshadow_pos::setup(CBackend& cmd_list, R_constant* C)
{
    const auto* slot = RImplementation.r1p_current_light_slot();
    if (slot)
        cmd_list.set_c(C, slot->pos.x, slot->pos.y, slot->pos.z, 0.f);
    else
        cmd_list.set_c(C, 0.f, 0.f, 0.f, 0.f);
}

const CRender::r1p_light_slot* CRender::r1p_current_light_slot() const
{
    for (const auto& slot : r1p_light_slots)
    {
        if (slot.ready && slot.source == r1_dlight_light)
            return &slot;
    }
    return nullptr;
}

void CRender::invalidate_r1p_light_shadows()
{
    for (auto& slot : r1p_light_slots)
        slot = {};
}

void CRender::render_r1p_light_slot(u32 index, const light& L)
{
    ZoneScoped;

    r1p_light_slot& slot = r1p_light_slots[index];
    const bool point = L.flags.type == IRender_Light::POINT;
    const bool first = !slot.ready;
    const float atlas = float(Target->rt_r1p_lsmap->dwWidth);
    const float size = float(slot_tile(index, point, 0).size);

    // Поле зрения чуть шире освещаемого: край тени читается с запасом в PAD текселей.
    const float inner = size / (size - 2.f * PAD);
    const float tn = (point ? 1.f : tanf(clampr(L.cone, deg2rad(5.f), deg2rad(150.f)) * 0.5f)) * inner;
    // Ближняя плоскость отсекает сам светильник (плафон, голову с фонарём).
    const float z_near = point ? 0.15f : 0.35f, z_far = std::max(L.range, z_near + 0.5f);

    auto& dsgraph = get_imm_context();
    dsgraph.o.sector_id = L.spatial.sector_id;
    dsgraph.o.view_pos = L.position;
    r1p_skip_caster = nullptr;
    if (index == 0)
    {
        if (IGameObject* viewer = g_pGameLevel->CurrentViewEntity())
            r1p_skip_caster = viewer->dcast_Renderable(); // фонарь висит у героя на голове
    }

    for (u32 face = 0; face < (point ? 6u : 1u); ++face)
    {
        Fvector dir, right, up;
        if (point)
        {
            dir = face_dir[face];
            up = face_up[face];
        }
        else
        {
            dir.set(L.direction).normalize();
            up.set(0.f, 1.f, 0.f);
            if (_abs(up.dotproduct(dir)) > .99f)
                up.set(0.f, 0.f, 1.f);
        }
        right.crossproduct(up, dir).normalize();
        up.crossproduct(dir, right).normalize();

        // Грань вне кадра хранит прежние тени -- при повороте камеры они уже на месте.
        if (!first && point && !pyramid_visible(L.position, dir, up, right, z_far, tn))
            continue;

        Fmatrix view, project, combine;
        view.build_camera_dir(L.position, dir, up);
        project.build_projection(2.f * atanf(tn), 1.f, z_near, z_far);
        combine.mul(project, view);

        dsgraph.o.xform = combine;
        dsgraph.o.view_frustum.CreateFromMatrix(combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
        dsgraph.r_pmask(true, true);
        dsgraph.build_subspace();

#if defined(USE_VK)
        vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
#endif
        const tile t = slot_tile(index, point, face);
        // Прямоугольник очистки отсчитывается сверху, вьюпорт -- снизу (vk_backend_clear).
        const int height = int(Target->rt_r1p_lsmap->dwHeight);
        const Irect rect = { int(t.x), height - int(t.y + t.size), int(t.x + t.size), height - int(t.y) };

        RCache.set_RT(0);
        RCache.set_ZB(Target->rt_r1p_lsmap->pRT);
        RCache.ClearZBRect(Target->rt_r1p_lsmap->pRT, 1.f, 1, &rect);
        RCache.SetViewport({ float(t.x), float(t.y), float(t.size), float(t.size), 0.f, 1.f });
        RCache.set_Stencil(FALSE);
        RCache.set_xform_view(view);
        RCache.set_xform_project(project);
        RCache.set_Constants((R_constant_table*)nullptr);
        dsgraph.render_graph(0);
        dsgraph.render_graph(1);

        if (!point)
        {
            const float h = 0.5f * float(t.size) / atlas;
            const Fmatrix bias = { h, 0.f, 0.f, 0.f, 0.f, h, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f,
                float(t.x) / atlas + h, float(t.y) / atlas + h, 0.5f, 1.f };
            combine.mul(project, view);
            slot.matrix.mul(bias, combine);
        }
    }
    r1p_skip_caster = nullptr;

    const tile t = slot_tile(index, point, 0);
    slot.source = &L;
    slot.point = point;
    slot.pos = L.position;
    slot.frame = Device.dwFrame;
    slot.ready = true;
    slot.params.set(point ? 2.f : 1.f, 1.f / atlas, 2.f * tn / size * 1.5f, size / atlas);
    slot.depth.set(z_far / (z_far - z_near), -z_far * z_near / (z_far - z_near), float(t.x) / atlas, float(t.y) / atlas);
}

void CRender::render_r1p_light_shadows()
{
    // Для второго вида оптики карту не трогаем, как и у солнца.
    if (!ps_r1p || r1_in_scope_view)
        return;

    if ((!ps_r1p_torch_shadow && !ps_r1p_lamp_shadows) || !Target || !Target->rt_r1p_lsmap ||
        !Target->rt_r1p_lsmap->pRT || !ps_r1_flags.test(R1FLAG_DLIGHTS) || !g_pGameLevel ||
        g_pGamePersistent->MainMenuActiveOrLevelNotExist())
    {
        invalidate_r1p_light_shadows();
        return;
    }

    ZoneScoped;
    auto& dsgraph = get_imm_context();

    // Источники, видимые камере. Свой список: lstRenderables принадлежит обходу сцены.
    static xr_vector<ISpatial*> found;
    static xr_vector<std::pair<float, light*>> lamps;
    lamps.clear();
    g_pGamePersistent->SpatialSpace.q_frustum(found, 0, STYPE_LIGHTSOURCE, ViewBase);

    const Fvector& eye = Device.vCameraPosition;
    light* torch = nullptr;
    float torch_dist = 3.5f; // фонарь игрока, в том числе при виде от третьего лица
    for (ISpatial* spatial : found)
    {
        light* L = (light*)spatial->dcast_Light();
        if (!L || L->range < 1.f || L->color.magnitude_sqr_rgb() < EPS ||
            L->spatial.sector_id == IRender_Sector::INVALID_SECTOR_ID || L->spatial.sector_id >= dsgraph.Sectors.size())
            continue;

        const float dist = eye.distance_to(L->position);
        if (L->flags.type != IRender_Light::POINT && L->flags.bShadow && dist < torch_dist)
        {
            if (torch)
                lamps.emplace_back(torch_dist, torch);
            torch = L;
            torch_dist = dist;
            continue;
        }
        if (L->flags.type == IRender_Light::POINT && dist < 1.2f)
            continue; // вспышка выстрела в руках: теней от неё не видно, а место ламп она бы занимала
        lamps.emplace_back(dist, L);
    }

    r1p_light_slot& torch_slot = r1p_light_slots[0];
    if (!torch || !ps_r1p_torch_shadow)
        torch_slot = {};

    // Большинству ламп в помещениях игра теней не назначила (light_*_no_shadow): они идут после ламп с тенями. Подсветка
    // при основном источнике (рассеянный свет фонаря, лампы) теней не даёт никогда -- она повторила бы его тень.
    const auto is_fill = [&](const light* L)
    {
        if (L->flags.bShadow)
            return false;
        const auto same_place = [L](const light* main) { return main->position.distance_to_sqr(L->position) < _sqr(0.6f); };
        return (torch && same_place(torch)) || std::any_of(lamps.begin(), lamps.end(),
            [&](const auto& l) { return l.second != L && l.second->flags.bShadow && same_place(l.second); });
    };

    // Дальние и закрытые отсеиваем; занявшая место лампа чуть «ближе»: соседние не перехватывают тень туда-сюда.
    for (auto& [dist, L] : lamps)
    {
        const Fsphere& sphere = L->spatial.sphere;
        const float outside = eye.distance_to(sphere.P) - sphere.R;
        if (outside > ps_r1_dlights_clip * 0.75f || (outside > 1.5f && !HOM.visible(L->get_homdata())) || is_fill(L))
            dist = flt_max;
        else if (std::any_of(r1p_light_slots + 1, r1p_light_slots + R1P_LIGHT_SLOTS,
                     [L = L](const r1p_light_slot& slot) { return slot.source == L; }))
            dist *= 0.8f;
        if (!L->flags.bShadow && dist < flt_max)
            dist = dist * 1.5f + 1.f;
    }
    std::sort(lamps.begin(), lamps.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t lamp_limit = std::min<size_t>(ps_r1p_lamp_shadows, R1P_LIGHT_SLOTS - 1);
    while (!lamps.empty() && (lamps.size() > lamp_limit || lamps.back().first >= flt_max))
        lamps.pop_back();

    // Освободить места ушедших, раздать их новым.
    for (u32 i = 1; i < R1P_LIGHT_SLOTS; ++i)
    {
        r1p_light_slot& slot = r1p_light_slots[i];
        const auto it = std::find_if(lamps.begin(), lamps.end(), [&](const auto& l) { return l.second == slot.source; });
        if (it == lamps.end())
            slot = {};
        else if (slot.point != (it->second->flags.type == IRender_Light::POINT))
            slot.ready = false; // по старому адресу -- другой источник
    }
    light* update[2]{};
    u32 update_slot[2]{}, updates = 0, best_age = 0;
    for (const auto& [dist, L] : lamps)
    {
        u32 place = 0;
        for (u32 i = 1; i < R1P_LIGHT_SLOTS && !place; ++i)
            if (r1p_light_slots[i].source == L)
                place = i;
        for (u32 i = 1; i < R1P_LIGHT_SLOTS && !place; ++i)
            if (!r1p_light_slots[i].source)
                place = i;
        if (!place)
            continue;
        r1p_light_slot& slot = r1p_light_slots[place];
        slot.source = L;
        slot.point = L->flags.type == IRender_Light::POINT;
        if (!slot.ready)
        {
            if (best_age != u32(-1))
                updates = 0; // новая вытесняет плановую
            best_age = u32(-1);
            if (updates < std::size(update))
            {
                update[updates] = L;
                update_slot[updates++] = place;
            }
            continue;
        }
        const u32 age = Device.dwFrame - slot.frame;
        if (age >= LAMP_REFRESH && age > best_age)
        {
            best_age = age;
            update[0] = L;
            update_slot[0] = place;
            updates = 1;
        }
    }

    const bool draw_torch = torch && ps_r1p_torch_shadow;
    if (!draw_torch && !updates)
        return;

    const auto saved_options = dsgraph.o;
    const Fmatrix saved_view = RCache.get_xform_view(), saved_project = RCache.get_xform_project();
    const auto saved_rt = RCache.get_RT();
    const auto saved_zb = RCache.get_ZB();

    dsgraph.o.phase = PHASE_SUN_SMAP; // проход только глубины, общий с солнцем
    dsgraph.o.is_main_pass = false;
    dsgraph.o.use_hom = false;
    dsgraph.o.precise_portals = false;
    dsgraph.o.portal_traverse_flags = 0;
    dsgraph.o.spatial_traverse_flags = 0;
    dsgraph.o.spatial_types = STYPE_RENDERABLE;

    if (draw_torch)
        render_r1p_light_slot(0, *torch);
    for (u32 i = 0; i < updates; ++i)
        render_r1p_light_slot(update_slot[i], *update[i]);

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
}
} // namespace xray::render::RENDER_NAMESPACE
