#pragma once

// Where the frame actually goes, phase by phase.
//
// Every guess -- fewer passes, cheaper settings, no sun shadows, tile
// invalidation -- changed nothing, and the frame time barely moved between
// 2560x1600 and 854x534, which rules out fill rate and pass count both. So
// stop guessing and measure: each phase is bracketed by glFinish, so its cost
// lands on the phase that caused it rather than on whoever calls the driver
// next. That serialisation makes the total larger than a real frame -- the
// point is the distribution, not the sum.
//
// Off by default and free then. Turn it on with "r2_phase_profile 1" in
// android.ltx.
#if defined(USE_OGL) && !defined(USE_VK) && defined(XR_PLATFORM_ANDROID)

class phase_timer
{
    pcstr name;
    CTimer timer;
    u32 calls0{};
    u32 binds0{};

public:
    explicit phase_timer(pcstr n) : name(n)
    {
        if (!ps_r2_phase_profile)
            return;
        // Не только время, но и из чего фаза состоит: сколько вызовов
        // отрисовки и сколько раз пришлось сменить кадровый буфер. Смена
        // буфера на плиточном ускорителе -- это граница прохода, и семь
        // вызовов на проход означают, что платим за проходы, а не за работу.
        calls0 = RCache.stat.render.calls;
        binds0 = RCache.stat.gl_fbo_binds;
        // Режим 1 -- со сбросом конвейера: стоимость ложится на свою фазу, но
        // в сумме кадр раздувается. Режим 2 -- без сброса: видно только время
        // процессора на подачу команд, а его-то и не хватало, чтобы понять,
        // упирается кадр в видеочип или в подготовку вызовов.
        if (ps_r2_phase_profile == 1)
            glFinish();
        timer.Start();
    }

    ~phase_timer()
    {
        if (!ps_r2_phase_profile)
            return;
        if (ps_r2_phase_profile == 1)
            glFinish();
        const float ms = timer.GetElapsed_sec() * 1000.f;
        static u32 last_frame = 0;
        if (Device.dwFrame != last_frame)
        {
            last_frame = Device.dwFrame;
            Msg("* --- кадр %u ---", Device.dwFrame);
        }
        Msg("*   %-26s %6.1f мс | вызовов %4u | проходов %3u", name, ms,
            RCache.stat.render.calls - calls0,
            RCache.stat.gl_fbo_binds - binds0);
    }
};

#define PHASE_COST(n) phase_timer xr_phase_cost_timer(n)

#elif defined(USE_VK) && defined(XR_PLATFORM_ANDROID)

// У Vulkan-рендера измеряется только процессор.
//
// The GL timer can bracket a phase with glFinish and charge it for the work the
// chip did. Here commands are not submitted until the frame ends, so there is
// nothing to wait for mid-frame: a device wait would measure the previous
// frame. And it is the processor that the frame is bound by anyway, so time
// spent building the phase is exactly the number worth having.
class phase_timer
{
    pcstr name;
    CTimer timer;
    u32 calls0{};
    u32 draws0{};
    u32 passes0{};
    u64 tx0{}, ds0{}, pl0{}, st0{};
    u32 pipes0{};

public:
    // Режим 3: фазы копятся за кадр и печатаются, только если кадр вышел в
    // полтора раза дольше обычного -- разбор рывков без потока строк.
    struct frame_log
    {
        u32 frame{ u32(-1) };
        float total{};
        float usual{};
        u32 count{};
        pcstr names[24]{};
        float ms[24]{};
    };
    static frame_log& log()
    {
        static frame_log l;
        return l;
    }
    static void frame_check()
    {
        frame_log& l = log();
        if (l.frame == Device.dwFrame)
            return;
        const float whole = ::g_level_render_ms;
        if (l.count && (whole > 15.f || l.total > 15.f))
        {
            string512 line{};
            for (u32 i = 0; i < l.count; ++i)
            {
                if (l.ms[i] < 1.f)
                    continue;
                string64 part;
                xr_sprintf(part, "%s%s %.1f", line[0] ? ", " : "", l.names[i], l.ms[i]);
                xr_strcat(line, part);
            }
            Msg("* Рендер: рывок %.1f мс, фазы %.1f (обычно %.1f), вне фаз %.1f -- %s", whole, l.total, l.usual,
                whole - l.total, line);
        }
        if (l.count)
            l.usual = l.usual > 0.f ? l.usual * 0.95f + l.total * 0.05f : l.total;
        l.frame = Device.dwFrame;
        l.total = 0.f;
        l.count = 0;
    }

    explicit phase_timer(pcstr n) : name(n)
    {
        if (!ps_r2_phase_profile)
            return;
        if (ps_r2_phase_profile == 3)
        {
            frame_check();
            u32 sk = 0;
            vk_backend_stats(draws0, passes0, pipes0, sk);
            vk_backend_draw_breakdown(tx0, ds0, pl0, st0);
            timer.Start();
            return;
        }
        u32 pipelines = 0, skipped = 0;
        vk_backend_stats(draws0, passes0, pipelines, skipped);
        calls0 = RCache.stat.render.calls;
        timer.Start();
    }

    ~phase_timer()
    {
        if (!ps_r2_phase_profile)
            return;
        const float ms = timer.GetElapsed_sec() * 1000.f;
        if (ps_r2_phase_profile == 3)
        {
            if (ms > 20.f)
            {
                u32 d = 0, ps = 0, pi = 0, sk = 0;
                u64 tx = 0, dsc = 0, pl = 0, st = 0;
                vk_backend_stats(d, ps, pi, sk);
                vk_backend_draw_breakdown(tx, dsc, pl, st);
                const double k = 1000.0 / double(CPU::qpc_freq);
                Msg("* Фаза «%s» %.1f мс: текстуры %.1f, дескрипторы %.1f, конвейеры %.1f (создано %u), состояния %.1f; отрисовок %u, проходов %u",
                    name, ms, double(tx - tx0) * k, double(dsc - ds0) * k, double(pl - pl0) * k, pi - pipes0, double(st - st0) * k,
                    d - draws0, ps - passes0);
            }
            frame_log& l = log();
            if (l.count < std::size(l.names))
            {
                l.names[l.count] = name;
                l.ms[l.count] = ms;
                ++l.count;
            }
            if (name[0] != ' ') // вложенные фазы (с отступом) в сумму не идут
                l.total += ms;
            return;
        }
        u32 draws = 0, passes = 0, pipelines = 0, skipped = 0;
        vk_backend_stats(draws, passes, pipelines, skipped);

        static u32 last_frame = 0;
        if (Device.dwFrame != last_frame)
        {
            last_frame = Device.dwFrame;
            Msg("* --- кадр %u ---", Device.dwFrame);
        }
        Msg("*   %-26s %6.1f мс | вызовов %4u | отрисовок %4u | проходов %3u", name, ms,
            RCache.stat.render.calls - calls0, draws - draws0, passes - passes0);
    }
};

#define PHASE_COST(n) phase_timer xr_phase_cost_timer(n)
#else
#define PHASE_COST(n) do {} while (0)
#endif
