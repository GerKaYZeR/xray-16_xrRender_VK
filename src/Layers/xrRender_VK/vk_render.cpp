#include "stdafx.h"
#include "vk_render.hpp"
#include "vk_stubs.hpp"
#include "xrEngine/IGame_Persistent.h"

namespace xray::render::RENDER_NAMESPACE
{
CVulkanRender RImplementation;
CVulkanUIRender UIRenderImpl;
CVulkanRenderFactory RenderFactoryImpl;
CVulkanDU DUImpl;

void CVulkanRender::ObtainRequiredWindowFlags(u32& windowFlags)
{
    windowFlags |= SDL_WINDOW_VULKAN;
}

void CVulkanRender::Create(SDL_Window* hWnd, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2)
{
    SDL_ShowWindow(hWnd);
    R_ASSERT2(vk_init(ctx, hWnd, true), "[xRender-VK] Failed to initialize Vulkan 1.1 context");
    dwWidth = ctx.swapchainExtent.width;
    dwHeight = ctx.swapchainExtent.height;
    fWidth_2 = static_cast<float>(dwWidth) * 0.5f;
    fHeight_2 = static_cast<float>(dwHeight) * 0.5f;

    SDL_SetWindowSize(hWnd, static_cast<int>(dwWidth), static_cast<int>(dwHeight));
    SDL_SetWindowPosition(hWnd, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    SDL_RaiseWindow(hWnd);

    Msg("[xRender-VK] Swapchain ready: %ux%u", dwWidth, dwHeight);
}

void CVulkanRender::Reset(SDL_Window*, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2)
{
    dwWidth = ctx.swapchainExtent.width;
    dwHeight = ctx.swapchainExtent.height;
    fWidth_2 = static_cast<float>(dwWidth) * 0.5f;
    fHeight_2 = static_cast<float>(dwHeight) * 0.5f;
}

void CVulkanRender::Destroy()
{
    vk_shutdown(ctx);
}

void CVulkanRender::Begin()
{
    static u32 s_frames = 0;
    if (s_frames < 5)
        Msg("[xRender-VK] Begin() #%u", s_frames++);

    if (!vk_begin_frame(ctx, 0.55f, 0.55f, 0.60f))
    {
        static bool s_warned = false;
        if (!s_warned)
        {
            Msg("[xRender-VK] vk_begin_frame returned false");
            s_warned = true;
        }
    }
}

void CVulkanRender::End()
{
    vk_end_frame(ctx);
}

void CVulkanRender::RenderMenu()
{
    // Главное меню: движок ждёт, что диалоги нарисует рендерер (иначе они не рисуются).
    // Размытие и искажения (OnRenderPPUI_PP) пока не поддерживаем.
    if (g_pGamePersistent)
        g_pGamePersistent->OnRenderPPUI_main();
}
} // namespace xray::render::RENDER_NAMESPACE
