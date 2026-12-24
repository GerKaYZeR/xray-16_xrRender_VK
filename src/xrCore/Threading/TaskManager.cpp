/*
    Copyright (c) 2014-2021 OpenXRay

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/
#include "stdafx.h"

#include "Task.hpp"
#include "TaskManager.hpp"
#if defined(XR_PLATFORM_ANDROID)
#include <sched.h>
#include <unistd.h>
#include <cstdio>
#endif

#include "ScopeLock.hpp"

#include <thread>
#include <chrono>
#include <SDL_events.h>

#include "Math/fast_lc16.hpp"

#include <random>

#if defined(XR_ARCHITECTURE_X86) || defined(XR_ARCHITECTURE_X64) || defined(XR_ARCHITECTURE_E2K)
#include <immintrin.h>
#elif defined(XR_ARCHITECTURE_ARM) || defined(XR_ARCHITECTURE_ARM64)
#include "sse2neon/sse2neon.h"
#elif defined(XR_ARCHITECTURE_RISCV)
#include "sse2rvv/sse2rvv.h"
#elif defined(XR_ARCHITECTURE_PPC64)
#include <xmmintrin.h>
#else
#error Add your platform here
#endif

xr_unique_ptr<TaskManager> TaskScheduler;

static constexpr size_t OTHER_THREADS_COUNT = 1; // Primary and Secondary thread

class TaskStorageSize
{
    template <int E, typename Dummy = void> // XXX: remove Dummy workaround when gcc will finally match the standard
    struct PowerOfTwo
    {
        static constexpr size_t value = 2 * PowerOfTwo<E - 1>::value;
    };

    template <typename Dummy>
    struct PowerOfTwo<0, Dummy>
    {
        static constexpr size_t value = 1;
    };

public:
    template <size_t Power>
    static constexpr size_t Get()
    {
        return PowerOfTwo<Power>::value;
    }
};

static constexpr size_t TASK_STORAGE_SIZE = TaskStorageSize::Get<12>(); // 4096 tasks
static constexpr size_t TASK_STORAGE_MASK = TASK_STORAGE_SIZE - 1;

class TaskAllocator
{
    size_t m_allocated{};
    Task   m_storage[TASK_STORAGE_SIZE];

public:
    Task* allocate() noexcept
    {
        Task* task = &m_storage[m_allocated++ & TASK_STORAGE_MASK];
        VERIFY(task->IsFinished());
        return task;
    }
} static thread_local s_tl_allocator;

// Multi producer
// Multi consumer
class TaskQueue
{
    std::atomic_size_t  m_head_pos{};
    std::atomic_size_t  m_tail_pos{};
    Task*               m_storage[TASK_STORAGE_SIZE]{};

public:
    void push(Task* task) noexcept
    {
        const auto task_pos = m_tail_pos.fetch_add(1, std::memory_order_acq_rel);
        VERIFY2(task_pos - m_head_pos.load(std::memory_order_acquire) < TASK_STORAGE_SIZE, "Task queue overflow");
        m_storage[task_pos & TASK_STORAGE_MASK] = task;
    }

    Task* pop() noexcept
    {
        size_t head_pos = m_head_pos.load(std::memory_order_acquire);
        Task* task = m_storage[head_pos & TASK_STORAGE_MASK];
        if (!task)
            return nullptr;

        const bool success = m_head_pos.compare_exchange_weak(head_pos, head_pos + 1, std::memory_order_acq_rel);
        if (success)
        {
            m_storage[head_pos & TASK_STORAGE_MASK] = nullptr;
            return task;
        }
        return nullptr;
    }

    Task* steal() noexcept
    {
        return pop();
    }

    size_t size() const noexcept
    {
        return m_head_pos - m_tail_pos;
    }

    bool empty() const noexcept
    {
        return size() == 0;
    }
};

struct TaskWorkerStats
{
    size_t allocatedTasks{};
    size_t pushedTasks{};
    size_t finishedTasks{};
};

#if defined(XR_PLATFORM_ANDROID)
// Рабочие потоки на «малых» ядрах: короткая задача на потоке с малой загрузкой стартует на ядре A55 при 800 МГц, и
// обход сцены, который на большом ядре занимает 2-4 мс, затягивается на 12-26 мс -- главный поток ждёт его в Render
// (рывки кадра, разбор 9.11). task_pin_big 1 -- рабочие потоки только на быстрых ядрах.
XRCORE_API int g_task_pin_big = -1; // -1 авто (быстрые ядра, если их три и больше), 0 нет, 1 всегда
namespace
{
unsigned long long big_core_mask()
{
    static unsigned long long mask = [] {
        long freq[64]{};
        long best = 0;
        int n = int(sysconf(_SC_NPROCESSORS_CONF));
        if (n > 64)
            n = 64;
        for (int i = 0; i < n; ++i)
        {
            char path[96];
            snprintf(path, sizeof(path), "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", i);
            if (FILE* f = fopen(path, "r"))
            {
                if (fscanf(f, "%ld", &freq[i]) != 1)
                    freq[i] = 0;
                fclose(f);
            }
            if (freq[i] > best)
                best = freq[i];
        }
        unsigned long long m = 0;
        for (int i = 0; i < n; ++i)
            if (best > 0 && freq[i] * 100 >= best * 75)
                m |= 1ull << i;
        return m;
    }();
    return mask;
}

void apply_worker_affinity(int mode)
{
    const unsigned long long big = big_core_mask();
    const int n = int(sysconf(_SC_NPROCESSORS_CONF));
    const unsigned long long all = n >= 64 ? ~0ull : ((1ull << n) - 1);
    const int big_count = __builtin_popcountll(big);
    // Авто: только когда быстрых ядер хватает на главный поток и рабочих (3 и больше) и они не все ядра.
    const bool big_only = big != 0 && big != all && (mode > 0 || (mode < 0 && big_count >= 3));
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int i = 0; i < n && i < 64; ++i)
        if (!big_only || (big >> i & 1))
            CPU_SET(i, &set);
    sched_setaffinity(0, sizeof(set), &set);
}
} // namespace

// Для потоков вне TaskManager (поток параллельной последовательности кадра).
XRCORE_API void xr_apply_thread_affinity() { apply_worker_affinity(g_task_pin_big); }
#endif

class TaskWorker : public TaskQueue, public TaskWorkerStats
{
public:
    fast_lc16        random{ this };
    size_t           id    { size_t(-1) };
    int              pinApplied{ 1000 };
} static thread_local s_tl_worker;

TaskManager::TaskManager()
{
    ZoneScoped;
    workers.reserve(std::thread::hardware_concurrency() + 1); // +1: поток параллельной последовательности кадра
    RegisterThisThreadAsWorker();
}

void TaskManager::SpawnThreads()
{
    ZoneScoped;

    const u32 threads = std::thread::hardware_concurrency() - OTHER_THREADS_COUNT;
    workerThreads.reserve(threads);

    for (u32 i = 0; i < threads; ++i)
    {
        workerThreads.emplace_back(Threading::RunThread("Task Worker", &TaskManager::TaskWorkerStart, this));
    }
}

TaskManager::~TaskManager()
{
    ZoneScoped;
    shouldStop.store(true, std::memory_order_release);

    // Event::Set() wakes up only one thread
    // Try to wake all of them
    const auto count = workerThreads.size();
    for (size_t i = 0; i < count; ++i)
        newWorkArrived.Set();

    // Finish all pending tasks
    while (Task* t = s_tl_worker.pop())
    {
        ExecuteTask(*t);
    }

    UnregisterThisThreadAsWorker();
    while (workers.size() > auxWorkers.load(std::memory_order_acquire))
    {
        newWorkArrived.Set();
        Sleep(0);
    }
    for (auto& thread : workerThreads)
    {
        if (thread.joinable())
            thread.join();
    }
}

void TaskManager::RegisterThisThreadAsWorker()
{
    ZoneScoped;
    std::lock_guard guard{ workersLock };

    R_ASSERT2(workers.size() < workers.capacity(),
        "You must change OTHER_THREADS_COUNT if you want to register more custom threads.");

    s_tl_worker.id = workers.size();
    workers.emplace_back(&s_tl_worker);
}

void TaskManager::RegisterThisThreadAsAuxWorker()
{
    auxWorkers.fetch_add(1, std::memory_order_acq_rel);
    RegisterThisThreadAsWorker();
}

void TaskManager::UnregisterThisThreadAsWorker()
{
    ZoneScoped;
    std::lock_guard guard{ workersLock };

    shouldPause.store(true, std::memory_order_release);
    while (activeWorkersCount.load(std::memory_order_relaxed))
        Sleep(2);

    s_tl_worker.id = size_t(-1);

    const auto it = std::find(workers.begin(), workers.end(), &s_tl_worker);
    if (it != workers.end())
        workers.erase(it);

    shouldPause.store(false, std::memory_order_release);
}

void TaskManager::SetThreadStatus(bool active) noexcept
{
    if (active)
        activeWorkersCount.fetch_add(1, std::memory_order_relaxed);
    else
        activeWorkersCount.fetch_sub(1, std::memory_order_relaxed);
}

void TaskManager::TaskWorkerStart()
{
    RegisterThisThreadAsWorker();
    SetThreadStatus(true);

    while (!shouldStop.load(std::memory_order_consume))
    {
#if defined(XR_PLATFORM_ANDROID)
        {
            const int want = g_task_pin_big;
            if (s_tl_worker.pinApplied != want)
            {
                apply_worker_affinity(want);
                s_tl_worker.pinApplied = want;
            }
        }
#endif
        if (!shouldPause.load(std::memory_order_consume))
        {
            if (ExecuteOneTask())
                continue;
        }

        SetThreadStatus(false);
        {
            do
            {
                newWorkArrived.Wait();
            } while (shouldPause.load(std::memory_order_consume));
        }
        SetThreadStatus(true);
    }

    SetThreadStatus(false);

    // Finish all pending tasks
    while (Task* t = s_tl_worker.pop())
    {
        ExecuteTask(*t);
    }

    // Prepare to exit
    UnregisterThisThreadAsWorker();
}

Task* TaskManager::TryToSteal() const
{
    // Plain modulo of the 16-bit generator: a std::uniform_int_distribution
    // over it built a bits-engine adaptor on every call (seen in CPU profiles
    // of idle workers). The slight modulo bias does not matter for choosing a
    // victim to steal from.
    const u32 count = u32(workers.size());
    if (count < 2)
        return nullptr;

    int steal_attempts = 5;
    while (steal_attempts > 0)
    {
        const u32 idx = u32(s_tl_worker.random()) % count;
        TaskWorker* other = workers[idx];
        // Picking itself is an attempt too: with one other worker the loop
        // could otherwise spin for a long time, and with one worker forever.
        if (other == &s_tl_worker)
        {
            --steal_attempts;
            continue;
        }
        if (auto* task = other->steal())
        {
            if (!other->empty())
                newWorkArrived.Set();
            return task;
        }
        --steal_attempts;
    }
    return nullptr;
}

Task* TaskManager::AllocateTask() noexcept
{
    ++s_tl_worker.allocatedTasks;
    Task* task = s_tl_allocator.allocate();
    // Release has no VERIFY: if the ring wrapped onto a task that is still pending, help to run tasks instead of
    // silently overwriting it (bounded, so a never-pushed task cannot hang us).
    if (!task->IsFinished() && TaskScheduler)
    {
        for (int spin = 0; spin < 200000 && !task->IsFinished(); ++spin)
        {
            if (!TaskScheduler->ExecuteOneTask())
                std::this_thread::yield();
        }
    }
    return task;
}

void TaskManager::PushTask(Task& task) noexcept
{
    s_tl_worker.push(&task);
    newWorkArrived.Set();
    ++s_tl_worker.pushedTasks;
}

void TaskManager::ExecuteTask(Task& task)
{
    task();
    ++s_tl_worker.finishedTasks;
}

void TaskManager::RunTask(Task& task)
{
    ExecuteTask(task);
}

void TaskManager::Wait(const Task& task, bool updateSystemEvents /*= false*/) const
{
    ZoneScoped;
    while (!task.IsFinished())
    {
        ExecuteOneTask();
        if (s_tl_worker.id == 0 && (xrDebug::ProcessingFailure() || updateSystemEvents))
            SDL_PumpEvents(); // Necessary to prevent dead locks
    }
}

// Сколько микросекунд поток ждёт задачу, не берясь за чужие (0 -- сразу помогать, как Wait).
XRCORE_API int g_task_wait_idle_us = 1000;

// Ждать задачу, которую выполняет рабочий поток, не забирая из своей очереди другие. Обычный Wait берёт
// последнюю поставленную задачу: поток кадра, дожидаясь окклюзии, сам выполнял расчёт травы, поставленный
// следом (70% расчётов -- на потоке кадра). Здесь он коротко ждёт; если задачу за отведённое время никто
// не закончил (рабочие потоки заняты или спят) -- помогает, как раньше.
void TaskManager::WaitIdle(const Task& task) const
{
    const int budget = g_task_wait_idle_us;
    if (budget > 0 && !task.IsFinished())
    {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::microseconds(budget);
        while (!task.IsFinished())
        {
            for (int i = 0; i < 32 && !task.IsFinished(); ++i)
            {
#if defined(__aarch64__)
                __asm__ __volatile__("yield");
#endif
            }
            if (std::chrono::steady_clock::now() >= deadline)
                break;
        }
    }
    Wait(task);
}

bool TaskManager::ExecuteOneTask() const
{
    Task* task = s_tl_worker.pop();

    if (!task)
        task = workers[0]->steal();

    if (!task)
        task = TryToSteal();

    if (task)
    {
        ExecuteTask(*task);
        return true;
    }
    return false;
}

size_t TaskManager::GetWorkersCount() const noexcept
{
    return workers.size();
}

void TaskManager::SetCurrentThreadAuxId() noexcept { s_tl_worker.id = std::thread::hardware_concurrency(); }

size_t TaskManager::GetCurrentWorkerID() noexcept
{
    return s_tl_worker.id;
}

void TaskManager::GetStats(size_t& allocated, size_t& pushed, size_t& finished)
{
    std::lock_guard guard{ workersLock };
    for (const TaskWorker* worker : workers)
    {
        allocated += worker->allocatedTasks;
        pushed += worker->pushedTasks;
        finished += worker->finishedTasks;
    }
}
