#include "vk_compat.hpp"
#include "stdafx.h"
#include "xrCore/xrCore.h"
#include "xrEngine/Engine.h"
#include "Include/xrRender/xrRender.h"
#include "vk_render.hpp"
#include "vk_stubs.hpp"

namespace xray::render::RENDER_NAMESPACE
{
constexpr pcstr RENDERER_RVK_MODE = "renderer_rvk"; // id 7

class RVKRendererModule final : public RendererModule
{
    xr_vector<std::pair<pcstr, int>> modes;

public:
    const xr_vector<std::pair<pcstr, int>>& ObtainSupportedModes() override
    {
        if (modes.empty())
        {
            modes.emplace_back(RENDERER_RVK_MODE, 7);
        }
        return modes;
    }

    bool CheckGameRequirements() override
    {
        return true;
    }

    void SetupEnv(pcstr mode) override
    {
        GEnv.Render = &RImplementation;
        GEnv.RenderFactory = &RenderFactoryImpl;
        GEnv.DU = &DUImpl;
        GEnv.UIRender = &UIRenderImpl;
        vk_compat_register_console();
        Log("~ [xRender-VK] SetupEnv initialized for mode:", mode);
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
        }
    }
} static s_rvk_module;

RendererModule* GetRendererModule()
{
    return &s_rvk_module;
}
} // namespace xray::render::RENDER_NAMESPACE
