////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_schedule_registry.h
//	Created 	: 15.01.2003
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife schedule registry
////////////////////////////////////////////////////////////////////////////

#pragma once

#include "safe_map_iterator.h"
#include "xrServer_Objects_ALife.h"
#include "ai_debug.h"
#include "xrEngine/profiler.h"

class CALifeScheduleRegistry
    : public CSafeMapIterator<ALife::_OBJECT_ID, CSE_ALifeSchedulable, std::less<ALife::_OBJECT_ID>, false>
{
private:
    struct CUpdatePredicate
    {
        u32 m_count;
        mutable u32 m_current;

#if defined(XR_PLATFORM_ANDROID)
        // Плановое обновление A-Life идёт на потоке параллельной последовательности кадра, вместе с рендером главного
        // потока. Один вызов бывал 7-37 мс и затягивал конец кадра (ожидание «задачи» 11-18 мс, рывки). Предел --
        // доля длины рендера (2-8 мс); объекты, не дошедшие в этот раз, обновляются в следующий (счётчик цикла).
        u64 m_deadline;
        IC CUpdatePredicate(const u32& count)
        {
            extern ENGINE_API u64 g_render_ticks_avg;
            m_count = count;
            m_current = 0;
            const double render_ms = g_render_ticks_avg ? double(g_render_ticks_avg) * 1000.0 / double(CPU::qpc_freq) : 8.0;
            const double budget_ms = render_ms * 0.7 < 2.0 ? 2.0 : (render_ms * 0.7 > 8.0 ? 8.0 : render_ms * 0.7);
            m_deadline = CPU::QPC() + u64(budget_ms * double(CPU::qpc_freq) / 1000.0);
        }
#else
        IC CUpdatePredicate(const u32& count)
        {
            m_count = count;
            m_current = 0;
        }
#endif

        IC bool operator()(_iterator& i, u64 cycle_count, bool) const
        {
            if ((*i).second->m_schedule_counter == cycle_count)
                return (false);

            if (m_current >= m_count)
                return (false);
#if defined(XR_PLATFORM_ANDROID)
            if (m_current > 0 && CPU::QPC() > m_deadline)
                return (false);
#endif

            ++m_current;
            (*i).second->m_schedule_counter = cycle_count;

            return (true);
        }

        IC void operator()(_iterator& i, u64 cycle_count) const
        {
            START_PROFILE("ALife/scheduled/update")
            (*i).second->update();
            STOP_PROFILE
        }
    };

protected:
    typedef CSafeMapIterator<ALife::_OBJECT_ID, CSE_ALifeSchedulable, std::less<ALife::_OBJECT_ID>, false> inherited;

protected:
    u32 m_objects_per_update;

public:
    IC CALifeScheduleRegistry();
    virtual ~CALifeScheduleRegistry();
    void add(CSE_ALifeDynamicObject* object);
    void remove(CSE_ALifeDynamicObject* object, bool no_assert = false);
    IC void update();
    IC CSE_ALifeSchedulable* object(const ALife::_OBJECT_ID& id, bool no_assert = false) const;
    IC const u32& objects_per_update() const;
    IC void objects_per_update(const u32& objects_per_update);
};

#include "alife_schedule_registry_inline.h"
