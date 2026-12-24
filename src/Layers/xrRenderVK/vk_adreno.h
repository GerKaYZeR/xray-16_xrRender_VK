#pragma once
#include <string>

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include "volk.h"

struct SDL_Window;

// Инициализирует volk (на Android arm64 пытается загрузить кастомный Turnip через libadrenotools)
// driver_dir: путь до папки с распакованным драйвером внутри /data/data/<pkg>/files/drv/
// driver_so: имя .so файла из meta.json (например, "libvulkan_freedreno.so")
bool vk_adreno_init(const char* driver_dir = nullptr, const char* driver_so = nullptr);

// Создает VkSurfaceKHR через загруженный volk (минуя системный SDL_Vulkan_CreateSurface на Android)
bool vk_adreno_create_surface(SDL_Window* window, VkInstance instance, VkSurfaceKHR* out_surface);
