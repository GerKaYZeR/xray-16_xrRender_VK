#include "stdafx.h"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/xr_object.h"
#include "xrEngine/CustomHUD.h"
#include "Include/xrRender/Kinematics.h"
#include "Layers/xrRender/FBasicVisual.h"

// Тени фонаря игрока и ближайших ламп «Улучшенного R1» (renderer_vk_r1p). Один атлас глубины $user$r1p_lsmap, рисуется
// до основного обхода сцены, читается проходами света add_spot/add_point (r1p_light_shadow в common.h).
// Место 0 -- фонарь, каждый кадр целиком. Остальные -- лампы. Неподвижное вокруг лампы снимается один раз, в такой же
// атлас рядом ($user$r1p_lsmap_static). Дальше в грань возвращается этот снимок, и поверх ложатся подвижные предметы --
// каждый кадр, но только там, где кто-то шевельнулся. Лампа, которая движется сама (фонарь сталкера), рисуется целиком,
// по одной за кадр. Лампа, только что попавшая в список, ждать очереди не должна -- без карты она светит сквозь стены:
// таких за кадр до двух.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
constexpr u32 TORCH_SIZE = 768; // место фонаря
constexpr u32 FACE_SIZE = 256; // грань точечной лампы (место лампы -- 3x2 грани)
constexpr u32 LAMP_SPOT_SIZE = 512; // прожектор на месте лампы
constexpr float PAD = 2.f; // поле плитки в текселях: выборка края тени не заходит к соседям
constexpr u32 LAMP_REFRESH = 3; // r1p_shadow_live 0: не чаще, кадров на лампу
constexpr u32 LAMP_STILL = 30; // столько кадров лампа не двигалась -- можно снять неподвижное вокруг неё
constexpr u32 POSE_EMPTY = u32(-1); // грань ещё не заполнена
// Подвижных предметов на грани всех ламп за кадр; ближняя лампа обновляется всегда, остальные -- пока не вышел запас.
#if defined(XR_PLATFORM_ANDROID)
constexpr u32 MOVING_BUDGET = 24;
#else
constexpr u32 MOVING_BUDGET = 120;
#endif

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

struct axes
{
    Fvector dir, right, up;
};

axes face_axes(const CRender::r1p_light_slot& slot, u32 face)
{
    axes a;
    if (slot.point)
    {
        a.dir = face_dir[face];
        a.up = face_up[face];
    }
    else
    {
        a.dir = slot.dir;
        a.up.set(0.f, 1.f, 0.f);
        if (_abs(a.up.dotproduct(a.dir)) > .99f)
            a.up.set(0.f, 0.f, 1.f);
    }
    a.right.crossproduct(a.up, a.dir).normalize();
    a.up.crossproduct(a.dir, a.right).normalize();
    return a;
}

// Пирамида грани касается взгляда камеры: иначе её тени в кадр не попадут.
bool pyramid_visible(const CRender::r1p_light_slot& slot, const axes& a)
{
    const float range = slot.z_far, side = range * slot.tn;
    Fbox box;
    box.invalidate();
    box.modify(slot.pos);
    for (u32 i = 0; i < 4; ++i)
    {
        Fvector p;
        p.mad(slot.pos, a.dir, range);
        p.mad(a.right, (i & 1) ? side : -side);
        p.mad(a.up, (i & 2) ? side : -side);
        box.modify(p);
    }
    u32 mask = RImplementation.ViewBase.getMask();
    return RImplementation.ViewBase.testAABB(box.data(), mask) != fcvNone;
}

// Предмет задевает пирамиду грани.
bool in_pyramid(const CRender::r1p_light_slot& slot, const axes& a, const CRender::r1p_caster& caster)
{
    Fvector v;
    v.sub(caster.pos, slot.pos);
    const float ahead = v.dotproduct(a.dir);
    if (ahead < -caster.radius || ahead > slot.z_far + caster.radius)
        return false;
    const float side = ahead * slot.tn + caster.radius * _sqrt(1.f + slot.tn * slot.tn);
    return _abs(v.dotproduct(a.right)) <= side && _abs(v.dotproduct(a.up)) <= side;
}

// Тень предмета от лампы -- конус за ним до границы света. Не касается взгляда камеры -- рисовать её незачем.
bool shadow_visible(const CRender::r1p_light_slot& slot, float range, const CRender::r1p_caster& caster)
{
    Fvector dir;
    dir.sub(caster.pos, slot.pos);
    const float dist = dir.magnitude();
    if (dist < caster.radius * 1.4f)
        return true;
    const float k = std::max(range, dist) / dist, radius = k * caster.radius / _sqrt(1.f - _sqr(caster.radius / dist));
    Fvector end;
    end.mad(slot.pos, dir, k);
    const CFrustum& view = RImplementation.ViewBase;
    for (size_t i = 0; i < view.p_count; ++i)
    {
        if (view.planes[i].classify(caster.pos) > caster.radius && view.planes[i].classify(end) > radius)
            return false;
    }
    return true;
}

// Источник сдвинулся с тех пор, как построена его карта.
bool lamp_moved(const CRender::r1p_light_slot& slot, const light& L)
{
    if (slot.point != (L.flags.type == IRender_Light::POINT) || slot.pos.distance_to_sqr(L.position) > _sqr(0.01f) ||
        L.range > slot.z_far + EPS_L)
        return true;
    if (slot.point)
        return false;
    Fvector dir;
    dir.set(L.direction).normalize();
    return slot.dir.dotproduct(dir) < 0.99996f || _abs(slot.cone - L.cone) > 0.01f;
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
        if (slot.ready && slot.listed && slot.source == r1_dlight_light)
            return &slot;
    }
    return nullptr;
}

void CRender::invalidate_r1p_light_shadows()
{
    for (auto& slot : r1p_light_slots)
        slot = {};
    r1p_casters.clear();
    r1p_poses.clear();
}

// ---- Подвижные предметы

void CRender::gather_r1p_casters()
{
    if (r1p_casters_frame == Device.dwFrame)
        return;
    r1p_casters_frame = Device.dwFrame;
    r1p_casters.clear();
    if (Device.dwFrame % 256 == 0)
    {
        for (auto it = r1p_poses.begin(); it != r1p_poses.end();)
            it = Device.dwFrame - it->second.frame > 256 ? r1p_poses.erase(it) : std::next(it);
    }

    // Хватает и на дальнюю карту солнца, и на лампы у границы их видимости.
    constexpr float REACH = 100.f;
    static xr_vector<ISpatial*> found;
    g_pGamePersistent->SpatialSpace.q_sphere(found, 0, STYPE_RENDERABLE, Device.vCameraPosition, REACH);
    for (ISpatial* spatial : found)
    {
        IRenderable* object = spatial->dcast_Renderable();
        IRenderVisual* visual = object ? object->GetRenderData().visual : nullptr;
        if (!visual)
            continue;
        const u32 type = ((dxRender_Visual*)visual)->Type;
        if (type == MT_PARTICLE_EFFECT || type == MT_PARTICLE_GROUP)
            continue; // огонь и дым в карту теней не рисуются
        const Fsphere& sphere = spatial->GetSpatialData().sphere;
        r1p_casters.push_back({ object, sphere.P, sphere.R + 0.2f, 0, false });
    }

    IGameObject* viewer = g_pGameLevel->CurrentViewEntity();
    if (viewer && ps_r__common_flags.test(RFLAG_ACTOR_SHADOW) && viewer->dcast_Renderable() &&
        !(viewer->GetSpatialData().type & STYPE_RENDERABLE))
    {
        const Fsphere& sphere = viewer->GetSpatialData().sphere;
        if (viewer->dcast_Renderable()->GetRenderData().visual && sphere.P.distance_to(Device.vCameraPosition) < REACH)
            r1p_casters.push_back({ viewer->dcast_Renderable(), sphere.P, sphere.R + 0.2f, 0, true });
    }
}

u32 CRender::r1p_pose(r1p_caster& caster)
{
    if (caster.pose)
        return caster.pose;

    const RenderData& data = caster.object->GetRenderData();
    r1p_pose_ref& ref = r1p_poses[caster.object];
    ref.frame = Device.dwFrame;

    IKinematics* skeleton = data.visual->dcast_PKinematics();
    if (skeleton)
        skeleton->CalculateBones(TRUE); // за кадр считается один раз, и перед отрисовкой это нужно всё равно
    const u32 bones = skeleton ? skeleton->LL_BoneCount() : 1;
    const u64 visible = skeleton ? skeleton->LL_GetBonesVisible() : 0;

    // Незаметный сдвиг: сантиметр вблизи, вдали -- около точки экрана.
    const float slack = 0.01f + 0.0012f * Device.vCameraPosition.distance_to(caster.pos);
    // Повернуться кость может и на месте (дверь на петле), поэтому кроме начала -- точки на двух её осях.
    const float arm = bones > 8 ? 0.25f : caster.radius;
    bool same = ref.pose && ref.visual == data.visual && ref.bones_visible == visible && ref.points.size() == bones * 3;
    static xr_vector<Fvector> points;
    points.resize(bones * 3);
    for (u32 i = 0; i < bones; ++i)
    {
        Fmatrix m = data.xform;
        if (skeleton)
            m.mul_43(data.xform, skeleton->LL_GetTransform(u16(i)));
        Fvector* p = &points[i * 3];
        p[0] = m.c;
        p[1].mad(m.c, m.i, arm);
        p[2].mad(m.c, m.j, arm);
        for (u32 k = 0; k < 3 && same; ++k)
            same = p[k].distance_to_sqr(ref.points[i * 3 + k]) <= _sqr(slack);
    }
    if (!same)
    {
        ref.visual = data.visual;
        ref.bones_visible = visible;
        ref.points = points;
        ref.pose = ++r1p_last_pose;
    }
    caster.pose = ref.pose;
    return caster.pose;
}

void CRender::add_r1p_caster(const r1p_caster& caster)
{
    const u32 context_id = get_imm_context().context_id;
    if (caster.viewer)
        g_pGameLevel->pHUD->Render_First(context_id);
    else
        caster.object->renderable_Render(context_id, nullptr);
}

// ---- Карты ламп

void CRender::setup_r1p_light_slot(u32 index, const light& L, bool layered)
{
    r1p_light_slot& slot = r1p_light_slots[index];
    slot.source = &L;
    slot.point = L.flags.type == IRender_Light::POINT;
    slot.pos = L.position;
    slot.dir.set(L.direction).normalize();
    slot.cone = L.cone;
    slot.sector = L.spatial.sector_id;
    slot.layered = layered;

    // Поле зрения чуть шире освещаемого: край тени читается с запасом в PAD текселей.
    const tile t = slot_tile(index, slot.point, 0);
    const float atlas = float(Target->rt_r1p_lsmap->dwWidth), size = float(t.size);
    slot.tn = (slot.point ? 1.f : tanf(clampr(L.cone, deg2rad(5.f), deg2rad(150.f)) * 0.5f)) * size / (size - 2.f * PAD);
    // Ближняя плоскость отсекает сам светильник (плафон, голову с фонарём). У снятой раз карты дальность с запасом:
    // у костра она всё время чуть меняется.
    slot.z_near = slot.point ? 0.15f : 0.35f;
    slot.z_far = std::max(L.range * (layered ? 1.15f : 1.f), slot.z_near + 0.5f);

    slot.params.set(slot.point ? 2.f : 1.f, 1.f / atlas, 2.f * slot.tn / size * 1.5f, size / atlas);
    slot.depth.set(slot.z_far / (slot.z_far - slot.z_near), -slot.z_far * slot.z_near / (slot.z_far - slot.z_near),
        float(t.x) / atlas, float(t.y) / atlas);
    if (slot.point)
        return;

    const axes a = face_axes(slot, 0);
    Fmatrix view, project, combine;
    view.build_camera_dir(slot.pos, a.dir, a.up);
    project.build_projection(2.f * atanf(slot.tn), 1.f, slot.z_near, slot.z_far);
#if defined(USE_VK)
    vk_projection_depth_to_gl(project); // см. LightProjector.cpp: глубина Vulkan-пути -- в [-1, 1]
#endif
    combine.mul(project, view);
    const float h = 0.5f * size / atlas;
    const Fmatrix bias = { h, 0.f, 0.f, 0.f, 0.f, h, 0.f, 0.f, 0.f, 0.f, 0.5f, 0.f,
        float(t.x) / atlas + h, float(t.y) / atlas + h, 0.5f, 1.f };
    slot.matrix.mul(bias, combine);
}

// fixed -- уровень, moving -- подвижные предметы; fresh -- прежнее содержимое граней стирается.
void CRender::draw_r1p_light_faces(u32 index, u32 faces, bool fixed, bool moving, ref_rt& target, bool fresh)
{
    ZoneScoped;

    const r1p_light_slot& slot = r1p_light_slots[index];
    const u32 count = slot.point ? 6 : 1;
    if (!faces)
        return;

    Irect area = { 65535, 65535, 0, 0 };
    for (u32 face = 0; face < count; ++face)
    {
        if (!(faces & (1u << face)))
            continue;
        const tile t = slot_tile(index, slot.point, face);
        area.x1 = std::min(area.x1, int(t.x));
        area.y1 = std::min(area.y1, int(t.y));
        area.x2 = std::max(area.x2, int(t.x + t.size));
        area.y2 = std::max(area.y2, int(t.y + t.size));
    }
    bool clear_each = fresh;
#if defined(USE_VK)
    // Проход ограничен гранями: остальной атлас не загружается в плитки видеочипа и не выгружается обратно.
    vk_backend_next_depth_area(target->pRT, area.x1, area.y1, area.width(), area.height());
    clear_each = fresh && faces != (1u << count) - 1;
#endif
    RCache.set_RT(0);
    RCache.set_ZB(target->pRT);
    if (fresh && !clear_each)
        RCache.ClearZB(target, 1.f, 0);

    auto& dsgraph = get_imm_context();
    dsgraph.o.sector_id = slot.sector;
    dsgraph.o.view_pos = slot.pos;
    dsgraph.o.spatial_types = moving ? STYPE_RENDERABLE : 0;

    for (u32 face = 0; face < count; ++face)
    {
        if (!(faces & (1u << face)))
            continue;

        const axes a = face_axes(slot, face);
        Fmatrix view, project, combine;
        view.build_camera_dir(slot.pos, a.dir, a.up);
        project.build_projection(2.f * atanf(slot.tn), 1.f, slot.z_near, slot.z_far);
        combine.mul(project, view);

        dsgraph.o.xform = combine;
        dsgraph.o.view_frustum.CreateFromMatrix(combine, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
        dsgraph.r_pmask(true, true);
        if (fixed)
            dsgraph.build_subspace();
        else
        {
            dsgraph.marker++;
            for (const r1p_caster& caster : r1p_casters)
                if (in_pyramid(slot, a, caster) && shadow_visible(slot, slot.range, caster))
                    add_r1p_caster(caster);
        }

#if defined(USE_VK)
        vk_projection_depth_to_gl(project);
#endif
        const tile t = slot_tile(index, slot.point, face);
        if (clear_each)
        {
            // Прямоугольник очистки отсчитывается сверху, вьюпорт -- снизу (vk_backend_clear).
            const int height = int(target->dwHeight);
            const Irect rect = { int(t.x), height - int(t.y + t.size), int(t.x + t.size), height - int(t.y) };
            RCache.ClearZBRect(target->pRT, 1.f, 1, &rect);
        }
        RCache.SetViewport({ float(t.x), float(t.y), float(t.size), float(t.size), 0.f, 1.f });
        RCache.set_Stencil(FALSE);
        RCache.set_xform_view(view);
        RCache.set_xform_project(project);
        RCache.set_Constants((R_constant_table*)nullptr);
        dsgraph.render_graph(0);
        dsgraph.render_graph(1);
    }
}

// Карта источника целиком: уровень и подвижные вместе.
void CRender::render_r1p_light_slot(u32 index, const light& L)
{
    r1p_light_slot& slot = r1p_light_slots[index];
    const bool first = !slot.ready;
    setup_r1p_light_slot(index, L, false);

    u32 faces = slot.point ? 63 : 1;
    if (slot.point && !first)
    {
        // Грань вне кадра хранит прежние тени -- при повороте камеры они уже на месте.
        for (u32 face = 0; face < 6; ++face)
            if (!pyramid_visible(slot, face_axes(slot, face)))
                faces &= ~(1u << face);
    }

    r1p_skip_caster = nullptr;
    if (index == 0)
    {
        if (IGameObject* viewer = g_pGameLevel->CurrentViewEntity())
            r1p_skip_caster = viewer->dcast_Renderable(); // фонарь висит у героя на голове
    }
    draw_r1p_light_faces(index, faces, true, true, Target->rt_r1p_lsmap, true);
    r1p_skip_caster = nullptr;

    slot.frame = Device.dwFrame;
    slot.ready = true;
}

// Подвижные предметы у ламп, вокруг которых неподвижное уже снято.
void CRender::update_r1p_light_moving(const xr_vector<std::pair<float, light*>>& lamps)
{
    ZoneScoped;

    struct job
    {
        u32 index, faces, filled; // filled -- грани, где подвижные есть
        u32 pose[6];
        u32 cost;
        float score;
        bool urgent;
    };
    static xr_vector<job> jobs;
    static xr_vector<r1p_caster*> around;
    jobs.clear();
    gather_r1p_casters();

    for (const auto& [dist, L] : lamps)
    {
        const auto it = std::find_if(r1p_light_slots + 1, r1p_light_slots + R1P_LIGHT_SLOTS,
            [L = L](const r1p_light_slot& slot) { return slot.source == L; });
        if (it == r1p_light_slots + R1P_LIGHT_SLOTS || !it->ready || !it->layered)
            continue;
        const r1p_light_slot& slot = *it;

        around.clear();
        it->range = std::min(slot.z_far, L->range * 1.05f);
        for (r1p_caster& caster : r1p_casters)
            if (caster.pos.distance_to_sqr(slot.pos) < _sqr(slot.range + caster.radius) &&
                shadow_visible(slot, slot.range, caster))
                around.push_back(&caster);

        job j{};
        j.index = u32(it - r1p_light_slots);
        for (u32 face = 0; face < (slot.point ? 6u : 1u); ++face)
        {
            const axes a = face_axes(slot, face);
            // Грань вне кадра не трогаем: поза в ней останется прежней, и при повороте камеры она обновится сразу.
            if (slot.point && !pyramid_visible(slot, a))
                continue;
            u32 pose = 0, count = 0;
            for (r1p_caster* caster : around)
            {
                if (!in_pyramid(slot, a, *caster))
                    continue;
                pose += r1p_pose(*caster) * 2654435761u; // от порядка предметов не зависит
                ++count;
            }
            if (count && (pose == 0 || pose == POSE_EMPTY))
                pose = 1;
            if (pose == slot.pose[face])
                continue;
            j.faces |= 1u << face;
            j.pose[face] = pose;
            j.cost += count;
            if (count)
                j.filled |= 1u << face;
            j.urgent |= slot.pose[face] == POSE_EMPTY;
        }
        if (!j.faces)
            continue;
        j.score = float(Device.dwFrame - slot.frame) * L->range / (Device.vCameraPosition.distance_to(slot.pos) + 2.f);
        jobs.push_back(j);
    }
    if (jobs.empty())
        return;

    std::sort(jobs.begin(), jobs.end(), [](const job& a, const job& b)
        { return a.urgent != b.urgent ? a.urgent : a.score > b.score; });
    u32 spent = 0;
    size_t taken = 0;
    for (const job& j : jobs)
    {
        if (!j.urgent && spent && spent + j.cost > MOVING_BUDGET)
            continue;
        spent += j.cost;
        jobs[taken++] = j;
    }
    jobs.resize(taken);

    // Сначала неподвижное -- во все грани разом, потом подвижные: копия идёт вне прохода, а он у каждой лампы свой.
    static xr_vector<Irect> areas;
    areas.clear();
    for (const job& j : jobs)
    {
        const bool point = r1p_light_slots[j.index].point;
        for (u32 face = 0; face < 6; ++face)
        {
            if (!(j.faces & (1u << face)))
                continue;
            const tile t = slot_tile(j.index, point, face);
            areas.push_back({ int(t.x), int(t.y), int(t.x + t.size), int(t.y + t.size) });
        }
    }
#if defined(USE_VK)
    vk_backend_copy_depth_areas(Target->rt_r1p_lsmap_static->pRT, Target->rt_r1p_lsmap->pRT, areas.data(), u32(areas.size()));
#endif
    for (const job& j : jobs)
    {
        draw_r1p_light_faces(j.index, j.filled, false, true, Target->rt_r1p_lsmap, false);
        r1p_light_slot& slot = r1p_light_slots[j.index];
        for (u32 face = 0; face < 6; ++face)
            if (j.faces & (1u << face))
                slot.pose[face] = j.pose[face];
        slot.frame = Device.dwFrame;
    }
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

    const bool draw_torch = torch && ps_r1p_torch_shadow;
    if (!draw_torch)
        r1p_light_slots[0] = {};
    r1p_light_slots[0].listed = draw_torch;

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
                     [L = L](const r1p_light_slot& slot) { return slot.listed && slot.source == L; }))
            dist *= 0.8f;
        if (!L->flags.bShadow && dist < flt_max)
            dist = dist * 1.5f + 1.f;
    }
    std::sort(lamps.begin(), lamps.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    const size_t lamp_limit = std::min<size_t>(ps_r1p_lamp_shadows, R1P_LIGHT_SLOTS - 1);
    while (!lamps.empty() && (lamps.size() > lamp_limit || lamps.back().first >= flt_max))
        lamps.pop_back();

    // Места. Ушедшая из списка лампа своё хранит, пока оно не понадобилось другой: вернётся -- снимать заново не нужно.
    const bool live = ps_r1p_shadow_live && Target->rt_r1p_lsmap_static && Target->rt_r1p_lsmap_static->pRT;
    u32 place[R1P_LIGHT_SLOTS - 1]{};
    for (u32 i = 1; i < R1P_LIGHT_SLOTS; ++i)
    {
        r1p_light_slot& slot = r1p_light_slots[i];
        slot.listed = false;
        for (size_t k = 0; k < lamps.size() && slot.source; ++k)
        {
            if (lamps[k].second != slot.source)
                continue;
            slot.listed = true;
            place[k] = i;
            if (slot.point != (slot.source->flags.type == IRender_Light::POINT))
                slot.ready = false; // по старому адресу -- другой источник
        }
        if (!slot.listed && !live)
            slot = {};
    }
    for (size_t k = 0; k < lamps.size(); ++k)
    {
        if (place[k])
            continue;
        u32 best = 0;
        for (u32 i = 1; i < R1P_LIGHT_SLOTS; ++i)
        {
            const r1p_light_slot& slot = r1p_light_slots[i];
            if (slot.listed)
                continue;
            if (!best || !slot.source || (r1p_light_slots[best].source && slot.frame < r1p_light_slots[best].frame))
                best = i;
        }
        r1p_light_slots[best] = {};
        r1p_light_slots[best].source = lamps[k].second;
        r1p_light_slots[best].listed = true;
        place[k] = best;
    }

    // Что рисовать целиком: новые -- до двух за кадр, сдвинувшиеся -- одну, самую давнюю.
    u32 whole[2]{}, wholes = 0; // номера в lamps
    u32 shots[2]{}, shot_count = 0; // снять неподвижное
    u32 best_age = 0, best_lamp = 0;
    for (u32 k = 0; k < lamps.size(); ++k)
    {
        r1p_light_slot& slot = r1p_light_slots[place[k]];
        const light& L = *lamps[k].second;
        const bool moved = slot.ready && lamp_moved(slot, L);
        if (moved)
            slot.moved_frame = Device.dwFrame;
        const bool still = !slot.moved_frame || Device.dwFrame - slot.moved_frame > LAMP_STILL;
        if (live && still && !(slot.ready && slot.layered))
        {
            if (shot_count < std::size(shots))
                shots[shot_count++] = k;
            continue;
        }
        if (!slot.ready)
        {
            if (wholes < std::size(whole))
                whole[wholes++] = k;
            continue;
        }
        if (live && slot.layered && !moved)
            continue;
        const u32 age = Device.dwFrame - slot.frame;
        if (age >= (live ? 1 : LAMP_REFRESH) && age > best_age)
        {
            best_age = age;
            best_lamp = k;
        }
    }
    if (!wholes && best_age)
        whole[wholes++] = best_lamp;

    if (!draw_torch && !wholes && !shot_count && (!live || lamps.empty()))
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
    for (u32 i = 0; i < wholes; ++i)
        render_r1p_light_slot(place[whole[i]], *lamps[whole[i]].second);
    for (u32 i = 0; i < shot_count; ++i)
    {
        const u32 index = place[shots[i]];
        r1p_light_slot& slot = r1p_light_slots[index];
        setup_r1p_light_slot(index, *lamps[shots[i]].second, true);
        draw_r1p_light_faces(index, slot.point ? 63 : 1, true, false, Target->rt_r1p_lsmap_static, true);
        std::fill(std::begin(slot.pose), std::end(slot.pose), POSE_EMPTY);
        slot.ready = true;
    }
    if (live)
        update_r1p_light_moving(lamps);

#if defined(USE_VK)
    vk_backend_next_depth_area(0, 0, 0, 0, 0);
#endif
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
