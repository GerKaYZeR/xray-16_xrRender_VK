#pragma once

#include "xrCore/xrstring.h"
#include "xrCore/FTimer.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrCore/Threading/Lock.hpp"
#endif

class ISheduled;

class ENGINE_API CSheduler
{
private:
    struct Item
    {
        u32 dwTimeForExecute;
        u32 dwTimeOfLastExecute;
        shared_str scheduled_name;
        ISheduled* Object;
        u32 dwPadding; // for align-issues

        ICF bool operator<(const Item& I) const { return dwTimeForExecute > I.dwTimeForExecute; }
    };
    struct ItemReg
    {
        BOOL OP;
        BOOL RT;
        ISheduled* Object;
    };

    struct SchedulerStatistics
    {
        float Load;
        CStatTimer Update;

        SchedulerStatistics() { FrameStart(); }
        void FrameStart()
        {
            Load = 0.0f;
            Update.FrameStart();
        }

        void FrameEnd() { Update.FrameEnd(); }
    };

private:
    xr_vector<Item> ItemsRT;
    xr_vector<Item> Items;
    xr_vector<Item> ItemsProcessed;
    xr_vector<ItemReg> Registration;
    ISheduled* m_current_step_obj;
    bool m_processing_now;
    SchedulerStatistics stats;

    IC void Push(Item& I);
    IC void Pop();
    IC Item& Top() { return Items.front(); }
    void internal_Register(ISheduled* A, bool RT = false);
    bool internal_Unregister(ISheduled* A, bool RT, bool warn_on_not_found = true);
    void internal_Registration();

public:
    u64 cycles_start;
    u64 cycles_limit;

public:
    void ProcessStep();
    void Process();
    void Update();

#ifndef MASTER_GOLD
    bool Registered(ISheduled* object) const;
#endif
    void Register(ISheduled* A, bool RT = false);
    void Unregister(ISheduled* A);
    void EnsureOrder(ISheduled* Before, ISheduled* After);

#if defined(XR_PLATFORM_ANDROID)
    // Поток ИИ: shedule_Update объектов, отложенных проходом планировщика
    // (shedule_Parallel), -- в параллельной фазе кадра, пока главный поток
    // рисует. Вызывает CRenderDevice::ProcessFrame.
    void ProcessDeferred();

private:
    struct Deferred
    {
        ISheduled* Object;
        u32 dt;
    };
    xr_vector<Deferred> m_deferred;
    // Registration и m_deferred трогает и поток ИИ: объект может встать на
    // учёт или сняться с него внутри своего shedule_Update.
    Lock m_lock;
    // Оценка времени отложенных обновлений за текущий проход -- в тиках:
    // бюджет планировщика считает их так, будто они выполнены здесь.
    u64 m_deferred_estimate = 0;
public:
#endif

    void Initialize();
    void Destroy();
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);
    const CStatTimer& GetUpdateTime()
    {
        stats.FrameEnd();
        return stats.Update;
    }
};
