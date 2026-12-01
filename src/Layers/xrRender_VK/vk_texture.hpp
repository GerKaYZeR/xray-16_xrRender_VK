#pragma once

#include "vk_core.hpp"
#include <string>

// Возвращает набор дескрипторов (текстура + сэмплер) для имени текстуры из UI-шейдера.
// Файл .dds загружается при первом запросе и кешируется. Если файла нет
// (видео, анимации .seq и т.п.) или формат не поддержан, возвращается белая текстура.
VkDescriptorSet vk_texture_get(VkDeviceContext& ctx, const char* name,
                              uint32_t* outWidth = nullptr, uint32_t* outHeight = nullptr);

// Освобождает все текстуры. Вызывается из vk_shutdown.
void vk_texture_shutdown(VkDeviceContext& ctx);
