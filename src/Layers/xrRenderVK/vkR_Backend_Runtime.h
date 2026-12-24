#pragma once

// Встроенные методы CBackend для Vulkan-рендера -- тех же имён, что у GL
// (xrRenderGL/glR_Backend_Runtime.h), потому что общий код объявляет их одним
// списком под USE_OGL.
//
// GL-рендер на каждый такой вызов делал вызов GL и держал состояние в драйвере.
// Здесь состояние только запоминается, а командами Vulkan становится в момент
// отрисовки: из набора целей -- проход, из формата вершин, программы и
// смешивания -- конвейер, из остального -- динамические состояния (vkBackend).

namespace xray::render::RENDER_NAMESPACE
{
IC void CBackend::set_xform(u32 /*ID*/, const Fmatrix& /*M*/)
{
    stat.xforms++;
}

IC GLuint CBackend::get_FB()
{
    return pFB;
}

IC void CBackend::set_FB(GLuint FB)
{
    if (FB != pFB)
    {
        pFB = FB;
        fbDirty = true;
    }
}

IC void CBackend::set_RT(GLuint RT, u32 ID)
{
    if (RT != pRT[ID])
    {
        stat.target_rt++;
        pRT[ID] = RT;
        fbDirty = true;
    }
}

IC void CBackend::set_ZB(GLuint ZB)
{
    if (ZB != pZB)
    {
        stat.target_zb++;
        pZB = ZB;
        fbDirty = true;
    }
}

IC void CBackend::InvalidateFramebuffers()
{
    fbCache.clear();
    presentFB = 0;
    pFB = 0;
    fbDirty = true;
}

IC void CBackend::ApplyFramebuffer()
{
    if (!fbDirty)
        return;
    fbDirty = false;

    // Проход в Vulkan открывается только под отрисовку (vkBackend.cpp), а имя
    // «кадрового буфера» -- это имя цели цвета: по нему общий код находит, где
    // лежит готовый кадр (R_Backend_Runtime.cpp, OnFrameEnd).
    pFB = pRT[0];
}

IC void CBackend::ClearRT(GLuint rt, const Fcolor& color)
{
    set_RT(rt, 0);
    ApplyFramebuffer();
    vk_backend_clear(context_id, pRT, pZB, &color, nullptr, nullptr, 0, nullptr);
}

IC void CBackend::ClearZB(GLuint zb, float depth)
{
    set_ZB(zb);
    ApplyFramebuffer();
    vk_backend_clear(context_id, pRT, pZB, nullptr, &depth, nullptr, 0, nullptr);
}

IC void CBackend::ClearZB(GLuint zb, float depth, u8 stencil)
{
    set_ZB(zb);
    ApplyFramebuffer();
    vk_backend_clear(context_id, pRT, pZB, nullptr, &depth, &stencil, 0, nullptr);
}

IC bool CBackend::ClearRTRect(GLuint rt, const Fcolor& color, size_t numRects, const Irect* rects)
{
    set_RT(rt, 0);
    ApplyFramebuffer();
    vk_backend_clear(context_id, pRT, pZB, &color, nullptr, nullptr, numRects, rects);
    return true;
}

IC bool CBackend::ClearZBRect(GLuint zb, float depth, size_t numRects, const Irect* rects)
{
    set_ZB(zb);
    ApplyFramebuffer();
    vk_backend_clear(context_id, pRT, pZB, nullptr, &depth, nullptr, numRects, rects);
    return true;
}

ICF void CBackend::set_Format(SDeclaration* _decl)
{
    if (decl != _decl)
    {
        decl = _decl;
        stat.decl++;
        ib = 0;
    }
}

ICF void CBackend::set_PS(GLuint _ps, LPCSTR _n)
{
    if (ps != _ps)
    {
        stat.ps++;
        ps = _ps;
#ifdef DEBUG
        ps_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_GS(GLuint _gs, LPCSTR _n)
{
    if (gs != _gs)
    {
        stat.gs++;
        gs = _gs;
#ifdef DEBUG
        gs_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_VS(GLuint _vs, LPCSTR _n)
{
    if (vs != _vs)
    {
        stat.vs++;
        vs = _vs;
#ifdef DEBUG
        vs_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_PP(GLuint _pp, pcstr _n)
{
    if (pp != _pp)
    {
        stat.pp++;
        pp = _pp;
        constants.on_program_bound(context_id, pp);
#ifdef DEBUG
        pp_name = _n;
#else
        UNUSED(_n);
#endif
    }
}

ICF void CBackend::set_Vertices(GLuint _vb, u32 _vb_stride)
{
    if (vb != _vb || vb_stride != _vb_stride)
    {
        stat.vb++;
        vb = _vb;
        vb_stride = _vb_stride;
    }
    vb2 = 0;
    vb2_stride = 0;
}

ICF void CBackend::set_Indices(GLuint _ib)
{
    if (ib != _ib)
    {
        stat.ib++;
        ib = _ib;
    }
}

IC u32 GetIndexCount(D3DPRIMITIVETYPE T, u32 iPrimitiveCount)
{
    switch (T)
    {
    case D3DPT_POINTLIST: return iPrimitiveCount;
    case D3DPT_LINELIST: return iPrimitiveCount * 2;
    case D3DPT_LINESTRIP: return iPrimitiveCount + 1;
    case D3DPT_TRIANGLELIST: return iPrimitiveCount * 3;
    case D3DPT_TRIANGLESTRIP: return iPrimitiveCount + 2;
    default: NODEFAULT;
#ifdef DEBUG
        return 0;
#endif
    }
}

// Отрисовка. Описание собирается прямо здесь, потому что состояние CBackend
// закрыто: всё, из чего вызов становится командами Vulkan, -- цели, программа,
// буферы, отсечение, глубина, трафарет, текстуры. Остальное (смешивание, запись
// глубины, сэмплеры) бэкенд берёт из vkState.
ICF void CBackend::Render(D3DPRIMITIVETYPE T, u32 baseV, u32 startV, u32 countV, u32 startI, u32 PC)
{
    stat.render.calls++;
    stat.render.verts += countV;
    stat.render.polys += PC;
    ApplyFramebuffer();
    constants.flush();

    vk_draw_desc draw;
    draw.context = context_id;
    draw.program = pp;
    draw.color[0] = pRT[0];
    draw.color[1] = pRT[1];
    draw.color[2] = pRT[2];
    draw.depth = pZB;
    draw.decl = decl;
    draw.vertexBuffer = vb;
    draw.stride = vb_stride;
    draw.vertexBuffer2 = vb2;
    draw.stride2 = vb2_stride;
    draw.indexBuffer = ib;
    draw.primitive = T;
    draw.cullMode = cull_mode;
    draw.zEnable = z_enable;
    draw.zFunc = z_func;
    draw.stencilEnable = stencil_enable;
    draw.stencilFunc = stencil_func;
    draw.stencilRef = stencil_ref;
    draw.stencilMask = stencil_mask;
    draw.stencilWriteMask = stencil_writemask;
    draw.stencilFail = stencil_fail;
    draw.stencilPass = stencil_pass;
    draw.stencilZFail = stencil_zfail;
    draw.colorWriteMask = colorwrite_mask;
    for (u32 stage = 0; stage < VK_MAX_TEXTURE_STAGES; ++stage)
        draw.textures[stage] = get_ActiveTexture(stage);
    draw.indexed = true;
    draw.count = GetIndexCount(T, PC);
    draw.first = startI;
    draw.baseVertex = s32(baseV);
    vk_backend_draw(draw);
    PGO(Msg("PGO:DIP:%dv/%df", countV, PC));
}

ICF void CBackend::Render(D3DPRIMITIVETYPE T, u32 startV, u32 PC)
{
    const u32 iIndexCount = GetIndexCount(T, PC);
    stat.render.calls++;
    stat.render.verts += iIndexCount;
    stat.render.polys += PC;
    constants.flush();
    ApplyFramebuffer();

    vk_draw_desc draw;
    draw.context = context_id;
    draw.program = pp;
    draw.color[0] = pRT[0];
    draw.color[1] = pRT[1];
    draw.color[2] = pRT[2];
    draw.depth = pZB;
    draw.decl = decl;
    draw.vertexBuffer = vb;
    draw.stride = vb_stride;
    draw.vertexBuffer2 = vb2;
    draw.stride2 = vb2_stride;
    draw.indexBuffer = ib;
    draw.primitive = T;
    draw.cullMode = cull_mode;
    draw.zEnable = z_enable;
    draw.zFunc = z_func;
    draw.stencilEnable = stencil_enable;
    draw.stencilFunc = stencil_func;
    draw.stencilRef = stencil_ref;
    draw.stencilMask = stencil_mask;
    draw.stencilWriteMask = stencil_writemask;
    draw.stencilFail = stencil_fail;
    draw.stencilPass = stencil_pass;
    draw.stencilZFail = stencil_zfail;
    draw.colorWriteMask = colorwrite_mask;
    for (u32 stage = 0; stage < VK_MAX_TEXTURE_STAGES; ++stage)
        draw.textures[stage] = get_ActiveTexture(stage);
    draw.indexed = false;
    draw.count = iIndexCount;
    draw.first = startV;
    vk_backend_draw(draw);
    PGO(Msg("PGO:DIP:%dv/%df", iIndexCount, PC));
}

IC void CBackend::set_Geometry(SGeometry* _geom)
{
    set_Format(&*_geom->dcl);
    set_Vertices(_geom->vb, _geom->vb_stride);
    vb2 = _geom->vb2;
    vb2_stride = _geom->vb2_stride;
    set_Indices(_geom->ib);
}

IC void CBackend::set_Scissor(const Irect* R)
{
    if (!R)
    {
        vk_backend_set_scissor(context_id, false, 0, 0, 0, 0);
        return;
    }

    // Отсчёт снизу, как у GL: строка 0 цели -- сторона NDC y = -1 и в GL, и в
    // Vulkan, поэтому пересчёт тот же.
    const s32 bottom = s32(Device.dwHeight) - R->bottom;
    vk_backend_set_scissor(context_id, true, R->left, bottom, R->width(), R->height());
}

IC void CBackend::SetViewport(const D3D_VIEWPORT& viewport) const
{
    vk_backend_set_viewport(context_id, s32(viewport.TopLeftX), s32(viewport.TopLeftY), s32(viewport.Width),
        s32(viewport.Height), viewport.MinDepth, viewport.MaxDepth);
}

IC void CBackend::set_Stencil(u32 _enable, u32 _func, u32 _ref, u32 _mask, u32 _writemask, u32 _fail, u32 _pass,
                              u32 _zfail)
{
    stencil_enable = _enable;
    stencil_func = _func;
    stencil_ref = _ref;
    stencil_mask = _mask;
    stencil_writemask = _writemask;
    stencil_fail = _fail;
    stencil_pass = _pass;
    stencil_zfail = _zfail;
}

IC void CBackend::set_Z(u32 _enable)
{
    z_enable = _enable;
}

IC void CBackend::set_ZFunc(u32 _func)
{
    z_func = _func;
}

IC void CBackend::set_AlphaRef(u32 /*_value*/)
{
    VERIFY(!"Not implemented.");
}

IC void CBackend::set_ColorWriteEnable(u32 _mask)
{
    colorwrite_mask = _mask;
}

ICF void CBackend::set_CullMode(u32 _mode)
{
    cull_mode = _mode;
}

ICF void CBackend::set_FillMode(u32 _mode)
{
    fill_mode = _mode;
}

ICF void CBackend::SetTextureFactor(u32 /*factor*/) const
{
}

ICF void CBackend::SetAmbient(u32 /*factor*/) const
{
}

ICF void CBackend::set_VS(ref_vs& _vs)
{
    set_VS(_vs->sh, _vs->cName.c_str());
}

IC void CBackend::set_Constants(R_constant_table* C)
{
    if (ctable == C)
        return;
    ctable = C;
    xforms.unmap();
    hemi.unmap();
    tree.unmap();
    if (nullptr == C)
        return;

    for (auto& Cs : C->table)
        if (Cs->handler)
            Cs->handler->setup(*this, &*Cs);
}

void CBackend::set_pass_targets(const ref_rt& _1, const ref_rt& _2, const ref_rt& _3, const ref_rt& zb)
{
    if (_1)
    {
        curr_rt_width = _1->dwWidth;
        curr_rt_height = _1->dwHeight;
    }
    else
    {
        VERIFY(zb);
        curr_rt_width = zb->dwWidth;
        curr_rt_height = zb->dwHeight;
    }

    set_RT(_1 ? _1->pRT : 0, 0);
    set_RT(_2 ? _2->pRT : 0, 1);
    set_RT(_3 ? _3->pRT : 0, 2);
    set_ZB(zb ? zb->rt_for(context_id) : 0);

    const D3D_VIEWPORT viewport = { 0, 0, curr_rt_width, curr_rt_height, 0.f, 1.f };
    SetViewport(viewport);
}
} // namespace xray::render::RENDER_NAMESPACE
