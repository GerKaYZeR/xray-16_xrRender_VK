#include "vk_adreno.h"
#include <SDL.h>
#include <SDL_vulkan.h>

#if defined(__ANDROID__) && defined(__aarch64__)
#include <dlfcn.h>
#include <sys/stat.h>
#include <SDL_syswm.h>
#include <adrenotools/driver.h>

static void* g_adreno_handle = nullptr;

static std::string get_own_lib_dir()
{
    Dl_info info{};
    if (dladdr((void*)&get_own_lib_dir, &info) && info.dli_fname)
    {
        std::string p = info.dli_fname;
        auto pos = p.rfind('/');
        if (pos != std::string::npos)
            return p.substr(0, pos + 1);
    }
    return {};
}

bool vk_adreno_init(const char* driver_dir, const char* driver_so)
{
    if (driver_dir && driver_so && driver_dir[0] != '\0' && driver_so[0] != '\0')
    {
        const char* internal_path = SDL_AndroidGetInternalStoragePath();
        std::string tmp_dir = std::string(internal_path ? internal_path : "") + "/tmp/";
        mkdir(tmp_dir.c_str(), 0700);

        std::string drv_path = driver_dir;
        if (!drv_path.empty() && drv_path.back() != '/')
            drv_path += '/';

        std::string hook_dir = get_own_lib_dir();

        // Проверь сигнатуру и флаги в твоём include/adrenotools/driver.h
        g_adreno_handle = adrenotools_open_libvulkan(
            RTLD_NOW | RTLD_LOCAL,
            ADRENOTOOLS_DRIVER_CUSTOM,
            tmp_dir.c_str(),
            hook_dir.c_str(),
            drv_path.c_str(),
            driver_so,
            nullptr,
            nullptr
        );

        if (g_adreno_handle)
        {
            auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                dlsym(g_adreno_handle, "vkGetInstanceProcAddr")
            );
            if (gipa)
            {
                volkInitializeCustom(gipa);
                return true;
            }
        }
    }

    // Фоллбек на системный драйвер, если кастомный не задан или не загрузился
    return volkInitialize() == VK_SUCCESS;
}

bool vk_adreno_create_surface(SDL_Window* window, VkInstance instance, VkSurfaceKHR* out_surface)
{
    SDL_SysWMinfo wmInfo;
    SDL_VERSION(&wmInfo.version);
    if (!SDL_GetWindowWMInfo(window, &wmInfo))
        return false;

    VkAndroidSurfaceCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    createInfo.window = wmInfo.info.android.window;

    return vkCreateAndroidSurfaceKHR(instance, &createInfo, nullptr, out_surface) == VK_SUCCESS;
}

#else

bool vk_adreno_init(const char*, const char*)
{
    return volkInitialize() == VK_SUCCESS;
}

bool vk_adreno_create_surface(SDL_Window* window, VkInstance instance, VkSurfaceKHR* out_surface)
{
    return SDL_Vulkan_CreateSurface(window, instance, out_surface) == SDL_TRUE;
}

#endif
