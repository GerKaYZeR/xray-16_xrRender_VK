#include "stdafx.h"
#include <string>
#include <vector>
#include <chrono>
#include <thread>
#include <mutex>
#include <atomic>

#if defined(XR_PLATFORM_ANDROID)

#include "AndroidOverride.h"
#include "xrScriptEngine/script_engine.hpp"
#include "XR_IOConsole.h"
#include "IGame_Level.h"

#include <dirent.h>
#include <dlfcn.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
// <app files dir>/<name>. MainActivity hands the app's external files dir to
// the engine as -xrpath, and entry_point.cpp puts it into XRAY_APP_PATH. The
// package name is not written into the code, so the same code serves both
// Clear Sky and Call of Pripyat.
void android_app_files_path(pstr out, size_t size, pcstr name)
{
    pcstr root = getenv("XRAY_APP_PATH");
    if (!root || !root[0])
    {
        out[0] = '\0';
        return;
    }
    const size_t len = xr_strlen(root);
    strconcat(size, out, root, (len && root[len - 1] == '/') ? "" : "/", name);
}
} // namespace

ENGINE_API void android_files_path(pstr out, size_t size, pcstr name)
{
    android_app_files_path(out, size, name);
}

ENGINE_API FILE* android_open_override(pcstr name)
{
    string_path candidates[3];
    FS.update_path(candidates[0], "$fs_root$", name);
    strconcat(sizeof candidates[1], candidates[1], Core.ApplicationPath, name);
    android_app_files_path(candidates[2], sizeof candidates[2], name);

    for (const auto& candidate : candidates)
    {
        if (FILE* f = fopen(candidate, "rb"))
        {
            Msg("* Android: настройки из %s", candidate);
            return f;
        }
    }

    return nullptr;
}

// События системы, которые пишет Java-часть (SDLActivity.diag): снимок экрана, просьбы освободить память,
// клавиши громкости. Переносим их в журнал и стираем файл. Не чаще раза в полсекунды.
ENGINE_API void android_poll_diag()
{
    static u32 next = 0;
    if (Device.dwTimeContinual < next)
        return;
    next = Device.dwTimeContinual + 500;

    // Память раз в 2 с (20.10, вылеты без записи у бетатестеров): свободно в системе и занято игрой. Строка уходит
    // и в журнал событий (без буфера), так что перед закрытием игры системой видно, как таяла память.
    static u32 next_mem = 0;
    if (Device.dwTimeContinual >= next_mem)
    {
        next_mem = Device.dwTimeContinual + 2000;
        long avail_kb = -1, rss_kb = -1, swap_kb = -1;
        if (FILE* m = fopen("/proc/meminfo", "rb"))
        {
            char l[128];
            while (fgets(l, sizeof l, m))
                if (sscanf(l, "MemAvailable: %ld kB", &avail_kb) == 1)
                    break;
            fclose(m);
        }
        if (FILE* s = fopen("/proc/self/status", "rb"))
        {
            char l[128];
            while (fgets(l, sizeof l, s))
            {
                sscanf(l, "VmRSS: %ld kB", &rss_kb);
                sscanf(l, "VmSwap: %ld kB", &swap_kb);
            }
            fclose(s);
        }
        // Подробности (3.11): RssAnon/RssFile, куча malloc, куча Lua, число карт памяти. Читать smaps_rollup и maps
        // дорого (ядро обходит таблицы страниц), поэтому раз в 60 с, а не каждые 2.
        static u32 mem_detail = 0;
        char detail[256]{};
        bool detail_in_thread = false;
        if (mem_detail++ % 30 == 0)
        {
            // Подробности собирает отдельный поток: smaps_rollup обходит таблицы страниц процесса на 1,6-2 ГБ -- 40-50 мс,
            // и они приходились на главный поток раз в 10 с (рывок кадра, разбор 9.11). Строку печатает сам поток.
            static std::atomic_bool mem_detail_thread{ false };
            if (!mem_detail_thread.exchange(true))
            {
                detail_in_thread = true;
                const long lua_kb = GEnv.ScriptEngine ? GEnv.ScriptEngine->lua_memory_kb() : -1;
                std::thread([avail_kb, rss_kb, swap_kb, lua_kb]() {
                    char detail[256]{};
                    {
                long anon_kb = -1, file_kb = -1, shmem_kb = -1, pss_kb = -1;
                if (FILE* r = fopen("/proc/self/smaps_rollup", "rb"))
                {
                    char l[128];
                    while (fgets(l, sizeof l, r))
                    {
                        if (sscanf(l, "Pss: %ld kB", &pss_kb) == 1)
                            continue;
                        // Эти ключи есть в smaps_rollup новых ядер; иначе -- /proc/self/status ниже.
                        sscanf(l, "Rss_Anon: %ld kB", &anon_kb);
                        sscanf(l, "Rss_File: %ld kB", &file_kb);
                        sscanf(l, "Rss_Shmem: %ld kB", &shmem_kb);
                    }
                    fclose(r);
                }
                if (anon_kb < 0 || file_kb < 0)
                {
                    if (FILE* s2 = fopen("/proc/self/status", "rb"))
                    {
                        char l[128];
                        while (fgets(l, sizeof l, s2))
                        {
                            sscanf(l, "RssAnon: %ld kB", &anon_kb);
                            sscanf(l, "RssFile: %ld kB", &file_kb);
                            sscanf(l, "RssShmem: %ld kB", &shmem_kb);
                        }
                        fclose(s2);
                    }
                }
                // mallinfo2 есть с Android 13; на старых -- mallinfo (int, обрезается на 2 ГБ).
                long heap_mb = -1;
                using mallinfo2_fn = struct mallinfo2 (*)();
                static const auto mi2 = reinterpret_cast<mallinfo2_fn>(dlsym(RTLD_DEFAULT, "mallinfo2"));
                if (mi2)
                    heap_mb = long(mi2().uordblks >> 20);
                else
                    heap_mb = long(unsigned(mallinfo().uordblks) >> 20);
                long maps = 0;
                if (FILE* m = fopen("/proc/self/maps", "rb"))
                {
                    char buf[16384];
                    size_t n;
                    while ((n = fread(buf, 1, sizeof buf, m)) > 0)
                        for (size_t i = 0; i < n; ++i)
                            maps += buf[i] == '\n';
                    fclose(m);
                }
                snprintf(detail, sizeof detail, " | RssAnon %ld МБ, RssFile %ld МБ, Shmem %ld МБ, Pss %ld МБ, куча malloc %ld МБ, Lua %ld МБ, карт %ld",
                    anon_kb / 1024, file_kb / 1024, shmem_kb / 1024, pss_kb / 1024, heap_mb, lua_kb / 1024, maps);
                    }
                    Msg("* Память: свободно в системе %ld МБ, игра занимает %ld МБ (в подкачке %ld МБ)%s", avail_kb / 1024,
                        rss_kb / 1024, swap_kb / 1024, detail);
                    mem_detail_thread.store(false);
                }).detach();
            }
        }
        if (!detail_in_thread)
            Msg("* Память: свободно в системе %ld МБ, игра занимает %ld МБ (в подкачке %ld МБ)%s", avail_kb / 1024,
                rss_kb / 1024, swap_kb / 1024, detail);
        // В кольцо событий -- раз в 10 с, чтобы не вытесняла спавн, частицы и постэффекты.
        static u32 mem_marks = 0;
        if (mem_marks++ % 5 == 0)
            xr_mark_event("память: свободно %ld МБ, игра %ld МБ", avail_kb / 1024, rss_kb / 1024);
    }

    static string_path path{};
    if (!path[0])
        android_app_files_path(path, sizeof path, "android_diag.txt");
    struct stat st;
    if (stat(path, &st) != 0 || st.st_size <= 0)
        return;
    FILE* f = fopen(path, "rb");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof line, f))
    {
        pstr end = line + xr_strlen(line);
        while (end > line && (end[-1] == '\n' || end[-1] == '\r'))
            *--end = '\0';
        if (line[0])
            Msg("* Система Android: %s", line);
    }
    fclose(f);
    unlink(path);
}

// Прошлый запуск: стек вылета из xr_events.log (прошлая сессия в нём; его пишет обработчик сигналов в log.cpp) или, если
// записи о выходе нет, -- последние строки: система закрыла игру сама (почти всегда нехватка памяти).
// Бетатестеры присылают только этот журнал -- теперь в нём есть и прошлый вылет (20.10).
// Состояние игры в журнал вылета (7.12): уровень, камера, FPS. Читаются только простые поля -- во время игры
// ничего не стоит. Регистрируется при запуске, вызывается обработчиком сигналов.
static void android_crash_context(int fd)
{
    char line[320];
    const char* level = "-";
    if (g_pGameLevel)
        level = g_pGameLevel->name().c_str() ? g_pGameLevel->name().c_str() : "-";
    const int len = snprintf(line, sizeof line,
        "    уровень %s, камера %.1f %.1f %.1f, FPS %.1f, пауза %d, разрешение %ux%u\n", level,
        Device.vCameraPosition.x, Device.vCameraPosition.y, Device.vCameraPosition.z, (Device.fTimeDeltaReal > 0.f ? 1.f / Device.fTimeDeltaReal : 0.f), int(Device.Paused()),
        u32(Device.dwWidth), u32(Device.dwHeight));
    if (len > 0)
        (void)!::write(fd, line, size_t(len < int(sizeof line) ? len : int(sizeof line) - 1));
}

// Строка, которую прошлый запуск сам процитировал из ещё более раннего («02:45:39.842 [29945 #0] !   …»): вылет или выход в
// ней -- не его. Без проверки один вылет переходил из журнала в журнал, и о нём сообщал каждый следующий запуск.
static bool android_quoted_line(pcstr line)
{
    if (line[0] != '!')
    {
        pcstr end = strstr(line, "] ");
        if (!end || end - line > 40)
            return false;
        line = end + 2;
    }
    return 0 == strncmp(line, "!   ", 4);
}

ENGINE_API void android_report_previous_run()
{
    xr_set_crash_context(android_crash_context);
    pcstr text = xr_events_previous_session();
    if (!text || !text[0])
        return;
    const size_t size = xr_strlen(text);
    pcstr p = size > 262144 ? text + size - 262144 : text;
    xr_vector<xr_string> lines;
    bool crash = false, clean = false;
    size_t crash_at = 0;
    while (*p)
    {
        pcstr nl = strchr(p, '\n');
        const size_t n = nl ? size_t(nl - p) : xr_strlen(p);
        xr_string line(p, n);
        while (!line.empty() && (line.back() == '\r'))
            line.pop_back();
        p = nl ? nl + 1 : p + n;
        if (line.rfind("===== XR_SESSION ", 0) == 0 || android_quoted_line(line.c_str()))
            continue;
        if (!crash && strstr(line.c_str(), "!!! ВЫЛЕТ"))
        {
            crash = true;
            crash_at = lines.size();
        }
        if (strstr(line.c_str(), "Выход из игры"))
            clean = true;
        lines.emplace_back(std::move(line));
    }
    if (crash)
    {
        Msg("! Прошлый запуск закончился вылетом:");
        const size_t first = crash_at > 15 ? crash_at - 15 : 0;
        for (size_t i = first; i < lines.size() && i < crash_at + 80; ++i)
            Msg("!   %s", lines[i].c_str());
    }
    else if (!clean && !lines.empty())
    {
        Msg("! Прошлый запуск оборвался без записи о выходе (система закрыла игру: обычно нехватка памяти). Последние строки:");
        size_t shown = 0;
        for (size_t i = lines.size(); i > 0 && shown < 80; --i)
            ++shown;
        for (size_t i = lines.size() - shown; i < lines.size(); ++i)
            Msg("!   %s", lines[i].c_str());
    }
    // Этапы последних кадров прошлого запуска (xrCore/log.cpp, xr_mark): где именно он остановился.
    if (crash || (!clean && !lines.empty()))
        xr_blackbox_report();
}

static std::vector<std::string> g_console_queue;

ENGINE_API void android_run_console_queue()
{
    if (g_console_queue.empty())
        return;
    auto queue = std::move(g_console_queue);
    g_console_queue.clear();
    for (const auto& cmd : queue)
    {
        Msg("* Android: живая консоль -> %s", cmd.c_str());
        Console->Execute(cmd.c_str());
    }
}

// Команды, дописанные в android_cmd.txt, попадают в консоль на ходу.
ENGINE_API void android_poll_console()
{
    // Живая консоль -- средство отладки: любая программа с доступом к папке приложения (Android 10) могла
    // бы положить туда команды. Включается переменной XR_LIVE_CONSOLE: MainActivity ставит её отлаживаемой
    // сборке или при наличии файла live_console рядом с данными игры.
    static const bool enabled = [] {
        pcstr v = getenv("XR_LIVE_CONSOLE");
        return v && v[0] == '1';
    }();
    if (!enabled)
        return;

    static string_path path{};
    static bool searched = false;
    static time_t seen_time = 0;
    static off_t seen_size = -1;

    if (!searched)
    {
        searched = true;

        string_path candidates[3];
        FS.update_path(candidates[0], "$fs_root$", "android_cmd.txt");
        strconcat(sizeof candidates[1], candidates[1], Core.ApplicationPath, "android_cmd.txt");
        android_app_files_path(candidates[2], sizeof candidates[2], "android_cmd.txt");

        // Берём тот же каталог, что и android.ltx, даже если файла ещё нет:
        // его кладут во время игры, и к этому моменту искать уже поздно.
        for (const auto& candidate : candidates)
        {
            struct stat st;
            if (stat(candidate, &st) == 0)
            {
                xr_strcpy(path, candidate);
                seen_time = st.st_mtime;
                seen_size = st.st_size;
                Msg("* Android: живая консоль -- %s", path);
                break;
            }
        }
        return;
    }

    if (path[0] == '\0')
        return;

    struct stat st;
    if (stat(path, &st) != 0)
        return;
    if (st.st_mtime == seen_time && st.st_size == seen_size)
        return;

    seen_time = st.st_mtime;
    seen_size = st.st_size;

    FILE* f = fopen(path, "rb");
    if (!f)
        return;

    char line[512];
    bool skip_rest = false; // хвост слишком длинной строки не команда
    while (fgets(line, sizeof line, f))
    {
        const bool whole = strchr(line, 0x0a) != nullptr || feof(f);
        if (skip_rest)
        {
            skip_rest = !whole;
            continue;
        }
        if (!whole)
        {
            skip_rest = true;
            continue;
        }
        pstr end_of_line = line + xr_strlen(line);
        while (end_of_line > line && (end_of_line[-1] == '\n' || end_of_line[-1] == '\r'
            || end_of_line[-1] == ' ' || end_of_line[-1] == '\t'))
            *--end_of_line = '\0';

        if (line[0] == '\0' || line[0] == '/')
            continue;

        // Строка с точкой с запятой -- не команда, а метка: журнал делится ею
        // на отрезки, и отсчёты кадров можно разложить по вариантам настроек.
        if (line[0] == ';')
        {
            Msg("* Android: живая консоль == %s", line + 1);
            continue;
        }

        // Команда выполняется не здесь (поллинг идёт из Present, параллельно потоку ИИ, который тоже ходит в Lua),
        // а в начале следующего кадра -- см. android_run_console_queue.
        g_console_queue.emplace_back(line);
    }
    fclose(f);
}

// Самая горячая из зон, в целых градусах.
// Самая горячая зона сейчас -- чтение всех зон sysfs, дорогое.
static int android_soc_temp_read()
{
    // Читается из фонового потока, который живёт до конца процесса: список не уничтожается
    // при выходе (статический деструктор под работающим потоком -- падение при закрытии).
    static auto& zones = *new std::vector<std::string>();
    static bool listed = false;

    if (!listed)
    {
        listed = true;
        if (DIR* d = opendir("/sys/class/thermal"))
        {
            while (dirent* e = readdir(d))
            {
                if (strncmp(e->d_name, "thermal_zone", 12) != 0)
                    continue;
                string_path z;
                strconcat(sizeof z, z, "/sys/class/thermal/", e->d_name, "/temp");
                zones.emplace_back(z);
            }
            closedir(d);
        }
    }

    int hottest = 0;
    for (const auto& z : zones)
    {
        FILE* f = fopen(z.c_str(), "rb");
        if (!f)
            continue;
        char buf[32]{};
        if (fgets(buf, sizeof buf, f))
        {
            const int v = atoi(buf);
            // Часть зон отдаёт ноль или явную чушь -- у аккумулятора свои
            // единицы. Берём только правдоподобное.
            if (v > hottest && v < 150000)
                hottest = v;
        }
        fclose(f);
    }
    return hottest / 1000;
}

// Отчёт берёт последнее значение, прочитанное фоновым потоком.
//
// Reading every thermal zone means opening, statting, reading and closing a
// few dozen sysfs files, and some of the sensors behind them answer slowly.
// Done on the primary thread every thirty frames it showed up in the CPU
// profile as fstatat and close, and put a spike into every thirtieth frame.
// A detached thread refreshing it once a second costs the frame nothing, and a
// second is finer than the temperature ever changes.
ENGINE_API int android_soc_temp()
{
    static std::atomic<int> latest{ 0 };
    static std::once_flag started;
    std::call_once(started, []
    {
        latest = android_soc_temp_read();
        std::thread([]
        {
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::seconds(1));
                latest = android_soc_temp_read();
            }
        }).detach();
    });
    return latest;
}

#endif

#include <dlfcn.h>
#include <unistd.h>
#include <cmath>

ENGINE_API int g_android_adpf = 1;
ENGINE_API u64 g_frame_wait_ticks = 0;

namespace
{
// Типы из android/performance_hint.h и android/thermal.h: функции берутся через
// dlsym, так что сборка не зависит от уровня API.
using hint_manager = void;
using hint_session = void;
using thermal_manager = void;
using get_manager_fn = hint_manager* (*)();
using create_session_fn = hint_session* (*)(hint_manager*, const int32_t*, size_t, int64_t);
using update_target_fn = int (*)(hint_session*, int64_t);
using report_actual_fn = int (*)(hint_session*, int64_t);
using close_session_fn = void (*)(hint_session*);
using acquire_thermal_fn = thermal_manager* (*)();
using headroom_fn = float (*)(thermal_manager*, int);

struct adpf_api
{
    bool loaded{};
    get_manager_fn getManager{};
    create_session_fn createSession{};
    update_target_fn updateTarget{};
    report_actual_fn reportActual{};
    close_session_fn closeSession{};
    acquire_thermal_fn acquireThermal{};
    headroom_fn headroom{};

    void load()
    {
        if (loaded)
            return;
        loaded = true;
        void* lib = dlopen("libandroid.so", RTLD_NOW);
        if (!lib)
            return;
        getManager = get_manager_fn(dlsym(lib, "APerformanceHint_getManager"));
        createSession = create_session_fn(dlsym(lib, "APerformanceHint_createSession"));
        updateTarget = update_target_fn(dlsym(lib, "APerformanceHint_updateTargetWorkDuration"));
        reportActual = report_actual_fn(dlsym(lib, "APerformanceHint_reportActualWorkDuration"));
        closeSession = close_session_fn(dlsym(lib, "APerformanceHint_closeSession"));
        acquireThermal = acquire_thermal_fn(dlsym(lib, "AThermal_acquireManager"));
        headroom = headroom_fn(dlsym(lib, "AThermal_getThermalHeadroom"));
        Msg("* Android: ADPF -- подсказки %s, тепловой запас %s",
            getManager && createSession && reportActual ? "есть" : "нет", acquireThermal && headroom ? "есть" : "нет");
    }
};

adpf_api s_adpf;
hint_session* s_session{};
int64_t s_sessionTarget{};
int32_t s_sessionThread{};
int s_sessionMode{};

// Потоки процесса с именем «Task Worker» (рабочие потоки TaskManager).
int adpf_collect_threads(int32_t* out, int count, int maxCount)
{
    DIR* dir = opendir("/proc/self/task");
    if (!dir)
        return count;
    while (const dirent* e = readdir(dir))
    {
        const int tid = atoi(e->d_name);
        if (tid <= 0 || count >= maxCount)
            continue;
        char path[64], comm[32]{};
        snprintf(path, sizeof(path), "/proc/self/task/%d/comm", tid);
        if (FILE* f = fopen(path, "r"))
        {
            if (!fgets(comm, sizeof(comm), f))
                comm[0] = 0;
            fclose(f);
        }
        if (strncmp(comm, "Task Worker", 11) == 0 && tid != out[0])
            out[count++] = tid;
    }
    closedir(dir);
    return count;
}
} // namespace

ENGINE_API void android_perf_frame(u64 workNs, u64 targetNs)
{
    s_adpf.load();
    if (!g_android_adpf)
    {
        if (s_session && s_adpf.closeSession)
        {
            s_adpf.closeSession(s_session);
            s_session = nullptr;
            Msg("* Android: сессия подсказок закрыта");
        }
        return;
    }
    if (!s_adpf.getManager || !s_adpf.createSession || !s_adpf.reportActual || !workNs || !targetNs)
        return;

    const int32_t thread = int32_t(gettid());
    if (s_session && s_sessionMode != g_android_adpf && s_adpf.closeSession)
    {
        s_adpf.closeSession(s_session);
        s_session = nullptr;
    }
    if (s_session && s_sessionThread != thread && s_adpf.closeSession)
    {
        s_adpf.closeSession(s_session);
        s_session = nullptr;
    }
    if (!s_session)
    {
        hint_manager* manager = s_adpf.getManager();
        if (!manager)
            return;
        // Режим 2: в сессию входят и рабочие потоки задач. Иначе планировщик ядер держит их на малых ядрах
        // с низкой частотой, а главный поток ждёт результат (TaskManager::Wait).
        int32_t tids[32];
        int count = 0;
        tids[count++] = thread;
        if (g_android_adpf >= 2)
            count = adpf_collect_threads(tids, count, 32);
        s_session = s_adpf.createSession(manager, tids, size_t(count), int64_t(targetNs));
        s_sessionTarget = int64_t(targetNs);
        s_sessionThread = thread;
        s_sessionMode = g_android_adpf;
        Msg("* Android: сессия подсказок %s, потоков %d, цель %.1f мс", s_session ? "открыта" : "не открылась", count,
            double(targetNs) / 1e6);
        if (!s_session)
        {
            g_android_adpf = 0;
            return;
        }
    }

    // Цель меняется только заметно: вызов идёт в систему.
    const int64_t target = int64_t(targetNs);
    if (s_adpf.updateTarget && std::abs(target - s_sessionTarget) > s_sessionTarget / 20)
    {
        s_adpf.updateTarget(s_session, target);
        s_sessionTarget = target;
    }
    s_adpf.reportActual(s_session, int64_t(workNs));
}

ENGINE_API float android_thermal_headroom()
{
    s_adpf.load();
    static thermal_manager* manager = nullptr;
    static float last = NAN;
    static u64 lastQuery = 0;
    if (!s_adpf.acquireThermal || !s_adpf.headroom)
        return NAN;
    if (!manager)
        manager = s_adpf.acquireThermal();
    if (!manager)
        return NAN;
    const u64 now = CPU::QPC();
    if (lastQuery && now - lastQuery < CPU::qpc_freq)
        return last;
    lastQuery = now;
    last = s_adpf.headroom(manager, 5);
    return last;
}

ENGINE_API void android_log_slow_delegate(pcstr what, const fastdelegate::FastDelegate0<>& delegate, double ms)
{
    // Указатель на функцию-член в ABI Itanium (arm64): {адрес или 1 + смещение
    // в таблице виртуальных, поправка this}.
    struct peek : fastdelegate::DelegateMemento
    {
        explicit peek(const fastdelegate::DelegateMemento& m) : DelegateMemento(m) {}
        const void* object() const { return m_pthis; }
        const void* function() const { return &m_pFunction; }
    };
    const peek memento(const_cast<fastdelegate::FastDelegate0<>&>(delegate).GetMemento());
    uintptr_t words[2]{};
    std::memcpy(words, memento.function(), sizeof(words));
    uintptr_t address = words[0];
    if ((address & 1) && memento.object())
    {
        const auto* self = reinterpret_cast<const u8*>(memento.object()) + (intptr_t(words[1]) >> 1);
        const auto* vtable = *reinterpret_cast<const uintptr_t* const*>(self);
        address = vtable[(address - 1) / sizeof(uintptr_t)];
    }
    Dl_info info{};
    if (dladdr(reinterpret_cast<void*>(address), &info) && info.dli_fbase)
        Msg("* Кадр: %s %.1f мс -- %s+0x%zx %s", what, ms, info.dli_fname ? info.dli_fname : "?",
            size_t(address - uintptr_t(info.dli_fbase)), info.dli_sname ? info.dli_sname : "");
    else
        Msg("* Кадр: %s %.1f мс -- 0x%zx", what, ms, size_t(address));
}
