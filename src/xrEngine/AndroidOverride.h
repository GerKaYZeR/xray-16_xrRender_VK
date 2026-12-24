#pragma once

#if defined(XR_PLATFORM_ANDROID)

// Файлы настроек, которые можно положить на устройство с компьютера.
//
// Where such a file lives is not obvious, and getting it wrong is silent: a
// failed fopen returns null and the caller carries on with its defaults. Both
// callers got it wrong the same way -- Core.ApplicationPath is SDL's internal
// base path, not the directory the launcher points the file system at, and
// adb cannot write there at all. So android.ltx and render.txt were both read
// from nowhere, and every experiment run through them measured the defaults
// while appearing to measure something else.
//
// $fs_root$ is not usable either: update_path hands back a backslash-
// delimited path. Hence: try the candidates in turn and log which answered.
ENGINE_API FILE* android_open_override(pcstr name);
// <папка данных приложения>/<name> (XRAY_APP_PATH); пустая строка, если папки нет.
ENGINE_API void android_files_path(pstr out, size_t size, pcstr name);

// Консольные команды, принимаемые на ходу, и температура кристалла.
//
// Both exist because measuring on this device was measuring the wrong thing.
// A run started right after another run comes out a quarter slower -- 24 ms
// against 30 -- whatever the settings are, because the chip is hot; two
// settings compared one after the other compare the temperature. So the frame
// report now carries the temperature that produced it, and settings can be
// changed inside a single run, with the two variants alternating under one
// thermal state instead of sitting in two different ones.
//
// The command file is read when its size or its modification time changes,
// which is what adb push leaves behind, and it is polled from the frame
// report -- once every thirty frames, so a stat() call costs nothing.
ENGINE_API void android_poll_console();
ENGINE_API void android_run_console_queue(); // команды живой консоли -- в начале кадра, вне параллельных задач
ENGINE_API void android_poll_diag();
ENGINE_API void android_report_previous_run();
ENGINE_API int android_soc_temp();

#endif

#if defined(XR_PLATFORM_ANDROID)
// ADPF: подсказки планировщику о работе потока кадра и тепловой запас.
//
// The frame is held by the GPU, and the frame thread spends a third of the
// frame waiting for it. Without a hint the CPU governor sees a busy thread and
// keeps the big cores clocked up, burning the power budget the GPU shares with
// them -- and the GPU is what throttles when the chip heats up (20 ms of GPU
// work cold against 24 ms hot). A performance hint session tells the system
// how long the thread really works and what period it has to fit into, so the
// cores can run slower. Missing on older systems -- then it all stays silent.
//
// workNs -- время работы потока кадра без ожиданий, targetNs -- период кадра.
ENGINE_API void android_perf_frame(u64 workNs, u64 targetNs);
// Тепловой запас на ближайшие секунды (1.0 -- порог сильного троттлинга),
// NaN, если система его не даёт. Читается не чаще раза в секунду.
ENGINE_API float android_thermal_headroom();
ENGINE_API extern int g_android_adpf;
// Ожидания потока кадра за кадр (рендер добавляет, кадр забирает), в тиках QPC.
ENGINE_API extern u64 g_frame_wait_ticks;
// Медленный делегат: смещение его функции в библиотеке (имя -- через addr2line).
ENGINE_API void android_log_slow_delegate(pcstr what, const fastdelegate::FastDelegate0<>& delegate, double ms);
#endif
