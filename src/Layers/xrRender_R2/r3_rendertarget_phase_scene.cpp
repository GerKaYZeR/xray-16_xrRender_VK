#include "stdafx.h"

namespace xray::render::RENDER_NAMESPACE
{
// startup
void CRenderTarget::phase_scene_prepare()
{
    PIX_EVENT(phase_scene_prepare);
    // Clear depth & stencil
    // u_setrt	( Device.dwWidth,Device.dwHeight, get_base_rt(), nullptr, nullptr, get_base_zb() );
    // CHK_DX	( HW.pDevice->Clear	( 0L, NULL, D3DCLEAR_ZBUFFER|D3DCLEAR_STENCIL, 0x0, 1.0f, 0L) );
    //	Igor: soft particles

    const auto& env = g_pGamePersistent->Environment().CurrentEnv;
    const float fValue = env.m_fSunShaftsIntensity;
    //	TODO: add multiplication by sun color here
    // if (fValue<0.0001) FlagSunShafts = 0;

    //	TODO: DX11: Check if complete clear of _ALL_ rendertargets will increase
    //	FPS. Make check for SLI configuration.
    if (RImplementation.o.advancedpp && (ps_r2_ls_flags.test(R2FLAG_SOFT_PARTICLES | R2FLAG_DOF) ||
                                            ((ps_r_sun_shafts > 0) && (fValue >= 0.0001)) || (ps_r_ssao > 0)))
    {
        //	TODO: DX11: Check if we need to set RT here.
        u_setrt(RCache, scene_width, scene_height, rt_Position->pRT, 0, 0, rt_MSAADepth);

        const Fcolor color{}; // black
        RCache.ClearRT(rt_Position, color);
        // RCache.ClearRT(rt_Normal, color);
        // RCache.ClearRT(rt_Color, color);
        // Чистим ту глубину, в которую и рисуем.
        //
        // Upstream cleared the base one here, which is the same surface as the
        // scene depth while the world is drawn at the screen's size. With a
        // smaller world the scene has a depth buffer of its own, and nobody
        // cleared it: the geometry lost to whatever was left in it and the
        // frame came back with the sky alone.
        RCache.ClearZB(rt_MSAADepth, 1.0f, 0);
        if (RImplementation.o.msaa)
        {
            RCache.ClearRT(rt_Color, color);
            RCache.ClearRT(rt_Accumulator, color);
            RCache.ClearZB(get_base_zb(), 1.0f, 0);
        }
    }
    else if (scene_width != Device.dwWidth || scene_height != Device.dwHeight)
    {
        // Сначала экранная цель со своей глубиной, потом цели сцены со своей.
        //
        // Upstream opens the frame on the base target, and on a tile-based GPU
        // that is not just bookkeeping: the previous frame told the driver its
        // contents were not worth keeping, so the tile starts undefined, and
        // something has to claim it before anything reads it. Leaving it out
        // filled the frame -- interface and all -- with the memory that used to
        // be there. Mixing the two sizes in one framebuffer is not allowed
        // either, so it takes two passes: the screen's, then the scene's.
        u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        RCache.ClearRT(get_base_rt(), Fcolor{});
        RCache.ClearZB(get_base_zb(), 1.0f, 0);

        u_setrt(RCache, scene_width, scene_height, rt_Position->pRT, 0, 0, rt_MSAADepth);
        RCache.ClearZB(rt_MSAADepth, 1.0f, 0);
    }
    else
    {
        //	TODO: DX11: Check if we need to set RT here.
        u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, rt_MSAADepth);
        RCache.ClearZB(rt_MSAADepth, 1.0f, 0);
    }

    // Очистка повторяется в начале прохода G-буфера.
    //
    // The clear above runs as a pass of its own, on a framebuffer the geometry
    // never draws into, and the depth it clears was declared disposable when
    // the previous frame went to the screen. A tile-based driver is free to
    // fold a pass that only clears into nothing, and then the G-buffer starts
    // from undefined depth and stencil: whole patches of the world fail the
    // test and the frame shows the water and not the ground under it. A clear
    // at the start of the pass that uses the attachment is the one a tiler
    // honours. With the Z pre-pass on, geometry is already in that depth, and
    // clearing it again would throw it away.
    scene_clear_pending = !ps_r2_ls_flags.test(R2FLAG_ZFILL);

    //	Igor: for volumetric lights
    m_bHasActiveVolumetric = false;
    //	Clear later if try to draw volumetric
}

// begin
void CRenderTarget::phase_scene_begin()
{
    // Targets, use accumulator for temporary storage
    if (!RImplementation.o.gbuffer_opt)
    {
        if (RImplementation.o.albedo_wo)
            u_setrt(RCache, rt_Position, rt_Normal, rt_Accumulator, rt_MSAADepth);
        else
            u_setrt(RCache, rt_Position, rt_Normal, rt_Color, rt_MSAADepth);
    }
    else
    {
        if (RImplementation.o.albedo_wo)
            u_setrt(RCache, rt_Position, rt_Accumulator, rt_MSAADepth);
        else
            u_setrt(RCache, rt_Position, rt_Color, rt_MSAADepth);
        // else								u_setrt		(rt_Position,	rt_Color, rt_Normal,		rt_MSAADepth);
    }

    if (scene_clear_pending)
    {
        scene_clear_pending = false;
#if defined(USE_VK)
        // Цвета G-буфера -- тоже с нуля, как в R3 с продвинутой постобработкой
        // (phase_scene_prepare). Иначе проход загружал их из памяти ради
        // прошлого кадра в пикселях неба, которые никто не освещает. В Vulkan
        // обе очистки сливаются в начало прохода: плитки не читаются вовсе.
        // Глубина первой: она перекрывает очистку из phase_scene_prepare, и
        // та не исполняется отдельным проходом.
        RCache.ClearZB(rt_MSAADepth, 1.0f, 0);
        RCache.ClearRT(rt_Position, {}); // чистит все цели набора
#else
        RCache.ClearZB(rt_MSAADepth, 1.0f, 0);
#endif
    }

    // Stencil - write 0x1 at pixel pos
    RCache.set_Stencil(
        TRUE, D3DCMP_ALWAYS, 0x01, 0xff, 0x7f, D3DSTENCILOP_KEEP, D3DSTENCILOP_REPLACE, D3DSTENCILOP_KEEP);

    // Misc		- draw only front-faces
    //	TODO: DX11: siable two-sided stencil here
    // CHK_DX(HW.pDevice->SetRenderState	( D3DRS_TWOSIDEDSTENCILMODE,FALSE				));
    RCache.set_CullMode(CULL_CCW);
    RCache.set_ColorWriteEnable();
}

void CRenderTarget::disable_aniso()
{
    // Disable ANISO
    //	TODO: DX11: disable aniso here
    // for (u32 i=0; i<HW.Caps.raster.dwStages; i++)
    //	CHK_DX(HW.pDevice->SetSamplerState( i, D3DSAMP_MAXANISOTROPY, 1	));
}

// end
void CRenderTarget::phase_scene_end()
{
    disable_aniso();

    if (!RImplementation.o.albedo_wo)
        return;

    // transfer from "rt_Accumulator" into "rt_Color"
    u_setrt(RCache, rt_Color, nullptr, nullptr, rt_MSAADepth);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00); // stencil should be >= 1
    if (RImplementation.o.nvstencil)
        u_stencil_optimize(RCache, CRenderTarget::SO_Combine);
    RCache.set_Stencil(TRUE, D3DCMP_LESSEQUAL, 0x01, 0xff, 0x00); // stencil should be >= 1
    RCache.set_ColorWriteEnable();

    // common calc for quad-rendering
    u32 Offset;
    u32 C = color_rgba(255, 255, 255, 255);
    float _w = float(Device.dwWidth);
    float _h = float(Device.dwHeight);
    Fvector2 p0, p1;
    p0.set(.5f / _w, .5f / _h);
    p1.set((_w + .5f) / _w, (_h + .5f) / _h);
    float d_Z = EPS_S, d_W = 1.f;

    // Fill vertex buffer
    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(EPS, float(_h + EPS), d_Z, d_W, C, p0.x, p1.y);
    pv++;
    pv->set(EPS, EPS, d_Z, d_W, C, p0.x, p0.y);
    pv++;
    pv->set(float(_w + EPS), float(_h + EPS), d_Z, d_W, C, p1.x, p1.y);
    pv++;
    pv->set(float(_w + EPS), EPS, d_Z, d_W, C, p1.x, p0.y);
    pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    // if (stencil>=1 && aref_pass)	stencil = light_id
    RCache.set_Element(s_accum_mask->E[SE_MASK_ALBEDO]); // masker
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}
} // namespace xray::render::RENDER_NAMESPACE
