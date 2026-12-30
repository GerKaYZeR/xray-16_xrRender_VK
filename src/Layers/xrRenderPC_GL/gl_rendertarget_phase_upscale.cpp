#include "stdafx.h"

namespace xray::render::RENDER_NAMESPACE
{
struct TL_2c3uv
{
    Fvector4 p;
    u32 color0;
    u32 color1;
    Fvector2 uv[3];
};

void CRenderTarget::upscale_quad(ref_shader& shader, float u0, float v0, float u1, float v1, const Fvector4& src)
{
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    constexpr u32 color = 0xffffffff; // цвет не меняется: c_brightness.w = 1
    u32 offset;
    TL_2c3uv* pv = (TL_2c3uv*)RImplementation.Vertex.Lock(4, g_postprocess.stride(), offset);
    const auto set = [&](TL_2c3uv& v, float x, float y, float u, float t)
    {
        v.p.set(x, y, EPS_S, 1.f);
        v.color0 = v.color1 = color;
        for (Fvector2& uv : v.uv)
            uv.set(u, t);
    };
    set(pv[0], 0, 0, u0, v0);
    set(pv[1], 0, h, u0, v1);
    set(pv[2], w, 0, u1, v0);
    set(pv[3], w, h, u1, v1);
    RImplementation.Vertex.Unlock(4, g_postprocess.stride());

    static shared_str s_src = "upscale_src", s_sharp = "upscale_sharp", s_brightness = "c_brightness";
    RCache.set_Element(shader->E[0]);
    RCache.set_c(s_src, src);
    RCache.set_c(s_sharp, upscale_sharpness(&shader == &s_upscale_rcas));
    RCache.set_c(s_brightness, 0.f, 0.f, 0.f, 1.f);
    RCache.set_Geometry(g_postprocess);
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

// Сцена меньше экрана -- на экран с сохранением чёткости (r__upscale, shaders/gl/upscale.h).
// post_process = false: источник -- rt_Scene_LDR, итог -- на экран.
// post_process = true: источник -- rt_Color, итог -- в rt_upscale, поверх пойдёт phase_pp с s_postprocess_up.
// false в ответ -- растянуть прежним способом (выключено или шейдеров нет).
bool CRenderTarget::phase_upscale(bool post_process)
{
    if (!ps_r_upscale || RImplementation.o.msaa)
        return false;

    if (!rt_upscale)
    {
        rt_upscale.create("$user$upscale", Device.dwWidth, Device.dwHeight, D3DFMT_A8R8G8B8, 1);
        s_upscale_sgsr[0].create("upscale_sgsr", "$user$scene_ldr");
        s_upscale_sgsr[1].create("upscale_sgsr", "$user$albedo");
        s_upscale_easu.create("upscale_easu", "$user$scene_ldr");
        s_upscale_rcas.create("upscale_rcas");
        s_postprocess_up.create("postprocess_up");
    }

    // Поверх пойдёт постобработка -- SGSR 1: растяжка FSR 1 без её второго прохода (резкости) мягче.
    const bool fsr = ps_r_upscale == 2 && !post_process;
    ref_shader& first = fsr ? s_upscale_easu : s_upscale_sgsr[post_process];
    if (!first || !s_upscale_rcas || !s_postprocess_up)
        return false;

    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    // Квад сдвинут на полпикселя (stub_notransform_postpr.vs): в центре пикселя i выборка -- в (i + 0.5) / размер экрана.
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const float u0 = .5f / w, v0 = .5f / h, u1 = (w + .5f) / w, v1 = (h + .5f) / h;

    const bool to_texture = post_process || fsr;
    u_setrt(RCache, Device.dwWidth, Device.dwHeight, to_texture ? rt_upscale->pRT : get_base_rt(), 0, 0, get_base_zb());
    upscale_quad(first, u0, v0, u1, v1, { 1.f / float(scene_width), 1.f / float(scene_height), 1.f, 1.f });

    if (fsr)
    {
        u_setrt(RCache, Device.dwWidth, Device.dwHeight, get_base_rt(), 0, 0, get_base_zb());
        upscale_quad(s_upscale_rcas, u0, v0, u1, v1, { 1.f / w, 1.f / h, 1.f, 1.f });
    }
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
