#include "stdafx.h"

#include "Layers/xrRender/dxRenderFactory.h"
#include "Layers/xrRender/dxUIRender.h"
#include "Layers/xrRender/dxDebugRender.h"
#include "Layers/xrRender/D3DUtils.h"

#include "Include/xrRender/xrRender.h"
#include "xrEngine/Environment.h"

namespace xray::render::RENDER_NAMESPACE
{
// Мобильные рендеры с номерами ПК-аналогов (см. xrRender_VK.cpp): у r1 номер 0,
// по нему меню «Дополнительно» (ui_mm_opt_video_adv.script) открывает опции r1.
constexpr pcstr RENDERER_VK_R1_MODE = "renderer_vk_r1"; // «Статическое освещение», id 0
// «Для слабых устройств» -- тот же R1 с урезками (решение пользователя 26.09):
// без теней персонажей и следов от пуль и крови, детальные текстуры только
// вблизи, трава реже и ближе, текстуры вдвое меньше, дальность прорисовки и
// туман ближе. У ПК аналога нет -- номер -2: опции «Дополнительно», завязанные
// на рендер, в этом режиме недоступны (урезки заданы самим режимом).
constexpr pcstr RENDERER_VK_LITE_MODE = "renderer_vk_lite";
// «Для очень слабых устройств» (решение пользователя 18.10) -- тот же R1 с ещё более жёсткими урезками:
// ps_vk_lite == 2 (текстуры, дальность, трава, свет, мелкие объекты -- всё на минимуме).
constexpr pcstr RENDERER_VK_LITE2_MODE = "renderer_vk_lite2";
// Улучшенный R1 с пер-пиксельными нормалями, специкуляром, картой теней солнца и динамическими источниками:
// id -4, рядом с облегчёнными (-2, -3): условия показа в скриптах опций (render_id>=2 и т.п.) считают номер
// ступенью R2..R4, и с прежним 6 меню показывало настройки, которых у R1 нет. К тому же 6 -- номер renderer_rgl.
constexpr pcstr RENDERER_VK_R1P_MODE = "renderer_vk_r1p";
// Полный улучшенный R1: ещё параллакс, намокание, лужи, отражения и лучи солнца -- всё, что тянут не все телефоны.
constexpr pcstr RENDERER_VK_R1PF_MODE = "renderer_vk_r1pf";

u32 ps_vk_lite = 0;
u32 ps_r1p = 0;

BOOL xrRender_test_hw(); // ../xrRenderPC_VK/vk_test_hw.cpp

class RVKR1RendererModule final : public RendererModule
{
    xr_vector<std::pair<pcstr, int>> modes;

public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        ZoneScoped;

        if (modes.empty() && xrRender_test_hw())
        {
            modes.emplace_back(RENDERER_VK_LITE2_MODE, -3);
            modes.emplace_back(RENDERER_VK_LITE_MODE, -2);
            modes.emplace_back(RENDERER_VK_R1_MODE, 0);
            modes.emplace_back(RENDERER_VK_R1P_MODE, -4);
            modes.emplace_back(RENDERER_VK_R1PF_MODE, -5);
        }
        return modes;
    }

    bool CheckGameRequirements() override
    {
        // Шейдеры r1 лежат в своей папке (getShaderPath).
        if (!FS.exist("$game_shaders$", RImplementation.getShaderPath()))
        {
            Log("~ No shaders found for xrRender_VK_R1");
            return false;
        }
        return true;
    }

    void SetupEnv(pcstr mode) override
    {
        ZoneScoped;
        R_ASSERT3(mode && (0 == xr_strcmp(mode, RENDERER_VK_R1_MODE) || 0 == xr_strcmp(mode, RENDERER_VK_LITE_MODE) ||
            0 == xr_strcmp(mode, RENDERER_VK_LITE2_MODE) || 0 == xr_strcmp(mode, RENDERER_VK_R1P_MODE) ||
            0 == xr_strcmp(mode, RENDERER_VK_R1PF_MODE)),
            "Wrong mode passed to xrRender_VK_R1", mode);
        ps_vk_lite = 0 == xr_strcmp(mode, RENDERER_VK_LITE2_MODE) ? 2 : (0 == xr_strcmp(mode, RENDERER_VK_LITE_MODE) ? 1 : 0);
        ps_r1p = 0 == xr_strcmp(mode, RENDERER_VK_R1PF_MODE) ? 2 : (0 == xr_strcmp(mode, RENDERER_VK_R1P_MODE) ? 1 : 0);
        // Патч 1 (28.10) снял с этих режимов сокращённую дальность, мелкие объекты и туман, и у игроков на слабых
        // устройствах начались нагрев, троттлинг и падение FPS (жалобы после патча 001; в патче 000 было так, как ниже).
        // Дальность по-прежнему меняется настройкой «Дальность прорисовки» (rs_vis_distance) -- множитель действует поверх неё.
        g_render_vis_scale = ps_vk_lite == 2 ? 0.45f : (ps_vk_lite ? 0.6f : 1.f);
        // «Для очень слабых» -- плотный туман цвета погоды по умолчанию (Environment.h, переключатель «Туман»).
        g_fog_dense_default = ps_vk_lite == 2 ? 1 : 0;
        g_render_fog_clip = 1;
        g_vk_lite_on = ps_vk_lite ? 1 : 0;

        GEnv.Render = &RImplementation;
        GEnv.RenderFactory = &RenderFactoryImpl;
        GEnv.DU = &DUImpl;
        GEnv.UIRender = &UIRenderImpl;
#ifdef DEBUG
        GEnv.DRender = &DebugRenderImpl;
#endif
        xrRender_initconsole();
    }

    void ClearEnv() override
    {
        if (GEnv.Render == &RImplementation)
        {
            GEnv.Render = nullptr;
            GEnv.RenderFactory = nullptr;
            GEnv.DU = nullptr;
            GEnv.UIRender = nullptr;
            GEnv.DRender = nullptr;
        }
    }
} static s_rvk_r1_module;

RendererModule* GetRendererModule()
{
    return &s_rvk_r1_module;
}
} // namespace xray::render::RENDER_NAMESPACE
