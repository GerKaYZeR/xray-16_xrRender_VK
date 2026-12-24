#include "stdafx.h"

namespace xray::render::RENDER_NAMESPACE
{
void CRender::render_lights(light_Package& LP)
{
    ZoneScoped;

    //////////////////////////////////////////////////////////////////////////
    // Refactor order based on ability to pack shadow-maps
    // 1. calculate area + sort in descending order
    // const	u16		smap_unassigned		= u16(-1);
    {
        xr_vector<light*>& source = LP.v_shadowed;
        for (u32 it = 0; it < source.size(); it++)
        {
            light* L = source[it];
            L->vis_update();
            if (!L->vis.visible)
            {
                source.erase(source.begin() + it);
                it--;
            }
            else
            {
                LR.compute_xf_spot(L);
            }
        }
    }

    // 2. refactor - infact we could go from the backside and sort in ascending order
    {
        xr_vector<light*>& source = LP.v_shadowed;
        xr_vector<light*> refactored;
        refactored.reserve(source.size());
        const size_t total = source.size();

        for (u16 smap_ID = 0; refactored.size() != total; ++smap_ID)
        {
            LP_smap_pool.initialize(RImplementation.o.smapsize);
            std::sort(source.begin(), source.end(), [](light* l1, light* l2)
            {
                const u32 a0 = l1->X.S.size;
                const u32 a1 = l2->X.S.size;
                return a0 > a1; // reverse -> descending
            });
            for (size_t test = 0; test < source.size(); ++test)
            {
                light* L = source[test];
                SMAP_Rect R{};
                if (LP_smap_pool.push(R, L->X.S.size))
                {
                    // OK
                    L->X.S.posX = R.min.x;
                    L->X.S.posY = R.min.y;
                    L->vis.smap_ID = smap_ID;
                    refactored.push_back(L);
                    source.erase(source.begin() + test);
                    --test;
                }
            }
        }

        // save (lights are popped from back)
        std::reverse(refactored.begin(), refactored.end());
        LP.v_shadowed = std::move(refactored);
    }

    auto& cmd_list = get_imm_context().cmd_list;
    Target->rt_smap_depth->set_slice_read(R__SMAP_LIGHTS_SLICE);

    PIX_EVENT(SHADOWED_LIGHTS);

    //////////////////////////////////////////////////////////////////////////
    // sort lights by importance???
    // while (has_any_lights_that_cast_shadows) {
    //		if (has_point_shadowed)		->	generate point shadowmap
    //		if (has_spot_shadowed)		->	generate spot shadowmap
    //		switch-to-accumulator
    //		if (has_point_unshadowed)	-> 	accum point unshadowed
    //		if (has_spot_unshadowed)	-> 	accum spot unshadowed
    //		if (was_point_shadowed)		->	accum point shadowed
    //		if (was_spot_shadowed)		->	accum spot shadowed
    //	}
    //	if (left_some_lights_that_doesn't cast shadows)
    //		accumulate them
    static xr_vector<light*> L_spot_s;

    struct task_data_t
    {
        light* L{};
        Task* task{};
        u32 batch_id{};
    };
    static xr_vector<task_data_t> lights_queue{};
    lights_queue.reserve(R__NUM_SUN_CASCADES);

    // Тени одного источника -- в его место в атласе.
    const auto record_light = [](R_dsgraph_structure& dsgraph, light* L, bool bSpecial)
    {
        auto* target = RImplementation.Target;
        target->phase_smap_spot(dsgraph.cmd_list, L);
        dsgraph.cmd_list.set_xform_world(Fidentity);
        dsgraph.cmd_list.set_xform_view(L->X.S.view);
        dsgraph.cmd_list.set_xform_project(L->X.S.project);
        dsgraph.render_graph(0);
        if (R2_SUN_DETAILS_ON())
            RImplementation.Details->Render(dsgraph.cmd_list, &dsgraph.o.view_frustum);
        L->X.S.transluent = FALSE;
        if (bSpecial)
        {
            L->X.S.transluent = TRUE;
            target->phase_smap_spot_tsh(dsgraph.cmd_list, L);
            PIX_EVENT_CTX(dsgraph.cmd_list, SHADOWED_LIGHTS_RENDER_GRAPH);
            dsgraph.render_graph(1); // normal level, secondary priority
            PIX_EVENT_CTX(dsgraph.cmd_list, SHADOWED_LIGHTS_RENDER_SORTED);
            dsgraph.render_sorted(); // strict-sorted geoms
        }
    };

#if defined(USE_VK)
    // Тени пакета на рабочих потоках (r2_mt_lights, 29.10).
    //
    // Recording the shadow passes was the largest piece of the frame thread left: 38-65 lights a frame, each
    // a render_graph of 400-3000 draws, all written one after another into the frame's command buffer. The
    // lights of one batch share the atlas but each draws only into its own rectangle, so their order inside
    // the batch does not matter -- only "all of the batch, then its accumulation" does. Each light now gets
    // its own context and records, right after building its list, into a secondary command buffer on a
    // worker; the frame thread opens the atlas pass once (the pending clear becomes its load op, as before)
    // and executes the buffers in the batch order. One pass, the same draws, the same order of batches and
    // accumulation -- the picture does not change.
    //
    // Что остаётся потоку кадра: счётчики, список для накопления, запросы видимости теней (smapvis) -- они
    // рисуют в проход с обычным содержимым, поэтому ради них проход вторичных буферов закрывается, -- и
    // источник, чей буфер почему-то не начался (тогда он рисуется прежним путём, в буфер кадра).
    static std::array<bool, R__NUM_CONTEXTS> recorded{};
    // Что нашлось в списках источника (1 -- обычные проходы, 2 -- особые). Считается в задаче до записи:
    // render_graph опустошает списки по мере отрисовки, и после неё поток кадра увидел бы пустой источник.
    static std::array<u8, R__NUM_CONTEXTS> contents{};
    bool secondary_pass_open = false;
    bool mt_record = false;
    // Контекст пула с номером CHW::IMM_CTX_ID пишет в тот же буфер Vulkan, что и поток кадра: источнику он не
    // годится (его пришлось бы рисовать в буфер кадра, разрывая проход атласа). На время пакета он занят.
    u32 reserved_imm = R_dsgraph_structure::INVALID_CONTEXT_ID;
    // Запросы видимости теней (smapvis) пакета. Запрос рисует в атлас в проходе с обычным содержимым: сделанный
    // сразу за своим источником, он закрывал бы проход вторичных буферов почти на каждом источнике (атлас
    // грузился бы и выгружался заново). Источники пишут каждый в свой прямоугольник, поэтому запрос после всего
    // пакета видит ту же глубину, что и сразу после своего источника.
    static xr_vector<std::pair<light*, u32>> pending_queries;

    // Источники берутся с головы очереди, по одному, пока в ней не останется keep: контекст нужен новому
    // источнику -- ждём только самый старый, остальные пишутся дальше. Порядок источников (и их накопления)
    // тот же, что при записи подряд.
    const auto& flush_lights_mt = [&](size_t keep)
    {
        ZoneScopedN("flush lights mt");
        size_t done = 0;
        for (; lights_queue.size() - done > keep; ++done)
        {
            const auto& [L, task, batch_id] = lights_queue[done];
            if (task)
                TaskScheduler->Wait(*task);

            auto& dsgraph = get_context(batch_id);
            const bool bNormal = contents[batch_id] & 1;
            const bool bSpecial = contents[batch_id] & 2;
            const bool fallback = (bNormal || bSpecial) && !recorded[batch_id];
            smapvis& vis = L->svis[batch_id];

            if (bNormal || bSpecial)
            {
                Stats.s_merged++;
                L_spot_s.push_back(L);
                if (recorded[batch_id])
                {
                    if (!secondary_pass_open)
                    {
                        vk_backend_secondary_pass_begin();
                        secondary_pass_open = true;
                    }
                    vk_backend_secondary_execute(batch_id);
                }
            }
            else
            {
                Stats.s_finalclip++;
            }

            // Дальше контекст пишет в буфер кадра, как при записи подряд.
            dsgraph.cmd_list.context_id = CHW::IMM_CTX_ID;
            if (fallback)
            {
                if (secondary_pass_open)
                {
                    vk_backend_secondary_pass_end();
                    secondary_pass_open = false;
                }
                dsgraph.cmd_list.Invalidate();
                record_light(dsgraph, L, bSpecial);
            }

            const bool query = vis.end_deferred();
            if (query)
                pending_queries.emplace_back(L, batch_id);
            RImplementation.release_context(batch_id);
        }
        lights_queue.erase(lights_queue.begin(), lights_queue.begin() + done);
    };
#endif

    const auto& flush_lights = [&]()
    {
#if defined(USE_VK)
        if (mt_record)
        {
            flush_lights_mt(0);
            return;
        }
#endif
        ZoneScopedN("flush lights");
        for (const auto& [L, task, batch_id] : lights_queue)
        {
            if (task)
                TaskScheduler->Wait(*task);

            auto& dsgraph = get_context(batch_id);

            const bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
            const bool bSpecial = !dsgraph.mapNormalPasses[1][0].empty() || !dsgraph.mapMatrixPasses[1][0].empty() ||
                !dsgraph.mapSorted.empty();
            if (bNormal || bSpecial)
            {
                PIX_EVENT_CTX(dsgraph.cmd_list, SHADOWED_LIGHT);

                Stats.s_merged++;
                L_spot_s.push_back(L);
#if defined(XR_PLATFORM_ANDROID)
                // Бэкенд пакета общий с каскадами солнца (номера контекстов те же),
                // а его кэш привязок живёт между проходами -- сбрасываем, как и
                // основной бэкенд ниже после flush_lights.
                dsgraph.cmd_list.Invalidate();
#endif
                record_light(dsgraph, L, bSpecial);
            }
            else
            {
                Stats.s_finalclip++;
            }

            L->svis[batch_id].end(); // NOTE(DX11): occqs are fetched here, this should be done on the imm context only
            RImplementation.release_context(batch_id);
        }

        lights_queue.clear();
    };

    while (!LP.v_shadowed.empty())
    {
        // if (has_spot_shadowed)
        Stats.s_used++;

        // generate spot shadowmap
        Target->phase_smap_spot_clear(cmd_list);
#if defined(USE_VK)
        {
            // Цели прохода -- те же, что поставит phase_smap_spot любому контексту: срез источников один на всех.
            const GLuint smap_color[3] = { Target->rt_smap_surf ? Target->rt_smap_surf->pRT : 0, 0, 0 };
            const GLuint smap_depth = Target->rt_smap_depth->rt_for(CHW::IMM_CTX_ID);
            mt_record = o.mt_calculate && vk_backend_secondary_prepare(smap_color, smap_depth);
            secondary_pass_open = false;
        }
#endif
        xr_vector<light*>& source = LP.v_shadowed;
        light* L = source.back();
        const u16 sid = L->vis.smap_ID;
        while (true)
        {
            if (source.empty())
                break;
            L = source.back();
            if (L->vis.smap_ID != sid)
                break;

#if defined(USE_VK)
            // r2_mt_lights N: не больше N источников в работе разом.
            if (mt_record && !lights_queue.empty() && lights_queue.size() >= u32(std::max(g_vk_mt_lights, 1)))
            {
                flush_lights_mt(lights_queue.size() - 1);
                continue;
            }
            const auto batch_id = alloc_context(mt_record);
            if (mt_record && batch_id == CHW::IMM_CTX_ID)
            {
                reserved_imm = batch_id;
                continue;
            }
#else
            const auto batch_id = alloc_context(false);
#endif
            if (batch_id == R_dsgraph_structure::INVALID_CONTEXT_ID)
            {
                VERIFY(!lights_queue.empty());
#if defined(USE_VK)
                if (mt_record)
                {
                    flush_lights_mt(lights_queue.size() - 1);
                    continue;
                }
#endif
                flush_lights();
                continue;
            }

            source.pop_back();
            Lights_LastFrame.push_back(L);

            task_data_t data{};
            data.batch_id = batch_id;
            data.L = L;

            const auto& calc_lights = [data]
            {
                ZoneScopedN("calc lights");
                auto& dsgraph = RImplementation.get_context(data.batch_id);
                {
                    auto* L = data.L;

                    L->svis[data.batch_id].begin();

                    dsgraph.o.phase = PHASE_SMAP;
                    dsgraph.r_pmask(true, RImplementation.o.Tshadows);
                    dsgraph.o.sector_id = L->spatial.sector_id;
                    dsgraph.o.view_pos = L->position;
                    dsgraph.o.xform = L->X.S.combine;
                    dsgraph.o.view_frustum.CreateFromMatrix(L->X.S.combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));

                    dsgraph.build_subspace();
                }
            };

#if defined(USE_VK)
            // Список и сразу запись -- на том же рабочем потоке.
            const auto& calc_and_record = [data, calc_lights, record_light]
            {
                calc_lights();
                ZoneScopedN("record lights");
                auto& dsgraph = RImplementation.get_context(data.batch_id);
                const bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
                const bool bSpecial = !dsgraph.mapNormalPasses[1][0].empty() || !dsgraph.mapMatrixPasses[1][0].empty() ||
                    !dsgraph.mapSorted.empty();
                recorded[data.batch_id] = false;
                contents[data.batch_id] = u8((bNormal ? 1 : 0) | (bSpecial ? 2 : 0));
                if (!bNormal && !bSpecial)
                    return;
                if (!vk_backend_secondary_begin(data.batch_id))
                    return;
                dsgraph.cmd_list.Invalidate();
                record_light(dsgraph, data.L, bSpecial);
                vk_backend_secondary_end(data.batch_id);
                recorded[data.batch_id] = true;
            };
            if (mt_record)
            {
                data.task = &TaskScheduler->AddTask(calc_and_record);
            }
            else
#endif
            // calculate
            if (o.mt_calculate)
            {
                data.task = &TaskScheduler->AddTask(calc_lights);
            }
            else
            {
                calc_lights();
            }
            lights_queue.emplace_back(data);
        }
        flush_lights(); // in case if something left
#if defined(USE_VK)
        if (secondary_pass_open)
        {
            vk_backend_secondary_pass_end();
            secondary_pass_open = false;
        }
        if (!pending_queries.empty())
        {
            // Контекст для запросов пишет в буфер кадра (как пакет при записи подряд) и настраивается на источник
            // так же, как его собственный (calc_lights).
            const u32 query_id = alloc_context(false);
            if (query_id != R_dsgraph_structure::INVALID_CONTEXT_ID)
            {
                auto& graph = get_context(query_id);
                graph.cmd_list.Invalidate();
                for (const auto& [QL, qid] : pending_queries)
                {
                    graph.o.phase = PHASE_SMAP;
                    graph.r_pmask(true, o.Tshadows);
                    graph.o.sector_id = QL->spatial.sector_id;
                    graph.o.view_pos = QL->position;
                    graph.o.xform = QL->X.S.combine;
                    graph.o.view_frustum.CreateFromMatrix(QL->X.S.combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));
                    Target->phase_smap_spot(graph.cmd_list, QL);
                    graph.cmd_list.set_xform_world(Fidentity);
                    graph.cmd_list.set_xform_view(QL->X.S.view);
                    graph.cmd_list.set_xform_project(QL->X.S.project);
                    QL->svis[qid].issue_query(graph);
                }
                RImplementation.release_context(query_id);
            }
            pending_queries.clear();
        }
        if (reserved_imm != R_dsgraph_structure::INVALID_CONTEXT_ID)
        {
            RImplementation.release_context(reserved_imm);
            reserved_imm = R_dsgraph_structure::INVALID_CONTEXT_ID;
        }
        mt_record = false;
#endif

        cmd_list.Invalidate();

        PIX_EVENT(UNSHADOWED_LIGHTS);

        //		switch-to-accumulator
        Target->phase_accumulator(cmd_list);

        PIX_EVENT(POINT_LIGHTS);

        //		if (has_point_unshadowed)	-> 	accum point unshadowed
        if (!LP.v_point.empty())
        {
            light* L2 = LP.v_point.back();
            LP.v_point.pop_back();
            L2->vis_update();
            if (L2->vis.visible)
            {
                Target->accum_point(cmd_list, L2);
                render_indirect(L2);
            }
        }

        PIX_EVENT(SPOT_LIGHTS);

        //		if (has_spot_unshadowed)	-> 	accum spot unshadowed
        if (!LP.v_spot.empty())
        {
            light* L2 = LP.v_spot.back();
            LP.v_spot.pop_back();
            L2->vis_update();
            if (L2->vis.visible)
            {
                LR.compute_xf_spot(L2);
                Target->accum_spot(cmd_list, L2);
                render_indirect(L2);
            }
        }

        PIX_EVENT(SPOT_LIGHTS_ACCUM_VOLUMETRIC);

        //		if (was_spot_shadowed)		->	accum spot shadowed
        if (!L_spot_s.empty())
        {
            PIX_EVENT(ACCUM_SPOT);
            for (light* p_light : L_spot_s)
            {
                Target->accum_spot(cmd_list, p_light);
                render_indirect(p_light);
            }

            PIX_EVENT(ACCUM_VOLUMETRIC);
            if (RImplementation.o.advancedpp && ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))
                for (light* p_light : L_spot_s)
                    Target->accum_volumetric(cmd_list, p_light);

            L_spot_s.clear();
        }
    }

    PIX_EVENT(POINT_LIGHTS_ACCUM);
    // Point lighting (unshadowed, if left)
    if (!LP.v_point.empty())
    {
        xr_vector<light*>& Lvec = LP.v_point;
        for (light* p_light : Lvec)
        {
            p_light->vis_update();
            if (p_light->vis.visible)
            {
                render_indirect(p_light);
                Target->accum_point(cmd_list, p_light);
            }
        }
        Lvec.clear();
    }

    PIX_EVENT(SPOT_LIGHTS_ACCUM);
    // Spot lighting (unshadowed, if left)
    if (!LP.v_spot.empty())
    {
        xr_vector<light*>& Lvec = LP.v_spot;
        for (light* p_light : Lvec)
        {
            p_light->vis_update();
            if (p_light->vis.visible)
            {
                LR.compute_xf_spot(p_light);
                render_indirect(p_light);
                Target->accum_spot(cmd_list, p_light);
            }
        }
        Lvec.clear();
    }
}

void CRender::render_indirect(light* L) const
{
    if (!ps_r2_ls_flags.test(R2FLAG_GI))
        return;

    auto& cmd_list = RImplementation.get_imm_context().cmd_list;

    light LIGEN;
    LIGEN.set_type(IRender_Light::REFLECTED);
    LIGEN.set_shadow(false);
    LIGEN.set_cone(PI_DIV_2 * 2.f);

    const xr_vector<light_indirect>& Lvec = L->indirect;
    if (Lvec.empty())
        return;
    const float LE = L->color.intensity();
    for (auto& LI : Lvec)
    {
        // energy and color
        const float LIE = LE * LI.E;
        if (LIE < ps_r2_GI_clip)
            continue;

        Fvector T{ L->color.r, L->color.g, L->color.b };
        T.mul(LI.E);
        LIGEN.set_color(T.x, T.y, T.z);

        // geometric
        Fvector L_up{ 0, 1, 0 }, L_right;
        if (_abs(L_up.dotproduct(LI.D)) > .99f)
            L_up = { 0, 0, 1 };

        L_right.crossproduct(L_up, LI.D).normalize();
        LIGEN.spatial.sector_id = LI.S;
        LIGEN.set_position(LI.P);
        LIGEN.set_rotation(LI.D, L_right);

        // range
        // dist^2 / range^2 = A - has infinity number of solutions
        // approximate energy by linear fallof Emax / (1 + x) = Emin
        const float Emax = LIE;
        const float Emin = 1.f / 255.f;
        const float x = (Emax - Emin) / Emin;
        if (x < 0.1f)
            continue;
        LIGEN.set_range(x);

        Target->accum_reflected(cmd_list, &LIGEN);
    }
}
} // namespace xray::render::RENDER_NAMESPACE
