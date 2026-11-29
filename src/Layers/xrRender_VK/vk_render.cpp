#include "stdafx.h"
#include "vk_render.hpp"
#include "vk_stubs.hpp"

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
    R_ASSERT2(vk_init(ctx, hWnd, true), "[xRender-VK] Failed to initialize Vulkan 1.1 context");
    dwWidth = ctx.swapchainExtent.width;
    dwHeight = ctx.swapchainExtent.height;
    fWidth_2 = static_cast<float>(dwWidth) * 0.5f;
    fHeight_2 = static_cast<float>(dwHeight) * 0.5f;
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
    vk_begin_frame(ctx, 0.08f, 0.10f, 0.13f);
}

void CVulkanRender::End()
{
    vk_end_frame(ctx);
}
} // namespace xray::render::RENDER_NAMESPACE
