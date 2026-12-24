#include "vk_adreno.h"
#include <SDL.h>
#include <SDL_vulkan.h>

#if defined(__ANDROID__) && defined(__aarch64__)
#include <cstdlib>
#include <dlfcn.h>
#include <sys/stat.h>
#include <android/log.h>
#include <SDL_syswm.h>
#include <adrenotools/driver.h>

#define VKA_LOG(...) __android_log_print(ANDROID_LOG_INFO, "vk_adreno", __VA_ARGS__)

static void* g_adreno_handle = nullptr;

static std::string ensure_trailing_slash(std::string p)
{
    if (!p.empty() && p.back() != '/')
        p.push_back('/');
    return p;
}

static bool init_impl(const char* arg_dir, const char* arg_so)
{
    const char* env_dir = std::getenv("XR_VK_DRIVER_DIR");
    const char* env_so  = std::getenv("XR_VK_DRIVER_SO");
    const char* env_hook = std::getenv("XR_VK_HOOK_DIR");
    const char* env_tmp  = std::getenv("XR_VK_TMP_DIR");

    std::string dir = (arg_dir && arg_dir[0]) ? arg_dir : (env_dir ? env_dir : "");
    std::string so  = (arg_so  && arg_so[0])  ? arg_so  : (env_so  ? env_so  : "");

    if (!dir.empty() && !so.empty())
    {
        dir = ensure_trailing_slash(dir);
        std::string hook_dir = ensure_trailing_slash(env_hook ? env_hook : "");
        std::string tmp_dir = ensure_trailing_slash(
            (env_tmp && env_tmp[0]) ? env_tmp :
            (SDL_AndroidGetInternalStoragePath() ? std::string(SDL_AndroidGetInternalStoragePath()) + "/vk_tmp" : ""));
        if (!tmp_dir.empty())
            mkdir(tmp_dir.c_str(), 0700);

        VKA_LOG("trying custom: dir=%s so=%s hook=%s tmp=%s",
                dir.c_str(), so.c_str(), hook_dir.c_str(), tmp_dir.c_str());

        if (hook_dir.empty() || hook_dir.find(".apk!") != std::string::npos)
        {
            VKA_LOG("invalid hook_dir (%s); set useLegacyPackaging=true and XR_VK_HOOK_DIR",
                    hook_dir.c_str());
        }
        else
        {
            dlerror();
            // Сигнатуру и флаги сверь с локальным include/adrenotools/driver.h
            g_adreno_handle = adrenotools_open_libvulkan(
                RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM,
                tmp_dir.c_str(), hook_dir.c_str(), dir.c_str(), so.c_str(),
                nullptr, nullptr);

            if (g_adreno_handle)
            {
                auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
                    dlsym(g_adreno_handle, "vkGetInstanceProcAddr"));
                if (gipa)
                {
                    volkInitializeCustom(gipa);
                    if (vkCreateInstance && vkGetInstanceProcAddr)
                    {
                        VKA_LOG("custom driver loaded OK");
                        return true;
                    }
                    VKA_LOG("custom gipa returned null vkCreateInstance, closing");
                }
                else
                {
                    VKA_LOG("dlsym(vkGetInstanceProcAddr) failed: %s", dlerror());
                }
                dlclose(g_adreno_handle);
                g_adreno_handle = nullptr;
            }
            else
            {
                VKA_LOG("adrenotools_open_libvulkan failed: %s", dlerror());
            }
        }
        VKA_LOG("falling back to system Vulkan");
    }

    VkResult res = volkInitialize();
    VKA_LOG("system volkInitialize() -> %d (vkCreateInstance=%p, gipa=%p)",
            static_cast<int>(res),
            reinterpret_cast<void*>(vkCreateInstance),
            reinterpret_cast<void*>(vkGetInstanceProcAddr));
    return res == VK_SUCCESS && vkCreateInstance && vkGetInstanceProcAddr;
}

bool vk_adreno_init(const char* driver_dir, const char* driver_so)
{
    static bool done = false, ok = false;
    if (!done)
    {
        done = true;
        ok = init_impl(driver_dir, driver_so);
    }
    return ok;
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
    static bool done = false, ok = false;
    if (!done)
    {
        done = true;
        ok = (volkInitialize() == VK_SUCCESS);
    }
    return ok;
}

bool vk_adreno_create_surface(SDL_Window* window, VkInstance instance, VkSurfaceKHR* out_surface)
{
    return SDL_Vulkan_CreateSurface(window, instance, out_surface) == SDL_TRUE;
}

#endif
