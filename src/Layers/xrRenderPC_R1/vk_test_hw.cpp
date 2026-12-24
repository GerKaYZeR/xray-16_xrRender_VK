#include "stdafx.h"
#include "../xrRenderVK/vk_adreno.h"

namespace xray::render::RENDER_NAMESPACE
{
static BOOL xrRender_test_hw_impl();
BOOL xrRender_test_hw()
{
    static int cached = -1;
    if (cached < 0)
        cached = xrRender_test_hw_impl() ? 1 : 0;
    return cached ? TRUE : FALSE;
}

static BOOL xrRender_test_hw_impl()
{
    ZoneScoped;

    if (!vk_adreno_init() || !vkCreateInstance || !vkGetInstanceProcAddr)
    {
        Log("~ Vulkan: loader init failed");
        return FALSE;
    }

    auto tryCreate = [](u32 apiVer, VkResult& outRes) -> VkInstance
    {
        VkApplicationInfo application{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
        application.apiVersion = apiVer;

        VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
        info.pApplicationInfo = &application;

        VkInstance inst = VK_NULL_HANDLE;
        outRes = vkCreateInstance(&info, nullptr, &inst);
        if (outRes != VK_SUCCESS)
        {
            Msg("~ Vulkan: vkCreateInstance(api=%u.%u) failed, VkResult=%d",
                VK_VERSION_MAJOR(apiVer), VK_VERSION_MINOR(apiVer), static_cast<int>(outRes));
            return VK_NULL_HANDLE;
        }
        return inst;
    };

    VkResult createRes = VK_SUCCESS;
    VkInstance instance = tryCreate(VK_API_VERSION_1_3, createRes);
    if (instance == VK_NULL_HANDLE && createRes == VK_ERROR_INCOMPATIBLE_DRIVER)
        instance = tryCreate(VK_API_VERSION_1_1, createRes);
    if (instance == VK_NULL_HANDLE)
    {
        Log("~ Vulkan: cannot create an instance, the renderer is unavailable");
        return FALSE;
    }

    auto pEnum = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices"));
    auto pProps = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
    auto pDestroy = reinterpret_cast<PFN_vkDestroyInstance>(
        vkGetInstanceProcAddr(instance, "vkDestroyInstance"));
    if (!pEnum || !pProps || !pDestroy)
    {
        if (pDestroy)
            pDestroy(instance, nullptr);
        Log("~ Vulkan: failed to resolve instance functions");
        return FALSE;
    }

    u32 count = 0;
    VkResult enumRes = pEnum(instance, &count, nullptr);
    if (enumRes != VK_SUCCESS || count == 0)
    {
        Msg("~ Vulkan: vkEnumeratePhysicalDevices failed (VkResult=%d, count=%u)",
            static_cast<int>(enumRes), count);
        pDestroy(instance, nullptr);
        return FALSE;
    }

    xr_vector<VkPhysicalDevice> gpus(count);
    enumRes = pEnum(instance, &count, gpus.data());
    if (enumRes != VK_SUCCESS && enumRes != VK_INCOMPLETE)
    {
        Msg("~ Vulkan: vkEnumeratePhysicalDevices(data) failed (VkResult=%d)",
            static_cast<int>(enumRes));
        pDestroy(instance, nullptr);
        return FALSE;
    }
    gpus.resize(count);

    bool found = false;
    for (VkPhysicalDevice gpu : gpus)
    {
        VkPhysicalDeviceProperties properties{};
        pProps(gpu, &properties);
        Msg("* Vulkan GPU: %s (api=%u.%u.%u)",
            properties.deviceName,
            VK_VERSION_MAJOR(properties.apiVersion),
            VK_VERSION_MINOR(properties.apiVersion),
            VK_VERSION_PATCH(properties.apiVersion));
        if (properties.apiVersion >= VK_API_VERSION_1_0)
        {
            found = true;
            break;
        }
    }

    pDestroy(instance, nullptr);

    if (!found)
        Log("~ Vulkan: no GPU with Vulkan");
    return found ? TRUE : FALSE;
}
} // namespace xray::render::RENDER_NAMESPACE
