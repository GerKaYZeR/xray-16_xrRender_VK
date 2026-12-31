#include "stdafx.h"

#include "xrEngine/PS_instance.h"
#include "xrCore/Threading/TaskManager.hpp"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/CustomHUD.h"
#include "xrEngine/xr_object.h"

#include "Layers/xrRender/FBasicVisual.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/PerfReport.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{

#include "Layers/xrRender/PhaseTimer_Android.h"

void CRender::RenderMenu()
{
#if defined(USE_DX11)
    TracyD3D11Zone(HW.profiler_ctx, "render_menu");
#endif
    PIX_EVENT(render_menu);
    //	Globals
    RCache.set_CullMode(CULL_CCW);
    RCache.set_Stencil(FALSE);
    RCache.set_ColorWriteEnable();

#if defined(XR_PLATFORM_ANDROID)
    // «Разрешение рендеринга» меньше 100 %: цели сцены меньше экрана, а координаты интерфейса -- экранные; меню,
    // нарисованное в rt_Generic_0, обрезалось (пропадал текст, ТЧ) и растягивалось с пикселями (ЧН, 22.10).
    // Тогда меню рисуется в свои цели размера экрана -- с тем же искажением, что и всегда (без него лупа шняги ТЧ
    // не увеличивала текст под полосой, 22.10).
    const bool menu_full = Target->get_scene_width() != Device.dwWidth || Target->get_scene_height() != Device.dwHeight;
    if (menu_full)
    {
        if (!Target->rt_menu_full0)
        {
            Target->rt_menu_full0.create("$user$menu_full0", Device.dwWidth, Device.dwHeight, D3DFMT_A8R8G8B8, 1);
            Target->rt_menu_full1.create("$user$menu_full1", Device.dwWidth, Device.dwHeight, D3DFMT_A8R8G8B8, 1);
            Target->s_menu_full.create("distort_menu_full");
        }
        Target->u_setrt(RCache, Device.dwWidth, Device.dwHeight, Target->rt_menu_full0->pRT, 0, 0, Target->get_base_zb());
        RCache.ClearRT(Target->rt_menu_full0, color_rgba(0, 0, 0, 255));
        g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
        Target->u_setrt(RCache, Device.dwWidth, Device.dwHeight, Target->rt_menu_full1->pRT, 0, 0, Target->get_base_zb());
        RCache.ClearRT(Target->rt_menu_full1, color_rgba(127, 127, 0, 127));
        g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
    }
    else
#endif
    {
    // Main Render
    {
#if defined(USE_VK)
        // MSAA: rt_Generic_0 одно-сэмпловая -- и глубина к ней тоже (Vulkan).
        Target->u_setrt(RCache, Target->rt_Generic_0, nullptr, nullptr,
            RImplementation.o.msaa ? Target->rt_Base_Depth : Target->rt_MSAADepth); // LDR RT
#else
        Target->u_setrt(RCache, Target->rt_Generic_0, nullptr, nullptr, Target->rt_MSAADepth); // LDR RT
#endif
        g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
    }
    // Distort
    {
#if defined(USE_VK)
        Target->u_setrt(RCache, Target->rt_Generic_1, nullptr, nullptr,
            RImplementation.o.msaa ? Target->rt_Base_Depth : Target->rt_MSAADepth); // Now RT is a distortion mask
#else
        Target->u_setrt(RCache, Target->rt_Generic_1, nullptr, nullptr, Target->rt_MSAADepth); // Now RT is a distortion mask
#endif
        RCache.ClearRT(Target->rt_Generic_1, color_rgba(127, 127, 0, 127));
        g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI
    }

    }

    // Actual Display
    Target->u_setrt(RCache, Device.dwWidth, Device.dwHeight, Target->get_base_rt(), 0, 0, Target->get_base_zb());
#if defined(XR_PLATFORM_ANDROID)
    RCache.set_Shader(menu_full ? Target->s_menu_full : Target->s_menu);
#else
    RCache.set_Shader(Target->s_menu);
#endif
    RCache.set_Geometry(Target->g_menu);

    Fvector2 p0, p1;
    u32 Offset;
    u32 C = color_rgba(255, 255, 255, 255);
    float _w = float(Device.dwWidth);
    float _h = float(Device.dwHeight);
    float d_Z = EPS_S;
    float d_W = 1.f;
    p0.set(.5f / _w, .5f / _h);
    p1.set((_w + .5f) / _w, (_h + .5f) / _h);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, Target->g_menu->vb_stride, Offset);
#if defined(USE_DX11)
    pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
    pv++;
    pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
    pv++;
    pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
    pv++;
    pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
    pv++;
#elif defined(USE_OGL)
    pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
    pv++;
    pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
    pv++;
    pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
    pv++;
    pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
    pv++;
#else
#   error No graphics API selected or enabled!
#endif
    RImplementation.Vertex.Unlock(4, Target->g_menu->vb_stride);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

extern u32 g_r;
void CRender::Render()
{
    ZoneScoped;
#if defined(USE_DX11)
    TracyD3D11Zone(HW.profiler_ctx, "Render");
#endif
    PIX_EVENT(CRender_Render);

    g_r = 1;

    rmNormal(RCache);

    IMainMenu* pMainMenu = g_pGamePersistent ? g_pGamePersistent->m_pMainMenu : 0;
    bool bMenu = pMainMenu ? pMainMenu->CanSkipSceneRendering() : false;

    // XXX: do we need to handle case when there is level, but HUD isn't loaded yet?
    // if (!(g_pGameLevel && g_hud) || bMenu)
    // Полноэкранный ролик закрывает мир целиком -- рисовать его незачем, а
    // видео, которое разбирает процессор, от этого не успевало за кадрами.
    if (!g_pGameLevel || bMenu || g_fullscreen_video > 0)
    {
        Target->u_setrt(RCache, Device.dwWidth, Device.dwHeight, Target->get_base_rt(), 0, 0, Target->get_base_zb());
        return;
    }

    if (m_bFirstFrameAfterReset)
    {
        m_bFirstFrameAfterReset = false;
        return;
    }

    //.	VERIFY					(g_pGameLevel && g_pGameLevel->pHUD);
    auto& dsgraph = get_imm_context();

    //******* Z-prefill calc - DEFERRER RENDERER
    if (ps_r2_ls_flags.test(R2FLAG_ZFILL))
    {
        PIX_EVENT(DEFER_Z_FILL);
        BasicStats.Culling.Begin();
        float z_distance = ps_r2_zfill;
        Fmatrix m_zfill, m_project;
        m_project.build_projection(deg2rad(Device.fFOV /* *Device.fASPECT*/), Device.fASPECT, VIEWPORT_NEAR,
            z_distance * g_pGamePersistent->Environment().CurrentEnv.far_plane);
        m_zfill.mul(m_project, Device.mView);

        if (last_sector_id != IRender_Sector::INVALID_SECTOR_ID)
        {
            dsgraph.o.phase = PHASE_SMAP;
            dsgraph.r_pmask(true, false); // enable priority "0"
            dsgraph.set_Recorder(nullptr);
            dsgraph.o.use_hom = true;
            dsgraph.o.is_main_pass = true;
            dsgraph.o.sector_id = last_sector_id;
            dsgraph.o.portal_traverse_flags = CPortalTraverser::VQ_HOM | CPortalTraverser::VQ_SSA | CPortalTraverser::VQ_FADE;
            dsgraph.o.spatial_traverse_flags = ISpatial_DB::O_ORDERED;
            dsgraph.o.spatial_types = STYPE_RENDERABLE | STYPE_LIGHTSOURCE;
            dsgraph.o.view_pos = Device.vCameraPosition;
            dsgraph.o.xform = m_zfill;
            dsgraph.o.view_frustum = ViewBase;
            dsgraph.o.query_box_side = VIEWPORT_NEAR + EPS_L;
            dsgraph.o.precise_portals = true;

            dsgraph.build_subspace();
        }
        BasicStats.Culling.End();
    }

    //*******
    // Sync point
    {
    PHASE_COST("ожидание видеочипа");
    BasicStats.WaitS.Begin();
    {
        q_sync_point.Wait(ps_r2_wait_sleep, ps_r2_wait_timeout);
    }
    BasicStats.WaitS.End();
    q_sync_point.End();
    }

    {
        // Обход сцены идёт задачей с Calculate; здесь рендер её ждёт.
        PHASE_COST("ожидание обхода сцены");
        r_main.sync();
        particles_mt_window(false); // обход основного вида закончен: дождаться частиц до отрисовки
    }

    if (ps_r2_ls_flags.test(R2FLAG_ZFILL))
    {
        // flush
        Target->phase_scene_prepare();
        dsgraph.cmd_list.set_ColorWriteEnable(FALSE);
        dsgraph.render_graph(0);
        dsgraph.cmd_list.set_ColorWriteEnable();
    }
    else
    {
        Target->phase_scene_prepare();
    }

#if defined(USE_VK)
    if (!o.oldshadowcascades)
        r_sun.record_start();
#endif

    BOOL split_the_scene_to_minimize_wait = FALSE;
    if (ps_r2_ls_flags.test(R2FLAG_EXP_SPLIT_SCENE))
        split_the_scene_to_minimize_wait = TRUE;

    //******* Main render :: PART-0	-- first
// Wireframe debug rendering is unavailable on Android: OpenGL ES has no
// glPolygonMode and no line fill mode. The rsWireframe flag simply has no
// effect there.
#if defined(USE_OGL) && !defined(USE_VK) && !defined(XR_PLATFORM_ANDROID)
    if (psDeviceFlags.test(rsWireframe))
        glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
#endif
    if (!split_the_scene_to_minimize_wait)
    {
        PIX_EVENT(DEFER_PART0_NO_SPLIT);
        PHASE_COST("G-буфер");
        // level, DO NOT SPLIT
        Target->phase_scene_begin();
        dsgraph.render_hud();
        dsgraph.render_graph(0);
        dsgraph.render_lods(true, true);
        if (Details)
            Details->Render(dsgraph.cmd_list);
        Target->phase_scene_end();
    }
    else
    {
        PIX_EVENT(DEFER_PART0_SPLIT);
        PHASE_COST("G-буфер, ч.1");
        // level, SPLIT
        Target->phase_scene_begin();
        dsgraph.render_graph(0);
        Target->disable_aniso();
    }
#if defined(USE_OGL) && !defined(USE_VK) && !defined(XR_PLATFORM_ANDROID)
    if (psDeviceFlags.test(rsWireframe))
        glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif

    //******* Occlusion testing of volume-limited light-sources
    {
        PHASE_COST("проверка видимости");
        Target->phase_occq();
    }
    LP_normal.clear();
    LP_pending.clear();
    if (o.msaa)
    {
#if defined(USE_DX11)
        dsgraph.cmd_list.set_ZB(Target->rt_MSAADepth->pZRT[dsgraph.cmd_list.context_id]);
#elif defined(USE_OGL)
        dsgraph.cmd_list.set_ZB(Target->rt_MSAADepth->pZRT);
#endif
    }
    {
        PIX_EVENT(DEFER_TEST_LIGHT_VIS);
        light_Package& LP = Lights.package;
        lights_cull(LP);

        // stats
        Stats.l_shadowed = LP.v_shadowed.size();
        Stats.l_unshadowed = LP.v_point.size() + LP.v_spot.size();
        Stats.l_total = Stats.l_shadowed + Stats.l_unshadowed;

#if defined(USE_VK)
        constexpr bool wait_vis = false; // ответов этого кадра не ждём -- всё рисуется одним пакетом
#else
        constexpr bool wait_vis = true;
#endif
        // perform tests
        size_t count = 0;
        count = _max(count, LP.v_point.size());
        count = _max(count, LP.v_spot.size());
        count = _max(count, LP.v_shadowed.size());
        for (size_t it = 0; it < count; it++)
        {
            if (it < LP.v_point.size())
            {
                light* L = LP.v_point[it];
                L->vis_prepare(dsgraph.cmd_list);
                if (wait_vis && L->vis.pending)
                    LP_pending.v_point.push_back(L);
                else
                    LP_normal.v_point.push_back(L);
            }
            if (it < LP.v_spot.size())
            {
                light* L = LP.v_spot[it];
                L->vis_prepare(dsgraph.cmd_list);
                if (wait_vis && L->vis.pending)
                    LP_pending.v_spot.push_back(L);
                else
                    LP_normal.v_spot.push_back(L);
            }
            if (it < LP.v_shadowed.size())
            {
                light* L = LP.v_shadowed[it];
                L->vis_prepare(dsgraph.cmd_list);
                if (wait_vis && L->vis.pending)
                    LP_pending.v_shadowed.push_back(L);
                else
                    LP_normal.v_shadowed.push_back(L);
            }
        }
    }
    LP_normal.sort();
    LP_pending.sort();

    //******* Main render :: PART-1 (second)
    if (split_the_scene_to_minimize_wait)
    {
        PIX_EVENT(DEFER_PART1_SPLIT);
        PHASE_COST("G-буфер, ч.2");
        // skybox can be drawn here
        if (false)
        {
            Target->u_setrt(dsgraph.cmd_list, Target->rt_Generic_0_r, Target->rt_Generic_1_r, nullptr, Target->rt_MSAADepth);
            dsgraph.cmd_list.set_CullMode(CULL_NONE);
            dsgraph.cmd_list.set_Stencil(FALSE);

            // draw skybox
            dsgraph.cmd_list.set_ColorWriteEnable();
            dsgraph.cmd_list.set_Z(false);
            g_pGamePersistent->Environment().RenderSky();
            dsgraph.cmd_list.set_Z(true);
        }

        // level
        Target->phase_scene_begin();
        dsgraph.render_hud();
        dsgraph.render_lods(true, true);
        if (Details)
            Details->Render(dsgraph.cmd_list);
        Target->phase_scene_end();
    }

    if (g_pGameLevel->pHUD && g_pGameLevel->pHUD->RenderActiveItemUIQuery())
    {
        Target->phase_wallmarks();
        dsgraph.render_hud_ui();
    }

    // Wall marks
    if (Wallmarks)
    {
        PIX_EVENT(DEFER_WALLMARKS);
        PHASE_COST("следы на стенах");
        Target->phase_wallmarks();
        g_r = 0;
        Wallmarks->Render(); // wallmarks has priority as normal geometry
    }

    // Update incremental shadowmap-visibility solver
    {
        PIX_EVENT(DEFER_FLUSH_OCCLUSION);
        u32 it = 0;
        for (it = 0; it < Lights_LastFrame.size(); it++)
        {
            if (0 == Lights_LastFrame[it])
                continue;
            try
            {
                for (int id = 0; id < R__NUM_CONTEXTS; ++id)
                    Lights_LastFrame[it]->svis[id].flushoccq();
            }
            catch (...)
            {
                Msg("! Failed to flush-OCCq on light [%d] %X", it, *(u32*)(&Lights_LastFrame[it]));
            }
        }
        Lights_LastFrame.clear();
    }

    // full screen pass to mark msaa-edge pixels in highest stencil bit
    if (o.msaa)
    {
        PIX_EVENT(MARK_MSAA_EDGES);
        Target->mark_msaa_edges();
    }

    r_rain.sync();

#if defined(USE_VK)
    // До lights_start: он начинает разбирать список.
    Target->lamps_frame_begin();
    // В тумане засвеченная точка прежде обрезалась до смешивания с небом, а при сложении в кадре -- после: она выходит ярче.
    // До 35 % тумана это не больше 25 из 255 у почти белых точек (в среднем 4), обычные точки не меняются вовсе. Кадр, где
    // лампа достаёт дальше, считается через буфер света.
    float lamp_far = 0.f;
    if (Target->lamps_in_frame)
    {
        const auto& env = g_pGamePersistent->Environment().CurrentEnv;
        const float clear = env.fog_near + 0.35f * std::max(env.fog_far - env.fog_near, 0.f);
        const auto reaches_fog = [&](const xr_vector<light*>& lights)
        {
            for (const light* L : lights)
                lamp_far = std::max(lamp_far, Device.vCameraPosition.distance_to(L->position) + L->range);
        };
        for (const light_Package* LP : { &LP_normal, &LP_pending })
        {
            reaches_fog(LP->v_point);
            reaches_fog(LP->v_spot);
            reaches_fog(LP->v_shadowed);
        }
        if (lamp_far > clear)
            Target->lamps_in_frame = false;
    }
#endif
    lights_start(LP_normal);

    // Directional light - fucking sun
    {
        PIX_EVENT(DEFER_SUN);
        PHASE_COST("солнце и его тени");
        Stats.l_visible++;
        if (!RImplementation.o.oldshadowcascades)
            r_sun.sync();
        else
            r_sun_old.sync();
        Target->accum_direct_blend(dsgraph.cmd_list);
    }

    const auto self_illum = [&]
    {
        PIX_EVENT(DEFER_SELF_ILLUM);
        PHASE_COST("самосвечение");
        Target->phase_accumulator(dsgraph.cmd_list);
        // Render emissive geometry, stencil - write 0x0 at pixel pos
        dsgraph.cmd_list.set_xform_project(Device.mProject);
        dsgraph.cmd_list.set_xform_view(Device.mView);
        // Stencil - write 0x1 at pixel pos -
        if (!o.msaa)
        {
            dsgraph.cmd_list.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0xff,
                D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
        }
        else
        {
            dsgraph.cmd_list.set_Stencil(TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f,
                D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);
        }
        dsgraph.cmd_list.set_CullMode(CULL_CCW);
        dsgraph.cmd_list.set_ColorWriteEnable();
        dsgraph.render_emissive();
    };
#if defined(USE_VK)
    // Карты теней ламп -- до самосвечения: накопитель света не выгружается и не загружается лишний раз.
    const bool lamps_onepass = ps_r2_lamp_onepass != 0;
#else
    constexpr bool lamps_onepass = false;
#endif
    if (!lamps_onepass)
        self_illum();

    // Lighting, non dependant on OCCQ
    {
        PIX_EVENT(DEFER_LIGHT_NO_OCCQ);
        PHASE_COST("источники света");
#if defined(USE_VK)
        if (Target->lamps_in_frame)
            render_lights(LP_normal, [&]
            {
                Target->phase_combine_light();
                self_illum();
            });
        else
#endif
        if (lamps_onepass)
            render_lights(LP_normal, self_illum);
        else
            render_lights(LP_normal);
    }

    // Lighting, dependant on OCCQ
    {
        PIX_EVENT(DEFER_LIGHT_OCCQ);
        PHASE_COST("свет по видимости");
        render_lights(LP_pending);
    }

    // Postprocess
    {
        PIX_EVENT(DEFER_LIGHT_COMBINE);
        PHASE_COST("сведение и постобработка");
#if defined(USE_VK)
        if (Target->lamps_in_frame)
            Target->phase_combine_frame();
        else
#endif
        Target->phase_combine();
    }

    VERIFY(dsgraph.mapDistort.empty());
}

void CRender::render_forward()
{
    ZoneScoped;
    PHASE_COST("прямой проход");
    auto& dsgraph = get_imm_context();

    //******* Main render - second order geometry (the one, that doesn't support deffering)
    //.todo: should be done inside "combine" with estimation of of luminance, tone-mapping, etc.
    {
        //	Igor: we don't want to render old lods on next frame.
        dsgraph.mapLOD.clear();
        dsgraph.render_graph(1); // normal level, secondary priority
        dsgraph.PortalTraverser.fade_render(); // faded-portals
        dsgraph.render_sorted(); // strict-sorted geoms
#if defined(USE_VK)
        Target->bake.draw_depth(); // собранные слои пыли
#endif
        g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts
    }
}

// Перед началом рендера мира --#SM+#--
void CRender::BeforeWorldRender() {}

// После рендера мира и пост-эффектов --#SM+#--
void CRender::AfterWorldRender() {}
} // namespace xray::render::RENDER_NAMESPACE
