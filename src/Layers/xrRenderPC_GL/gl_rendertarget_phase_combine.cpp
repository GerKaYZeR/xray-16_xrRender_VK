#include "stdafx.h"
#if defined(USE_VK)
#include "Layers/xrRenderVK/vkBackend.h"
#include "Layers/xrRender/ParticleBounds.h"
#endif
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "Layers/xrRender/dxEnvironmentRender.h"

#define STENCIL_CULL 0

namespace xray::render::RENDER_NAMESPACE
{
float hclip(float v, float dim) { return 2.f * v / dim - 1.f; }

#include "Layers/xrRender/PhaseTimer_Android.h"

void CRenderTarget::phase_combine()
{
    phase_combine_light();
    phase_combine_frame();
}

#if defined(USE_VK)
namespace
{
// Прямоугольник, который задевают искажения кадра (строки цели, отсчёт снизу). false -- посчитать нельзя, нужен весь экран.
bool distort_rect(R_dsgraph_structure& dsgraph, int W, int H, Irect& rect)
{
    PS::screen_bounds b;
    auto& map = dsgraph.mapDistort;
    for (auto* it = map.begin(); it != map.end(); ++it)
    {
        const auto& item = it->second;
        dxRender_Visual* visual = item.pVisual;
        if (visual->Type == MT_PARTICLE_EFFECT)
        {
            if (!static_cast<PS::CParticleEffect*>(visual)->ForEachBounds(
                    [&](const Fvector& c, const Fvector& t, const Fvector& r) { b.quad(c, t, r); },
                    [&](const Fvector& c, float r) { b.sphere(c, r); },
                    [](u32 color) { return PS::CParticleEffect::Faint(PS::CPEDef::faintColor, color); }))
                return false;
            continue;
        }
        const bool skinned = visual->Type == MT_SKELETON_GEOMDEF_ST || visual->Type == MT_SKELETON_GEOMDEF_PM;
        if (skinned)
        {
            // Габарит детали -- в исходной позе; берём габарит всей модели.
            IRenderVisual* root = item.pObject ? item.pObject->GetRenderData().visual : nullptr;
            if (!root)
                return false;
            visual = static_cast<dxRender_Visual*>(root);
        }
        Fvector center;
        item.Matrix.transform_tiny(center, visual->vis.sphere.P);
        const float scale = std::max({ item.Matrix.i.magnitude(), item.Matrix.j.magnitude(), item.Matrix.k.magnitude() });
        b.sphere(center, visual->vis.sphere.R * scale * (skinned ? 1.3f : 1.f));
    }
    rect.set(0, 0, 0, 0);
    if (b.area() <= 0.f)
        return true;
    rect.set(std::max(iFloor((std::max(b.x0, -1.f) * .5f + .5f) * W) - 4, 0),
        std::max(iFloor((std::max(b.y0, -1.f) * .5f + .5f) * H) - 4, 0),
        std::min(iCeil((std::min(b.x1, 1.f) * .5f + .5f) * W) + 4, W),
        std::min(iCeil((std::min(b.y1, 1.f) * .5f + .5f) * H) + 4, H));
    return true;
}
} // namespace

// Лампы можно прибавить прямо к кадру (lamp_frame.h), если combine_1 линеен по их свету: формула SoC, тонмаппинг выключен.
void CRenderTarget::lamps_frame_begin()
{
    const auto& o = RImplementation.o;
    lamps_in_frame = ps_r2_lamp_frame && ps_r2_lamp_onepass && ps_r2_lamp_fast && o.sun_in_combine && o.gbuffer_opt &&
        o.fp16_blend && !o.msaa && ShadowOfChernobylMode && !ps_r2_ls_flags.test(R2FLAG_TONEMAP) &&
        !ps_r2_ls_flags.test(R2FLAG_GI) && !(g_pGamePersistent && g_pGamePersistent->OnRenderPPUI_query());
    lamps_dust = lamps_ready = false;
    if (lamps_in_frame)
        reset_light_marker(RCache);
}
#endif

// Первая половина: небо и свет мира. Между ней и второй лампы прибавляются к тому же кадру (lamps_in_frame).
void CRenderTarget::phase_combine_light()
{
    PIX_EVENT(phase_combine);

    //	TODO: DX11: Remove half pixel offset
    bool& _menu_pp = combine_state.menu_pp;
    _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;

    u32 Offset = 0;

#if defined(USE_VK)
    if (!_menu_pp)
    {
        PHASE_COST("  слои пыли");
        // своя малая цель -- до прохода сведения
        bake.prepare(scene_width, scene_height,
            !RImplementation.o.msaa && RImplementation.o.sun_in_combine && ps_vk_sky_skip && s_combine->E[5]);
    }
#endif

    //*** exposure-pipeline
    const u32 gpu_id = combine_state.gpu_id = Device.dwFrame % HW.Caps.iGPUNum;
    {
        t_LUM_src->surface_set(GL_TEXTURE_2D, rt_LUM_pool[gpu_id * 2 + 0]->pRT);
        t_LUM_dest->surface_set(GL_TEXTURE_2D, rt_LUM_pool[gpu_id * 2 + 1]->pRT);
    }

    if (RImplementation.o.ssao_hdao)
    {
        //phase_downsamp();
        //phase_ssao();
    }
    else
    {
        PHASE_COST("  подготовка SSAO");
        if (RImplementation.o.ssao_opt_data)
        {
            phase_downsamp();
            // phase_ssao();
        }
        else if (RImplementation.o.ssao_blur_on)
        {
            phase_ssao();
        }
    }

    // low/hi RTs
    {
        PHASE_COST("  очистка целей");
        // Clear to zero
#if defined(USE_VK)
        // Одной очисткой, уже на тех целях, куда пойдут небо и свет. В Vulkan
        // очистка набора целей становится началом его прохода: обе цели
        // начинаются с нуля в плиточной памяти, а не читаются из памяти. Две
        // очистки порознь, до u_setrt, уходили отдельными проходами «очистить
        // и записать», и проход неба всё равно читал цели заново.
        u_setrt(RCache, rt_Generic_0_r, rt_Generic_1_r, nullptr, rt_MSAADepth);
        RCache.ClearRT(rt_Generic_0_r, {}); // чистит все цели набора
#else
        RCache.ClearRT(rt_Generic_0_r, {});
        RCache.ClearRT(rt_Generic_1_r, {});
        u_setrt(RCache, rt_Generic_0_r, rt_Generic_1_r, nullptr, rt_MSAADepth);
#endif
    }
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    //bool split_the_scene_to_minimize_wait = ps_r2_ls_flags.test(R2FLAG_EXP_SPLIT_SCENE);

    // draw skybox
    if (1)
    {
        PHASE_COST("  небо и облака");
        //	Moved to shader!
        // RCache.set_ColorWriteEnable					();
        //	Moved to shader!
        // RCache.set_Z(FALSE);
#if defined(USE_VK)
        // Свет в кадр (combine_1) кладёт мир поверх неба с прозрачностью skyblend = туман^2, а ближе начала тумана она ровно
        // ноль: небо и облака там не видны. Они рисуются на глубине начала тумана и проходят только там, где мир дальше.
        if (g_vk_sky_far && !_menu_pp)
        {
            const float fogNear = g_pGamePersistent->Environment().CurrentEnv.fog_near;
            const float fogFar = g_pGamePersistent->Environment().CurrentEnv.fog_far;
            const Fmatrix& P = Device.mProject;
            // Туман считается по расстоянию до точки, глубина -- вдоль взгляда: в углу экрана она меньше всего. Метр запаса -- на
            // сдвиг точки по рельефу (def_virtualh).
            const float corner = 1.f / _sqrt(1.f + 1.f / (P._11 * P._11) + 1.f / (P._22 * P._22));
            const float z = (fogNear - 1.f) * corner;
            if (fogFar > fogNear && z > 1.f)
                vk_backend_flat_depth(std::clamp(((P._33 * z + P._43) / z + 1.f) * 0.5f - 1e-6f, 0.f, 1.f));
        }
#endif
        g_pGamePersistent->Environment().RenderSky();

        //	Igor: Render clouds before compine without Z-test
        //	to avoid siluets. HOwever, it's a bit slower process.
        g_pGamePersistent->Environment().RenderClouds();
#if defined(USE_VK)
        vk_backend_flat_depth(-1.f);
#endif

        //	Moved to shader!
        // RCache.set_Z(TRUE);
    }

    // if (RImplementation.o.bug)	{
    RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00); // stencil should be >= 1
    if (RImplementation.o.nvstencil)
    {
        u_stencil_optimize(RCache, CRenderTarget::SO_Combine);
        RCache.set_ColorWriteEnable();
    }
    //}

    // calc m-blur matrices
    Fmatrix& m_previous = combine_state.previous;
    Fmatrix& m_current = combine_state.current;
    Fvector2& m_blur_scale = combine_state.blur_scale;
    {
        static Fmatrix m_saved_viewproj;

        // (new-camera) -> (world) -> (old_viewproj)
        m_previous.mul(m_saved_viewproj, Device.mInvView);
        m_current.set(Device.mProject);
        m_saved_viewproj.set(Device.mFullTransform);
        float scale = ps_r2_mblur / 2.f;
        m_blur_scale.set(scale, -scale).div(12.f);
    }

    // Draw full-screen quad textured with our scene image
    if (!_menu_pp)
    {
        PIX_EVENT(combine_1);
        PHASE_COST("  свет в кадр");
        // Compute params
        const auto& envdesc = g_pGamePersistent->Environment().CurrentEnv;
        const float minamb = 0.001f;
        Fvector4 ambclr =
        {
            std::max(envdesc.ambient.x * 2.f, minamb),
            std::max(envdesc.ambient.y * 2.f, minamb),
            std::max(envdesc.ambient.z * 2.f, minamb),
            0
        };
        ambclr.mul(ps_r2_sun_lumscale_amb);

        Fvector4 envclr = envdesc.env_color;
        envclr.x *= 2 * ps_r2_sun_lumscale_hemi;
        envclr.y *= 2 * ps_r2_sun_lumscale_hemi;
        envclr.z *= 2 * ps_r2_sun_lumscale_hemi;

        Fvector4 fogclr = {envdesc.fog_color.x, envdesc.fog_color.y, envdesc.fog_color.z, 0};
        Fvector4 sunclr, sundir;

        float fSSAONoise = 2.0f;
        fSSAONoise *= tan(deg2rad(67.5f / 2.0f));
        fSSAONoise /= tan(deg2rad(Device.fFOV / 2.0f));

        float fSSAOKernelSize = 150.0f;
        fSSAOKernelSize *= tan(deg2rad(67.5f / 2.0f));
        fSSAOKernelSize /= tan(deg2rad(Device.fFOV / 2.0f));

        // sun-params
        {
            light* fuckingsun = (light*)RImplementation.Lights.sun._get();
            Fvector L_dir, L_clr;
            float L_spec;
            L_clr.set(fuckingsun->color.r, fuckingsun->color.g, fuckingsun->color.b);
            L_spec = u_diffuse2s(L_clr);
            Device.mView.transform_dir(L_dir, fuckingsun->direction);
            L_dir.normalize();

            sunclr.set(L_clr.x, L_clr.y, L_clr.z, L_spec);
            sundir.set(L_dir.x, L_dir.y, L_dir.z, 0);
        }

        /*
        // Fill VB
        //float	_w					= float(get_width(cmd_list));
        //float	_h					= float(get_height(cmd_list));
        //p0.set						(.5f/_w, .5f/_h);
        //p1.set						((_w+.5f)/_w, (_h+.5f)/_h );
        //p0.set						(.5f/_w, .5f/_h);
        //p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

        // Fill vertex buffer
        Fvector4* pv				= (Fvector4*)	RImplementation.Vertex.Lock	(4,g_combine_VP->vb_stride,Offset);
        //pv->set						(hclip(EPS,		_w),	hclip(_h+EPS,	_h),	p0.x, p1.y);	pv++;
        //pv->set						(hclip(EPS,		_w),	hclip(EPS,		_h),	p0.x, p0.y);	pv++;
        //pv->set						(hclip(_w+EPS,	_w),	hclip(_h+EPS,	_h),	p1.x, p1.y);	pv++;
        //pv->set						(hclip(_w+EPS,	_w),	hclip(EPS,		_h),	p1.x, p0.y);	pv++;
        pv->set						(-1,	1,	0, 1);	pv++;
        pv->set						(-1,	-1,	0, 0);	pv++;
        pv->set						(1,		1,	1, 1);	pv++;
        pv->set						(1,		-1,	1, 0);	pv++;
        RImplementation.Vertex.Unlock		(4,g_combine_VP->vb_stride);
        */

        // Fill VB
        float scale_X = float(get_width(RCache)) / float(TEX_jitter);
        float scale_Y = float(get_height(RCache)) / float(TEX_jitter);

        // Fill vertex buffer
        FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(-1, 1, 0, 1, 0, 0, scale_Y);
        pv++;
        pv->set(-1, -1, 0, 0, 0, 0, 0);
        pv++;
        pv->set(1, 1, 1, 1, 0, scale_X, scale_Y);
        pv++;
        pv->set(1, -1, 1, 0, 0, scale_X, 0);
        pv++;
        RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

        // Draw
#if defined(USE_VK)
        // Слои пыли -- здесь же; небо, которого combine_1 не касается, докладывает draw_depth.
        const bool dust = bake.fold_ready();
#else
        constexpr bool dust = false;
#endif
        if (!RImplementation.o.msaa)
            RCache.set_Element(s_combine->E[dust ? 5 : 0]);
        else
            RCache.set_Element(s_combine_msaa[0]->E[0]);
        RCache.set_Geometry(g_combine);

#if defined(USE_VK)
        if (dust)
            bake.fold();
        // Буфера света в этом кадре нет: читать нечего.
        vk_backend_lamp_frame(dwAccumulatorClearMark != Device.dwFrame ? 512u : 0u);
#endif
        RCache.set_c("m_v2w", Device.mInvView);
        RCache.set_c("L_ambient", ambclr);

        RCache.set_c("Ldynamic_color", sunclr);
        RCache.set_c("Ldynamic_dir", sundir);

        if (RImplementation.o.sun_in_combine)
        {
            // Солнце этого кадра -- здесь, если каскады не рисовали свой свет.
            const auto& sc = sun_combine;
            const bool on = sc.frame == Device.dwFrame;
            RCache.set_c("sun_combine_params", on ? 1.f : 0.f, sc.mask_scale, 0.f, 0.f);
            RCache.set_c("m_sun_shadow0", sc.shadow[0]);
            RCache.set_c("m_sun_shadow1", sc.shadow[1]);
            RCache.set_c("m_sun_shadow2", sc.shadow[2]);
            RCache.set_c("sun_combine_z", sc.box_z);
            RCache.set_c("view_shadow_proj", sc.view_proj);
        }

        RCache.set_c("env_color", envclr);
        RCache.set_c("fog_color", fogclr);

        RCache.set_c("ssao_noise_tile_factor", fSSAONoise);
        RCache.set_c("ssao_kernel_size", fSSAOKernelSize);

        if (!RImplementation.o.msaa)
        {
#if defined(XR_PLATFORM_ANDROID)
            // Небо (4.10): пиксели без геометрии (трафарет 0) считать незачем -- их альфа-смешение
            // (skyblend = 1) оставляет цель такой, какой её оставил проход неба. Без потерь по картинке.
            if (ps_vk_sky_skip)
                RCache.set_Stencil(TRUE, D3DCMP_NOTEQUAL, 0x00, 0xff, 0);
#endif
            RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
#if defined(XR_PLATFORM_ANDROID)
            if (ps_vk_sky_skip)
                RCache.set_Stencil(FALSE, D3DCMP_EQUAL, 0x01, 0xff, 0);
#endif
        }
        else
        {
            // Как в R4: пиксели без края (трафарет 0x01) -- обычным combine_1,
            // края (0x81, mark_msaa_edges) -- по сэмплам. Без первого прохода
            // combine_1 при MSAA не рисовал почти ничего.
            RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x01, 0x81, 0);
            RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
            if (RImplementation.o.msaa_opt)
            {
                RCache.set_Element(s_combine_msaa[0]->E[0]);
                RCache.set_Stencil(TRUE, D3DCMP_EQUAL, 0x81, 0x81, 0);
                RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
            }
            else
            {
                VERIFY(!"Only optimized MSAA is supported in OpenGL");
            }
            RCache.set_Stencil(FALSE, D3DCMP_EQUAL, 0x01, 0xff, 0);
        }
#if defined(USE_VK)
        lamps_dust = lamps_in_frame && dust;
        lamps_ready = lamps_in_frame;
        vk_backend_lamp_frame(lamps_in_frame ? 2048u | (lamps_dust ? 4096u : 0u) : 0u);
#endif
    }
}

void CRenderTarget::phase_combine_frame()
{
    const bool _menu_pp = combine_state.menu_pp;
    const u32 gpu_id = combine_state.gpu_id;
    const Fmatrix& m_previous = combine_state.previous;
    const Fmatrix& m_current = combine_state.current;
    const Fvector2& m_blur_scale = combine_state.blur_scale;
    u32 Offset = 0;
    Fvector2 p0, p1;
#if defined(USE_VK)
    vk_backend_lamp_frame(0);
    lamps_in_frame = lamps_ready = false;
#endif

    // Forward rendering
    {
        PIX_EVENT(Forward_rendering);
        u_setrt(RCache, rt_Generic_0_r, nullptr, nullptr, rt_MSAADepth); // LDR RT
        RCache.set_CullMode(CULL_CCW);
        RCache.set_Stencil(FALSE);
        RCache.set_ColorWriteEnable();
        //	TODO: DX11: CHeck this!
        // g_pGamePersistent->Environment().RenderClouds	();
        RImplementation.render_forward();
        if (g_pGamePersistent)
            g_pGamePersistent->OnRenderPPUI_main(); // PP-UI
    }

    //	Igor: for volumetric lights
    //	combine light volume here
    // Скобки обязательны: PHASE_COST -- объявление, и без них условие
    // относилось только к нему, а сведение объёмного света шло каждый кадр --
    // лишний полноэкранный проход (1,4 мс на 2560x1600), к тому же
    // подмешивавший неочищенную цель.
    if (m_bHasActiveVolumetric)
    {
        PHASE_COST("  объёмный свет");
        phase_combine_volumetric();
    }

    // Perform blooming filter and distortion if needed
    RCache.set_Stencil(FALSE);

    if (RImplementation.o.msaa)
    {
        // we need to resolve rt_Generic_1_r into rt_Generic_1
        rt_Generic_0_r->resolve_into(*rt_Generic_0);
        rt_Generic_1_r->resolve_into(*rt_Generic_1);
    }

    // for msaa we need a resolved color buffer - Holger
    {
        PHASE_COST("  засветка");
#if defined(USE_VK)
        // К59 [≈]: размытая засветка меняется медленно, пересчёт через кадр. Первый кадр, меню и новая цель -- всегда.
        static u32 bloomFrame = 0, bloomTarget = 0;
        if (!ps_r2_bloom_half || _menu_pp || Device.dwPrecacheFrame || bloomTarget != rt_Bloom_1->pRT || Device.dwFrame - bloomFrame != 1)
        {
            phase_bloom();
            bloomFrame = Device.dwFrame;
            bloomTarget = rt_Bloom_1->pRT;
        }
#else
        phase_bloom();
#endif
    } // HDR RT invalidated here

    // RImplementation.rmNormal();
    // u_setrt(rt_Generic_1,0,0,get_base_zb());

    // Distortion filter
    auto& dsgraph = RImplementation.get_imm_context();
    BOOL bDistort = RImplementation.o.distortion_enabled; // This can be modified
    Irect distortRect{ 0, 0, 0, 0 }; // искажения только в этом участке экрана (отсчёт сверху)
    {
        PHASE_COST("  искажение");
        if ((0 == dsgraph.mapDistort.size()) && !_menu_pp)
            bDistort = FALSE;
#if defined(USE_VK)
        // Жар костра занимает малую часть экрана: карта искажений рисуется и читается только там, где он есть.
        const int W = int(get_width(RCache)), H = int(get_height(RCache));
        Irect rect;
        const bool part = bDistort && ps_r2_distort_local && !_menu_pp && !RImplementation.o.msaa &&
            !ps_r2_ls_flags.test(R2FLAG_AA) && distort_rect(dsgraph, W, H, rect);
        if (part)
        {
            if (rect.x2 <= rect.x1 || rect.y2 <= rect.y1)
            {
                bDistort = FALSE;
                dsgraph.mapDistort.clear();
            }
            else
            {
                const int screenH = int(Device.dwHeight); // set_Scissor считает от высоты экрана
                distortRect.set(rect.x1, screenH - rect.y2, rect.x2, screenH - rect.y1);
                vk_backend_set_color_area(rt_Generic_1_r->pRT, rect.x1, rect.y1, rect.x2 - rect.x1, rect.y2 - rect.y1);
            }
        }
#endif
        if (bDistort)
        {
            PIX_EVENT(render_distort_objects);
            u_setrt(RCache, rt_Generic_1_r, nullptr, nullptr, rt_MSAADepth); // Now RT is a distortion mask
            RCache.ClearRT(rt_Generic_1_r, color_rgba(127, 127, 0, 127));
            RCache.set_CullMode(CULL_CCW);
            RCache.set_Stencil(FALSE);
            RCache.set_ColorWriteEnable();
            dsgraph.render_distort();
        }
#if defined(USE_VK)
        if (part)
            vk_backend_set_color_area(0, 0, 0, 0, 0);
#endif
    }

    RCache.set_Stencil(FALSE);

    // PP enabled ?
    //	Render to RT texture to be able to copy RT even in windowed mode.
    BOOL PP_Complex = u_need_PP();
    if (_menu_pp)
        PP_Complex = FALSE;

    // Мир рисуется мельче экрана -- значит, сводится в свою цель, а на экран
    // её растянет блит в конце.
    //
    // The post-process would have been the natural place to do the stretching
    // -- it draws the frame onto the base target anyway -- but it has never run
    // on this port, and when switched on it eats the picture: the film grain
    // comes out at one tile per screen and multiplies the frame by it. The blit
    // below does the one thing that is actually needed.
    const bool scene_scaled =
        scene_width != Device.dwWidth || scene_height != Device.dwHeight;

    // HOLGER - HACK
#if !defined(XR_PLATFORM_ANDROID)
    // Кадр мельче экрана без эффектов идёт мимо: его растягивает phase_upscale, и только так работает FSR 1.
    if (!scene_scaled || !ps_r_upscale)
        PP_Complex = TRUE;
#else
    // Раньше при масштабе рендера ниже 100% постобработка отключалась совсем -- а вместе с ней ПНВ, размытие, серость и
    // прочие эффекты камеры (S26 Ultra, 64%: «ПНВ включается, эффекта нет», 18.11). Теперь, когда эффект нужен,
    // сведение идёт в rt_Color, а постобработка рисует на экран полным квадом -- заодно и растягивая кадр.

    // В полный размер этот хак не нужен и стоит целого полноэкранного прохода.
    //
    // With it, the frame always goes through the long way round: the combine
    // writes into an intermediate target and phase_pp copies that onto the
    // base one, whether or not there is any post-effect to apply. Upstream
    // wants the intermediate so a screenshot can be taken in windowed mode;
    // this port has no windowed mode, and presents by blitting the base target
    // onto the panel. At four million pixels a full-screen pass is not
    // something to spend on nothing.
#endif

    // Combine everything + perform AA
    if (RImplementation.o.msaa)
    {
        if (PP_Complex)
#if defined(USE_VK)
            // Как в R4: после resolve цель одно-сэмпловая, и глубина ей нужна такая
            // же -- в Vulkan число сэмплов у вложений прохода обязано совпадать.
            u_setrt(RCache, rt_Generic, nullptr, nullptr, rt_Base_Depth); // LDR RT
#else
            u_setrt(RCache, rt_Generic, nullptr, nullptr, rt_MSAADepth); // LDR RT
#endif
        else
        {
#if defined(USE_VK)
            vk_backend_final_pass(); // сведение кадра и интерфейс -- прямо в экран
#endif
            u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        }
    }
    else
    {
        if (PP_Complex)
            u_setrt(RCache, rt_Color, nullptr, nullptr, rt_MSAADepth); // LDR RT
        else if (scene_scaled)
            u_setrt(RCache, rt_Scene_LDR, nullptr, nullptr, rt_MSAADepth); // LDR RT сцены
        else
        {
#if defined(USE_VK)
            vk_backend_final_pass(); // сведение кадра и интерфейс -- прямо в экран
#endif
            u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        }
#if defined(USE_VK)
        // combine_2 ниже -- полноэкранный, без смешивания и без проверок
        // глубины и трафарета: прежнее содержимое цели не доживает до кадра.
        // Очистка говорит проходу не читать его из памяти (~1 мс на 2560x1600).
        RCache.ClearRT(RCache.get_RT(0), {});
#endif
    }
    //. u_setrt				( Device.dwWidth,Device.dwHeight, get_base_rt(), NULL, NULL, get_base_zb());
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    if (1)
    {
        PIX_EVENT(combine_2);
        PHASE_COST("  тонмаппинг и резкость");

        struct v_aa
        {
            Fvector4 p;
            Fvector2 uv0;
            Fvector2 uv1;
            Fvector2 uv2;
            Fvector2 uv3;
            Fvector2 uv4;
            Fvector4 uv5;
            Fvector4 uv6;
        };

        float _w = float(Device.dwWidth);
        float _h = float(Device.dwHeight);
        float ddw = 1.f / _w;
        float ddh = 1.f / _h;
        p0.set(.5f / _w, .5f / _h);
        p1.set((_w + .5f) / _w, (_h + .5f) / _h);

        // Fill vertex buffer
        v_aa* pv = (v_aa*)RImplementation.Vertex.Lock(4, g_aa_AA->vb_stride, Offset);
        pv->p.set(EPS, EPS, EPS, 1.f);
        pv->uv0.set(p0.x, p0.y);
        pv->uv1.set(p0.x - ddw, p0.y - ddh);
        pv->uv2.set(p0.x + ddw, p0.y + ddh);
        pv->uv3.set(p0.x + ddw, p0.y - ddh);
        pv->uv4.set(p0.x - ddw, p0.y + ddh);
        pv->uv5.set(p0.x - ddw, p0.y, p0.y, p0.x + ddw);
        pv->uv6.set(p0.x, p0.y - ddh, p0.y + ddh, p0.x);
        pv++;
        pv->p.set(EPS, float(_h + EPS), EPS, 1.f);
        pv->uv0.set(p0.x, p1.y);
        pv->uv1.set(p0.x - ddw, p1.y - ddh);
        pv->uv2.set(p0.x + ddw, p1.y + ddh);
        pv->uv3.set(p0.x + ddw, p1.y - ddh);
        pv->uv4.set(p0.x - ddw, p1.y + ddh);
        pv->uv5.set(p0.x - ddw, p1.y, p1.y, p0.x + ddw);
        pv->uv6.set(p0.x, p1.y - ddh, p1.y + ddh, p0.x);
        pv++;
        pv->p.set(float(_w + EPS), EPS, EPS, 1.f);
        pv->uv0.set(p1.x, p0.y);
        pv->uv1.set(p1.x - ddw, p0.y - ddh);
        pv->uv2.set(p1.x + ddw, p0.y + ddh);
        pv->uv3.set(p1.x + ddw, p0.y - ddh);
        pv->uv4.set(p1.x - ddw, p0.y + ddh);
        pv->uv5.set(p1.x - ddw, p0.y, p0.y, p1.x + ddw);
        pv->uv6.set(p1.x, p0.y - ddh, p0.y + ddh, p1.x);
        pv++;
        pv->p.set(float(_w + EPS), float(_h + EPS), EPS, 1.f);
        pv->uv0.set(p1.x, p1.y);
        pv->uv1.set(p1.x - ddw, p1.y - ddh);
        pv->uv2.set(p1.x + ddw, p1.y + ddh);
        pv->uv3.set(p1.x + ddw, p1.y - ddh);
        pv->uv4.set(p1.x - ddw, p1.y + ddh);
        pv->uv5.set(p1.x - ddw, p1.y, p1.y, p1.x + ddw);
        pv->uv6.set(p1.x, p1.y - ddh, p1.y + ddh, p1.x);
        pv++;
        RImplementation.Vertex.Unlock(4, g_aa_AA->vb_stride);

        //	Set up variable
        Fvector2 vDofKernel;
        vDofKernel.set(0.5f / float(get_width(RCache)), 0.5f / float(get_height(RCache)));
        vDofKernel.mul(ps_r2_dof_kernel_size);

        // Draw COLOR
        const auto draw = [&](bool distort)
        {
            if (!RImplementation.o.msaa)
            {
                if (ps_r2_ls_flags.test(R2FLAG_AA))
                    RCache.set_Element(s_combine->E[distort ? 3 : 1]); // look at blender_combine.cpp
                else
                    RCache.set_Element(s_combine->E[distort ? 4 : 2]); // look at blender_combine.cpp
            }
            else
            {
                if (ps_r2_ls_flags.test(R2FLAG_AA))
                    RCache.set_Element_keep_constants(s_combine_msaa[0]->E[distort ? 3 : 1]); // look at blender_combine.cpp
                else
                    RCache.set_Element_keep_constants(s_combine_msaa[0]->E[distort ? 4 : 2]); // look at blender_combine.cpp
            }
            RCache.set_c("e_barrier", ps_r2_aa_barier.x, ps_r2_aa_barier.y, ps_r2_aa_barier.z, 0.f);
            RCache.set_c("e_weights", ps_r2_aa_weight.x, ps_r2_aa_weight.y, ps_r2_aa_weight.z, 0.f);
            RCache.set_c("e_kernel", ps_r2_aa_kernel, ps_r2_aa_kernel, ps_r2_aa_kernel, 0.f);
            RCache.set_c("m_current", m_current);
            RCache.set_c("m_previous", m_previous);
            RCache.set_c("m_blur", m_blur_scale.x, m_blur_scale.y, 0.f, 0.f);
            Fvector3 dof;
            g_pGamePersistent->GetCurrentDof(dof);
            RCache.set_c("dof_params", dof.x, dof.y, dof.z, ps_r2_dof_sky);
            //.		RCache.set_c				("dof_params",	ps_r2_dof.x, ps_r2_dof.y, ps_r2_dof.z, ps_r2_dof_sky);
            RCache.set_c("dof_kernel", vDofKernel.x, vDofKernel.y, ps_r2_dof_kernel_size, 0.f);

            RCache.set_Geometry(g_aa_AA);
            RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
        };
        // Без жара кадр сводит короткий шейдер; участок с жаром ложится сверху.
        const bool local = distortRect.x2 > distortRect.x1;
        draw(bDistort && !local);
        if (local)
        {
            RCache.set_Scissor(&distortRect);
            draw(true);
            RCache.set_Scissor(nullptr);
        }
    }
    RCache.set_Stencil(FALSE);

    //	if FP16-BLEND !not! supported - draw flares here, overwise they are already in the bloom target
    /* if (!RImplementation.o.fp16_blend)*/
    PIX_EVENT(LENS_FLARES);
    g_pGamePersistent->Environment().RenderFlares(); // lens-flares

    // Растяжка сцены на экран -- только если сводили в свою цель.
    if (scene_scaled && !PP_Complex)
    {
        PIX_EVENT(scene_upscale);
        PHASE_COST("  растяжка на экран");
        if (!phase_upscale(false))
        {
        u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        // Копией буфера в буфер, без шейдера и без квада.
        //
        // glBlitFramebuffer does the filtered stretch itself, which is the
        // whole job here; a shader pass would only add a program change and a
        // vertex buffer lock to the same work.
        RCache.ApplyFramebuffer();
        const GLuint dst = RCache.get_FB();

        u_setrt(RCache, rt_Scene_LDR, nullptr, nullptr, rt_MSAADepth);
        RCache.ApplyFramebuffer();
        const GLuint src = RCache.get_FB();

#if defined(USE_VK)
        // В Vulkan имя «кадрового буфера» -- это имя цели цвета (vkBackend.cpp),
        // и растяжка делается копированием изображения.
        vk_backend_blit(src, dst, scene_width, scene_height, Device.dwWidth, Device.dwHeight);
#else
        CHK_GL(glBindFramebuffer(GL_READ_FRAMEBUFFER, src));
        CHK_GL(glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst));
        CHK_GL(glBlitFramebuffer(0, 0, GLint(scene_width), GLint(scene_height),
            0, 0, GLint(Device.dwWidth), GLint(Device.dwHeight),
            GL_COLOR_BUFFER_BIT, GL_LINEAR));
#endif

        // Обратно к одной привязке, иначе движок будет считать целью не то.
        u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        RCache.ApplyFramebuffer();
#if !defined(USE_VK)
        CHK_GL(glBindFramebuffer(GL_FRAMEBUFFER, RCache.get_FB()));
#endif
        }
    }

    //	PP-if required
    if (PP_Complex)
    {
        PIX_EVENT(phase_pp);
        PHASE_COST("  постобработка");
        const bool upscaled = scene_scaled && phase_upscale(true);
        if (upscaled)
            std::swap(s_postprocess_msaa, s_postprocess_up);
        phase_pp();
        if (upscaled)
            std::swap(s_postprocess_msaa, s_postprocess_up);
    }

    //	Re-adapt luminance
    RCache.set_Stencil(FALSE);

    //*** exposure-pipeline-clear
    {
        std::swap(rt_LUM_pool[gpu_id * 2 + 0], rt_LUM_pool[gpu_id * 2 + 1]);
        t_LUM_src->surface_set(GL_TEXTURE_2D, 0);
        t_LUM_dest->surface_set(GL_TEXTURE_2D, 0);
    }

#ifdef DEBUG
    RCache.set_CullMode(CULL_CCW);
    static xr_vector<Fplane> saved_dbg_planes;
    if (bDebug)
        saved_dbg_planes = dbg_planes;
    else
        dbg_planes = saved_dbg_planes;
    if (1) for (u32 it=0; it<dbg_planes.size(); it++)
	{
		Fplane&		P	=	dbg_planes[it];
		Fvector		zero	;
		zero.mul	(P.n,P.d);

		Fvector             L_dir,L_up=P.n,L_right;
		L_dir.set           (0,0,1);                if (_abs(L_up.dotproduct(L_dir))>.99f)  L_dir.set(1,0,0);
		L_right.crossproduct(L_up,L_dir);           L_right.normalize       ();
		L_dir.crossproduct  (L_right,L_up);         L_dir.normalize         ();

		Fvector				p0,p1,p2,p3;
		float				sz	= 100.f;
		p0.mad				(zero,L_right,sz).mad	(L_dir,sz);
		p1.mad				(zero,L_right,sz).mad	(L_dir,-sz);
		p2.mad				(zero,L_right,-sz).mad	(L_dir,-sz);
		p3.mad				(zero,L_right,-sz).mad	(L_dir,+sz);
		RCache.dbg_DrawTRI	(Fidentity,p0,p1,p2,0xffffffff);
		RCache.dbg_DrawTRI	(Fidentity,p2,p3,p0,0xffffffff);
	}

	static	xr_vector<dbg_line_t>	saved_dbg_lines;
	if (bDebug)		saved_dbg_lines	= dbg_lines;
	else			dbg_lines		= saved_dbg_lines;
	if (1) for (u32 it=0; it<dbg_lines.size(); it++)
	{
		RCache.dbg_DrawLINE		(Fidentity,dbg_lines[it].P0,dbg_lines[it].P1,dbg_lines[it].color);
	}
#endif

    // ********************* Debug
    /*
    if (0)		{
        u32		C					= color_rgba	(255,255,255,255);
        float	_w					= float(get_width(cmd_list))/3;
        float	_h					= float(get_height(cmd_list))/3;

        // draw light-spheres
#ifdef DEBUG
        if (0) for (u32 it=0; it<dbg_spheres.size(); it++)
        {
            Fsphere				S	= dbg_spheres[it].first;
            Fmatrix				M;
            u32				ccc		= dbg_spheres[it].second.get();
            M.scale					(S.R,S.R,S.R);
            M.translate_over		(S.P);
            RCache.dbg_DrawEllipse	(M,ccc);
            RCache.dbg_DrawAABB		(S.P,.05f,.05f,.05f,ccc);
        }
#endif
        // Draw quater-screen quad textured with our direct-shadow-map-image
        if (1)
        {
            u32							IX=0,IY=1;
            p0.set						(.5f/_w, .5f/_h);
            p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

            // Fill vertex buffer
            FVF::TL* pv					= (FVF::TL*) RImplementation.Vertex.Lock	(4,g_combine->vb_stride,Offset);
            pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
            pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
            pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
            pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
            RImplementation.Vertex.Unlock		(4,g_combine->vb_stride);

            // Draw COLOR
            RCache.set_Shader			(s_combine_dbg_0);
            RCache.set_Geometry			(g_combine);
            RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
        }

        // Draw quater-screen quad textured with our accumulator
        if (0)
        {
            u32							IX=1,IY=1;
            p0.set						(.5f/_w, .5f/_h);
            p1.set						((_w+.5f)/_w, (_h+.5f)/_h );

            // Fill vertex buffer
            FVF::TL* pv					= (FVF::TL*) RImplementation.Vertex.Lock	(4,g_combine->vb_stride,Offset);
            pv->set						((IX+0)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p0.x, p0.y);	pv++;
            pv->set						((IX+0)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p0.x, p1.y);	pv++;
            pv->set						((IX+1)*_w+EPS,	(IY+1)*_h+EPS,	EPS,	1.f, C, p1.x, p0.y);	pv++;
            pv->set						((IX+1)*_w+EPS,	(IY+0)*_h+EPS,	EPS,	1.f, C, p1.x, p1.y);	pv++;
            RImplementation.Vertex.Unlock		(4,g_combine->vb_stride);

            // Draw COLOR
            RCache.set_Shader			(s_combine_dbg_1);
            RCache.set_Geometry			(g_combine);
            RCache.Render				(D3DPT_TRIANGLELIST,Offset,0,4,0,2);
        }
    }
    */
#ifdef DEBUG
    dbg_spheres.clear();
    dbg_lines.clear();
    dbg_planes.clear();
#endif
}

void CRenderTarget::phase_wallmarks()
{
    // Targets
    RCache.set_RT(0, 2);
    RCache.set_RT(0, 1);
    u_setrt(RCache, rt_Color, nullptr, nullptr, rt_MSAADepth);
    // Stencil	- draw only where stencil >= 0x1
    RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00);
    RCache.set_CullMode(CULL_CCW);
    RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
}

void CRenderTarget::phase_combine_volumetric()
{
    PIX_EVENT(phase_combine_volumetric);
    u32 Offset = 0;

    //	TODO: DX11: Remove half pixel offset here
    u_setrt(RCache, rt_Generic_0_r, rt_Generic_1_r, nullptr, rt_MSAADepth);

    //	Sets limits to both render targets
    RCache.set_ColorWriteEnable(D3DCOLORWRITEENABLE_RED | D3DCOLORWRITEENABLE_GREEN | D3DCOLORWRITEENABLE_BLUE);
    {
        // Fill VB
        float scale_X = float(get_width(RCache)) / float(TEX_jitter);
        float scale_Y = float(get_height(RCache)) / float(TEX_jitter);

        // Fill vertex buffer
        FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(-1, 1, 0, 1, 0, 0, scale_Y);
        pv++;
        pv->set(-1, -1, 0, 0, 0, 0, 0);
        pv++;
        pv->set(1, 1, 1, 1, 0, scale_X, scale_Y);
        pv++;
        pv->set(1, -1, 1, 0, 0, scale_X, 0);
        pv++;
        RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

        // Draw
        RCache.set_Element(s_combine_volumetric->E[0]);
        RCache.set_Geometry(g_combine);
        RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
    }
    RCache.set_ColorWriteEnable();
}
} // namespace xray::render::RENDER_NAMESPACE
