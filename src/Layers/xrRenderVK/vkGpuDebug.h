#pragma once
// Отладчик GPU: что движок отдаёт видеочипу и на каком вызове видеочип встал.
//
// Только отладочная сборка (cmake -DXRAY_GPU_DEBUG=ON): в обычной здесь пусто и в отрисовке нет ни одной лишней проверки.
//   vk_gpu_debug 0 -- выключен; 1 -- проверки и метка в конце каждого 16-го вызова: виновник с точностью до десятков;
//                     2 -- метки в начале и в конце каждого: виновник точно. Но метка «начато» в Turnip заставляет чип дождаться
//                     всего, что было до неё (865: 60 -> 33 кадра), и неисправность из-за наложения вызовов с ней не поймать;
//   vk_gpu_report  -- записать отчёт сейчас;
//   vk_gpu_test N  -- в следующем кадре вызов N станет заведомо бесконечным: проверка самого отладчика.
// Отчёт -- logs/gpu_hang_ММДД_ЧЧММСС.txt, коротко -- в журнале.

#ifdef XR_GPU_DEBUG
#include "vkBackend.h"

namespace xray::render::RENDER_NAMESPACE::gpudbg
{
extern int g_level, g_test;

struct draw_info
{
    const vk_draw_desc* draw{};
    const vk_program_runtime* runtime{};
    VkPipeline pipeline{};
    VkDescriptorSet set{};
    VkBuffer globals{};
    u32 globalsOffset{};
    const void* globalsData{}; // отображённая память: то, что прочтёт видеочип
    const VkViewport* viewport{};
    const VkRect2D* scissor{};
    u32 width{}, height{}, pass{};
    bool blend{};
};

// Вокруг каждой отрисовки. begin вернёт число экземпляров: 1, а для vk_gpu_test -- заведомо непосильное.
u32 draw_begin(VkCommandBuffer cmd, const draw_info& info);
void draw_end(VkCommandBuffer cmd, u32 context);
// Прочие команды видеочипу (копии, вывод на экран): what -- постоянная строка.
void command(VkCommandBuffer cmd, u32 context, pcstr what, GLuint texture = 0);

// Пачка загрузки текстур: свои метки в своём буфере команд.
void upload_begin(VkCommandBuffer cmd);
void upload_end(VkCommandBuffer cmd);

// Жизнь картинок и буферов: набор или вызов, который ссылается на удалённое, -- находка.
void view_born(VkImageView view);
void retired(VkImageView view, VkBuffer buffer);   // удаление назначено, новым вызовам нельзя
void destroyed(VkImageView view, VkBuffer buffer); // удалено
void set_written(VkDescriptorSet set, const VkDescriptorImageInfo* images, u32 count);

// Что менялось перед зависанием: загрузки, выгрузки, смена уровней.
void event(pcstr what, GLuint texture, u32 a = 0, u32 b = 0);

void report(pcstr why, int result);
void shutdown();
} // namespace xray::render::RENDER_NAMESPACE::gpudbg

#define GPUDBG(...) __VA_ARGS__
#else
#define GPUDBG(...)
#endif
