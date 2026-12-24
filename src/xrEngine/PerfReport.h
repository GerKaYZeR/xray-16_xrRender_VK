#pragma once

#if defined(XR_PLATFORM_ANDROID)
#include <atomic>

// Сводка производительности в журнал: раз в perf_report секунд (0 -- выключено), по умолчанию -- раз в 10 с.
//
// Журнал бетатестера с чужого телефона -- единственное, что у нас есть, а включать замеры консолью игроки не
// умеют. Поэтому сводка пишется всегда и коротко (четыре строки на окно): длина кадра и рывки, поток кадра и
// видеочип по отдельности, во что упирается кадр, нагрузка потоков процесса, частоты, нагрев, память, текстуры.
// Подробные разборы остаются отдельными командами: frame_profile, vk_profile, perf_log.
ENGINE_API extern int g_perf_report;

// Заполняет рендер (Vulkan). Время видеочипа -- последний измеренный кадр (мс; меньше нуля -- замера нет).
ENGINE_API extern float g_perf_gpu_ms;
ENGINE_API extern u32 g_perf_draws;
ENGINE_API extern u32 g_perf_polys;
ENGINE_API extern u32 g_perf_tex_mb;
ENGINE_API extern u32 g_perf_vram_mb;
// Текстуры BC, распакованные на процессоре (чип BC не читает): штук и байт после распаковки.
ENGINE_API extern std::atomic<u32> g_perf_bc_textures;
ENGINE_API extern std::atomic<u64> g_perf_bc_bytes;

// Конец кадра. Всё в тиках QPC: весь кадр, ожидания потока кадра (видеочип, показ), логика, рендер,
// дожидание параллельных задач.
ENGINE_API void perf_report_frame(u64 frame, u64 wait, u64 logic, u64 render, u64 tasks);
#endif
