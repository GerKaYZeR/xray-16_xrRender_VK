#include "stdafx.h"
#if defined(USE_VK)
#include "Layers/xrRenderVK/vkBackend.h"
#endif

#include "r2_R_sun_support.h"
#include "xrCore/Threading/ParallelFor.hpp"

// Дальние каскады теней перерисовывать не каждый кадр -- пробовано дважды.
//
// The sun is the most expensive thing in the frame: switching it off saves 14
// ms of 52 at 2560x1600 and 7 of 26 at 640x400, and neither the shadow map
// size nor the filter quality changes that at all, so the cost is drawing the
// scene three more times, once per cascade. Not drawing all three every frame
// is worth 21 per cent -- measured, 36.6 ms down to 28.9 at 1408x880.
//
// It still cannot be done this way. The first attempt skipped the draw alone
// and lit the frame through a map that no longer matched the matrix it was
// sampled with. The second froze the matrix along with the map, which fixes
// that particular mismatch and breaks a worse one: accumulate_cascade takes
// the previous cascade's transform as the seam between the two, so a cascade
// held still next to one that moves tears the seam open. What that looks like
// is a black wedge with a straight edge lying across half the screen.
//
// Doing it properly means the cascades keep their partition of the view
// frustum while some of them are stale -- their transforms have to be frozen
// as a set, not one at a time, and the seams computed from the frozen ones.
// That is a real piece of work on the cascade bookkeeping, not a skip in the
// middle of a loop.

namespace xray::render::RENDER_NAMESPACE
{
void render_sun::init()
{
    float fBias = -0.0000025f;

    m_sun_cascades[0].reset_chain = true;
    m_sun_cascades[0].size = 20;
    m_sun_cascades[0].bias = m_sun_cascades[0].size * fBias;

    m_sun_cascades[1].size = 40;
    m_sun_cascades[1].bias = m_sun_cascades[1].size * fBias;

    m_sun_cascades[2].size = 160;
    m_sun_cascades[2].bias = m_sun_cascades[2].size * fBias;

    // 	for( u32 i = 0; i < cascade_count; ++i )
    // 	{
    // 		m_sun_cascades[i].size = size;
    // 		size *= MAP_GROW_FACTOR;
    // 	}
    /// 	m_sun_cascades[m_sun_cascades.size()-1].size = 80;
    sun = (light*)RImplementation.Lights.sun._get();

    const Fcolor sun_color = sun->color;
    o.active = ps_r2_ls_flags.test(R2FLAG_SUN) && (u_diffuse2s(sun_color.r, sun_color.g, sun_color.b) > EPS);
    if (RImplementation.o.sunstatic)
        o.active = false;

    if (!o.active)
        return;

#if defined(USE_VK)
    record_gate = 0;
#endif
    // pre-allocate contexts
    for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
    {
        contexts_ids[i] = RImplementation.alloc_context();
        VERIFY(contexts_ids[i] != R_dsgraph_structure::INVALID_CONTEXT_ID);
    }

    o.mt_calc_enabled = RImplementation.o.mt_calculate;
    o.mt_draw_enabled = RImplementation.o.mt_render;
#if defined(USE_VK)
    // Каскады теней -- первое, что пишется в несколько потоков: у каждого свой
    // контекст, своя карта и свой буфер команд. Остальные проходы пока пишет
    // поток кадра, поэтому общий mt_render не трогаем.
    extern int ps_r2_mt_sun;
    o.mt_draw_enabled = ps_r2_mt_sun > 0;
#endif
#if defined(XR_PLATFORM_ANDROID) && !defined(USE_VK)
    // Каскады рисуем по очереди, а не разом.
    //
    // Which slice of the shadow map is current is a property of the target
    // itself -- one object, shared by every thread. While all three cascades
    // drew into one map that cost nothing; now that each has its own, two
    // threads switching the slice under one another draw into the wrong maps
    // and light the frame from them, which from the outside is a flicker.
    // Serialising them costs nothing measurable: the frame waits on the GPU,
    // and the processor has time to spare.
    //
    // У Vulkan-рендера выбор среза принадлежит контексту (SH_RT.h), а свет по
    // каскадам накапливается в потоке кадра, поэтому там каскады идут разом.
    o.mt_draw_enabled = false;
#endif
}

void render_sun::calculate()
{
    ZoneScoped;

    need_to_render_sunshafts = RImplementation.Target->need_to_render_sunshafts();
    last_cascade_chain_mode = m_sun_cascades[R__NUM_SUN_CASCADES - 1].reset_chain;
    if (need_to_render_sunshafts)
        m_sun_cascades[R__NUM_SUN_CASCADES - 1].reset_chain = true;

    // Lets begin from base frustum
    Fmatrix fullxform_inv = Device.mInvFullTransform;

    // Create approximate ortho-xform
    // view: auto find 'up' and 'right' vectors
    Fmatrix mdir_View, mdir_Project;
    Fvector L_dir, L_up, L_right, L_pos;
    L_pos.set(sun->position);
    L_dir.set(sun->direction).normalize();
    L_right.set(1, 0, 0);
    if (_abs(L_right.dotproduct(L_dir)) > .99f)
        L_right.set(0, 0, 1);
    L_up.crossproduct(L_dir, L_right).normalize();
    L_right.crossproduct(L_up, L_dir).normalize();
    mdir_View.build_camera_dir(L_pos, L_dir, L_up);

    // THIS NEED TO BE A CONSTATNT
    Fplane light_top_plane;
    light_top_plane.build_unit_normal(L_pos, L_dir);
    float dist = light_top_plane.classify(Device.vCameraPosition);

    // build viewport xform
    float view_dim = float(RImplementation.o.smapsize);
    Fmatrix m_viewport =
    {
        view_dim / 2.f, 0.0f, 0.0f, 0.0f,
        0.0f, -view_dim / 2.f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        view_dim / 2.f, view_dim / 2.f, 0.0f, 1.0f
    };
    Fmatrix m_viewport_inv;
#if defined(USE_OGL)
    XRMatrixInverse(&m_viewport_inv, nullptr, m_viewport);
#else
    XMStoreFloat4x4((XMFLOAT4X4*)&m_viewport_inv,
        XMMatrixInverse(nullptr, XMLoadFloat4x4((XMFLOAT4X4*)&m_viewport)));
#endif

    // Compute volume(s) - something like a frustum for infinite directional light
    // Also compute virtual light position and sector it is inside
    xr_vector<Fplane> cull_planes;

    CFrustum cull_frustum[R__NUM_SUN_CASCADES];
    Fvector3 cull_COP[R__NUM_SUN_CASCADES];
    Fmatrix cull_xform[R__NUM_SUN_CASCADES];

    for (u32 cascade_ind = 0; cascade_ind < R__NUM_SUN_CASCADES; ++cascade_ind)
    {
        cull_planes.clear();

        //******************************* Need to be placed after cuboid built **************************
        // COP - 100 km away
        cull_COP[cascade_ind].mad(Device.vCameraPosition, sun->direction, -tweak_COP_initial_offs);

#ifdef _DEBUG
        typedef FixedConvexVolume<true> t_cuboid;
#else
        typedef FixedConvexVolume<false> t_cuboid;
#endif

        t_cuboid light_cuboid;
        {
            // Initialize the first cascade rays, then each cascade will initialize rays for next one.
            if (cascade_ind == 0 || m_sun_cascades[cascade_ind].reset_chain)
            {
                Fvector3 near_p, edge_vec;
                light_cuboid.view_frustum_rays.reserve(4);
                for (int p = 0; p < 4; p++)
                {
                    near_p = wform(fullxform_inv, sun::corners[sun::facetable[4][p]]);

                    edge_vec = wform(fullxform_inv, sun::corners[sun::facetable[5][p]]);
                    edge_vec.sub(near_p);
                    edge_vec.normalize();

                    light_cuboid.view_frustum_rays.emplace_back(near_p, edge_vec);
                }
            }
            else
                light_cuboid.view_frustum_rays = m_sun_cascades[cascade_ind].rays;

            light_cuboid.view_ray.P = Device.vCameraPosition;
            light_cuboid.view_ray.D = Device.vCameraDirection;
            light_cuboid.light_ray.P = L_pos;
            light_cuboid.light_ray.D = L_dir;
        }

        float map_size = m_sun_cascades[cascade_ind].size;
#if defined(USE_OGL)
        XRMatrixOrthoOffCenterLH(&mdir_Project, -map_size * 0.5f, map_size * 0.5f, -map_size * 0.5f,
                                   map_size * 0.5f, 0.1f, dist + /*sqrt(2)*/1.41421f * map_size);
#else
        XMStoreFloat4x4((XMFLOAT4X4*)&mdir_Project, XMMatrixOrthographicOffCenterLH(
            -map_size * 0.5f, map_size * 0.5f, -map_size * 0.5f,
            map_size * 0.5f, 0.1f, dist + /*sqrt(2)*/ 1.41421f * map_size)
        );
#endif
        //////////////////////////////////////////////////////////////////////////
        // snap view-position to pixel
        cull_xform[cascade_ind].mul(mdir_Project, mdir_View);
        Fmatrix cull_xform_inv;
        cull_xform_inv.invert(cull_xform[cascade_ind]);

        for (int p = 0; p < 8; p++)
        {
            Fvector3 xf = wform(cull_xform_inv, sun::corners[p]);
            light_cuboid.light_cuboid_points[p] = xf;
        }

        // only side planes
        for (int plane = 0; plane < 4; plane++)
        {
            for (int pt = 0; pt < 4; pt++)
            {
                int asd = sun::facetable[plane][pt];
                light_cuboid.light_cuboid_polys[plane].points[pt] = asd;
            }
        }

        Fvector lightXZshift;
        light_cuboid.compute_caster_model_fixed(
            cull_planes, lightXZshift,
            m_sun_cascades[cascade_ind].size,
            m_sun_cascades[cascade_ind].reset_chain
        );

        // Initialize rays for the next cascade
        if (cascade_ind < R__NUM_SUN_CASCADES - 1)
            m_sun_cascades[cascade_ind + 1].rays = light_cuboid.view_frustum_rays;

#ifdef DEBUG
        static bool draw_debug = false;
        if (draw_debug && cascade_ind == 0)
            for (u32 it = 0; it < cull_planes.size(); it++)
                RImplementation.Target->dbg_addplane(cull_planes[it], it * 0xFFF);
#endif

        Fvector cam_shifted = L_pos;
        cam_shifted.add(lightXZshift);

        // rebuild the view transform with the shift.
        mdir_View.identity();
        mdir_View.build_camera_dir(cam_shifted, L_dir, L_up);
        cull_xform[cascade_ind].identity();
        cull_xform[cascade_ind].mul(mdir_Project, mdir_View);
        cull_xform_inv.invert(cull_xform[cascade_ind]);

        // Create frustum for query
        cull_frustum[cascade_ind]._clear();
        for (auto& cull_plane : cull_planes)
            cull_frustum[cascade_ind]._add(cull_plane);

        {
            Fvector cam_proj = Device.vCameraPosition;
            const float align_aim_step_coef = 4.f;
            cam_proj.set(floorf(cam_proj.x / align_aim_step_coef) + align_aim_step_coef / 2,
                         floorf(cam_proj.y / align_aim_step_coef) + align_aim_step_coef / 2,
                         floorf(cam_proj.z / align_aim_step_coef) + align_aim_step_coef / 2);
            cam_proj.mul(align_aim_step_coef);
            Fvector cam_pixel = wform(cull_xform[cascade_ind], cam_proj);
            cam_pixel = wform(m_viewport, cam_pixel);
            Fvector shift_proj = lightXZshift;
            cull_xform[cascade_ind].transform_dir(shift_proj);
            m_viewport.transform_dir(shift_proj);

            const float align_granularity = 4.f;
            shift_proj.x = shift_proj.x > 0 ? align_granularity : -align_granularity;
            shift_proj.y = shift_proj.y > 0 ? align_granularity : -align_granularity;
            shift_proj.z = 0;

            cam_pixel.x = cam_pixel.x / align_granularity - floorf(cam_pixel.x / align_granularity);
            cam_pixel.y = cam_pixel.y / align_granularity - floorf(cam_pixel.y / align_granularity);
            cam_pixel.x *= align_granularity;
            cam_pixel.y *= align_granularity;
            cam_pixel.z = 0;

            cam_pixel.sub(shift_proj);

            m_viewport_inv.transform_dir(cam_pixel);
            cull_xform_inv.transform_dir(cam_pixel);
            Fvector diff = cam_pixel;
            static float sign_test = -1.f;
            diff.mul(sign_test);
            Fmatrix adjust;
            adjust.translate(diff);
            cull_xform[cascade_ind].mulB_44(adjust);
        }

        m_sun_cascades[cascade_ind].xform = cull_xform[cascade_ind];

        s32 limit = RImplementation.o.smapsize - 1;
        sun->X.D[cascade_ind].minX = 0;
        sun->X.D[cascade_ind].maxX = limit;
        sun->X.D[cascade_ind].minY = 0;
        sun->X.D[cascade_ind].maxY = limit;
        sun->X.D[cascade_ind].combine = cull_xform[cascade_ind];

        // full-xform
    }

    // Раз в сколько кадров каскады пересобираются заново.
    //
    // Now that every cascade owns its shadow map, a frame that does not redraw
    // one simply leaves it alone -- no bind, no clear, nothing. The map keeps
    // the picture that was drawn into it, and it is sampled with the transform
    // it was drawn with, because the whole set of transforms is frozen for the
    // same span.
    //
    // The sun is about two fifths of the render time, and all of it is the
    // scene being drawn three more times. Redrawing the set every other frame
    // halves that. One is the near cascade the player looks at; the whole set
    // moves together, so the seams stay where they belong.
    const u32 rebuild_every = u32(_max(1, ps_r2_sun_cascade_period));
    const u32 window = rebuild_every * u32(_max(1, ps_r2_sun_cascade_window));
    const u32 phase = Device.dwFrame % window;

#if defined(USE_VK)
    auto* const target = RImplementation.Target;
    // Решение о combine_1 принимает flush прошлого кадра (accumulate_cascade): первый кадр идёт старым путём.
    const bool independent = ps_r2_sun_smart > 0 && m_combine_this_frame && RImplementation.o.sun_in_combine;
    // Каскады рисуются сразу в общую карту: без копии, без цветной цели. Только последовательно (один общий образ).
    const bool direct = ps_r2_sun_direct && m_combine_this_frame && RImplementation.o.sun_in_combine &&
        !RImplementation.o.Tshadows && !o.mt_draw_enabled && target->rt_smap_atlas && target->rt_smap_atlas->pRT;
    const u32 atlas_id = direct ? target->rt_smap_atlas->pRT : 0; // цели пересозданы -- всё заново
    if (independent != m_independent || direct != m_direct_atlas || atlas_id != m_atlas_id)
    {
        for (cascade_state& st : m_cs)
            st = {};
        m_frozen_valid = false;
    }
    m_independent = independent;
    m_direct_atlas = direct;
    m_atlas_id = atlas_id;
#else
    constexpr bool independent = false;
#endif
    if (independent)
    {
#if defined(USE_VK)
        // 23.12, PLAN 6.1. Средний и дальний каскады -- в разных кадрах (раньше оба в каждом третьем: он был тяжелее соседних
        // примерно на 17 мс), у каждого свой набор матриц: новый -- когда камера или солнце сдвинулись.
        m_redraw_smaps = false;
        for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
        {
            cascade_state& st = m_cs[i];
            const u32 age = Device.dwFrame - st.frame;
            const float walked = st.pos.distance_to(Device.vCameraPosition);
            const bool stale = !st.valid || age >= 36 || walked > 0.15f ||
                st.dir.dotproduct(Device.vCameraDirection) < 0.99991f /* 0,75 градуса */ ||
                _abs(st.fov - Device.fFOV) > 0.1f || st.sun.dotproduct(L_dir) < 0.9999985f /* 0,1 */;
            // Очередь: ближний -- каждый кадр, средний и дальний -- раз в три, в разные.
            const bool turnOf = i == 0 || !st.valid || Device.dwFrame % 3 == (i == 1 ? 0u : 1u);
            const bool renew = i == 0 || (turnOf && stale);
            // Стоя дальний каскад освежается раз в девять кадров.
            m_redraw_cascade[i] = renew || (turnOf && (i == 1 || Device.dwFrame % 9 == 4));
            if (renew)
            {
                m_frozen_xform[i] = cull_xform[i];
                m_frozen_frustum[i] = cull_frustum[i];
                m_frozen_COP[i] = cull_COP[i];
                st.valid = true;
                st.frame = Device.dwFrame;
                st.time = Device.fTimeGlobal;
                st.pos = Device.vCameraPosition;
                st.dir = Device.vCameraDirection;
                st.sun = L_dir;
                st.fov = Device.fFOV;
            }
            cull_xform[i] = m_frozen_xform[i];
            cull_frustum[i] = m_frozen_frustum[i];
            cull_COP[i] = m_frozen_COP[i];
            m_sun_cascades[i].xform = m_frozen_xform[i];
            sun->X.D[i].combine = m_frozen_xform[i];
        }
#endif
    }
    else if (ps_r2_sun_smart)
    {
        // Умное обновление (22.12, PLAN 6.1). Набор матриц держится, пока камера почти на месте, -- перерисовывать дальние
        // каскады раз в три кадра тогда незачем: статика в них та же. Внутри набора каскады освежаются по очереди теми же
        // матрицами (движущиеся объекты, ветер), и не в один кадр: раньше каждый третий кадр был заметно тяжелее
        // соседних. Идёт камера -- всё как прежде: новый набор раз в окно.
        const u32 age = Device.dwFrame - m_frozen_frame;
        const bool moved = m_frozen_pos.distance_to_sqr(Device.vCameraPosition) > _sqr(0.15f) ||
            m_frozen_dir.dotproduct(Device.vCameraDirection) < 0.99991f /* 0,75 градуса */ ||
            _abs(m_frozen_fov - Device.fFOV) > 0.1f;
        const bool sun_moved = m_frozen_sun.dotproduct(L_dir) < 0.9999985f /* 0,1 градуса */;
        m_redraw_smaps = !m_frozen_valid || age >= 36 || (age >= window && (moved || sun_moved));
        m_redraw_cascade[0] = m_redraw_smaps || (age % rebuild_every) == 0;
        for (u32 i = 1; i < R__NUM_SUN_CASCADES; ++i)
        {
            const u32 every = i == 1 ? window : window * 3;
            m_redraw_cascade[i] = m_redraw_smaps || age % every == (i == 1 ? 0 : every / 2);
        }
    }
    else
    {
        m_redraw_smaps = !m_frozen_valid || phase == 0;
        for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
        {
            // Ближний -- каждый шаг внутри окна, дальние -- только на его начале.
            m_redraw_cascade[i] = m_redraw_smaps
                || (i == 0 && (phase % rebuild_every) == 0);
        }
    }

    if (independent)
        ; // матрицы уже расставлены по каскадам
    else if (m_redraw_smaps)
    {
        for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
        {
            m_frozen_xform[i] = cull_xform[i];
            m_frozen_frustum[i] = cull_frustum[i];
            m_frozen_COP[i] = cull_COP[i];
        }
        m_frozen_valid = true;
        m_frozen_frame = Device.dwFrame;
        m_frozen_pos = Device.vCameraPosition;
        m_frozen_dir = Device.vCameraDirection;
        m_frozen_sun = L_dir;
        m_frozen_fov = Device.fFOV;
    }
    else
    {
        // Светим и отсекаем тем же, чем рисовали: карты теней не менялись.
        for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
        {
            cull_xform[i] = m_frozen_xform[i];
            cull_frustum[i] = m_frozen_frustum[i];
            cull_COP[i] = m_frozen_COP[i];
            m_sun_cascades[i].xform = m_frozen_xform[i];
            sun->X.D[i].combine = m_frozen_xform[i];
        }
    }

    const auto process_cascade = [&, this](const TaskRange<u32>& range)
    {
        for (u32 cascade_ind = range.begin(); cascade_ind != range.end(); ++cascade_ind)
        {
#if defined(XR_PLATFORM_ANDROID)
            // Замороженный каскад в этом кадре не рисуется -- и собирать для
            // него список видимого незачем.
            //
            // Skipping the redraw left the culling in place: every frame each
            // cascade walked the sectors and filled its lists, only for
            // render() to see the flag and draw none of it. The lists of a
            // pooled context are emptied at the end of every frame, so the
            // skipped cascade simply finds them empty.
            if (!m_redraw_cascade[cascade_ind])
                continue;
#endif
            // Begin SMAP-render
            auto& dsgraph = RImplementation.get_context(contexts_ids[cascade_ind]);
            {
                //		sun->svis.begin					();
                dsgraph.o.phase = CRender::PHASE_SMAP;
                dsgraph.r_pmask(true, RImplementation.o.Tshadows);
                dsgraph.o.sector_id = RImplementation.get_largest_sector();
                dsgraph.o.xform = cull_xform[cascade_ind];
                dsgraph.o.view_frustum = cull_frustum[cascade_ind];
                dsgraph.o.view_pos = cull_COP[cascade_ind];

                // Fill the database
                dsgraph.build_subspace();
            }
        }
    };

    if (o.mt_calc_enabled)
    {
        xr_parallel_for(TaskRange<u32>(0, R__NUM_SUN_CASCADES), process_cascade);
    }
    else
    {
        process_cascade(TaskRange<u32>(0, R__NUM_SUN_CASCADES));
    }
#if defined(USE_VK)
    if (record_gate.fetch_or(1) & 2)
        record();
#endif
}


#if defined(USE_VK)
void tree_prepare_frame();

// Тени солнца пишет рабочий поток, пока поток кадра рисует мир. Буферы вторичные: проходы открывает поток кадра на
// прежнем месте, поэтому порядок и картинка те же, а лишние разрезы буфера кадра исчезают.
void render_sun::record_start()
{
    record_task = nullptr;
    auto* const target = RImplementation.Target;
    if (!g_vk_mt_lights || !o.active || !main_task || !o.mt_calc_enabled || !target->rt_smap_atlas ||
        contexts_ids[1] == CHW::IMM_CTX_ID)
        return;
    const GLuint none[3]{};
    if (!vk_backend_secondary_prepare(none, target->rt_smap_atlas->pRT, 1))
        return;
    vk_backend_frame_open(); // ограждение кадра: до него буферы и константы прошлых кадров ещё заняты
    tree_prepare_frame();
    if (RImplementation.Details)
        RImplementation.Details->prepare_frame();
    // Ждать список внутри задачи нельзя: поток, который его ещё собирает, ожидая свои части берёт чужие задачи -- взяв
    // эту, он ждал бы сам себя (_z75 зависала). Запись начинает тот, кто пришёл вторым: сбор списков или этот вызов.
    if (record_gate.fetch_or(2) & 1)
        record_task = &TaskScheduler->AddTask([this] { record(); });
}

void render_sun::record()
{
    ZoneScoped;
    if (!m_direct_atlas)
        return;
    auto* const target = RImplementation.Target;
    const u32 context = contexts_ids[1]; // все каскады -- одним контекстом: у первого номер потока кадра
    for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
    {
        if (!m_redraw_cascade[i])
            continue;
        auto& dsgraph = RImplementation.get_context(contexts_ids[i]);
        const bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
        const bool bSpecial = !dsgraph.mapNormalPasses[1][0].empty() || !dsgraph.mapMatrixPasses[1][0].empty() ||
            !dsgraph.mapSorted.empty();
        if (!bNormal || bSpecial || !vk_backend_secondary_begin(context, 1))
            continue; // нарисует render(), как раньше
        CBackend& cmd_list = dsgraph.cmd_list;
        const u32 own = cmd_list.context_id;
        cmd_list.context_id = context;
        cmd_list.Invalidate();
        target->phase_smap_direct_atlas(cmd_list, i, false);
        cmd_list.set_xform_world(Fidentity);
        cmd_list.set_xform_view(Fidentity);
        cmd_list.set_xform_project(sun->X.D[i].combine);
        dsgraph.render_graph(0);
        if (R2_SUN_DETAILS_ON())
            RImplementation.Details->Render(cmd_list, &dsgraph.o.view_frustum);
        sun->X.D[i].transluent = FALSE;
        vk_backend_secondary_end(context);
        recorded_cmd[i] = vk_backend_secondary_take(context);
        cmd_list.context_id = own;
        cmd_list.Invalidate();
        recorded_ok[i] = true;
    }
}
#endif

void render_sun::render()
{
#if defined(USE_VK)
    if (record_task)
        TaskScheduler->Wait(*record_task);
    record_task = nullptr;
#endif
    if (!o.active)
        return;

    if (need_to_render_sunshafts)
        m_sun_cascades[R__NUM_SUN_CASCADES - 1].reset_chain = last_cascade_chain_mode;

    // Render shadow-map
    const auto render_cascade = [&, this](const TaskRange<u32>& range)
    {
        for (u32 cascade_ind = range.begin(); cascade_ind != range.end(); ++cascade_ind)
        {
#if defined(USE_DX11)
            //TracyD3D11Zone(HW.profiler_ctx, "render_sun::render_cascade");
#endif

            auto& dsgraph = RImplementation.get_context(contexts_ids[cascade_ind]);
#if defined(XR_PLATFORM_ANDROID)
            // У каждого каскада свой бэкенд, и его кэш «что уже привязано» -- текстуры,
            // буфер кадра, шейдеры -- живёт от кадра к кадру. Состояние GL одно на всех,
            // и между кадрами его меняют другие проходы: каскад пропускал привязку,
            // считая её сделанной, и читал чужую текстуру. Источники света свой кэш
            // сбрасывают (r2_R_lights.cpp), солнце -- нет.
            dsgraph.cmd_list.Invalidate();
#endif

#if defined(USE_VK)
            if (recorded_ok[cascade_ind])
            {
                recorded_ok[cascade_ind] = false;
                auto* const target = RImplementation.Target;
                const u32 size = target->rt_smap_depth->dwWidth;
                vk_backend_secondary_depth_area(
                    target->rt_smap_atlas->pRT, cascade_ind * size, 0, size, size, recorded_cmd[cascade_ind], 1);
                accumulate_cascade(cascade_ind);
                continue;
            }
            const bool atlas = m_direct_atlas;
#else
            constexpr bool atlas = false;
#endif

            bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
            bool bSpecial = !dsgraph.mapNormalPasses[1][0].empty() || !dsgraph.mapMatrixPasses[1][0].empty() ||
                !dsgraph.mapSorted.empty();
            if ((bNormal || bSpecial) && m_redraw_cascade[cascade_ind])
            {
#if defined(USE_VK)
                if (atlas)
                    RImplementation.Target->phase_smap_direct_atlas(dsgraph.cmd_list, cascade_ind);
                else
#endif
                    RImplementation.Target->phase_smap_direct(dsgraph.cmd_list, sun, cascade_ind);
                dsgraph.cmd_list.set_xform_world(Fidentity);
                dsgraph.cmd_list.set_xform_view(Fidentity);
                dsgraph.cmd_list.set_xform_project(sun->X.D[cascade_ind].combine);
                dsgraph.render_graph(0);
                if (R2_SUN_DETAILS_ON())
                    RImplementation.Details->Render(dsgraph.cmd_list, &dsgraph.o.view_frustum);
                sun->X.D[cascade_ind].transluent = FALSE;
                if (bSpecial)
                {
                    VERIFY(RImplementation.o.Tshadows);
                    sun->X.D[cascade_ind].transluent = TRUE;
                    RImplementation.Target->phase_smap_direct_tsh(dsgraph.cmd_list, sun, cascade_ind);
                    dsgraph.render_graph(1); // normal level, secondary priority
                    dsgraph.render_sorted(); // strict-sorted geoms
                }
            }

            if (o.mt_draw_enabled)
            {
                // Свет по каскаду накапливается в потоке кадра: там выбирается
                // срез для чтения, а он у карты теней один на всех.
                dsgraph.cmd_list.submit();
            }
            else if (!RImplementation.o.support_rt_arrays)
            {
                accumulate_cascade(cascade_ind);
            }
        }
    };

    if (o.mt_draw_enabled)
    {
        xr_parallel_for(TaskRange<u32>(0, R__NUM_SUN_CASCADES), render_cascade);
    }
    else
    {
        render_cascade(TaskRange<u32>(0, R__NUM_SUN_CASCADES));
    }
}

void render_sun::flush()
{
    if (!o.active)
        return;

    if (RImplementation.o.support_rt_arrays || o.mt_draw_enabled)
    {
        for (u32 cascade_ind = 0; cascade_ind < R__NUM_SUN_CASCADES; ++cascade_ind)
        {
            accumulate_cascade(cascade_ind);
        }
    }

#if defined(USE_VK)
    // Каскады нарисованы и отправлены; копии -- в потоке кадра, после них.
    // Замороженные каскады в атласе остаются прежними, как и их карты.
    if (m_combine_this_frame)
    {
        if (m_direct_atlas)
            vk_backend_target_ready(RImplementation.Target->rt_smap_atlas->pRT);
        else
        {
            for (u32 cascade_ind = 0; cascade_ind < R__NUM_SUN_CASCADES; ++cascade_ind)
            {
                if (m_redraw_cascade[cascade_ind])
                    RImplementation.Target->sun_combine_atlas_update(cascade_ind);
            }
        }
    }
#endif

    auto &cmd_list_imm = RImplementation.get_imm_context().cmd_list;
    cmd_list_imm.Invalidate();

    // Restore XForms
    cmd_list_imm.set_xform_world(Fidentity);
    cmd_list_imm.set_xform_view(Device.mView);
    cmd_list_imm.set_xform_project(Device.mProject);
}

void render_sun::accumulate_cascade(u32 cascade_ind)
{
#if defined(USE_DX11)
    //TracyD3D11Zone(HW.profiler_ctx, "render_sun::accumulate_cascade");
#endif

    auto* target  = RImplementation.Target;
    auto& dsgraph = RImplementation.get_context(contexts_ids[cascade_ind]);
#if defined(XR_PLATFORM_ANDROID)
    // У каждого каскада свой бэкенд, и его кэш «что уже привязано» -- текстуры,
    // буфер кадра, шейдеры -- живёт от кадра к кадру. Состояние GL одно на всех,
    // и между кадрами его меняют другие проходы: каскад пропускал привязку,
    // считая её сделанной, и читал чужую текстуру. Источники света свой кэш
    // сбрасывают (r2_R_lights.cpp), солнце -- нет.
    dsgraph.cmd_list.Invalidate();
#endif

    if ((cascade_ind == SE_SUN_NEAR) && target->use_minmax_sm_this_frame())
    {
        PIX_EVENT_CTX(dsgraph.cmd_list, SE_SUN_NEAR_MINMAX_GENERATE);
        target->create_minmax_SM(dsgraph.cmd_list);
    }

#if defined(USE_VK)
    // Решение на весь кадр принимает ближний каскад: он всегда первый.
    if (cascade_ind == 0)
    {
        m_combine_this_frame = RImplementation.o.sun_in_combine && !target->use_minmax_sm_this_frame();
        if (!m_combine_this_frame && (m_independent || m_direct_atlas))
            m_frozen_valid = false; // старому пути нужны карты с общим набором матриц
    }
    if (m_combine_this_frame)
    {
        target->accum_direct_combine(dsgraph.cmd_list, cascade_ind, m_sun_cascades[cascade_ind].xform,
            m_sun_cascades[cascade_ind].bias);
        dsgraph.cmd_list.submit();
        RImplementation.release_context(dsgraph.context_id);
        return;
    }
#endif

    // Accumulate
    target->rt_smap_depth->set_slice_read(cascade_ind);
    if (cascade_ind == 0)
    {
        PIX_EVENT_CTX(dsgraph.cmd_list, SE_SUN_NEAR);
        target->accum_direct_cascade(dsgraph.cmd_list, SE_SUN_NEAR, m_sun_cascades[cascade_ind].xform,
                                                     m_sun_cascades[cascade_ind].xform, m_sun_cascades[cascade_ind].bias);
    }
    else if (cascade_ind < R__NUM_SUN_CASCADES - 1)
    {
        PIX_EVENT_CTX(dsgraph.cmd_list, SE_SUN_MIDDLE);
        target->accum_direct_cascade(dsgraph.cmd_list, SE_SUN_MIDDLE, m_sun_cascades[cascade_ind].xform,
                                                     m_sun_cascades[cascade_ind - 1].xform, m_sun_cascades[cascade_ind].bias);
    }
    else
    {
        PIX_EVENT_CTX(dsgraph.cmd_list, SE_SUN_FAR);
        target->accum_direct_cascade(dsgraph.cmd_list, SE_SUN_FAR, m_sun_cascades[cascade_ind].xform,
                                                     m_sun_cascades[cascade_ind - 1].xform, m_sun_cascades[cascade_ind].bias);
    }

    dsgraph.cmd_list.submit(); // TODO: move into release (rename to submit?)

    RImplementation.release_context(dsgraph.context_id);
}
} // namespace xray::render::RENDER_NAMESPACE
