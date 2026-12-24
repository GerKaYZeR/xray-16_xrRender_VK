#include "stdafx.h"
#include "xrSheduler.h"
#include "xr_object.h"
#include "GameFont.h"
#include "PerformanceAlert.hpp"
#if defined(XR_PLATFORM_ANDROID)
#include <cxxabi.h>
#include <typeinfo>
#include <algorithm>
#include <unordered_map>
#include <string>
#include <thread>
#include <atomic>
#include "xrCore/Threading/ScopeLock.hpp"
#endif

//#define DEBUG_SCHEDULER
//#define DEBUG_SCHEDULERMT

float psShedulerCurrent = 10.f;
float psShedulerTarget = 10.f;
const float psShedulerReaction = 0.1f;
bool isSheduleInProgress = false;

#if defined(XR_PLATFORM_ANDROID)
// ai_mt: обновления ИИ (shedule_Parallel) -- в потоке ИИ, параллельно рендеру.
ENGINE_API int g_sheduler_mt = 1;
// ai_cap: бюджет отложенных обновлений ИИ не длиннее рендера кадра (минус A-Life): иначе главный поток после рендера
// ждёт задачу ИИ (замер Poco X4 GT, ЗП: ~10 % циклов главного потока уходило в ожидание). Лишние обновления
// переходят на следующие кадры, реже обновляются только дальние/«лишние» по очереди планировщика.
ENGINE_API int g_sheduler_cap = 1;
ENGINE_API u64 g_render_ticks_avg = 0;  // скользящее среднее рендера главного потока (device.cpp)
ENGINE_API u64 g_alife_ticks_avg = 0;   // скользящее среднее задачи A-Life (alife_update_manager.cpp)
namespace
{
std::atomic<u64> s_deferred_ticks{ 0 };
std::atomic<u32> s_deferred_calls{ 0 };
// Скользящее среднее одного отложенного обновления (тики); до первых замеров --
// 0,75 мс: столько стоит обновление сталкера на Adreno 810 / Oryon.
std::atomic<u64> s_deferred_avg{ 0 };
} // namespace
#endif

//-------------------------------------------------------------------------------------
void CSheduler::Initialize()
{
    m_current_step_obj = nullptr;
    m_processing_now = false;
}

void CSheduler::Destroy()
{
    internal_Registration();

    for (u32 it = 0; it < Items.size(); it++)
    {
        if (nullptr == Items[it].Object)
        {
            Items.erase(Items.begin() + it);
            it--;
        }
    }
#ifdef DEBUG
    if (!Items.empty())
    {
        Msg("! Sheduler work-list is not empty");
        for (const auto& item : Items)
            Log(item.Object->shedule_Name().c_str());
    }
#endif

    ItemsRT.clear();
    Items.clear();
    ItemsProcessed.clear();
    Registration.clear();
#if defined(XR_PLATFORM_ANDROID)
    m_deferred.clear();
#endif
}

void CSheduler::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    stats.FrameEnd();
    const float percentage = 100.f * stats.Update.result / Device.GetStats().EngineTotal.result;
    font.OutNext("Object Scheduler:");
    font.OutNext("- update:     %2.2fms, %2.1f%%", stats.Update.result, percentage);
    font.OutNext("- load:       %2.2fms", stats.Load);
    if (alert && stats.Update.result > 3.0f)
        alert->Print(font, "Update    > 3ms:  %3.1f", stats.Update.result);
    stats.FrameStart();
}

void CSheduler::internal_Registration()
{
#if defined(XR_PLATFORM_ANDROID)
    ScopeLock registration_lock(&m_lock);
#endif
    for (u32 it = 0; it < Registration.size(); it++)
    {
        ItemReg& R = Registration[it];
        if (R.OP)
        {
            // register
            // search for paired "unregister"
            bool foundAndErased = false;
            for (u32 pair = it + 1; pair < Registration.size(); pair++)
            {
                ItemReg& R_pair = Registration[pair];
                if (!R_pair.OP && R_pair.Object == R.Object)
                {
                    foundAndErased = true;
                    Registration.erase(Registration.begin() + pair);
                    break;
                }
            }

            // register if non-paired
            if (!foundAndErased)
            {
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal register [%s][%x][%s]", R.Object->shedule_Name().c_str(), R.Object,
                    R.RT ? "true" : "false");
#endif
                internal_Register(R.Object, R.RT);
            }
#ifdef DEBUG_SCHEDULER
            else
                Msg("SCHEDULER: internal register skipped, because unregister found [%s][%x][%s]", "unknown", R.Object,
                    R.RT ? "true" : "false");
#endif
        }
        else
        {
            // unregister
            internal_Unregister(R.Object, R.RT);
        }
    }
    Registration.clear();
}

void CSheduler::internal_Register(ISheduled* object, bool realTime)
{
    VERIFY(!object->GetSchedulerData().b_locked);

    // Fill item structure
    Item item;
    item.dwTimeForExecute = Device.dwTimeGlobal;
    item.dwTimeOfLastExecute = Device.dwTimeGlobal;
    item.scheduled_name = object->shedule_Name();
    item.Object = object;

    if (realTime)
    {
        object->GetSchedulerData().b_RT = true;
        ItemsRT.emplace_back(std::move(item));
    }
    else
    {
        object->GetSchedulerData().b_RT = false;

        // Insert into priority Queue
        Push(item);
    }
}

bool CSheduler::internal_Unregister(ISheduled* object, bool realTime, bool warn_on_not_found)
{
    // the object may be already dead
    // VERIFY (!O->shedule.b_locked);
    if (realTime)
    {
        for (u32 i = 0; i < ItemsRT.size(); i++)
        {
            if (ItemsRT[i].Object == object)
            {
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal unregister [%s][%x][%s]", "unknown", object, "true");
#endif
                ItemsRT.erase(ItemsRT.begin() + i);
                return true;
            }
        }
    }
    else
    {
        for (auto& item : Items)
        {
            if (item.Object == object)
            {
#ifdef DEBUG_SCHEDULER
                Msg("SCHEDULER: internal unregister [%s][%x][%s]", item.scheduled_name.c_str(), object, "false");
#endif
                item.Object = nullptr;
                return true;
            }
        }
    }
    if (m_current_step_obj == object)
    {
#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: internal unregister (self unregistering) [%x][%s]", object, "false");
#endif

        m_current_step_obj = nullptr;
        return true;
    }

#ifdef DEBUG
    if (warn_on_not_found)
        Msg("! scheduled object %s tries to unregister but is not registered", object->shedule_Name().c_str());
#endif

    return false;
}

#ifndef MASTER_GOLD
bool CSheduler::Registered(ISheduled* object) const
{
    u32 count = 0;

    for (const auto& it : ItemsRT)
    {
        if (it.Object == object)
        {
            // Msg ("0x%8x found in RT",object);
            count = 1;
            break;
        }
    }

    for (const auto& it : Items)
    {
        if (it.Object == object)
        {
            // Msg ("0x%8x found in non-RT",object);
            VERIFY(!count);
            count = 1;
            break;
        }
    }

    for (const auto& it : ItemsProcessed)
    {
        if (it.Object == object)
        {
            // Msg ("0x%8x found in process items",object);
            VERIFY(!count);
            count = 1;
            break;
        }
    }

    for (const auto& it : Registration)
    {
        if (it.Object == object)
        {
            if (it.OP)
            {
                // Msg ("0x%8x found in registration on register",object);
                VERIFY(!count);
                ++count;
            }
            else
            {
                // Msg ("0x%8x found in registration on UNregister",object);
                VERIFY(count == 1);
                --count;
            }
        }
    }

    if (!count && m_current_step_obj == object)
    {
        VERIFY2(m_processing_now, "trying to unregister self unregistering object while not processing now");
        count = 1;
    }
    VERIFY(!count || count == 1);
    return count == 1;
}
#endif // !MASTER_GOLD

void CSheduler::Register(ISheduled* A, bool RT)
{
#ifndef MASTER_GOLD
    VERIFY(!Registered(A));
#endif

    ItemReg R;
    R.OP = true;
    R.RT = RT;
    R.Object = A;
    R.Object->GetSchedulerData().b_RT = RT;

#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: register [%s][%x]", A->shedule_Name().c_str(), A);
#endif

#if defined(XR_PLATFORM_ANDROID)
    ScopeLock registration_lock(&m_lock);
#endif
    Registration.push_back(R);
}

void CSheduler::Unregister(ISheduled* A)
{
#ifndef MASTER_GOLD
    VERIFY(Registered(A));
#endif

#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: unregister [%s][%x]", A->shedule_Name().c_str(), A);
#endif

#if defined(XR_PLATFORM_ANDROID)
    ScopeLock registration_lock(&m_lock);
    // Отложенное обновление снятого объекта не выполнять: объект удаляется.
    for (auto& d : m_deferred)
        if (d.Object == A)
            d.Object = nullptr;
#endif

    if (m_processing_now)
    {
        if (internal_Unregister(A, A->GetSchedulerData().b_RT, false))
            return;
    }

    ItemReg R;
    R.OP = false;
    R.RT = A->GetSchedulerData().b_RT;
    R.Object = A;

    Registration.push_back(R);
}

void CSheduler::EnsureOrder(ISheduled* Before, ISheduled* After)
{
    VERIFY(Before->GetSchedulerData().b_RT && After->GetSchedulerData().b_RT);

    for (u32 i = 0; i < ItemsRT.size(); i++)
    {
        if (ItemsRT[i].Object == After)
        {
            Item A = ItemsRT[i];
            ItemsRT.erase(ItemsRT.begin() + i);
            ItemsRT.push_back(A);
            return;
        }
    }
}

void CSheduler::Push(Item& item)
{
    Items.emplace_back(std::move(item));
    std::push_heap(Items.begin(), Items.end());
}

void CSheduler::Pop()
{
    std::pop_heap(Items.begin(), Items.end());
    Items.pop_back();
}

#if defined(XR_PLATFORM_ANDROID)
extern ENGINE_API int g_frame_profile;
namespace
{
// Во что уходит бюджет планировщика: время shedule_Update по классам объектов.
//
// The scheduler spends nearly all of its budget every frame, so the objects
// it updates are chronically late. Which of them are expensive decides where
// to look next; the name is taken before the call, because an object may
// unregister and delete itself inside it.
struct SheduledClassCost
{
    u64 ticks{};
    u32 calls{};
};
std::unordered_map<const char*, SheduledClassCost> s_sheduled_class_cost;

void android_sheduler_classes_report(u32 frames)
{
    std::vector<std::pair<const char*, SheduledClassCost>> sorted(
        s_sheduled_class_cost.begin(), s_sheduled_class_cost.end());
    std::sort(sorted.begin(), sorted.end(),
        [](const auto& a, const auto& b) { return a.second.ticks > b.second.ticks; });
    const double to_ms = 1000.0 / double(CPU::qpc_freq) / double(frames ? frames : 1);
    Msg("* Android: классы планировщика, мс на кадр и вызовов на кадр (из %u):", u32(sorted.size()));
    for (size_t i = 0; i < sorted.size() && i < 10; ++i)
    {
        int status = 0;
        char* name = abi::__cxa_demangle(sorted[i].first, nullptr, nullptr, &status);
        Msg("*   %6.2f  %6.1f  %s", double(sorted[i].second.ticks) * to_ms,
            double(sorted[i].second.calls) / double(frames ? frames : 1),
            status == 0 && name ? name : sorted[i].first);
        free(name);
    }
    s_sheduled_class_cost.clear();
}

// Метки START_PROFILE (profiler.h): только главный поток, как и планировщик.
// Ключ -- указатель на литерал метки (все START_PROFILE получают литералы): без std::string и аллокации на каждую метку.
// Один и тот же текст из разных единиц трансляции может дать разные указатели -- в отчёте они сливаются по тексту.
std::unordered_map<const char*, SheduledClassCost> s_profile_cost;
std::thread::id s_profile_thread;

void android_profile_report(u32 frames)
{
    std::unordered_map<std::string, SheduledClassCost> merged;
    for (const auto& kv : s_profile_cost)
    {
        SheduledClassCost& m = merged[kv.first];
        m.ticks += kv.second.ticks;
        m.calls += kv.second.calls;
    }
    std::vector<std::pair<std::string, SheduledClassCost>> sorted(merged.begin(), merged.end());
    std::sort(sorted.begin(), sorted.end(),
        [](const auto& a, const auto& b) { return a.second.ticks > b.second.ticks; });
    const double to_ms = 1000.0 / double(CPU::qpc_freq) / double(frames ? frames : 1);
    Msg("* Android: метки профиля, мс на кадр и вызовов на кадр:");
    for (size_t i = 0; i < sorted.size() && i < 40; ++i)
        Msg("*   %6.2f  %6.1f  %s", double(sorted[i].second.ticks) * to_ms,
            double(sorted[i].second.calls) / double(frames ? frames : 1), sorted[i].first.c_str());
    s_profile_cost.clear();
    s_profile_thread = std::this_thread::get_id();
}
} // namespace

ENGINE_API void android_profile_add(const char* id, u64 ticks)
{
    // Поток планировщика запоминает отчёт; до первого отчёта меток не копим.
    if (std::this_thread::get_id() != s_profile_thread)
        return;
    SheduledClassCost& cost = s_profile_cost[id];
    cost.ticks += ticks;
    ++cost.calls;
}
#endif

void CSheduler::ProcessStep()
{
    ZoneScoped;

    // Normal priority
    const u32 dwTime = Device.dwTimeGlobal;

#ifdef DEBUG
    CTimer eTimer;
#endif

    for (int i = 0; !Items.empty() && Top().dwTimeForExecute < dwTime; ++i)
    {
        // Update
        Item item = Top();

        if (!item.Object || !item.Object->shedule_Needed())
        {
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister [%s][%x][%s]", item.scheduled_name.c_str(), item.Object, "false");
#endif
            // Erase element
            Pop();
            continue;
        }

        auto& schedulerData = item.Object->GetSchedulerData();

#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: process step [%s][%x][false]", item.scheduled_name.c_str(), item.Object);
#endif

        // Insert into priority Queue
        Pop();

        u32 Elapsed = dwTime - item.dwTimeOfLastExecute;

        // Real update call
        // Msg("------- %d:", Device.dwFrame);
#ifdef DEBUG
        schedulerData.dbg_startframe = Device.dwFrame;
        eTimer.Start();
#endif

        // Calc next update interval
        const u32 dwMin = _max(u32(30), schedulerData.t_min);
        u32 dwMax = (1000 + schedulerData.t_max) / 2;
        const float scale = item.Object->shedule_Scale();
        u32 dwUpdate = dwMin + iFloor(float(dwMax - dwMin) * scale);
        clamp(dwUpdate, u32(_max(dwMin, u32(20))), dwMax);

#if defined(XR_PLATFORM_ANDROID)
        if (g_sheduler_mt && Device.dwPrecacheFrame == 0 && item.Object->shedule_Parallel())
        {
            {
                ScopeLock deferred_lock(&m_lock);
                m_deferred.push_back({ item.Object,
                    clampr(Elapsed, u32(1), u32(_max(u32(schedulerData.t_max), u32(1000)))) });
            }
            u64 estimate = s_deferred_avg.load(std::memory_order_relaxed);
            if (!estimate)
                estimate = CPU::qpc_freq * 3 / 4000; // 0,75 мс
            m_deferred_estimate += estimate;
            item.dwTimeForExecute = dwTime + dwUpdate;
            item.dwTimeOfLastExecute = dwTime;
            ItemsProcessed.emplace_back(std::move(item));
            if (g_sheduler_cap && g_render_ticks_avg)
            {
                const u64 render = g_render_ticks_avg * 85 / 100;
                const u64 floor_ticks = CPU::qpc_freq * 2 / 1000; // не меньше 2 мс: ИИ не должен замирать
                const u64 cap = std::max(render > g_alife_ticks_avg ? render - g_alife_ticks_avg : u64(0), floor_ticks);
                if (m_deferred_estimate > cap)
                    break;
            }
            if (i % 3 != 3 - 1)
                continue;
            if (CPU::QPC() + m_deferred_estimate > cycles_limit)
            {
                psShedulerTarget += psShedulerReaction * 3;
                break;
            }
            continue;
        }
#endif
        m_current_step_obj = item.Object;

#if defined(XR_PLATFORM_ANDROID)
        const char* android_class = g_frame_profile ? typeid(*item.Object).name() : nullptr;
        const u64 android_update_start = android_class ? CPU::QPC() : 0;
#endif
#if defined(XR_PLATFORM_ANDROID)
        xr_mark_cur(1, typeid(*item.Object).name());
#endif
        item.Object->shedule_Update(
            clampr(Elapsed, u32(1), u32(_max(u32(schedulerData.t_max), u32(1000)))));
#if defined(XR_PLATFORM_ANDROID)
        if (android_class)
        {
            auto& cost = s_sheduled_class_cost[android_class];
            cost.ticks += CPU::QPC() - android_update_start;
            ++cost.calls;
        }
#endif
        if (!m_current_step_obj)
        {
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister (self unregistering) [%s][%x][%s]", item.scheduled_name.c_str(), item.Object,
                "false");
#endif
            continue;
        }

        m_current_step_obj = nullptr;

        // Fill item structure
        item.dwTimeForExecute = dwTime + dwUpdate;
        item.dwTimeOfLastExecute = dwTime;
        ItemsProcessed.emplace_back(std::move(item));

#if 0 //def DEBUG
        auto itemName = item.Object->shedule_Name().c_str();
        const u32 delta_ms = dwTime - item.dwTimeForExecute;
        const u32 execTime = eTimer.GetElapsed_ms();
        VERIFY3(item.Object->dbg_update_shedule == item.Object->dbg_startframe,
            "Broken sequence of calls to 'shedule_Update'", itemName);

        if (delta_ms > 3 * dwUpdate)
            Msg("! xrSheduler: failed to shedule object [%s] (%dms)", itemName, delta_ms);

        if (execTime > 15)
            Msg("* xrSheduler: too much time consumed by object [%s] (%dms)", itemName, execTime);
#endif

        if (i % 3 != 3 - 1)
            continue;

#if defined(XR_PLATFORM_ANDROID)
        if (Device.dwPrecacheFrame == 0 && CPU::QPC() + m_deferred_estimate > cycles_limit)
#else
        if (Device.dwPrecacheFrame == 0 && CPU::QPC() > cycles_limit)
#endif
        {
            // we have maxed out the load - increase heap
            psShedulerTarget += psShedulerReaction * 3;
            break;
        }
    }

    // Push "processed" back
    while (ItemsProcessed.size())
    {
        Push(ItemsProcessed.back());
        ItemsProcessed.pop_back();
    }

    // always try to decrease target
    psShedulerTarget -= psShedulerReaction;
}

#if defined(XR_PLATFORM_ANDROID)
extern ENGINE_API int g_frame_profile;
namespace
{
// Замер части кадра для frame_profile: время блока прибавляется к счётчику.
struct AndroidPhaseTimer
{
    u64& accumulated;
    u64 start = CPU::QPC();
    ~AndroidPhaseTimer() { accumulated += CPU::QPC() - start; }
};
double android_ticks_to_ms(u64 ticks, u32 frames)
{
    return double(ticks) * 1000.0 / double(CPU::qpc_freq) / double(frames ? frames : 1);
}
} // namespace
#define ANDROID_PHASE(counter) AndroidPhaseTimer android_phase_timer{ counter }
#else
#define ANDROID_PHASE(counter)
#endif

#if defined(XR_PLATFORM_ANDROID)
namespace
{
struct AndroidShedulerReport
{
    u64 start = CPU::QPC();
    ~AndroidShedulerReport()
    {
        static u64 accumulated = 0;
        static u32 frames = 0;
        accumulated += CPU::QPC() - start;
        if (g_frame_profile && ++frames >= 60)
        {
            Msg("* Android: планировщик объектов %.2f мс за кадр (бюджет %.1f мс)",
                android_ticks_to_ms(accumulated, frames), psShedulerCurrent);
            Msg("* Android: поток ИИ %.2f мс за кадр, обновлений %.1f на кадр (ai_mt %d)",
                android_ticks_to_ms(s_deferred_ticks.exchange(0), frames),
                double(s_deferred_calls.exchange(0)) / double(frames), g_sheduler_mt);
            Msg("* Android: бюджет ИИ -- рендер %.2f мс, A-Life %.2f мс, одно обновление %.2f мс, ai_cap %d",
                android_ticks_to_ms(g_render_ticks_avg, 1), android_ticks_to_ms(g_alife_ticks_avg, 1),
                android_ticks_to_ms(s_deferred_avg.load(), 1), g_sheduler_cap);
            android_sheduler_classes_report(frames);
            android_profile_report(frames);
            accumulated = 0;
            frames = 0;
        }
    }
};
} // namespace
#endif

void CSheduler::Update()
{
#if defined(XR_PLATFORM_ANDROID)
    AndroidShedulerReport android_sheduler_report;
#endif
    ZoneScoped;

    // Initialize
    stats.Update.Begin();
    cycles_start = CPU::QPC();
    cycles_limit = CPU::qpc_freq * u64(iCeil(psShedulerCurrent)) / 1000ul + cycles_start;
#if defined(XR_PLATFORM_ANDROID)
    m_deferred_estimate = 0;
#endif
    internal_Registration();
    isSheduleInProgress = true;

#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: PROCESS STEP %d", Device.dwFrame);
#endif
    // Realtime priority
    m_processing_now = true;
    const u32 dwTime = Device.dwTimeGlobal;
    for (auto& item : ItemsRT)
    {
        R_ASSERT(item.Object);
#ifdef DEBUG_SCHEDULER
        Msg("SCHEDULER: process step [%s][%x][true]", item.Object->shedule_Name().c_str(), item.Object);
#endif
        if (!item.Object->shedule_Needed())
        {
#ifdef DEBUG_SCHEDULER
            Msg("SCHEDULER: process unregister [%s][%x][%s]", item.Object->shedule_Name().c_str(), item.Object, "false");
#endif
            item.dwTimeOfLastExecute = dwTime;
            continue;
        }

        const u32 Elapsed = dwTime - item.dwTimeOfLastExecute;
#ifdef DEBUG
        VERIFY(item.Object->GetSchedulerData().dbg_startframe != Device.dwFrame);
        item.Object->GetSchedulerData().dbg_startframe = Device.dwFrame;
#endif
#if defined(XR_PLATFORM_ANDROID)
        xr_mark_cur(1, typeid(*item.Object).name());
#endif
        item.Object->shedule_Update(Elapsed);
        item.dwTimeOfLastExecute = dwTime;
    }

    // Normal (sheduled)
    ProcessStep();
    m_processing_now = false;
#ifdef DEBUG_SCHEDULER
    Msg("SCHEDULER: PROCESS STEP FINISHED %d", Device.dwFrame);
#endif
    clamp(psShedulerTarget, 3.f, 66.f);
    psShedulerCurrent = 0.9f * psShedulerCurrent + 0.1f * psShedulerTarget;
    stats.Load = psShedulerCurrent;

    // Finalize
    isSheduleInProgress = false;
    internal_Registration();
    stats.Update.End();
}

#if defined(XR_PLATFORM_ANDROID)
void CSheduler::ProcessDeferred()
{
    ZoneScoped;
    // Список не меняется снаружи, пока идёт этот проход (главный поток рисует);
    // обнулить запись может Unregister -- в том числе из обновления соседа.
    for (size_t i = 0;; ++i)
    {
        ISheduled* object;
        u32 dt;
        {
            ScopeLock deferred_lock(&m_lock);
            if (i >= m_deferred.size())
                break;
            object = m_deferred[i].Object;
            dt = m_deferred[i].dt;
        }
        if (!object)
            continue;
        const u64 started = CPU::QPC();
#if defined(XR_PLATFORM_ANDROID)
        xr_mark_cur(1, typeid(*object).name());
#endif
        object->shedule_Update(dt); // объект может удалить себя -- после вызова его не трогаем
        const u64 spent = CPU::QPC() - started;
        s_deferred_ticks.fetch_add(spent, std::memory_order_relaxed);
        s_deferred_calls.fetch_add(1, std::memory_order_relaxed);
        const u64 avg = s_deferred_avg.load(std::memory_order_relaxed);
        s_deferred_avg.store(avg ? (avg * 7 + spent) / 8 : spent, std::memory_order_relaxed);
    }
    ScopeLock deferred_lock(&m_lock);
    m_deferred.clear();
}
#endif
