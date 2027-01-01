#include "stdafx.h"

#if defined(XR_PLATFORM_ANDROID)
#include "PerfReport.h"
#include "AndroidOverride.h"
#include "IGame_Level.h"
#include "xrCore/AndroidAlignFix.h"

#include <dirent.h>
#include <unistd.h>
#include <ctime>
#include <cmath>
#include <mutex>
#include <thread>

#include <SDL.h>

ENGINE_API int g_perf_report = 10;
ENGINE_API float g_perf_gpu_ms = -1.f;
ENGINE_API u32 g_perf_draws = 0;
ENGINE_API u32 g_perf_polys = 0;
ENGINE_API u32 g_perf_tex_mb = 0;
ENGINE_API u32 g_perf_vram_mb = 0;
ENGINE_API std::atomic<u32> g_perf_bc_textures{ 0 };
ENGINE_API std::atomic<u64> g_perf_bc_bytes{ 0 };

namespace
{
u64 thread_cpu_ns()
{
    timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return u64(ts.tv_sec) * 1000000000ull + u64(ts.tv_nsec);
}

bool read_text(pcstr path, char* buf, size_t size)
{
    FILE* f = fopen(path, "r");
    if (!f)
        return false;
    const size_t n = fread(buf, 1, size - 1, f);
    fclose(f);
    buf[n] = 0;
    while (n && (buf[strlen(buf) - 1] == '\n' || buf[strlen(buf) - 1] == ' '))
        buf[strlen(buf) - 1] = 0;
    return buf[0] != 0;
}

long long read_number(pcstr path)
{
    char buf[64];
    return read_text(path, buf, sizeof(buf)) ? atoll(buf) : -1;
}

// Что набрал поток кадра за окно. Пишется только из потока кадра.
struct frame_window
{
    u64 start{};
    u32 frames{};
    xr_vector<float> ms;
    double frame{}, wait{}, logic{}, render{}, tasks{}, cpu{};
    double gpu{};
    u32 gpuFrames{};
    u64 draws{}, polys{};
    u32 slow{}; // кадров длиннее 33 мс
    u32 longLogged{};
};
frame_window s_window;
u64 s_cpuPrev = 0;

// То, что уходит в фоновый поток: файлы /proc и /sys читаются там, чтобы не дёргать кадр.
struct summary
{
    double seconds{};
    u32 frames{};
    float p50{}, p95{}, p99{}, worst{};
    double frame{}, wait{}, logic{}, render{}, tasks{}, cpu{}, gpu{};
    u32 slow{};
    u64 draws{}, polys{};
    string64 level{};
    Fvector pos{};
    bool paused{};
    u32 width{}, height{};
};

struct thread_sample
{
    int tid;
    u64 ticks;
    char name[20];
};

std::mutex s_systemLock; // окна идут раз в несколько секунд, но потоки отчёта не должны пересечься
xr_vector<thread_sample> s_threadsPrev;
u64 s_threadsPrevAt = 0;

void sample_threads(xr_vector<thread_sample>& out)
{
    out.clear();
    DIR* dir = opendir("/proc/self/task");
    if (!dir)
        return;
    while (const dirent* e = readdir(dir))
    {
        if (e->d_name[0] < '0' || e->d_name[0] > '9')
            continue;
        string128 path;
        xr_sprintf(path, "/proc/self/task/%s/stat", e->d_name);
        char buf[512];
        if (!read_text(path, buf, sizeof(buf)))
            continue;
        const char* open = strchr(buf, '(');
        const char* close = strrchr(buf, ')');
        if (!open || !close || close < open)
            continue;
        thread_sample s{};
        s.tid = atoi(e->d_name);
        const size_t len = std::min<size_t>(size_t(close - open - 1), sizeof(s.name) - 1);
        memcpy(s.name, open + 1, len);
        s.name[len] = 0;
        // После имени: состояние (3), ..., utime (14), stime (15).
        unsigned long long user = 0, system = 0;
        if (sscanf(close + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu", &user, &system) == 2)
        {
            s.ticks = user + system;
            out.push_back(s);
        }
    }
    closedir(dir);
}

// Частота и загрузка видеочипа: у каждого производителя свой файл, и большинство закрыто от приложений.
// Ищем один раз; что не открылось -- не пишем.
pcstr find_readable(std::initializer_list<pcstr> paths)
{
    for (pcstr path : paths)
    {
        char buf[64];
        if (read_text(path, buf, sizeof(buf)))
            return path;
    }
    return nullptr;
}

void report_system(const summary& s)
{
    std::scoped_lock guard(s_systemLock);

    const double n = double(s.frames);
    const double frame = s.frame / n, wait = s.wait / n, busy = std::max(frame - wait, 0.0);
    const double gpu = s.gpu;
    pcstr verdict = "смешанно (ни видеочип, ни поток кадра не заняты весь кадр)";
    if (gpu > 0 && gpu >= frame * 0.85)
        verdict = "видеочип";
    else if (busy >= frame * 0.85)
        verdict = "поток кадра (процессор)";

    Msg("* Замер %.0f с [%s%s, %.0f %.0f %.0f, %ux%u]: кадр %.1f мс (%.0f FPS) | медиана %.1f, 95%% %.1f, 99%% %.1f, "
        "макс %.1f мс | длиннее 33 мс: %u из %u",
        s.seconds, s.level, s.paused ? ", пауза" : "", s.pos.x, s.pos.y, s.pos.z, s.width, s.height, frame,
        frame > 0 ? 1000.0 / frame : 0.0, s.p50, s.p95, s.p99, s.worst, s.slow, s.frames);
    string64 gpuText;
    if (gpu > 0)
        xr_sprintf(gpuText, "%.1f мс", gpu);
    else
        xr_strcpy(gpuText, "нет замера");
    Msg("*   поток кадра: работа %.1f мс (логика %.1f, рендер %.1f, задачи %.1f), счёт ЦП %.1f, ожидания %.1f мс | "
        "видеочип %s | упор: %s | очередь SDL %d",
        busy, s.logic / n, s.render / n, s.tasks / n, s.cpu / n, wait, gpuText, verdict,
        SDL_PeepEvents(nullptr, 0, SDL_PEEKEVENT, SDL_FIRSTEVENT, SDL_LASTEVENT));

#ifdef XR_ALIGN_FIX
    char places[400];
    if (xr_align::report(places, sizeof(places)))
        Msg("*   невыровненных обращений исправлено: %s", places);
#endif

    // Память: процесс и система.
    long long rssMb = -1, availMb = -1;
    {
        char buf[128];
        if (read_text("/proc/self/statm", buf, sizeof(buf)))
        {
            unsigned long long size = 0, resident = 0;
            if (sscanf(buf, "%llu %llu", &size, &resident) == 2)
                rssMb = (long long)(resident * u64(sysconf(_SC_PAGESIZE)) >> 20);
        }
        if (FILE* f = fopen("/proc/meminfo", "r"))
        {
            char line[128];
            while (fgets(line, sizeof(line), f))
            {
                unsigned long long kb = 0;
                if (sscanf(line, "MemAvailable: %llu kB", &kb) == 1)
                {
                    availMb = (long long)(kb >> 10);
                    break;
                }
            }
            fclose(f);
        }
    }
    Msg("*   отрисовок %.0f, треугольников %.0f тыс. | текстуры %u МБ (BC распаковано: %u шт., %u МБ), видеопамять %u МБ | "
        "процесс %lld МБ, свободно в системе %lld МБ",
        double(s.draws) / n, double(s.polys) / n / 1000.0, g_perf_tex_mb, g_perf_bc_textures.load(),
        u32(g_perf_bc_bytes.load() >> 20), g_perf_vram_mb, rssMb, availMb);

    // Частоты ядер (МГц), один раз -- их потолок.
    const long cpus = std::clamp(sysconf(_SC_NPROCESSORS_CONF), 1L, 16L);
    string256 freqs{};
    {
        static bool maxLogged = false;
        if (!maxLogged)
        {
            maxLogged = true;
            string256 maxs{};
            for (long i = 0; i < cpus; ++i)
            {
                string128 path;
                xr_sprintf(path, "/sys/devices/system/cpu/cpu%ld/cpufreq/cpuinfo_max_freq", i);
                const long long khz = read_number(path);
                string16 part;
                xr_sprintf(part, " %lld", khz > 0 ? khz / 1000 : -1);
                xr_strcat(maxs, part);
            }
            Msg("* Замер: потолки частот ядер, МГц:%s", maxs);
        }
        for (long i = 0; i < cpus; ++i)
        {
            string128 path;
            xr_sprintf(path, "/sys/devices/system/cpu/cpu%ld/cpufreq/scaling_cur_freq", i);
            const long long khz = read_number(path);
            string16 part;
            xr_sprintf(part, " %lld", khz > 0 ? khz / 1000 : -1);
            xr_strcat(freqs, part);
        }
    }
    static pcstr gpuFreqPath = find_readable({ "/sys/kernel/ged/hal/current_freqency", "/sys/class/misc/mali0/device/cur_freq",
        "/sys/class/kgsl/kgsl-3d0/gpuclk", "/sys/kernel/gpu/gpu_clock" });
    static pcstr gpuLoadPath = find_readable({ "/sys/kernel/ged/hal/gpu_utilization",
        "/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage", "/sys/kernel/gpu/gpu_busy", "/sys/class/misc/mali0/device/utilization" });
    char gpuFreq[64] = "закрыто", gpuLoad[64] = "закрыто";
    if (gpuFreqPath)
        read_text(gpuFreqPath, gpuFreq, sizeof(gpuFreq));
    if (gpuLoadPath)
        read_text(gpuLoadPath, gpuLoad, sizeof(gpuLoad));

    // Потоки процесса: доля одного ядра за окно, самые занятые.
    xr_vector<thread_sample> threads;
    sample_threads(threads);
    const u64 now = CPU::QPC();
    string512 busiest{};
    if (s_threadsPrevAt)
    {
        const double seconds = double(now - s_threadsPrevAt) / double(CPU::qpc_freq);
        const double hz = double(sysconf(_SC_CLK_TCK));
        xr_vector<std::pair<double, pcstr>> load;
        for (const thread_sample& t : threads)
        {
            const auto prev = std::find_if(s_threadsPrev.begin(), s_threadsPrev.end(),
                [&](const thread_sample& p) { return p.tid == t.tid; });
            const u64 before = prev != s_threadsPrev.end() ? prev->ticks : 0;
            const double percent = double(t.ticks - std::min(before, t.ticks)) / hz / seconds * 100.0;
            if (percent >= 5.0)
                load.emplace_back(percent, t.name);
        }
        std::sort(load.begin(), load.end(), [](const auto& l, const auto& r) { return l.first > r.first; });
        double total = 0;
        for (const auto& l : load)
            total += l.first;
        for (size_t i = 0; i < load.size() && i < 6; ++i)
        {
            string64 part;
            xr_sprintf(part, "%s%s %.0f%%", i ? ", " : " ", load[i].second, load[i].first);
            xr_strcat(busiest, part);
        }
        string32 sum;
        xr_sprintf(sum, " | всего %.0f%% ядра", total);
        xr_strcat(busiest, sum);
    }
    s_threadsPrev.swap(threads);
    s_threadsPrevAt = now;

    Msg("*   нагрев: SoC %d C, запас %.2f | ядра, МГц:%s | видеочип: частота %s, загрузка %s | потоки:%s",
        android_soc_temp(), double(android_thermal_headroom()), freqs, gpuFreq, gpuLoad, busiest);
}
} // namespace

ENGINE_API void perf_report_frame(u64 frame, u64 wait, u64 logic, u64 render, u64 tasks)
{
    // Разности меток времени у вызывающего беззнаковые: если метка конца кадра ещё не поставлена (загрузка, пауза,
    // смена уровня), разность оборачивается в 1,8e19 мс и портит среднее и процентили. Всё дольше 10 с -- обрыв.
    const u64 sane = u64(CPU::qpc_freq) * 10;
    if (frame > sane)
        return;
    if (wait > sane)
        wait = 0;
    if (logic > sane)
        logic = 0;
    if (render > sane)
        render = 0;
    if (tasks > sane)
        tasks = 0;
    const u64 cpuNow = thread_cpu_ns();
    const u64 cpu = s_cpuPrev ? cpuNow - s_cpuPrev : 0;
    s_cpuPrev = cpuNow;
    if (g_perf_report <= 0)
    {
        s_window = {};
        return;
    }

    const double toMs = 1000.0 / double(CPU::qpc_freq);
    frame_window& w = s_window;
    const u64 now = CPU::QPC();
    if (!w.start)
    {
        w.start = now;
        w.ms.reserve(4096);
    }
    const float ms = float(double(frame) * toMs);
    ++w.frames;
    if (w.ms.size() < 4096)
        w.ms.push_back(ms);
    w.frame += ms;
    w.wait += double(wait) * toMs;
    w.logic += double(logic) * toMs;
    w.render += double(render) * toMs;
    w.tasks += double(tasks) * toMs;
    w.cpu += double(cpu) / 1e6;
    if (g_perf_gpu_ms >= 0)
    {
        w.gpu += g_perf_gpu_ms;
        ++w.gpuFrames;
    }
    w.draws += g_perf_draws;
    w.polys += g_perf_polys;
    if (ms > 33.4f)
        ++w.slow;

    // Долгий кадр -- сразу, с разбивкой: в средних за окно его не видно.
    if (ms > 100.f && w.longLogged < 3)
    {
        ++w.longLogged;
        Msg("* Замер: долгий кадр %.0f мс -- логика %.1f, рендер %.1f (ожидания %.1f), задачи %.1f мс", ms,
            double(logic) * toMs, double(render) * toMs, double(wait) * toMs, double(tasks) * toMs);
    }

    if (double(now - w.start) * toMs < g_perf_report * 1000.0 || w.frames < 2)
        return;

    summary s;
    s.seconds = double(now - w.start) * toMs / 1000.0;
    s.frames = w.frames;
    std::sort(w.ms.begin(), w.ms.end());
    const size_t count = w.ms.size();
    s.p50 = w.ms[count / 2];
    s.p95 = w.ms[std::min(count - 1, count * 95 / 100)];
    s.p99 = w.ms[std::min(count - 1, count * 99 / 100)];
    s.worst = w.ms.back();
    s.frame = w.frame;
    s.wait = w.wait;
    s.logic = w.logic;
    s.render = w.render;
    s.tasks = w.tasks;
    s.cpu = w.cpu;
    s.gpu = w.gpuFrames ? w.gpu / w.gpuFrames : -1.0;
    s.slow = w.slow;
    s.draws = w.draws;
    s.polys = w.polys;
    xr_strcpy(s.level, g_pGameLevel ? g_pGameLevel->name().c_str() : "меню");
    s.pos = Device.vCameraPosition;
    s.paused = Device.Paused();
    s.width = Device.dwWidth;
    s.height = Device.dwHeight;

    xr_vector<float> keep;
    keep.swap(w.ms);
    w = {};
    w.start = now;
    keep.clear();
    w.ms.swap(keep);

    std::thread([s] { report_system(s); }).detach();
}
#endif
