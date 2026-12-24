#pragma once

namespace xray::render::RENDER_NAMESPACE
{
class smapvis : public R_feedback
{
public:
    enum
    {
        state_counting = 0,
        state_working = 1,
        state_usingTC = 3,
    } state;
    xr_vector<dxRender_Visual*> invisible;

    u32 frame_sleep;
    u32 test_count;
    u32 test_current;
    dxRender_Visual* testQ_V;
    u32 testQ_id;
    u32 testQ_frame;
    bool testQ_pending{ false }; // запрос видимости поставлен и ответ ещё не забран (иначе имя запроса терялось навсегда)
    int id{-1};

public:
    smapvis();
    ~smapvis();

    void invalidate();
    void drop_pending(bool force); // вернуть в оборот запрос, чей ответ уже никто не заберёт
    void begin(); // should be called before 'marker++' and before graph-build
    void end();
    // end() по частям: счётчики и состояние -- сразу (true -- нужен запрос видимости), сам запрос -- позже, в
    // любом контексте, настроенном на тот же источник (r2_R_lights.cpp: тени источников на рабочих потоках).
    bool end_deferred();
    void issue_query(R_dsgraph_structure& dsgraph);
    void mark();
    void flushoccq(); // should be called when no rendering of light is supposed

    void resetoccq();

    IC bool sleep() { return Device.dwFrame > frame_sleep; }
    virtual void rfeedback_static(dxRender_Visual* V) override;
};
} // namespace xray::render::RENDER_NAMESPACE
