#include "stdafx.h"

#include "xrGuardAlloc.h"

#if defined(XR_PLATFORM_ANDROID) || defined(XR_PLATFORM_LINUX)

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#include <unwind.h>
#if defined(XR_PLATFORM_ANDROID)
#include <android/log.h>
#include <sys/system_properties.h>
#endif

namespace xr_guard
{
bool g_enabled = false;

namespace
{
constexpr u32 kSlots = 4096;      // страниц с данными
constexpr u32 kQuarantine = 1024; // сколько освобождённых страниц держать закрытыми
constexpr u32 kFrames = 20;

enum class State : u8 { Free, Live, Quarantined };

struct Slot
{
    void* ptr;
    size_t size;
    State state;
    bool right_aligned; // конец блока у защитной страницы (ловит переполнение), иначе начало (ловит выход назад)
    u32 alloc_tid, free_tid;
    u32 nalloc, nfree;
    void* alloc_pc[kFrames];
    void* free_pc[kFrames];
};

char* g_base = nullptr;
size_t g_page = 4096;
size_t g_region = 0;
u32 g_rate = 0;
std::atomic<u32> g_counter{ 0 };
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
Slot* g_slots = nullptr;
u32* g_free_list = nullptr;
u32 g_free_count = 0;
u32* g_quarantine = nullptr; // кольцо индексов
u32 g_q_head = 0, g_q_count = 0;
std::atomic<u32> g_sampled{ 0 }, g_skipped{ 0 };
std::atomic<bool> g_dead{ false }; // после первого отчёта ничего не берём и не освобождаем: замки уже не нужны
struct sigaction g_old_segv;

struct Lock
{
    Lock() { while (g_lock.test_and_set(std::memory_order_acquire)) { } }
    ~Lock() { g_lock.clear(std::memory_order_release); }
};

struct BtState
{
    void** out;
    u32 n;
};

_Unwind_Reason_Code bt_cb(_Unwind_Context* ctx, void* arg)
{
    auto* s = static_cast<BtState*>(arg);
    if (s->n >= kFrames)
        return _URC_END_OF_STACK;
    const uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc)
        s->out[s->n++] = reinterpret_cast<void*>(pc);
    return _URC_NO_REASON;
}

u32 backtrace_here(void** out)
{
    BtState s{ out, 0 };
    _Unwind_Backtrace(bt_cb, &s);
    return s.n;
}

u32 tid() { return u32(gettid()); }

void out_line(const char* line)
{
    g_dead.store(true);
    g_enabled = false;
#if defined(XR_PLATFORM_ANDROID)
    __android_log_write(ANDROID_LOG_ERROR, "xr_guard", line);
#else
    (void)!::write(2, line, strlen(line));
#endif
    Msg("! %s", line);
}

void print_stack(const char* title, void* const* pcs, u32 n)
{
    char line[512];
    out_line(title);
    for (u32 i = 0; i < n; ++i)
    {
        Dl_info info{};
        if (dladdr(pcs[i], &info) && info.dli_fname)
        {
            const char* mod = strrchr(info.dli_fname, '/');
            mod = mod ? mod + 1 : info.dli_fname;
            const uintptr_t off = uintptr_t(pcs[i]) - uintptr_t(info.dli_fbase);
            snprintf(line, sizeof line, "    #%02u %s+0x%lx (%s)", i, mod, (unsigned long)off,
                info.dli_sname ? info.dli_sname : "?");
        }
        else
            snprintf(line, sizeof line, "    #%02u %p", i, pcs[i]);
        out_line(line);
    }
}

void describe_slot(const char* what, u32 idx)
{
    Slot& s = g_slots[idx];
    char line[256];
    snprintf(line, sizeof line, "%s: блок %p размер %zu (%s), выделен потоком %u, освобождён потоком %u", what, s.ptr,
        s.size, s.right_aligned ? "у задней границы" : "у передней границы", s.alloc_tid,
        s.state == State::Quarantined ? s.free_tid : 0u);
    out_line(line);
    print_stack("  выделен здесь:", s.alloc_pc, s.nalloc);
    if (s.state == State::Quarantined)
        print_stack("  освобождён здесь:", s.free_pc, s.nfree);
}

[[noreturn]] void die(const char* msg)
{
    out_line(msg);
    FlushLog();
    signal(SIGABRT, SIG_DFL);
    abort();
}

char* data_page(u32 slot) { return g_base + g_page * (1 + 2 * size_t(slot)); }

void on_segv(int sig, siginfo_t* info, void* ctx)
{
    const char* addr = static_cast<const char*>(info->si_addr);
    if (addr >= g_base && addr < g_base + g_region)
    {
        alarm(5); // если отчёт повиснет на замке журнала -- процесс всё равно завершится
        const size_t page = size_t(addr - g_base) / g_page;
        char line[200];
        snprintf(line, sizeof line, "=== GUARD: обращение к %p (страница %zu из %zu) ===", addr, page, g_region / g_page);
        out_line(line);
        if (page & 1)
        {
            const u32 idx = u32((page - 1) / 2);
            describe_slot("Обращение к освобождённому блоку (use-after-free)", idx);
        }
        else
        {
            const long prev = long(page / 2) - 1; // страница данных перед защитной
            const long next = long(page / 2);     // после
            if (prev >= 0 && g_slots[prev].state == State::Live && g_slots[prev].right_aligned)
                describe_slot("Переполнение блока (запись/чтение за концом)", u32(prev));
            else if (next < long(kSlots) && g_slots[next].state == State::Live && !g_slots[next].right_aligned)
                describe_slot("Выход за начало блока", u32(next));
            else
            {
                out_line("Защитная страница; рядом нет живого блока -- вероятно, обращение к уже освобождённому");
                if (prev >= 0)
                    describe_slot("Предыдущий блок", u32(prev));
                if (next < long(kSlots))
                    describe_slot("Следующий блок", u32(next));
            }
        }
        void* here[kFrames];
        const u32 n = backtrace_here(here);
        print_stack("  обращение отсюда (обработчик):", here, n);
        FlushLog();
    }
    // дальше -- как обычно: системный отчёт о падении
    sigaction(SIGSEGV, &g_old_segv, nullptr);
    (void)ctx;
    (void)sig;
}
} // namespace

void init()
{
    u32 rate = 0;
#if defined(XR_PLATFORM_ANDROID)
    char v[PROP_VALUE_MAX]{};
    if (__system_property_get("debug.xray.guard", v) > 0)
        rate = u32(atoi(v));
#endif
    if (const char* e = getenv("XR_GUARD"))
        rate = u32(atoi(e));
    if (!rate)
        return;

    g_page = size_t(sysconf(_SC_PAGESIZE));
    g_region = g_page * (2 * size_t(kSlots) + 1);
    void* base = mmap(nullptr, g_region, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (base == MAP_FAILED)
        return;
    g_base = static_cast<char*>(base);
    g_slots = static_cast<Slot*>(calloc(kSlots, sizeof(Slot)));
    g_free_list = static_cast<u32*>(malloc(sizeof(u32) * kSlots));
    g_quarantine = static_cast<u32*>(malloc(sizeof(u32) * kQuarantine));
    if (!g_slots || !g_free_list || !g_quarantine)
        return;
    for (u32 i = 0; i < kSlots; ++i)
        g_free_list[i] = kSlots - 1 - i;
    g_free_count = kSlots;
    g_rate = rate;

    struct sigaction sa{};
    sa.sa_sigaction = on_segv;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, &g_old_segv);

    g_enabled = true;
#if defined(XR_PLATFORM_ANDROID)
    char line[160];
    snprintf(line, sizeof line, "включён: каждое %u-е выделение до %zu байт, %u страниц, карантин %u", rate, g_page,
        kSlots, kQuarantine);
    __android_log_write(ANDROID_LOG_INFO, "xr_guard", line);
#endif
}

void* alloc_sampled(size_t size, size_t alignment) noexcept
{
    if (size == 0 || size > g_page || alignment > 16 || g_dead.load(std::memory_order_relaxed))
        return nullptr;
    if (g_counter.fetch_add(1, std::memory_order_relaxed) % g_rate != 0)
        return nullptr;

    void* pcs[kFrames];
    const u32 n = backtrace_here(pcs);

    Lock lock;
    if (g_free_count == 0)
    {
        ++g_skipped;
        return nullptr;
    }
    const u32 idx = g_free_list[--g_free_count];
    char* page = data_page(idx);
    if (mprotect(page, g_page, PROT_READ | PROT_WRITE) != 0)
    {
        ++g_skipped;
        g_free_list[g_free_count++] = idx;
        return nullptr;
    }
    const size_t rounded = (size + 15) & ~size_t(15);
    Slot& s = g_slots[idx];
    s.right_aligned = (g_sampled.fetch_add(1, std::memory_order_relaxed) & 1) == 0;
    s.ptr = s.right_aligned ? page + g_page - rounded : page;
    s.size = size;
    s.state = State::Live;
    s.alloc_tid = tid();
    s.nalloc = n;
    memcpy(s.alloc_pc, pcs, sizeof(void*) * n);
    s.nfree = 0;
    return s.ptr;
}

bool owns(const void* p) noexcept
{
    const char* c = static_cast<const char*>(p);
    return g_base && c >= g_base && c < g_base + g_region;
}

size_t usable_size(const void* p) noexcept
{
    const size_t page = size_t(static_cast<const char*>(p) - g_base) / g_page;
    if (!(page & 1))
        return 0;
    return g_slots[(page - 1) / 2].size;
}

void release(void* p) noexcept
{
    if (g_dead.load())
        return;
    const size_t page = size_t(static_cast<char*>(p) - g_base) / g_page;
    if (!(page & 1))
        die("GUARD: освобождается указатель на защитной странице");
    const u32 idx = u32((page - 1) / 2);
    void* pcs[kFrames];
    const u32 n = backtrace_here(pcs);

    Lock lock;
    Slot& s = g_slots[idx];
    if (s.state == State::Quarantined)
    {
        out_line("=== GUARD: двойное освобождение ===");
        describe_slot("Блок", idx);
        print_stack("  второе освобождение здесь:", pcs, n);
        die("GUARD: двойное освобождение");
    }
    if (s.state != State::Live || s.ptr != p)
    {
        out_line("=== GUARD: освобождение указателя, не совпадающего с выданным ===");
        describe_slot("Блок", idx);
        print_stack("  освобождение здесь:", pcs, n);
        die("GUARD: неверное освобождение");
    }
    s.state = State::Quarantined;
    s.free_tid = tid();
    s.nfree = n;
    memcpy(s.free_pc, pcs, sizeof(void*) * n);
    mprotect(data_page(idx), g_page, PROT_NONE);

    if (g_q_count == kQuarantine)
    {
        const u32 old = g_quarantine[g_q_head];
        g_slots[old].state = State::Free;
        g_free_list[g_free_count++] = old;
        g_quarantine[g_q_head] = idx;
        g_q_head = (g_q_head + 1) % kQuarantine;
    }
    else
    {
        g_quarantine[(g_q_head + g_q_count) % kQuarantine] = idx;
        ++g_q_count;
    }
}
} // namespace xr_guard

#else

namespace xr_guard
{
bool g_enabled = false;
void init() {}
void* alloc_sampled(size_t, size_t) noexcept { return nullptr; }
bool owns(const void*) noexcept { return false; }
void release(void*) noexcept {}
size_t usable_size(const void*) noexcept { return 0; }
} // namespace xr_guard

#endif
