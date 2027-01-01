#include "stdafx.h"
#include "Layers/xrRender/DetailManager.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"
#include "Layers/xrRender/BufferUtils.h"

namespace xray::render::RENDER_NAMESPACE
{
namespace detail_manager
{
extern const int quant;
//extern const int c_hdr;
}

void CDetailManager::hw_Load_Shaders()
{
    // Create shader to access constant storage
    ref_shader S;
    S.create("details" DELIMITER "set");

    // A shader that failed to compile leaves its element or its constant table
    // empty, and reading through that is a null dereference with nothing in the
    // log to say why -- which is exactly how a broken detail shader used to
    // present itself: a bare SIGSEGV at the end of level loading. Say what is
    // missing instead; the compiler's own errors are already in the log above.
    R_ASSERT2(S && S->E[0] && S->E[1], "details" DELIMITER "set: shader did not compile");
    R_ASSERT2(!S->E[0]->passes.empty() && !S->E[1]->passes.empty(),
        "details" DELIMITER "set: shader has no passes");
    R_ASSERT2(S->E[0]->passes[0]->constants && S->E[1]->passes[0]->constants,
        "details" DELIMITER "set: shader has no constant table");

    R_constant_table& T0 = *S->E[0]->passes[0]->constants;
    R_constant_table& T1 = *S->E[1]->passes[0]->constants;
    hwc_consts = T0.get("consts");
    hwc_wave = T0.get("wave");
    hwc_wind = T0.get("dir2D");
    hwc_array = T0.get("array");
    hwc_s_consts = T1.get("consts");
    hwc_s_xform = T1.get("xform");
    hwc_s_array = T1.get("array");
}

void CDetailManager::hw_Render(CBackend& cmd_list)
{
    using namespace detail_manager;

    //float		tm_rot1		= (PI_MUL_2*Device.fTimeGlobal/swing_current.rot1);
    //float		tm_rot2		= (PI_MUL_2*Device.fTimeGlobal/swing_current.rot2);
    float tm_rot1 = m_time_rot_1;
    float tm_rot2 = m_time_rot_2;

    Fvector4 dir1, dir2;
    dir1.set(_sin(tm_rot1), 0, _cos(tm_rot1), 0).normalize().mul(swing_current.amp1);
    dir2.set(_sin(tm_rot2), 0, _cos(tm_rot2), 0).normalize().mul(swing_current.amp2);

    // Setup geometry and DMA
    cmd_list.set_Geometry(hw_Geom);

    // Wave0
    float scale = 1.f / float(quant);
    Fvector4 wave;
    Fvector4 consts;
    consts.set(scale, scale, ps_r__Detail_l_aniso, ps_r__Detail_l_ambient);
    //wave.set				(1.f/5.f,		1.f/7.f,	1.f/3.f,	Device.fTimeGlobal*swing_current.speed);
    wave.set(1.f / 5.f, 1.f / 7.f, 1.f / 3.f, m_time_pos);
    //RCache.set_c			(&*hwc_consts,	scale,		scale,		ps_r__Detail_l_aniso,	ps_r__Detail_l_ambient);				// consts
    //RCache.set_c			(&*hwc_wave,	wave.div(PI_MUL_2));	// wave
    //RCache.set_c			(&*hwc_wind,	dir1);																					// wind-dir
    //hw_Render_dump			(&*hwc_array,	1, 0, c_hdr );
    hw_Render_dump(cmd_list, consts, wave.div(PI_MUL_2), dir1, 1, 0);

    // Wave1
    //wave.set				(1.f/3.f,		1.f/7.f,	1.f/5.f,	Device.fTimeGlobal*swing_current.speed);
    wave.set(1.f / 3.f, 1.f / 7.f, 1.f / 5.f, m_time_pos);
    //RCache.set_c			(&*hwc_wave,	wave.div(PI_MUL_2));	// wave
    //RCache.set_c			(&*hwc_wind,	dir2);																					// wind-dir
    //hw_Render_dump			(&*hwc_array,	2, 0, c_hdr );
    hw_Render_dump(cmd_list, consts, wave.div(PI_MUL_2), dir2, 2, 0);

    // Still
    consts.set(scale, scale, scale, 1.f);
    //RCache.set_c			(&*hwc_s_consts,scale,		scale,		scale,				1.f);
    //RCache.set_c			(&*hwc_s_xform,	Device.mFullTransform);
    //hw_Render_dump			(&*hwc_s_array,	0, 1, c_hdr );
    hw_Render_dump(cmd_list, consts, wave.div(PI_MUL_2), dir2, 0, 1);
}

void CDetailManager::hw_Render_dump(CBackend& cmd_list, const Fvector4& consts, const Fvector4& wave, const Fvector4& wind, u32 var_id,
                                    u32 lod_id)
{
    static shared_str strConsts("consts");
    static shared_str strWave("wave");
    static shared_str strDir2D("dir2D");
    static shared_str strArray("array");
    static shared_str strXForm("xform");

    RImplementation.BasicStats.DetailCount = 0;

    // Matrices and offsets
    u32 vOffset = 0;
    u32 iOffset = 0;

    vis_list& list = m_visibles [var_id];

    const auto& desc = g_pGamePersistent->Environment().CurrentEnv;
    Fvector c_sun, c_ambient, c_hemi;
    c_sun.set(desc.sun_color.x, desc.sun_color.y, desc.sun_color.z);
    c_sun.mul(.5f);
#if RENDER == R_R1
    // Солнце ушло с места, под которое посчитана трава: вместо его видимости -- открытость неба (r1p_sun_baked в common.h).
    const float sun_moved = RImplementation.r1p_sun_path.x;
    c_sun.mul(RImplementation.r1p_sun_path.y);
    const auto sun_seen = [sun_moved](float sun, float hemi) {
        const float k = clampr((hemi - 0.12f) / 0.33f, 0.f, 1.f);
        return sun + (k * k * (3.f - 2.f * k) - sun) * sun_moved;
    };
#endif
    c_ambient.set(desc.ambient.x, desc.ambient.y, desc.ambient.z);
    c_hemi.set(desc.hemi_color.x, desc.hemi_color.y, desc.hemi_color.z);

    // Iterate
    for (u32 O = 0; O < objects.size(); O++)
    {
        CDetail& Object = *objects [O];
        xr_vector<SlotItemVec*>& vis = list [O];
        if (!vis.empty())
        {
            // Отсечение по пирамиде карты теней (m_render_cull): радиус -- сфера модели от её начала с запасом на
            // качание ветром (вершины уходят вбок не дальше амплитуды на высоту куста) и ещё 0.25 м.
            const float cull_amp = 1.f + 2.f * std::max(_abs(swing_current.amp1), _abs(swing_current.amp2));
            const float cull_r = (Object.bv_sphere.P.magnitude() + Object.bv_sphere.R) * cull_amp;
#if defined(USE_VK) && RENDER != R_R1
            // Ни одного слота в этой карте теней -- незачем и настраивать проход.
            bool any_slot = true;
            if (m_rows_valid && m_render_cull && O < m_clusters[var_id].size())
            {
                any_slot = false;
                for (const cull_cluster& cluster : m_clusters[var_id][O])
                {
                    const float reach = cluster.radius + cull_r * cluster.max_scale + 0.25f;
                    bool outside = false;
                    for (u32 p = 0; p < m_render_cull->p_count && !outside; ++p)
                        outside = m_render_cull->planes[p].classify(cluster.center) > reach;
                    if (!outside)
                    {
                        any_slot = true;
                        break;
                    }
                }
            }
            if (any_slot)
#endif
            for (u32 iPass = 0; iPass < Object.shader->E[lod_id]->passes.size(); ++iPass)
            {
                // Setup matrices + colors (and flush it as necessary)
                //RCache.set_Element				(Object.shader->E[lod_id]);
                cmd_list.set_Element(Object.shader->E[lod_id], iPass);
                cmd_list.apply_lmaterial();

                //	This could be cached in the corresponding consatant buffer
                //	as it is done for DX9
                cmd_list.set_c(strConsts, consts);
                cmd_list.set_c(strWave, wave);
                cmd_list.set_c(strDir2D, wind);
                cmd_list.set_c(strXForm, Device.mFullTransform);

                ref_constant constArray = cmd_list.get_c(strArray);
                VERIFY(constArray);

                //u32			c_base				= x_array->vs.index;
                //Fvector4*	c_storage			= RCache.get_ConstantCache_Vertex().get_array_f().access(c_base);
                // TODO: OGL: Implement a constants buffer.
                /*Fvector4*	c_storage=0;
                //	Map constants to memory directly
                {
                    void*	pVData;
                    RCache.get_ConstantDirect( strArray,
                        hw_BatchSize*sizeof(Fvector4)*4,
                        &pVData, 0, 0);
                    c_storage = (Fvector4*) pVData;
                }
                VERIFY(c_storage);*/

                u32 dwBatch = 0;
#if defined(USE_VK)
                Fvector4 rows[64 * 4];
                const auto flush_rows = [&]() { cmd_list.set_ca_rows(&*constArray, 0, rows, dwBatch * 4); };
#endif

#if defined(USE_VK)
                // Основной проход: строки уже собраны задачей расчёта травы (UpdateVisibleM). В картах теней с
                // отсечением по пирамиде набор экземпляров свой -- там прежний обход.
                if (m_rows_valid && !m_render_cull && O < m_rows[var_id].size())
                {
                    const xr_vector<Fvector4>& pre = m_rows[var_id][O];
                    const u32 total = u32(pre.size() / 4);
                    for (u32 at = 0; at < total; at += u32(hw_BatchSize))
                    {
                        dwBatch = std::min(u32(hw_BatchSize), total - at);
                        const Fvector4* src = pre.data() + size_t(at) * 4;
#if RENDER == R_R1
                        std::memcpy(rows, src, size_t(dwBatch) * 4 * sizeof(Fvector4));
                        for (u32 i = 0; i < dwBatch; ++i)
                        {
                            Fvector4& light = rows[i * 4 + 3];
                            const float sn = light.x, h = light.y;
                            Fvector C;
                            C.set(c_ambient);
                            C.mad(c_hemi, h);
                            C.mad(c_sun, sun_seen(sn, h));
                            light.set(C.x, C.y, C.z, 1.f);
                        }
                        src = rows;
#endif
                        cmd_list.set_ca_rows(&*constArray, 0, src, dwBatch * 4);
                        RImplementation.BasicStats.DetailCount += dwBatch;
                        const u32 dwCNT_verts = dwBatch * Object.number_vertices;
                        const u32 dwCNT_prims = dwBatch * Object.number_indices / 3;
                        cmd_list.Render(D3DPT_TRIANGLELIST, vOffset, 0, dwCNT_verts, iOffset, dwCNT_prims);
                        cmd_list.stat.r.s_details.add(dwCNT_verts);
                    }
                    continue;
                }
#if RENDER != R_R1
                // Карта теней: сначала слот целиком, потом кусты пограничных слотов. Набор кустов тот же, что у обхода ниже.
                if (m_rows_valid && m_render_cull && O < m_clusters[var_id].size())
                {
                    const Fvector4* pre = m_rows[var_id][O].data();
                    const Fvector4* cull_items = m_cull_items[var_id][O].data();
                    const u32 planes = u32(m_render_cull->p_count);
                    const u32 batch = u32(hw_BatchSize);
                    const auto draw = [&]()
                    {
                        flush_rows();
                        RImplementation.BasicStats.DetailCount += dwBatch;
                        const u32 verts = dwBatch * Object.number_vertices;
                        cmd_list.Render(D3DPT_TRIANGLELIST, vOffset, 0, verts, iOffset, dwBatch * Object.number_indices / 3);
                        cmd_list.stat.r.s_details.add(verts);
                        dwBatch = 0;
                    };
                    for (const cull_cluster& cluster : m_clusters[var_id][O])
                    {
                        const float reach = cluster.radius + cull_r * cluster.max_scale + 0.25f;
                        bool outside = false, inside = true;
                        for (u32 p = 0; p < planes; ++p)
                        {
                            const float d = m_render_cull->planes[p].classify(cluster.center);
                            if (d > reach)
                            {
                                outside = true;
                                break;
                            }
                            inside &= d + cluster.radius <= 0.25f;
                        }
                        if (outside)
                            continue;
                        if (inside)
                        {
                            for (u32 done = 0; done < cluster.count;)
                            {
                                const u32 take = std::min(cluster.count - done, batch - dwBatch);
                                std::memcpy(rows + dwBatch * 4, pre + size_t(cluster.first + done) * 4, size_t(take) * 4 * sizeof(Fvector4));
                                dwBatch += take;
                                done += take;
                                if (dwBatch == batch)
                                    draw();
                            }
                            continue;
                        }
                        for (u32 i = cluster.first; i < cluster.first + cluster.count; ++i)
                        {
                            const Fvector4& item = cull_items[i];
                            const Fvector at{ item.x, item.y, item.z };
                            const float r = cull_r * item.w + 0.25f;
                            bool visible = true;
                            for (u32 p = 0; p < planes && visible; ++p)
                                visible = m_render_cull->planes[p].classify(at) <= r;
                            if (!visible)
                                continue;
                            std::memcpy(rows + dwBatch * 4, pre + size_t(i) * 4, 4 * sizeof(Fvector4));
                            if (++dwBatch == batch)
                                draw();
                        }
                    }
                    if (dwBatch)
                        draw();
                    continue;
                }
#endif
#endif

                for (auto items : vis)
                {
                    for (auto& instance : *items)
                    {
                        // Build matrix ( 3x4 matrix, last row - color )
                        float scale = instance->scale_calculated;
                        Fmatrix& M = instance->mRotY;
                        if (m_render_cull &&
                            !m_render_cull->testSphere_dirty(Fvector{ M._41, M._42, M._43 }, cull_r * scale + 0.25f))
                            continue;
                        u32 base = dwBatch * 4;
#if defined(USE_VK)
                        rows[base + 0].set(M._11 * scale, M._21 * scale, M._31 * scale, M._41);
                        rows[base + 1].set(M._12 * scale, M._22 * scale, M._32 * scale, M._42);
                        rows[base + 2].set(M._13 * scale, M._23 * scale, M._33 * scale, M._43);
#else
                        cmd_list.set_ca(&*constArray, base + 0, M._11 * scale, M._21 * scale, M._31 * scale, M._41);
                        cmd_list.set_ca(&*constArray, base + 1, M._12 * scale, M._22 * scale, M._32 * scale, M._42);
                        cmd_list.set_ca(&*constArray, base + 2, M._13 * scale, M._23 * scale, M._33 * scale, M._43);
#endif

                        // Build color
#if RENDER == R_R1
                        // R1 (статическое освещение) ждёт готовый цвет, как в
                        // DX9-R1: окружение + полусфера + солнце, альфа 1.
                        // Упаковка R2 (s, s, s, h) делала траву в тени солнца
                        // чёрной, а где мало полусферы -- срезала её альфа-тестом:
                        // часть травы тёмная, часть пропадает.
                        Fvector C;
                        C.set(c_ambient);
                        C.mad(c_hemi, instance->c_hemi);
                        C.mad(c_sun, sun_seen(instance->c_sun, instance->c_hemi));
#if defined(USE_VK)
                        rows[base + 3].set(C.x, C.y, C.z, 1.f);
#else
                        cmd_list.set_ca(&*constArray, base + 3, C.x, C.y, C.z, 1.f);
#endif
#else
                        // R2 only needs hemisphere
                        float h = instance->c_hemi;
                        float s = instance->c_sun;
#if defined(USE_VK)
                        rows[base + 3].set(s, s, s, h);
#else
                        cmd_list.set_ca(&*constArray, base + 3, s, s, s, h);
#endif
#endif
                        dwBatch ++;
                        if (dwBatch == hw_BatchSize)
                        {
                            // flush
#if defined(USE_VK)
                            flush_rows();
#endif
                            RImplementation.BasicStats.DetailCount += dwBatch;
                            u32 dwCNT_verts = dwBatch * Object.number_vertices;
                            u32 dwCNT_prims = dwBatch * Object.number_indices / 3;
                            //RCache.get_ConstantCache_Vertex().b_dirty				=	TRUE;
                            //RCache.get_ConstantCache_Vertex().get_array_f().dirty	(c_base,c_base+dwBatch*4);
                            cmd_list.Render(D3DPT_TRIANGLELIST, vOffset, 0, dwCNT_verts, iOffset, dwCNT_prims);
                            cmd_list.stat.r.s_details.add(dwCNT_verts);

                            // restart
                            dwBatch = 0;

                            //	Remap constants to memory directly (just in case anything goes wrong)
                            /*{
                                void*	pVData;
                                RCache.get_ConstantDirect( strArray,
                                    hw_BatchSize*sizeof(Fvector4)*4,
                                    &pVData, 0, 0);
                                c_storage = (Fvector4*) pVData;
                            }
                            VERIFY(c_storage);*/
                        }
                    }
                }
                // flush if nessecary
                if (dwBatch)
                {
#if defined(USE_VK)
                    flush_rows();
#endif
                    RImplementation.BasicStats.DetailCount += dwBatch;
                    u32 dwCNT_verts = dwBatch * Object.number_vertices;
                    u32 dwCNT_prims = dwBatch * Object.number_indices / 3;
                    //RCache.get_ConstantCache_Vertex().b_dirty				=	TRUE;
                    //RCache.get_ConstantCache_Vertex().get_array_f().dirty	(c_base,c_base+dwBatch*4);
                    cmd_list.Render(D3DPT_TRIANGLELIST, vOffset, 0, dwCNT_verts, iOffset, dwCNT_prims);
                    cmd_list.stat.r.s_details.add(dwCNT_verts);
                }
            }
        }
        vOffset += hw_BatchSize * Object.number_vertices;
        iOffset += hw_BatchSize * Object.number_indices;
    }
}
} // namespace xray::render::RENDER_NAMESPACE
