#include "stdafx.h"
#pragma hdrstop

#include <time.h>
#include "resource.h"
#include "log.h"
#include "xrCore/Threading/Lock.hpp"

bool LogExecCB = true;
string_path log_file_name{};
bool no_log = true;
#ifdef CONFIG_PROFILE_LOCKS
Lock logCS(MUTEX_PROFILE_ID(log));
#else // CONFIG_PROFILE_LOCKS
Lock logCS;
#endif // CONFIG_PROFILE_LOCKS
xr_vector<xr_string> LogFile;
LogCallback LogCB = nullptr;

bool ForceFlushLog = false;
IWriter* LogWriter = nullptr;

void FlushLog()
{
    if (no_log)
        return;

    ScopeLock scope{ &logCS };
    if (LogWriter)
        LogWriter->flush();
}

#if !defined(XR_PLATFORM_ANDROID) && !defined(_WIN32)
#include "safe_jmp.h"
XRCORE_API thread_local sigjmp_buf* g_xr_safe_jmp = nullptr;
#endif
#if defined(XR_PLATFORM_ANDROID)
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <unwind.h>
#include <dlfcn.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <dirent.h>
#include <ucontext.h>
#include <pthread.h>
#include <stdarg.h>
// Регистры места падения: arm64 и 32-битный ARM называют их по-разному.
#if defined(__aarch64__)
#define XR_UC_PC(uc) ((uintptr_t)(uc)->uc_mcontext.pc)
#define XR_UC_LR(uc) ((uintptr_t)(uc)->uc_mcontext.regs[30])
#define XR_UC_FP(uc) ((uintptr_t)(uc)->uc_mcontext.regs[29])
#define XR_UC_SP(uc) ((uintptr_t)(uc)->uc_mcontext.sp)
#elif defined(__arm__)
#define XR_UC_PC(uc) ((uintptr_t)(uc)->uc_mcontext.arm_pc)
#define XR_UC_LR(uc) ((uintptr_t)(uc)->uc_mcontext.arm_lr)
#define XR_UC_FP(uc) ((uintptr_t)(uc)->uc_mcontext.arm_fp)
#define XR_UC_SP(uc) ((uintptr_t)(uc)->uc_mcontext.arm_sp)
#endif

#include <atomic>
#include <errno.h>
#include <time.h>

// Журнал событий для разбора вылетов (решение пользователя 2.10):
// <папка игры>/xr_events.log -- каждая строка с временем до миллисекунды, номером
// потока и кадра, пишется сразу (write без буфера), чтобы при вылете в файле
// было всё до последней строки. В том же файле -- девять прошлых запусков.
// При фатальном сигнале дописывается стек.
#if !defined(_WIN32)
#include "AndroidAlignFix.h"
#include "safe_jmp.h"
thread_local sigjmp_buf* g_xr_safe_jmp = nullptr;
volatile int g_xr_safe_hits = 0;
#endif

namespace
{
int g_events_fd = -2;
char g_events_path[512];
// Файл-сигнал для окна вылета (CrashReport.kt): обработчик сигналов создаёт его, наблюдатель в приложении открывает окно.
char g_crash_flag_path[560];
// Безопасный режим (5.12): пока открыто главное меню или пауза, вылет выключает моды -- мод, ломающий «Опции», иначе
// не отключить изнутри игры. Вылеты до главного меню ловит метка launch_pending (LocatorAPI.cpp). Пути готовятся
// заранее: работает из обработчика сигнала (только access / unlink / open / write).
char g_mods_on_path[560];
char g_mods_off_path[560];
volatile sig_atomic_t g_menu_open = 0;
// Прежние обработчики (отладчик системы -- он пишет tombstone со всеми потоками): после нашей записи отдаём им.
struct sigaction g_old_actions[32];

// Буфер журнала событий (3.11): раньше каждая строка -- отдельный write(). Теперь строки копятся в буфере и
// пишутся пачкой: по заполнению, раз в 200 мс (сторож xr_stall сбрасывает каждые 100 мс), сразу после строки с
// пометкой '!' (ошибки) и обязательно в обработчике сигнала / перед стеком, чтобы текст вылета не терялся.
constexpr size_t EV_BUF_SIZE = 64 * 1024;
char g_ev_buf[EV_BUF_SIZE];
size_t g_ev_len = 0;
std::atomic_flag g_ev_lock = ATOMIC_FLAG_INIT;
std::atomic<u64> g_ev_last_flush_ms{ 0 };

u64 ev_now_ms()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return u64(ts.tv_sec) * 1000ull + u64(ts.tv_nsec / 1000000);
}

// Вызывать с захваченным g_ev_lock (или из обработчика сигнала, где замок уже не ждём).
void ev_flush_nolock()
{
    if (g_events_fd < 0 || !g_ev_len)
    {
        g_ev_len = 0;
        return;
    }
    size_t done = 0;
    while (done < g_ev_len)
    {
        const ssize_t n = ::write(g_events_fd, g_ev_buf + done, g_ev_len - done);
        if (n <= 0)
        {
            if (n < 0 && errno == EINTR)
                continue;
            break;
        }
        done += size_t(n);
    }
    g_ev_len = 0;
    g_ev_last_flush_ms.store(ev_now_ms(), std::memory_order_relaxed);
}

// Сброс буфера из любого потока (в том числе сторожа). В обработчике сигнала (force) ждём замок недолго и сбрасываем
// в любом случае: лучше записать возможный обрывок, чем потерять текст вылета.
void events_flush(bool force = false)
{
    int spins = 0;
    while (g_ev_lock.test_and_set(std::memory_order_acquire))
    {
        if (force && ++spins > 20000)
        {
            ev_flush_nolock();
            return;
        }
    }
    ev_flush_nolock();
    g_ev_lock.clear(std::memory_order_release);
}

struct BacktraceState
{
    int fd;
    int n;
};

_Unwind_Reason_Code crash_unwind(_Unwind_Context* ctx, void* arg)
{
    auto* st = static_cast<BacktraceState*>(arg);
    const uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && st->n < 48)
    {
        Dl_info info{};
        char line[400];
        int len;
        if (dladdr(reinterpret_cast<void*>(pc), &info) && info.dli_fname)
            len = snprintf(line, sizeof line, "    #%02d pc %p  %s+0x%lx (%s)\n", st->n, reinterpret_cast<void*>(pc),
                info.dli_fname, static_cast<unsigned long>(pc - reinterpret_cast<uintptr_t>(info.dli_fbase)),
                info.dli_sname ? info.dli_sname : "?");
        else
            len = snprintf(line, sizeof line, "    #%02d pc %p\n", st->n, reinterpret_cast<void*>(pc));
        if (len > 0)
            (void)!::write(st->fd, line, size_t(len));
        ++st->n;
    }
    // Дальше не идём: на 32 битах разбор ходит по кругу на кадрах Java, и обработчик не доходил до состояния игры и окна.
    return st->n < 48 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

// Место вылета по ucontext: счётчик команд и цепочка кадров от места падения
// (стек _Unwind_Backtrace начинается уже в самом обработчике и места не даёт).
void crash_regs(int fd, void* ucv)
{
#if defined(__aarch64__)
    auto* uc = static_cast<ucontext_t*>(ucv);
    if (!uc)
        return;
    const auto put = [&](int n, uintptr_t pc) {
        Dl_info di{};
        char line[400];
        int len;
        if (pc && dladdr(reinterpret_cast<void*>(pc), &di) && di.dli_fname)
            len = snprintf(line, sizeof line, "    @%02d pc %p  %s+0x%lx (%s)\n", n, reinterpret_cast<void*>(pc), di.dli_fname,
                static_cast<unsigned long>(pc - reinterpret_cast<uintptr_t>(di.dli_fbase)), di.dli_sname ? di.dli_sname : "?");
        else
            len = snprintf(line, sizeof line, "    @%02d pc %p\n", n, reinterpret_cast<void*>(pc));
        if (len > 0)
            (void)!::write(fd, line, size_t(len));
    };
    put(0, XR_UC_PC(uc));
    put(1, XR_UC_LR(uc));
    uintptr_t fp = XR_UC_FP(uc);
    for (int n = 2; n < 30 && fp && !(fp & 7); ++n)
    {
        const auto* fr = reinterpret_cast<const uintptr_t*>(fp);
        const uintptr_t next = fr[0], ret = fr[1];
        if (!ret)
            break;
        put(n, ret);
        if (next <= fp)
            break;
        fp = next;
    }
#else
    (void)fd;
    (void)ucv;
#endif
}

void mods_off_on_menu_crash()
{
    if (!g_menu_open || !g_mods_on_path[0] || ::access(g_mods_on_path, F_OK) != 0)
        return;
    ::unlink(g_mods_on_path);
    const int fd = ::open(g_mods_off_path, O_WRONLY | O_CREAT | O_TRUNC, 0660);
    if (fd >= 0)
        ::close(fd);
    if (g_events_fd >= 0)
    {
        static const char msg[] = "! Вылет в главном меню или паузе при включённых модах -- моды выключены (безопасный режим)\n";
        (void)!::write(g_events_fd, msg, sizeof(msg) - 1);
    }
}

void crash_extras(int fd); // ниже, рядом с чёрным ящиком
void crash_say(int fd, pcstr format, ...);

// Окно с отчётом о вылете: даём наблюдателю приложения секунду на запуск отдельного процесса с окном.
void crash_report_window()
{
    if (!g_crash_flag_path[0])
        return;
    const int flag = ::open(g_crash_flag_path, O_WRONLY | O_CREAT | O_TRUNC, 0660);
    if (flag < 0)
        return;
    (void)!::write(flag, "1", 1);
    ::close(flag);
    timespec wait{ 1, 300000000 };
    nanosleep(&wait, nullptr);
}

// Отчёт пишет один поток -- первый упавший. Остальные, попав в обработчик следом (общая причина или уже начатое
// завершение), ждут конца процесса: их строки перемешивались с отчётом и прятали начало (TECNO LJ7, 01.01.2027).
// Возвращает true, если это повторный сбой в том же потоке -- уже внутри обработчика.
std::atomic<long> g_crash_owner{ 0 };
bool crash_take_ownership()
{
    const long self = long(syscall(SYS_gettid));
    long owner = 0;
    if (g_crash_owner.compare_exchange_strong(owner, self))
        return false;
    if (owner == self)
        return true;
    while (true)
        pause();
}

// Запись «ВЫЛЕТ» для завершения без сигнала: причина словами, стек вызвавшего и состояние игры.
void fatal_exit_record(pcstr reason)
{
    signal(SIGALRM, SIG_DFL);
    alarm(5);
    if (crash_take_ownership())
        return;
    events_flush(true);
    if (g_events_fd >= 0)
    {
        timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        tm t;
        localtime_r(&ts.tv_sec, &t);
        char head[2048];
        const int len = snprintf(head, sizeof head, "%02d:%02d:%02d.%03d !!! ВЫЛЕТ: игра остановлена, поток %ld\n    причина: %s\n",
            t.tm_hour, t.tm_min, t.tm_sec, int(ts.tv_nsec / 1000000), long(syscall(SYS_gettid)), reason);
        if (len > 0)
            (void)!::write(g_events_fd, head, std::min(size_t(len), sizeof head - 1));
        BacktraceState st{ g_events_fd, 0 };
        _Unwind_Backtrace(crash_unwind, &st);
        crash_extras(g_events_fd);
        fsync(g_events_fd);
    }
    mods_off_on_menu_crash();
    crash_report_window();
}

// Кто-то (библиотека, драйвер) позвал exit(): записать, кто именно, и завершиться до статических деструкторов.
void exit_guard()
{
    fatal_exit_record("вызван exit() (кто -- в стеке ниже)");
    _exit(1);
}

void crash_handler(int sig, siginfo_t* info, void* ucv)
{
#ifdef XR_ALIGN_FIX
    if (xr_align::handle(sig, info, ucv))
        return;
#endif
    // Падение внутри XR_SAFE_CALL -- возврат на sigsetjmp без записи вылета (см. safe_jmp.h).
    if ((sig == SIGSEGV || sig == SIGBUS) && g_xr_safe_jmp)
    {
        sigjmp_buf* jb = g_xr_safe_jmp;
        g_xr_safe_jmp = nullptr;
        ++g_xr_safe_hits;
        siglongjmp(*jb, 1);
    }
    // Страховка: если разворот стека завис (замок загрузчика, порча кучи), через 3 с процесс всё равно завершится.
    signal(SIGALRM, SIG_DFL);
    alarm(3);
    const bool nested = crash_take_ownership();
    if (!nested)
        events_flush(true);
    if (nested)
    {
        // Развороту стека не хватило места на запасном стеке потока (или он сам наткнулся на порчу памяти): место
        // вылета уже записано выше, дописываем только состояние игры.
        if (g_events_fd >= 0)
        {
            crash_say(g_events_fd, "    (разбор стека прерван сигналом %d)\n", sig);
            crash_extras(g_events_fd);
            fsync(g_events_fd);
        }
    }
    else if (g_events_fd >= 0)
    {
        char head[200];
        timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        tm t;
        localtime_r(&ts.tv_sec, &t);
        const int len = snprintf(head, sizeof head, "%02d:%02d:%02d.%03d !!! ВЫЛЕТ: сигнал %d, адрес %p, поток %ld\n",
            t.tm_hour, t.tm_min, t.tm_sec, int(ts.tv_nsec / 1000000), sig, info ? info->si_addr : nullptr,
            long(syscall(SYS_gettid)));
        (void)!::write(g_events_fd, head, size_t(len));
        crash_regs(g_events_fd, ucv);
        BacktraceState st{ g_events_fd, 0 };
        _Unwind_Backtrace(crash_unwind, &st);
        crash_extras(g_events_fd);
        fsync(g_events_fd);
    }
    mods_off_on_menu_crash();
    crash_report_window();
    // Возвращаем системный обработчик (tombstone с остальными потоками) и повторяем сигнал.
    if (sig > 0 && sig < 32 && (g_old_actions[sig].sa_handler != SIG_DFL || (g_old_actions[sig].sa_flags & SA_SIGINFO)))
        sigaction(sig, &g_old_actions[sig], nullptr);
    else
        signal(sig, SIG_DFL);
    raise(sig);
}

// Один файл на десять последних запусков (22.10, просьба пользователя: без xr_events.prev*.log). Запуски
// разделены строкой-заголовком; при открытии оставляем девять прошлых и дописываем заголовок нового.
// Текст прошлого запуска (для android_report_previous_run) -- в g_events_prev.
constexpr char EVENTS_SESSION_MARK[] = "===== XR_SESSION ";
constexpr int EVENTS_KEEP_SESSIONS = 9;
// Предел на один прошлый запуск в файле: журналы бывают в сотни мегабайт при спаме -- храним хвост.
constexpr long EVENTS_SESSION_MAX = 4L * 1024 * 1024;
char* g_events_prev = nullptr;

void events_open()
{
    g_events_fd = -1;
    const char* root = getenv("XRAY_APP_PATH");
    if (!root || !root[0])
        return;
    snprintf(g_events_path, sizeof g_events_path, "%s/xr_events.log", root);
    snprintf(g_crash_flag_path, sizeof g_crash_flag_path, "%s/crash_pending", root);
    unlink(g_crash_flag_path);
    snprintf(g_mods_on_path, sizeof g_mods_on_path, "%s/mods_on", root);
    snprintf(g_mods_off_path, sizeof g_mods_off_path, "%s/mods_autooff", root);

    // Старые файлы прошлых запусков (до 22.10): самый свежий из них подхватываем как прошлый запуск, если
    // общего файла ещё нет, остальные удаляем.
    char legacy[560];
    snprintf(legacy, sizeof legacy, "%s/xr_events.prev.log", root);
    std::string all;
    const auto read_file = [](const char* path, std::string& out) {
        FILE* f = fopen(path, "rb");
        if (!f)
            return false;
        fseek(f, 0, SEEK_END);
        const long size = ftell(f);
        fseek(f, 0, SEEK_SET);
        out.resize(size > 0 ? size_t(size) : 0);
        if (size > 0 && fread(&out[0], 1, size_t(size), f) != size_t(size))
            out.clear();
        fclose(f);
        return true;
    };
    read_file(g_events_path, all);
    for (int n = 1; n <= 9; ++n)
    {
        char from[560];
        if (n == 1)
            snprintf(from, sizeof from, "%s", legacy);
        else
            snprintf(from, sizeof from, "%s/xr_events.prev%d.log", root, n);
        unlink(from);
    }

    // Разбор на запуски. Текст до первого заголовка (файл старого формата) -- отдельный запуск.
    xr_vector<std::pair<size_t, size_t>> sessions;
    {
        size_t pos = 0;
        while (pos < all.size())
        {
            size_t next = all.find(EVENTS_SESSION_MARK, pos + 1);
            while (next != std::string::npos && next > 0 && all[next - 1] != '\n')
                next = all.find(EVENTS_SESSION_MARK, next + 1);
            const size_t end = next == std::string::npos ? all.size() : next;
            if (end > pos)
                sessions.emplace_back(pos, end);
            pos = end;
        }
    }
    const size_t first = sessions.size() > size_t(EVENTS_KEEP_SESSIONS) ? sessions.size() - EVENTS_KEEP_SESSIONS : 0;
    std::string kept;
    for (size_t i = first; i < sessions.size(); ++i)
    {
        size_t from = sessions[i].first, to = sessions[i].second;
        if (to - from > size_t(EVENTS_SESSION_MAX))
        {
            // Заголовок запуска сохраняем, середину выбрасываем, хвост (с вылетом) оставляем.
            const size_t head_end = all.find('\n', from);
            if (head_end != std::string::npos && head_end < to)
                kept.append(all, from, head_end + 1 - from);
            kept.append("... (начало запуска обрезано) ...\n");
            from = to - size_t(EVENTS_SESSION_MAX);
            const size_t nl = all.find('\n', from);
            if (nl != std::string::npos && nl < to)
                from = nl + 1;
        }
        kept.append(all, from, to - from);
        if (!kept.empty() && kept.back() != '\n')
            kept.push_back('\n');
        if (i + 1 == sessions.size())
        {
            const size_t len = to - from;
            g_events_prev = static_cast<char*>(malloc(len + 1));
            if (g_events_prev)
            {
                memcpy(g_events_prev, all.data() + from, len);
                g_events_prev[len] = '\0';
            }
        }
    }
    all.clear();
    all.shrink_to_fit();

    g_events_fd = ::open(g_events_path, O_WRONLY | O_CREAT | O_TRUNC, 0660);
    if (g_events_fd < 0)
        return;
    if (!kept.empty())
        (void)!::write(g_events_fd, kept.data(), kept.size());
    {
        timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        tm t;
        localtime_r(&ts.tv_sec, &t);
        char head[160];
        const int len = snprintf(head, sizeof head, "%s%04d-%02d-%02d %02d:%02d:%02d =====\n", EVENTS_SESSION_MARK,
            t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
        if (len > 0)
            (void)!::write(g_events_fd, head, size_t(len));
    }
    // Дальше только дописываем: O_APPEND, чтобы запись из обработчика сигналов шла в конец.
    const int fl = fcntl(g_events_fd, F_GETFL);
    if (fl != -1)
        fcntl(g_events_fd, F_SETFL, fl | O_APPEND);
    struct sigaction sa{};
    sa.sa_sigaction = crash_handler;
    // SA_ONSTACK: при переполнении стека обработчик идёт по запасному стеку потока (его даёт bionic). SIGTRAP --
    // brk после FATAL ERROR и в проверках библиотек, SIGSYS -- запрещённый системный вызов.
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    for (int sig : { SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL, SIGTRAP, SIGSYS })
        sigaction(sig, &sa, &g_old_actions[sig]);
    atexit(exit_guard);
}

void events_write(pcstr line)
{
    if (g_events_fd == -2)
        events_open();
    if (g_events_fd < 0)
        return;
    // Шум, который ничего не говорит о вылете.
    if (strstr(line, "проход без шейдеров") || strstr(line, "Can't find texture"))
        return;
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    // localtime_r -- раз в секунду, а не на каждую строку.
    static thread_local time_t cached_sec = 0;
    static thread_local tm cached_tm;
    static thread_local long cached_tid = 0;
    if (!cached_sec || cached_sec != ts.tv_sec)
    {
        localtime_r(&ts.tv_sec, &cached_tm);
        cached_sec = ts.tv_sec;
    }
    if (!cached_tid)
        cached_tid = long(syscall(SYS_gettid));
    char buf[1400];
    const int len = snprintf(buf, sizeof buf, "%02d:%02d:%02d.%03d [%5ld #%u] %s\n", cached_tm.tm_hour, cached_tm.tm_min,
        cached_tm.tm_sec, int(ts.tv_nsec / 1000000), cached_tid, unsigned(Core.dwFrame), line);
    if (len <= 0)
        return;
    const size_t n = size_t(len < int(sizeof buf) ? len : int(sizeof buf) - 1);
    while (g_ev_lock.test_and_set(std::memory_order_acquire))
    {
    }
    if (g_ev_len + n > EV_BUF_SIZE)
        ev_flush_nolock();
    memcpy(g_ev_buf + g_ev_len, buf, n);
    g_ev_len += n;
    const u64 now = ev_now_ms();
    if (line[0] == '!' || now - g_ev_last_flush_ms.load(std::memory_order_relaxed) >= 200)
        ev_flush_nolock();
    g_ev_lock.clear(std::memory_order_release);
}
} // namespace

// Нативный стек вызовов в xr_events.log (для фатальных ошибок без сигнала).
XRCORE_API void xr_android_menu_open(bool open) { g_menu_open = open ? 1 : 0; }
XRCORE_API void xr_android_menu_crash()
{
    events_flush(true);
    mods_off_on_menu_crash();
}

void xr_android_fatal_exit(pcstr reason)
{
    if (g_events_fd == -2)
        events_open();
    fatal_exit_record(reason);
    _exit(1);
}

XRCORE_API void xr_events_native_backtrace()
{
    if (g_events_fd == -2)
        events_open();
    if (g_events_fd < 0)
        return;
    events_flush();
    static const char mark[] = "    --- native stack ---\n";
    (void)!::write(g_events_fd, mark, sizeof mark - 1);
    BacktraceState st{ g_events_fd, 0 };
    _Unwind_Backtrace(crash_unwind, &st);
    fsync(g_events_fd);
}

// Текст прошлого запуска из xr_events.log (nullptr -- его нет). Открывает журнал, если он ещё не открыт.
const char* xr_events_previous_session()
{
    if (g_events_fd == -2)
        events_open();
    return g_events_prev;
}

// ---------------------------------------------------------------------------
// «Чёрный ящик» (20.10, вылет на Янтаре у трубы без единой строки об ошибке): кольцо последних этапов кадра
// в blackbox.bin, отображённом в память MAP_SHARED. Запись -- обычная запись в память, без системных вызовов,
// а страницы принадлежат файлу: после kill -9, нехватки памяти или падения драйвера содержимое остаётся.
// При следующем запуске прошлый файл -- blackbox.prev.bin, его записи уходят в журнал (xr_blackbox_report).
#include <sys/mman.h>
namespace
{
constexpr u32 kBoxSlots = 256;
constexpr u32 kBoxText = 112;
struct BoxSlot
{
    u32 seq; // 0 -- пусто
    u32 frame;
    u32 ms; // от запуска
    u32 tid;
    char text[kBoxText];
};
constexpr u32 kBoxEvents = 128;
// «Что делается прямо сейчас» (7.12): по одной ячейке на вид действия, запись -- копия короткой строки без
// форматирования и без системных вызовов (десятки наносекунд). После вылета видно, какой объект обновлялся,
// какой скрипт грузился, какая команда выполнялась.
constexpr u32 kBoxCur = 8;
struct BoxCur
{
    u32 frame;
    u32 id;
    u32 ms;
    char text[44];
};
struct BoxFile
{
    char magic[8]; // "XRBOX03"
    std::atomic<u32> next;
    std::atomic<u32> next_ev;
    BoxCur cur[kBoxCur];
    BoxSlot slots[kBoxSlots]; // этапы кадра (часто)
    BoxSlot events[kBoxEvents]; // редкие события: спавн, частицы, постэффекты -- этапы кадров их не вытесняют
};
BoxFile* g_box = nullptr;
bool g_box_tried = false;
timespec g_box_start{};

void box_open()
{
    g_box_tried = true;
    const char* root = getenv("XRAY_APP_PATH");
    if (!root || !root[0])
        return;
    char path[560], prev[560];
    snprintf(path, sizeof path, "%s/blackbox.bin", root);
    snprintf(prev, sizeof prev, "%s/blackbox.prev.bin", root);
    rename(path, prev);
    const int fd = ::open(path, O_RDWR | O_CREAT | O_TRUNC, 0660);
    if (fd < 0)
        return;
    if (ftruncate(fd, sizeof(BoxFile)) != 0)
    {
        ::close(fd);
        return;
    }
    void* p = mmap(nullptr, sizeof(BoxFile), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    ::close(fd);
    if (p == MAP_FAILED)
        return;
    g_box = static_cast<BoxFile*>(p);
    memcpy(g_box->magic, "XRBOX03", 8);
    clock_gettime(CLOCK_MONOTONIC, &g_box_start);
}

void box_put(bool event, pcstr format, va_list args)
{
    if (!g_box)
    {
        if (g_box_tried)
            return;
        box_open();
        if (!g_box)
            return;
    }
    const u32 seq = (event ? g_box->next_ev : g_box->next).fetch_add(1, std::memory_order_relaxed) + 1;
    BoxSlot& s = event ? g_box->events[seq % kBoxEvents] : g_box->slots[seq % kBoxSlots];
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    s.seq = 0; // пока пишем -- пусто
    s.frame = unsigned(Core.dwFrame);
    s.ms = u32((ts.tv_sec - g_box_start.tv_sec) * 1000 + (ts.tv_nsec - g_box_start.tv_nsec) / 1000000);
    s.tid = u32(syscall(SYS_gettid));
    vsnprintf(s.text, kBoxText, format, args);
    s.seq = seq;
}
} // namespace

void __cdecl xr_mark(pcstr format, ...)
{
    va_list args;
    va_start(args, format);
    box_put(false, format, args);
    va_end(args);
}

namespace
{
const char* const kCurNames[kBoxCur] = { "объект UpdateCL", "объект shedule_Update", "скрипт Lua (загрузка)",
    "консольная команда", "этап (сохранение / загрузка / уровень)", "Lua: вызов из движка", "звук / ролик", "сеть" };
} // namespace

void xr_mark_cur(u32 channel, pcstr text, u32 id)
{
    if (channel >= kBoxCur)
        return;
    if (!g_box)
    {
        if (g_box_tried)
            return;
        box_open();
        if (!g_box)
            return;
    }
    BoxCur& c = g_box->cur[channel];
    c.frame = u32(Core.dwFrame);
    c.id = id;
    if (text)
    {
        size_t i = 0;
        for (; i < sizeof(c.text) - 1 && text[i]; ++i)
            c.text[i] = text[i];
        c.text[i] = 0;
    }
    else
        c.text[0] = 0;
}

namespace
{
void crash_say(int fd, pcstr format, ...)
{
    char line[400];
    va_list args;
    va_start(args, format);
    const int len = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (len > 0)
        (void)!::write(fd, line, size_t(len < int(sizeof line) ? len : int(sizeof line) - 1));
}

// Простой разбор «Ключ:   число kB» из /proc без выделения памяти.
long proc_kb(const char* file, const char* key)
{
    const int f = ::open(file, O_RDONLY);
    if (f < 0)
        return -1;
    char buf[2048];
    const ssize_t n = ::read(f, buf, sizeof buf - 1);
    ::close(f);
    if (n <= 0)
        return -1;
    buf[n] = 0;
    const char* p = strstr(buf, key);
    if (!p)
        return -1;
    p += strlen(key);
    return strtol(p, nullptr, 10);
}

void (*g_crash_ctx[4])(int) = { nullptr, nullptr, nullptr, nullptr };

void crash_extras(int fd)
{
    crash_say(fd, "    --- состояние в момент вылета ---\n");
    crash_say(fd, "    память: свободно %ld МБ, игра RSS %ld МБ, виртуальная %ld МБ, SwapFree %ld МБ\n",
        proc_kb("/proc/meminfo", "MemAvailable:") / 1024, proc_kb("/proc/self/status", "VmRSS:") / 1024,
        proc_kb("/proc/self/status", "VmSize:") / 1024, proc_kb("/proc/meminfo", "SwapFree:") / 1024);
    crash_say(fd, "    кадр %u, потоков %ld\n", u32(Core.dwFrame), proc_kb("/proc/self/status", "Threads:"));
    if (g_box)
    {
        for (u32 i = 0; i < kBoxCur; ++i)
        {
            const BoxCur& c = g_box->cur[i];
            if (c.text[0])
                crash_say(fd, "    последнее [%s]: %.44s (id %u, кадр %u)\n", kCurNames[i], c.text, c.id, c.frame);
        }
    }
    for (auto fn : g_crash_ctx)
        if (fn)
            fn(fd);
}
} // namespace

XRCORE_API void xr_set_crash_context(void (*fn)(int fd))
{
    for (auto& slot : g_crash_ctx)
        if (!slot || slot == fn)
        {
            slot = fn;
            return;
        }
}

void __cdecl xr_mark_event(pcstr format, ...)
{
    va_list args;
    va_start(args, format);
    box_put(true, format, args);
    va_end(args);
}

void xr_blackbox_report()
{
    // Файл прошлого запуска становится blackbox.prev.bin при открытии ящика этого запуска.
    if (!g_box_tried)
        box_open();
    const char* root = getenv("XRAY_APP_PATH");
    if (!root || !root[0])
        return;
    char prev[560];
    snprintf(prev, sizeof prev, "%s/blackbox.prev.bin", root);
    FILE* f = fopen(prev, "rb");
    if (!f)
        return;
    auto* box = static_cast<BoxFile*>(malloc(sizeof(BoxFile)));
    const size_t got = box ? fread(box, 1, sizeof(BoxFile), f) : 0;
    fclose(f);
    if (got != sizeof(BoxFile) || memcmp(box->magic, "XRBOX03", 8) != 0)
    {
        free(box);
        return;
    }
    const auto dump = [](const BoxSlot* slots, u32 count, pcstr title)
    {
        xr_vector<const BoxSlot*> order;
        for (u32 i = 0; i < count; ++i)
            if (slots[i].seq)
                order.push_back(&slots[i]);
        std::sort(order.begin(), order.end(), [](const BoxSlot* a, const BoxSlot* b) { return a->seq < b->seq; });
        if (order.empty())
            return;
        const BoxSlot* last = order.back();
        Msg("! Чёрный ящик прошлого запуска, %s: %u записей (последняя -- %u с от запуска, кадр %u):", title,
            u32(order.size()), last->ms / 1000, last->frame);
        for (const BoxSlot* s : order)
        {
            char text[kBoxText + 1];
            memcpy(text, s->text, kBoxText);
            text[kBoxText] = 0;
            Msg("!   %u.%03u кадр %u поток %u: %s", s->ms / 1000, s->ms % 1000, s->frame, s->tid, text);
        }
    };
    for (u32 i = 0; i < kBoxCur; ++i)
        if (box->cur[i].text[0])
        {
            char text[sizeof(box->cur[i].text) + 1];
            memcpy(text, box->cur[i].text, sizeof(box->cur[i].text));
            text[sizeof(box->cur[i].text)] = 0;
            Msg("! Чёрный ящик, последнее [%s]: %s (id %u, кадр %u)", kCurNames[i], text, box->cur[i].id,
                box->cur[i].frame);
        }
    dump(box->events, kBoxEvents, "события");
    dump(box->slots, kBoxSlots, "этапы кадров");
    free(box);
}

// ---------------------------------------------------------------------------
// Сторож зависаний кадра (stall_watch_ms, 29.10). Поток кадра раз за кадр отмечается (xr_stall_beat); отдельный
// поток раз в 100 мс смотрит на отметку. Если кадр стоит дольше порога (в игре -- stall_watch_ms, при загрузке --
// 30 с, в фоне -- не следим), в xr_events.log уходит: сколько стоит, состояние потока по /proc (R -- считает,
// S/D -- ждёт, и чего: wchan), последние этапы кадра из «чёрного ящика» и стек потока кадра. Стек снимает сам поток
// кадра в обработчике SIGUSR2 (общем с cpu_sample) обходом кадровых указателей; не дошёл сигнал за 100 мс --
// поток в ядре, это тоже пишется. Пока кадр стоит, стек снимается раз в секунду (до шести раз), по окончании --
// строка с полной длительностью, а поток кадра пишет итог в обычный журнал. Писать в журнал из сторожа можно
// только напрямую в файл: застрявший поток может держать замок журнала.
namespace
{
std::atomic<u64> g_stall_beat_ns{ 0 };
std::atomic<u32> g_stall_frame{ 0 };
std::atomic<int> g_stall_loading{ 0 };
std::atomic<int> g_stall_background{ 0 };
std::atomic<int> g_stall_req{ 0 };
std::atomic<int> g_stall_done{ 0 };
std::atomic<u32> g_stall_ended_ms{ 0 };
int g_stall_tid = 0;
bool g_stall_started = false;
constexpr int kStallPcMax = 40;
uintptr_t g_stall_pc[kStallPcMax];
int g_stall_pc_n = 0;
constexpr u32 kStallLoadingMs = 30000;
constexpr u32 kStallMaxReports = 20;

u64 stall_now_ns()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return u64(ts.tv_sec) * 1000000000ull + u64(ts.tv_nsec);
}

// Из обработчика SIGUSR2: только чтение регистров и стека.
void stall_on_signal(void* ucv)
{
    if (!g_stall_req.load(std::memory_order_acquire) || int(syscall(SYS_gettid)) != g_stall_tid)
        return;
    const ucontext_t* uc = static_cast<const ucontext_t*>(ucv);
    int n = 0;
    uintptr_t fp = XR_UC_FP(uc);
    const uintptr_t sp = XR_UC_SP(uc);
    g_stall_pc[n++] = XR_UC_PC(uc);
    g_stall_pc[n++] = XR_UC_LR(uc);
    while (n < kStallPcMax && fp && (fp & 15) == 0 && fp >= sp && fp < sp + (8u << 20))
    {
        const uintptr_t* frame = reinterpret_cast<const uintptr_t*>(fp);
        const uintptr_t ret = frame[1];
        const uintptr_t next = frame[0];
        if (!ret)
            break;
        g_stall_pc[n++] = ret;
        if (next <= fp)
            break;
        fp = next;
    }
    g_stall_pc_n = n;
    g_stall_req.store(0, std::memory_order_relaxed);
    g_stall_done.store(1, std::memory_order_release);
}
} // namespace

// ---------------------------------------------------------------------------
// Встроенный выборочный профилировщик процессора (simpleperf на планшете не
// пускают к счётчикам): по таймеру времени процессора каждого потока (раз в
// 2 мс его работы) снимается стек. Работает как console cpu_sample 1 .. cpu_sample 0;
// по остановке пишет <папка игры>/cpu_prof.txt: строка на выборку --
// «поток смещение смещение ...» (смещения в libmain.so, чужие модули -- «имя+смещение»).
// Разбор -- по неочищенной libmain.so (llvm-addr2line, tools/cpu_prof.py).
namespace
{
struct CpuSample
{
    int tid;
    int n;
    uintptr_t pc[20];
};
CpuSample* g_cpu_samples = nullptr;
std::atomic<unsigned> g_cpu_count{ 0 };
std::atomic<bool> g_cpu_on{ false };
constexpr unsigned kCpuMax = 150000;
timer_t g_cpu_timers[96];
int g_cpu_timer_count = 0;

// Разворот по цепочке кадровых указателей (arm64: x29 -> [пред. x29, адрес возврата]):
// безопасно в обработчике сигнала, в отличие от _Unwind_Backtrace.
void cpu_prof_handler(int, siginfo_t*, void* ucv)
{
    stall_on_signal(ucv);
    if (!g_cpu_on.load(std::memory_order_relaxed))
        return;
    const unsigned i = g_cpu_count.fetch_add(1);
    if (i >= kCpuMax)
        return;
    CpuSample& s = g_cpu_samples[i];
    s.tid = int(syscall(SYS_gettid));
    s.n = 0;
    const ucontext_t* uc = static_cast<const ucontext_t*>(ucv);
    uintptr_t pc = XR_UC_PC(uc);
    uintptr_t fp = XR_UC_FP(uc);
    const uintptr_t sp = XR_UC_SP(uc);
    s.pc[s.n++] = pc;
    s.pc[s.n++] = XR_UC_LR(uc); // x30: возврат из листовой функции
    while (s.n < 20 && fp && (fp & 15) == 0 && fp >= sp && fp < sp + (8u << 20))
    {
        const uintptr_t* frame = reinterpret_cast<const uintptr_t*>(fp);
        const uintptr_t ret = frame[1];
        const uintptr_t next = frame[0];
        if (!ret)
            break;
        s.pc[s.n++] = ret;
        if (next <= fp)
            break;
        fp = next;
    }
}
} // namespace

void android_cpu_sample(int on)
{
    if (on)
    {
        if (g_cpu_on)
            return;
        if (!g_cpu_samples)
            g_cpu_samples = static_cast<CpuSample*>(calloc(kCpuMax, sizeof(CpuSample)));
        g_cpu_count = 0;
        struct sigaction sa{};
        sa.sa_sigaction = cpu_prof_handler;
        sa.sa_flags = SA_RESTART | SA_SIGINFO;
        sigaction(SIGUSR2, &sa, nullptr);
        g_cpu_on = true;
        g_cpu_timer_count = 0;
        if (DIR* d = opendir("/proc/self/task"))
        {
            while (dirent* e = readdir(d))
            {
                const int tid = atoi(e->d_name);
                if (tid <= 0 || g_cpu_timer_count >= 96)
                    continue;
                // Часы времени процессора одного потока.
                const clockid_t clk = clockid_t((~unsigned(tid)) << 3) | 6;
                sigevent sev{};
                sev.sigev_notify = SIGEV_THREAD_ID;
                sev.sigev_signo = SIGUSR2;
                sev.sigev_notify_thread_id = tid;
                timer_t t;
                if (timer_create(clk, &sev, &t) == 0)
                {
                    itimerspec its{};
                    its.it_interval.tv_nsec = 2000000;
                    its.it_value.tv_nsec = 2000000;
                    timer_settime(t, 0, &its, nullptr);
                    g_cpu_timers[g_cpu_timer_count++] = t;
                }
            }
            closedir(d);
        }
        Msg("* Профиль процессора: включён, потоков %d", g_cpu_timer_count);
        return;
    }
    if (!g_cpu_on)
        return;
    for (int i = 0; i < g_cpu_timer_count; ++i)
        timer_delete(g_cpu_timers[i]);
    g_cpu_timer_count = 0;
    g_cpu_on = false;
    usleep(20000);
    const unsigned n = std::min<unsigned>(g_cpu_count.load(), kCpuMax);
    const char* root = getenv("XRAY_APP_PATH");
    char path[560];
    snprintf(path, sizeof path, "%s/cpu_prof.txt", root ? root : ".");
    FILE* f = fopen(path, "w");
    if (!f)
        return;
    uintptr_t base_main = 0;
    for (unsigned i = 0; i < n; ++i)
    {
        const CpuSample& s = g_cpu_samples[i];
        fprintf(f, "%d", s.tid);
        for (int k = 0; k < s.n; ++k)
        {
            Dl_info info{};
            if (dladdr(reinterpret_cast<void*>(s.pc[k]), &info) && info.dli_fname)
            {
                const uintptr_t off = s.pc[k] - reinterpret_cast<uintptr_t>(info.dli_fbase);
                if (strstr(info.dli_fname, "libmain.so"))
                    fprintf(f, " %lx", static_cast<unsigned long>(off));
                else
                {
                    const char* b = strrchr(info.dli_fname, 47);
                    fprintf(f, " %s+%lx", b ? b + 1 : info.dli_fname, static_cast<unsigned long>(off));
                }
            }
            else
                fprintf(f, " ?%lx", static_cast<unsigned long>(s.pc[k]));
        }
        fprintf(f, "\n");
    }
    fclose(f);
    (void)base_main;
    Msg("* Профиль процессора: %u выборок -> %s", n, path);
}

// ---------------------------------------------------------------------------
// Сторож зависаний кадра: поток наблюдения (см. stall_on_signal).
XRCORE_API int g_stall_watch_ms = 500;

namespace
{
void stall_put(pcstr format, ...)
{
    if (g_events_fd < 0)
        return;
    char line[600];
    va_list args;
    va_start(args, format);
    const int len = vsnprintf(line, sizeof line, format, args);
    va_end(args);
    if (len > 0)
    {
        events_flush();
        (void)!::write(g_events_fd, line, size_t(len < int(sizeof line) ? len : int(sizeof line) - 1));
    }
}

void stall_read_proc(pcstr what, char* out, size_t size)
{
    char path[96];
    snprintf(path, sizeof path, "/proc/self/task/%d/%s", g_stall_tid, what);
    out[0] = 0;
    const int fd = ::open(path, O_RDONLY);
    if (fd < 0)
        return;
    const ssize_t got = ::read(fd, out, size - 1);
    ::close(fd);
    out[got > 0 ? got : 0] = 0;
    for (char* c = out; *c; ++c)
        if (*c == '\n')
            *c = ' ';
}

// Состояние потока из /proc/<tid>/stat: буква после «(имя) ».
char stall_thread_state()
{
    char stat[512];
    stall_read_proc("stat", stat, sizeof stat);
    const char* p = strrchr(stat, ')');
    return p && p[1] == ' ' && p[2] ? p[2] : '?';
}

void stall_sample(u32 stalled_ms, int k)
{
    char wchan[96];
    stall_read_proc("wchan", wchan, sizeof wchan);
    const char state = stall_thread_state();
    stall_put("    --- снимок %d: стоит %u мс, состояние %c, ждёт [%s] ---\n", k, stalled_ms, state,
        wchan[0] ? wchan : "-");
    g_stall_done.store(0, std::memory_order_relaxed);
    g_stall_req.store(1, std::memory_order_release);
    syscall(SYS_tgkill, getpid(), g_stall_tid, SIGUSR2);
    for (int i = 0; i < 20 && !g_stall_done.load(std::memory_order_acquire); ++i)
        usleep(5000);
    if (!g_stall_done.load(std::memory_order_acquire))
    {
        g_stall_req.store(0, std::memory_order_relaxed);
        char sc[128];
        stall_read_proc("syscall", sc, sizeof sc);
        stall_put("    сигнал не дошёл за 100 мс: поток в ядре (системный вызов: %s)\n", sc[0] ? sc : "?");
        return;
    }
    for (int i = 0; i < g_stall_pc_n; ++i)
    {
        const uintptr_t pc = g_stall_pc[i];
        Dl_info info{};
        if (dladdr(reinterpret_cast<void*>(pc), &info) && info.dli_fname)
        {
            const char* base = strrchr(info.dli_fname, '/');
            stall_put("    #%02d pc %p  %s+0x%lx (%s)\n", i, reinterpret_cast<void*>(pc), base ? base + 1 : info.dli_fname,
                static_cast<unsigned long>(pc - reinterpret_cast<uintptr_t>(info.dli_fbase)),
                info.dli_sname ? info.dli_sname : "?");
        }
        else
            stall_put("    #%02d pc %p\n", i, reinterpret_cast<void*>(pc));
    }
}

// Последние этапы кадра потока кадра из «чёрного ящика».
void stall_box_marks()
{
    if (!g_box)
        return;
    const BoxSlot* last[4]{};
    for (u32 i = 0; i < kBoxSlots; ++i)
    {
        const BoxSlot& s = g_box->slots[i];
        if (!s.seq || int(s.tid) != g_stall_tid)
            continue;
        for (int k = 0; k < 4; ++k)
        {
            if (!last[k] || last[k]->seq < s.seq)
            {
                for (int m = 3; m > k; --m)
                    last[m] = last[m - 1];
                last[k] = &s;
                break;
            }
        }
    }
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    const u32 now_ms = u32((ts.tv_sec - g_box_start.tv_sec) * 1000 + (ts.tv_nsec - g_box_start.tv_nsec) / 1000000);
    for (int k = 3; k >= 0; --k)
    {
        if (!last[k])
            continue;
        char text[kBoxText + 1];
        memcpy(text, last[k]->text, kBoxText);
        text[kBoxText] = 0;
        stall_put("    этап кадра %u, %u мс назад: %s\n", last[k]->frame, now_ms - last[k]->ms, text);
    }
}

bool stall_beat_moved(u64 beat) { return g_stall_beat_ns.load(std::memory_order_acquire) != beat; }

void* stall_main(void*)
{
    pthread_setname_np(pthread_self(), "xr_stall");
    u32 reports = 0;
    for (;;)
    {
        usleep(100000);
        events_flush();
        const int limit_ms = g_stall_loading.load() ? int(kStallLoadingMs) : g_stall_watch_ms;
        if (limit_ms <= 0 || g_stall_background.load() || reports >= kStallMaxReports)
            continue;
        const u64 beat = g_stall_beat_ns.load(std::memory_order_acquire);
        if (!beat || stall_now_ns() - beat < u64(limit_ms) * 1000000ull)
            continue;
        if (g_events_fd == -2)
            events_open();
        ++reports;
        const u32 frame = g_stall_frame.load();
        timespec rt;
        clock_gettime(CLOCK_REALTIME, &rt);
        tm t;
        localtime_r(&rt.tv_sec, &t);
        stall_put("%02d:%02d:%02d.%03d !!! ЗАВИСАНИЕ кадра %u%s: поток кадра %d стоит дольше %d мс\n", t.tm_hour, t.tm_min,
            t.tm_sec, int(rt.tv_nsec / 1000000), frame, g_stall_loading.load() ? " (загрузка)" : "", g_stall_tid, limit_ms);
        stall_box_marks();
        // Снимки раз в секунду, пока кадр стоит (не больше шести), затем ждём конца.
        int k = 0;
        u64 next_sample = 0;
        while (!stall_beat_moved(beat) && !g_stall_background.load())
        {
            const u64 now = stall_now_ns();
            if (k < 6 && now >= next_sample)
            {
                stall_sample(u32((now - beat) / 1000000ull), ++k);
                next_sample = now + 1000000000ull;
            }
            usleep(50000);
        }
        const u32 total_ms = u32((stall_now_ns() - beat) / 1000000ull);
        stall_put("    --- кадр %u стоял %u мс%s\n", frame, total_ms,
            g_stall_background.load() ? " (игра ушла в фон)" : "");
        g_stall_ended_ms.store(total_ms, std::memory_order_release);
    }
    return nullptr;
}
} // namespace

void xr_stall_beat()
{
    if (!g_stall_started)
    {
        g_stall_started = true;
        g_stall_tid = int(syscall(SYS_gettid));
        // Обработчик общий с cpu_sample: он и снимает стек сторожу.
        struct sigaction sa{};
        sa.sa_sigaction = cpu_prof_handler;
        sa.sa_flags = SA_RESTART | SA_SIGINFO;
        sigaction(SIGUSR2, &sa, nullptr);
        pthread_t th;
        if (pthread_create(&th, nullptr, stall_main, nullptr) == 0)
            pthread_detach(th);
    }
    g_stall_frame.store(unsigned(Core.dwFrame), std::memory_order_relaxed);
    g_stall_beat_ns.store(stall_now_ns(), std::memory_order_release);
    if (const u32 ended = g_stall_ended_ms.exchange(0, std::memory_order_acq_rel))
        Msg("! Кадр стоял %u мс -- стек потока кадра в xr_events.log (ЗАВИСАНИЕ)", ended);
}

void xr_stall_loading(bool on)
{
    g_stall_loading.store(on ? 1 : 0);
    g_stall_beat_ns.store(stall_now_ns(), std::memory_order_release);
}

void xr_stall_background(bool on)
{
    g_stall_background.store(on ? 1 : 0);
    g_stall_beat_ns.store(stall_now_ns(), std::memory_order_release);
}
#endif

namespace
{
// Предел строк в памяти (консоль игры): держим последние, старые выбрасываем блоком. Полный текст -- в xr_events.log
// и файле журнала.
constexpr size_t LOGFILE_MAX_LINES = 20000;
constexpr size_t LOGFILE_TRIM_LINES = 4000;
// Подряд идущие одинаковые строки: две копии пропускаем, остальные сворачиваем в одну итоговую строку.
constexpr u32 LOG_REPEAT_PASS = 2;
std::string g_last_line;
u32 g_last_repeat = 0;

#if defined(XR_PLATFORM_ANDROID)
// logcat -- только в отладочной сборке или по переменной окружения XRAY_LOGCAT=1: каждый __android_log_write --
// системный вызов, а читает его только разработчик.
bool logcat_enabled()
{
#ifndef NDEBUG
    return true;
#else
    static const bool on = [] {
        const char* v = getenv("XRAY_LOGCAT");
        return v && v[0] && v[0] != '0';
    }();
    return on;
#endif
}
#endif

void AddOneRaw(pcstr split)
{
#if defined(XR_PLATFORM_ANDROID)
    events_write(split);
    if (logcat_enabled())
    {
        OutputDebugString(split);
        OutputDebugString("\n");
    }
#else
    OutputDebugString(split);
    OutputDebugString("\n");
#endif

    LogFile.push_back(split);
    if (LogFile.size() > LOGFILE_MAX_LINES)
        LogFile.erase(LogFile.begin(), LogFile.begin() + LOGFILE_TRIM_LINES);

    // exec CallBack
    if (LogExecCB && LogCB)
        LogCB(split);

    if (LogWriter)
    {
        LogWriter->w_printf("%s\r\n", split);

        if (ForceFlushLog)
            FlushLog();
    }
}
} // namespace

void AddOne(pcstr split)
{
    if (!split)
        split = "(null)";
    ScopeLock scope{ &logCS };
    if (g_last_repeat || !g_last_line.empty())
    {
        if (g_last_line == split)
        {
            if (++g_last_repeat > LOG_REPEAT_PASS)
                return;
            AddOneRaw(split);
            return;
        }
        if (g_last_repeat > LOG_REPEAT_PASS)
        {
            char summary[96];
            snprintf(summary, sizeof summary, "* (предыдущая строка повторена ещё %u раз)", g_last_repeat - LOG_REPEAT_PASS);
            AddOneRaw(summary);
        }
    }
    g_last_line = split;
    g_last_repeat = 0;
    AddOneRaw(split);
}

void Log(pcstr s)
{
    int i, j;
    if (!s)
        s = "(null)";

    const u32 length = xr_strlen(s);
    pstr split = static_cast<pstr>(xr_alloca((length + 1) * sizeof(char)));
    for (i = 0, j = 0; s[i] != 0; i++)
    {
        if (s[i] == '\n')
        {
            split[j] = 0; // end of line
            if (split[0] == 0)
            {
                split[0] = ' ';
                split[1] = 0;
            }
            AddOne(split);
            j = 0;
        }
        else
        {
            split[j++] = s[i];
        }
    }
    split[j] = 0;
    AddOne(split);
}

void __cdecl Msg(pcstr format, ...)
{
    va_list mark;
    string2048 buf;
    va_start(mark, format);
    const int sz = std::vsnprintf(buf, sizeof(buf) - 1, format, mark);
    buf[sizeof(buf) - 1] = 0;
    va_end(mark);
    if (sz)
        Log(buf);
}

void Log(pcstr msg, pcstr dop)
{
    if (!msg)
        msg = "(null)";
    if (!dop)
    {
        Log(msg);
        return;
    }

    const u32 buffer_size = (xr_strlen(msg) + 1 + xr_strlen(dop) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));
    strconcat(buffer_size, buf, msg, " ", dop);
    Log(buf);
}

void Log(pcstr msg, int dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 11 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %i", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned int dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 10 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %u", msg, dop);
    Log(buf);
}

void Log(pcstr msg, long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %li", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %lu", msg, dop);
    Log(buf);
}

void Log(pcstr msg, long long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %lli", msg, dop);
    Log(buf);
}

void Log(pcstr msg, unsigned long long dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %llu", msg, dop);
    Log(buf);
}

void Log(pcstr msg, float dop)
{
    // actually, float string representation should be no more, than 40 characters,
    // but we will count with slight overhead
    const u32 buffer_size = (xr_strlen(msg) + 1 + 64 + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s %f", msg, dop);
    Log(buf);
}

void Log(pcstr msg, const Fvector& dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 2 + 3 * (64 + 1) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s (%f,%f,%f)", msg, VPUSH(dop));
    Log(buf);
}

void Log(pcstr msg, const Fmatrix& dop)
{
    const u32 buffer_size = (xr_strlen(msg) + 2 + 4 * (4 * (64 + 1) + 1) + 1) * sizeof(char);
    pstr buf = static_cast<pstr>(xr_alloca(buffer_size));

    xr_sprintf(buf, buffer_size, "%s:\n%f,%f,%f,%f\n%f,%f,%f,%f\n%f,%f,%f,%f\n%f,%f,%f,%f\n", msg, dop.i.x, dop.i.y,
        dop.i.z, dop._14_, dop.j.x, dop.j.y, dop.j.z, dop._24_, dop.k.x, dop.k.y, dop.k.z, dop._34_, dop.c.x, dop.c.y,
        dop.c.z, dop._44_);
    Log(buf);
}

void LogWinErr(pcstr msg, long err_code) { Msg("%s: %s", msg, xrDebug::ErrorToString(err_code)); }
LogCallback SetLogCB(const LogCallback& cb)
{
    ScopeLock scope{ &logCS };
    const LogCallback result = LogCB;
    LogCB = cb;
    return (result);
}

pcstr log_name() { return (log_file_name); }

void CreateLog(bool nl)
{
    ZoneScoped;
    LogFile.reserve(1000);

    no_log = nl;

    const bool unique_logs = strstr(Core.Params, "-unique_logs");

    if (unique_logs)
    {
        string32 TimeBuf;
        using namespace std::chrono;
        const auto now = system_clock::now();
        const auto time = system_clock::to_time_t(now);
        std::strftime(TimeBuf, sizeof(TimeBuf), "%d-%m-%y_%H-%M-%S", std::localtime(&time));
        strconcat(log_file_name, Core.ApplicationName, "_", Core.UserName, "_", TimeBuf, ".log");
    }
    else
    {
        strconcat(log_file_name, Core.ApplicationName, "_", Core.UserName, ".log");
    }

    if (FS.path_exist("$logs$"))
        FS.update_path(log_file_name, "$logs$", log_file_name);

    if (no_log)
        return;

    if (!unique_logs)
    {
        // Хранятся журналы десяти последних запусков (решение пользователя 19.10): нынешний, .bkp (прошлый),
        // .bkp2 ... .bkp9. Раньше оставался только один прошлый.
        const xr_string backup_logFName = EFS.ChangeFileExt(log_file_name, ".bkp");
        const auto numbered = [&](int n)
        {
            return n <= 1 ? backup_logFName : backup_logFName + xr_string(std::to_string(n).c_str());
        };
        FS.file_delete(numbered(9).c_str());
        for (int n = 8; n >= 1; --n)
            FS.file_rename(numbered(n).c_str(), numbered(n + 1).c_str(), true);
        FS.file_rename(log_file_name, backup_logFName.c_str(), true);
    }

    if (const auto w = FS.w_open(log_file_name))
    {
        for (u32 it = 0; it < LogFile.size(); it++)
        {
            cpcstr s = LogFile[it].c_str();
            w->w_printf("%s\r\n", s ? s : "");
        }
        w->flush();

        ScopeLock scope{ &logCS };
        LogWriter = w;
    }

    if (strstr(Core.Params, "-force_flushlog"))
        ForceFlushLog = true;
}

void CloseLog(void)
{
    ZoneScoped;
    FlushLog();
#if defined(XR_PLATFORM_ANDROID)
    events_flush();
#endif

    ScopeLock scope{ &logCS };
    if (LogWriter)
        FS.w_close(LogWriter);

    LogFile.clear();
}
