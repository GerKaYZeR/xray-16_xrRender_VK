// Копия xrRenderPC_VK/vk_test_hw.cpp: файл подключает stdafx.h своей папки,
// а модулю R1 нужен свой (RENDER == R_R1).
#include "stdafx.h"

namespace xray::render::RENDER_NAMESPACE
{
BOOL xrRender_test_hw()
{
    ZoneScoped;

    // Окно для проверки не создаём, в отличие от GL-рендера: контекст GL без
    // окна не бывает, а экземпляру Vulkan окно не нужно. Хватает экземпляра и
    // видеочипа с Vulkan 1.1: с 1.3 рендер идёт на dynamic_rendering, ниже -- запасным
    // путём на классических render pass (vkHW.cpp, vkBackend.cpp).
    VkApplicationInfo application{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
    application.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo info{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    info.pApplicationInfo = &application;

    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&info, nullptr, &instance) != VK_SUCCESS)
    {
        Log("~ Vulkan: cannot create an instance, the renderer is unavailable");
        return FALSE;
    }

    u32 count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    xr_vector<VkPhysicalDevice> gpus(count);
    vkEnumeratePhysicalDevices(instance, &count, gpus.data());

    bool found = false;
    for (VkPhysicalDevice gpu : gpus)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(gpu, &properties);
        if (properties.apiVersion >= VK_API_VERSION_1_0)
        {
            found = true;
            break;
        }
    }

    vkDestroyInstance(instance, nullptr);

    if (!found)
        Log("~ Vulkan: no GPU with Vulkan");
    return found ? TRUE : FALSE;
}
} // namespace xray::render::RENDER_NAMESPACE
