#pragma once

// Видеопамять Vulkan-рендера.
//
// Выделять память под каждый буфер и каждую текстуру отдельно нельзя: у
// драйвера предел числа выделений (maxMemoryAllocationCount), а уровень игры --
// это тысячи текстур. Память берётся крупными блоками по типам и раздаётся
// кусками; ресурс крупнее порога получает свой блок.
//
// На планшете вся память общая (одна куча, типы DEVICE_LOCAL | HOST_VISIBLE),
// поэтому буферы пишутся прямо в неё: host-блоки отображены постоянно. Текстуры
// с оптимальной раскладкой процессору не видны -- они идут через промежуточный
// буфер (vkResources.cpp).

namespace xray::render::RENDER_NAMESPACE
{
enum class vk_memory_usage
{
    device, // только для видеочипа: изображения
    host,   // видна процессору и отображена: буферы, промежуточные буферы
};

struct vk_allocation
{
    VkDeviceMemory memory{};
    VkDeviceSize offset{};
    VkDeviceSize size{};
    void* mapped{}; // начало выделения, если память отображена
    u32 block{ u32(-1) };
    u32 type{};
};

// linear -- буфер, иначе изображение с оптимальной раскладкой. Vulkan запрещает
// класть их в один блок ближе, чем bufferImageGranularity: соседство портит
// содержимое (на Adreno текстура читается пустой), поэтому блоки не смешиваются.
bool vk_memory_allocate(const VkMemoryRequirements& requirements, vk_memory_usage usage, vk_allocation& out,
    bool linear = true);
void vk_memory_free(vk_allocation& allocation);
// Отдать драйверу освобождённые блоки, которые держались про запас (старше 3 с, либо все).
void vk_memory_trim(u32 now_ms, bool all);
void vk_memory_stats(u64& reserved, u64& used);
void vk_memory_shutdown();
} // namespace xray::render::RENDER_NAMESPACE
