#include "stdafx.h"
#include "FStaticRender_RenderTarget.h"

#include "Layers/xrRender/blenders/Blender_Blur.h"
#include "Layers/xrRender/blenders/Blender_Screen_GRAY.h"

#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/PerfReport.h"
#include "xrEngine/IRenderable.h"
#include "Layers/xrRender/ParticleEffect.h"
#include "Layers/xrRender/ParticleBounds.h"

namespace xray::render::RENDER_NAMESPACE
{

CRenderTarget::~CRenderTarget()
{
#if defined(USE_VK)
    if (r1p_shore)
    {
        t_r1p_shore->surface_set(GL_TEXTURE_2D, 0);
        vk_texture_destroy(r1p_shore);
    }
#endif
}

CRenderTarget::CRenderTarget()
    : im_noise_time(1.f / 100.0f),
      param_noise_scale(1.f),
      param_noise_fps(25.f),
      param_color_base(color_rgba(127, 127, 127, 0)),
      param_color_gray(color_rgba(85, 85, 85, 0))
{
    curWidth = Device.dwWidth;
    curHeight = Device.dwHeight;

    // Select mode to operate in
#if defined(XR_PLATFORM_ANDROID)
    // Суперсэмплинг на телефоне не берём: рендер и так в родном разрешении экрана (решение пользователя), а с ним
    // (пресет «Максимальная» ставит r__supersample 2) меню рисовалось сломанным -- интерфейс ложился в увеличенную
    // цель как в обычную (журнал бетатестера, Xiaomi 14, 19.10). Значение в консоли остаётся, рендер его не читает.
    ps_r__Supersample_applied = -1;
    // «Разрешение рендеринга» (vid_render_scale, 1-100 %, решение пользователя 21.10): мир -- в цель меньше
    // экрана по каждой стороне, растягивает её итоговый проход; интерфейс рисуется после него, в полный размер.
    const float scale = float(android_render_scale()) / 100.f;
#else
    const float amount = ps_r__Supersample ? float(ps_r__Supersample) : 1;
    ps_r__Supersample_applied = ps_r__Supersample;
#if defined(USE_VK)
    // На ПК -- r__render_scale (0.4-1, после vid_restart), как у R2 и выше.
    const float scale = ps_r__render_scale < 0.999f ? ps_r__render_scale : _sqrt(amount);
#else
    const float scale = _sqrt(amount);
#endif
#endif
#if defined(USE_VK)
    // 2048 -- предел текстур DX9-видеочипов времён r1. Мобильный рендер рисует
    // в родном разрешении экрана (решение пользователя), предел -- как у Vulkan.
    constexpr int max_rt_size = 16384;
#else
    constexpr int max_rt_size = 2048;
#endif
    rtWidth = clampr(iFloor(scale * Device.dwWidth + .5f), 128, max_rt_size);
    rtHeight = clampr(iFloor(scale * Device.dwHeight + .5f), 128, max_rt_size);
    while (rtWidth % 2)
        rtWidth--;
    while (rtHeight % 2)
        rtHeight--;
#if defined(XR_PLATFORM_ANDROID)
    if (scale >= 0.999f)
    {
        rtWidth = Device.dwWidth;
        rtHeight = Device.dwHeight;
    }
#endif
    Msg("* SSample: %dx%d", rtWidth, rtHeight);

    // Bufferts
    rt_Base.resize(HW.BackBufferCount);
    for (u32 i = 0; i < HW.BackBufferCount; i++)
    {
        string32 temp;
        xr_sprintf(temp, "%s%d", r1_RT_base, i);
        rt_Base[i].create(temp, curWidth, curHeight, HW.Caps.fTarget, 1, { CRT::CreateBase });
    }
    rt_Base_Depth.create(r1_RT_base_depth, curWidth, curHeight, HW.Caps.fDepth, 1, { CRT::CreateBase });

#if defined(XR_PLATFORM_ANDROID)
    // Цели -- в размер экрана при любом «Разрешении рендеринга»: мир рисуется в их часть (вьюпорт rtWidth x
    // rtHeight), итоговый проход растягивает эту часть. Меню и пост-обработка пользуются теми же целями в полный
    // размер -- с маленькой целью главное меню (оно рисуется внутрь неё) выходило чёрным.
    const u32 texWidth = Device.dwWidth, texHeight = Device.dwHeight;
#elif defined(USE_VK)
    const u32 texWidth = std::max(rtWidth, u32(Device.dwWidth)), texHeight = std::max(rtHeight, u32(Device.dwHeight));
#else
    const u32 texWidth = rtWidth, texHeight = rtHeight;
#endif
    rt_Generic.create(r1_RT_generic, texWidth, texHeight, HW.Caps.fTarget);
#if defined(USE_VK)
    // Карта искажений -- смещения xy; шейдеры смешивания берут альфу из источника, а не из цели, поэтому
    // двух каналов хватает, и трафик карты (запись, чтение итоговым проходом) вдвое меньше.
    rt_distort.create(rt_RT_distort, texWidth, texHeight, ps_r1_distort_rg ? D3DFMT_V8U8 : HW.Caps.fTarget);
#else
    rt_distort.create(rt_RT_distort, texWidth, texHeight, HW.Caps.fTarget);
#endif
    if (RImplementation.o.color_mapping)
    {
        //rt_color_map.create(rt_RT_color_map, rtWidth, rtHeight, HW.Caps.fTarget);
        rt_color_map.create(rt_RT_color_map, curWidth, curHeight, HW.Caps.fTarget);
    }
    // RImplementation.o.color_mapping = RT_color_map->valid();

    if (texHeight != Device.dwHeight || texWidth != Device.dwWidth)
    {
        rt_Depth.create(r1_RT_depth, texWidth, texHeight, HW.Caps.fDepth, 0, { CRT::CreateSurface });
    }
    else
    {
        rt_Depth = rt_Base_Depth;
    }

#if defined(USE_VK)
    bake.create(texWidth, texHeight, 3);
#endif

    // Temp ZB, used by some of the shadowing code
    rt_temp_zb.create(rt_RT_temp_zb, 512, 512, HW.Caps.fDepth, 0, { CRT::CreateSurface });
    if (ps_r1p)
    {
#if defined(USE_VK)
        // 16 бит: шаг глубины у солнца 6 мм при запасе тени 15 и 30 мм, у ламп в пределах их света -- тоже меньше запаса.
        const D3DFORMAT shadowDepth = ps_r1p_shadow_16 ? D3DFMT_D16 : HW.Caps.fDepth;
#else
        const D3DFORMAT shadowDepth = HW.Caps.fDepth;
#endif
        rt_smap_depth.create(r1p_RT_smap_depth, 2048, 1024, shadowDepth, 0, { CRT::CreateSurface });
        rt_r1p_lsmap.create(r1p_RT_lsmap, 2304, 2304, shadowDepth, 0, { CRT::CreateSurface }); // раскладка -- R1P_LightShadow.cpp
        rt_r1p_smap_static.create(r1p_RT_smap_static, 2048, 1024, shadowDepth, 0, { CRT::CreateSurface });
        rt_r1p_lsmap_static.create(r1p_RT_lsmap_static, 2304, 2304, shadowDepth, 0, { CRT::CreateSurface });
    }
    if (r1p_full())
    {
        // Отражения: шейдеры ссылаются на эти цели всегда, поэтому есть и при выключенных настройках.
        rt_r1p_refl.create(r1p_RT_refl, R1P_MIRROR_W, R1P_MIRROR_H, D3DFMT_A16B16G16R16F); // карте мира -- больше (fit_r1p_refl)
        rt_r1p_face.create(r1p_RT_face, 16, 16, HW.Caps.fTarget);
        rt_r1p_face_zb.create(r1p_RT_face_zb, R1P_MIRROR_W, R1P_MIRROR_H, HW.Caps.fDepth, 0, { CRT::CreateSurface });
        rt_r1p_ssr.create(r1p_RT_ssr, std::max(rtWidth / 2, 64u), std::max(rtHeight / 2, 64u) * 2, D3DFMT_A16B16G16R16F);
        g_r1p_copy.create(FVF::F_TL, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
        s_r1p_copy_face.create("r1p_copy", r1p_RT_face "," r1p_RT_face_zb);
        const xr_string frame = xr_string(r1_RT_generic) + "," + rt_Depth->cName.c_str();
        s_r1p_copy_frame.create("r1p_copy", frame.c_str());
        rt_r1p_shafts.create(r1p_RT_shafts, std::max(rtWidth / 2, 64u), std::max(rtHeight / 2, 64u), D3DFMT_G16R16F);
        s_r1p_shafts.create("r1p_shafts", rt_Depth->cName.c_str());
        s_r1p_ao.create("r1p_ao", rt_Depth->cName.c_str());
        s_r1p_ao_blur.create("r1p_ao_blur", r1p_RT_shafts);
        const xr_string shafts = xr_string(r1p_RT_shafts) + "," + rt_Depth->cName.c_str();
        s_r1p_shafts_add.create("r1p_shafts_add", shafts.c_str());
    }
    g_torch_shadow_supported = ps_r1p != 0;
    g_r1_world_lights = ps_r1p && ps_r1p_world_lights;

    // Второй вид оптики: квадрат, линза его целиком кладёт на свой диск ($user$scope)
    rt_scope.create("$user$scope", 1024, 1024, HW.Caps.fTarget);
    rt_scope_zb.create("$user$scope_zb", 1024, 1024, HW.Caps.fDepth, 0, { CRT::CreateSurface });
    g_scope_view_supported = true;

    // Igor: TMP
    // Create an RT for online screenshot makining
    rt_async_ss.create(r1_RT_async_ss, texWidth, texHeight, HW.Caps.fTarget, 0, { CRT::CreateSurface });

    // Shaders and stream
    if (RImplementation.o.ffp)
    {
        g_postprocess[0].create(FVF::F_TL, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
        g_postprocess[1].create(FVF::F_TL2uv, RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
        s_set.create("effects\\screen_set", r1_RT_generic);
        s_gray.create("effects\\screen_gray", r1_RT_generic);
        if (!s_gray)
        {
            CBlender_Screen_GRAY b;
            s_gray.create(&b, "effects\\screen_gray", r1_RT_generic);
        }
        s_blend.create("effects\\screen_blend", r1_RT_generic);
        s_duality.create("effects\\blur", r1_RT_generic "," r1_RT_generic);
        if (!s_duality)
        {
            CBlender_Blur b;
            s_duality.create(&b, "effects\\blur", r1_RT_generic "," r1_RT_generic);
        }
        s_noise.create("effects\\screen_noise", "fx\\fx_noise2");
    }
    else
    {
        s_postprocess[0].create("postprocess");
        if (RImplementation.o.distortion)
            s_postprocess_D[0].create("postprocess_d");
#if defined(USE_VK)
        if (RImplementation.o.distortion)
            s_postprocess_DF.create("postprocess_df");
#endif

        if (rtWidth < Device.dwWidth || rtHeight < Device.dwHeight)
        {
            rt_upscale.create(r1_RT_upscale, Device.dwWidth, Device.dwHeight, HW.Caps.fTarget);
            s_upscale[0][0].create("upscale_sgsr");
            s_upscale[1][0].create("upscale_easu");
            if (RImplementation.o.distortion)
            {
                s_upscale[0][1].create("upscale_sgsr_d");
                s_upscale[1][1].create("upscale_easu_d");
            }
            s_upscale_rcas.create("upscale_rcas");
            s_postprocess_up[0].create("postprocess_up");
            if (RImplementation.o.color_mapping)
                s_postprocess_up[1].create("postprocess_cm_up");
        }

        if (RImplementation.o.color_mapping)
        {
            s_postprocess[1].create("postprocess_cm");
            if (RImplementation.o.distortion)
                s_postprocess_D[1].create("postprocess_dcm");
            if (!s_postprocess[1] || !s_postprocess_D[1])
            {
                Log("~ Color mapping disabled due to lack of one shader or both shaders");
                s_postprocess[1].destroy();
                s_postprocess_D[1].destroy();
                rt_color_map->destroy();
                RImplementation.o.color_mapping = FALSE;
            }
        }
        g_postprocess[0].create(D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX3,
            RImplementation.Vertex.Buffer(), RImplementation.QuadIB);
    }

    bAvailable = rt_Generic->valid() && rt_distort->valid();
    Msg("* SSample: %s", bAvailable ? "enabled" : "disabled");
}

void CRenderTarget::calc_tc_noise(Fvector2& p0, Fvector2& p1)
{
    //. CTexture*   T                   = RCache.get_ActiveTexture  (2);
    //. VERIFY2     (T, "Texture #3 in noise shader should be setted up");
    //. u32         tw                  = iCeil(float(T->get_Width  ())*param_noise_scale+EPS_S);
    //. u32         th                  = iCeil(float(T->get_Height ())*param_noise_scale+EPS_S);
    const u32 tw = std::max<u32>(iCeil(256 * param_noise_scale + EPS_S), 1u);
    const u32 th = std::max<u32>(iCeil(256 * param_noise_scale + EPS_S), 1u);
    VERIFY2(tw && th, "Noise scale can't be zero in any way");
    //. if (bDebug) Msg         ("%d,%d,%f",tw,th,param_noise_scale);

    // calculate shift from FPSes
    im_noise_time -= Device.fTimeDelta;
    if (im_noise_time < 0)
    {
        im_noise_shift_w = ::Random.randI(tw ? tw : 1);
        im_noise_shift_h = ::Random.randI(th ? th : 1);
        const float fps_time = 1 / param_noise_fps;
        while (im_noise_time < 0)
            im_noise_time += fps_time;
    }

    const u32 shift_w = im_noise_shift_w;
    const u32 shift_h = im_noise_shift_h;
    const float start_u = (float(shift_w) + .5f) / (tw);
    const float start_v = (float(shift_h) + .5f) / (th);
    const u32 _w = Device.dwWidth;
    const u32 _h = Device.dwHeight;
    const u32 cnt_w = _w / tw;
    const u32 cnt_h = _h / th;
    const float end_u = start_u + float(cnt_w) + 1;
    const float end_v = start_v + float(cnt_h) + 1;

    p0.set(start_u, start_v);
    p1.set(end_u, end_v);
}

void CRenderTarget::calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1)
{
    // Calculate ordinaty TCs from blur and SS
#if defined(USE_VK)
    // Мир занимает часть цели (region_*), цель -- не меньше экрана: берём только эту часть.
    const float tw = float(std::max(rtWidth, u32(Device.dwWidth)));
    const float th = float(std::max(rtHeight, u32(Device.dwHeight)));
    // После цветовой таблицы кадр уже растянут на весь экран (phase_combine) -- вторая выборка берёт его целиком.
    const float rw = tc_full_region ? tw : float(region_width());
    const float rh = tc_full_region ? th : float(region_height());
#if !defined(XR_PLATFORM_ANDROID)
    if (rtHeight > Device.dwHeight)
        param_blur = 1.f;
#endif
#else
    const float tw = float(rtWidth);
    const float th = float(rtHeight);
    const float rw = tw, rh = th;
    if (rtHeight != Device.dwHeight)
        param_blur = 1.f;
#endif
    Fvector2 shift, p0, p1;
    shift.set(.5f / tw, .5f / th);
    shift.mul(param_blur);
    p0.set(.5f / tw, .5f / th).add(shift);
    p1.set((rw + .5f) / tw, (rh + .5f) / th).add(shift);

    // Calculate Duality TC
    const float shift_u = param_duality_h * .5f;
    const float shift_v = param_duality_v * .5f;

    r0.set(p0.x, p0.y);
    r1.set(p1.x - shift_u, p1.y - shift_v);
    l0.set(p0.x + shift_u, p0.y + shift_v);
    l1.set(p1.x, p1.y);
}

bool CRenderTarget::NeedColorMapping() const
{
    return RImplementation.o.color_mapping && param_color_map_influence > 0.001f;
}

bool CRenderTarget::NeedPostProcess() const
{
    const bool _blur  = param_blur > 0.001f;
    const bool _gray  = param_gray > 0.001f;
    const bool _noise = param_noise > 0.001f;
    const bool _dual  = param_duality_h > 0.001f || param_duality_v > 0.001f;

    const bool _menu_pp = g_pGamePersistent ? g_pGamePersistent->OnRenderPPUI_query() : false;

    const bool _cmap = NeedColorMapping();

    bool _cbase = false;
    {
        int _r = color_get_R(param_color_base);
        _r = _abs(_r - int(0x7f));
        int _g = color_get_G(param_color_base);
        _g = _abs(_g - int(0x7f));
        int _b = color_get_B(param_color_base);
        _b = _abs(_b - int(0x7f));
        if (_r > 2 || _g > 2 || _b > 2)
            _cbase = true;
    }
    bool _cadd = false;
    {
        const int _r = _abs((int)(param_color_add.x * 255));
        const int _g = _abs((int)(param_color_add.y * 255));
        const int _b = _abs((int)(param_color_add.z * 255));
        if (_r > 2 || _g > 2 || _b > 2)
            _cadd = true;
    }
    return _blur || _gray || _noise || _dual || _cbase || _cadd || _cmap || _menu_pp;
}

// Зеркалу хватает 1024x576 (5 МБ), карте мира нужны 12 граней по 512 (25 МБ): размер -- по настройке.
void CRenderTarget::fit_r1p_refl()
{
    const bool map = ps_r1p_refl_world == 2;
    // Зеркало рисуется сразу в rt_r1p_refl, промежуточная цель нужна только карте.
    const u32 fw = map ? R1P_MIRROR_W : 16, fh = map ? R1P_MIRROR_H : 16;
    if (rt_r1p_face && rt_r1p_face->pRT && rt_r1p_face->dwWidth != fw)
    {
        rt_r1p_face->destroy();
        rt_r1p_face->create(r1p_RT_face, fw, fh, HW.Caps.fTarget);
    }
    const u32 w = map ? R1P_REFL_FACE * 3 : R1P_MIRROR_W, h = map ? R1P_REFL_FACE * 4 : R1P_MIRROR_H;
    if (!rt_r1p_refl || !rt_r1p_refl->pRT || (rt_r1p_refl->dwWidth == w && rt_r1p_refl->dwHeight == h))
        return;
    rt_r1p_refl->destroy();
    rt_r1p_refl->create(r1p_RT_refl, w, h, D3DFMT_A16B16G16R16F);
}

void CRenderTarget::upload_r1p_shore(const u8* data, u32 size)
{
#if defined(USE_VK)
    if (!r1p_shore)
    {
        r1p_shore = vk_texture_create(GL_TEXTURE_2D, size, size, 1, 1, VK_FORMAT_R8_UNORM);
        if (!r1p_shore)
            return;
        vk_texture_set_name(r1p_shore, r1p_T_shore);
        t_r1p_shore.create(r1p_T_shore);
        t_r1p_shore->surface_set(GL_TEXTURE_2D, r1p_shore);
    }
    vk_texture_upload(r1p_shore, 0, data, size_t(size) * size);
#endif
}

bool CRenderTarget::Perform() const
{
#if defined(XR_PLATFORM_ANDROID)
    // Суперсэмплинга нет (см. конструктор); мир меньше экрана (vid_render_scale) -- тоже через свою цель.
    const bool supersample = scaled_world();
#else
    const bool supersample = scaled_world() || ps_r__Supersample > 1;
#endif
#if defined(USE_VK)
    const bool post = NeedPostProcess() && !post_local;
#else
    const bool post = NeedPostProcess();
#endif
#if defined(USE_VK)
    // Отражениям с экрана, лучам солнца и затенению нужны цвет и глубина мира в своих целях.
    const bool ssr = (RImplementation.r1p_ssr_on || RImplementation.r1p_shafts_on || RImplementation.r1p_ao_on) && !menu_frame;
#else
    const bool ssr = false;
#endif
    return Available() && ((RImplementation.m_bMakeAsyncSS) || post || supersample || ssr ||
                              (frame_distort == (Device.dwFrame - 1)));
}

void CRenderTarget::Begin()
{
    if (!Perform())
    {
        // Base RT
        RCache.set_RT(get_base_rt());
        RCache.set_ZB(get_base_zb());
        curWidth = Device.dwWidth;
        curHeight = Device.dwHeight;
    }
    else
    {
        // Our
        RCache.set_RT(rt_Generic->pRT);
        RCache.set_ZB(rt_Depth->pRT);
        curWidth = region_width();
        curHeight = region_height();
#if defined(USE_VK)
        RCache.ClearRT(rt_Generic, {}); // мир закроет всё; без очистки видеочип загружает прошлый кадр
#endif
    }
#if defined(USE_VK)
    // В DX9 set_RT сбрасывал viewport на всю цель, слой Vulkan -- нет: цель мира меньше экрана рисовалась
    // бы в экранном viewport (картинка «приближалась» -- так выглядел суперсэмплинг на S26).
    RCache.SetViewport({ 0, 0, float(curWidth), float(curHeight), 0.f, 1.f });
#endif
    Device.Clear();
}

struct TL_2c3uv
{
    Fvector4 p;
    u32 color0;
    u32 color1;
    Fvector2 uv[3];

    void set(float x, float y, u32 c0, u32 c1, float u0, float v0, float u1, float v1, float u2, float v2)
    {
        p.set(x, y, EPS_S, 1.f);
        color0 = c0;
        color1 = c1;
        uv[0].set(u0, v0);
        uv[1].set(u1, v1);
        uv[2].set(u2, v2);
    }
};

void CRenderTarget::DoAsyncScreenshot() const
{
    // Асинхронный снимок был на DX9 (GetRenderTargetData). На Vulkan снимки
    // делает xrRenderVK/vkr_screenshot.cpp, флаг только сбрасываем.
    RImplementation.m_bMakeAsyncSS = false;
}

void CRenderTarget::End()
{
    auto& dsgraph = RImplementation.get_imm_context();

    // find if distortion is needed at all
    const bool bPerform = Perform();
    bool bDistort = RImplementation.o.distortion && ps_r1_distort;
    const bool bCMap = NeedColorMapping();

#if defined(USE_VK)
    if (heat_local)
    {
        phase_heat();
        phase_post();
        return;
    }
    // Без искажений список всё равно освобождаем: иначе он копился бы от кадра к кадру вместе со старыми визуалами.
    if (!bDistort)
        dsgraph.mapDistort.clear();
#endif
    if (dsgraph.mapDistort.empty())
        bDistort = FALSE;
    if (bDistort)
    {
        phase_distortion();

        dsgraph.render_distort();
        dsgraph.mapDistort.clear();
    }

    // combination/postprocess
    RCache.set_RT(get_base_rt());
    RCache.set_ZB(get_base_zb());
    curWidth = Device.dwWidth;
    curHeight = Device.dwHeight;
#if defined(USE_VK)
    RCache.SetViewport({ 0, 0, float(curWidth), float(curHeight), 0.f, 1.f });
#endif

    if (!bPerform)
    {
#if defined(USE_VK)
        phase_post();
#endif
        return;
    }

    phase_combine(bDistort, bCMap);
}

void CRenderTarget::upscale_quad(ref_shader& shader, u32 color, float u0, float v0, float u1, float v1,
    const Fvector4& src, const Fvector4& brightness)
{
    // Порядок вершин и строки снизу вверх -- как у fill_quad в phase_combine.
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    u32 offset;
    TL_2c3uv* pv = (TL_2c3uv*)RImplementation.Vertex.Lock(4, g_postprocess[0].stride(), offset);
    pv[0].set(0, 0, color, color, u0, v0, u0, v0, 0, 0);
    pv[1].set(0, h, color, color, u0, v1, u0, v1, 0, 0);
    pv[2].set(w, 0, color, color, u1, v0, u1, v0, 0, 0);
    pv[3].set(w, h, color, color, u1, v1, u1, v1, 0, 0);
    RImplementation.Vertex.Unlock(4, g_postprocess[0].stride());

    static shared_str s_src = "upscale_src", s_sharp = "upscale_sharp", s_brightness = "c_brightness";
    RCache.set_Shader(shader);
    RCache.set_c(s_src, src);
    RCache.set_c(s_sharp, upscale_sharpness(&shader == &s_upscale_rcas));
    RCache.set_c(s_brightness, brightness);
    RCache.set_Geometry(g_postprocess[0]);
    RCache.Render(D3DPT_TRIANGLELIST, offset, 0, 4, 0, 2);
}

// Мир меньше экрана -- на экран с сохранением чёткости. bPlain: кроме цвета, постобработке делать нечего, и последний
// проход растяжки сразу рисует на экран (true -- кадр готов). Иначе кадр ложится в rt_upscale, а поверх -- обычная
// постобработка (шум, серость, двоение, цветовая таблица).
bool CRenderTarget::phase_upscale(bool bDistort, bool bPlain, u32 p_color)
{
    // Поверх пойдёт постобработка -- SGSR 1: растяжка FSR 1 без её второго прохода (резкости) мягче.
    const bool fsr = ps_r_upscale == 2 && bPlain;
    const float tw = float(Device.dwWidth), th = float(Device.dwHeight); // цель мира -- в размер экрана
    const float kx = float(region_width()) / tw, ky = float(region_height()) / th;
    ref_shader& first = s_upscale[fsr][bDistort];
    const Fvector4 color{ param_color_add.x, param_color_add.y, param_color_add.z, 0.f };
    const Fvector4 keep{ 0.f, 0.f, 0.f, 1.f };

    const auto to_screen = [&]
    {
#if defined(USE_VK)
        vk_backend_final_pass(); // последний проход и интерфейс -- прямо в экран
#endif
        RCache.set_RT(get_base_rt());
        RCache.set_ZB(get_base_zb());
    };

    // Квад сдвинут на полпикселя (r1_tl_2c3uv.vs): в центре пикселя i выборка -- в (i + 0.5) * k точек источника.
    const auto stretch = [&](const Fvector4& brightness)
    {
        upscale_quad(first, p_color, .5f * kx / tw, .5f * ky / th, (tw + .5f) * kx / tw, (th + .5f) * ky / th,
            { 1.f / tw, 1.f / th, kx, ky }, brightness);
    };

    if (bPlain && !fsr)
    {
        to_screen();
        stretch(color);
        return true;
    }

    RCache.set_RT(rt_upscale->pRT);
    stretch(keep);
    if (!bPlain)
        return false;

    to_screen();
    upscale_quad(s_upscale_rcas, p_color, .5f / tw, .5f / th, (tw + .5f) / tw, (th + .5f) / th,
        { 1.f / tw, 1.f / th, 1.f, 1.f }, color);
    return true;
}

void CRenderTarget::phase_combine(bool bDistort, bool bCMap)
{
    // Шум, серость и двоение выключены: обычный кадр.
    const bool bPlain = param_noise <= 0.001f && param_gray <= 0.001f &&
        param_duality_h <= 0.001f && param_duality_v <= 0.001f;

    bool bUpscaled = false;
    if (ps_r_upscale && scaled_world() && rt_upscale && !RImplementation.o.ffp &&
        s_upscale[ps_r_upscale == 2][bDistort] && s_upscale_rcas && s_postprocess_up[bCMap])
    {
        if (phase_upscale(bDistort, bPlain && !bCMap && param_blur <= 0.001f, subst_alpha(param_color_base, 255)))
            return;
        bUpscaled = true;
        bDistort = false; // уже учтены растяжкой
    }

#if defined(USE_VK)
    vk_backend_final_pass(); // постобработка и интерфейс -- прямо в экран
#endif
    RCache.set_RT(get_base_rt());
    RCache.set_ZB(get_base_zb());
    curWidth = Device.dwWidth;
    curHeight = Device.dwHeight;

    const int gblend = clampr(iFloor((1 - param_gray) * 255.f), 0, 255);
    const int nblend = clampr(iFloor((1 - param_noise) * 255.f), 0, 255);
    const u32 p_color = subst_alpha(param_color_base, nblend);
    const u32 p_gray = subst_alpha(param_color_gray, gblend);
    Fvector p_brightness = param_color_add;

    Fvector2 n0, n1, r0, r1, l0, l1;
    tc_full_region = bUpscaled;
    calc_tc_duality_ss(r0, r1, l0, l1);
    tc_full_region = false;
    calc_tc_noise(n0, n1);

    if (RImplementation.o.ffp)
    {
        const u32 p_alpha = color_rgba(255, 255, 255, gblend);
        phase_combine_fpp(p_color, p_gray, p_alpha, n0, n1, r0, r1, l0, l1);
        return;
    }

    // Draw full-screen quad textured with our scene image
    const float _w = float(Device.dwWidth);
    const float _h = float(Device.dwHeight);

    // Fill vertex buffer (лямбда: после цветовой таблицы заполняется заново с другими текстурными координатами)
    const auto fill_quad = [&]() -> u32
    {
    u32 Offset;
    const float du = ps_r1_pps_u, dv = ps_r1_pps_v;
    TL_2c3uv* pv = (TL_2c3uv*)RImplementation.Vertex.Lock(4, g_postprocess[0].stride(), Offset);
#if defined(USE_OGL)
    // Цели рендера в соглашениях GL (строка 0 внизу): кадр читается
    // перевёрнутым по v, как в r2_rendertarget_phase_PP.cpp для GL.
    pv->set(du + 0, dv + 0, p_color, p_gray, r0.x, r0.y, l0.x, l0.y, n0.x, n0.y);
    pv++;
    pv->set(du + 0, dv + float(_h), p_color, p_gray, r0.x, r1.y, l0.x, l1.y, n0.x, n1.y);
    pv++;
    pv->set(du + float(_w), dv + 0, p_color, p_gray, r1.x, r0.y, l1.x, l0.y, n1.x, n0.y);
    pv++;
    pv->set(du + float(_w), dv + float(_h), p_color, p_gray, r1.x, r1.y, l1.x, l1.y, n1.x, n1.y);
    pv++;
#else
    pv->set(du + 0, dv + float(_h), p_color, p_gray, r0.x, r1.y, l0.x, l1.y, n0.x, n1.y);
    pv++;
    pv->set(du + 0, dv + 0, p_color, p_gray, r0.x, r0.y, l0.x, l0.y, n0.x, n0.y);
    pv++;
    pv->set(du + float(_w), dv + float(_h), p_color, p_gray, r1.x, r1.y, l1.x, l1.y, n1.x, n1.y);
    pv++;
    pv->set(du + float(_w), dv + 0, p_color, p_gray, r1.x, r0.y, l1.x, l0.y, n1.x, n0.y);
    pv++;
#endif
    RImplementation.Vertex.Unlock(4, g_postprocess[0].stride());
    return Offset;
    };
    u32 Offset = fill_quad();

    static shared_str s_colormap = "c_colormap";
    if (bCMap)
    {
        RCache.set_RT(rt_color_map->pRT);

        //  Prepare colormapped buffer
        RCache.set_Element(bUpscaled ? s_postprocess_up[1]->E[4] : bDistort ? s_postprocess_D[1]->E[4] : s_postprocess[1]->E[4]);
        RCache.set_Geometry(g_postprocess[0]);
        RCache.set_c(s_colormap, param_color_map_influence, param_color_map_interpolate, 0.0f, 0.0f);
        RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

        RCache.set_RT(get_base_rt());
#if defined(USE_VK)
        // «Разрешение рендеринга» меньше 100 %: предпроход растянул часть цели с миром на всю цель цветовой таблицы, а второй
        // проход брал из неё снова только эту часть -- кадр «приближался» (радиация, пси-поле; Tecno Spark 10, «Для очень
        // слабых», 28.10; воспроизведено на Poco). Теперь второй проход читает таблицу целиком.
        if (scaled_world())
        {
            tc_full_region = true;
            calc_tc_duality_ss(r0, r1, l0, l1);
            tc_full_region = false;
            Offset = fill_quad();
        }
#endif
        // return;
    }

    //  Element 0 for for normal post-process
    //  Element 4 for color map post-process
    // int iShaderElement   = bCMap ? 4 : 0;
    // RCache.set_Element   (bDistort ? s_postprocess_D->E[iShaderElement] : s_postprocess->E[iShaderElement]);

#if defined(USE_VK)
    // Шум, серость и двоение выключены (обычный кадр с водой или огнём):
    // тот же результат за две выборки вместо пяти.
    if (bDistort && !bCMap && bPlain && s_postprocess_DF)
        RCache.set_Shader(s_postprocess_DF);
    else
#endif
    RCache.set_Shader(bUpscaled ? s_postprocess_up[bCMap] : bDistort ? s_postprocess_D[bCMap] : s_postprocess[bCMap]);

    // RCache.set_Shader    (bDistort ? s_postprocess_D : s_postprocess);

    // Actual rendering
    static shared_str s_brightness = "c_brightness";
    RCache.set_c(s_brightness, p_brightness.x, p_brightness.y, p_brightness.z, 0.0f);
    RCache.set_c(s_colormap, param_color_map_influence, param_color_map_interpolate, 0.0f, 0.0f);
    RCache.set_Geometry(g_postprocess[0]);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_combine_fpp(u32 p_color, u32 p_gray, u32 p_alpha,
    Fvector2 n0, Fvector2 n1, Fvector2 r0, Fvector2 r1, Fvector2 l0, Fvector2 l1)
{
    u32 Offset;
    const float _w = float(Device.dwWidth);
    const float _h = float(Device.dwHeight);

    // Fill vertex buffer
    auto pv = static_cast<FVF::TL*>(RImplementation.Vertex.Lock(12, g_postprocess[0].stride(), Offset));
    pv->set(0,         float(_h), EPS_S, 1.f, p_gray, r0.x, l1.y);
    pv++;
    pv->set(0,         0,         EPS_S, 1.f, p_gray, r0.x, r0.y);
    pv++;
    pv->set(float(_w), float(_h), EPS_S, 1.f, p_gray, l1.x, l1.y);
    pv++;
    pv->set(float(_w), 0,         EPS_S, 1.f, p_gray, l1.x, r0.y);
    pv++;

    pv->set(0,         float(_h), EPS_S, 1.f, p_color, r0.x, l1.y);
    pv++;
    pv->set(0,         0,         EPS_S, 1.f, p_color, r0.x, r0.y);
    pv++;
    pv->set(float(_w), float(_h), EPS_S, 1.f, p_color, l1.x, l1.y);
    pv++;
    pv->set(float(_w), 0,         EPS_S, 1.f, p_color, l1.x, r0.y);
    pv++;

    pv->set(0,         float(_h), EPS_S, 1.f, p_alpha, r0.x, l1.y);
    pv++;
    pv->set(0,         0,         EPS_S, 1.f, p_alpha, r0.x, r0.y);
    pv++;
    pv->set(float(_w), float(_h), EPS_S, 1.f, p_alpha, l1.x, l1.y);
    pv++;
    pv->set(float(_w), 0,         EPS_S, 1.f, p_alpha, l1.x, r0.y);
    pv++;
    RImplementation.Vertex.Unlock(12, g_postprocess[0].stride());

    // Actual rendering
    if (param_duality_h > 0.001f || param_duality_v > 0.001f)
    {
        constexpr u32 C = 0xffffffff;

        auto pv2 = static_cast<FVF::TL2uv*>(RImplementation.Vertex.Lock(4, g_postprocess[1].stride(), Offset));
        pv2->set(0,         float(_h), EPS_S, 1.f, C, r0.x, r1.y, l0.x, l1.y);
        pv2++;
        pv2->set(0,         0,         EPS_S, 1.f, C, r0.x, r0.y, l0.x, l0.y);
        pv2++;
        pv2->set(float(_w), float(_h), EPS_S, 1.f, C, r1.x, r1.y, l1.x, l1.y);
        pv2++;
        pv2->set(float(_w), 0,         EPS_S, 1.f, C, r1.x, r0.y, l1.x, l0.y);
        pv2++;
        RImplementation.Vertex.Unlock(4, g_postprocess[1].stride());

        // Draw Noise
        RCache.set_Shader(s_duality);
        RCache.set_Geometry(g_postprocess[1]);
        RCache.Render(D3DPT_TRIANGLELIST, Offset + 0, 0, 4, 0, 2);
    }
    else
    {
        if (param_gray > 0.001f)
        {
            // Draw GRAY
            RCache.set_Shader(s_gray);
            RCache.set_Geometry(g_postprocess[0]);
            RCache.Render(D3DPT_TRIANGLELIST, Offset + 0, 0, 4, 0, 2);

            if (param_gray < 0.999f)
            {
                // Blend COLOR
                RCache.set_Shader(s_blend);
                RCache.set_Geometry(g_postprocess[0]);
                RCache.Render(D3DPT_TRIANGLELIST, Offset + 4, 0, 4, 0, 2);
            }
        }
        else
        {
            // Draw COLOR
            RCache.set_Shader(s_set);
            RCache.set_Geometry(g_postprocess[0]);
            RCache.Render(D3DPT_TRIANGLELIST, Offset + 8, 0, 4, 0, 2);
        }
    }

    if (param_noise > 0.001f)
    {
        auto* pv2 = static_cast<FVF::TL*>(RImplementation.Vertex.Lock(4, g_postprocess[0].stride(), Offset));
        pv2->set(0,         float(_h), EPS_S, 1.f, p_color, n0.x, n1.y);
        pv2++;
        pv2->set(0,         0,         EPS_S, 1.f, p_color, n0.x, n0.y);
        pv2++;
        pv2->set(float(_w), float(_h), EPS_S, 1.f, p_color, n1.x, n1.y);
        pv2++;
        pv2->set(float(_w), 0,         EPS_S, 1.f, p_color, n1.x, n0.y);
        pv2++;
        RImplementation.Vertex.Unlock(4, g_postprocess[0].stride());

        // Draw Noise
        RCache.set_Shader(s_noise);
        RCache.set_Geometry(g_postprocess[0]);
        RCache.Render(D3DPT_TRIANGLELIST, Offset + 0, 0, 4, 0, 2);
    }
}

#if defined(USE_VK)
namespace
{
using PS::screen_bounds;

float rect_area(const Irect& r) { return float(r.x2 - r.x1) * float(r.y2 - r.y1); }
Irect rect_join(const Irect& a, const Irect& b)
{
    Irect r;
    r.set(std::min(a.x1, b.x1), std::min(a.y1, b.y1), std::max(a.x2, b.x2), std::max(a.y2, b.y2));
    return r;
}
} // namespace

// Участки экрана, которые могут задеть искажения этого кадра. Костёр и далёкие аномалии -- порознь: один общий
// прямоугольник (`_z30`) занимал 35 % экрана при 10 % у самого костра.
float CRenderTarget::heat_bounds()
{
    auto& map = RImplementation.get_imm_context().mapDistort;
    const int W = int(Device.dwWidth), H = int(Device.dwHeight);
    const float full = float(W) * float(H);
    xr_vector<Irect>& rects = heat_parts;
    rects.clear();
    heat_count = 0;

    for (auto* it = map.begin(); it != map.end(); ++it)
    {
        const auto& item = it->second;
        dxRender_Visual* visual = item.pVisual;
        screen_bounds b;
        if (visual->Type == MT_PARTICLE_EFFECT)
        {
            if (!static_cast<PS::CParticleEffect*>(visual)->ForEachBounds(
                    [&](const Fvector& c, const Fvector& t, const Fvector& r) { b.quad(c, t, r); },
                    [&](const Fvector& c, float r) { b.sphere(c, r); },
                    // Сила искажения -- цвет частицы (particle_distort.ps): погасшая картинку не меняет.
                    [](u32 color) { return PS::CParticleEffect::Faint(PS::CPEDef::faintColor, color); }))
                return -1.f;
        }
        else
        {
            const bool skinned = visual->Type == MT_SKELETON_GEOMDEF_ST || visual->Type == MT_SKELETON_GEOMDEF_PM;
            if (skinned)
            {
                // Габарит детали -- в исходной позе; берём габарит всей модели.
                IRenderVisual* root = item.pObject ? item.pObject->GetRenderData().visual : nullptr;
                if (!root)
                    return -1.f;
                visual = static_cast<dxRender_Visual*>(root);
            }
            Fvector center;
            item.Matrix.transform_tiny(center, visual->vis.sphere.P);
            const float scale =
                std::max({ item.Matrix.i.magnitude(), item.Matrix.j.magnitude(), item.Matrix.k.magnitude() });
            b.sphere(center, visual->vis.sphere.R * scale * (skinned ? 1.3f : 1.f));
        }
        if (b.area() <= 0.f)
            continue;
        Irect r;
        r.set(std::max(iFloor((std::max(b.x0, -1.f) * .5f + .5f) * W) - 4, 0),
            std::max(iFloor((std::max(b.y0, -1.f) * .5f + .5f) * H) - 4, 0),
            std::min(iCeil((std::min(b.x1, 1.f) * .5f + .5f) * W) + 4, W),
            std::min(iCeil((std::min(b.y1, 1.f) * .5f + .5f) * H) + 4, H));
        rects.push_back(r);
    }

    // Слияние: участки с запасом выборки (2,5 % и шаг области чипа) не должны пересекаться; остальные сливаем, пока
    // лишняя площадь дешевле отдельного прохода (принят за 2 % экрана) и пока их больше, чем помещается.
    const int mx = iCeil(W * 0.0255f) + 20, my = iCeil(H * 0.0255f) + 20;
    while (rects.size() > 1)
    {
        size_t bestA = 0, bestB = 0;
        float best = flt_max;
        for (size_t a = 0; a < rects.size(); ++a)
        {
            for (size_t c = a + 1; c < rects.size(); ++c)
            {
                const Irect &p = rects[a], &q = rects[c];
                const bool touch = p.x1 - mx < q.x2 + mx && q.x1 - mx < p.x2 + mx && p.y1 - my < q.y2 + my &&
                    q.y1 - my < p.y2 + my;
                const float cost = touch ? -1.f : rect_area(rect_join(p, q)) - rect_area(p) - rect_area(q);
                if (cost < best)
                {
                    best = cost;
                    bestA = a;
                    bestB = c;
                }
            }
        }
        if (best > full * .02f && rects.size() <= HEAT_RECTS)
            break;
        rects[bestA] = rect_join(rects[bestA], rects[bestB]);
        rects[bestB] = rects.back();
        rects.pop_back();
    }

    float sum = 0.f;
    for (const Irect& r : rects)
    {
        heat_rects[heat_count++] = r;
        sum += rect_area(r);
    }
    return sum / full;
}

bool CRenderTarget::heat_prepare()
{
    heat_local = false;
    auto& map = RImplementation.get_imm_context().mapDistort;
    if (!ps_r1_heat_local || !ps_r1_distort || !RImplementation.o.distortion || map.empty() || !Available() ||
        (NeedPostProcess() && !post_possible()) || !vk_backend_heat_possible(get_base_rt()))
        return false;
#if defined(XR_PLATFORM_ANDROID)
    if (scaled_world())
        return false;
#endif
    const float area = heat_bounds();
    // Почти весь экран (вода у ног): проходы по участку дороже одного общего.
    if (area < 0.f || area > .75f)
        return false;
    frame_distort = 0; // прежний путь прошлого кадра не должен удержать мир в отдельной цели (Perform)
    heat_local = true;
    return true;
}

// Шум, серость, цвет и яркость зависят только от своего пикселя -- их считает отрисовка внутри прохода мира. Двоение и
// размытие читают соседние пиксели, цветовая таблица -- свои текстуры: им нужна готовая картинка, путь прежний.
bool CRenderTarget::post_possible()
{
    if (!Available() || param_blur > 0.001f || param_duality_h > 0.001f || param_duality_v > 0.001f || NeedColorMapping() ||
        (g_pGamePersistent && g_pGamePersistent->OnRenderPPUI_query()))
        return false;
#if defined(XR_PLATFORM_ANDROID)
    if (scaled_world())
        return false;
#endif
    if (!t_noise)
        t_noise.create("fx\\fx_noise2");
    if (!t_noise->surface_get())
        t_noise->Load();
    return vk_backend_post_possible(get_base_rt(), t_noise->surface_get());
}

void CRenderTarget::post_prepare()
{
    post_local = false;
    if (!NeedPostProcess())
        return;
    const bool distort = ps_r1_distort && RImplementation.o.distortion && !RImplementation.get_imm_context().mapDistort.empty();
    if (post_possible() && (heat_local || !distort))
    {
        post_local = true;
        if (Perform()) // мир всё равно идёт в свою цель (первый кадр после искажений на весь экран, снимок)
            post_local = false;
    }
}

void CRenderTarget::phase_post()
{
    if (!post_local)
        return;
    post_local = false;
    if (!vk_backend_scene_direct_active())
        return;
    Fvector2 n0, n1;
    calc_tc_noise(n0, n1);
    // Доли округляются до 1/255, как в цвете вершин phase_combine.
    const int gblend = clampr(iFloor((1 - param_gray) * 255.f), 0, 255);
    const int nblend = clampr(iFloor((1 - param_noise) * 255.f), 0, 255);
    const vk_post_params params = { { n0.x, n0.y }, { n1.x, n1.y },
        { color_get_R(param_color_base) / 255.f, color_get_G(param_color_base) / 255.f, color_get_B(param_color_base) / 255.f,
            nblend / 255.f },
        { color_get_R(param_color_gray) / 255.f, color_get_G(param_color_gray) / 255.f, color_get_B(param_color_gray) / 255.f,
            gblend / 255.f },
        { param_color_add.x, param_color_add.y, param_color_add.z, 0.f } };
    vk_backend_post(params, t_noise->surface_get());
}

void CRenderTarget::phase_heat()
{
    auto& dsgraph = RImplementation.get_imm_context();
    heat_local = false;
    if (heat_count && vk_backend_scene_direct_active())
    {
        RCache.set_RT(rt_distort->pRT);
        RCache.set_ZB(get_base_zb());
        RCache.SetViewport({ 0, 0, float(Device.dwWidth), float(Device.dwHeight), 0.f, 1.f });
        RCache.set_CullMode(CULL_CCW);
        RCache.set_ColorWriteEnable();
        for (u32 i = 0; i < heat_count; ++i)
        {
            const Irect& r = heat_rects[i];
            if (!vk_backend_heat_begin(rt_distort->pRT, get_base_zb(), r.x1, r.y1, r.x2 - r.x1, r.y2 - r.y1))
                break;
            dsgraph.render_distort(false);
        }
        vk_backend_heat_compose();
    }
    dsgraph.mapDistort.clear();
    RCache.set_RT(get_base_rt());
    RCache.set_ZB(get_base_zb());
    curWidth = Device.dwWidth;
    curHeight = Device.dwHeight;
    RCache.SetViewport({ 0, 0, float(curWidth), float(curHeight), 0.f, 1.f });
}

#endif

void CRenderTarget::phase_distortion()
{
    frame_distort = Device.dwFrame;
    RCache.set_RT(rt_distort->pRT);
    RCache.set_ZB(rt_Depth->pRT);
#if defined(USE_VK)
    // Искажения -- в ту же часть цели, что и мир (вьюпорт Vulkan сам не сбрасывается).
    RCache.SetViewport({ 0, 0, float(region_width()), float(region_height()), 0.f, 1.f });
#endif
    RCache.set_CullMode(CULL_CCW);
    RCache.set_ColorWriteEnable();
    RCache.ClearRT(rt_distort, color_rgba(127, 127, 127, 127));
}
} // namespace xray::render::RENDER_NAMESPACE
