#include "stdafx.h"
#include "Layers/xrRender/light.h"
#include "Layers/xrRender/FBasicVisual.h"

namespace xray::render::RENDER_NAMESPACE
{
smapvis::smapvis()
{
    invalidate();
    frame_sleep = 0;
}
smapvis::~smapvis()
{
    flushoccq();
    invalidate();
}
// Утечка запросов видимости (S26, ЗП, 6.11: «Vulkan: handle table is full» на 11-й минуте игры -- ~1 млн имён запросов).
// issue_query ставит запрос, а ответ забирает flushoccq -- только если источник отрисован именно в следующем кадре.
// Иначе (источник ушёл из кадра, сброс состояния, begin() обнуляет testQ_id) запрос оставался занятым навсегда, а пул
// заводил новые. Теперь устаревший запрос (ответ был нужен в прошлом кадре или раньше) возвращается в оборот.
void smapvis::drop_pending(bool force)
{
    if (!testQ_pending)
        return;
    if (!force && Device.dwFrame <= testQ_frame)
        return; // ответ ещё ждут в следующем кадре
    RImplementation.occq_get(testQ_id);
    testQ_pending = false;
}
void smapvis::invalidate()
{
    drop_pending(true);
    state = state_counting;
    testQ_V = 0;
    frame_sleep = Device.dwFrame + ps_r__LightSleepFrames;
    invisible.clear();
}
void smapvis::begin()
{
    auto& dsgraph = RImplementation.get_context(id);
    drop_pending(false);
    dsgraph.clear_Counters();
    switch (state)
    {
    case state_counting:
        // do nothing -> we just prepare for testing process
        break;
    case state_working:
#if defined(USE_VK)
        if (testQ_pending) // ответ ещё в пути (приходит через два кадра): следующий предмет проверим после него
        {
            mark();
            break;
        }
#endif
        // mark already known to be invisible visuals, set breakpoint
        testQ_V = 0;
        // Запрос, ответ на который ещё ждут, не теряем (обнуление имени = утечка имён Vulkan, 8.11)
        if (!testQ_pending)
            testQ_id = 0;
        mark();
        dsgraph.set_Feedback(this, test_current);
        break;
    case state_usingTC:
        // just mark
        mark();
        break;
    }
}
void smapvis::end()
{
    if (end_deferred())
        issue_query(RImplementation.get_context(id));
}

bool smapvis::end_deferred()
{
    auto& dsgraph = RImplementation.get_context(id);

    // Gather stats
    u32 ts, td;
    dsgraph.get_Counters(ts, td);
    RImplementation.Stats.ic_total += ts;
    dsgraph.set_Feedback(0, 0);

    switch (state)
    {
    case state_counting:
        // switch to 'working'
        if (sleep())
        {
            test_count = ts;
            test_current = 0;
            state = state_working;
        }
        break;
    case state_working:
        // feedback should be called at this time -> clear feedback
        // issue query
#if defined(USE_VK)
        return testQ_V != nullptr && !testQ_pending;
#else
        return testQ_V != nullptr;
#endif
    case state_usingTC:
        // nothing to do
        break;
    }
    return false;
}

void smapvis::issue_query(R_dsgraph_structure& dsgraph)
{
    drop_pending(true); // прошлый запрос не забран -- вернуть, иначе occq_begin перезапишет имя и оно утечёт
    RImplementation.occq_begin(testQ_id);
    testQ_pending = testQ_id != 0xFFFFFFFFu;
    dsgraph.marker += 1;
    dsgraph.insert_static(testQ_V);
    dsgraph.render_graph(0);
    RImplementation.occq_end(testQ_id);
#if defined(USE_VK)
    testQ_frame = Device.dwFrame + 2; // раньше ответа нет: видеочип отстаёт на кадр, места запросов чередуются через кадр
#else
    testQ_frame = Device.dwFrame + 1; // get result on next frame
#endif
}

void smapvis::flushoccq()
{
    // the tough part
    if (testQ_frame != Device.dwFrame)
        return;
    if ((state != state_working) || (!testQ_V))
        return;
    const auto fragments = RImplementation.occq_get(testQ_id);
    testQ_pending = false;
    if (0 == fragments)
    {
        // this is invisible shadow-caster, register it
        // next time we will not get this caster, so 'test_current' remains the same
        invisible.push_back(testQ_V);
        test_count--;
    }
    else
    {
        // this is visible shadow-caster, advance testing
        test_current++;
    }

    testQ_V = 0;

    if (test_current == test_count)
    {
        // we are at the end of list
        if (state == state_working)
            state = state_usingTC;
    }
}
void smapvis::resetoccq()
{
    if (testQ_frame > Device.dwFrame)
        testQ_frame = Device.dwFrame;
    flushoccq();
}

void smapvis::mark()
{
    auto& dsgraph = RImplementation.get_context(id);
    RImplementation.Stats.ic_culled += invisible.size();
    u32 marker = dsgraph.marker + 1; // we are called befor marker increment
    for (u32 it = 0; it < invisible.size(); it++)
        invisible[it]->vis.marker[id] = marker; // this effectively disables processing
}

void smapvis::rfeedback_static(dxRender_Visual* V)
{
    testQ_V = V;
    auto& dsgraph = RImplementation.get_context(id);
    dsgraph.set_Feedback(0, 0);
}
} // namespace xray::render::RENDER_NAMESPACE
