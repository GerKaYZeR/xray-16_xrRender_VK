#include "stdafx.h"

#include <atomic>

#include "FHierrarhyVisual.h"
#include "SkeletonCustom.h"
#include "xrCore/Threading/ParallelFor.hpp"
#include "xrEngine/CustomHUD.h"
#include "xrEngine/IRenderable.h"
#include "xrEngine/xr_object.h"

#include "FLOD.h"
#include "LightTrack.h"
#include "ParticleGroup.h"
#include "FTreeVisual.h"

namespace xray::render::RENDER_NAMESPACE
{
using namespace R_dsgraph;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Scene graph actual insertion and sorting ////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
float r_ssaDISCARD;
float r_ssaDONTSORT;
float r_ssaLOD_A, r_ssaLOD_B;
float r_ssaGLOD_start, r_ssaGLOD_end;
float r_ssaHZBvsTEX;


ICF float CalcSSA(float& distSQ, Fvector& C, dxRender_Visual* V)
{
    float R = V->vis.sphere.R + 0;
    distSQ = Device.vCameraPosition.distance_to_sqr(C) + EPS;
    return R / distSQ;
}
ICF float CalcSSA(float& distSQ, Fvector& C, float R)
{
    distSQ = Device.vCameraPosition.distance_to_sqr(C) + EPS;
    return R / distSQ;
}

bool R_dsgraph_structure::is_sun_smap() const
{
#if RENDER == R_R1
    return o.phase == CRender::PHASE_SUN_SMAP;
#else
    return false;
#endif
}

bool R_dsgraph_structure::is_shadow_phase() const
{
#if RENDER == R_R1
    return is_sun_smap();
#else
    return o.phase == CRender::PHASE_SMAP;
#endif
}

void R_dsgraph_structure::insert_dynamic(IRenderable* root, dxRender_Visual* pVisual, Fmatrix& xform, Fvector& Center)
{
    ZoneScoped;

    CRender& RI = RImplementation;
    const bool sun_smap = is_sun_smap();

    // Нулевой визуал или визуал без шейдера (повреждённый/неполный уровень, мод): раньше разыменование нуля.
    if (!pVisual || !pVisual->shader._get())
        return;

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

#if RENDER == R_R1
    // accept_frame -- «виден камерой в этом кадре»; кастеры теней могут быть вне её, их не отсекаем и не помечаем
    if (!sun_smap && !RI.r1p_refl_pass)
    {
        if (RI.o.vis_intersect && (pVisual->vis.accept_frame != Device.dwFrame))
            return;
        pVisual->vis.accept_frame = Device.dwFrame;
    }
    else if (root && root == RI.r1p_skip_caster)
        return;
#endif

    float distSQ;
    float SSA = CalcSSA(distSQ, Center, pVisual);
    if (SSA <= r_ssaDISCARD)
        return;
    if (o.light_volume.R > 0.f)
    {
        const float R = pVisual->getVisData().sphere.R;
        Fvector near_point = Center;
        near_point.max(o.light_box.vMin).min(o.light_box.vMax);
        if (near_point.distance_to_sqr(Center) > _sqr(R) || o.light_volume.P.distance_to_sqr(Center) > _sqr(o.light_volume.R + R))
            return;
    }
#if RENDER == R_R1
    if (RI.r1p_lit.collecting)
    {
        RI.add_r1p_lit(pVisual, &xform);
        return;
    }
#endif

    // Distortive geometry should be marked and R2 special-cases it
    // a) Allow to optimize RT order
    // b) Should be rendered to special distort buffer in another pass
    VERIFY(pVisual->shader._get());
    const Shader* vis_sh = pVisual->shader._get();
    ShaderElement* sh_d = vis_sh ? vis_sh->E[4]._get() : nullptr; // 4=L_special
    if (sh_d && !sun_smap)
    {
        if (RImplementation.o.distortion && sh_d && sh_d->flags.bDistort && o.pmask[sh_d->flags.iPriority / 2])
        {
            mapDistort.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh_d })); // sh_d -> L_special
        }
    }

    // Select shader
    ShaderElement* sh = RImplementation.rimp_select_sh_dynamic(pVisual, distSQ, o.phase);
    if (nullptr == sh)
        return;
    if (!o.pmask[sh->flags.iPriority / 2])
        return;

    // HUD rendering
    if (root && root->renderable_HUD())
    {
        if (sun_smap)
            return;
#if RENDER == R_R1
        if (RI.r1p_refl_pass)
            return;
#endif
        if (sh->flags.bStrictB2F)
        {
            mapHUDSorted.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh }));
            return;
        }
        mapHUD.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh }));

#if RENDER != R_R1
        if (sh->flags.bEmissive && sh_d)
            mapHUDEmissive.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh_d })); // sh_d -> L_special
#endif
        return;
    }

// Shadows registering
#if RENDER == R_R1
    if (RI.L_Shadows && !sun_smap && !RI.r1p_refl_pass) // нет в режиме «Для слабых устройств»
        RI.L_Shadows->add_element(_MatrixItem{ SSA, root, pVisual, xform });
#endif
    if (root && root->renderable_Invisible() && !sun_smap) // «невидимый» герой рисуется ради одной тени (Render_First)
        return;

    // strict-sorting selection
    if (sh->flags.bStrictB2F && !sun_smap)
    {
        mapSorted.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh }));
        return;
    }

#if RENDER != R_R1
    // Emissive geometry should be marked and R2 special-cases it
    // a) Allow to skeep already lit pixels
    // b) Allow to make them 100% lit and really bright
    // c) Should not cast shadows
    // d) Should be rendered to accumulation buffer in the second pass
    if (sh->flags.bEmissive)
    {
        mapEmissive.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh_d })); // sh_d -> L_special
    }
    if (sh->flags.bWmark && o.pmask_wmark)
    {
        mapWmark.insert_anyway(distSQ, _MatrixItemS({ SSA, root, pVisual, xform, sh }));
        return;
    }
#endif

    for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
    {
        SPass* pass = sh->passes[iPass]._get();
        mapMatrix_T& map = mapMatrixPasses[sh->flags.iPriority / 2][iPass];
        mapMatrixItems& matrixItems = map[pass];

        // Create common node
        // NOTE: Invisible elements exist only in R1
        matrixItems.emplace_back(_MatrixItem{ SSA, root, pVisual, xform });

        // Need to sort for HZB efficient use
        if (SSA > matrixItems.ssa)
        {
            matrixItems.ssa = SSA;
        }
    }

#if RENDER != R_R1
    if (val_recorder)
    {
        Fbox3 temp;
        temp.xform(pVisual->vis.box, xform);
        val_recorder->push_back(temp);
    }
#endif
}

// Список, в который поток-обходчик складывает найденное вместо вставки в общие списки (add_static_mt).
static thread_local xr_vector<R_dsgraph_structure::cull_rec>* tl_cull_out = nullptr;

void R_dsgraph_structure::insert_static(dxRender_Visual* pVisual)
{
    ZoneScoped;

    if (tl_cull_out)
    {
        tl_cull_out->push_back({ pVisual, 0.f, 0.f, 0 });
        return;
    }

    CRender& RI = RImplementation;
    const bool sun_smap = is_sun_smap();

    // Защита (5.11): пустой визуал в дереве сектора давал SIGSEGV (адрес 0x10) в insert_static -- ЗП R1, ТЧ, у разных игроков.
    if (!pVisual)
        return;

    if (pVisual->vis.marker[context_id] == marker)
        return;
    pVisual->vis.marker[context_id] = marker;

#if RENDER == R_R1
    // accept_frame -- «виден камерой в этом кадре»; кастеры теней могут быть вне её, их не отсекаем и не помечаем
    if (!sun_smap && !RI.r1p_refl_pass)
    {
        if (RI.o.vis_intersect && (pVisual->vis.accept_frame != Device.dwFrame))
            return;
        pVisual->vis.accept_frame = Device.dwFrame;
    }
#endif

    float distSQ;
    float SSA = CalcSSA(distSQ, pVisual->vis.sphere.P, pVisual);
    if (SSA <= r_ssaDISCARD)
        return;
    if (o.light_volume.R > 0.f)
    {
        // Отбор -- пирамидой или кубом лампы, а светит она шаром: предметы в углах куба не освещены.
        // Стена вплотную к лампе делает из шара полушарие (light_box).
        const Fbox& box = pVisual->vis.box;
        const Fbox& lit = o.light_box;
        if (box.vMin.x > lit.vMax.x || box.vMax.x < lit.vMin.x || box.vMin.y > lit.vMax.y || box.vMax.y < lit.vMin.y ||
            box.vMin.z > lit.vMax.z || box.vMax.z < lit.vMin.z)
            return;
        Fvector near_point = o.light_volume.P;
        near_point.max(box.vMin).min(box.vMax);
        if (near_point.distance_to_sqr(o.light_volume.P) > _sqr(o.light_volume.R))
            return;
#if RENDER == R_R1
        if (RI.r1p_cut.unlit(pVisual))
            return;
#endif
    }
#if RENDER == R_R1
    if (RI.r1p_lit.collecting)
    {
        RI.add_r1p_lit(pVisual, nullptr);
        return;
    }
#endif

    // Distortive geometry should be marked and R2 special-cases it
    // a) Allow to optimize RT order
    // b) Should be rendered to special distort buffer in another pass
    VERIFY(pVisual->shader._get());
    const Shader* vis_sh = pVisual->shader._get();
    // Визуал без шейдера (ресурс не создался, 17.11, ЧН Galaxy Tab S10+, молния Электро): rimp_select_sh_static ниже
    // разыменовывает shader->E[] без проверки -- SIGSEGV. Объект не выкидываем из кадра: даём ему обычный шейдер
    // «default» с текстурой-заглушкой, он рисуется (без родной текстуры), игра не падает.
    if (!vis_sh)
    {
        if (pVisual->Type == MT_HIERRARHY)
            return; // узел дерева шейдера не имеет, рисуются его листья
        static std::atomic<int> s_reported{ 0 };
        if (s_reported.fetch_add(1) < 5)
            Msg("! insert_static: у визуала нет шейдера, назначен запасной (type %u)", u32(pVisual->Type));
        pVisual->shader.create("default", "ed\ed_not_existing_texture");
        vis_sh = pVisual->shader._get();
        if (!vis_sh)
            return;
    }
    ShaderElement* sh_d = vis_sh->E[4]._get(); // 4=L_special
    if (sh_d && !sun_smap)
    {
        if (RImplementation.o.distortion && sh_d && sh_d->flags.bDistort && o.pmask[sh_d->flags.iPriority / 2])
        {
            mapDistort.insert_anyway(distSQ, _MatrixItemS({ SSA, nullptr, pVisual, Fidentity, sh_d })); // sh_d -> L_special
#if RENDER == R_R1
            if (!RI.r1p_refl_pass)
                RI.r1p_water_frame = Device.dwFrame;
#endif
        }
    }

    // Select shader
    ShaderElement* sh = RImplementation.rimp_select_sh_static(pVisual, distSQ, o.phase);
    if (nullptr == sh)
        return;
    if (!o.pmask[sh->flags.iPriority / 2])
        return;

    // strict-sorting selection
    if (sh->flags.bStrictB2F && !sun_smap)
    {
        // TODO: Выяснить, почему в единственном месте параметр ssa не используется
        // Визуально различий не замечено
        mapSorted.insert_anyway(distSQ, _MatrixItemS({ /*0*/SSA, nullptr, pVisual, Fidentity, sh }));
        return;
    }

#if RENDER != R_R1
    // Emissive geometry should be marked and R2 special-cases it
    // a) Allow to skeep already lit pixels
    // b) Allow to make them 100% lit and really bright
    // c) Should not cast shadows
    // d) Should be rendered to accumulation buffer in the second pass
    if (sh->flags.bEmissive && sh_d)
    {
        mapEmissive.insert_anyway(distSQ, _MatrixItemS({ SSA, nullptr, pVisual, Fidentity, sh_d })); // sh_d -> L_special
    }
    if (sh->flags.bWmark && o.pmask_wmark)
    {
        mapWmark.insert_anyway(distSQ, _MatrixItemS({ SSA, nullptr, pVisual, Fidentity, sh }));
        return;
    }
#endif

    if (val_feedback && counter_S == val_feedback_breakp)
        val_feedback->rfeedback_static(pVisual);

    counter_S++;

    for (u32 iPass = 0; iPass < sh->passes.size(); ++iPass)
    {
        SPass* pass = sh->passes[iPass]._get();
        if (!pass)
            continue;
        mapNormal_T& map = mapNormalPasses[sh->flags.iPriority / 2][iPass];
        mapNormalItems& normalItems = map[pass];

        normalItems.emplace_back(_NormalItem{ SSA, pVisual });

        // Need to sort for HZB efficient use
        if (SSA > normalItems.ssa)
        {
            normalItems.ssa = SSA;
        }
    }

#if RENDER != R_R1
    if (val_recorder)
    {
        val_recorder->push_back(pVisual->vis.box);
    }
#endif
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
void R_dsgraph_structure::add_leafs_dynamic(IRenderable* root, dxRender_Visual* pVisual, Fmatrix& xform)
{
    ZoneScoped;

    if (nullptr == pVisual)
        return;

    // Visual is 100% visible - simply add it
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Add all children, doesn't perform any tests
        PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (I._effect)
                add_leafs_dynamic(root, I._effect, xform);
            for (auto& pit : I._children_related)
                add_leafs_dynamic(root, pit, xform);
            for (auto& pit : I._children_free)
                add_leafs_dynamic(root, pit, xform);
        }
    }
        return;
    case MT_HIERRARHY:
    {
        // Add all children, doesn't perform any tests
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        for (auto& i : pV->children)
        {
            //i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского визуала
                                                         // [use shader data from parent model, rather than it childrens]

            add_leafs_dynamic(root, i, xform);
        }
    }
        return;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        BOOL _use_lod = FALSE;
        if (pV->m_lod)
        {
            Fvector Tpos;
            float D;
            xform.transform_tiny(Tpos, pV->vis.sphere.P);
            float ssa = CalcSSA(D, Tpos, pV->vis.sphere.R / 2.f); // assume dynamics never consume full sphere
            if (ssa < r_ssaLOD_A)
                _use_lod = TRUE;
        }
        if (_use_lod)
        {
            add_leafs_dynamic(root, pV->m_lod, xform);
        }
        else
        {
            pV->CalculateBones(TRUE);
#if RENDER == R_R1
            if (o.phase == CRender::PHASE_NORMAL && !RImplementation.r1p_refl_pass)
#else
            if (o.phase == CRender::PHASE_NORMAL)
#endif
            {
                pV->CalculateWallmarks(root ? root->renderable_HUD() : false); //. bug?
            }
            for (auto& i : pV->children)
            {
                //i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского визуала
                                                             // [use shader data from parent model, rather than it childrens]
                add_leafs_dynamic(root, i, xform);
            }
        }
    }
        return;
    default:
    {
        // General type of visual
        // Calculate distance to it's center
        Fvector Tpos;
        xform.transform_tiny(Tpos, pVisual->vis.sphere.P);
        insert_dynamic(root, pVisual, xform, Tpos);
    }
        return;
    }
}

void R_dsgraph_structure::add_leafs_static(dxRender_Visual* pVisual)
{
    ZoneScoped;

    if (o.use_hom && !RImplementation.HOM.visible(pVisual->vis))
        return;

    // Visual is 100% visible - simply add it
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Xottab_DUTY: for dynamic objects we need matrixб
        // which is nullptr, when we use add_leafs_Static
        Log("Dynamic particles added via static procedure. Please, contact Xottab_DUTY and tell him about the issue.");
        NODEFAULT;

        // Add all children, doesn't perform any tests
        /*PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (I._effect)
                add_leafs_Dynamic(I._effect);
            for (auto& pit : I._children_related)
                add_leafs_Dynamic(pit);
            for (auto& pit : I._children_free)
                add_leafs_Dynamic(pit);
        }*/
    }
    return;
    case MT_HIERRARHY:
    {
        // Add all children, doesn't perform any tests
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        for (auto& i : pV->children)
        {
            //i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского визуала
                                                         // [use shader data from parent model, rather than it childrens]
            add_leafs_static(i);
        }
    }
    return;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        pV->CalculateBones(TRUE);
        for (auto& i : pV->children)
        {
            //i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского визуала
                                                         // [use shader data from parent model, rather than it childrens]
            add_leafs_static(i);
        }
    }
    return;
    case MT_LOD:
    {
        FLOD* pV = (FLOD*)pVisual;
        float D;
        float ssa = CalcSSA(D, pV->vis.sphere.P, pV);
        ssa *= pV->lod_factor;
        if (ssa < r_ssaLOD_A && !is_sun_smap()) // тень всегда от самой модели, не от её плоского LOD
        {
            if (ssa < r_ssaDISCARD)
                return;
            if (tl_cull_out)
                tl_cull_out->push_back({ pVisual, D, ssa, 1 });
#if RENDER == R_R1
            else if (o.phase == CRender::PHASE_POINT || o.phase == CRender::PHASE_SPOT)
                ; // плоская модель дерева уже в списке: лампа клала её ещё раз, и она рисовалась дважды
#endif
            else
                mapLOD.insert_anyway(D, _LodItem({ ssa, pVisual }));
        }
        if (ssa > r_ssaLOD_B || is_shadow_phase())
        {
            // Add all children, doesn't perform any tests
            for (auto& i : pV->children)
            {
                //i->vis.obj_data = pV->getVisData().obj_data; // Наследники используют шейдерные данные от родительского визуала
                                                             // [use shader data from parent model, rather than it childrens]
                add_leafs_static(i);
            }
        }
    }
    return;
    case MT_TREE_PM:
    case MT_TREE_ST:
    {
        // General type of visual
        insert_static(pVisual);
    }
    return;
    default:
    {
        // General type of visual
        insert_static(pVisual);
    }
    return;
    }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////
////////////////////////////////////////////////////////////////////////////////////////////////////

/* Xottab_DUTY: this function is only called from add_Static,
 * but we need a matrix, which is nullptr at this point
BOOL R_dsgraph_structure::add_Dynamic(dxRender_Visual* pVisual, u32 planes) // normal processing
{
    // Check frustum visibility and calculate distance to visual's center
    Fvector Tpos; // transformed position
    EFC_Visible VIS;

    val_pTransform->transform_tiny(Tpos, pVisual->vis.sphere.P);
    VIS = View->testSphere(Tpos, pVisual->vis.sphere.R, planes);
    if (fcvNone == VIS)
        return FALSE;

    // If we get here visual is visible or partially visible
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Add all children, doesn't perform any tests
        PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (fcvPartial == VIS)
            {
                if (I._effect)
                    add_Dynamic(I._effect, planes);
                for (auto& pit : I._children_related)
                    add_Dynamic(pit, planes);
                for (auto& pit : I._children_free)
                    add_Dynamic(pit, planes);
            }
            else
            {
                if (I._effect)
                    add_leafs_Dynamic(I._effect);
                for (auto& pit : I._children_related)
                    add_leafs_Dynamic(pit);
                for (auto& pit : I._children_free)
                    add_leafs_Dynamic(pit);
            }
        }
    }
    break;
    case MT_HIERRARHY:
    {
        // Add all children
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_Dynamic(i, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_Dynamic(i);
        }
    }
    break;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        BOOL _use_lod = FALSE;
        if (pV->m_lod)
        {
            Fvector Tpos2;
            float D;
            val_pTransform->transform_tiny(Tpos2, pV->vis.sphere.P);
            float ssa = CalcSSA(D, Tpos2, pV->vis.sphere.R / 2.f); // assume dynamics never consume full sphere
            if (ssa < r_ssaLOD_A)
                _use_lod = TRUE;
        }
        if (_use_lod)
        {
            add_leafs_Dynamic(pV->m_lod);
        }
        else
        {
            pV->CalculateBones(TRUE);
            pV->CalculateWallmarks(val_pObject ? val_pObject->renderable_HUD() : false); //. bug?
            for (auto& i : pV->children)
                add_leafs_Dynamic(i);
        }
    }
    break;
    default:
    {
        // General type of visual
        r_dsgraph_insert_dynamic(pVisual, Tpos);
    }
    break;
    }
    return TRUE;
}*/

int ps_r__cull_mt = 1; // обход статики основного вида рабочими потоками

void R_dsgraph_structure::add_static_mt(dxRender_Visual* pVisual, const CFrustum& view, u32 planes)
{
    if (!ps_r__cull_mt || !pVisual || pVisual->Type != MT_HIERRARHY || tl_cull_out)
    {
        add_static(pVisual, view, planes);
        return;
    }

    // Верх дерева раскрывается здесь же, теми же проверками, что в add_static и add_leafs_static: узел заменяется
    // своими детьми на том же месте, порядок обхода сохраняется.
    m_cull_jobs.clear();
    m_cull_jobs.push_back({ pVisual, planes, false });
    for (int round = 0; round < 3 && m_cull_jobs.size() < 24; ++round)
    {
        m_cull_jobs_next.clear();
        bool expanded = false;
        for (const cull_job& job : m_cull_jobs)
        {
            if (job.visual->Type != MT_HIERRARHY)
            {
                m_cull_jobs_next.push_back(job);
                continue;
            }
            vis_data& vis = job.visual->vis;
            u32 mask = job.planes;
            bool leafs = job.leafs;
            if (!leafs)
            {
                const EFC_Visible VIS = view.testSAABB(vis.sphere.P, vis.sphere.R, vis.box.data(), mask);
                if (fcvNone == VIS)
                    continue;
                leafs = fcvPartial != VIS;
            }
            if (o.use_hom && !RImplementation.HOM.visible(vis))
                continue;
            for (dxRender_Visual* child : static_cast<FHierrarhyVisual*>(job.visual)->children)
                m_cull_jobs_next.push_back({ child, mask, leafs });
            expanded = true;
        }
        m_cull_jobs.swap(m_cull_jobs_next);
        if (!expanded)
            break;
    }

    const size_t count = m_cull_jobs.size();
    if (count < 4)
    {
        for (const cull_job& job : m_cull_jobs)
        {
            if (job.leafs)
                add_leafs_static(job.visual);
            else
                add_static(job.visual, view, job.planes);
        }
        return;
    }

    if (m_cull_lists.size() < count)
        m_cull_lists.resize(count);
    for (size_t i = 0; i < count; ++i)
        m_cull_lists[i].clear();

    xr_parallel_for(TaskRange<size_t>(0, count), [&](const TaskRange<size_t>& range)
    {
        for (size_t i = range.begin(); i != range.end(); ++i)
        {
            const cull_job& job = m_cull_jobs[i];
            tl_cull_out = &m_cull_lists[i];
            if (job.leafs)
                add_leafs_static(job.visual);
            else
                add_static(job.visual, view, job.planes);
            tl_cull_out = nullptr;
        }
    });

    for (size_t i = 0; i < count; ++i)
    {
        for (const cull_rec& rec : m_cull_lists[i])
        {
            if (rec.lod)
                mapLOD.insert_anyway(rec.distance, _LodItem({ rec.ssa, rec.visual }));
            else
                insert_static(rec.visual);
        }
    }
}

void R_dsgraph_structure::add_static(dxRender_Visual* pVisual, const CFrustum& view, u32 planes)
{
    ZoneScoped;

    vis_data& vis = pVisual->vis;

    // Check frustum visibility and calculate distance to visual's center
    const EFC_Visible VIS = view.testSAABB(vis.sphere.P, vis.sphere.R, vis.box.data(), planes);
    if (fcvNone == VIS)
        return;

    if (o.use_hom && !RImplementation.HOM.visible(vis))
        return;

    // If we get here visual is visible or partially visible
    switch (pVisual->Type)
    {
    case MT_PARTICLE_GROUP:
    {
        // Xottab_DUTY: for dynamic objects we need matrix,
        // which is nullptr, when we use add_Static
        Log("Dynamic particles added via static procedure. Please, contact Xottab_DUTY and tell him about the issue.");
        NODEFAULT;

        // Add all children, doesn't perform any tests
        /*PS::CParticleGroup* pG = (PS::CParticleGroup*)pVisual;
        for (auto& it : pG->items)
        {
            PS::CParticleGroup::SItem& I = it;
            if (fcvPartial == VIS)
            {
                if (I._effect)
                    add_Dynamic(I._effect, planes);
                for (auto& pit : I._children_related)
                    add_Dynamic(pit, planes);
                for (auto& pit : I._children_free)
                    add_Dynamic(pit, planes);
            }
            else
            {
                if (I._effect)
                    add_leafs_Dynamic(I._effect);
                for (auto& pit : I._children_related)
                    add_leafs_Dynamic(pit);
                for (auto& pit : I._children_free)
                    add_leafs_Dynamic(pit);
            }
        }*/
    }
    break;
    case MT_HIERRARHY:
    {
        // Add all children
        FHierrarhyVisual* pV = (FHierrarhyVisual*)pVisual;
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_static(i, view, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_SKELETON_ANIM:
    case MT_SKELETON_RIGID:
    {
        // Add all children, doesn't perform any tests
        CKinematics* pV = (CKinematics*)pVisual;
        pV->CalculateBones(TRUE);
        if (fcvPartial == VIS)
        {
            for (auto& i : pV->children)
                add_static(i, view, planes);
        }
        else
        {
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_LOD:
    {
        FLOD* pV = (FLOD*)pVisual;
        float D;
        float ssa = CalcSSA(D, pV->vis.sphere.P, pV);
        ssa *= pV->lod_factor;
        if (ssa < r_ssaLOD_A && !is_sun_smap()) // тень всегда от самой модели, не от её плоского LOD
        {
            if (ssa < r_ssaDISCARD)
                return;
            if (tl_cull_out)
                tl_cull_out->push_back({ pVisual, D, ssa, 1 });
#if RENDER == R_R1
            else if (o.phase == CRender::PHASE_POINT || o.phase == CRender::PHASE_SPOT)
                ; // плоская модель дерева уже в списке: лампа клала её ещё раз, и она рисовалась дважды
#endif
            else
                mapLOD.insert_anyway(D, _LodItem({ ssa, pVisual }));
        }
        if (ssa > r_ssaLOD_B || is_shadow_phase())
        {
            // Add all children, perform tests
            for (auto& i : pV->children)
                add_leafs_static(i);
        }
    }
    break;
    case MT_TREE_ST:
    case MT_TREE_PM:
    {
        // General type of visual
        insert_static(pVisual);
    }
        return;
    default:
    {
        // General type of visual
        insert_static(pVisual);
    }
    break;
    }
}

void R_dsgraph_structure::load(const xr_vector<CSector::level_sector_data_t>& sectors_data,
    const xr_vector<CPortal::level_portal_data_t>& portals_data)
{
    ZoneScoped;

    const auto portals_count = portals_data.size();
    const auto sectors_count = sectors_data.size();

    Sectors.resize(sectors_count);
    Portals.resize(portals_count);

    for (u32 idx = 0; idx < portals_count; ++idx)
    {
        auto* portal = xr_new<CPortal>();
        Portals[idx] = portal;
    }

    for (u32 idx = 0; idx < sectors_count; ++idx)
    {
        auto* sector = xr_new<CSector>();

        sector->unique_id = static_cast<IRender_Sector::sector_id_t>(idx);
        sector->setup(sectors_data[idx], Portals);
        Sectors[idx] = sector;
    }

    for (u32 idx = 0; idx < portals_count; ++idx)
    {
        auto* portal = static_cast<CPortal*>(Portals[idx]);

        portal->setup(portals_data[idx], Sectors);
    }
}

void R_dsgraph_structure::unload()
{
    for (auto* sector : Sectors)
        xr_delete(sector);
    Sectors.clear();

    for (auto* portal : Portals)
        xr_delete(portal);
    Portals.clear();
}


// sub-space rendering - main procedure
void R_dsgraph_structure::build_subspace()
{
    ZoneScoped;

    marker++; // !!! critical here

    if (o.precise_portals && RImplementation.rmPortals)
    {
        // Check if camera is too near to some portal - if so force DualRender
        Fvector box_radius;
        box_radius.set(o.query_box_side, o.query_box_side, o.query_box_side);
        Sectors_xrc.box_query(CDB::OPT_FULL_TEST, RImplementation.rmPortals, o.view_pos, box_radius);
        for (size_t K = 0; K < Sectors_xrc.r_count(); K++)
        {
            CPortal* pPortal = Portals[RImplementation.rmPortals->get_tris()[Sectors_xrc.r_begin()[K].id].dummy];
            pPortal->bDualRender = TRUE;
        }
    }

    if (o.is_main_pass && (o.sector_id == IRender_Sector::INVALID_SECTOR_ID))
    {
        if (g_pGameLevel)
            g_pGameLevel->pHUD->Render_Last(context_id);
        return;
    }

#if defined(XR_PLATFORM_ANDROID) || RENDER == R_R1
    // Источник света, заново поставленный на учёт посреди кадра (поток ИИ
    // включил или переставил фонарь сталкера), до уточнения сектора --
    // без сектора. Обходить нечего: пропуск вместо разыменования.
    if (o.sector_id == IRender_Sector::INVALID_SECTOR_ID || o.sector_id >= Sectors.size())
        return;
#endif
    // Traverse sector/portal structure
    PortalTraverser.traverse(Sectors[o.sector_id], o.view_frustum, o.view_pos, o.xform, o.portal_traverse_flags);

    // Плоскости камеры -- уже после обхода: сам портал может быть за спиной, а свет через него -- в кадре.
    if (o.camera_frustum)
    {
        for (CSector* sector : PortalTraverser.r_sectors)
        {
            for (CFrustum& view : sector->r_frustums)
            {
                if (view.p_count + o.camera_frustum->p_count > FRUSTUM_MAXPLANES)
                    continue;
                for (size_t i = 0; i < o.camera_frustum->p_count; ++i)
                {
                    Fplane plane = o.camera_frustum->planes[i];
                    view._add(plane);
                }
            }
        }
    }

    // Determine visibility for static geometry hierarchy
#if 0
    static xr_vector<Task*> static_geo_tasks;
    static_geo_tasks.resize(PortalTraverser.r_sectors.size());
#endif

    if (psDeviceFlags.test(rsDrawStatic))
    {
        for (u32 s_it = 0; s_it < PortalTraverser.r_sectors.size(); s_it++)
        {
            CSector* sector = PortalTraverser.r_sectors[s_it];
            dxRender_Visual* root = sector->root();
            //VERIFY(root->getType() == MT_HIERRARHY);

            const auto &children = static_cast<FHierrarhyVisual*>(root)->children;

            for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
            {
#if 0
                const auto traverse_children = [&, this](const TaskRange<size_t>& range)
                {
                    for (size_t id = range.cbegin(); id != range.cend(); ++id)
                    {
                        const auto& view = sector->r_frustums[v_it];
                        add_static(children[id], view, view.getMask());
                    }
                };

                if (o.mt_calculate) // NOTE: this code doesn't work until visuals maps are separated by worker ID.
                {
                    static_geo_tasks[s_it] = &xr_parallel_for(TaskRange<size_t>(0, children.size()), false, traverse_children);
                }
                else
                {
                    traverse_children(TaskRange<size_t>(0, children.size()));
                }
#else
                const auto& view = sector->r_frustums[v_it];
                if (o.is_main_pass)
                    add_static_mt(root, view, view.getMask());
                else
                    add_static(root, view, view.getMask());
#endif
            }
        }
    }

    const bool collect_dynamic_any = (o.spatial_types != 0) && psDeviceFlags.test(rsDrawDynamic);

    if (collect_dynamic_any)
    {
        // Traverse object database
        g_pGamePersistent->SpatialSpace.q_frustum(lstRenderables, o.spatial_traverse_flags, o.spatial_types, o.view_frustum);

        if (o.spatial_traverse_flags & ISpatial_DB::O_ORDERED) // this should be inside of query functions
        {
            // Exact sorting order (front-to-back)
            std::sort(lstRenderables.begin(), lstRenderables.end(), [&](ISpatial* s1, ISpatial* s2)
                {
                    const float d1 = s1->GetSpatialData().sphere.P.distance_to_sqr(o.view_pos);
                    const float d2 = s2->GetSpatialData().sphere.P.distance_to_sqr(o.view_pos);
                    return d1 < d2;
                });
        }

        u32 uID_LTRACK = 0xffffffff;
        if (o.is_main_pass) // temporary
        {
            if (o.phase == CRender::PHASE_NORMAL)
            {
                RImplementation.uLastLTRACK++;
                if (!lstRenderables.empty())
                    uID_LTRACK = RImplementation.uLastLTRACK % lstRenderables.size();

                // update light-vis for current entity / actor
                IGameObject* O = g_pGameLevel->CurrentViewEntity();
                if (O)
                {
                    CROS_impl* R = (CROS_impl*)O->ROS();
                    if (R)
                        R->update(O);
                }
            }
        }

        const bool collect_lights = o.spatial_types & STYPE_LIGHTSOURCE;

        // Determine visibility for dynamic part of scene
        for (u32 o_it = 0; o_it < lstRenderables.size(); o_it++)
        {
            ISpatial* spatial = lstRenderables[o_it];
#if defined(XR_PLATFORM_ANDROID)
            // Сектор ищется двумя лучами по уровню, а spatial_updatesector принимает его, только если у объекта стоит
            // STYPEFLAG_INVALIDSECTOR (объект сдвинулся) -- иначе результат выбрасывается. Лучи -- только тогда (22.10:
            // 7% главного потока у Скадовска уходило на сектора неподвижных предметов). Результат тот же. Сектор
            // «не найден» ищется заново каждый кадр, как прежде: флаг снимается и при неудаче, и без этого герой (а с
            // ним оружие в руках) выпадал из отрисовки после загрузки, пока не сдвинется.
            if (o.is_main_pass && ((spatial->GetSpatialData().type & STYPEFLAG_INVALIDSECTOR) ||
                spatial->GetSpatialData().sector_id == IRender_Sector::INVALID_SECTOR_ID))
#else
            if (o.is_main_pass)
#endif
            {
                const auto& entity_pos = spatial->spatial_sector_point();
                const auto sector_id = detect_sector(entity_pos);
#if defined(XR_PLATFORM_ANDROID)
                // без флага spatial_updatesector результат выбрасывает (флаг снят прошлой неудачной попыткой)
                spatial->GetSpatialData().type |= STYPEFLAG_INVALIDSECTOR;
#endif
                spatial->spatial_updatesector(sector_id);
            }
            else if (is_sun_smap() && (spatial->GetSpatialData().type & STYPEFLAG_INVALIDSECTOR))
            {
                // Проход солнца идёт до основного, и кастер за спиной камеры основной обход не тронет вовсе.
                spatial->spatial_updatesector(detect_sector(spatial->spatial_sector_point()));
            }
            const auto& data = spatial->GetSpatialData();
            const auto& [type, sphere, sector_id] = std::tuple(data.type, data.sphere, data.sector_id);
            if (sector_id == IRender_Sector::INVALID_SECTOR_ID)
                continue; // disassociated from S/P structure
#if defined(XR_PLATFORM_ANDROID) || RENDER == R_R1
            // Номер сектора у объекта может не иметь отношения к этому уровню (объект остался с прежнего уровня или его
            // запись переписывается потоком ИИ посреди кадра): Sectors[sector_id] читал мимо массива. Вылет бетатестера
            // 1.11 (ТЧ 1.0006.001, realme RMX3301, SIGSEGV в build_subspace из render_sun::calculate на рабочем потоке:
            // ldr x25, [Sectors.data(), sector_id, lsl 3]). Такой объект пропускаем -- как «без сектора».
            if (sector_id >= Sectors.size())
            {
                static std::atomic_bool reported{ false };
                if (!reported.exchange(true))
                    Msg("! build_subspace: у объекта сектор %u вне уровня (секторов %zu) -- объект пропущен",
                        u32(sector_id), Sectors.size());
                continue;
            }
#endif
            auto* sector = Sectors[sector_id];

            if (collect_lights && (type & STYPE_LIGHTSOURCE))
            {
                // lightsource
                light* L = (light*)spatial->dcast_Light();
                VERIFY(L);
                float lod = L->get_LOD();
                if (lod > EPS_L)
                {
                    // TODO: check for HOM flag
                    vis_data& vis = L->get_homdata();
                    if (RImplementation.HOM.visible(vis))
                        RImplementation.Lights.add_light(L);
                }
                continue;
            }

            if (PortalTraverser.i_marker != sector->r_marker)
                continue; // inactive (untouched) sector
            for (u32 v_it = 0; v_it < sector->r_frustums.size(); v_it++)
            {
                const CFrustum& view = sector->r_frustums[v_it];
                if (!view.testSphere_dirty(spatial->GetSpatialData().sphere.P, spatial->GetSpatialData().sphere.R))
                    continue;

                if (o.is_main_pass)
                {
                    if (type & STYPE_RENDERABLE)
                    {
                        // renderable
                        IRenderable* renderable = spatial->dcast_Renderable();
                        VERIFY(renderable);

                        // Occlusion
                        //	casting is faster then using getVis method
                        vis_data& v_orig = ((dxRender_Visual*)renderable->GetRenderData().visual)->vis;
                        vis_data v_copy = v_orig;
                        v_copy.box.xform(renderable->GetRenderData().xform);
                        BOOL bVisible = RImplementation.HOM.visible(v_copy);
                        memcpy(v_orig.marker, v_copy.marker, sizeof(v_copy.marker));
                        v_orig.accept_frame = v_copy.accept_frame;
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
                        renderable->renderable_Render(context_id, renderable);
                    }
                    break; // exit loop on frustums
                }
                else
                {
                    // renderable
                    IRenderable* renderable = spatial->dcast_Renderable();
                    if (nullptr == renderable)
                        continue; // unknown, but renderable object (r1_glow???)

#if RENDER == R_R1
                    // Зеркалу нужен свет предмета (apply_object), теням -- нет. Дальше радиуса луж подвижное в них не видно.
                    if (RImplementation.r1p_refl_pass)
                    {
                        if (o.view_pos.distance_to_xz(sphere.P) - sphere.R < ps_r1p_wet_dist)
                            renderable->renderable_Render(context_id, renderable);
                        break;
                    }
#endif
                    renderable->renderable_Render(context_id, nullptr);
#if RENDER == R_R1
                    break; // сектор виден через несколько порталов: дверь ложилась в проход лампы столько же раз, и свет складывался
#endif
                }
            }
        }

        if (g_pGameLevel)
        {
            // Actor Shadow (Sun + Light)
#if RENDER == R_R1
            const bool actor_shadow = is_shadow_phase() && o.spatial_types; // без подвижных -- неподвижный слой теней R1P
#else
            const bool actor_shadow = is_shadow_phase();
#endif
            if (actor_shadow && ps_r__common_flags.test(RFLAG_ACTOR_SHADOW))
            {
                do
                {
                    IGameObject* viewEntity = g_pGameLevel->CurrentViewEntity();
                    if (viewEntity == nullptr)
                        break;
                    const auto& entity_pos = viewEntity->spatial_sector_point();
                    // Сектор ищем лучом, только если объект сдвинулся (иначе spatial_updatesector его не берёт): было ~9% кадра в людных местах (24.10).
#if defined(XR_PLATFORM_ANDROID)
                    if (viewEntity->GetSpatialData().sector_id == IRender_Sector::INVALID_SECTOR_ID)
                        viewEntity->GetSpatialData().type |= STYPEFLAG_INVALIDSECTOR;
#endif
                    if (viewEntity->GetSpatialData().type & STYPEFLAG_INVALIDSECTOR)
                        viewEntity->spatial_updatesector(detect_sector(entity_pos));
                    const auto sector_id = viewEntity->GetSpatialData().sector_id;
                    if (sector_id == IRender_Sector::INVALID_SECTOR_ID)
                        break; // disassociated from S/P structure
#if defined(XR_PLATFORM_ANDROID) || RENDER == R_R1
                    if (sector_id >= Sectors.size())
                        break; // сектор не с этого уровня (см. выше)
#endif
                    CSector* sector = Sectors[sector_id];
                    if (PortalTraverser.i_marker != sector->r_marker)
                        break; // inactive (untouched) sector
                    for (const CFrustum& view : sector->r_frustums)
                    {
                        if (!view.testSphere_dirty(
                            viewEntity->GetSpatialData().sphere.P, viewEntity->GetSpatialData().sphere.R))
                            continue;

                        // renderable
                        g_pGameLevel->pHUD->Render_First(context_id);
                    }
                } while (0);
            }

            if (o.is_main_pass)
                g_pGameLevel->pHUD->Render_Last(context_id);
        }
    }

#if 0
    // wait for static geo collecting to be done.
    for (auto* task : static_geo_tasks)
    {
        if (task)
            TaskScheduler->Wait(*task);
    }
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
