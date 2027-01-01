#include "stdafx.h"
#include "xrEngine/PerfReport.h"
#include "Layers/xrRender/ParticleBounds.h"
#include "xrEngine/PS_instance.h"
#include "Layers/xrRender/ParticleGroup.h"
#include "xrEngine/profiler.h"
#include "xrEngine/PS_instance.h"

#include "xrCore/Threading/TaskManager.hpp"

#include "FStaticRender.h"

#include "xrEngine/xr_object.h"
#include "xrEngine/CustomHUD.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "xrEngine/GameFont.h"
#include "xrEngine/PerformanceAlert.hpp"
#include "xrCore/PostProcess/PPInfo.hpp"

#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/SkeletonCustom.h"
#include "Layers/xrRender/LightTrack.h"
#include "Layers/xrRender/dxWallMarkArray.h"
#include "Layers/xrRender/dxUIShader.h"
#include "Layers/xrRender/ShaderResourceTraits.h"

namespace xray::render::RENDER_NAMESPACE
{

CRender RImplementation;

//////////////////////////////////////////////////////////////////////////
// Проход добавочного света (точечный источник или прожектор). Шейдеры без своего варианта для этого прохода -- частицы и
// экранные эффекты -- отдают сюда обычный, и огонь с дымом рисовались заново на каждый источник рядом: пересвет, лишняя
// закраска и шов по краю ножниц света (LightPPA.cpp). Одинаковые элементы менеджер ресурсов хранит в одном экземпляре.
ShaderElement* light_element(const Shader& shader, u32 id)
{
    ShaderElement* E = shader.E[id]._get();
    if (ps_r1p && E && (E == shader.E[SE_R1_NORMAL_LQ]._get() || E == shader.E[SE_R1_NORMAL_HQ]._get()))
        return nullptr;
    return E;
}

ShaderElement* CRender::rimp_select_sh_dynamic(dxRender_Visual* pVisual, float /*cdist_sq*/, u32 phase)
{
    switch (phase)
    {
    case PHASE_NORMAL:
#if defined(USE_VK)
        if (r1_spot.dynamic)
        {
            const bool hq = RImplementation.L_Projector && RImplementation.L_Projector->shadowing();
            ShaderElement* merged = pVisual->shader->E[hq ? SE_R1_NORMAL_SPOT : SE_R1_NORMAL_SPOT_LQ]._get();
            if (merged && merged->passes.size() == 1 && merged->passes[0] &&
                !strncmp(pass_program_name(*merged->passes[0]), "fl_model", 8))
            {
                pVisual->r1_spot_frame = Device.dwFrame;
                ++r1_spot.models;
                return merged;
            }
        }
#endif
        // L_Projector может быть пуст (выгрузка/загрузка уровня): тогда берём облегчённый элемент.
        // Зеркалу луж -- тоже: карты проектора этого кадра ещё нет.
        return ((RImplementation.L_Projector && RImplementation.L_Projector->shadowing() && !RImplementation.r1p_refl_pass) ?
            pVisual->shader->E[SE_R1_NORMAL_HQ] : pVisual->shader->E[SE_R1_NORMAL_LQ])._get();
    case PHASE_POINT: return light_element(*pVisual->shader, SE_R1_LPOINT);
    case PHASE_SPOT:
#if defined(USE_VK)
        if (r1_spot.on && r1_dlight_light == r1_spot.L && pVisual->r1_spot_frame == Device.dwFrame)
            return nullptr; // свет уже лёг вместе с самим предметом
#endif
        return light_element(*pVisual->shader, SE_R1_LSPOT);
    case PHASE_SUN_SMAP: return pVisual->shader->E[SE_R1_SHADOW]._get();
    default: NODEFAULT;
    }
#ifdef DEBUG
    return nullptr;
#endif
}
//////////////////////////////////////////////////////////////////////////
ShaderElement* CRender::rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq, u32 phase)
{
#if defined(USE_VK)
    // Проверка конуса -- по коробке, как в проходе света (add_static): по одному шару лишние предметы считали бы свет зря.
    const auto in_spot = [&]
    {
        u32 planes = r1_spot.frustum.getMask();
        vis_data& vis = pVisual->vis;
        return r1_spot.frustum.testSAABB(vis.sphere.P, vis.sphere.R, vis.box.data(), planes) != fcvNone;
    };
#endif
    switch (phase)
    {
    case PHASE_NORMAL:
#if defined(USE_VK)
        if (r1_spot.sector && (_sqrt(cdist_sq) - pVisual->vis.sphere.R) < (ps_vk_lite > 1 ? 6 : (ps_vk_lite ? 15 : 44)) &&
            in_spot())
        {
            ShaderElement* merged = pVisual->shader->E[SE_R1_NORMAL_SPOT]._get();
            if (merged && merged->passes.size() == 1 && merged->passes[0] &&
                !strncmp(pass_program_name(*merged->passes[0]), "fl_", 3))
            {
                pVisual->r1_spot_frame = Device.dwFrame;
                ++r1_spot.count;
                return merged;
            }
        }
#endif
        // Вариант с детальной текстурой -- ближе 44 м; «Для слабых устройств» -- 15 м.
        return (((_sqrt(cdist_sq) - pVisual->vis.sphere.R) < (ps_vk_lite > 1 ? 6 : (ps_vk_lite ? 15 : 44))) ? pVisual->shader->E[SE_R1_NORMAL_HQ] :
                                                                   pVisual->shader->E[SE_R1_NORMAL_LQ])
            ._get();
    case PHASE_POINT: return light_element(*pVisual->shader, SE_R1_LPOINT);
    case PHASE_SPOT:
#if defined(USE_VK)
        if (r1_spot.on && r1_dlight_light == r1_spot.L && pVisual->r1_spot_frame == Device.dwFrame)
            return nullptr; // свет уже лёг вместе с самим предметом
#endif
        return light_element(*pVisual->shader, SE_R1_LSPOT);
    case PHASE_SUN_SMAP: return pVisual->shader->E[SE_R1_SHADOW]._get();
    default: NODEFAULT;
    }
#ifdef DEBUG
    return nullptr;
#endif
}

void cl_r1p_parallax::setup(CBackend& cmd_list, R_constant* C)
{
    cmd_list.set_c(C, float(ps_r1p_parallax), 0.02f, 0.f, 0.f); // глубина -- как у R2, в долях текстуры
}

void CRender::OnDeviceCreate(pcstr shName)
{
    o.new_shader_support = 0;
    D3DXRenderBase::OnDeviceCreate(shName);
}

//////////////////////////////////////////////////////////////////////////
void CRender::create()
{
    L_Shadows = nullptr;
    L_Projector = nullptr;

    Device.seqFrame.Add(this, REG_PRIORITY_HIGH + 0x12345678);

    // c-setup
    Resources->RegisterConstantSetup("L_dynamic_pos", &r1_dlight_binder_PR);
    Resources->RegisterConstantSetup("L_dynamic_color", &r1_dlight_binder_color);
    Resources->RegisterConstantSetup("L_dynamic_xform", &r1_dlight_binder_xform);
    Resources->RegisterConstantSetup("r1_grass_lamp", &r1_grass_binder);
    Resources->RegisterConstantSetup("m_shadow", &r1p_shadow_binder_matrix);
    Resources->RegisterConstantSetup("r1p_shadow", &r1p_shadow_binder_params);
    Resources->RegisterConstantSetup("r1p_shadow_near", &r1p_shadow_binder_near);
    Resources->RegisterConstantSetup("m_lshadow", &r1p_lshadow_binder_matrix);
    Resources->RegisterConstantSetup("r1p_lshadow", &r1p_lshadow_binder_params);
    Resources->RegisterConstantSetup("r1p_lsdepth", &r1p_lshadow_binder_depth);
    Resources->RegisterConstantSetup("r1p_lspos", &r1p_lshadow_binder_pos);
    Resources->RegisterConstantSetup("r1p_lamp_ids", &r1p_lamp_ids_binder);
    Resources->RegisterConstantSetup("r1p_lamp", &r1p_lamp_data_binder);
    Resources->RegisterConstantSetup("r1p_lamp_spot", &r1p_lamp_spots_binder);
    Resources->RegisterConstantSetup("r1p_wet", &r1p_wet_binder);
    Resources->RegisterConstantSetup("r1p_wet_now", &r1p_wet_now_binder);
    Resources->RegisterConstantSetup("r1p_sun_path", &r1p_sun_path_binder);
    Resources->RegisterConstantSetup("r1p_sky_rot", &r1p_sky_rot_binder);
    Resources->RegisterConstantSetup("r1p_water_grid", &r1p_water_grid_binder);
    Resources->RegisterConstantSetup("r1p_water_level", &r1p_water_level_binder);
    Resources->RegisterConstantSetup("r1p_parallax", &r1p_parallax_binder);
    Resources->RegisterConstantSetup("r1p_ao", &r1p_ao_binder);
    Resources->RegisterConstantSetup("r1p_wet_sky", &r1p_wet_sky_binder);
    Resources->RegisterConstantSetup("r1p_refl", &r1p_refl_binder);
    Resources->RegisterConstantSetup("r1p_refl_pos", &r1p_refl_pos_binder);
    Resources->RegisterConstantSetup("r1p_refl_prev", &r1p_refl_prev_binder);
    Resources->RegisterConstantSetup("m_r1p_ssr", &r1p_ssr_matrix_binder);
    Resources->RegisterConstantSetup("r1p_refl_dyn", &r1p_refl_dyn_binder);
    Resources->RegisterConstantSetup("m_r1p_mirror", &r1p_mirror_matrix_binder);
    Resources->RegisterConstantSetup("r1p_water_params", &r1p_water_binder);
    static constexpr pcstr shafts[] = { "r1p_shafts_pos", "r1p_shafts_right", "r1p_shafts_up", "r1p_shafts_dir", "r1p_shafts_color" };
    for (u32 i = 0; i < std::size(shafts); ++i)
        Resources->RegisterConstantSetup(shafts[i], &r1p_shafts_binder[i]);

    // distortion
    u32 v_dev = CAP_VERSION(HW.Caps.raster_major, HW.Caps.raster_minor);
    u32 v_need = CAP_VERSION(1, 4);
    if (v_dev >= v_need)
        o.distortion = TRUE;
    else
        o.distortion = FALSE;
    if (strstr(Core.Params, "-nodistort"))
        o.distortion = FALSE;
    Msg("* distortion: %s, dev(%d),need(%d)", o.distortion ? "used" : "unavailable", v_dev, v_need);

    //	Color mapping
    if (v_dev >= v_need)
        o.color_mapping = TRUE;
    else
        o.color_mapping = FALSE;
    if (strstr(Core.Params, "-nocolormap"))
        o.color_mapping = FALSE;
    // Шейдеров цветокоррекции (postprocess_cm, postprocess_dcm) у r1 Clear
    // Sky нет, а поиск отсутствующего шейдера на Vulkan-слое -- фатальная
    // ошибка, а не откат, как ждёт CRenderTarget. В Зове Припяти они перенесены
    // в gl_r1 (21.10): без них радиация и пси-поле не красили кадр своей
    // таблицей (grad_radiation, grad_psi) -- пси-зоны были без эффекта.
    if (o.color_mapping)
    {
        string_path cm, dcm;
        FS.update_path(cm, "$game_shaders$", "gl_r1" DELIMITER "postprocess_cm.s");
        FS.update_path(dcm, "$game_shaders$", "gl_r1" DELIMITER "postprocess_dcm.s");
        if (!FS.exist(cm) || !FS.exist(dcm))
            o.color_mapping = FALSE;
    }
    Msg("* color_mapping: %s, dev(%d),need(%d)", o.color_mapping ? "used" : "unavailable", v_dev, v_need);

    m_skinning = -1;
    // Номер сэмпла MSAA дописывается к имени пиксельного шейдера (слой GL/Vulkan,
    // _CreatePS). У r1 MSAA нет: без -1 «пустой» шейдер null становился null_0.
    m_MSAASample = -1;

    // Fixed-function pipeline
    o.ffp = false; // на Vulkan фиксированного конвейера нет

    // disasm
    o.disasm = (strstr(Core.Params, "-disasm")) ? TRUE : FALSE;
    o.forceskinw = (strstr(Core.Params, "-skinw")) ? TRUE : FALSE;
    o.no_detail_textures = !ps_r2_ls_flags.test(R1FLAG_DETAIL_TEXTURES);

    m_bMakeAsyncSS = false;

    Target = xr_new<CRenderTarget>(); // Main target

    Models = xr_new<CModelPool>();
    L_Dynamic = xr_new<CLightR_Manager>();
    PSLibrary.OnCreate();
    //.	HWOCC.occq_create			(occq_size);
}

void CRender::destroy()
{
    m_bMakeAsyncSS = false;
    //.	HWOCC.occq_destroy			();
    PSLibrary.OnDestroy();

    xr_delete(L_Dynamic);
    xr_delete(Models);

    //*** Components
    xr_delete(Target);
    Device.seqFrame.Remove(this);
}

void CRender::reset_begin()
{
    Resources->reset_begin();

    //AVO: let's reload details while changed details options on vid_restart
    if (b_loaded && (dm_current_size != dm_size ||
        !fsimilar(ps_r__Detail_density, ps_current_detail_density) ||
        !fsimilar(ps_r__Detail_height, ps_current_detail_height)))
    {
        Details->Unload();
        xr_delete(Details);
    }
    xr_delete(Target);
    invalidate_r1p_sun_shadow(); // карта уничтожена вместе с целями
    invalidate_r1p_light_shadows();
    invalidate_r1p_reflections();
    //HWOCC.occq_destroy();
}

void CRender::reset_end()
{
    //.	HWOCC.occq_create			(occq_size);
    Target = xr_new<CRenderTarget>();
    if (L_Projector)
        L_Projector->invalidate();

    // let's reload details while changed details options on vid_restart
    if (b_loaded && (dm_current_size != dm_size ||
        !fsimilar(ps_r__Detail_density, ps_current_detail_density) ||
        !fsimilar(ps_r__Detail_height, ps_current_detail_height)))
    {
        Details = xr_new<CDetailManager>();
        Details->Load();
    }

    // Set this flag true to skip the first render frame,
    // that some data is not ready in the first frame (for example device camera position)
    m_bFirstFrameAfterReset = true;
}

void CRender::OnCameraUpdated()
{
    ZoneScoped;

    // Frustum
    ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB + FRUSTUM_P_FAR);

    if (g_pGamePersistent->MainMenuActiveOrLevelNotExist())
        return;

    // Как у R2: окклюзия и расчёт травы -- задачами, до Calculate.
    ProcessHOMTask = &HOM.DispatchMTRender();
    if (Details)
        Details->DispatchMTCalc();
}

void CRender::OnFrame()
{
    Models->DeleteQueue();
#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
    CTexture::vk_evict_unused();
#endif
}

// Перед началом рендера мира --#SM+#--
void CRender::BeforeWorldRender()
{
    if (g_pGamePersistent && g_pGamePersistent->m_pGShaderConstants && g_pGamePersistent->m_pGShaderConstants->scope_active)
        RenderScopeView();
}

// Второй вид оптики: тот же мир с узким полем зрения (угол задаёт оружие) -- в квадратную цель $user$scope; линза
// прицела оружия в руках кладёт эту цель на свой диск. Камеру и проекцию подменяем на время прохода, потом
// возвращаем: основной кадр (Calculate/Render) идёт следом как всегда. Без руки (HUD), света и теней: только мир.
extern u32 g_r;
void CRender::RenderScopeView()
{
    if (!Target || !Target->rt_scope || !Target->rt_scope_zb || m_bFirstFrameAfterReset)
        return;
    const auto& sc = *g_pGamePersistent->m_pGShaderConstants;
    const Fmatrix saved_project = Device.mProject;
    const Fmatrix saved_full = Device.mFullTransform;
    const Fmatrix saved_inv_full = Device.mInvFullTransform;
    const float saved_fov = Device.fFOV, saved_aspect = Device.fASPECT;

    const float far_plane = std::max(g_pGamePersistent->Environment().CurrentEnv.far_plane, 100.f);
    Device.fFOV = sc.scope_fov;
    Device.fASPECT = 1.f;
    Device.mProject.build_projection(deg2rad(sc.scope_fov), 1.f, VIEWPORT_NEAR, far_plane);
    Device.mFullTransform.mul(Device.mProject, Device.mView);
    Device.mInvFullTransform.invert_44(Device.mFullTransform);
    SetCacheXform(Device.mView, Device.mProject);

    r1_in_scope_view = true;
    Calculate();
    r1_in_scope_view = false;

    particles_mt_window(false);
    g_r = 1;
    RCache.set_RT(Target->rt_scope->pRT);
    RCache.set_ZB(Target->rt_scope_zb->pRT);
#if defined(USE_VK)
    RCache.SetViewport({ 0, 0, 1024.f, 1024.f, 0.f, 1.f });
#endif
    Device.Clear();
    if (g_render_fog_far > 0.f)
    {
        const Fvector3& fc = g_pGamePersistent->Environment().CurrentEnv.fog_color;
        RCache.ClearRT(RCache.get_RT(), Fcolor().set(fc.x, fc.y, fc.z, 1.f));
    }
    else
    {
        g_pGamePersistent->Environment().RenderSky();
        g_pGamePersistent->Environment().RenderClouds();
    }
    o.vis_intersect = FALSE;
    auto& dsgraph = get_imm_context();
    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.render_graph(0);
    if (Details && ps_vk_lite < 2)
        Details->Render(RCache);
    dsgraph.render_lods(true, false);
    dsgraph.r_pmask(true, false);
    dsgraph.o.use_hom = false;
    dsgraph.o.use_hom = true;
    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.r_pmask(true, true);
    dsgraph.render_lods(false, true);
    dsgraph.render_graph(1);
    dsgraph.PortalTraverser.fade_render();
    dsgraph.render_sorted();
    // Мир этого вида потрачен: очищаем списки, чтобы они не попали в основной кадр (он пересоберёт их в Calculate).
    dsgraph.mapDistort.clear();

    Device.mProject = saved_project;
    Device.mFullTransform = saved_full;
    Device.mInvFullTransform = saved_inv_full;
    Device.fFOV = saved_fov;
    Device.fASPECT = saved_aspect;
    SetCacheXform(Device.mView, Device.mProject);
}

// После рендера мира и пост-эффектов --#SM+#--
void CRender::AfterWorldRender() {}

// Implementation
IRender_ObjectSpecific* CRender::ros_create(IRenderable* parent) { return xr_new<CROS_impl>(); }
void CRender::ros_destroy(IRender_ObjectSpecific*& p) { xr_delete(p); }
IRenderVisual* CRender::model_Create(LPCSTR name, IReader* data) { return Models->Create(name, data); }
IRenderVisual* CRender::model_CreateChild(LPCSTR name, IReader* data) { return Models->CreateChild(name, data); }
IRenderVisual* CRender::model_Duplicate(IRenderVisual* V) { return Models->Instance_Duplicate((dxRender_Visual*)V); }
void CRender::model_Delete(IRenderVisual*& V, bool bDiscard)
{
    dxRender_Visual* pVisual = (dxRender_Visual*)V;
    Models->Delete(pVisual, bDiscard);
    V = nullptr;
}
IRender_DetailModel* CRender::model_CreateDM(IReader* F)
{
    CDetail* D = xr_new<CDetail>();
    D->Load(F);
    return D;
}
void CRender::model_Delete(IRender_DetailModel*& F)
{
    if (F)
    {
        CDetail* D = (CDetail*)F;
        D->Unload();
        xr_delete(D);
        F = nullptr;
    }
}
IRenderVisual* CRender::model_CreatePE(LPCSTR name)
{
    PS::CPEDef* SE = PSLibrary.FindPED(name);
    R_ASSERT3(SE, "Particle effect doesn't exist", name);
    return Models->CreatePE(SE);
}
IRenderVisual* CRender::model_CreateParticles(LPCSTR name)
{
    PS::CPEDef* SE = PSLibrary.FindPED(name);
    if (SE)
        return Models->CreatePE(SE);
    else
    {
        PS::CPGDef* SG = PSLibrary.FindPGD(name);
#if defined(XR_PLATFORM_ANDROID) || defined(USE_OGL) || defined(USE_VK)
        // Моды ссылаются на частицы, которых нет в particles.xr (OWR3: гильзы weapons\545x39, 22.10) -- на ПК это
        // вылет при первом выстреле. Здесь пустая группа с коротким временем жизни: эффекта нет, игра идёт.
        // То же нужно и Vulkan-R1 на ПК: зоны ссылаются на отсутствующую группу частиц при спавне уровня.
        if (!SG)
        {
            static PS::CPGDef* missing = nullptr;
            if (!missing)
            {
                missing = xr_new<PS::CPGDef>();
                missing->m_Name = "android_missing_particles";
                missing->m_fTimeLimit = 0.1f;
            }
            static xr_set<shared_str> reported;
            if (reported.insert(shared_str(name)).second)
                Msg("! Частиц [%s] нет ни в particles.xr, ни в модах -- эффект пропущен", name);
            SG = missing;
        }
#else
        R_ASSERT3(SG, "Particle effect or group doesn't exist", name);
#endif
        return Models->CreatePG(SG);
    }
}
void CRender::models_Prefetch() { Models->Prefetch(); }
void CRender::models_Clear(bool b_complete) { Models->ClearPool(b_complete); }
ref_shader CRender::getShader(int id)
{
    VERIFY(id < int(Shaders.size()));
    return Shaders[id];
}
IRenderVisual* CRender::getVisual(int id)
{
    VERIFY(id < int(Visuals.size()));
    return Visuals[id];
}
VertexElement* CRender::getVB_Format(int id, bool alternative)
{
    if (alternative)
    {
        VERIFY(id < int(xDC.size()));
        return xDC[id].begin();
    }
    else
    {
        VERIFY(id < int(nDC.size()));
        return nDC[id].begin();
    }
}
VertexStagingBuffer* CRender::getVB(int id, bool alternative)
{
    if (alternative)
    {
        VERIFY(id < int(xVB.size()));
        return &xVB[id];
    }
    else
    {
        VERIFY(id < int(nVB.size()));
        return &nVB[id];
    }
}
IndexStagingBuffer* CRender::getIB(int id, bool alternative)
{
    if (alternative)
    {
        VERIFY(id < int(xIB.size()));
        return &xIB[id];
    }
    else
    {
        VERIFY(id < int(nIB.size()));
        return &nIB[id];
    }
}
FSlideWindowItem* CRender::getSWI(int id)
{
    VERIFY(id < int(SWIs.size()));
    return &SWIs[id];
}
void CRender::SetPostProcessParams(const SPPInfo& ppi)
{
    Target->set_blur(ppi.blur);
    Target->set_gray(ppi.gray);

    Target->set_duality_h(ppi.duality.h);
    Target->set_duality_v(ppi.duality.v);

    Target->set_noise(ppi.noise.intensity);
    Target->set_noise_scale(ppi.noise.grain);
    Target->set_noise_fps(ppi.noise.fps);

    Target->set_color_base(ppi.color_base);
    Target->set_color_gray(ppi.color_gray);
    Target->set_color_add(ppi.color_add);

    Target->set_cm_imfluence(ppi.cm_influence);
    Target->set_cm_interpolate(ppi.cm_interpolate);
    Target->set_cm_textures(ppi.cm_tex1, ppi.cm_tex2);
}
IRender_Light* CRender::light_create() { return Lights.Create(); }
IRender_Glow* CRender::glow_create() { return xr_new<CGlow>(); }
bool CRender::occ_visible(vis_data& P) { return HOM.visible(P); }
bool CRender::occ_visible(sPoly& P) { return HOM.visible(P); }
bool CRender::occ_visible(Fbox& P) { return HOM.visible(P); }
void CRender::add_Visual(u32 context_id, IRenderable* root, IRenderVisual* V, Fmatrix& m)
{
    // TODO: this whole function should be replaced by a list of renderables+xforms returned from `renderable_Render` call
    auto& dsgraph = get_context(context_id);
    if (!r1p_refl_pass) // тень под ногами и проектор собирает основной проход
        set_Object(root, dsgraph.o.phase);
    dsgraph.add_leafs_dynamic(root, (dxRender_Visual*)V, m);
}
void CRender::add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* verts)
{
    if (T->suppress_wm || ps_vk_lite) // «Для слабых устройств»: без следов
        return;
    VERIFY2(_valid(P) && _valid(s) && T && verts && (s > EPS_L), "Invalid static wallmark params");
    Wallmarks->AddStaticWallmark(T, verts, P, &*S, s);
}

void CRender::add_StaticWallmark(IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
    dxWallMarkArray* pWMA = (dxWallMarkArray*)pArray;
    ref_shader* pShader = pWMA->dxGenerateWallmark();
    if (pShader)
        add_StaticWallmark(*pShader, P, s, T, V);
}

void CRender::add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V)
{
    dxUIShader* pShader = (dxUIShader*)&*S;
    add_StaticWallmark(pShader->hShader, P, s, T, V);
}

void CRender::clear_static_wallmarks() { Wallmarks->clear(); }
void CRender::add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm)
{
    if (!ps_vk_lite)
        Wallmarks->AddSkeletonWallmark(wm);
}
void CRender::add_SkeletonWallmark(
    const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start, const Fvector& dir, float size)
{
    if (ps_vk_lite)
        return;
    Wallmarks->AddSkeletonWallmark(xf, obj, sh, start, dir, size);
}
void CRender::add_SkeletonWallmark(
    const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start, const Fvector& dir, float size)
{
    dxWallMarkArray* pWMA = (dxWallMarkArray*)pArray;
    ref_shader* pShader = pWMA->dxGenerateWallmark();
    if (pShader)
        add_SkeletonWallmark(xf, (CKinematics*)obj, *pShader, start, dir, size);
}

void CRender::set_Object(IRenderable* O, u32 phase)
{
    if (O)
    {
        VERIFY(dynamic_cast<IGameObject*>(O) || dynamic_cast<CPS_Instance*>(O));
        if (O->GetRenderData().pROS)
        {
            VERIFY(dynamic_cast<CROS_impl*>(O->GetRenderData().pROS));
        }
    }
    if (PHASE_NORMAL == phase)
    {
        if (L_Shadows)
            L_Shadows->set_object(O);

        if (L_Projector)
            L_Projector->set_object(O);
    }
    else
    {
        if (L_Shadows)
            L_Shadows->set_object(nullptr);

        if (L_Projector)
            L_Projector->set_object(nullptr);
    }
}

static u32 gm_Ambient = 0;
IC void gm_SetAmbient(u32 C)
{
    if (C != gm_Ambient)
    {
        gm_Ambient = C; // фиксированного конвейера нет: освещение объектов -- в шейдерах
    }
}

void CRender::apply_object(CBackend& cmd_list, IRenderable* O)
{
    if (nullptr == O)
        return;
    if (O->renderable_ROS())
    {
        CROS_impl& LT = *((CROS_impl*)O->GetRenderData().pROS);
        VERIFY(dynamic_cast<IGameObject*>(O) || dynamic_cast<CPS_Instance*>(O));
        VERIFY(dynamic_cast<CROS_impl*>(O->GetRenderData().pROS));
        float o_hemi = 0.5f * LT.get_hemi();
        float o_sun = 0.5f * LT.get_sun();
        // В контекст, где рисуется объект: set_c ищет константу в текущем
        // проходе своего контекста. Через RCache (другой контекст на Vulkan)
        // освещение уходило чужому проходу, объект брал прежнее значение.
        cmd_list.set_c(c_ldynamic_props, o_sun, o_sun, o_sun, o_hemi);
        if (ps_r1p)
        {
            const Fvector& lamps = LT.get_lamps();
            cmd_list.set_c(c_r1p_obj_light, lamps.x * ps_r1p_obj_light, lamps.y * ps_r1p_obj_light, lamps.z * ps_r1p_obj_light, 0.f);
            const Fvector& dir = LT.get_lamps_dir();
            cmd_list.set_c(c_r1p_obj_dir, dir.x, dir.y, dir.z, 0.f);
        }
        if (ps_r1_ros_debug && Device.dwFrame % 60 == 0)
        {
            const Fvector& ap = LT.get_approximate();
            const auto* go = dynamic_cast<IGameObject*>(O);
            auto* sp = dynamic_cast<ISpatial*>(O);
            auto& dsg = RImplementation.get_imm_context();
            const vis_data& vd = O->GetRenderData().visual->getVisData();
            Fvector wc;
            O->GetRenderData().xform.transform_tiny(wc, vd.sphere.P);
            Msg("~ ros [%s] sphere local %.2f,%.2f,%.2f r=%.2f world y=%.2f pos y=%.2f box y %.2f..%.2f type=%d",
                go ? go->cName().c_str() : "?", vd.sphere.P.x, vd.sphere.P.y, vd.sphere.P.z, vd.sphere.R, wc.y,
                O->GetRenderData().xform.c.y, vd.box.vMin.y, vd.box.vMax.y, int(static_cast<dxRender_Visual*>(O->GetRenderData().visual)->Type));
            const auto& amb = g_pGamePersistent->Environment().CurrentEnv.ambient;
            Msg("~ ros env ambient=%.3f,%.3f,%.3f", amb.x, amb.y, amb.z);
            Msg("~ ros [%s] hud=%d hemi=%.3f sun=%.3f approx=%.2f,%.2f,%.2f proj=%d sector=%d cam_sector=%d pt_sector=%d",
                go ? go->cName().c_str() : "?",
                O->renderable_HUD() ? 1 : 0, LT.get_hemi(), LT.get_sun(), ap.x, ap.y, ap.z,
                (LT.shadow_recv_frame == Device.dwFrame && O->renderable_ShadowReceive()) ? 1 : 0,
                sp ? int(sp->GetSpatialData().sector_id) : -2, int(dsg.detect_sector(Device.vCameraPosition)),
                sp ? int(dsg.detect_sector(sp->spatial_sector_point())) : -2);
        }
        // shadowing
        if ((LT.shadow_recv_frame == Device.dwFrame) && O->renderable_ShadowReceive())
        {
            gm_SetAmbient(0);
            RImplementation.L_Projector->setup(cmd_list, LT.shadow_recv_slot);
        }
        else
        {
            //gm_SetAmbient(iFloor(LT.ambient) / 2);
        }

        // ambience
        //gm_SetAmbient(iFloor(LT.ambient) / 2);

        // Источники фиксированного конвейера DX9 (SetLight) здесь не нужны:
        // шейдеры r1 их не читают.
    }
}

// Misc
float g_fSCREEN;

void CRender::rmNear(CBackend& cmd_list)
{
    CRenderTarget* T = Target;
    cmd_list.SetViewport({ 0, 0, T->get_width(cmd_list), T->get_height(cmd_list), 0, 0.02f });
}

void CRender::rmFar(CBackend& cmd_list)
{
    CRenderTarget* T = Target;
    cmd_list.SetViewport({ 0, 0, T->get_width(cmd_list), T->get_height(cmd_list), 0.99999f, 1.f });
}

void CRender::rmNormal(CBackend& cmd_list)
{
    CRenderTarget* T = Target;
    cmd_list.SetViewport({ 0, 0, T->get_width(cmd_list), T->get_height(cmd_list), 0, 1.f });
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
CRender::CRender() : m_bFirstFrameAfterReset(false), Sectors_xrc("render") {}
CRender::~CRender() {}
extern float r_ssaDISCARD;
extern float r_ssaDONTSORT;
extern float r_ssaLOD_A, r_ssaLOD_B;
extern float r_ssaGLOD_start, r_ssaGLOD_end;
extern float r_ssaHZBvsTEX;

void CRender::Calculate()
{
    START_PROFILE("r1/calculate")
#ifdef _GPA_ENABLED
    TAL_SCOPED_TASK_NAMED("CRender::Calculate()");
#endif // _GPA_ENABLED
    particles_mt_window(true); // обход сцены: обновления частиц можно отдавать рабочим потокам

    BasicStats.Culling.Begin();

    // Transfer to global space to avoid deep pointer access
    CRenderTarget* T = Target;
    float fov_factor = _sqr(90.f / Device.fFOV);
    g_fSCREEN = float(T->get_width(RCache) * T->get_height(RCache)) * fov_factor * (EPS_S + ps_r__LOD);
    // «Для слабых устройств»: объекты мельче ~9 пикселей не рисуются (кадр упирается в вершины и разбиение плиток,
    // а мелочи -- основная доля вызовов отрисовки вдали); обычный R1 -- как раньше (3,5).
    // Патч 1 (28.10) сделал отсечение «как в остальных рендерах», и кадр на слабых устройствах снова упёрся в мелочь вдали
    // (нагрев и просадка FPS после патча 001); возвращено прежнее (патч 000).
    r_ssaDISCARD = _sqr(ps_vk_lite ? std::max(ps_r__ssaDISCARD, ps_vk_lite > 1 ? 25.f : 9.f) : ps_r__ssaDISCARD) / g_fSCREEN;
    r_ssaDONTSORT = _sqr(ps_r__ssaDONTSORT / 3) / g_fSCREEN;
    r_ssaLOD_A = _sqr(ps_r1_ssaLOD_A / 3) / g_fSCREEN;
    r_ssaLOD_B = _sqr(ps_r1_ssaLOD_B / 3) / g_fSCREEN;
    r_ssaGLOD_start = _sqr(ps_r__GLOD_ssa_start / 3) / g_fSCREEN;
    r_ssaGLOD_end = _sqr(ps_r__GLOD_ssa_end / 3) / g_fSCREEN;
    r_ssaHZBvsTEX = _sqr(ps_r__ssaHZBvsTEX / 3) / g_fSCREEN;

    // Frustum
    ViewBase.CreateFromMatrix(Device.mFullTransform, FRUSTUM_P_LRTB | FRUSTUM_P_FAR);

    // Build L_DB visibility & perform basic initialization
    gm_Ambient = 0xFFFFFFFF;
    gm_SetAmbient(0);


    rmNormal(RCache);
    auto& dsgraph = get_imm_context();
    dsgraph.o.use_hom = true;
    dsgraph.o.phase = PHASE_NORMAL;

    // Detect camera-sector
    if (!vLastCameraPos.similar(Device.vCameraPosition, EPS_S))
    {
        const auto sector_id = dsgraph.detect_sector(Device.vCameraPosition);
        if (sector_id != IRender_Sector::INVALID_SECTOR_ID)
        {
            if (sector_id != last_sector_id)
                g_pGamePersistent->OnSectorChanged(sector_id);

            last_sector_id = sector_id;
        }
        vLastCameraPos.set(Device.vCameraPosition);

        // Check if camera is too near to some portal - if so force DualRender
        if (rmPortals)
        {
            Fvector box_radius;
            box_radius.set(EPS_L * 2, EPS_L * 2, EPS_L * 2);
            dsgraph.Sectors_xrc.box_query(CDB::OPT_FULL_TEST, rmPortals, Device.vCameraPosition, box_radius);
            for (size_t K = 0; K < dsgraph.Sectors_xrc.r_count(); K++)
            {
                CPortal* pPortal = dsgraph.Portals[rmPortals->get_tris()[dsgraph.Sectors_xrc.r_begin()[K].id].dummy];
                pPortal->bDualRender = TRUE;
            }
        }
    }

    //
    Lights.Update();

    update_r1p_sun_path();
    update_r1p_wetness();
    render_r1p_sun_shadow();
    update_r1p_hints();

    if (ProcessHOMTask)
    {
#if defined(XR_PLATFORM_ANDROID)
        TaskScheduler->WaitIdle(*ProcessHOMTask); // расчёт травы из своей очереди не брать -- его возьмёт рабочий поток
#else
        TaskScheduler->Wait(*ProcessHOMTask);
#endif
    }
    render_r1p_light_shadows(); // после HOM: закрытые лампы отсеиваются по нему
    render_r1p_reflection_map();
    update_r1p_sun_shafts();

    // Main process
    dsgraph.marker++;
    set_Object(nullptr, dsgraph.o.phase);
    if (last_sector_id != IRender_Sector::INVALID_SECTOR_ID && last_sector_id < dsgraph.Sectors.size())
    {
        // Traverse sector/portal structure
        dsgraph.PortalTraverser.traverse(dsgraph.Sectors[last_sector_id], ViewBase, Device.vCameraPosition,
            Device.mFullTransform,
            CPortalTraverser::VQ_HOM + CPortalTraverser::VQ_SSA + CPortalTraverser::VQ_FADE);

        // Determine visibility for static geometry hierarchy
        r1_spot_pick();
        if (psDeviceFlags.test(rsDrawStatic))
        {
            for (u32 s_it = 0; s_it < dsgraph.PortalTraverser.r_sectors.size(); s_it++)
            {
                CSector* sector = (CSector*)dsgraph.PortalTraverser.r_sectors[s_it];
                dxRender_Visual* root = sector->root();
                r1_spot.sector = r1_spot.on && sector->unique_id == r1_spot.L->spatial.sector_id;
                for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
                {
                    dsgraph.add_static_mt(root, sector->r_frustums[v_it], sector->r_frustums[v_it].getMask());
                }
            }
        }

        r1_spot.sector = false;

        // Traverse object database
        if (psDeviceFlags.test(rsDrawDynamic))
        {
            g_pGamePersistent->SpatialSpace.q_frustum(
                dsgraph.lstRenderables, ISpatial_DB::O_ORDERED, STYPE_RENDERABLE + STYPE_LIGHTSOURCE, ViewBase);

            // Exact sorting order (front-to-back)
            std::sort(dsgraph.lstRenderables.begin(), dsgraph.lstRenderables.end(), [](ISpatial* s1, ISpatial* s2)
            {
                const float d1 = s1->GetSpatialData().sphere.P.distance_to_sqr(Device.vCameraPosition);
                const float d2 = s2->GetSpatialData().sphere.P.distance_to_sqr(Device.vCameraPosition);
                return d1 < d2;
            });

            if (ps_r1_shadows && ps_r__common_flags.test(RFLAG_ACTOR_SHADOW)) // Actor Shadow (Sun + Light)
                g_pGameLevel->pHUD->Render_First(dsgraph.context_id); // R1 shadows

            r1_spot.dynamic = r1_spot.on && r1_spot.hud && ps_r1_spot_models;
            g_pGameLevel->pHUD->Render_Last(dsgraph.context_id);
            r1_spot.dynamic = false;

            // Determine visibility for dynamic part of scene
            u32 uID_LTRACK = 0xffffffff;
            if (dsgraph.o.phase == PHASE_NORMAL)
            {
                uLastLTRACK++;
                if (dsgraph.lstRenderables.size())
                    uID_LTRACK = uLastLTRACK % dsgraph.lstRenderables.size();

                // update light-vis for current entity / actor
                IGameObject* O = g_pGameLevel->CurrentViewEntity();
                if (O)
                {
                    CROS_impl* R = (CROS_impl*)O->ROS();
                    if (R)
                        R->update(O);
                }
            }
            for (u32 o_it = 0; o_it < dsgraph.lstRenderables.size(); o_it++)
            {
                ISpatial* spatial = dsgraph.lstRenderables[o_it];
                const auto& entity_pos = spatial->spatial_sector_point();
                // Сектор ищем лучом, только если объект сдвинулся (иначе spatial_updatesector его не берёт): было ~9% кадра в людных местах (24.10).
                if (spatial->GetSpatialData().type & STYPEFLAG_INVALIDSECTOR)
                    spatial->spatial_updatesector(dsgraph.detect_sector(entity_pos));
                const auto sector_id = spatial->GetSpatialData().sector_id;
                if (sector_id == IRender_Sector::INVALID_SECTOR_ID)
                    continue; // disassociated from S/P structure
                if (sector_id >= dsgraph.Sectors.size())
                    continue; // сектор не с этого уровня (см. build_subspace)
                CSector* sector = dsgraph.Sectors[sector_id];

                // Filter only not light spatial
                if (dsgraph.PortalTraverser.i_marker != sector->r_marker && (spatial->GetSpatialData().type & STYPE_RENDERABLE))
                    continue; // inactive (untouched) sector

                if (spatial->GetSpatialData().type & STYPE_RENDERABLE)
                {
                    for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
                    {
                        const CFrustum& view = sector->r_frustums[v_it];

                        if (!view.testSphere_dirty(spatial->GetSpatialData().sphere.P,
                                spatial->GetSpatialData().sphere.R) /*&& (spatial->spatial.type & STYPE_RENDERABLE)*/)
                            continue;
                        // renderable
                        IRenderable* renderable = spatial->dcast_Renderable();
                        if (nullptr == renderable)
                        {
                            // It may be an glow
                            CGlow* glow = dynamic_cast<CGlow*>(spatial);
                            VERIFY(glow);
#ifdef DEBUG
                            BasicStats.Glows.Begin();
#endif
                            L_Glows->add(glow);
#ifdef DEBUG
                            BasicStats.Glows.End();
#endif
                        }
                        else
                        {
                            // Occlusiond
                            vis_data& v_orig = renderable->GetRenderData().visual->getVisData();
                            vis_data v_copy = v_orig;
                            v_copy.box.xform(renderable->GetRenderData().xform);
                            BOOL bVisible = HOM.visible(v_copy);
                            v_orig.accept_frame = v_copy.accept_frame;
                            memcpy(v_orig.marker, v_copy.marker, sizeof(v_copy.marker));
                            v_orig.hom_frame = v_copy.hom_frame;
                            v_orig.hom_tested = v_copy.hom_tested;
                            if (!bVisible)
                                break; // exit loop on frustums

                            // update light-vis for selected entity
                            if (o_it == uID_LTRACK && renderable->renderable_ROS())
                            {
                                // track lighting environment
                                CROS_impl* T = (CROS_impl*)renderable->renderable_ROS();
                                T->update(renderable);
                            }

                            // Rendering
                            // Условия -- как в проходе света (build_subspace): сектор лампы и её пирамида.
                            r1_spot.dynamic = r1_spot.on && ps_r1_spot_models && sector_id == r1_spot.L->spatial.sector_id &&
                                r1_spot.frustum.testSphere_dirty(
                                    spatial->GetSpatialData().sphere.P, spatial->GetSpatialData().sphere.R);
                            renderable->renderable_Render(dsgraph.context_id, renderable);
                            r1_spot.dynamic = false;
                        }
                        break; // exit loop on frustums
                    }
                }
                else
                {
                    if (ViewBase.testSphere_dirty(
                            spatial->GetSpatialData().sphere.P, spatial->GetSpatialData().sphere.R))
                    {
                        VERIFY(spatial->GetSpatialData().type & STYPE_LIGHTSOURCE);
                        // lightsource
                        light* L = (light*)spatial->dcast_Light();
                        VERIFY(L);
                        if (L->spatial.sector_id != IRender_Sector::INVALID_SECTOR_ID)
                        {
                            vis_data& vis = L->get_homdata();
#if defined(XR_PLATFORM_ANDROID)
                            // Фонарь игрока: центр его шара света на несколько метров впереди, и при взгляде на стену или
                            // укрытие HOM считал шар закрытым -- свет пропадал в некоторых направлениях. Свет, чей шар
                            // касается камеры (так у спота: сама позиция источника -- на шаре), проверке HOM не подлежит.
                            const Fsphere& ls = L->spatial.sphere;
                            const bool touches_camera = Device.vCameraPosition.distance_to(ls.P) <= ls.R + 1.5f;
                            if (touches_camera || HOM.visible(vis))
#else
                            if (HOM.visible(vis))
#endif
                                Lights.add_light(L);
                        }
                    }
                }
            }
        }

        // Calculate miscellaneous stuff
        BasicStats.ShadowsCalc.Begin();
        if (L_Shadows)
            L_Shadows->calculate();
        BasicStats.ShadowsCalc.End();
        BasicStats.Projectors.Begin();
        L_Projector->calculate();
        BasicStats.Projectors.End();
        L_Dynamic->collect_r1p();
    }

    // End calc
    BasicStats.Culling.End();
    STOP_PROFILE
}

void CRender::RenderMenu()
{
#if defined(USE_VK)
    Target->set_menu_frame(true);
#endif
    Target->Begin();

    if (g_pGamePersistent)
        g_pGamePersistent->OnRenderPPUI_main(); // PP-UI

    // find if distortion is needed at all
    const bool bPerform = Target->Perform();
    const bool _menu_pp = o.distortion && (g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false);
    if (bPerform || _menu_pp)
    {
        Target->phase_distortion();

        if (g_pGamePersistent)
            g_pGamePersistent->OnRenderPPUI_PP(); // PP-UI

        // combination/postprocess
        Target->phase_combine(_menu_pp, false);
    }
}

extern u32 g_r;
void CRender::Render()
{
#ifdef _GPA_ENABLED
    TAL_SCOPED_TASK_NAMED("CRender::Render()");
#endif // _GPA_ENABLED

    particles_mt_window(false); // обход закончен: дождаться частиц до отрисовки

    if (m_bFirstFrameAfterReset)
    {
        m_bFirstFrameAfterReset = false;
        return;
    }

    g_r = 1;
    BasicStats.Primitives.Begin();
#if defined(USE_VK)
    Target->set_menu_frame(false);
#endif
    // Begin
#if defined(USE_VK)
    Target->heat_prepare();
    Target->post_prepare();
    Target->bake.prepare(Target->bake_width(), Target->bake_height()); // до мира: своя малая цель
#endif
    Target->Begin();
#if defined(USE_VK)
    // Кадр без пост-обработки и без искажений: мир сразу в картинку экрана (бэкенд решает, возможно ли это).
    // Искажения есть, но занимают малый участок (r1_heat_local) -- тоже сразу в экран, участок досводится в конце.
    if (!Target->Perform() && (Target->heat_active() || !ps_r1_distort || get_imm_context().mapDistort.empty()))
        vk_backend_scene_direct(Target->get_base_rt_id(), Target->get_base_zb_id(), Target->heat_visible(), Target->post_active());
    else
    {
        Target->heat_cancel();
        Target->post_cancel();
    }
    // Небо и облака -- до мира, как у r2: мир ложится поверх. В DX9 r1
    // рисовал небо после мира с проверкой глубины (дальний диапазон
    // вьюпорта); на слое Vulkan небо так проходило поверх мира.
    if (g_render_fog_far > 0.f)
    {
        // Плотный туман: вместо неба -- цвет тумана, мир уходит в него без шва на горизонте.
        const Fvector3& fc = g_pGamePersistent->Environment().CurrentEnv.fog_color;
        RCache.ClearRT(RCache.get_RT(), Fcolor().set(fc.x, fc.y, fc.z, 1.f));
    }
    else if (!ps_r1_sky_last)
    {
        g_pGamePersistent->Environment().RenderSky(); // sky / sun
        g_pGamePersistent->Environment().RenderClouds(); // clouds
    }
#endif
    o.vis_intersect = FALSE;
    auto& dsgraph = get_imm_context();
    dsgraph.o.phase = PHASE_NORMAL;
START_PROFILE("r1/graph0")
    if (r1_spot.on)
    {
        r1_dlight_light = r1_spot.L;
        r1_dlight_scale = r1_spot.scale;
        r1_dlight_tcgen = r1_spot.tcgen;
    }
    dsgraph.render_hud(); // hud
    r1p_lit.drawing = r1p_lit.count && L_Dynamic->r1p_ready();
    if (r1p_lit.drawing)
        RCache.set_Constants((R_constant_table*)nullptr);
    dsgraph.render_graph(0); // normal level
    r1p_lit.drawing = false;
STOP_PROFILE
START_PROFILE("r1/details")
    if (Details)
        if (ps_vk_lite < 2) // «Для очень слабых устройств» -- без травы совсем (решение пользователя 19.10)
        {
            L_Dynamic->grass_lamps();
            Details->Render(RCache); // grass / details
        }
STOP_PROFILE
    dsgraph.render_lods(true, false); // lods - FB

#if !defined(USE_VK)
    g_pGamePersistent->Environment().RenderSky(); // sky / sun
    g_pGamePersistent->Environment().RenderClouds(); // clouds
#else
    if (ps_r1_sky_last && g_render_fog_far <= 0.f)
    {
        g_pGamePersistent->Environment().RenderSky(); // sky / sun
        g_pGamePersistent->Environment().RenderClouds(); // clouds
    }
#endif

    dsgraph.r_pmask(true, false); // disable priority "1"
    o.vis_intersect = TRUE;
    dsgraph.o.use_hom = ps_r1p != 0; // закрытое от камеры лампами не перерисовывается
START_PROFILE("r1/lights0")
    L_Dynamic->render(0); // additional light sources
STOP_PROFILE
START_PROFILE("r1/wallmarks")
    if (Wallmarks)
    {
        g_r = 0;
        Wallmarks->Render(); // wallmarks has priority as normal geometry
    }
STOP_PROFILE
    dsgraph.o.use_hom = true;
    o.vis_intersect = FALSE;
    dsgraph.o.phase = PHASE_NORMAL;
    dsgraph.r_pmask(true, true); // enable priority "0" and "1"
    BasicStats.ShadowsRender.Begin();
    if (L_Shadows)
        L_Shadows->render(); // ... and shadows
    BasicStats.ShadowsRender.End();
    dsgraph.render_lods(false, true); // lods - FB
START_PROFILE("r1/graph1")
    if (r1_spot.on)
    {
        r1_dlight_light = r1_spot.L;
        r1_dlight_scale = r1_spot.scale;
        r1_dlight_tcgen = r1_spot.tcgen;
    }
    r1p_lit.drawing = r1p_lit.count && L_Dynamic->r1p_ready();
    dsgraph.render_graph(1); // normal level, secondary priority
    r1p_lit.drawing = false;
    L_Dynamic->render(1); // additional light sources, secondary priority
STOP_PROFILE
    dsgraph.PortalTraverser.fade_render(); // faded-portals
START_PROFILE("r1/sorted")
    dsgraph.render_sorted(); // strict-sorted geoms
#if defined(USE_VK)
    Target->bake.draw_planes();
#endif
STOP_PROFILE
    render_r1p_sun_shafts(); // до сияний и бликов: они и так поверх воздуха
    BasicStats.Glows.Begin();
    if (L_Glows)
        L_Glows->Render(); // glows
    BasicStats.Glows.End();
    if (g_render_fog_far <= 0.f) // в плотном тумане солнца не видно
        g_pGamePersistent->Environment().RenderFlares(); // lens-flares
    copy_r1p_ssr(); // до капель дождя: в отражении они легли бы полосами
    g_pGamePersistent->Environment().RenderLast(); // rain/thunder-bolts

#ifdef DEBUG
    for (int _priority = 0; _priority < 2; ++_priority)
    {
        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            R_ASSERT(dsgraph.mapNormalPasses[_priority][iPass].size() == 0);
            R_ASSERT(dsgraph.mapMatrixPasses[_priority][iPass].size() == 0);
        }
    }

#endif
    // Postprocess, if necessary
    Target->End();
    if (L_Projector)
        L_Projector->finalize();

    // HUD
    BasicStats.Primitives.End();
}

#if defined(USE_OGL)
namespace
{
// Размытие атласов теней и проектора (цели rt_size x rt_size): вершины TL
// заданы в пикселях цели, как viewport в DX9, а r1_tl*.vs делит их на размер
// экрана и отражает по y (строка 0 целей GL -- низ). Переводим в пиксели
// экрана, v отражаем, полутексельный сдвиг DX9 убираем -- иначе размытый
// атлас сжимался в угол и переворачивался.
template <class V, size_t UV>
void blur_to_gl(V* first, u32 count, float w, float h)
{
    const float sx = float(Device.dwWidth) / w, sy = float(Device.dwHeight) / h;
    for (u32 i = 0; i < count; ++i)
    {
        first[i].p.x *= sx;
        first[i].p.y *= sy;
        for (size_t t = 0; t < UV; ++t)
        {
            first[i].uv[t].x -= .5f / w;
            first[i].uv[t].y = 1.f - (first[i].uv[t].y - .5f / h);
        }
    }
}
} // namespace
#endif

void CRender::ApplyBlur2(FVF::TL2uv* pv, u32 size) const
{
    [[maybe_unused]] FVF::TL2uv* const first = pv;
    const float dim = float(size);
    Fvector2 shift, p0, p1, a0, a1, b0, b1, c0, c1, d0, d1;
    p0.set(.5f / dim, .5f / dim);
    p1.set((dim + .5f) / dim, (dim + .5f) / dim);
    shift.set(.5f / dim, .5f / dim);
    a0.add(p0, shift);
    a1.add(p1, shift);
    b0.sub(p0, shift);
    b1.sub(p1, shift);
    shift.set(.5f / dim, -.5f / dim);
    c0.add(p0, shift);
    c1.add(p1, shift);
    d0.sub(p0, shift);
    d1.sub(p1, shift);

    constexpr u32 C = 0xffffffff;

    // Fill VB
    pv->set(0.f, dim, C, a0.x, a1.y, b0.x, b1.y);
    pv++;
    pv->set(0.f, 0.f, C, a0.x, a0.y, b0.x, b0.y);
    pv++;
    pv->set(dim, dim, C, a1.x, a1.y, b1.x, b1.y);
    pv++;
    pv->set(dim, 0.f, C, a1.x, a0.y, b1.x, b0.y);
    pv++;

    pv->set(0.f, dim, C, c0.x, c1.y, d0.x, d1.y);
    pv++;
    pv->set(0.f, 0.f, C, c0.x, c0.y, d0.x, d0.y);
    pv++;
    pv->set(dim, dim, C, c1.x, c1.y, d1.x, d1.y);
    pv++;
    pv->set(dim, 0.f, C, c1.x, c0.y, d1.x, d0.y);
    pv++;
#if defined(USE_OGL)
    blur_to_gl<FVF::TL2uv, 2>(first, 8, dim, dim);
#endif
}

void CRender::ApplyBlur4(FVF::TL4uv* pv, u32 w, u32 h, float k) const
{
    [[maybe_unused]] FVF::TL4uv* const first = pv;
    float _w = float(w);
    float _h = float(h);
    float kw = (1.f / _w) * k;
    float kh = (1.f / _h) * k;
    Fvector2 p0, p1;
    p0.set(.5f / _w, .5f / _h);
    p1.set((_w + .5f) / _w, (_h + .5f) / _h);
    u32 _c = 0xffffffff;

    // Fill vertex buffer
    pv->p.set(EPS, float(_h + EPS), EPS, 1.f);
    pv->color = _c;
    pv->uv[0].set(p0.x - kw, p1.y - kh);
    pv->uv[1].set(p0.x + kw, p1.y + kh);
    pv->uv[2].set(p0.x + kw, p1.y - kh);
    pv->uv[3].set(p0.x - kw, p1.y + kh);
    pv++;
    pv->p.set(EPS, EPS, EPS, 1.f);
    pv->color = _c;
    pv->uv[0].set(p0.x - kw, p0.y - kh);
    pv->uv[1].set(p0.x + kw, p0.y + kh);
    pv->uv[2].set(p0.x + kw, p0.y - kh);
    pv->uv[3].set(p0.x - kw, p0.y + kh);
    pv++;
    pv->p.set(float(_w + EPS), float(_h + EPS), EPS, 1.f);
    pv->color = _c;
    pv->uv[0].set(p1.x - kw, p1.y - kh);
    pv->uv[1].set(p1.x + kw, p1.y + kh);
    pv->uv[2].set(p1.x + kw, p1.y - kh);
    pv->uv[3].set(p1.x - kw, p1.y + kh);
    pv++;
    pv->p.set(float(_w + EPS), EPS, EPS, 1.f);
    pv->color = _c;
    pv->uv[0].set(p1.x - kw, p0.y - kh);
    pv->uv[1].set(p1.x + kw, p0.y + kh);
    pv->uv[2].set(p1.x + kw, p0.y - kh);
    pv->uv[3].set(p1.x - kw, p0.y + kh);
    pv++;
#if defined(USE_OGL)
    blur_to_gl<FVF::TL4uv, 4>(first, 4, _w, _h);
#endif
}

void CRender::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    D3DXRenderBase::DumpStatistics(font, alert);
    HOM.DumpStatistics(font, alert);
    Sectors_xrc.DumpStatistics(font, alert);
}
} // namespace xray::render::RENDER_NAMESPACE
