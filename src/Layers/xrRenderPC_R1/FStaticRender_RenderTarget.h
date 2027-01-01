#pragma once

#include "Layers/xrRender/ColorMapManager.h"
#if defined(USE_VK)
#include "Layers/xrRender/ParticleBake.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{

class CRenderTarget
{
private:
    bool bAvailable;
    u32 rtWidth;
    u32 rtHeight;
#if defined(USE_VK)
    // Кадр главного меню: его интерфейс рисуется внутрь цели мира (OnRenderPPUI_main), поэтому меню -- всегда во всю
    // цель, уменьшенная часть («Разрешение рендеринга») -- только для мира на уровне.
    bool menu_frame = false;
#endif

    u32 curWidth;
    u32 curHeight;

public:
    // Base targets
    xr_vector<ref_rt> rt_Base;
    ref_rt rt_Base_Depth;

private:
    ref_rt rt_Generic;
    ref_rt rt_Depth;

    ref_rt rt_color_map;
    ref_rt rt_distort;
    ref_rt rt_upscale; // мир, уже растянутый на экран (см. phase_upscale)

    // FFP postprocessing
    ref_shader s_set;
    ref_shader s_gray;
    ref_shader s_blend;
    ref_shader s_duality;
    ref_shader s_noise;

    // Can't implement in a single pass of a shader since
    // should be compiled only for the hardware that supports it.
    ref_shader s_postprocess[2]{};   // Igor: 0 - plain, 1 - colormapped
    ref_shader s_postprocess_D[2]{}; // Igor: 0 - plain, 1 - colormapped
#if defined(USE_VK)
    ref_shader s_postprocess_DF{}; // искажения без шума, серости и двоения
#endif
    ref_geom g_postprocess[2]{};
    // «Разрешение рендеринга» меньше 100 %: растяжка с сохранением чёткости (r__upscale, shaders/gl_r1/upscale.h)
    ref_shader s_upscale[2][2]{}; // [SGSR 1, FSR 1][с искажениями воздуха]
    ref_shader s_upscale_rcas{}; // второй проход FSR 1
    ref_shader s_postprocess_up[2]{}; // обычная постобработка поверх растянутого кадра; 1 -- с цветовой таблицей

    float im_noise_time;
    u32 im_noise_shift_w{};
    u32 im_noise_shift_h{};

    float param_blur{};
    float param_gray{};
    float param_duality_h{};
    float param_duality_v{};
    float param_noise{};
    float param_noise_scale;
    float param_noise_fps;

    //	Color mapping
    float param_color_map_influence{};
    float param_color_map_interpolate{};
    ColorMapManager color_map_manager;

    u32 param_color_base;
    u32 param_color_gray;
    Fvector param_color_add{};

    u32 frame_distort;
#if defined(USE_VK)
    bool heat_local{};
    static constexpr u32 HEAT_RECTS = 6;
    Irect heat_rects[HEAT_RECTS]{}; // пиксели цели, отсчёт снизу
    u32 heat_count{};
    xr_vector<Irect> heat_parts; // рабочий список, чтобы не выделять каждый кадр
    float heat_bounds(); // доля экрана под участками; < 0 -- неизвестно
    void phase_heat();
    // Пост-обработка этого кадра -- отрисовкой в проходе мира (vk_backend_post), без отдельной цели.
    bool post_local{};
    ref_texture t_noise;
    bool post_possible();
    void phase_post();
#endif

public:
    ref_rt rt_temp_zb;
    ref_rt rt_r1p_lsmap; // R1P: атлас глубины фонаря и ламп ($user$r1p_lsmap)
    ref_rt rt_r1p_smap_static, rt_r1p_lsmap_static; // R1P: неподвижная часть карт солнца и ламп
    ref_rt rt_r1p_refl, rt_r1p_face, rt_r1p_face_zb, rt_r1p_ssr; // R1P: отражения (R1P_Reflection.cpp)
    ref_shader s_r1p_copy_face, s_r1p_copy_frame;
    ref_shader s_r1p_ao, s_r1p_ao_blur; // R1P: затенение углов (R1P_Reflection.cpp)
    ref_geom g_r1p_copy;
    ref_rt rt_r1p_shafts; // R1P: лучи солнца (R1P_SunShafts.cpp)
    ref_shader s_r1p_shafts, s_r1p_shafts_add;
    ref_rt rt_smap_depth; // R1P: карта глубины солнца ($user$smap_depth)
    // Второй вид оптики (Gunslinger): мир с узким полем зрения, из него линза сложится в кадре
    ref_rt rt_scope;
    ref_rt rt_scope_zb;

    //	Igor: for async screenshots
    ref_rt rt_async_ss; // 32bit		(r,g,b,a) is situated in the system memory

private:
    [[nodiscard]]
    bool NeedColorMapping() const;

    [[nodiscard]]
    bool NeedPostProcess() const;

    [[nodiscard]]
    bool Available() const { return bAvailable; }

    void calc_tc_noise(Fvector2& p0, Fvector2& p1);
    void calc_tc_duality_ss(Fvector2& r0, Fvector2& r1, Fvector2& l0, Fvector2& l1);
    bool tc_full_region{}; // calc_tc_duality_ss: текстурные координаты на всю цель (Android, см. phase_combine)

public:
    CRenderTarget();
    ~CRenderTarget();

    void Begin();
    void End();

    void DoAsyncScreenshot() const;
    [[nodiscard]]
    bool Perform() const;
    GLuint get_base_rt_id() const { return get_base_rt() ? get_base_rt() : 0; }
    GLuint get_base_zb_id() const { return get_base_zb() ? get_base_zb() : 0; }

    [[nodiscard]]
    GLuint get_base_rt() const { return rt_Base[HW.CurrentBackBuffer]->pRT; }
    [[nodiscard]]
    GLuint get_base_zb() const { return rt_Base_Depth->pRT; }

    void set_blur(float f) { param_blur = f; }
    void set_gray(float f) { param_gray = f; }
    void set_duality_h(float f) { param_duality_h = _abs(f); }
    void set_duality_v(float f) { param_duality_v = _abs(f); }
    void set_noise(float f) { param_noise = f; }
    void set_noise_scale(float f) { param_noise_scale = f; }
    void set_noise_fps(float f) { param_noise_fps = _abs(f) + EPS_S; }
    void set_color_base(u32 f) { param_color_base = f; }
    void set_color_gray(u32 f) { param_color_gray = f; }
    void set_color_add(const Fvector& f) { param_color_add = f; }
    void set_cm_imfluence(float f) { param_color_map_influence = f; }
    void set_cm_interpolate(float f) { param_color_map_interpolate = f; }

    void set_cm_textures(const shared_str& tex0, const shared_str& tex1)
    {
        color_map_manager.SetTextures(tex0, tex1);
    }

    u32 get_width(CBackend& /*cmd_list*/) { return curWidth; }
    u32 get_height(CBackend& /*cmd_list*/) { return curHeight; }
    u32 get_rtwidth() const { return rtWidth; }
    void fit_r1p_refl();
    ref_texture t_r1p_shore;
    GLuint r1p_shore{}; // карта дна: R8, заливается целиком
    void upload_r1p_shore(const u8* data, u32 size);
    const ref_rt& world_color() const { return rt_Generic; }
#if defined(USE_VK)
    // Мир мельче экрана. На ПК цель бывает и крупнее (r__supersample) -- это другой путь.
    bool scaled_world() const { return !menu_frame && (rtWidth < Device.dwWidth || rtHeight < Device.dwHeight); }
    // Часть цели, куда рисуется мир: в меню -- вся, на уровне -- по «Разрешению рендеринга».
    void set_menu_frame(bool v) { menu_frame = v; }
    u32 region_width() const { return menu_frame ? std::max(rtWidth, u32(Device.dwWidth)) : rtWidth; }
    u32 region_height() const { return menu_frame ? std::max(rtHeight, u32(Device.dwHeight)) : rtHeight; }
#else
    bool scaled_world() const { return false; }
    u32 region_width() const { return rtWidth; }
    u32 region_height() const { return rtHeight; }
#endif
    u32 get_rtheight() const { return rtHeight; }

    void phase_distortion();
#if defined(USE_VK)
    // Искажения только участком вокруг источника (r1_heat_local): решение -- до Begin().
    bool heat_prepare();
    bool heat_active() const { return heat_local; }
    bool heat_visible() const { return heat_local && heat_count; }
    void heat_cancel() { heat_local = false; }
    void post_prepare(); // после heat_prepare: чем накладывать пост-обработку кадра
    bool post_active() const { return post_local; }
    void post_cancel() { post_local = false; }
    PS::particle_bake bake; // большие полупрозрачные спрайты (пыль, туман) -- одним слоем
    u32 bake_width() const { return region_width(); }
    u32 bake_height() const { return region_height(); }
#endif
    void phase_combine(bool bDistort, bool bCMap);
    bool phase_upscale(bool bDistort, bool bPlain, u32 p_color);
    void upscale_quad(ref_shader& shader, u32 color, float u0, float v0, float u1, float v1, const Fvector4& src,
        const Fvector4& brightness);

private:
    void phase_combine_fpp(u32 p_color, u32 p_gray, u32 p_alpha,
        Fvector2 n0, Fvector2 n1, Fvector2 r0, Fvector2 r1, Fvector2 l0, Fvector2 l1);
};
} // namespace xray::render::RENDER_NAMESPACE
