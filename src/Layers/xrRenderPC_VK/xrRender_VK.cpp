#include "stdafx.h"

#include "Layers/xrRender/dxRenderFactory.h"
#include "Layers/xrRender/dxUIRender.h"
#include "Layers/xrRender/dxDebugRender.h"
#include "Layers/xrRender/D3DUtils.h"

#include "Include/xrRender/xrRender.h"
#include "xrEngine/Environment.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/AndroidOverride.h"
#include <unistd.h>
#endif

namespace xray::render::RENDER_NAMESPACE
{
// Ступень мобильного рендера: номер ПК-аналога (1 -- r2a ... 5 -- r4).
u32 ps_vk_tier = 2;

// Мобильные рендеры -- ступени по образцу ПК (решение пользователя 23.09):
// у каждого номер ПК-аналога, по нему меню «Дополнительно» открывает те же
// опции, что на ПК (ui_mm_opt_video_adv.script: r2a=1, r2=2, r2.5=3, r3=4).
// Имена renderer_vk и renderer_vk3 прежние -- их уже хранят user.ltx.
constexpr pcstr RENDERER_VK_R2A_MODE = "renderer_vk_r2a"; // «Объектное динамическое освещение», id 1
constexpr pcstr RENDERER_VK_MODE = "renderer_vk";         // «Полное динамическое освещение», id 2
constexpr pcstr RENDERER_VK3_MODE = "renderer_vk3";       // «Улучшенное ... v1» (r2.5), id 3
constexpr pcstr RENDERER_VK_R3_MODE = "renderer_vk_r3";   // «Улучшенное ... v2» (r3), id 4
constexpr pcstr RENDERER_VK_R4_MODE = "renderer_vk_r4";   // «Улучшенное ... v3» (r4), id 5

// На телефонах R2 и выше в списке нет: улучшенный статический рендер даёт похожую картинку дешевле. Для сравнения
// кадров их открывает пустой файл dynamic_render в папке приложения рядом с user.ltx (там же, где mods_on).
static bool dynamic_render_allowed()
{
#if defined(XR_PLATFORM_ANDROID)
    string_path marker;
    android_files_path(marker, sizeof marker, "dynamic_render");
    return marker[0] && 0 == access(marker, F_OK);
#else
    return true;
#endif
}

class RVKRendererModule final : public RendererModule
{
    xr_vector<std::pair<pcstr, int>> modes;

public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        ZoneScoped;

        if (modes.empty() && dynamic_render_allowed() && xrRender_test_hw())
        {
            modes.emplace_back(RENDERER_VK_R2A_MODE, 1);
            modes.emplace_back(RENDERER_VK_MODE, 2);
            modes.emplace_back(RENDERER_VK3_MODE, 3);
            modes.emplace_back(RENDERER_VK_R3_MODE, 4);
            modes.emplace_back(RENDERER_VK_R4_MODE, 5);
        }
        return modes;
    }

    bool CheckGameRequirements() override
    {
        // Шейдеры те же, что у GL-рендера: GLSL из shaders/gl, в SPIR-V они
        // превращаются при загрузке.
        if (!FS.exist("$game_shaders$", RImplementation.getShaderPath()))
        {
            Log("~ No shaders found for Vulkan");
            return false;
        }
        return true;
    }

    void SetupEnv(pcstr mode) override
    {
        ZoneScoped;

        // Ступень: r2a -- солнце из карт освещения (без теней солнца), r2 --
        // полное динамическое освещение, с r2.5 -- продвинутая постобработка
        // (SSAO, лучи, мягкие частицы и вода, DOF, steep parallax, объёмный
        // свет), с r3 -- MSAA, HBAO/HDAO, тени солнца «ультра» и «экстрим».
        ps_vk_tier = 2;
        if (mode && 0 == xr_strcmp(mode, RENDERER_VK_R2A_MODE))
            ps_vk_tier = 1;
        else if (mode && 0 == xr_strcmp(mode, RENDERER_VK3_MODE))
            ps_vk_tier = 3;
        else if (mode && 0 == xr_strcmp(mode, RENDERER_VK_R3_MODE))
            ps_vk_tier = 4;
        else if (mode && 0 == xr_strcmp(mode, RENDERER_VK_R4_MODE))
            ps_vk_tier = 5;
        ps_r2_sun_static = ps_vk_tier == 1;
        // После «Для слабых» (R1) -- обычная дальность; туман -- по переключателю, без обрезки мира и неба.
        g_render_vis_scale = 1.f;
        g_fog_dense_default = 0;
        g_render_fog_clip = 0;
        ps_r2_advanced_pp = ps_vk_tier >= 3;
        // Уровни теней «ультра» и «экстрим» -- как на ПК, с r3.
        if (ps_vk_tier < 4 && ps_r_sun_quality > 2)
            ps_r_sun_quality = 2;

        GEnv.Render = &RImplementation;
        GEnv.RenderFactory = &RenderFactoryImpl;
        GEnv.DU = &DUImpl;
        GEnv.UIRender = &UIRenderImpl;
#ifdef DEBUG
        GEnv.DRender = &DebugRenderImpl;
        rdebug_render->Register();
#endif
        xrRender_initconsole();
    }

    void ClearEnv() override
    {
        modes.clear();

        if (GEnv.Render == &RImplementation)
        {
            GEnv.Render = nullptr;
            GEnv.RenderFactory = nullptr;
            GEnv.DU = nullptr;
            GEnv.UIRender = nullptr;
            GEnv.DRender = nullptr;
#ifdef DEBUG
            rdebug_render->Unregister();
#endif
        }
    }
} static s_rvk_module;

RendererModule* GetRendererModule()
{
    return &s_rvk_module;
}
} // namespace xray::render::RENDER_NAMESPACE
