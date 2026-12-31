#include "stdafx.h"
#if defined(USE_VK)
#include "Layers/xrRenderVK/vkBackend.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
void CRenderTarget::phase_smap_direct(CBackend& cmd_list, light *L, u32 sub_phase)
{
    if (sub_phase == SE_SUN_RAIN_SMAP)
    {
        u_setrt(cmd_list, nullptr, nullptr, nullptr, rt_smap_rain);
        cmd_list.ClearZB(rt_smap_rain, 1.0f);
        cmd_list.SetViewport({0, 0, rt_smap_rain->dwWidth, rt_smap_rain->dwHeight, 0.0, 1.0});
    }
    else
    {
        rt_smap_depth->set_slice_write(cmd_list.context_id, sub_phase);
        cmd_list.set_pass_targets(
            rt_smap_surf,
            nullptr,
            nullptr,
            rt_smap_depth
        );
#if defined(USE_VK)
        // Цвет и трафарет карты теней -- вместе с глубиной. Цвет не пишется
        // (а для цветных теней чистится в белый перед записью), трафарет
        // выключен: очистка ничего не меняет, но проход в Vulkan начинает их
        // с нуля в плиточной памяти, а не читает из памяти на каждый каскад.
        cmd_list.ClearZB(rt_smap_depth, 1.0f, 0);
        if (rt_smap_surf._get())
            cmd_list.ClearRT(rt_smap_surf, {});
#else
        cmd_list.ClearZB(rt_smap_depth, 1.0f);
#endif
    }

    // Stencil	- disable
    cmd_list.set_Stencil(FALSE);
}

#if defined(USE_VK)
void CRenderTarget::phase_smap_direct_atlas(CBackend& cmd_list, u32 cascade, bool clear)
{
    const u32 size = rt_smap_depth->dwWidth;
    vk_backend_set_depth_area(cmd_list.context_id, rt_smap_atlas->pRT, cascade * size, 0, size, size);
    // Без цвета: в карте теней его никто не читает, а с ним пиксельный шейдер травы считал весь G-буфер.
    cmd_list.set_pass_targets(nullptr, nullptr, nullptr, rt_smap_atlas);
    const D3D_VIEWPORT viewport = { cascade * size, 0u, size, size, 0.f, 1.f };
    cmd_list.SetViewport(viewport);
    if (clear) // во вторичном буфере очистка -- дело прохода, который открывает поток кадра
        cmd_list.ClearZB(rt_smap_atlas, 1.0f, 0);
    cmd_list.set_Stencil(FALSE);
}
#endif

void CRenderTarget::phase_smap_direct_tsh(CBackend& cmd_list, light *L, u32 sub_phase)
{
    VERIFY(RImplementation.o.Tshadows);
    cmd_list.set_ColorWriteEnable();
    //	Prepare viewport for shadow map rendering
    RImplementation.rmNormal(cmd_list);
    cmd_list.ClearRT(cmd_list.get_RT(), { 1.0f, 1.0f, 1.0f, 1.0f }); // color_rgba(127, 127, 12, 12);
}
} // namespace xray::render::RENDER_NAMESPACE
