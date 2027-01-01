#include <cstring>
#include "stdafx.h"

#include <SDL_syswm.h>

#include <SDL_vulkan.h>
#include "vk_adreno.h"

#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/AndroidOverride.h"
#include "xrEngine/PerfReport.h"
#endif

#if defined(XR_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif

#include "vkHW.h"
#include "vkGpuDebug.h"
#include "vkTextureUtils.h"
#include "Layers/xrRenderGL/glr_screenshot.h"

extern ENGINE_API int g_perf_log; // отчёты о кадре (device.cpp)
extern ENGINE_API bool g_render_gpu_lines_broken; // Mali-G720: линии в 1 пиксель не рисуются (Environment.cpp)

namespace xray::render::RENDER_NAMESPACE
{
CHW HW;
bool g_vk_gpu_mali = false; // true на Mali (vendor 0x13b5): отключает мокрые поверхности под дождём (r3_R_rain.cpp)

namespace
{
// Сведения о видеочипе для журнала: лимиты, поддержка форматов вершин и текстур, драйвер. По ним видно, чем
// чужой телефон отличается от проверенных (журнал бетатестера, Xiaomi 14 -- земля и стены уровня с полосами).
void log_gpu_report(VkPhysicalDevice gpu, const VkPhysicalDeviceProperties& props, const VkPhysicalDeviceFeatures& features)
{
    g_render_gpu_mali = props.vendorID == 0x13b5;
    // Однопиксельные линии на Mali пропадают на части драйверов (прицел исчезал: бета-тест 28-29.10, Poco X7 -- G615, Poco X7 Pro
    // и X8 Pro -- G720, драйвер r44-r49). После патча 001 прицел пропал и у других Mali (в патче 000 такие драйверы шли запасным
    // путём): список поколений не годится, прицел рисуется прямоугольниками на любом Mali -- они выглядят так же.
    g_render_gpu_lines_broken = g_render_gpu_mali;
    Msg("* GPU: %s, vendor 0x%04x, device 0x%08x, API %u.%u.%u, driver 0x%08x", props.deviceName, props.vendorID,
        props.deviceID, VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
        VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion);
    if (props.apiVersion >= VK_API_VERSION_1_2)
    {
        VkPhysicalDeviceDriverProperties driver{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES };
        VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
        props2.pNext = &driver;
        vkGetPhysicalDeviceProperties2(gpu, &props2);
        Msg("* GPU: драйвер '%s' (%s), id %d, conformance %u.%u.%u.%u", driver.driverName, driver.driverInfo,
            int(driver.driverID), driver.conformanceVersion.major, driver.conformanceVersion.minor,
            driver.conformanceVersion.subminor, driver.conformanceVersion.patch);
    }
    const VkPhysicalDeviceLimits& l = props.limits;
    Msg("* GPU: вершины -- привязок %u, атрибутов %u, шаг до %u, смещение до %u", l.maxVertexInputBindings,
        l.maxVertexInputAttributes, l.maxVertexInputBindingStride, l.maxVertexInputAttributeOffset);
    Msg("* GPU: uniform-буфер до %u, push %u, наборов %u, сэмплеров на стадию %u, текстура до %u", l.maxUniformBufferRange,
        l.maxPushConstantsSize, l.maxBoundDescriptorSets, l.maxPerStageDescriptorSamplers, l.maxImageDimension2D);
    Msg("* GPU: точность -- субпиксель %u, субтексель %u, mip %u, вьюпорт %u; анизотропия до %.0f, смещение LOD до %.1f",
        l.subPixelPrecisionBits, l.subTexelPrecisionBits, l.mipmapPrecisionBits, l.viewportSubPixelBits,
        l.maxSamplerAnisotropy, l.maxSamplerLodBias);
    Msg("* GPU: возможности -- анизотропия %d, BC %d, ETC2 %d, ASTC %d, float64 %d, int16 %d", int(features.samplerAnisotropy),
        int(features.textureCompressionBC), int(features.textureCompressionETC2), int(features.textureCompressionASTC_LDR),
        int(features.shaderFloat64), int(features.shaderInt16));

    // Форматы атрибутов вершин, которые выбирает vertex_format (vkBackend.cpp): буферная поддержка VERTEX_BUFFER.
    static const std::pair<VkFormat, pcstr> vertexFormats[] = {
        { VK_FORMAT_R32G32_SFLOAT, "R32G32_SFLOAT" }, { VK_FORMAT_R32G32B32_SFLOAT, "R32G32B32_SFLOAT" },
        { VK_FORMAT_R32G32B32A32_SFLOAT, "R32G32B32A32_SFLOAT" }, { VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM" },
        { VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM" }, { VK_FORMAT_R8G8B8A8_USCALED, "R8G8B8A8_USCALED" },
        { VK_FORMAT_R16G16_SSCALED, "R16G16_SSCALED" }, { VK_FORMAT_R16G16B16A16_SSCALED, "R16G16B16A16_SSCALED" },
        { VK_FORMAT_R16G16_SNORM, "R16G16_SNORM" }, { VK_FORMAT_R16G16B16A16_SNORM, "R16G16B16A16_SNORM" },
        { VK_FORMAT_R16G16_SFLOAT, "R16G16_SFLOAT" }, { VK_FORMAT_R16G16B16A16_SFLOAT, "R16G16B16A16_SFLOAT" },
    };
    string1024 missing{};
    for (const auto& [format, name] : vertexFormats)
    {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(gpu, format, &fp);
        if (!(fp.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))
        {
            xr_strcat(missing, " ");
            xr_strcat(missing, name);
        }
    }
    Msg("* GPU: форматы вершин без поддержки:%s", missing[0] ? missing : " нет");

    // Текстуры игры (BC), цели рендера и глубина: выборка с фильтрацией, вложение.
    static const std::pair<VkFormat, pcstr> imageFormats[] = {
        { VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1" }, { VK_FORMAT_BC2_UNORM_BLOCK, "BC2" },
        { VK_FORMAT_BC3_UNORM_BLOCK, "BC3" }, { VK_FORMAT_BC4_UNORM_BLOCK, "BC4" }, { VK_FORMAT_BC5_UNORM_BLOCK, "BC5" },
        { VK_FORMAT_R8G8B8A8_UNORM, "RGBA8" }, { VK_FORMAT_B8G8R8A8_UNORM, "BGRA8" }, { VK_FORMAT_R8G8_UNORM, "RG8" },
        { VK_FORMAT_R16_SFLOAT, "R16F" }, { VK_FORMAT_R16G16_SFLOAT, "RG16F" }, { VK_FORMAT_R32_SFLOAT, "R32F" },
        { VK_FORMAT_R32G32_SFLOAT, "RG32F" }, { VK_FORMAT_R32G32B32A32_SFLOAT, "RGBA32F" },
        { VK_FORMAT_R16G16B16A16_SFLOAT, "RGBA16F" }, { VK_FORMAT_D24_UNORM_S8_UINT, "D24S8" },
        { VK_FORMAT_D32_SFLOAT_S8_UINT, "D32S8" }, { VK_FORMAT_D32_SFLOAT, "D32" },
    };
    for (const auto& [format, name] : imageFormats)
    {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(gpu, format, &fp);
        const VkFormatFeatureFlags f = fp.optimalTilingFeatures;
        Msg("* GPU: %-8s выборка %d, фильтр %d, цвет %d, глубина %d, смешивание %d", name,
            int(!!(f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)), int(!!(f & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)),
            int(!!(f & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)), int(!!(f & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)),
            int(!!(f & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)));
    }
}

bool vk_check(VkResult result, pcstr what)
{
    if (result == VK_SUCCESS)
        return true;
    if (result == VK_ERROR_DEVICE_LOST)
        vk_fatal(what, int(result));
    Msg("! Vulkan: %s -> %d", what, int(result));
    return false;
}

} // namespace

void vk_fatal(pcstr what, int result)
{
    Msg("! Vulkan: FATAL %s -> %d (устройство потеряно или не отвечает)", what, result);
    // Для разбора зависаний видеочипа (вылеты 17.10 на S26 в одних и тех же местах): где и в каком кадре.
    Msg("! Vulkan: кадр %u, разрешение %ux%u, уровень %s, позиция камеры %.1f %.1f %.1f", Device.dwFrame, Device.dwWidth,
        Device.dwHeight, g_pGameLevel ? "загружен" : "нет", Device.vCameraPosition.x, Device.vCameraPosition.y,
        Device.vCameraPosition.z);
    vk_backend_crumbs_report();
    GPUDBG(gpudbg::report(what, result);)
#if defined(XR_PLATFORM_ANDROID) && RENDER != R_R1
    // Следующий запуск -- на «Статическом» (Engine.cpp), иначе на таком видеочипе игра падает снова и снова.
    {
        string_path marker;
        android_files_path(marker, sizeof marker, "gpu_lost.txt");
        if (marker[0])
        {
            if (FILE* f = fopen(marker, "wb"))
            {
                fprintf(f, "%s %d\n", what, result);
                fclose(f);
            }
        }
    }
#endif
    FlushLog();
    std::abort();
}

void vk_wait_fence(VkFence fence, pcstr what, u32 limit_ms)
{
    if (!fence || !HW.device)
        return;
    u32 waited = 0;
    for (;;)
    {
        const VkResult result = vkWaitForFences(HW.device, 1, &fence, VK_TRUE, 1000000000ull);
        if (result == VK_SUCCESS)
            return;
        if (result != VK_TIMEOUT)
            vk_fatal(what, int(result));
        waited += 1000;
        if (waited >= limit_ms)
            vk_fatal(what, int(VK_TIMEOUT));
    }
}

CHW::CHW()
{
    if (!ThisInstanceIsGlobal())
        return;

    Device.seqAppActivate.Add(this);
    Device.seqAppDeactivate.Add(this);
}

CHW::~CHW()
{
    if (!ThisInstanceIsGlobal())
        return;

    Device.seqAppActivate.Remove(this);
    Device.seqAppDeactivate.Remove(this);
}

void CHW::OnAppActivate()
{
    if (m_window)
        SDL_RestoreWindow(m_window);
}

void CHW::OnAppDeactivate()
{
#if defined(XR_PLATFORM_ANDROID)
    // Свернуть окно на Android -- значит открыть домашний экран: игра уходила
    // на рабочий стол при любой потере фокуса (клавиатура, окно разрешений).
    // Уход в фон система делает сама.
    return;
#endif
    if (m_window)
    {
        if (psDeviceMode.WindowStyle == rsFullscreen || psDeviceMode.WindowStyle == rsFullscreenBorderless)
            SDL_MinimizeWindow(m_window);
    }
}

void CHW::CreateDevice(SDL_Window* window)
{
    ZoneScoped;

    m_window = window;
    R_ASSERT(m_window);

    Caps.fTarget = D3DFMT_A8R8G8B8;
    Caps.fDepth = D3DFMT_D24S8;
    Caps.canRebuildTargets = true;

    // --- Экземпляр и поверхность ---
    unsigned extensionCount = 0;
    if (!SDL_Vulkan_GetInstanceExtensions(m_window, &extensionCount, nullptr))
    {
        Log("! Vulkan: SDL did not provide instance extensions:", SDL_GetError());
        return;
    }
    xr_vector<pcstr> instanceExtensions(extensionCount);
    SDL_Vulkan_GetInstanceExtensions(m_window, &extensionCount, instanceExtensions.data());

    VkApplicationInfo application{ VK_STRUCTURE_TYPE_APPLICATION_INFO };
    application.pApplicationName = Core.ApplicationTitle;
    application.pEngineName = "OpenXRay";
    application.apiVersion = VK_API_VERSION_1_3;

    if (!vk_adreno_init())
    {
        Msg("[vk] volk init failed");
        return;
    }

    VkInstanceCreateInfo instanceInfo{ VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    instanceInfo.pApplicationInfo = &application;
    instanceInfo.enabledExtensionCount = extensionCount;
    instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
    if (!vk_check(vkCreateInstance(&instanceInfo, nullptr, &instance), "vkCreateInstance"))
        return;
    volkLoadInstance(instance);

    if (!SDL_Vulkan_CreateSurface(m_window, instance, &surface))
    {
        Log("! Vulkan: could not create a surface:", SDL_GetError());
        return;
    }

    // --- Видеочип и очередь ---
    u32 gpuCount = 0;
    vkEnumeratePhysicalDevices(instance, &gpuCount, nullptr);
    xr_vector<VkPhysicalDevice> gpus(gpuCount);
    vkEnumeratePhysicalDevices(instance, &gpuCount, gpus.data());

    for (VkPhysicalDevice candidate : gpus)
    {
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(candidate, &properties);
        // 1.1 хватает: без 1.3 включается запасной путь на классических render pass
        // (imageless framebuffer -- ядро с 1.2 или расширение KHR на 1.1: Mali r32).
        // Хватает и Vulkan 1.0 (Mali-G52 на старых драйверах, PowerVR GE832x): путь на классических проходах без
        // расширенных запросов признаков. Принудительно проверить его на новом устройстве:
        // adb shell setprop debug.xray.vk_api10 1.
        if (properties.apiVersion < VK_API_VERSION_1_0)
            continue;

        u32 familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        xr_vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());

        for (u32 i = 0; i < familyCount; ++i)
        {
            VkBool32 presents = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &presents);
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && presents)
            {
                gpu = candidate;
                gpuProperties = properties;
                queueFamily = i;
                break;
            }
        }
        if (gpu)
            break;
    }

    if (!gpu)
    {
        Log("! Vulkan: no GPU with Vulkan that can present to this surface");
        return;
    }

    apiAtLeast11 = gpuProperties.apiVersion >= VK_API_VERSION_1_1;
#if defined(XR_PLATFORM_ANDROID)
    {
        char forced[PROP_VALUE_MAX]{};
        if (__system_property_get("debug.xray.vk_api10", forced) > 0 && forced[0] == '1')
        {
            apiAtLeast11 = false;
            Msg("* Vulkan: принудительно путь Vulkan 1.0 (debug.xray.vk_api10)");
        }
        else
        {
            // Второй шаг сторожа чёрного кадра: запасной путь не помог -- Vulkan 1.0.
            string_path marker;
            android_files_path(marker, sizeof marker, "vk_force_api10.txt");
            if (marker[0])
                if (FILE* f = fopen(marker, "rb"))
                {
                    fclose(f);
                    apiAtLeast11 = false;
                    Msg("* Vulkan: путь Vulkan 1.0 по просьбе сторожа чёрного кадра (vk_force_api10.txt)");
                }
        }
    }
#endif
    if (!apiAtLeast11)
        Msg("* Vulkan: устройство %u.%u -- путь Vulkan 1.0: классические проходы, без Features2/Properties2",
            VK_API_VERSION_MAJOR(gpuProperties.apiVersion), VK_API_VERSION_MINOR(gpuProperties.apiVersion));

    // --- Возможности ---
    u32 extensionPropertyCount = 0;
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &extensionPropertyCount, nullptr);
    xr_vector<VkExtensionProperties> extensionProperties(extensionPropertyCount);
    vkEnumerateDeviceExtensionProperties(gpu, nullptr, &extensionPropertyCount, extensionProperties.data());
    const auto hasExtension = [&](pcstr name)
    {
        for (const VkExtensionProperties& p : extensionProperties)
            if (0 == xr_strcmp(p.extensionName, name))
                return true;
        return false;
    };

    // Для плана: чтение G-буфера из памяти плиток без выгрузки (полноэкранные
    // проходы на 2560x1600 упираются в пропускную способность памяти).
    Msg("* Vulkan: dynamic_rendering_local_read %d, rasterization_order_attachment_access %d, "
        "shader_tile_image %d",
        int(hasExtension("VK_KHR_dynamic_rendering_local_read")),
        int(hasExtension("VK_EXT_rasterization_order_attachment_access")),
        int(hasExtension("VK_EXT_shader_tile_image")));

    xr_vector<pcstr> deviceExtensions{ VK_KHR_SWAPCHAIN_EXTENSION_NAME };
    hasDepthClipControl = apiAtLeast11 && hasExtension(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    if (hasDepthClipControl)
        deviceExtensions.push_back(VK_EXT_DEPTH_CLIP_CONTROL_EXTENSION_NAME);
    // Мобильные текстуры ASTC (vkTexture.cpp) видеочип по умолчанию распаковывает в FP16 -- вдвое больше места в
    // текстурном кэше, чем нужно 8-битным исходникам. С этим расширением -- в 8 бит на канал (совет ARM для Mali).
    hasAstcDecodeMode = apiAtLeast11 && hasExtension(VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME);
    if (hasAstcDecodeMode)
        deviceExtensions.push_back(VK_EXT_ASTC_DECODE_MODE_EXTENSION_NAME);
    hasStencilUsage = apiAtLeast11 && hasExtension(VK_EXT_SEPARATE_STENCIL_USAGE_EXTENSION_NAME);
    if (hasStencilUsage)
        deviceExtensions.push_back(VK_EXT_SEPARATE_STENCIL_USAGE_EXTENSION_NAME);
    Msg("* Vulkan: распаковка ASTC в 8 бит -- %s", hasAstcDecodeMode ? "да" : "нет");
    // Глубина, которую проход только проверяет, в память обратно не выгружается. Проверено только на Qualcomm.
    if (gpuProperties.vendorID == 0x5143)
    {
        for (pcstr name : { "VK_KHR_load_store_op_none", "VK_EXT_load_store_op_none", "VK_QCOM_render_pass_store_ops" })
        {
            if (!hasExtension(name))
                continue;
            deviceExtensions.push_back(name);
            hasStoreNone = true;
            break;
        }
        hasStoreNone = hasStoreNone || (apiAtLeast11 && gpuProperties.apiVersion >= VK_API_VERSION_1_3);
    }
    Msg("* Vulkan: проход без выгрузки нетронутой глубины -- %s", hasStoreNone ? "да" : "нет");

    VkPhysicalDeviceFeatures2 available{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    VkPhysicalDeviceVulkan12Features available12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    VkPhysicalDeviceVulkan13Features available13{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    VkPhysicalDeviceDepthClipControlFeaturesEXT availableClip{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT };
    // Структуры 1.3 в цепочку запроса только для устройств 1.3: на 1.2 они недопустимы.
    const bool device13 = apiAtLeast11 && gpuProperties.apiVersion >= VK_API_VERSION_1_3;
    const bool device12 = apiAtLeast11 && gpuProperties.apiVersion >= VK_API_VERSION_1_2;
    // На 1.1 imageless framebuffer -- расширение (с image_format_list) и своя структура признаков.
    const bool imagelessExtension = apiAtLeast11 && !device12 && hasExtension(VK_KHR_IMAGELESS_FRAMEBUFFER_EXTENSION_NAME) &&
        hasExtension(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
    VkPhysicalDeviceImagelessFramebufferFeatures availableImageless{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES };
    VkBaseOutStructure* featureTail = nullptr;
    const auto chain_available = [&](void* structure)
    {
        VkBaseOutStructure* next = static_cast<VkBaseOutStructure*>(structure);
        if (featureTail)
            featureTail->pNext = next;
        else
            available.pNext = next;
        featureTail = next;
    };
    if (device12)
        chain_available(&available12);
    else if (imagelessExtension)
        chain_available(&availableImageless);
    if (device13)
        chain_available(&available13);
    if (hasDepthClipControl)
        chain_available(&availableClip);
    // Переменная частота закраски (VRS): закраска одним запуском шейдера на
    // блок пикселей там, где картинка однородна.
#ifdef XR_GPU_DEBUG
    hasBufferMarker = hasExtension(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    if (hasBufferMarker)
        deviceExtensions.push_back(VK_AMD_BUFFER_MARKER_EXTENSION_NAME);
    hasDeviceFault = apiAtLeast11 && hasExtension(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
    if (hasDeviceFault)
        deviceExtensions.push_back(VK_EXT_DEVICE_FAULT_EXTENSION_NAME);
    Msg("* GPU-отладчик: метки вызовов %d, причина сбоя от драйвера %d", int(hasBufferMarker), int(hasDeviceFault));
#endif
    hasRenderPassTransform = apiAtLeast11 && hasExtension(VK_QCOM_RENDER_PASS_TRANSFORM_EXTENSION_NAME);
    if (hasRenderPassTransform)
        deviceExtensions.push_back(VK_QCOM_RENDER_PASS_TRANSFORM_EXTENSION_NAME);
    hasShadingRate = apiAtLeast11 && hasExtension(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR availableRate{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR };
    if (hasShadingRate)
    {
        void** tail = &available.pNext;
        while (*tail)
            tail = reinterpret_cast<void**>(&reinterpret_cast<VkBaseOutStructure*>(*tail)->pNext);
        *tail = &availableRate;
    }
    if (apiAtLeast11)
        vkGetPhysicalDeviceFeatures2(gpu, &available);
    else
        vkGetPhysicalDeviceFeatures(gpu, &available.features);

    legacyRendering = !(device13 && available13.dynamicRendering);
    // Mali со старым драйвером (rXXpY; номер выпуска -- в старших битах driverVersion) объявляет 1.3, но путь 1.3
    // рисует на нём не всё: бетатестер 20.10, Mali-G57 r40p0 (Vulkan 1.3.225) -- в меню нет кнопок и текста, в игре
    // вместо мира небо, ошибок в журнале нет. Mali-G57 r54p1 на пути 1.3 рисует верно, r32p1 (1.1) запасным путём --
    // тоже. Драйверы до r50 идут запасным путём: классические проходы -- то, под что Mali и сделан.
    // Mali-G6xx/G7xx (5-е поколение, G615 r44p1: бетатестер 28.10 -- на запасном пути не работал фонарь на R2) идут путём 1.3
    // как раньше; запасной путь нужен только Valhall первого поколения (G57 и старше).
    // Порог r44 (было r50): бетатестеры 28.10 -- на запасном пути с драйверами r44p1 (G615) и r49p1 (G52) фонарь не светил
    // (R2) и тёмным становился весь мир (R1); до введения порога (20.10) на пути 1.3 всё работало. r40p0 (G57) по-прежнему запасным.
    // Valhall 1-2 поколения (G57, G77, G68, G78) -- те же драйверы r49p1, что дают на пути 1.3 «прозрачные» дыры в зданиях
    // и склонах за кустами и деревьями (отбрасываемые по прозрачности пиксели листвы пишут глубину). Игрок 6.11: realme 11 Pro+
    // (Mali-G68 MC4, r49p1, Vulkan 1.3.278, ТЧ, R1 lite2) -- дом перед носом «растворён» полигонами кустов, ошибок в журнале
    // нет, как у G57 (HONOR, 1.11). Раньше G68/G78 по имени «Mali-G6/G7» считались «новыми» и всегда шли путём 1.3.
    const bool valhallOld = strstr(gpuProperties.deviceName, "Mali-G57") || strstr(gpuProperties.deviceName, "Mali-G68") ||
        strstr(gpuProperties.deviceName, "Mali-G77") || strstr(gpuProperties.deviceName, "Mali-G78");
    const bool newMali = !valhallOld && (strstr(gpuProperties.deviceName, "Mali-G6") || strstr(gpuProperties.deviceName, "Mali-G7"));
    // Mali-G57 (Dimensity 6300/6100, Helio G8x) -- Valhall первого поколения: порог остаётся r50. Бетатестер 1.11 (HONOR, G57 MC2,
    // драйвер r49p1, Vulkan 1.3.278): на пути 1.3 хвоя и кусты в Затоне -- чёрные рваные силуэты, дальние деревья -- одни контуры
    // (ЗП, R2); понижение порога до r44 (28.10) было ради G52 r49p1 и G615 r44p1 и G57 задело зря. G57 на запасном пути
    // (Infinix HOT 50, Vulkan 1.1.177) рисует верно.
    const bool g57 = valhallOld; // порог r50 (имя оставлено прежним)
    // Mali с драйвером r38p1 и старше (старше r42) на пути 1.3 рисует чёрный кадр -- меню с музыкой и чёрным экраном (Android 16,
    // где такие драйверы стали объявлять 1.3): Samsung A35 (Mali-G68 r38p1, 1.3.219), Redmi Note 13 Pro+ (Mali-G610 r38p1,
    // 1.3.219), раньше Mali-G57 r40p0. Диагностика вывода у игрока: кадр целиком чёрный (макс. 0), показ без ошибок. Poco X4 GT с
    // тем же r38p1, но Vulkan 1.1, идёт запасным путём и рисует верно. Правило -- по драйверу, а не по названию чипа: G610
    // считался «новым» Mali и шёл путём 1.3.
    if (!legacyRendering && gpuProperties.vendorID == 0x13b5 && (gpuProperties.driverVersion >> 22) < 42u)
    {
        Msg("* Vulkan: Mali, драйвер r%up%u (старше r42) -- запасной путь вместо 1.3", gpuProperties.driverVersion >> 22,
            (gpuProperties.driverVersion >> 12) & 0x3ff);
        legacyRendering = true;
    }
    if (!legacyRendering && !newMali && gpuProperties.vendorID == 0x13b5 &&
        (gpuProperties.driverVersion >> 22) < (g57 ? 50u : 44u))
    {
        Msg("* Vulkan: Mali, драйвер r%up%u -- запасной путь вместо 1.3", gpuProperties.driverVersion >> 22,
            (gpuProperties.driverVersion >> 12) & 0x3ff);
        legacyRendering = true;
    }
    // PowerVR Rogue (Imagination, vendorID 0x1010; Spreadtrum SC9863 / Unisoc, GE8322, драйвер Vulkan 1.3.216): игроки 18.11 --
    // ITEL A6610L (ЧН, два отчёта), SIGSEGV внутри vulkan.sp9863a.so (адрес 0xc) на первой же отрисовке интерфейса главного
    // меню, путь 1.3 с динамическим рендерингом (dynamic_rendering_local_read 0). Старые драйверы PowerVR объявляют 1.3, но
    // проходят только классические render pass -- берём запасной путь, как для старого Mali.
    // Imagination: шейдер yuv2rgb ронял драйвер BXM-8-256 и GE8322 на первом конвейере (GE8300 его собирает).
    {
        extern bool g_render_no_yuv_shader;
        g_render_no_yuv_shader = gpuProperties.vendorID == 0x1010 && !strstr(gpuProperties.deviceName, "GE8300");
#if defined(XR_PLATFORM_ANDROID)
        {
            // Проверка на любом устройстве: adb shell setprop debug.xray.vk_noyuv 1
            char forced[PROP_VALUE_MAX]{};
            if (__system_property_get("debug.xray.vk_noyuv", forced) > 0 && forced[0] == '1')
                g_render_no_yuv_shader = true;
        }
#endif
        if (g_render_no_yuv_shader)
            Msg("* Vulkan: PowerVR (%s) -- цвет роликов считает процессор, шейдер yuv2rgb не собирается",
                gpuProperties.deviceName);
    }
    if (!legacyRendering && gpuProperties.vendorID == 0x1010)
    {
        Msg("* Vulkan: PowerVR (%s), драйвер 0x%x -- запасной путь вместо 1.3", gpuProperties.deviceName,
            gpuProperties.driverVersion);
        legacyRendering = true;
    }
#if defined(XR_PLATFORM_ANDROID)
    // Принудительный запасной путь для проверки на устройстве с Vulkan 1.3:
    // adb shell setprop debug.xray.vk_legacy 1 (0 -- наоборот, путь 1.3 и на старом Mali).
    {
        char forced[PROP_VALUE_MAX]{};
        if (__system_property_get("debug.xray.vk_legacy", forced) > 0 && (forced[0] == '1' || forced[0] == '0'))
            legacyRendering = forced[0] == '1' || !(device13 && available13.dynamicRendering);
    }
    // Сторож чёрного кадра (vkr_screenshot.cpp) просит запасной путь на следующий запуск: файл vk_force_legacy.txt.
    if (!legacyRendering)
    {
        string_path marker;
        android_files_path(marker, sizeof marker, "vk_force_legacy.txt");
        if (marker[0])
            if (FILE* f = fopen(marker, "rb"))
            {
                fclose(f);
                Msg("* Vulkan: запасной путь по просьбе сторожа чёрного кадра (vk_force_legacy.txt)");
                legacyRendering = true;
            }
    }
#endif
    if (legacyRendering)
    {
        bool imageless = device12 ? available12.imagelessFramebuffer : availableImageless.imagelessFramebuffer;
#if defined(XR_PLATFORM_ANDROID)
        // Проверка пути без imageless на устройстве, где он есть: adb shell setprop debug.xray.vk_noimageless 1.
        {
            char forced[PROP_VALUE_MAX]{};
            if (__system_property_get("debug.xray.vk_noimageless", forced) > 0 && forced[0] == 0x31)
                imageless = false;
        }
#endif
        if (!imageless)
        {
            // Раньше здесь устройство не создавалось, и игра падала на первом буфере (Huawei MatePad BAH4-W09,
            // 22.10). Теперь -- обычные кадровые буферы под конкретные изображения.
            Log("* Vulkan: no dynamic rendering and no imageless framebuffer -- render passes with per-image framebuffers");
            imagelessFramebuffer = false;
        }
        // Запасной путь без VRS и без поворота прохода драйвером (оба -- расширения
        // Adreno/1.3-пути); итоговый кадр выводится обычным проходом.
        hasShadingRate = false;
        hasRenderPassTransform = false;
        Log("* Vulkan: legacy render-pass path (no dynamic rendering)");
    }
    if (hasShadingRate)
    {
        VkPhysicalDeviceFragmentShadingRatePropertiesKHR rateProps{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR };
        VkPhysicalDeviceProperties2 props2{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
        props2.pNext = &rateProps;
        vkGetPhysicalDeviceProperties2(gpu, &props2);
        shadingRateTexel = rateProps.maxFragmentShadingRateAttachmentTexelSize;
        Msg("* Vulkan: VRS -- на отрисовку %d, по примитиву %d, по карте %d (тайл %ux%u..%ux%u), с глубиной %d",
            int(availableRate.pipelineFragmentShadingRate), int(availableRate.primitiveFragmentShadingRate),
            int(availableRate.attachmentFragmentShadingRate),
            rateProps.minFragmentShadingRateAttachmentTexelSize.width,
            rateProps.minFragmentShadingRateAttachmentTexelSize.height,
            rateProps.maxFragmentShadingRateAttachmentTexelSize.width,
            rateProps.maxFragmentShadingRateAttachmentTexelSize.height,
            int(rateProps.fragmentShadingRateWithShaderDepthStencilWrites));
        hasShadingRate = availableRate.pipelineFragmentShadingRate;
        hasShadingRateAttachment = hasShadingRate && availableRate.attachmentFragmentShadingRate;
    }
    else
        Msg("* Vulkan: VRS не поддерживается");

    // vk_depth_clip 0 -- как на чипе без расширения (Mali): z переписывается в шейдере; проверка того пути на Adreno.
    hasDepthClipControl = hasDepthClipControl && availableClip.depthClipControl && g_vk_depth_clip != 0;

    VkPhysicalDeviceFeatures2 enabled{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2 };
    enabled.features.samplerAnisotropy = available.features.samplerAnisotropy;
    enabled.features.textureCompressionBC = available.features.textureCompressionBC;
    hasCullDistance = available.features.shaderCullDistance && gpuProperties.limits.maxCullDistances >= 7;
    enabled.features.shaderCullDistance = hasCullDistance ? VK_TRUE : VK_FALSE;
    Msg("* Vulkan: отсев треугольников вне света (cull distance) -- %s", hasCullDistance ? "да" : "нет");
    hasTextureBC = available.features.textureCompressionBC;
#if defined(XR_PLATFORM_ANDROID)
    // Путь Mali (BC распаковываются процессором) на устройстве с BC: adb shell setprop debug.xray.vk_nobc 1.
    {
        char forced[PROP_VALUE_MAX]{};
        if (__system_property_get("debug.xray.vk_nobc", forced) > 0 && forced[0] == 0x31)
        {
            hasTextureBC = false;
            Msg("* Vulkan: BC распаковываются процессором (debug.xray.vk_nobc)");
        }
    }
#endif
    enabled.features.independentBlend = available.features.independentBlend;
    enabled.features.fillModeNonSolid = available.features.fillModeNonSolid;
    // Точный счёт закрытых точек: движок сравнивает результат запроса с порогом,
    // а не только с нулём.
    enabled.features.occlusionQueryPrecise = available.features.occlusionQueryPrecise;
    // Счёт запусков фрагментного шейдера -- для замеров перерисовки (vk_profile).
    enabled.features.pipelineStatisticsQuery = available.features.pipelineStatisticsQuery;
    hasPipelineStatistics = available.features.pipelineStatisticsQuery;
    Msg("* Vulkan: pipelineStatisticsQuery %d", int(hasPipelineStatistics));

    VkPhysicalDeviceVulkan12Features enabled12{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES };
    enabled12.imagelessFramebuffer = legacyRendering && imagelessFramebuffer ? VK_TRUE : VK_FALSE;
    VkPhysicalDeviceImagelessFramebufferFeatures enabledImageless{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGELESS_FRAMEBUFFER_FEATURES };
    enabledImageless.imagelessFramebuffer = VK_TRUE;
    VkPhysicalDeviceVulkan13Features enabled13{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES };
    enabled13.dynamicRendering = VK_TRUE;
    enabled13.synchronization2 = available13.synchronization2;

    VkPhysicalDeviceDepthClipControlFeaturesEXT enabledClip{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_CONTROL_FEATURES_EXT };
    enabledClip.depthClipControl = VK_TRUE;

    // Цепочка: 1.2 (всегда) -> 1.3 (только путь 1.3) -> depth clip control.
    VkBaseOutStructure* enabledTail = nullptr;
    const auto chain_enabled = [&](void* structure)
    {
        VkBaseOutStructure* next = static_cast<VkBaseOutStructure*>(structure);
        if (enabledTail)
            enabledTail->pNext = next;
        else
            enabled.pNext = next;
        enabledTail = next;
    };
    if (device12)
        chain_enabled(&enabled12);
    else if (legacyRendering && imagelessFramebuffer)
    {
        chain_enabled(&enabledImageless);
        deviceExtensions.push_back(VK_KHR_IMAGE_FORMAT_LIST_EXTENSION_NAME);
        deviceExtensions.push_back(VK_KHR_IMAGELESS_FRAMEBUFFER_EXTENSION_NAME);
    }
    if (!legacyRendering)
        chain_enabled(&enabled13);
    if (hasDepthClipControl)
        chain_enabled(&enabledClip);

    const float priority = 1.0f;
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR enabledRate{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR };
    if (hasShadingRate)
    {
        deviceExtensions.push_back(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
        enabledRate.pipelineFragmentShadingRate = VK_TRUE;
        enabledRate.attachmentFragmentShadingRate = hasShadingRateAttachment ? VK_TRUE : VK_FALSE;
        void** tail = &enabled.pNext;
        while (*tail)
            tail = reinterpret_cast<void**>(&reinterpret_cast<VkBaseOutStructure*>(*tail)->pNext);
        *tail = &enabledRate;
    }

#ifdef XR_GPU_DEBUG
    VkPhysicalDeviceFaultFeaturesEXT enabledFault{ VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT };
    if (hasDeviceFault)
    {
        enabledFault.deviceFault = VK_TRUE;
        enabledFault.pNext = enabled.pNext;
        enabled.pNext = &enabledFault;
    }
#endif

    VkDeviceQueueCreateInfo queueInfo{ VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO };
    queueInfo.queueFamilyIndex = queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    VkDeviceCreateInfo deviceInfo{ VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO };
    // Vulkan 1.0: структура VkPhysicalDeviceFeatures2 в цепочке недопустима -- признаки отдельным указателем.
    if (apiAtLeast11)
        deviceInfo.pNext = &enabled;
    else
        deviceInfo.pEnabledFeatures = &enabled.features;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = u32(deviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
    if (!vk_check(vkCreateDevice(gpu, &deviceInfo, nullptr, &device), "vkCreateDevice"))
        return;

    vkGetDeviceQueue(device, queueFamily, 0, &queue);

    const auto device_proc = [this](pcstr name) { return vkGetDeviceProcAddr(device, name); };
    if (!legacyRendering)
    {
        cmdBeginRendering = reinterpret_cast<decltype(cmdBeginRendering)>(vkGetDeviceProcAddr(device, "vkCmdBeginRendering"));
        cmdEndRendering = reinterpret_cast<decltype(cmdEndRendering)>(vkGetDeviceProcAddr(device, "vkCmdEndRendering"));
        // Динамические состояния ядра 1.3: ими задаётся всё, что в Vulkan иначе
        // потребовало бы отдельного конвейера на каждое сочетание.
        cmdSetCullMode = reinterpret_cast<decltype(cmdSetCullMode)>(device_proc("vkCmdSetCullMode"));
        cmdSetFrontFace = reinterpret_cast<decltype(cmdSetFrontFace)>(device_proc("vkCmdSetFrontFace"));
        cmdSetPrimitiveTopology =
            reinterpret_cast<decltype(cmdSetPrimitiveTopology)>(device_proc("vkCmdSetPrimitiveTopology"));
        cmdSetDepthTestEnable = reinterpret_cast<decltype(cmdSetDepthTestEnable)>(device_proc("vkCmdSetDepthTestEnable"));
        cmdSetDepthWriteEnable =
            reinterpret_cast<decltype(cmdSetDepthWriteEnable)>(device_proc("vkCmdSetDepthWriteEnable"));
        cmdSetDepthCompareOp = reinterpret_cast<decltype(cmdSetDepthCompareOp)>(device_proc("vkCmdSetDepthCompareOp"));
        cmdSetStencilTestEnable =
            reinterpret_cast<decltype(cmdSetStencilTestEnable)>(device_proc("vkCmdSetStencilTestEnable"));
        cmdSetStencilOp = reinterpret_cast<decltype(cmdSetStencilOp)>(device_proc("vkCmdSetStencilOp"));
    }
    if (hasShadingRate)
    {
        cmdSetFragmentShadingRate = reinterpret_cast<decltype(cmdSetFragmentShadingRate)>(
            device_proc("vkCmdSetFragmentShadingRateKHR"));
        hasShadingRate = cmdSetFragmentShadingRate != nullptr;
    }

    if (hasBufferMarker)
        cmdWriteBufferMarker = reinterpret_cast<PFN_vkCmdWriteBufferMarkerAMD>(vkGetDeviceProcAddr(device, "vkCmdWriteBufferMarkerAMD"));
    if (!legacyRendering && (!cmdBeginRendering || !cmdEndRendering || !cmdSetCullMode || !cmdSetFrontFace ||
        !cmdSetPrimitiveTopology || !cmdSetDepthTestEnable || !cmdSetDepthWriteEnable || !cmdSetDepthCompareOp ||
        !cmdSetStencilTestEnable || !cmdSetStencilOp))
    {
        Log("! Vulkan: the driver does not export the core 1.3 commands");
        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
        return;
    }

    // --- Команды и синхронизация кадров ---
    VkCommandPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = queueFamily;
    if (!vk_check(vkCreateCommandPool(device, &poolInfo, nullptr, &commandPool), "vkCreateCommandPool"))
        return;

    for (FrameContext& frame : frames)
    {
        VkCommandBufferAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        allocInfo.commandPool = commandPool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        vk_check(vkAllocateCommandBuffers(device, &allocInfo, &frame.cmd), "vkAllocateCommandBuffers");

        VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        vk_check(vkCreateFence(device, &fenceInfo, nullptr, &frame.fence), "vkCreateFence");

        VkSemaphoreCreateInfo semaphoreInfo{ VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO };
        vk_check(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.imageAcquired), "vkCreateSemaphore");
        vk_check(vkCreateSemaphore(device, &semaphoreInfo, nullptr, &frame.renderFinished), "vkCreateSemaphore");
    }

    AdapterName = gpuProperties.deviceName;
    xr_sprintf(apiVersionString, "Vulkan %u.%u.%u", VK_API_VERSION_MAJOR(gpuProperties.apiVersion),
        VK_API_VERSION_MINOR(gpuProperties.apiVersion), VK_API_VERSION_PATCH(gpuProperties.apiVersion));
    OpenGLVersionString = apiVersionString;
    ShadingVersion = "SPIR-V 1.3";
    ComputeShadersSupported = false;

    Msg("* Vulkan: %s, %s, driver 0x%x, depth_clip_control %s, BC textures %s", AdapterName, apiVersionString,
        gpuProperties.driverVersion, hasDepthClipControl ? "yes" : "no",
        enabled.features.textureCompressionBC ? "yes" : "no");
    log_gpu_report(gpu, gpuProperties, available.features);

    pFB = 1;
    BackBufferCount = 1;

    // Поверхность может ещё не иметь размера -- тогда цепочка соберётся в Present.
    swapchainDirty = !CreateSwapchain();

    vk_backend_init();
}

void CHW::SwapchainSuboptimal()
{
#if defined(XR_PLATFORM_ANDROID)
    // Только четверть оборота в другую сторону: размер картинки тот же, меняется направление. Прочие причины
    // SUBOPTIMAL (кадр меньше панели) -- норма, пересборка по ним повторялась бы каждый кадр.
    const auto quarter = [](VkSurfaceTransformFlagBitsKHR t)
    { return t == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR || t == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR; };
    static u32 checked = 0;
    static VkSurfaceTransformFlagBitsKHR pending = VK_SURFACE_TRANSFORM_FLAG_BITS_MAX_ENUM_KHR;
    if (!quarter(swapchainTransform) || Device.dwTimeContinual - checked < 500)
        return;
    checked = Device.dwTimeContinual;
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps) != VK_SUCCESS || !quarter(caps.currentTransform) ||
        caps.currentTransform == swapchainTransform)
    {
        pending = VK_SURFACE_TRANSFORM_FLAG_BITS_MAX_ENUM_KHR;
        return;
    }
    if (pending != caps.currentTransform)
    {
        pending = caps.currentTransform;
        return;
    }
    pending = VK_SURFACE_TRANSFORM_FLAG_BITS_MAX_ENUM_KHR;
    Msg("* Vulkan: телефон перевернули, поворот 0x%x -> 0x%x -- цепочка показа пересобирается", u32(swapchainTransform),
        u32(caps.currentTransform));
    swapchainDirty = true;
#endif
}

bool CHW::CreateSwapchain()
{
    if (!device || !surface)
        return false;

    VkSurfaceCapabilitiesKHR caps{};
    const VkResult capsResult = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
    if (capsResult != VK_SUCCESS)
    {
        // В фоне поверхность потеряна, и так будет каждый кадр до возвращения.
        static VkResult reported = VK_SUCCESS;
        if (reported != capsResult)
        {
            reported = capsResult;
            Msg("~ Vulkan: поверхности нет (%d) -- кадры идут без вывода", int(capsResult));
        }
        return false;
    }

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX)
    {
        int w = 0, h = 0;
        SDL_Vulkan_GetDrawableSize(m_window, &w, &h);
        extent = { u32(w), u32(h) };
    }
    if (!extent.width || !extent.height)
        return false;

    swapchainTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
#if defined(XR_PLATFORM_ANDROID)
    // Кадр отдаётся в разрешении рендера и уже повёрнутым под панель.
    //
    // Панель у планшета портретная, игра -- альбомная. Неповёрнутый кадр
    // размера экрана дисплейный процессор взять не смог: слой уходил в
    // клиентскую композицию (dumpsys SurfaceFlinger: CLIENT, ROT_90), то есть
    // система каждый кадр поворачивала 2560x1600 видеочипом -- тем же, что
    // рисует игру, -- и добавляла кадр задержки. Повёрнутый кадр в разрешении
    // рендера дисплейный процессор только растягивает, это он делает сам.
    // Разрешение рендера при этом то же: растяжение до панели было и раньше,
    // только делалось копированием в изображение размера экрана.
    if (allowPreRotation)
    {
        const VkSurfaceTransformFlagBitsKHR current = caps.currentTransform;
        const bool quarter = current == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
            current == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
        const bool known = quarter || current == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ||
            current == VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        const u32 w = psDeviceMode.Width;
        const u32 h = psDeviceMode.Height;
        if (known && (caps.supportedTransforms & current) && w && h)
        {
            swapchainTransform = current;
            extent = quarter ? VkExtent2D{ h, w } : VkExtent2D{ w, h };
            extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
        }
    }
#endif

    u32 formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &formatCount, nullptr);
    xr_vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &formatCount, formats.data());
    if (formats.empty())
        return false;

    VkSurfaceFormatKHR format = formats[0];
    for (const VkSurfaceFormatKHR& f : formats)
    {
        if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR)
        {
            format = f;
            break;
        }
    }

    u32 modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &modeCount, nullptr);
    xr_vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &modeCount, modes.data());
    const auto supports = [&](VkPresentModeKHR mode)
    {
        return std::find(modes.begin(), modes.end(), mode) != modes.end();
    };

    // Без вертикальной синхронизации -- то же, что интервал 0 у GL-рендера:
    // кадр уходит на экран сразу, иначе замеры сравнивали бы разное.
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (!psDeviceFlags.test(rsVSync))
    {
        if (supports(VK_PRESENT_MODE_IMMEDIATE_KHR))
            presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if (supports(VK_PRESENT_MODE_MAILBOX_KHR))
            presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    swapchainVSync = psDeviceFlags.test(rsVSync);

    VkCompositeAlphaFlagBitsKHR compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    for (VkCompositeAlphaFlagBitsKHR candidate : { VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
             VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR })
    {
        if (caps.supportedCompositeAlpha & candidate)
        {
            compositeAlpha = candidate;
            break;
        }
    }

    u32 imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount && imageCount > caps.maxImageCount)
        imageCount = caps.maxImageCount;

    for (VkImageView view : swapchainViews)
        vkDestroyImageView(device, view, nullptr);
    swapchainViews.clear();
    swapchainImages.clear();

    VkSwapchainCreateInfoKHR info{ VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR };
    info.surface = surface;
    info.minImageCount = imageCount;
    info.imageFormat = format.format;
    info.imageColorSpace = format.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        (caps.supportedUsageFlags & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT)); // чтение своего пикселя в проходе
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;

    // Поворот: на Android его делает сам рендер (выше, swapchainTransform).
    // Иначе -- тождественный: кадр прямой, поворачивает система.
    const bool identity = 0 != (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR);
    info.preTransform = swapchainTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? swapchainTransform
        : identity ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
    info.compositeAlpha = compositeAlpha;
    info.presentMode = presentMode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = swapchain;

    VkSwapchainKHR created = VK_NULL_HANDLE;
    const VkResult result = vkCreateSwapchainKHR(device, &info, nullptr, &created);
    if (swapchain)
        vkDestroySwapchainKHR(device, swapchain, nullptr);
    swapchain = created;
    if (!vk_check(result, "vkCreateSwapchainKHR"))
        return false;

    ++swapchainSerial;
    swapchainFormat = format.format;
    swapchainExtent = extent;
    swapchainUsage = info.imageUsage;

    u32 count = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &count, nullptr);
    swapchainImages.resize(count);
    vkGetSwapchainImagesKHR(device, swapchain, &count, swapchainImages.data());

    for (VkImage image : swapchainImages)
    {
        VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = swapchainFormat;
        viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        VkImageView view = VK_NULL_HANDLE;
        vk_check(vkCreateImageView(device, &viewInfo, nullptr, &view), "vkCreateImageView");
        swapchainViews.push_back(view);
    }

    Msg("* Vulkan: swapchain %ux%u, format %d, %u images, present mode %d, transform 0x%x -> 0x%x", extent.width,
        extent.height, int(swapchainFormat), count, int(presentMode), u32(caps.currentTransform),
        u32(info.preTransform));
    return true;
}

void CHW::DestroySwapchain()
{
    if (!device)
        return;

    for (VkImageView view : swapchainViews)
        vkDestroyImageView(device, view, nullptr);
    swapchainViews.clear();
    swapchainImages.clear();

    if (swapchain)
    {
        vkDestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }
}

void CHW::DestroyDevice()
{
    if (device)
    {
        vk_device_wait_idle();
        // Ресурсы -- раньше устройства: после него их уже нечем удалить.
        vk_backend_shutdown();
        vk_resources_shutdown();
        DestroySwapchain();

        for (FrameContext& frame : frames)
        {
            vkDestroySemaphore(device, frame.imageAcquired, nullptr);
            vkDestroySemaphore(device, frame.renderFinished, nullptr);
            vkDestroyFence(device, frame.fence, nullptr);
            frame = {};
        }

        vkDestroyCommandPool(device, commandPool, nullptr);
        commandPool = VK_NULL_HANDLE;

        vkDestroyDevice(device, nullptr);
        device = VK_NULL_HANDLE;
    }

    if (surface)
    {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }

    if (instance)
    {
        vkDestroyInstance(instance, nullptr);
        instance = VK_NULL_HANDLE;
    }

    gpu = VK_NULL_HANDLE;
    pFB = 0;
}

// Есть ли у окна нативная поверхность.
//
// While the application is in the background Android destroys the window's
// surface, and SDL hands the driver a null ANativeWindow: the call crashes
// inside vkCreateAndroidSurfaceKHR rather than returning an error. The pointer
// that would be dereferenced is exactly the one asked about here.
bool CHW::WindowHasSurface() const
{
#if defined(XR_PLATFORM_ANDROID)
    if (!m_window)
        return false;
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(m_window, &info))
        return false;
    return info.info.android.window != nullptr;
#else
    return m_window != nullptr;
#endif
}

void CHW::Reset()
{
    ZoneScoped;

    if (!device)
        return;

    if (!WindowHasSurface())
    {
        // Окна пока нет: приложение в фоне. Кадры идут без вывода.
        vk_device_wait_idle(); // кадры в работе ещё ссылаются на картинки цепочки
        DestroySwapchain();
        swapchainDirty = true;
        return;
    }

    // Сброс приходит и после возврата из фона, когда Android уже уничтожил
    // старую поверхность окна. Цепочка показа привязана к поверхности, так что
    // пересоздаются обе.
    vk_device_wait_idle();
    DestroySwapchain();

    if (surface)
    {
        vkDestroySurfaceKHR(instance, surface, nullptr);
        surface = VK_NULL_HANDLE;
    }

    if (!SDL_Vulkan_CreateSurface(m_window, instance, &surface))
    {
        // В фоне окна нет -- это не беда, попробуем ещё раз следующим кадром.
        static bool complained = false;
        if (!complained)
        {
            complained = true;
            Log("~ Vulkan: поверхность пока не создаётся:", SDL_GetError());
        }
        surface = VK_NULL_HANDLE;
        swapchainDirty = true;
        return;
    }

    VkBool32 presents = VK_FALSE;
    vkGetPhysicalDeviceSurfaceSupportKHR(gpu, queueFamily, surface, &presents);
    if (!presents)
        Log("! Vulkan: the queue cannot present to the new surface");

    swapchainDirty = !CreateSwapchain();
}

void CHW::SetPrimaryAttributes(u32& windowFlags)
{
    windowFlags |= SDL_WINDOW_VULKAN;
}

IRender::RenderContext CHW::GetCurrentContext() const
{
    // Контекста в смысле GL у Vulkan нет: устройством можно пользоваться из
    // любого потока, с собственной синхронизацией.
    return IRender::PrimaryContext;
}

int CHW::MakeContextCurrent(IRender::RenderContext /*context*/) const
{
    return 0;
}

void CHW::BeginScene() {}
void CHW::EndScene() {}

void CHW::Present()
{
    // Без поверхности кадр всё равно доводится до конца: движок рисует и в
    // фоне, а его команды кто-то должен отправить.
    if (!device)
        return;


    static u64 frames_total = 0, last_report = 0, sum_frame = 0, sum_present = 0, prev_end = 0, sum_draw = 0;
    static u64 sum_textures = 0, sum_descriptors = 0, sum_pipelines = 0, sum_states = 0;
    static u64 sum_fence = 0, sum_acquire = 0, sum_submit = 0, sum_show = 0, sum_upload = 0;
    const u64 frame_start = CPU::QPC();
    if (prev_end)
        sum_frame += frame_start - prev_end;

    // Сколько из кадра поток действительно считал, а сколько ждал.
    //
    // Wall time alone cannot tell a frame that waits for the GPU from one where
    // the thread is busy building it. The thread's own clock can: it stops while
    // the thread sleeps on a fence or on the presentation engine.
    const auto thread_cpu_ns = []
    {
        timespec ts;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return u64(ts.tv_sec) * 1000000000ull + u64(ts.tv_nsec);
    };
    static u64 cpu_prev_end = 0, sum_frame_cpu = 0, sum_present_cpu = 0;
    const u64 cpu_start = thread_cpu_ns();
    if (cpu_prev_end)
        sum_frame_cpu += cpu_start - cpu_prev_end;


    // Вертикальную синхронизацию переключают из настроек и из консоли, а она --
    // это режим показа, заданный при сборке цепочки: значит, пересобрать.
    if (swapchain && swapchainVSync != psDeviceFlags.test(rsVSync))
        swapchainDirty = true;

    if (swapchainDirty || !swapchain)
    {
        vk_device_wait_idle();
        swapchainDirty = !CreateSwapchain();

        // Цепочка не собралась -- скорее всего, Android уничтожил поверхность,
        // когда приложение ушло в фон, и она уже не оживёт. Пересобираем её с
        // нынешним окном; пока приложение в фоне, окна нет и попытка ничего не
        // стоит, поэтому пробуем не чаще четырёх раз в секунду.
        if (swapchainDirty)
        {
            static u32 lastAttempt = 0;
            if (Device.dwTimeContinual - lastAttempt > 250 || !lastAttempt)
            {
                lastAttempt = Device.dwTimeContinual;
                Reset();
            }
        }
    }

    // Текстуры, загруженные за кадр, уходят на видеочип до его команд.
    const u64 uploadStarted = g_vk_profile ? CPU::QPC() : 0;
    vk_upload_flush();
    if (g_vk_profile)
        sum_upload += CPU::QPC() - uploadStarted;

    ScreenshotCaptureGameSave();

    // Кадр закрывается в бэкенде: он владеет командным буфером, знает, какой
    // проход открыт, и копирует готовую цель на экран.
    vk_backend_present(RCache.get_present_FB());

#if defined(XR_PLATFORM_ANDROID)
    prev_end = CPU::QPC();
    sum_present += prev_end - frame_start;
    sum_draw += vk_backend_draw_ticks();
    {
        u64 textures = 0, descriptors = 0, pipelines = 0, states = 0;
        vk_backend_draw_breakdown(textures, descriptors, pipelines, states);
        sum_textures += textures;
        sum_descriptors += descriptors;
        sum_pipelines += pipelines;
        sum_states += states;
    }
    cpu_prev_end = thread_cpu_ns();
    sum_present_cpu += cpu_prev_end - cpu_start;
    ++frames_total;
    // Подробный замер: сплошной (vk_profile 2) или окнами по 90 кадров раз в 3600 (vk_profile 1).
    g_vk_profile = g_vk_profile_req >= 2 ? 1 : (g_vk_profile_req && frames_total % 3600 < 90 ? 1 : 0);
    // Сводка производительности (perf_report): отрисовки и треугольники кадра, раз в 60 кадров -- память.
    if (g_perf_report > 0)
    {
        u32 draws = 0, passes = 0, pipelines = 0, skipped = 0;
        vk_backend_stats(draws, passes, pipelines, skipped);
        g_perf_draws = draws;
        g_perf_polys = RCache.stat.render.polys;
        if (frames_total % 60 == 0)
        {
            u64 reserved = 0, used = 0;
            vk_memory_stats(reserved, used);
            g_perf_vram_mb = u32(used >> 20);
            g_perf_tex_mb = u32(vk_resources_texture_bytes() >> 20);
        }
    }
    // Живая консоль читается всегда, отчёт о кадре -- только по просьбе
    // (vk_profile или perf_log): у игрока он лишь писал бы файл журнала.
    // Живая консоль -- каждые 30 кадров, даже когда отчёт пишется реже (perf_log без vk_profile).
    static u64 last_poll = 0;
    if (frames_total - last_poll >= 30 && (g_vk_profile || g_perf_log))
    {
        last_poll = frames_total;
        android_poll_console();
        android_poll_diag();
    }
    if (frames_total - last_report >= 30 && !(g_vk_profile || g_perf_log))
    {
        last_report = frames_total;
        sum_frame = sum_present = sum_frame_cpu = sum_present_cpu = sum_draw = 0;
        sum_textures = sum_descriptors = sum_pipelines = sum_states = 0;
        sum_upload = 0;
        android_poll_console();
        android_poll_diag();
    }
    // Отчёт -- раз в 300 кадров (несколько секунд): каждые 30 кадров журнал рос на десятки строк в секунду.
    // Замеры идут всё время, отчёт их только сводит.
    if (frames_total - last_report >= 300u)
    {
        const double freq = double(CPU::qpc_freq) / 1000.0;
        const double n = double(frames_total - last_report);
        u32 draws = 0, passes = 0, pipelines = 0, skipped = 0;
        vk_backend_stats(draws, passes, pipelines, skipped);
        u32 issued = 0, answered = 0, hidden = 0;
        vk_backend_query_stats(issued, answered, hidden);
        UNUSED(hidden);
        // Кадр целиком -- вместе с выводом: без него число сравнивало бы разное,
        // потому что у Vulkan в выводе живёт ожидание вертикальной синхронизации.
        const double whole = double(sum_frame + sum_present);
        Msg("* Vulkan: frame %.1f ms (%.0f fps) | draws %u (движок %u), passes %u, pipelines %u, skipped %u | "
            "запросы %u/%u, полигонов %u, деталей %u | %ux%u -> %ux%u | SoC %d C | запас %.2f",
            whole / n / freq, 1000.0 * n * freq / (whole > 0 ? whole : 1), draws,
            RCache.stat.render.calls, passes, pipelines, skipped, answered, issued,
            RCache.stat.render.polys, RImplementation.BasicStats.DetailCount,
            Device.dwWidth, Device.dwHeight, swapchainExtent.width, swapchainExtent.height, android_soc_temp(),
            double(android_thermal_headroom()));
        if (frames_total % 300 == 0)
            vk_resources_report();
        if (g_vk_profile && frames_total % 90 == 0)
            vk_backend_prog_report(90.0); // накоплено с прошлого отчёта программ -- 90 кадров
        {
            u64 fence = 0, acquire = 0, submitted = 0, shown = 0;
            vk_backend_present_breakdown(fence, acquire, submitted, shown);
            sum_fence += fence;
            sum_acquire += acquire;
            sum_submit += submitted;
            sum_show += shown;
            Msg("* Vulkan:   ожидания: загрузки %.1f, ограждение %.1f, картинка %.1f, отправка %.1f, вывод %.1f мс",
                double(sum_upload) / n / freq,
                double(sum_fence) / n / freq, double(sum_acquire) / n / freq, double(sum_submit) / n / freq,
                double(sum_show) / n / freq);
            sum_fence = sum_acquire = sum_submit = sum_show = sum_upload = 0;
        }
        Msg("* Vulkan:   в отрисовках: текстуры %.1f, наборы %.1f, конвейеры %.1f, состояния %.1f мс",
            double(sum_textures) / n / freq, double(sum_descriptors) / n / freq, double(sum_pipelines) / n / freq,
            double(sum_states) / n / freq);
        sum_textures = sum_descriptors = sum_pipelines = sum_states = 0;
        Msg("* Vulkan:   счёт потока: кадр %.1f мс, вывод %.1f мс | отрисовки %.1f мс, вывод целиком %.1f мс",
            double(sum_frame_cpu) / n / 1000000.0, double(sum_present_cpu) / n / 1000000.0,
            double(sum_draw) / n / freq, double(sum_present) / n / freq);
        last_report = frames_total;
        sum_frame = 0;
        sum_present = 0;
        sum_frame_cpu = 0;
        sum_present_cpu = 0;
        sum_draw = 0;
        android_poll_console();
        android_poll_diag();
    }
#else
    g_vk_profile = g_vk_profile_req >= 2 ? 1 : 0; // на ПК -- только сплошной замер
#endif
}

DeviceState CHW::GetDeviceState() const
{
    return DeviceState::Normal;
}

std::pair<u32, u32> CHW::GetSurfaceSize()
{
    return
    {
        psDeviceMode.Width,
        psDeviceMode.Height
    };
}

bool CHW::ThisInstanceIsGlobal() const
{
    return this == &HW;
}

void CHW::BeginPixEvent(pcstr /*name*/) const {}
void CHW::EndPixEvent() const {}
} // namespace xray::render::RENDER_NAMESPACE
