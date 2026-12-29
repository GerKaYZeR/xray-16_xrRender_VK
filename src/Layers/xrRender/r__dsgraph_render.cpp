#include "stdafx.h"

#include "xrEngine/IRenderable.h"
#include "xrEngine/CustomHUD.h"

#include "FBasicVisual.h"
#include "SkeletonCustom.h"
#include "FLOD.h"

extern ENGINE_API float psHUD_FOV;

namespace xray::render::RENDER_NAMESPACE
{
using namespace R_dsgraph;

extern float r_ssaHZBvsTEX;
extern float r_ssaGLOD_start, r_ssaGLOD_end;

ICF float calcLOD(float ssa /*fDistSq*/, float /*R*/)
{
    return _sqrt(clampr((ssa - r_ssaGLOD_end) / (r_ssaGLOD_start - r_ssaGLOD_end), 0.f, 1.f));
}

template <class T>
bool cmp_ssa(const T &lhs, const T &rhs)
{
    return lhs.ssa > rhs.ssa;
}

// Sorting by SSA and changes minimizations
template <typename T>
bool cmp_pass(const T& left, const T& right)
{
    if (left->first->equal(*right->first))
        return false;
    // '>' and not '>=': std::sort needs a strict weak ordering. With '>=' two
    // passes of equal SSA were each 'before' the other -- undefined behaviour
    // that may read past the range.
    return left->second.ssa > right->second.ssa;
}

#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
// Near first (r2_front_to_back): the GPU's early depth test (Adreno LRZ) then
// rejects hidden fragments before shading. Opaque geometry only, so the image
// does not change. Key: distance from the camera to the near side of the
// bounding sphere, squared-free so radius can be subtracted.
static float f2b_dist(const Fvector& cam, const dxRender_Visual* v)
{
    return cam.distance_to(v->vis.sphere.P) - v->vis.sphere.R;
}
static float f2b_dist(const Fvector& cam, const _MatrixItem& item)
{
    Fvector c;
    item.Matrix.transform_tiny(c, item.pVisual->vis.sphere.P);
    return cam.distance_to(c) - item.pVisual->vis.sphere.R;
}
#endif

void R_dsgraph_structure::render_graph(u32 _priority)
{
    PIX_EVENT_CTX(cmd_list, dsgraph_render_graph);
    RImplementation.BasicStats.Primitives.Begin(); // XXX: Refactor a bit later

    cmd_list.set_xform_world(Fidentity);
    const bool sun_smap = is_sun_smap(); // пишется одна глубина: освещение объектов и материалов не нужно

#if defined(USE_VK) && RENDER == R_R1 && defined(XR_PLATFORM_ANDROID)
    // Проход глубины (A2 плана 4.10): непрозрачная статика сначала рисуется только в глубину, потом цветом --
    // пиксельный шейдер тратится один раз на пиксель, а не на каждый слой перекрытия.
    if (ps_r1_zfill && _priority == 0 && o.phase == CRender::PHASE_NORMAL)
    {
        ZoneScopedN("dsgraph_render_zfill");
        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            auto& map = mapNormalPasses[_priority][iPass];
            map.get_any_p(nrmPasses);
            for (const auto& it : nrmPasses)
            {
                SPass* zp = it->first->zfill._get();
                if (!zp)
                    continue;
                cmd_list.set_Pass(zp);
                for (const auto& item : it->second)
                    if (item.ssa >= ps_r1_zfill_ssa)
                        item.pVisual->Render(cmd_list, calcLOD(item.ssa, item.pVisual->vis.sphere.R), false);
            }
            nrmPasses.clear();
        }
    }
#endif

    // **************************************************** NORMAL
    // Perform sorting based on ScreenSpaceArea
    // Sorting by SSA and changes minimizations
    // Render several passes
    {
        ZoneScopedN("dsgraph_render_static");
        PIX_EVENT_CTX(cmd_list, dsgraph_render_static);

        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            auto& map = mapNormalPasses[_priority][iPass];

            map.get_any_p(nrmPasses);
#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
            const bool f2b = ps_r2_front_to_back && _priority == 0 && o.phase == CRender::PHASE_NORMAL;
            if (f2b)
            {
                // Items of each pass near first; the pass whose nearest item is
                // nearest goes first (its 'ssa' holds minus that distance).
                const Fvector& cam = Device.vCameraPosition;
                for (auto* p : nrmPasses)
                {
                    mapNormalItems& items = p->second;
                    std::sort(items.begin(), items.end(), [&cam](const _NormalItem& a, const _NormalItem& b)
                        { return f2b_dist(cam, a.pVisual) < f2b_dist(cam, b.pVisual); });
                    items.ssa = items.empty() ? -flt_max : -f2b_dist(cam, items.front().pVisual);
                }
            }
#else
            constexpr bool f2b = false;
#endif
            std::sort(nrmPasses.begin(), nrmPasses.end(), cmp_pass<mapNormal_T::value_type*>);
            for (const auto& it : nrmPasses)
            {
                cmd_list.set_Pass(it->first);
                if (!sun_smap)
                    cmd_list.apply_lmaterial();

                mapNormalItems& items = it->second;
                items.ssa = 0;

                if (!f2b)
                    std::sort(items.begin(), items.end(), cmp_ssa<_NormalItem>);
                for (const auto& item : items)
                {
                    const float LOD = calcLOD(item.ssa, item.pVisual->vis.sphere.R);
#ifdef USE_DX11
                    cmd_list.LOD.set_LOD(LOD);
#endif
                    // --#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
                    // RCache.hemi.c_update(item.pVisual);

                    item.pVisual->Render(cmd_list, LOD, o.phase == CRender::PHASE_SMAP);
                }
                items.clear();

            }
            nrmPasses.clear();
            map.clear();
        }
    }

    // **************************************************** MATRIX
    // Perform sorting based on ScreenSpaceArea
    // Sorting by SSA and changes minimizations
    // Render several passes
    {
        ZoneScopedN("dsgraph_render_dynamic");
        PIX_EVENT_CTX(cmd_list, dsgraph_render_dynamic);

        for (u32 iPass = 0; iPass < SHADER_PASSES_MAX; ++iPass)
        {
            auto& map = mapMatrixPasses[_priority][iPass];

            map.get_any_p(matPasses);
#if defined(USE_VK) && defined(XR_PLATFORM_ANDROID)
            const bool f2b = ps_r2_front_to_back && _priority == 0 && o.phase == CRender::PHASE_NORMAL;
            if (f2b)
            {
                const Fvector& cam = Device.vCameraPosition;
                for (auto* p : matPasses)
                {
                    mapMatrixItems& items = p->second;
                    std::sort(items.begin(), items.end(), [&cam](const _MatrixItem& a, const _MatrixItem& b)
                        { return f2b_dist(cam, a) < f2b_dist(cam, b); });
                    items.ssa = items.empty() ? -flt_max : -f2b_dist(cam, items.front());
                }
            }
#else
            constexpr bool f2b = false;
#endif
            std::sort(matPasses.begin(), matPasses.end(), cmp_pass<mapMatrix_T::value_type*>);
            for (const auto& it : matPasses)
            {
                cmd_list.set_Pass(it->first);

                mapMatrixItems& items = it->second;
                items.ssa = 0;

                if (!f2b)
                    std::sort(items.begin(), items.end(), cmp_ssa<_MatrixItem>);
                for (auto& item : items)
                {
                    cmd_list.set_xform_world(item.Matrix);
                    if (!sun_smap)
                    {
                        RImplementation.apply_object(cmd_list, item.pObject);
                        cmd_list.apply_lmaterial();
                    }

                    const float LOD = calcLOD(item.ssa, item.pVisual->vis.sphere.R);
#ifdef USE_DX11
                    cmd_list.LOD.set_LOD(LOD);
#endif
                    // --#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
                    // RCache.hemi.c_update(item.pVisual);

                    item.pVisual->Render(cmd_list, LOD, o.phase == CRender::PHASE_SMAP);
                }
                items.clear();
            }
            matPasses.clear();
            map.clear();
        }
    }

    RImplementation.BasicStats.Primitives.End(); // XXX: Refactor a bit later
}

//////////////////////////////////////////////////////////////////////////
// Helper classes and functions

/*
Предназначен для установки режима отрисовки HUD и возврата оригинального после отрисовки.
*/
class hud_transform_helper
{
    Fmatrix Pold;
    static u32 cullMode;
    static bool isActive;

    CBackend& cmd_list;

public:
    explicit hud_transform_helper(CBackend& cmd_list_in)
        : cmd_list(cmd_list_in)
    {
        // Change projection
        Pold  = Device.mProject;

        // XXX: Xottab_DUTY: custom FOV. Implement it someday
        // It should be something like this:
        // float customFOV;
        // if (isCustomFOV)
        //     customFOV = V->getVisData().obj_data->m_hud_custom_fov;
        // else
        //     customFOV = psHUD_FOV * Device.fFOV;
        //
        // Device.mProject.build_projection(deg2rad(customFOV), Device.fASPECT,
        //    VIEWPORT_NEAR, g_pGamePersistent->Environment().CurrentEnv.far_plane);
        //
        // Look at the function:
        // void __fastcall sorted_L1_HUD(mapSorted_Node* N)
        // In the commit:
        // https://github.com/ShokerStlk/xray-16-SWM/commit/869de0b6e74ac05990f541e006894b6fe78bd2a5#diff-4199ef700b18ce4da0e2b45dee1924d0R83

        float hud_near = HUD_VIEWPORT_NEAR;
#if defined(XR_PLATFORM_ANDROID)
        // См. device.h: при прицеливании (оружие вскинуто, отметка свежая) всё, что ближе g_hud_near_aim, не рисуется.
        const float near_aim = g_hud_near_aim > 0.f ? g_hud_near_aim : g_hud_zoom_near; // консоль -- для подбора
        if (near_aim > HUD_VIEWPORT_NEAR && Device.dwFrame - g_hud_zoom_frame <= 2)
            hud_near = HUD_VIEWPORT_NEAR + (near_aim - HUD_VIEWPORT_NEAR) * g_hud_zoom_k;
#endif
        Fmatrix prj_new;
        prj_new.build_projection(deg2rad(psHUD_FOV * Device.fFOV /* *Device.fASPECT*/), Device.fASPECT,
            hud_near, g_pGamePersistent->Environment().CurrentEnv.far_plane);
        cmd_list.set_xform_project(prj_new);

        RImplementation.rmNear(cmd_list);

        // preserve culling mode
        cullMode = cmd_list.get_CullMode();
        isActive = true;
    }

    ~hud_transform_helper()
    {
        RImplementation.rmNormal(cmd_list);

        // Restore projection
        cmd_list.set_xform_project(Pold);
        // restore culling mode
        cmd_list.set_CullMode(cullMode);
        isActive = false;
    }

    static void apply_custom_state(CBackend& cmd_list)
    {
        if (!isActive || !psHUD_Flags.test(HUD_LEFT_HANDED))
            return;

        // Change culling mode if HUD meshes were flipped
        if (cullMode != CULL_NONE)
        {
            cmd_list.set_CullMode(cullMode == CULL_CW ? CULL_CCW : CULL_CW);
        }
    }
};

u32 hud_transform_helper::cullMode = CULL_NONE;
bool hud_transform_helper::isActive = false;

template<class T>
void __fastcall render_item(u32 context_id, const T& item)
{
    auto& dsgraph = RImplementation.get_context(context_id);

    dxRender_Visual* V = item.second.pVisual;
    VERIFY(V && V->shader._get());
    dsgraph.cmd_list.set_Element(item.second.se);
    dsgraph.cmd_list.set_xform_world(item.second.Matrix);
    RImplementation.apply_object(dsgraph.cmd_list, item.second.pObject);
    dsgraph.cmd_list.apply_lmaterial();
    hud_transform_helper::apply_custom_state(dsgraph.cmd_list);
    //--#SM+#-- Обновляем шейдерные данные модели [update shader values for this model]
    //RCache.hemi.c_update(V);
    V->Render(dsgraph.cmd_list, calcLOD(item.first, V->vis.sphere.R), dsgraph.o.phase == CRender::PHASE_SMAP);
}

template<class T>
ICF void sort_front_to_back_render_and_clean(u32 context_id, T& vec)
{
    vec.traverse_left_right(context_id, render_item);
    vec.clear();
}

template<class T>
ICF void sort_back_to_front_render_and_clean(u32 context_id, T& vec)
{
    vec.traverse_right_left(context_id, render_item);
    vec.clear();
}

//////////////////////////////////////////////////////////////////////////
// HUD render
void R_dsgraph_structure::render_hud()
{
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_hud);

    if (!mapHUD.empty())
    {
        hud_transform_helper helper{ cmd_list };
        sort_front_to_back_render_and_clean(context_id, mapHUD);
    }

#if RENDER == R_R1
    if (g_pGameLevel->pHUD && g_pGameLevel->pHUD->RenderActiveItemUIQuery())
        render_hud_ui(); // hud ui
#endif
}

void R_dsgraph_structure::render_hud_ui()
{
    ZoneScoped;
    CCustomHUD* levelHud = g_pGameLevel->pHUD;
    VERIFY(levelHud && levelHud->RenderActiveItemUIQuery());

    PIX_EVENT_CTX(cmd_list, dsgraph_render_hud_ui);

    hud_transform_helper helper{ cmd_list };

#if RENDER != R_R1
    // Targets, use accumulator for temporary storage
    const ref_rt rt_null;
    cmd_list.set_RT(0, 1);
    cmd_list.set_RT(0, 2);
    // Глубина сцены: цели rt_Color/rt_Accumulator -- размера сцены, при «Разрешении рендеринга» меньше 100 % она
    // меньше экрана (22.10). При 100 % rt_MSAADepth и есть rt_Base_Depth.
    // При 100 % -- экранная глубина, как в оригинале: с глубиной сцены (там уже модель детектора) экран
    // «Велеса» и «Сварога» не рисовался вовсе (22.10).
    auto zb = (RImplementation.Target->get_scene_width() != Device.dwWidth ||
                  RImplementation.Target->get_scene_height() != Device.dwHeight) ?
        RImplementation.Target->rt_MSAADepth : RImplementation.Target->rt_Base_Depth;

#if (RENDER == R_R3) || (RENDER == R_R4) || (RENDER==R_GL)
    if (RImplementation.o.msaa)
        zb = RImplementation.Target->rt_MSAADepth;
#endif

    RImplementation.Target->u_setrt(cmd_list,
        RImplementation.o.albedo_wo ? RImplementation.Target->rt_Accumulator : RImplementation.Target->rt_Color,
        rt_null, rt_null, zb);
#if defined(XR_PLATFORM_ANDROID)
    // Смена цели в Vulkan ставит вьюпорт заново -- с полным диапазоном глубины, и ближний диапазон HUD
    // (rmNear в hud_transform_helper) терялся: экран «Велеса»/«Сварога» не проходил тест глубины против
    // модели самого детектора и не рисовался (22.10).
    RImplementation.rmNear(cmd_list);
#endif
#endif // RENDER!=R_R1

    levelHud->RenderActiveItemUI();
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_sorted()
{
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_sorted);

    sort_back_to_front_render_and_clean(context_id, mapSorted);

    if (!mapHUDSorted.empty())
    {
        hud_transform_helper helper{ cmd_list };
        sort_back_to_front_render_and_clean(context_id, mapHUDSorted);
    }
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_emissive()
{
#if RENDER != R_R1
    ZoneScoped;
    PIX_EVENT_CTX(cmd_list, dsgraph_render_emissive);

    sort_front_to_back_render_and_clean(context_id, mapEmissive);

    if (!mapHUDEmissive.empty())
    {
        hud_transform_helper helper{ cmd_list };
        sort_front_to_back_render_and_clean(context_id, mapHUDEmissive);
    }
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_wmarks()
{
#if RENDER != R_R1
    ZoneScoped;
    PIX_EVENT(dsgraph_render_wmarks);

    sort_front_to_back_render_and_clean(context_id, mapWmark);
#endif
}

//////////////////////////////////////////////////////////////////////////
// strict-sorted render
void R_dsgraph_structure::render_distort()
{
    ZoneScoped;
    PIX_EVENT(dsgraph_render_distort);

    sort_back_to_front_render_and_clean(context_id, mapDistort);
}

void R_dsgraph_structure::render_R1_box(IRender_Sector::sector_id_t sector_id, Fbox& BB, int sh)
{
    VERIFY(sector_id != IRender_Sector::INVALID_SECTOR_ID);
    // Номер сектора объекта может быть чужим для этого уровня (см. build_subspace): без проверки -- чтение мимо массива.
    if (sector_id == IRender_Sector::INVALID_SECTOR_ID || sector_id >= Sectors.size() || !Sectors[sector_id])
        return;
    auto* S = Sectors[sector_id];

    PIX_EVENT(dsgraph_render_R1_box);

    lstVisuals.clear();
    lstVisuals.push_back(((CSector*)S)->root());
#if RENDER == R_R1
    xr_vector<dxRender_Visual*> deferred; // отладка r1_proj_debug 4: обратный порядок
#endif

    for (size_t test = 0; test < lstVisuals.size(); ++test)
    {
        dxRender_Visual* V = lstVisuals[test];

        // Visual is 100% visible - simply add it
        switch (V->Type)
        {
        case MT_HIERRARHY:
        {
            // Add all children
            FHierrarhyVisual* pV = (FHierrarhyVisual*)V;
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        case MT_SKELETON_ANIM:
        case MT_SKELETON_RIGID:
        {
            // Add all children	(s)
            CKinematics* pV = (CKinematics*)V;
            pV->CalculateBones(TRUE);
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        case MT_LOD:
        {
            FLOD* pV = (FLOD*)V;
            for (auto& i : pV->children)
            {
                dxRender_Visual* T = i;
                if (BB.intersect(T->vis.box))
                    lstVisuals.push_back(T);
            }
        }
        break;
        default:
        {
            // Renderable visual
            ShaderElement* E2 = V->shader->E[sh]._get();
#if RENDER == R_R1
            if (ps_r1_proj_debug == 5)
                Msg("~ proj box: %s type=%d elem=%d distort=%d box %.2f,%.2f,%.2f .. %.2f,%.2f,%.2f", E2 && !E2->flags.bDistort ? "рисую" : "пропуск",
                    int(V->Type), E2 ? 1 : 0, E2 ? int(E2->flags.bDistort) : -1,
                    V->vis.box.vMin.x, V->vis.box.vMin.y, V->vis.box.vMin.z, V->vis.box.vMax.x, V->vis.box.vMax.y, V->vis.box.vMax.z);
#endif
            if (E2 && !(E2->flags.bDistort))
            {
#if RENDER == R_R1
                if (ps_r1_proj_debug == 4)
                {
                    deferred.push_back(V);
                    break;
                }
#endif
                for (u32 pass = 0; pass < E2->passes.size(); pass++)
                {
                    cmd_list.set_Element(E2, pass);
                    V->Render(cmd_list, -1.f, o.phase == CRender::PHASE_SMAP);
                }
            }
        }
        break;
        }
    }
#if RENDER == R_R1
    for (auto it = deferred.rbegin(); it != deferred.rend(); ++it)
    {
        ShaderElement* E2 = (*it)->shader->E[sh]._get();
        for (u32 pass = 0; pass < E2->passes.size(); pass++)
        {
            cmd_list.set_Element(E2, pass);
            (*it)->Render(cmd_list, -1.f, o.phase == CRender::PHASE_SMAP);
        }
    }
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
