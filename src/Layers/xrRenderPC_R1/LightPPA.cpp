// LightPPA.cpp: implementation of the CLightPPA class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#include "LightPPA.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/blenders/blender_light.h"
#include "xrEngine/CustomHUD.h"
#include "xrMaterialSystem/GameMtlLib.h"

namespace xray::render::RENDER_NAMESPACE
{

const u32 MAX_POLYGONS = 1024 * 8;
const float MAX_DISTANCE = 50.f;
const float SSM_near_plane = .1f;
const float SSM_tex_size = 32.f;

//////////////////////////////////////////////////////////////////////////
// binders for lighting
//////////////////////////////////////////////////////////////////////////
void cl_light_PR::setup(CBackend& cmd_list, R_constant* C)
{
    // NOTE: an actual context id is required here. However, we have only main context
    // in R1 so it is safe to go with `eRDSG_MAIN`.
    auto& dsgraph = RImplementation.get_imm_context();

    Fvector& P = RImplementation.r1_dlight_light->position;
    float R = RImplementation.r1_dlight_light->range;
    if (dsgraph.o.phase == CRender::PHASE_POINT)
        RCache.set_c(C, P.x, P.y, P.z, .5f / R);
    else
        RCache.set_c(C, P.x, P.y, P.z, 1.f / R);
}
void cl_light_C::setup(CBackend& cmd_list, R_constant* constant)
{
    Fcolor color = RImplementation.r1_dlight_light->color;
    color.mul_rgb(RImplementation.r1_dlight_scale);
    // w -- запас отсева треугольников вне света (r1_dynlight_io.h): 1 -- отсев работает.
#if defined(XR_PLATFORM_ANDROID)
    RCache.set_c(constant, color.r, color.g, color.b, ps_r1_light_cull ? 1.f : 1000.f);
#else
    RCache.set_c(constant, color.r, color.g, color.b, 1.f);
#endif
}
void cl_light_XFORM::setup(CBackend& cmd_list, R_constant* C) { RCache.set_c(C, RImplementation.r1_dlight_tcgen); }
//////////////////////////////////////////////////////////////////////////
/*
IC void mk_vertex                   (CLightR_Vertex& D, Fvector& P, Fvector& N, Fvector& C, float r2)
{
    D.P.set (P);
    D.N.set (P);
    D.u0    = (P.x-C.x)/r2+.5f;
    D.v0    = (P.z-C.z)/r2+.5f;
    D.u1    = (P.y-C.y)/r2+.5f;
    D.v1    =.5f;
}

void CLightR_Manager::render_point  ()
{
    // Implementation banned / non-working ?
    // return;

    // World/View/Projection
    float _43                    = Device.mProject._43;
    Device.mProject._43         -= 0.001f;
    RCache.set_xform_world      (Fidentity);
    RCache.set_xform_project    (Device.mProject);

    RImplementation.r1_dlight_light     = selected_point.front();
    RCache.set_Shader                   (hShader);
    for (xr_vector<light*>::iterator it=selected_point.begin(); it!=selected_point.end(); it++)
    {
        //      2. Set global light-params to be used by shading
        RImplementation.r1_dlight_light     = *it;
        light&  PPL                         = *(*it);

        // Culling
        if (PPL.range<0.05f)                                                        continue;
        if (PPL.color.magnitude_sqr_rgb()<EPS)                                      continue;
        float   alpha       = Device.vCameraPosition.distance_to(PPL.position)/MAX_DISTANCE;
        if (alpha>=1)                                                               continue;
        if (!RImplementation.ViewBase.testSphere_dirty (PPL.position,PPL.range))    continue;

        // Calculations and rendering
        Device.Statistic->RenderDUMP_Lights.Begin();
        Fcolor              factor;
        factor.mul_rgba     (PPL.color,(1-alpha));
        RCache.set_c        (hPPAcolor,factor.r,factor.g,factor.b,1);
        {
            // Build bbox
            float               size_f  = PPL.range+EPS_L;
            Fvector             size;
            size.set            (size_f,size_f,size_f);

            // Query collision DB (Select polygons)
            xrc.box_options     (0);
            xrc.box_query       (g_pGameLevel->ObjectSpace.GetStaticModel(),PPL.position,size);
            u32 triCount        = xrc.r_count   ();
            if  (0==triCount)   return;
            CDB::TRI* tris      = g_pGameLevel->ObjectSpace.GetStaticTris();
            Fvector* verts      = g_pGameLevel->ObjectSpace.GetStaticVerts();

            // Lock
            RCache.set_Geometry     (hGeom);
            u32 triLock             = _min(256u,triCount);
            u32 vOffset;
            CLightR_Vertex* VB      = (CLightR_Vertex*)RImplementation.Vertex.Lock(triLock*3,hGeom->vb_stride,vOffset);

            // Cull and triangulate polygons
            Fvector cam     = Device.vCameraPosition;
            float   r2      = PPL.range*2;
            u32     actual  = 0;
            for (u32 t=0; t<triCount; t++)
            {
                CDB::TRI&   T   = tris  [xrc.r_begin()[t].id];

                Fvector V1      = verts[T.verts[0]];
                Fvector V2      = verts[T.verts[1]];
                Fvector V3      = verts[T.verts[2]];
                Fplane  Poly;   Poly.build(V1,V2,V3);

                // Test for poly facing away from light or camera
                if (Poly.classify(PPL.position)<0)  continue;
                if (Poly.classify(cam)<0)           continue;

                // Triangulation and UV0/UV1
                mk_vertex(*VB,V1,Poly.n,PPL.position,r2);   VB++;
                mk_vertex(*VB,V2,Poly.n,PPL.position,r2);   VB++;
                mk_vertex(*VB,V3,Poly.n,PPL.position,r2);   VB++;
                actual++;

                if (actual>=triLock)
                {
                    RImplementation.Vertex.Unlock        (actual*3,hGeom->vb_stride);
                    if (actual) RCache.Render   (D3DPT_TRIANGLELIST,vOffset,actual);
                    actual                      = 0;
                    triLock                     = _min(256u,triCount-t);
                    VB                          =
(CLightR_Vertex*)RImplementation.Vertex.Lock(triLock*3,hGeom->vb_stride,vOffset);
                }
            }

            // Unlock and render
            RImplementation.Vertex.Unlock        (actual*3,hGeom->vb_stride);
            if (actual) RCache.Render   (D3DPT_TRIANGLELIST,vOffset,actual);
        }
        Device.Statistic->RenderDUMP_Lights.End ();
    }

    // Projection
    Device.mProject._43 = _43;
    RCache.set_xform_project    (Device.mProject);
}
*/

#if defined(XR_PLATFORM_ANDROID)
// Прямоугольник экрана, который может осветить источник: проекция объёма света -- куба вокруг точечного
// источника или пирамиды прожектора (8 вершин, у прожектора четыре сходятся в источнике). Дополнительный проход
// света закрашивал каждый пиксель каждого освещаемого объекта (крупные куски земли -- целиком), хотя свет доходит
// лишь до этого прямоугольника. Часть объёма за камерой отрезается ближней плоскостью: проекция выпуклого тела --
// это проекции его вершин и точек пересечения рёбер с плоскостью (берём все пары вершин -- лишние лежат внутри).
// 1 -- прямоугольник в out, -1 -- источник целиком вне экрана.
static int r1_light_scissor(const Fvector (&P)[8], Irect& out)
{
    const Fmatrix& M = Device.mFullTransform;
    constexpr float W0 = 0.05f; // ближе ближней плоскости камеры: видимых пикселей там нет
    float x0 = flt_max, y0 = flt_max, x1 = -flt_max, y1 = -flt_max;
    Fvector Q[8]; // x, y, w до деления
    for (u32 i = 0; i < 8; ++i)
        Q[i].set(P[i].x * M._11 + P[i].y * M._21 + P[i].z * M._31 + M._41,
            P[i].x * M._12 + P[i].y * M._22 + P[i].z * M._32 + M._42,
            P[i].x * M._14 + P[i].y * M._24 + P[i].z * M._34 + M._44);
    const auto add = [&](float x, float y, float w) {
        x /= w;
        y /= w;
        x0 = std::min(x0, x); x1 = std::max(x1, x);
        y0 = std::min(y0, y); y1 = std::max(y1, y);
    };
    for (u32 i = 0; i < 8; ++i)
    {
        if (Q[i].z >= W0)
            add(Q[i].x, Q[i].y, Q[i].z);
        for (u32 k = i + 1; k < 8; ++k)
            if ((Q[i].z < W0) != (Q[k].z < W0))
            {
                const float t = (W0 - Q[i].z) / (Q[k].z - Q[i].z);
                add(Q[i].x + (Q[k].x - Q[i].x) * t, Q[i].y + (Q[k].y - Q[i].y) * t, W0);
            }
    }
    if (x0 > x1 || x1 < -1.f || x0 > 1.f || y1 < -1.f || y0 > 1.f)
        return -1;
    x0 = std::max(x0, -1.f); x1 = std::min(x1, 1.f);
    y0 = std::max(y0, -1.f); y1 = std::min(y1, 1.f);
    if (ps_r1_dlight_scissor == 2)
    {
        const float t = y0;
        y0 = -y1;
        y1 = -t;
    }
    // В пикселях цели мира: при «Разрешении рендеринга» меньше 100% она меньше экрана (21.10).
    const float W = float(RImplementation.Target->get_width(RCache)), H = float(RImplementation.Target->get_height(RCache));
    out.left = iFloor((x0 * 0.5f + 0.5f) * W);
    out.right = iCeil((x1 * 0.5f + 0.5f) * W);
    out.top = iFloor((0.5f - y1 * 0.5f) * H);
    out.bottom = iCeil((0.5f - y0 * 0.5f) * H);
    // Ножницы слоя Vulkan отражают y по высоте экрана (SetScissor): для цели меньше экрана -- поправка.
    const int dy = int(Device.dwHeight) - int(H);
    out.top += dy;
    out.bottom += dy;
    return out.right > out.left && out.bottom > out.top ? 1 : -1;
}

static void r1_light_box(const Fvector& C, float R, Fvector (&P)[8])
{
    for (u32 i = 0; i < 8; ++i)
        P[i].set(C.x + ((i & 1) ? R : -R), C.y + ((i & 2) ? R : -R), C.z + ((i & 4) ? R : -R));
}
#endif

// Лампа под потолком или на стене светит полушарием: всё, что целиком за этой стеной, под ней не перерисовывается. Стена --
// это пять лучей в одну сторону (прямой и четыре рядом), упёршихся в непрозрачное не дальше 0,6 м: абажур или труба так
// не проходят. Только для ламп, простоявших секунду на месте; одна лампа за кадр.
Fbox CLightR_Manager::r1p_walls(light& L)
{
    constexpr float REACH = 0.6f, SIDE = 0.7f, MARGIN = 0.4f;
    if (L.r1p_reach_pos.distance_to_sqr(L.position) > _sqr(0.02f))
    {
        L.r1p_reach_pos = L.position;
        L.r1p_reach_time = Device.fTimeGlobal;
        L.r1p_reach_ready = false;
        L.r1p_reach.set(-flt_max, -flt_max, -flt_max, flt_max, flt_max, flt_max);
    }
    static u32 last_frame = 0;
    if (!L.r1p_reach_ready && ps_r1p && g_pGameLevel && Device.fTimeGlobal - L.r1p_reach_time > 1.f && last_frame != Device.dwFrame)
    {
        last_frame = Device.dwFrame;
        L.r1p_reach_ready = true;
        CDB::TRI* tris = g_pGameLevel->ObjectSpace.GetStaticTris();
        for (u32 side = 0; side < 6; ++side)
        {
            const u32 axis = side / 2;
            Fvector dir{ 0.f, 0.f, 0.f };
            dir[axis] = side & 1 ? 1.f : -1.f;
            float depth = 0.f;
            bool wall = true;
            for (int ray = 0; ray < 5 && wall; ++ray)
            {
                Fvector from = L.position;
                if (ray)
                {
                    from[(axis + 1) % 3] += ray & 1 ? SIDE : -SIDE;
                    from[(axis + 2) % 3] += ray & 2 ? SIDE : -SIDE;
                }
                collide::rq_result hit;
                wall = g_pGameLevel->ObjectSpace.RayPick(from, dir, REACH, collide::rqtStatic, hit, nullptr) && hit.element >= 0;
                if (!wall)
                    break;
                const SGameMtl* material = GMLib.GetMaterialByIdx(tris[hit.element].material);
                wall = !material || material->fVisTransparencyFactor < 0.1f; // стекло и сетка свет пропускают
                depth = std::max(depth, hit.range);
            }
            if (wall)
                (side & 1 ? L.r1p_reach.vMax : L.r1p_reach.vMin)[axis] = (depth + MARGIN) * dir[axis];
        }
    }
    Fbox box;
    for (u32 axis = 0; axis < 3; ++axis)
    {
        box.vMin[axis] = L.position[axis] + (ps_r1p_lamp_walls ? std::max(L.r1p_reach.vMin[axis], -L.range) : -L.range);
        box.vMax[axis] = L.position[axis] + (ps_r1p_lamp_walls ? std::min(L.r1p_reach.vMax[axis], L.range) : L.range);
    }
    return box;
}

// vk_profile: раз в 300 кадров -- что перерисовала каждая лампа.
static u32 s_lamp_calls, s_lamp_polys;
static u32 r1p_wall_count(const light& L)
{
    u32 count = 0;
    for (u32 axis = 0; axis < 3; ++axis)
        count += (L.r1p_reach.vMin[axis] > -flt_max) + (L.r1p_reach.vMax[axis] < flt_max);
    return count;
}
static void r1p_lamp_cost(const light& L, u32 priority)
{
#if defined(USE_VK)
    if (g_vk_profile && ps_r1p && priority == 0 && Device.dwFrame % 300 == 0)
        Msg("* R1P лампа: %s%s, %.0f м, дальность %.1f, цвет %.2f %.2f %.2f, доля %.2f, стен %u -- отрисовок %u, треугольников %u",
            L.flags.type == IRender_Light::POINT ? "точка" : "прожектор", L.flags.bShadow ? " с тенью" : "",
            Device.vCameraPosition.distance_to(L.position), L.range, L.color.r, L.color.g, L.color.b, L.r1p_fade, r1p_wall_count(L),
            u32(RCache.stat.render.calls) - s_lamp_calls, u32(RCache.stat.render.polys) - s_lamp_polys);
#endif
}
static void r1p_lamp_cost_start()
{
    s_lamp_calls = RCache.stat.render.calls;
    s_lamp_polys = RCache.stat.render.polys;
}

void CLightR_Manager::render_point(u32 _priority)
{
    auto &dsgraph = RImplementation.get_imm_context();

    // for each light
    Fvector lc_COP = Device.vCameraPosition;
    float lc_limit = ps_r1_dlights_clip;
    for (xr_vector<light*>::iterator it = selected_point.begin(); it != selected_point.end(); ++it)
    {
        light* L = *it;
        VERIFY(L->spatial.sector_id != IRender_Sector::INVALID_SECTOR_ID && _valid(L->range));

        // 0. Dimm & Clip
        float lc_dist = lc_COP.distance_to(L->spatial.sphere.P) - L->spatial.sphere.R;
        float lc_scale = 1 - lc_dist / lc_limit;
        if (lc_scale < EPS)
            continue;
        if (L->range < 0.01f)
            continue;

#if defined(XR_PLATFORM_ANDROID)
        Irect l_scissor{};
        Fvector l_volume[8];
        r1_light_box(L->position, L->range, l_volume);
        const int l_scissor_kind = ps_r1_dlight_scissor ? r1_light_scissor(l_volume, l_scissor) : 0;
        if (l_scissor_kind < 0)
            continue; // свет не попадает на экран
#endif
        RImplementation.BasicStats.Lights.Begin();
        r1p_lamp_cost_start();

        // 1. Calculate light frustum
        Fvector L_dir, L_up, L_right, L_pos;
        Fmatrix L_view, L_project, L_combine;
        L_dir.set(0, -1, 0);
        L_up.set(0, 0, 1);
        L_right.crossproduct(L_up, L_dir);
        L_right.normalize();
        L_up.crossproduct(L_dir, L_right);
        L_up.normalize();
        float _camrange = 300.f;
        L_pos.set(L->position);
        // L_pos.y  +=  _camrange;
        L_view.build_camera_dir(L_pos, L_dir, L_up);
        L_project.build_projection(deg2rad(2.f), 1.f, _camrange - L->range, _camrange + L->range);
        L_combine.mul(L_project, L_view);

        // 2. Calculate matrix for TC-gen
        float fTexelOffs = (.5f / SSM_tex_size);
        float fRange = 1.f / L->range;
        float fBias = 0.f;
        Fmatrix m_TexelAdjust = {0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, fRange, 0.0f,
            0.5f + fTexelOffs, 0.5f + fTexelOffs, fBias, 1.0f};
        Fmatrix L_texgen;
        L_texgen.mul(m_TexelAdjust, L_combine);

        // 2. Set global light-params to be used by shading
        RImplementation.r1_dlight_light = L;
        RImplementation.r1_dlight_scale = clampr(lc_scale, 0.f, 1.f) * (ps_r1p ? L->r1p_fade : 1.f);
        RImplementation.r1_dlight_tcgen = L_texgen;

        // Матрица выше -- пирамида в 2 градуса вниз от лампы: предметы сбоку в неё не попадали и света не получали.
        // У R1P отбор -- по кубу вокруг источника.
        if (ps_r1p)
        {
            L_pos.mad(L->position, L_dir, -L->range);
            L_view.build_camera_dir(L_pos, L_dir, L_up);
            L_project.build_projection_ortho(2.f * L->range, 2.f * L->range, 0.f, 2.f * L->range);
            L_combine.mul(L_project, L_view);
            L_pos.set(L->position);
        }

        // 3. Calculate visibility for light + build soring tree
        VERIFY(L->spatial.sector_id != IRender_Sector::INVALID_SECTOR_ID);
        if (_priority == 1)
            dsgraph.r_pmask(false, true);

#if defined(XR_PLATFORM_ANDROID)
        // См. build_subspace: сектор может сброситься потоком ИИ посреди кадра.
        const auto l_sector = L->spatial.sector_id;
        if (l_sector == IRender_Sector::INVALID_SECTOR_ID || l_sector >= dsgraph.Sectors.size())
        {
            if (_priority == 1)
                dsgraph.r_pmask(true, true);
            RImplementation.BasicStats.Lights.End();
            continue;
        }
        dsgraph.o.sector_id = l_sector;
#else
        dsgraph.o.sector_id = L->spatial.sector_id;
#endif
        dsgraph.o.view_pos = L_pos;
        dsgraph.o.xform = L_combine;
        dsgraph.o.view_frustum.CreateFromMatrix(L_combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));
        dsgraph.o.precise_portals = true;
        dsgraph.o.camera_frustum = ps_r1p ? &RImplementation.ViewBase : nullptr;

        dsgraph.o.light_volume.set(L->position, ps_r1p ? L->range : 0.f);
        dsgraph.o.light_box = r1p_walls(*L);
        RImplementation.r1p_cut.begin(*L);
        dsgraph.build_subspace();
        dsgraph.o.camera_frustum = nullptr;
        dsgraph.o.light_volume.R = 0.f;

        if (_priority == 1)
            dsgraph.r_pmask(true, true);

        // 4. Analyze if HUD intersects light volume
        BOOL bHUD = FALSE;
        CFrustum F;
        F.CreateFromMatrix(L_combine, FRUSTUM_P_ALL);
        bHUD = F.testSphere_dirty(Device.vCameraPosition, 2.f);

        // 5. Dump sorting tree
        RCache.set_Constants((R_constant_table*)nullptr);
        if (bHUD && _priority == 0)
            g_pGameLevel->pHUD->Render_Last(dsgraph.context_id);
#if defined(XR_PLATFORM_ANDROID)
        // Оружие в руках рисуется ниже своей очередью, без ножниц: миру они годятся и вблизи источника.
        const bool l_use_scissor = l_scissor_kind > 0 && (ps_r1_light_cull || !bHUD);
        if (l_use_scissor)
            RCache.set_Scissor(&l_scissor);
#endif
        dsgraph.render_graph(_priority);
        RImplementation.r1p_cut.end();
#if defined(XR_PLATFORM_ANDROID)
        if (l_use_scissor)
            RCache.set_Scissor(nullptr);
#endif
        if (bHUD && _priority == 0)
            dsgraph.render_hud();
        r1p_lamp_cost(*L, _priority);

        RImplementation.BasicStats.Lights.End();
    }
    // ??? grass ???
}

// Фонарик игрока -- прожектор у самой камеры. Рисовать под ним всё ещё раз -- 3-4 мс кадра на Adreno 610; вместо этого
// предметы его сектора берут шейдер «мир + фонарик» (fl_*), а render_spot их пропускает. Модели, оружие, листва и соседние
// секторы -- прежним путём. Матрицы те же, что в render_spot.
void CRender::r1_spot_pick()
{
    r1_spot.on = r1_spot.sector = r1_spot.dynamic = r1_spot.hud = false;
    r1_spot.count = r1_spot.models = 0;
#if defined(USE_VK)
    if (!ps_r1_spot_merge || ps_r1p || o.ffp || !ps_r1_flags.test(R1FLAG_DLIGHTS))
        return;
    static xr_vector<ISpatial*> found;
    found.clear();
    g_pGamePersistent->SpatialSpace.q_sphere(found, 0, STYPE_LIGHTSOURCE, Device.vCameraPosition, 1.f);
    auto& dsgraph = get_imm_context();
    light* best = nullptr;
    float best_dist = 1.5f;
    for (ISpatial* spatial : found)
    {
        light* L = (light*)spatial->dcast_Light();
        if (!L || L->flags.type != IRender_Light::SPOT || L->flags.bStatic || L->range < 0.1f)
            continue;
        const float dist = L->position.distance_to(Device.vCameraPosition);
        if (dist >= best_dist || !ViewBase.testSphere_dirty(L->spatial.sphere.P, L->spatial.sphere.R))
            continue;
        best = L;
        best_dist = dist;
    }
    if (!best)
        return;
    if (best->spatial.type & STYPEFLAG_INVALIDSECTOR)
        best->spatial_updatesector(dsgraph.detect_sector(best->spatial_sector_point()));
    if (best->spatial.sector_id == IRender_Sector::INVALID_SECTOR_ID || best->spatial.sector_id >= dsgraph.Sectors.size())
        return;
    const float scale = 1 - (Device.vCameraPosition.distance_to(best->spatial.sphere.P) - best->spatial.sphere.R) / ps_r1_dlights_clip;
    if (scale < EPS)
        return;

    Fvector dir, up, right;
    Fmatrix view, project, combine;
    dir.set(best->direction);
    dir.normalize();
    up.set(0, 1, 0);
    if (_abs(up.dotproduct(dir)) > .99f)
        up.set(0, 0, 1);
    right.crossproduct(up, dir);
    right.normalize();
    up.crossproduct(dir, right);
    up.normalize();
    view.build_camera_dir(best->position, dir, up);
    project.build_projection(best->cone, 1.f, SSM_near_plane, best->range + EPS_S);
    combine.mul(project, view);
    const float texel = .5f / SSM_tex_size;
    Fmatrix adjust = {0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 1.f / best->range, 0.0f,
        0.5f + texel, 0.5f + texel, 0.f, 1.0f};
    r1_spot.tcgen.mul(adjust, combine);
    r1_spot.frustum.CreateFromMatrix(combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));
    CFrustum hud_test; // то же условие, что для рук в render_spot
    hud_test.CreateFromMatrix(combine, FRUSTUM_P_ALL);
    r1_spot.hud = hud_test.testSphere_dirty(Device.vCameraPosition, 2.f);
    r1_spot.scale = clampr(scale, 0.f, 1.f);
    r1_spot.L = best;
    r1_spot.on = true;
#endif
}

void CLightR_Manager::render_spot(u32 _priority)
{
    auto& dsgraph = RImplementation.get_imm_context();

    // for each light
    //  Msg ("l=%d",selected_spot.size());
    Fvector lc_COP = Device.vCameraPosition;
    float lc_limit = ps_r1_dlights_clip;

    for (xr_vector<light*>::iterator it = selected_spot.begin(); it != selected_spot.end(); ++it)
    {
        light* L = *it;

        // 0. Dimm & Clip
        float lc_dist = lc_COP.distance_to(L->spatial.sphere.P) - L->spatial.sphere.R;
        float lc_scale = 1 - lc_dist / lc_limit;
        if (lc_scale < EPS)
            continue;

#if defined(XR_PLATFORM_ANDROID)
        Irect l_scissor{};
        Fvector l_volume[8];
        if (ps_r1_light_cull)
        {
            // Пирамида прожектора: направление и угол -- как у матрицы проекции ниже, край -- с малым запасом.
            Fvector d, u, r;
            d.set(L->direction);
            d.normalize();
            u.set(0, 1, 0);
            if (_abs(u.dotproduct(d)) > .99f)
                u.set(0, 0, 1);
            r.crossproduct(u, d);
            r.normalize();
            u.crossproduct(d, r);
            u.normalize();
            const float far_dist = L->range * 1.01f + EPS_S, h = far_dist * tanf(L->cone * .5f) * 1.01f;
            for (u32 i = 0; i < 4; ++i)
            {
                l_volume[i].set(L->position);
                l_volume[i + 4].mad(L->position, d, far_dist);
                l_volume[i + 4].mad(r, (i & 1) ? h : -h);
                l_volume[i + 4].mad(u, (i & 2) ? h : -h);
            }
        }
        else
            r1_light_box(L->spatial.sphere.P, L->spatial.sphere.R, l_volume);
        const int l_scissor_kind = ps_r1_dlight_scissor ? r1_light_scissor(l_volume, l_scissor) : 0;
        if (l_scissor_kind < 0)
            continue; // свет не попадает на экран
#endif
        RImplementation.BasicStats.Lights.Begin();
        r1p_lamp_cost_start();

        // 1. Calculate light frustum
        Fvector L_dir, L_up, L_right, L_pos;
        Fmatrix L_view, L_project, L_combine;
        L_dir.set(L->direction);
        L_dir.normalize();
        L_up.set(0, 1, 0);
        if (_abs(L_up.dotproduct(L_dir)) > .99f)
            L_up.set(0, 0, 1);
        L_right.crossproduct(L_up, L_dir);
        L_right.normalize();
        L_up.crossproduct(L_dir, L_right);
        L_up.normalize();
        L_pos.set(L->position);
        L_view.build_camera_dir(L_pos, L_dir, L_up);
        L_project.build_projection(L->cone, 1.f, SSM_near_plane, L->range + EPS_S);
        L_combine.mul(L_project, L_view);

        // 2. Calculate matrix for TC-gen
        float fTexelOffs = (.5f / SSM_tex_size);
        float fRange = 1.f / L->range;
        float fBias = 0.f;
        Fmatrix m_TexelAdjust = {0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, fRange, 0.0f,
            0.5f + fTexelOffs, 0.5f + fTexelOffs, fBias, 1.0f};
        Fmatrix L_texgen;
        L_texgen.mul(m_TexelAdjust, L_combine);

        // 2. Set global light-params to be used by shading
        RImplementation.r1_dlight_light = L;
        RImplementation.r1_dlight_scale = clampr(lc_scale, 0.f, 1.f) * (ps_r1p ? L->r1p_fade : 1.f);
        RImplementation.r1_dlight_tcgen = L_texgen;

        // 3. Calculate visibility for light + build soring tree
        VERIFY(L->spatial.sector_id != IRender_Sector::INVALID_SECTOR_ID);
        if (_priority == 1)
            dsgraph.r_pmask(false, true);

#if defined(XR_PLATFORM_ANDROID)
        // См. build_subspace: сектор может сброситься потоком ИИ посреди кадра.
        const auto l_sector = L->spatial.sector_id;
        if (l_sector == IRender_Sector::INVALID_SECTOR_ID || l_sector >= dsgraph.Sectors.size())
        {
            if (_priority == 1)
                dsgraph.r_pmask(true, true);
            RImplementation.BasicStats.Lights.End();
            continue;
        }
        dsgraph.o.sector_id = l_sector;
#else
        dsgraph.o.sector_id = L->spatial.sector_id;
#endif
        dsgraph.o.view_pos = L_pos;
        dsgraph.o.xform = L_combine;
        dsgraph.o.view_frustum.CreateFromMatrix(L_combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));
        dsgraph.o.precise_portals = true;
        dsgraph.o.camera_frustum = ps_r1p ? &RImplementation.ViewBase : nullptr;

        dsgraph.o.light_volume.set(L->position, ps_r1p ? L->range : 0.f);
        dsgraph.o.light_box = r1p_walls(*L);
        RImplementation.r1p_cut.begin(*L);
        dsgraph.build_subspace();
        dsgraph.o.camera_frustum = nullptr;
        dsgraph.o.light_volume.R = 0.f;

        if (_priority == 1)
            dsgraph.r_pmask(true, true);

        // 4. Analyze if HUD intersects light volume
        BOOL bHUD = FALSE;
        CFrustum F;
        F.CreateFromMatrix(L_combine, FRUSTUM_P_ALL);
        bHUD = F.testSphere_dirty(Device.vCameraPosition, 2.f);
        // if (bHUD) Msg ("HUD");

        // 4. Dump sorting tree
        //RCache.set_ClipPlanes(true,  &L_combine);
        RCache.set_Constants((R_constant_table*)nullptr);
        if (bHUD && _priority == 0)
            g_pGameLevel->pHUD->Render_Last(dsgraph.context_id);
#if defined(XR_PLATFORM_ANDROID)
        // Оружие в руках рисуется ниже своей очередью, без ножниц: миру они годятся и вблизи источника.
        const bool l_use_scissor = l_scissor_kind > 0 && (ps_r1_light_cull || !bHUD);
        if (l_use_scissor)
            RCache.set_Scissor(&l_scissor);
#endif
        dsgraph.render_graph(_priority);
        RImplementation.r1p_cut.end();
#if defined(XR_PLATFORM_ANDROID)
        if (l_use_scissor)
            RCache.set_Scissor(nullptr);
#endif
        if (bHUD && _priority == 0)
            dsgraph.render_hud();
        r1p_lamp_cost(*L, _priority);
        //RCache.set_ClipPlanes(false, &L_combine);

        RImplementation.BasicStats.Lights.End();
    }
    // ??? grass ???l
}

void CLightR_Manager::render_ffp()
{
    // Projection
    const float _43 = Device.mProject._43;
    Device.mProject._43 -= 0.001f;
    RCache.set_xform_project(Device.mProject);

    RCache.set_Shader(hShader);
    for (light* light : selected_spot)
        render_ffp_light(*light);
    for (light* light : selected_point)
        render_ffp_light(*light);

    // Projection
    Device.mProject._43 = _43;
    RCache.set_xform_project(Device.mProject);
}

void CLightR_Manager::render_ffp_light(const light& L)
{
    // Culling
    if (L.range < 0.05f)
        return;
    if (L.color.magnitude_sqr_rgb() < EPS)
        return;

    const float alpha = Device.vCameraPosition.distance_to(L.position) / MAX_DISTANCE;
    if (alpha >= 1)
        return;
    if (!RImplementation.ViewBase.testSphere_dirty(L.position, L.range))
        return;

    // Calculations and rendering
    Fcolor factor;
    factor.mul_rgba(L.color, 1 - alpha);
    RCache.SetTextureFactor(factor.get());

    // Build bbox
    Fvector size;
    size.set(L.range + EPS_L, L.range + EPS_L, L.range + EPS_L);

    // Query collision DB (Select polygons)
    CDB::MODEL* DB = g_pGameLevel->ObjectSpace.GetStaticModel();

    XRC.box_query(0, DB, L.position, size);
    const u32 triCount = static_cast<u32>(XRC.r_count());
    if (0 == triCount)
        return;

    RImplementation.BasicStats.Lights.Begin();

    const CDB::TRI* tris = g_pGameLevel->ObjectSpace.GetStaticTris();
    const Fvector* VERTS = DB->get_verts();

    const auto mk_vertex = [](CLightR_Vertex& D, const Fvector& P, const Fvector& /*N*/, const Fvector& C, const float r2)
    {
        D.P.set(P);
        D.N.set(P); // P use instead of N. Why?
        D.u0 = (P.x - C.x) / r2 + .5f;
        D.v0 = (P.z - C.z) / r2 + .5f;
        D.u1 = (P.y - C.y) / r2 + .5f;
        D.v1 = .5f;
    };

    // Lock
    RCache.set_Geometry(hGeom);
    u32 triLock = _min(256u, triCount);
    u32 vOffset;
    CLightR_Vertex* VB = (CLightR_Vertex*)RImplementation.Vertex.Lock(triLock * 3, hGeom->vb_stride, vOffset);

    // Cull and triangulate polygons
    const Fvector cam = Device.vCameraPosition;
    const float r2 = L.range * 2;

    u32 actual = 0;
    for (u32 t = 0; t < triCount; t++)
    {
        const CDB::TRI& T = tris[XRC.r_begin()[t].id];

        const auto& V1 = VERTS[T.verts[0]];
        const auto& V2 = VERTS[T.verts[1]];
        const auto& V3 = VERTS[T.verts[2]];
        Fplane Poly;
        Poly.build(V1, V2, V3);

        // Test for poly facing away from light or camera
        if (Poly.classify(L.position) < 0)
            continue;
        if (Poly.classify(cam) < 0)
            continue;

        // Triangulation and UV0/UV1
        mk_vertex(*VB, V1, Poly.n, L.position, r2);
        VB++;
        mk_vertex(*VB, V2, Poly.n, L.position, r2);
        VB++;
        mk_vertex(*VB, V3, Poly.n, L.position, r2);
        VB++;
        actual++;

        if (actual >= triLock)
        {
            RImplementation.Vertex.Unlock(actual * 3, hGeom->vb_stride);
            if (actual)
                RCache.Render(D3DPT_TRIANGLELIST, vOffset, actual);
            actual = 0;
            triLock = _min(256u, triCount - t);
            VB = (CLightR_Vertex*)RImplementation.Vertex.Lock(triLock * 3, hGeom->vb_stride, vOffset);
        }
    }

    // Unlock and render
    RImplementation.Vertex.Unlock(actual * 3, hGeom->vb_stride);
    if (actual)
        RCache.Render(D3DPT_TRIANGLELIST, vOffset, actual);

    RImplementation.BasicStats.Lights.End();
}

// Каждая лампа заново рисует всё, что освещает: в лагере с десятком фонарей это половина кадра. Остаются ps_r1p_lamps
// самых заметных (яркость на видимый размер), остальные гаснут за треть секунды, а не пропадают разом.
void CLightR_Manager::r1p_budget()
{
    static xr_vector<std::pair<float, light*>> order;
    order.clear();
    const u32 frame = Device.dwFrame;
    for (auto* list : { &selected_spot, &selected_point })
        for (light* L : *list)
        {
            const float dist = std::max(Device.vCameraPosition.distance_to(L->position) - 0.5f * L->range, 1.f);
            const float bright = std::max({ L->color.r, L->color.g, L->color.b });
            const bool shown = L->r1p_fade_frame + 2 >= frame && L->r1p_fade > 0.5f;
            order.emplace_back(bright * _sqr(L->range / dist) * (shown ? 1.25f : 1.f), L);
        }
    const size_t limit = ps_r1p_lamps ? size_t(ps_r1p_lamps) : order.size();
    if (order.size() > limit)
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    for (size_t i = 0; i < order.size(); ++i)
    {
        light* L = order[i].second;
        const float goal = i < limit ? 1.f : 0.f;
        if (L->r1p_fade_frame + 2 < frame)
            L->r1p_fade = goal; // только появилась (вспышка выстрела, включённый фонарь): без задержки
        else
        {
            const float step = Device.fTimeDelta * 3.f;
            L->r1p_fade = goal > L->r1p_fade ? std::min(L->r1p_fade + step, goal) : std::max(L->r1p_fade - step, goal);
        }
        L->r1p_fade_frame = frame;
    }
    const auto off = [](const light* L) { return L->r1p_fade <= 0.01f; };
    selected_spot.erase(std::remove_if(selected_spot.begin(), selected_spot.end(), off), selected_spot.end());
    selected_point.erase(std::remove_if(selected_point.begin(), selected_point.end(), off), selected_point.end());
}

void CLightR_Manager::grass_lamps() { RImplementation.r1_grass.collect(selected_spot, selected_point); }

void CLightR_Manager::render(u32 _priority)
{
    if (ps_r1p && _priority == 0 && r1p_collected != Device.dwFrame)
        r1p_budget();
    if (RImplementation.o.ffp)
    {
        if (ps_r1_flags.test(R1FLAG_DLIGHTS))
            render_ffp();

        if (_priority == 1)
        {
            selected_spot.clear();
            selected_point.clear();
        }
        return;
    }

    auto& dsgraph = RImplementation.get_imm_context();

    if (r1p_collected == Device.dwFrame)
    {
        render_r1p(_priority);
        return;
    }
    trim_lite();

    if (selected_spot.size())
    {
        dsgraph.o.phase = CRender::PHASE_SPOT;
        render_spot(_priority);

        if (_priority == 1)
            selected_spot.clear();
    }
    if (selected_point.size())
    {
        dsgraph.o.phase = CRender::PHASE_POINT;
        render_point(_priority);

        if (_priority == 1)
            selected_point.clear();
    }
}

void CLightR_Manager::trim_lite()
{
#if defined(XR_PLATFORM_ANDROID)
    // «Для слабых устройств» (4.10): динамический свет -- самая дорогая часть кадра R1 (каждый свет заново
    // рисует освещаемую геометрию): оставляем ближайшие три прожектора и два точечных источника.
    if (ps_vk_lite)
    {
        const Fvector cam = Device.vCameraPosition;
        const auto closer = [&](light* a, light* b) {
            // По положению источника, а не центру шара: у спота (фонарь игрока) центр шара далеко впереди, и фонарь
            // проигрывал любой лампе рядом, то есть пропадал.
            return cam.distance_to_sqr(a->position) < cam.distance_to_sqr(b->position);
        };
        const size_t max_spot = ps_vk_lite > 1 ? 1 : 3, max_point = ps_vk_lite > 1 ? 1 : 2;
        if (selected_spot.size() > max_spot)
        {
            std::sort(selected_spot.begin(), selected_spot.end(), closer);
            selected_spot.resize(max_spot);
        }
        if (selected_point.size() > max_point)
        {
            std::sort(selected_point.begin(), selected_point.end(), closer);
            selected_point.resize(max_point);
        }
    }
#endif
}

// ---- R1P: лампы вместе с предметом
// Раньше каждая лампа дважды за кадр обходила уровень и рисовала освещённое поверх ещё раз. Теперь обход один, до
// отрисовки мира. Он помечает предметы номерами ламп, и шейдер мира складывает их свет сам (r1p_lamps в common.h): рельеф,
// текстуры и влага точки считаются один раз на все лампы. Отдельный проход остаётся тому, что так не положить:
// прозрачному, вырезанному, рукам с оружием, крупным кускам уровня под маленькой лампой -- и пока конвейер собирается.

// Пирамида, матрица проектора и прямоугольник на экране -- как в render_point и render_spot. false -- света в кадре нет.
bool CLightR_Manager::setup_r1p(light& L, r1p_job& job) const
{
    const bool point = L.flags.type == IRender_Light::POINT;
    const float dist = Device.vCameraPosition.distance_to(L.spatial.sphere.P) - L.spatial.sphere.R;
    const float scale = 1.f - dist / ps_r1_dlights_clip;
    if (scale < EPS || L.range < 0.01f)
        return false;

    Fvector dir, up, right;
    if (point)
    {
        dir.set(0.f, -1.f, 0.f);
        up.set(0.f, 0.f, 1.f);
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

#if defined(XR_PLATFORM_ANDROID)
    auto& volume = job.volume;
    if (point)
        r1_light_box(L.position, L.range, volume);
    else if (ps_r1_light_cull)
    {
        const float far_dist = L.range * 1.01f + EPS_S, h = far_dist * tanf(L.cone * .5f) * 1.01f;
        for (u32 i = 0; i < 4; ++i)
        {
            volume[i].set(L.position);
            volume[i + 4].mad(L.position, dir, far_dist);
            volume[i + 4].mad(right, (i & 1) ? h : -h);
            volume[i + 4].mad(up, (i & 2) ? h : -h);
        }
    }
    else
        r1_light_box(L.spatial.sphere.P, L.spatial.sphere.R, volume);
    Irect unused;
    if (ps_r1_dlight_scissor && r1_light_scissor(volume, unused) < 0)
        return false;
#endif

    Fmatrix view, project;
    Fvector from = L.position;
    if (point) // куб вокруг источника
    {
        from.mad(L.position, dir, -L.range);
        project.build_projection_ortho(2.f * L.range, 2.f * L.range, 0.f, 2.f * L.range);
    }
    else
        project.build_projection(L.cone, 1.f, SSM_near_plane, L.range + EPS_S);
    view.build_camera_dir(from, dir, up);
    job.combine.mul(project, view);

    const float texel = .5f / SSM_tex_size;
    const Fmatrix adjust = { 0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 1.f / L.range, 0.0f,
        0.5f + texel, 0.5f + texel, 0.f, 1.0f };
    job.tcgen.mul(adjust, job.combine);

    CFrustum near_camera;
    near_camera.CreateFromMatrix(job.combine, FRUSTUM_P_ALL);
    job.hud = near_camera.testSphere_dirty(Device.vCameraPosition, 2.f);
    job.scale = clampr(scale, 0.f, 1.f) * L.r1p_fade;
    job.L = &L;
    return true;
}

void CLightR_Manager::collect_r1p()
{
    auto& lit = RImplementation.r1p_lit;
    r1p_collected = 0;
    r1p_jobs.clear();
    lit.items.clear();
    lit.xforms.clear();
    lit.count = lit.spot_count = lit.spot_mask = 0;
    ++lit.id;
    if (!ps_r1p || RImplementation.o.ffp || RImplementation.r1_in_scope_view)
        return;

    ZoneScoped;
    r1p_collected = Device.dwFrame;
    r1p_budget();
    trim_lite();

    auto& dsgraph = RImplementation.get_imm_context();
    const bool use_hom = dsgraph.o.use_hom;
    RImplementation.o.vis_intersect = TRUE;
    dsgraph.o.use_hom = true;
    dsgraph.r_pmask(true, true);
    lit.collecting = true;
    for (auto* list : { &selected_spot, &selected_point })
    {
        for (light* L : *list)
        {
            r1p_job job{};
            // Сектор может сброситься потоком ИИ посреди кадра (см. build_subspace).
            const auto sector = L->spatial.sector_id;
            if (sector == IRender_Sector::INVALID_SECTOR_ID || sector >= dsgraph.Sectors.size() || !setup_r1p(*L, job))
                continue;
            const bool point = L->flags.type == IRender_Light::POINT;
            if (ps_r1p_lamps_merge && lit.count < lit.LAMPS && (point || lit.spot_count < lit.SPOTS))
            {
                job.bit = u8(1u << lit.count);
                Fvector4* data = lit.data + lit.count * 5;
                data[0].set(L->position.x, L->position.y, L->position.z, (point ? .5f : 1.f) / L->range);
                data[1].set(L->color.r * job.scale, L->color.g * job.scale, L->color.b * job.scale,
                    point ? 0.f : float(lit.spot_count + 1));
                RImplementation.r1_dlight_light = L;
                const auto* slot = RImplementation.r1p_current_light_slot();
                if (slot)
                {
                    data[2] = slot->params;
                    data[3] = slot->depth;
                    data[4].set(slot->pos.x, slot->pos.y, slot->pos.z, 0.f);
                }
                else
                    data[2].set(0.f, 0.f, 0.f, 0.f);
                if (!point)
                {
                    const auto column = [](const Fmatrix& m, u32 c) { return Fvector4{ m.m[0][c], m.m[1][c], m.m[2][c], m.m[3][c] }; };
                    const Fmatrix& shadow = slot ? slot->matrix : Fidentity;
                    Fvector4* rows = lit.spots + lit.spot_count * 7;
                    for (u32 c = 0; c < 4; ++c)
                        rows[c] = column(job.tcgen, c);
                    rows[4] = column(shadow, 0);
                    rows[5] = column(shadow, 1);
                    rows[6] = column(shadow, 3);
                    lit.spot_mask |= job.bit;
                    ++lit.spot_count;
                }
                ++lit.count;
            }

            dsgraph.o.phase = point ? CRender::PHASE_POINT : CRender::PHASE_SPOT;
            dsgraph.o.sector_id = sector;
            dsgraph.o.view_pos = L->position;
            dsgraph.o.xform = job.combine;
            dsgraph.o.view_frustum.CreateFromMatrix(job.combine, FRUSTUM_P_ALL & (~FRUSTUM_P_NEAR));
            dsgraph.o.precise_portals = true;
            dsgraph.o.camera_frustum = &RImplementation.ViewBase;
            dsgraph.o.light_volume.set(L->position, L->range);
            dsgraph.o.light_box = r1p_walls(*L);
            RImplementation.r1p_cut.begin(*L);
            lit.bit = job.bit;
            lit.range = L->range;
            job.first = u32(lit.items.size());
            dsgraph.build_subspace();
            job.count = u32(lit.items.size()) - job.first;
            RImplementation.r1p_cut.end();
            dsgraph.o.camera_frustum = nullptr;
            dsgraph.o.light_volume.R = 0.f;
            if (job.count || job.hud)
                r1p_jobs.push_back(job);
        }
    }
    lit.collecting = false;
    dsgraph.o.phase = CRender::PHASE_NORMAL;
    dsgraph.o.use_hom = use_hom;
    RImplementation.o.vis_intersect = FALSE;
}

// Что не легло вместе с предметом. Списки те же: второго обхода нет.
void CLightR_Manager::render_r1p(u32 _priority)
{
    auto& dsgraph = RImplementation.get_imm_context();
    auto& lit = RImplementation.r1p_lit;
    for (const r1p_job& job : r1p_jobs)
    {
        light* L = job.L;
        const bool hud = job.hud && _priority == 0;
        const auto left = [&](const auto& item)
        {
            const dxRender_Visual& V = *item.visual;
            return !(job.bit && V.r1p_lamp_id == lit.id && (V.r1p_lamp_done & job.bit));
        };
        const auto first = lit.items.begin() + job.first, last = first + job.count;
        if (!hud && std::none_of(first, last, left))
            continue;

        RImplementation.BasicStats.Lights.Begin();
        r1p_lamp_cost_start();
        dsgraph.o.phase = L->flags.type == IRender_Light::POINT ? CRender::PHASE_POINT : CRender::PHASE_SPOT;
        RImplementation.r1_dlight_light = L;
        RImplementation.r1_dlight_scale = job.scale;
        RImplementation.r1_dlight_tcgen = job.tcgen;

        if (_priority == 1)
            dsgraph.r_pmask(false, true);
        RImplementation.r1p_cut.begin(*L);
        dsgraph.marker++;
        for (auto it = first; it != last; ++it)
        {
            if (!left(*it))
                continue;
            if (it->xform < 0)
            {
                dsgraph.insert_static(it->visual);
                continue;
            }
            Fmatrix& xform = lit.xforms[it->xform];
            Fvector center;
            xform.transform_tiny(center, it->visual->vis.sphere.P);
            dsgraph.insert_dynamic(nullptr, it->visual, xform, center);
        }
        if (_priority == 1)
            dsgraph.r_pmask(true, true);

        RCache.set_Constants((R_constant_table*)nullptr);
        if (hud)
            g_pGameLevel->pHUD->Render_Last(dsgraph.context_id);
#if defined(XR_PLATFORM_ANDROID)
        // Оружие в руках рисуется ниже своей очередью, без ножниц: миру они годятся и вблизи источника.
        Irect scissor{};
        const bool use_scissor = ps_r1_dlight_scissor && (ps_r1_light_cull || !job.hud) && r1_light_scissor(job.volume, scissor) > 0;
        if (use_scissor)
            RCache.set_Scissor(&scissor);
#endif
        dsgraph.render_graph(_priority);
        RImplementation.r1p_cut.end();
#if defined(XR_PLATFORM_ANDROID)
        if (use_scissor)
            RCache.set_Scissor(nullptr);
#endif
        if (hud)
            dsgraph.render_hud();
        r1p_lamp_cost(*L, _priority);
        RImplementation.BasicStats.Lights.End();
    }

    if (_priority == 1)
    {
        r1p_collected = 0;
        r1p_jobs.clear();
        selected_spot.clear();
        selected_point.clear();
    }
}

static void r1p_set_rows(CBackend& cmd_list, R_constant* C, const Fvector4* rows, u32 count)
{
    if (!count)
        return;
    cmd_list.set_ca(C, 0, rows[0]);
#if defined(USE_VK)
    cmd_list.set_ca_rows(C, 1, rows + 1, count - 1); // одним куском
#else
    for (u32 i = 1; i < count; ++i)
        cmd_list.set_ca(C, i, rows[i]);
#endif
}
void cl_r1p_lamp_data::setup(CBackend& cmd_list, R_constant* C)
{
    r1p_set_rows(cmd_list, C, RImplementation.r1p_lit.data, RImplementation.r1p_lit.count * 5);
}
void cl_r1p_lamp_spots::setup(CBackend& cmd_list, R_constant* C)
{
    r1p_set_rows(cmd_list, C, RImplementation.r1p_lit.spots, RImplementation.r1p_lit.spot_count * 7);
}

// Проход ламп, который складывает ровно то же, что r1p_lamps.
static bool r1p_mergeable(const dxRender_Visual& V, u32 element)
{
#if defined(USE_VK)
    const Shader& S = *V.shader;
    const ShaderElement* lamp = S.E[element]._get();
    if (!lamp || lamp->passes.size() != 1 || lamp->flags.bStrictB2F || !lamp->passes[0])
        return false;
    for (const u32 base : { SE_R1_NORMAL_HQ, SE_R1_NORMAL_LQ })
    {
        const ShaderElement* E = S.E[base]._get();
        if (!E || E->passes.size() != 1 || E->flags.bStrictB2F)
            return false;
    }
    const pcstr name = pass_program_name(*lamp->passes[0]);
    return strstr(name, "add_point") || strstr(name, "add_spot");
#else
    return false;
#endif
}

void CRender::add_r1p_lit(dxRender_Visual* visual, const Fmatrix* xform)
{
    auto& lit = r1p_lit;
    const u32 element = get_imm_context().o.phase == PHASE_POINT ? SE_R1_LPOINT : SE_R1_LSPOT;
    if (!light_element(*visual->shader, element))
        return;
    if (visual->r1p_lamp_id != lit.id)
    {
        visual->r1p_lamp_id = lit.id;
        visual->r1p_lamp_mask = visual->r1p_lamp_done = 0;
    }
    // Лампа мала рядом с куском уровня: шейдер считал бы её на каждой точке куска, отдельный проход -- только там, где свет.
    if (lit.bit && visual->vis.sphere.R < lit.range * 2.f && r1p_mergeable(*visual, element))
        visual->r1p_lamp_mask |= lit.bit;
    int matrix = -1;
    if (xform)
    {
        matrix = int(lit.xforms.size());
        lit.xforms.push_back(*xform);
    }
    lit.items.push_back({ visual, matrix });
}

void CRender::begin_r1p_lit(CBackend& cmd_list, const dxRender_Visual& visual)
{
#if defined(USE_VK)
    r1p_lit.picked = 0;
    if (!r1p_lit.drawing || visual.r1p_lamp_id != r1p_lit.id || !visual.r1p_lamp_mask || !cmd_list.hemi.c_r1p_lamps)
        return;
    u32 ids = 0, bits = 0, taken = 0;
    for (u32 i = 0; i < r1p_lit.count && taken < r1p_lit.PER_DRAW; ++i)
    {
        if (!(visual.r1p_lamp_mask & (1u << i)))
            continue;
        ids = ids * 16 + i + 1;
        bits |= r1p_lit.spot_mask & (1u << i) ? 512 : 256;
        r1p_lit.picked |= 1u << i;
        ++taken;
    }
    cmd_list.set_c(cmd_list.hemi.c_r1p_lamps, float(ids), 0.f, 0.f, 0.f);
    g_vk_r1p_lamps = bits;
#endif
}

void CRender::end_r1p_lit(dxRender_Visual& visual)
{
#if defined(USE_VK)
    if (r1p_lit.picked && g_vk_r1p_lamps)
        visual.r1p_lamp_done |= u8(r1p_lit.picked);
    g_vk_r1p_lamps = 0;
#endif
}

void CLightR_Manager::add(light* L)
{
    if (L->range < 0.1f)
        return;
    if (L->spatial.sector_id == IRender_Sector::INVALID_SECTOR_ID)
        return;
    if (IRender_Light::POINT == L->flags.type)
    {
        // PPA
        selected_point.push_back(L);
    }
    else
    {
        // spot/flash
        selected_spot.push_back(L);
    }
    VERIFY(L->spatial.sector_id != IRender_Sector::INVALID_SECTOR_ID);
}

// XXX stats: add to statistics
CLightR_Manager::CLightR_Manager() : xrc("LightR_Manager")
{
    if (RImplementation.o.ffp)
    {
        hGeom.create(D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX2, RImplementation.Vertex.Buffer(), 0);

        static constexpr pcstr shader = "effects\\light";
        static constexpr pcstr textures = "effects\\light,effects\\light";

        hShader.create(shader, textures);
        if (!hShader)
        {
            CBlender_LIGHT blender;
            hShader.create(&blender, shader, textures);
        }
    }
}

CLightR_Manager::~CLightR_Manager() {}
} // namespace xray::render::RENDER_NAMESPACE
