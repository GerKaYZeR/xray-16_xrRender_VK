#include "stdafx.h"
#if defined(USE_VK)
#include "Layers/xrRenderVK/vkBackend.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
// Насколько далеко вдоль v уходит часть единичного шара внутри пирамиды |x|, |y| <= k*z.
float cone_reach(const Fvector& v, float k)
{
    if (v.z > 0 && _abs(v.x) <= k * v.z && _abs(v.y) <= k * v.z)
        return v.magnitude();
    float best = 0.f;
    const float side = 1.f / (1.f + k * k), corner = 1.f / _sqrt(1.f + 2.f * k * k);
    for (const float s : { -1.f, 1.f })
    {
        float t = (s * v.x - k * v.z) * side;
        Fvector p{ v.x - s * t, v.y, v.z + k * t };
        if (p.z > 0 && _abs(p.y) <= k * p.z)
            best = std::max(best, p.magnitude());
        t = (s * v.y - k * v.z) * side;
        p.set(v.x, v.y - s * t, v.z + k * t);
        if (p.z > 0 && _abs(p.x) <= k * p.z)
            best = std::max(best, p.magnitude());
        for (const float u : { -1.f, 1.f })
            best = std::max(best, (s * k * v.x + u * k * v.y + v.z) * corner);
    }
    return best;
}

// Лампа, от которой на экран ничего не попадёт: погасшая, целиком за туманом или вся за одной плоскостью кадра.
// Освещаемый объём -- пирамида из лампы (грань точечной -- 90°) внутри шара дальности.
bool lamp_unseen(const light* L, const CFrustum& view)
{
    const Fcolor& c = L->color;
    if (std::max({ c.r, c.g, c.b }) * L->get_LOD() < 0.25f / 255.f)
        return true;
    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    if (!L->flags.bVolumetric && L->position.distance_to(Device.vCameraPosition) - L->range > env.fog_far * 1.01f)
        return true;

    const bool cone = L->flags.type == IRender_Light::OMNIPART || L->flags.type == IRender_Light::SPOT;
    Fvector dir = L->direction, up, right = L->right;
    if (cone)
    {
        dir.normalize();
        if (right.square_magnitude() > EPS)
        {
            right.normalize();
            up.crossproduct(dir, right).normalize();
        }
        else
        {
            up.set(0, 1, 0);
            if (_abs(up.dotproduct(dir)) > .99f)
                up.set(0, 0, 1);
        }
        right.crossproduct(up, dir).normalize();
        up.crossproduct(dir, right).normalize();
    }
    const float k = L->flags.type == IRender_Light::SPOT ? tanf(L->cone / 2.f) : 1.f;
    for (size_t i = 0; i < view.p_count; ++i)
    {
        const Fvector& n = view.planes[i].n;
        const Fvector v{ -n.dotproduct(right), -n.dotproduct(up), -n.dotproduct(dir) };
        if (view.planes[i].classify(L->position) - L->range * (cone ? cone_reach(v, k) : 1.f) > 0.05f)
            return true;
    }
    return false;
}

struct task_data_t
{
    light* L{};
    Task* task{};
    u32 batch_id{};
};
xr_vector<task_data_t> lights_queue;

// Список видимого источнику.
void calc_light(light* L, u32 batch_id)
{
    ZoneScopedN("calc lights");
    auto& dsgraph = RImplementation.get_context(batch_id);
    L->svis[batch_id].begin();

    dsgraph.o.phase = CRender::PHASE_SMAP;
    dsgraph.r_pmask(true, RImplementation.o.Tshadows);
    dsgraph.o.sector_id = L->spatial.sector_id;
    dsgraph.o.view_pos = L->position;
    dsgraph.o.xform = L->X.S.combine;
    dsgraph.o.view_frustum.CreateFromMatrix(L->X.S.combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));

    dsgraph.build_subspace();
}

// Тени одного источника -- в его место в атласе.
void record_light(R_dsgraph_structure& dsgraph, light* L, bool bSpecial)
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
}

#if defined(USE_VK)
std::array<bool, R__NUM_CONTEXTS> recorded{};
// Что нашлось в списках источника (1 -- обычные проходы, 2 -- особые). Считается в задаче до записи:
// render_graph опустошает списки по мере отрисовки, и после неё поток кадра увидел бы пустой источник.
std::array<u8, R__NUM_CONTEXTS> contents{};

// Список и сразу запись -- на том же рабочем потоке.
void calc_and_record(light* L, u32 batch_id)
{
    calc_light(L, batch_id);
    ZoneScopedN("record lights");
    auto& dsgraph = RImplementation.get_context(batch_id);
    const bool bNormal = !dsgraph.mapNormalPasses[0][0].empty() || !dsgraph.mapMatrixPasses[0][0].empty();
    const bool bSpecial = !dsgraph.mapNormalPasses[1][0].empty() || !dsgraph.mapMatrixPasses[1][0].empty() ||
        !dsgraph.mapSorted.empty();
    recorded[batch_id] = false;
    contents[batch_id] = u8((bNormal ? 1 : 0) | (bSpecial ? 2 : 0));
    if (!bNormal && !bSpecial)
        return;
    if (!vk_backend_secondary_begin(batch_id))
        return;
    dsgraph.cmd_list.Invalidate();
    record_light(dsgraph, L, bSpecial);
    vk_backend_secondary_end(batch_id);
    recorded[batch_id] = true;
}
#endif

// Начатое до солнца (lights_start): render_lights подхватывает.
struct early_state
{
    bool prepared{}; // источники пакета отобраны и разложены по атласу
    bool running{};  // первые источники первой партии уже пишутся
    u16 sid{};
    u32 reserved_imm{ R_dsgraph_structure::INVALID_CONTEXT_ID };
} early;
} // namespace

void CRender::lights_cull(light_Package& LP)
{
    if (ps_r2_lamp_cull)
    {
        CFrustum view;
        view.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);
        const auto unseen = [&view](const light* L) { return lamp_unseen(L, view); };
        for (xr_vector<light*>* list : { &LP.v_shadowed, &LP.v_point, &LP.v_spot })
        {
            list->erase(std::remove_if(list->begin(), list->end(), unseen), list->end());
        }
    }
}

void CRender::lights_prepare(light_Package& LP)
{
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
}

// Рабочие потоки простаивали, пока поток кадра записывал тени солнца, а потом он же ждал их и писал тени ламп сам.
// Первые источники уходят в задачи заранее: запись во вторичные буферы от буфера кадра не зависит, исполняются они
// на прежнем месте и в прежнем порядке.
void CRender::lights_start(light_Package& LP)
{
#if defined(USE_VK)
    VERIFY(lights_queue.empty() && !early.running);
    if (!o.mt_calculate || o.oldshadowcascades || LP.v_shadowed.empty())
        return;
    lights_prepare(LP);
    early.prepared = true;
    if (LP.v_shadowed.empty())
        return;

    Target->smap_lights_slice = R__SMAP_LIGHTS_SLICE;
    Target->rt_smap_depth->set_slice_write(CHW::IMM_CTX_ID, R__SMAP_LIGHTS_SLICE);
    const GLuint smap_color[3] = { Target->rt_smap_surf ? Target->rt_smap_surf->pRT : 0, 0, 0 };
    if (!vk_backend_secondary_prepare(smap_color, Target->rt_smap_depth->rt_for(CHW::IMM_CTX_ID)))
        return;

    early.sid = LP.v_shadowed.back()->vis.smap_ID;
    while (!LP.v_shadowed.empty() && LP.v_shadowed.back()->vis.smap_ID == early.sid &&
        lights_queue.size() < size_t(std::max(g_vk_mt_lights, 1)))
    {
        const u32 batch_id = alloc_context(true);
        if (batch_id == R_dsgraph_structure::INVALID_CONTEXT_ID)
            break;
        if (batch_id == CHW::IMM_CTX_ID)
        {
            early.reserved_imm = batch_id;
            continue;
        }
        task_data_t data{};
        data.batch_id = batch_id;
        data.L = LP.v_shadowed.back();
        LP.v_shadowed.pop_back();
        Lights_LastFrame.push_back(data.L);
        data.task = &TaskScheduler->AddTask([data] { calc_and_record(data.L, data.batch_id); });
        lights_queue.emplace_back(data);
    }
    early.running = !lights_queue.empty();
#else
    UNUSED(LP);
#endif
}

void CRender::render_lights(light_Package& LP, const std::function<void()>& before_accum)
{
    ZoneScoped;

    if (!early.prepared)
        lights_prepare(LP);
    early.prepared = false;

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
    // Свободные срезы карты теней. Каскады солнца при r2_sun_direct живут в общей карте, и их срезы пусты: в каждый
    // помещается ещё одна партия ламп. Сначала рисуются тени всех партий, потом весь свет -- одним проходом.
    static xr_vector<std::pair<light*, u32>> lit; // источник и срез с его тенью
    u32 slices[R__NUM_SUN_CASCADES + 1] = { R__SMAP_LIGHTS_SLICE };
    u32 slices_num = 1;
#if defined(USE_VK)
    if (ps_r2_lamp_onepass && r_sun.maps_free())
        for (u32 i = 0; i < R__NUM_SUN_CASCADES; ++i)
            slices[slices_num++] = i;
#endif
    bool before_done = !before_accum;
    const auto run_before = [&]
    {
        if (!before_done)
            before_accum();
        before_done = true;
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
    bool secondary_pass_open = false;
    bool mt_record = false;
    // Контекст пула с номером CHW::IMM_CTX_ID пишет в тот же буфер Vulkan, что и поток кадра: источнику он не
    // годится (его пришлось бы рисовать в буфер кадра, разрывая проход атласа). На время пакета он занят.
    u32 reserved_imm = early.reserved_imm;
    early.reserved_imm = R_dsgraph_structure::INVALID_CONTEXT_ID;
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

    while (!LP.v_shadowed.empty() || !lights_queue.empty())
    {
    u32 batches = 0;
    for (; batches < slices_num && (!LP.v_shadowed.empty() || !lights_queue.empty()); ++batches)
    {
        Target->smap_lights_slice = slices[batches];
        // if (has_spot_shadowed)
        Stats.s_used++;

        // generate spot shadowmap
        Target->phase_smap_spot_clear(cmd_list);
#if defined(USE_VK)
        // Партия, начатая в lights_start: цели и срез уже выбраны, рабочие потоки их читают.
        const bool adopted = early.running;
        early.running = false;
        if (adopted)
        {
            mt_record = true;
            secondary_pass_open = false;
        }
        else
        {
            // Цели прохода -- те же, что поставит phase_smap_spot любому контексту: срез источников один на всех.
            const GLuint smap_color[3] = { Target->rt_smap_surf ? Target->rt_smap_surf->pRT : 0, 0, 0 };
            const GLuint smap_depth = Target->rt_smap_depth->rt_for(CHW::IMM_CTX_ID);
            mt_record = o.mt_calculate && vk_backend_secondary_prepare(smap_color, smap_depth);
            secondary_pass_open = false;
        }
#endif
        xr_vector<light*>& source = LP.v_shadowed;
        light* L = nullptr;
#if defined(USE_VK)
        const u16 sid = adopted ? early.sid : source.back()->vis.smap_ID;
#else
        const u16 sid = source.back()->vis.smap_ID;
#endif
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

#if defined(USE_VK)
            if (mt_record)
            {
                data.task = &TaskScheduler->AddTask([data] { calc_and_record(data.L, data.batch_id); });
            }
            else
#endif
            // calculate
            if (o.mt_calculate)
            {
                data.task = &TaskScheduler->AddTask([data] { calc_light(data.L, data.batch_id); });
            }
            else
            {
                calc_light(data.L, data.batch_id);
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
        for (light* p_light : L_spot_s)
            lit.emplace_back(p_light, slices[batches]);
        L_spot_s.clear();
    }

        cmd_list.Invalidate();
#if defined(USE_VK)
        // Раскладка всех срезов меняется до прохода света: первое чтение внутри него рвало бы проход.
        if (ps_r2_lamp_onepass)
        {
            for (u32 i = 0; i < batches; ++i)
            {
                Target->rt_smap_depth->set_slice_read(slices[i]);
                vk_backend_target_ready(Target->rt_smap_depth->pRT);
            }
        }
#endif
#if defined(USE_VK)
        // Свет ламп идёт в кадр: объёмный свет со своей целью -- до него, иначе он рвал бы проход кадра.
        const bool volumes_first = Target->lamps_in_frame;
        if (volumes_first && RImplementation.o.advancedpp && ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))
            for (const auto& [p_light, slice] : lit)
            {
                Target->rt_smap_depth->set_slice_read(slice);
                Target->accum_volumetric(cmd_list, p_light);
            }
#else
        constexpr bool volumes_first = false;
#endif
        run_before();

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
        if (!lit.empty())
        {
            PIX_EVENT(ACCUM_SPOT);
            for (const auto& [p_light, slice] : lit)
            {
                Target->rt_smap_depth->set_slice_read(slice);
                Target->accum_spot(cmd_list, p_light);
                render_indirect(p_light);
            }

            PIX_EVENT(ACCUM_VOLUMETRIC);
            if (!volumes_first && RImplementation.o.advancedpp && ps_r2_ls_flags.is(R2FLAG_VOLUMETRIC_LIGHTS))
                for (const auto& [p_light, slice] : lit)
                {
                    Target->rt_smap_depth->set_slice_read(slice);
                    Target->accum_volumetric(cmd_list, p_light);
                }

            lit.clear();
        }
    }

    run_before();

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
