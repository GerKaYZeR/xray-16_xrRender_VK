#include "stdafx.h"
#if defined(XR_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif
#if defined(XR_PLATFORM_ANDROID)
#if defined(XR_PLATFORM_ANDROID) || defined(XR_PLATFORM_LINUX)
#include <sys/resource.h>
#endif
#include <condition_variable>
#include <functional>
#include <mutex>
#include <SDL_events.h>
#endif
#if defined(XR_PLATFORM_ANDROID)
#include "AndroidOverride.h"
#include "PerfReport.h"
#endif
#if defined(XR_PLATFORM_ANDROID)
#include <cxxabi.h>
#include <typeinfo>
#endif

#include "Render.h"

#include "xrCore/FS_impl.h"
#include "xrCore/Threading/TaskManager.hpp"

#include "XR_IOConsole.h"
#include "xr_input.h"
#include <chrono>
#include <thread>
#include <atomic>

#include "IGame_Level.h"
#include "IGame_Persistent.h"

#include "xrScriptEngine/script_space.hpp"

#include <SDL.h>

ENGINE_API CRenderDevice Device;
ENGINE_API CLoadScreenRenderer load_screen_renderer;

ENGINE_API bool g_bRendering = false;

ENGINE_API bool g_bBenchmark = false;
string512 g_sBenchmarkName;

int ps_fps_limit = 501;
#if !defined(XR_PLATFORM_ANDROID)
ENGINE_API int g_fullscreen_video = 0;
ENGINE_API int g_android_idle_cap = 0; // на ПК не ограничивать FPS меню/паузы по умолчанию (idle_cap 1 включит)
ENGINE_API int g_dbg_hide_npc = 0;     // на Android определяется в xr_input_touch.cpp:52
#endif
#if defined(XR_PLATFORM_ANDROID)
ENGINE_API int g_frame_profile = 0;
ENGINE_API int g_perf_log = 0;
ENGINE_API int g_fullscreen_video = 0;
ENGINE_API int ps_fps_cap = 0;
ENGINE_API int ps_fps_cap_value = 60;
ENGINE_API int g_android_idle_cap = 1; // Android: меню/пауза не быстрее частоты экрана (команда idle_cap)
#if defined(XR_PLATFORM_ANDROID)
static u64 s_cap_sleep_ns = 0;

#if defined(XR_PLATFORM_ANDROID)
extern XRCORE_API void xr_apply_thread_affinity();

// Параллельная последовательность кадра (A-Life, отложенные обновления ИИ, seqFrameMT) идёт на своём потоке, а не
// задачей в очереди главного потока. Прежде задачу клали в очередь главного потока и будили одного рабочего; пока
// тот просыпался на малом ядре, главный поток доходил до ожидания обхода сцены (Render) и сам брал её с головы
// очереди -- выполнял A-Life на 10-37 мс до обхода: рывки кадра 17-25 мс, по два-три в секунду (разбор 9.11,
// «ожидание обхода сцены»). Теперь главный поток её не берёт, только ждёт конец кадра.
class SeqParallelThread
{
    std::mutex m_lock;
    std::condition_variable m_cv;
    std::function<void()> m_job;
    bool m_has_job{ false };
    std::atomic_bool m_done{ true };
    bool m_started{ false };

    void loop()
    {
        TaskScheduler->RegisterThisThreadAsAuxWorker();
        xr_apply_thread_affinity();
        s32 applied = g_task_pin_big_seen();
        for (;;)
        {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> guard(m_lock);
                m_cv.wait(guard, [this] { return m_has_job; });
                job = std::move(m_job);
                m_has_job = false;
            }
            const s32 want = g_task_pin_big_seen();
            if (want != applied)
            {
                xr_apply_thread_affinity();
                applied = want;
            }
            job();
            m_done.store(true, std::memory_order_release);
        }
    }

    static s32 g_task_pin_big_seen()
    {
        extern XRCORE_API int g_task_pin_big;
        return g_task_pin_big;
    }

public:
    void start(std::function<void()> job)
    {
        if (!m_started)
        {
            m_started = true;
            Threading::SpawnThread("Frame Parallel", [this] { loop(); });
        }
        m_done.store(false, std::memory_order_release);
        {
            std::lock_guard<std::mutex> guard(m_lock);
            m_job = std::move(job);
            m_has_job = true;
        }
        m_cv.notify_one();
    }

    void wait()
    {
        // Пока ждём -- помогаем другим задачам (но саму последовательность они не берут: её нет в очередях).
        while (!m_done.load(std::memory_order_acquire))
        {
            if (!TaskScheduler->ExecuteOneTask())
                std::this_thread::yield();
            if (xrDebug::ProcessingFailure())
                SDL_PumpEvents(); // как в TaskManager::Wait: иначе возможна взаимная блокировка
        }
    }
};
static SeqParallelThread s_seq_parallel;
#endif
 // сон ограничителя FPS за прошлый кадр (для подсказок ADPF)
#endif
ENGINE_API int ps_vid_render_scale = 100;
// «Разрешение рендеринга» (vid_render_scale) для создания целей рендера; меняется по «Применить» (vid_restart).
// Прежде при смене пропадали мир и текст меню: небо/облака и меню рисовались в цели сцены с экранной глубиной
// или в цель размера сцены (22.10, исправлено в dxEnvironmentRender и RenderMenu).
ENGINE_API int android_render_scale()
{
    return std::clamp(ps_vid_render_scale, 1, 100);
}

#endif
int ps_fps_limit_in_menu = 60;

bool g_bLoaded = false;
ref_light precache_light = 0;

using namespace xray;

bool CRenderDevice::RenderBegin()
{
    if (GEnv.isDedicatedServer)
        return true;

    ZoneScoped;

    switch (GEnv.Render->GetDeviceState())
    {
    case DeviceState::Normal: break;
    case DeviceState::Lost:
        // If the device was lost, do not render until we get it back
        Sleep(33);
        return false;

    case DeviceState::NeedReset:
        // Check if the device is ready to be reset
        Reset();
        return false;

    default: R_ASSERT(0);
    }
    GEnv.Render->Begin();
    g_bRendering = true;

    return true;
}

void CRenderDevice::Clear() { GEnv.Render->Clear(); }

#if defined(XR_PLATFORM_ANDROID)
// Ускорения загрузки (30.12): debug.xray.fast_load 0 -- прежнее поведение, для сравнения на одной сборке.
ENGINE_API bool android_fast_load()
{
    static const bool on = []
    {
        char v[PROP_VALUE_MAX]{};
        return !(__system_property_get("debug.xray.fast_load", v) > 0 && atoi(v) == 0);
    }();
    return on;
}
#endif

void CRenderDevice::RenderEnd(void)
{
    if (GEnv.isDedicatedServer)
        return;

    ZoneScoped;
    if (dwPrecacheFrame)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Из чего складывается прогрев: сколько кадров, сколько они шли и какой был самым долгим.
        {
            static u64 started = 0, previous = 0, longest = 0;
            const u64 now = CPU::QPC();
            if (dwPrecacheFrame == dwPrecacheTotal || !started)
            {
                started = previous = now;
                longest = 0;
            }
            longest = std::max(longest, now - previous);
            previous = now;
            if (dwPrecacheFrame == 1)
            {
                Msg("* Загрузка: прогрев %u кадров после первого -- %u мс, самый долгий %u мс", dwPrecacheTotal - 1,
                    u32((now - started) * 1000 / CPU::qpc_freq), u32(longest * 1000 / CPU::qpc_freq));
                started = 0;
            }
        }
#endif
        GEnv.Sound->set_master_volume(0.f);
        dwPrecacheFrame--;
        if (!dwPrecacheFrame)
        {
            GEnv.Render->updateGamma();
            if (precache_light)
            {
                precache_light->set_active(false);
                precache_light.destroy();
            }
            GEnv.Sound->set_master_volume(1.f);
            GEnv.Render->ResourcesDestroyNecessaryTextures();
            Memory.mem_compact();
            Msg("* MEMORY USAGE: %d K", Memory.mem_usage() / 1024);
            Msg("* End of synchronization A[%d] R[%d]", b_is_Active, b_is_Ready);
            FIND_CHUNK_COUNTER_FLUSH();
            if (g_pGamePersistent->GameType() == 1 && !psDeviceFlags.test(rsAlwaysActive)) // haCk
            {
                const Uint32 flags = SDL_GetWindowFlags(m_sdlWnd);
                if ((flags & SDL_WINDOW_INPUT_FOCUS) == 0)
                    Pause(true, true, true, "application start");
            }
        }
    }
    // end scene
    g_bRendering = false;
    GEnv.Render->End();

    vCameraPositionSaved = vCameraPosition;
    vCameraDirectionSaved = vCameraDirection;
    vCameraTopSaved = vCameraTop;
    vCameraRightSaved = vCameraRight;

    mFullTransformSaved = mFullTransform;
    mViewSaved = mView;
    mProjectSaved = mProject;
}

void CRenderDevice::PreCache(u32 amount, bool wait_user_input)
{
    if (GEnv.isDedicatedServer)
        amount = 0;
    else if (GEnv.Render->GetForceGPU_REF())
        amount = 0;

    dwPrecacheFrame = dwPrecacheTotal = amount;
    if (amount && !precache_light && g_pGameLevel && g_loading_events.empty())
    {
        precache_light = GEnv.Render->light_create();
        precache_light->set_shadow(false);
        precache_light->set_position(vCameraPosition);
        precache_light->set_color(255, 255, 255);
        precache_light->set_range(5.0f);
        precache_light->set_active(true);
    }
    if (amount && !load_screen_renderer.IsActive())
    {
        load_screen_renderer.Start(wait_user_input);
    }
}

void CRenderDevice::CalcFrameStats()
{
    stats.RenderTotal.FrameEnd();
    do
    {
        // calc FPS & TPS
        //
        // Время кадра -- по своим часам, а не по fTimeDeltaReal: тот идёт от
        // Timer (CTimer_paused), который на паузе стоит. Полноэкранный ролик
        // ставит игру на паузу, и счётчик показывал 2-3 к/с при настоящих 120.
        static CTimer fpsClock;
        const float frameTime = fpsClock.GetElapsed_sec();
        fpsClock.Start();
        if (frameTime <= EPS_S)
            break;
        const float fps = 1.f / frameTime;
        // if (Engine.External.tune_enabled) vtune.update (fps);
        constexpr float fOne = 0.3f;
        constexpr float fInv = 1.0f - fOne;
        stats.fFPS = fInv * stats.fFPS + fOne * fps;
        if (stats.RenderTotal.result > EPS_S)
        {
            const u32 renderedPolys = GEnv.Render->GetCacheStatPolys();
            stats.fTPS = fInv * stats.fTPS + fOne * float(renderedPolys) / (stats.RenderTotal.result * 1000.f);
            stats.fRFPS = fInv * stats.fRFPS + fOne * 1000.f / stats.RenderTotal.result;
        }
    } while (false);
    stats.RenderTotal.FrameStart();
}

int g_svDedicateServerUpdateReate = 100;

ENGINE_API xr_list<LOADING_EVENT> g_loading_events;

bool CRenderDevice::BeforeFrame()
{
    ZoneScoped;

    if (!b_is_Ready)
    {
        Sleep(100);
        return false;
    }

    if (psDeviceFlags.test(rsStatistic))
        g_bEnableStatGather = true; // XXX: why not use either rsStatistic or g_bEnableStatGather?
    else
        g_bEnableStatGather = false;

    if (!g_loading_events.empty())
    {
        if (g_loading_events.front()())
            g_loading_events.pop_front();
        g_pGamePersistent->LoadDraw();
        return false;
    }

    return true;
}

void CRenderDevice::OnCameraUpdated()
{
    static u32 frame{ u32(-1) };
    if (frame == dwFrame)
        return;

    ZoneScoped;

    // Precache
    if (dwPrecacheFrame)
    {
        const float factor = float(dwPrecacheFrame) / float(dwPrecacheTotal);
        const float angle = PI_MUL_2 * factor;
        vCameraDirection.set(_sin(angle), 0, _cos(angle));
        vCameraDirection.normalize();
        vCameraTop.set(0, 1, 0);
        vCameraRight.crossproduct(vCameraTop, vCameraDirection);
        mView.build_camera_dir(vCameraPosition, vCameraDirection, vCameraTop);
    }

    // Matrices
    mInvView.invert(mView);
    mFullTransform.mul(mProject, mView);
    mInvFullTransform.invert_44(mFullTransform);
    GEnv.Render->OnCameraUpdated();
    GEnv.Render->SetCacheXform(mView, mProject);

    frame = dwFrame;
}

static void UpdateViewports()
{
    // Update and Render additional Platform Windows
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
    {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
}

#if defined(XR_PLATFORM_ANDROID)
// Сколько кадров реально ушло на показ (после RenderEnd). Сторож чёрного экрана (x_ray.cpp) сверяет его с тем,
// что активность на экране по данным Java.
static std::atomic<u32> g_android_rendered{0};
ENGINE_API u32 android_rendered_frames() { return g_android_rendered.load(std::memory_order_relaxed); }
#endif

void CRenderDevice::DoRender()
{
    if (GEnv.isDedicatedServer)
        return;

    ZoneScoped;

    CStatTimer renderTotalReal;
    renderTotalReal.FrameStart();
    renderTotalReal.Begin();

#if defined(XR_PLATFORM_ANDROID)
    const u64 renderBeginTime = CPU::QPC();
#endif

    if (b_is_Active && RenderBegin())
    {
        {
            ZoneScopedN("Render process");
#if defined(XR_PLATFORM_ANDROID)
            xr_mark("кадр: рендер");
            // Разбор рывков (frame_profile): кто из рисующих подписчиков затянулся.
            if (g_frame_profile)
            {
                seqRender.ProcessTimed([](pureRender* object, u64 ticks)
                {
                    const double ms = double(ticks) * 1000.0 / double(CPU::qpc_freq);
                    if (ms > 25.0)
                    {
                        int status = 0;
                        char* name = abi::__cxa_demangle(typeid(*object).name(), nullptr, nullptr, &status);
                        Msg("* Кадр: рисует %s %.1f мс", status == 0 && name ? name : typeid(*object).name(), ms);
                        free(name);
                    }
                });
            }
            else
#endif
                seqRender.Process(); // all rendering is done here
        }

#if defined(XR_PLATFORM_ANDROID)
        const u64 t_scene = CPU::QPC();
#endif

        CalcFrameStats();
        Statistic->Show();

        ImGui::Render();
        m_imgui_render->Render(ImGui::GetDrawData());
        UpdateViewports();

#if defined(XR_PLATFORM_ANDROID)
        xr_mark("кадр: конец рендера");
#endif
        RenderEnd(); // Present goes here
#if defined(XR_PLATFORM_ANDROID)
        g_android_rendered.fetch_add(1, std::memory_order_relaxed);
#endif

#if defined(XR_PLATFORM_ANDROID)
        {
            static u64 accScene = 0, accPresent = 0;
            static u32 samples = 0;

            accScene += t_scene - renderBeginTime;
            accPresent += CPU::QPC() - t_scene;

            if (++samples >= 30)
            {
                const double ms = double(CPU::qpc_freq) / 1000.0 * double(samples);
                if (g_perf_log)
                    Msg("* Android:   сцена %.1f мс | вывод и прочее %.1f мс",
                        double(accScene) / ms, double(accPresent) / ms);
                accScene = accPresent = 0;
                samples = 0;
            }
        }
#endif
    }
    else
    {
        UpdateViewports();
    }
    renderTotalReal.End();
    renderTotalReal.FrameEnd();
    stats.RenderTotal.accum = renderTotalReal.accum;
}

// Сколько миллисекунд занять процессор впустую. Проба, не настройка.
//
// If the frame is waiting on the GPU, work added to the CPU disappears into
// that wait and the frame does not grow. If it grows by what was added, the
// CPU is the one holding the frame back. There is no other way to tell from
// the outside, and the answer decides whether moving the game logic off the
// critical path is worth the surgery.
ENGINE_API int g_cpu_spin_ms = 0;

void CRenderDevice::ProcessFrame()
{
    ZoneScoped;

    if (!BeforeFrame())
        return;

    const u64 frameStartTime = TimerGlobal.GetElapsed_ms();

#if defined(XR_PLATFORM_ANDROID)
    // Кадр пополам: игровая логика и рендер.
    //
    // The frame barely moves between 2560x1600 and 640x400 -- three quarters
    // of it does not depend on how many pixels are drawn -- and the primary
    // thread sits at two thirds of a core, so a large part of the frame is
    // plain CPU work. Which half it is decides where the work goes next, and
    // guessing at that has already cost a night.
    const u64 t_move_begin = CPU::QPC();
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Проба занятости процессора -- см. r2_cpu_spin.
    if (g_cpu_spin_ms > 0)
    {
        const u64 until = CPU::QPC() + u64(double(g_cpu_spin_ms) * double(CPU::qpc_freq) / 1000.0);
        volatile u64 sink = 0;
        while (CPU::QPC() < until)
            sink += 1;
        (void)sink;
    }
#endif

#if defined(XR_PLATFORM_ANDROID)
    android_run_console_queue();
#endif
    FrameMove();

#if defined(XR_PLATFORM_ANDROID)
    const u64 t_move_end = CPU::QPC();
#endif

    OnCameraUpdated();

    const auto seqParallelBody = [this]
    {
        ZoneScopedN("ProcessParallelSequence");
#if defined(XR_PLATFORM_ANDROID)
        // Поток ИИ: отложенные обновления сталкеров -- первыми: они кладут
        // в seqParallel свои задачи (зрение, предметы), и те выполнятся ниже.
        Engine.Sheduler.ProcessDeferred();
#endif
#if defined(XR_PLATFORM_ANDROID)
        // Разбор рывков (frame_profile): какая из параллельных задач кадра
        // затянулась. Имени у делегата нет -- печатается смещение функции в
        // библиотеке, по нему имя даёт addr2line.
        if (g_frame_profile)
        {
            for (u32 pit = 0; pit < seqParallel.size(); pit++)
            {
                const u64 started = CPU::QPC();
                seqParallel[pit]();
                const double spent = double(CPU::QPC() - started) * 1000.0 / double(CPU::qpc_freq);
                if (spent > 5.0)
                    android_log_slow_delegate("параллельная задача", seqParallel[pit], spent);
            }
            seqParallel.clear();
            const u64 started = CPU::QPC();
            seqFrameMT.Process();
            const double spent = double(CPU::QPC() - started) * 1000.0 / double(CPU::qpc_freq);
            if (spent > 5.0)
                Msg("* Кадр: seqFrameMT %.1f мс", spent);
            return;
        }
#endif
        for (u32 pit = 0; pit < seqParallel.size(); pit++)
            seqParallel[pit]();
        seqParallel.clear();
        seqFrameMT.Process();
    };
#if defined(XR_PLATFORM_ANDROID)
    s_seq_parallel.start(seqParallelBody);
#else
    const auto& processSeqParallel = TaskScheduler->AddTask(seqParallelBody);
#endif

#if defined(XR_PLATFORM_ANDROID)
    const u64 t_render_begin = CPU::QPC();
#endif

    DoRender();

#if defined(XR_PLATFORM_ANDROID)
    const u64 t_render_end = CPU::QPC();
#endif

#if defined(XR_PLATFORM_ANDROID)
    s_seq_parallel.wait();
#else
    TaskScheduler->Wait(processSeqParallel);
#endif

#if defined(XR_PLATFORM_ANDROID)
    {
        extern ENGINE_API u64 g_render_ticks_avg;
        const u64 spent = t_render_end - t_render_begin;
        g_render_ticks_avg = g_render_ticks_avg ? (g_render_ticks_avg * 15 + spent) / 16 : spent;
    }
    {
        // Подсказка ADPF: сколько поток кадра работал (без ожиданий видеочипа
        // и показа) и в какой период ему надо уложиться. Период -- сглаженная
        // длина кадра с запасом в десятую: кадр держит видеочип, и процессору
        // незачем спешить сильнее.
        static u64 lastEnd = 0;
        static double period = 0.0;
        const u64 now = CPU::QPC();
        const double qpcToNs = 1e9 / double(CPU::qpc_freq);
        if (lastEnd)
        {
            const double frameNs = double(now - lastEnd) * qpcToNs;
            period = period > 0.0 ? period * 0.95 + frameNs * 0.05 : frameNs;
            const double waitNs = double(g_frame_wait_ticks) * qpcToNs;
            // Сон ограничителя FPS -- не работа (24.10): прежде он считался работой, цель шла от периода ограничения,
            // и система то разгоняла ядра без толку, то, наоборот, не успевала. Теперь с ограничением цель --
            // три четверти его периода: работа кадра должна укладываться с запасом, и предел держится ровно.
            const double workNs = std::max(frameNs - waitNs - double(s_cap_sleep_ns), 0.0);
            double target = std::clamp(period * 0.9, 8.3e6, 33.3e6);
            if (ps_fps_cap && ps_fps_cap_value > 0)
                target = std::clamp(0.75e9 / double(ps_fps_cap_value), 4e6, 33.3e6);
            s_cap_sleep_ns = 0;
            android_perf_frame(u64(workNs), u64(target));
            perf_report_frame(now - lastEnd, g_frame_wait_ticks, t_move_end - t_move_begin,
                t_render_end - t_render_begin, now - t_render_end);

            // Ровность кадров (frame_profile): распределение длины кадра за
            // 120 кадров и разбор каждого рывка -- кадра в полтора раза длиннее
            // обычного. Среднее рывков не видит, а глаз видит именно их.
            if (g_frame_profile)
            {
                const double ms = frameNs / 1e6;
                const double toMs = 1000.0 / double(CPU::qpc_freq);
                // Страничные ошибки процесса за кадр: крупные -- чтение с диска или из подкачки (кадр стоит, пока
                // страница не придёт), мелкие -- первая запись в новую память. По ним видно, не память ли виновата.
                static long lastMajor = 0, lastMinor = 0;
                long majorFaults = 0, minorFaults = 0;
                {
                    struct rusage usage{};
                    if (0 == getrusage(RUSAGE_SELF, &usage))
                    {
                        majorFaults = usage.ru_majflt - lastMajor;
                        minorFaults = usage.ru_minflt - lastMinor;
                        lastMajor = usage.ru_majflt;
                        lastMinor = usage.ru_minflt;
                    }
                }
                if (frameNs > period * 1.5 && frameNs > 20e6)
                {
                    Msg("* Кадр: рывок %.1f мс при обычном %.1f -- до кадра %.1f, логика %.1f, камера %.1f, "
                        "рендер %.1f (ожидания %.1f), задачи %.1f мс | страничных ошибок: крупных %ld, мелких %ld",
                        ms, period / 1e6,
                        double(t_move_begin - lastEnd) * toMs, double(t_move_end - t_move_begin) * toMs,
                        double(t_render_begin - t_move_end) * toMs, double(t_render_end - t_render_begin) * toMs,
                        waitNs / 1e6, double(now - t_render_end) * toMs, majorFaults, minorFaults);
                }
                static float history[120];
                static u32 count = 0;
                history[count++] = float(ms);
                if (count == std::size(history))
                {
                    float sorted[std::size(history)];
                    std::copy(std::begin(history), std::end(history), sorted);
                    std::sort(std::begin(sorted), std::end(sorted));
                    double jitter = 0.0;
                    u32 hitches = 0;
                    for (u32 i = 1; i < count; ++i)
                        jitter += std::abs(double(history[i]) - double(history[i - 1]));
                    for (float f : history)
                        hitches += f > sorted[count / 2] * 1.5f ? 1 : 0;
                    Msg("* Кадр: медиана %.1f, 95%% %.1f, 99%% %.1f, макс %.1f мс | скачок между кадрами %.2f мс | "
                        "рывков %u из %u", sorted[count / 2], sorted[count * 95 / 100], sorted[count * 99 / 100],
                        sorted[count - 1], jitter / (count - 1), hitches, count);
                    count = 0;
                }
            }
        }
        lastEnd = now;
        g_frame_wait_ticks = 0;
    }
#endif

#if defined(XR_PLATFORM_ANDROID)
    {
        static u64 accMove = 0, accRender = 0, accWait = 0;
        static u32 samples = 0;

        accMove += t_move_end - t_move_begin;
        accRender += t_render_end - t_render_begin;
        accWait += CPU::QPC() - t_render_end;

        if (++samples >= 30)
        {
            const double ms = double(CPU::qpc_freq) / 1000.0 * double(samples);
            if (g_perf_log)
                Msg("* Android: логика %.1f мс | рендер %.1f мс | дожидание задач %.1f мс",
                    double(accMove) / ms, double(accRender) / ms, double(accWait) / ms);
            accMove = accRender = accWait = 0;
            samples = 0;
        }
    }
#endif

    const u64 frameEndTime = TimerGlobal.GetElapsed_ms();
    const u64 frameTime = frameEndTime - frameStartTime;

#if defined(XR_PLATFORM_ANDROID)
    // Здесь предел один -- «Ограничение FPS» (rs_fps_cap, ниже): старый rs_fps_limit убран из меню и не действует,
    // иначе значение, оставшееся в user.ltx, ограничивало бы кадры без видимой причины.
    u32 updateDelta = 0;
#else
    u32 updateDelta = 1000 / ps_fps_limit;
#endif

    if (GEnv.isDedicatedServer)
        updateDelta = 1000 / g_svDedicateServerUpdateReate;

#if !defined(XR_PLATFORM_ANDROID)
    // На Android предела в меню и на паузе нет: сон с точностью до миллисекунды
    // не ложится на сетку кадров экрана 120 Гц, и ролик (игра во время него на
    // паузе) шёл 28 мс на кадр при 12 мс работы. Частоту экрана не ограничиваем.
    else if (Paused() || g_pGameLevel == nullptr)
        updateDelta = 1000 / ps_fps_limit_in_menu;
#endif

#if defined(XR_PLATFORM_ANDROID)
    // «Ограничение FPS»: спим до срока следующего кадра с точностью до микросекунд (сон по миллисекундам давал
    // 45 вместо 50 и рваный шаг). Успели раньше срока -- ждём его, и следующий срок через период от него.
    // Опоздали (кадр длиннее периода) -- не ждём вовсе, отсчёт заново от этого момента (22.10): прежде срок шёл
    // от старого, и кадр в 20 мс при пределе 60 ещё и засыпал до 33 мс; простаивающие ядра и видеочип сбрасывали
    // частоты, и на планшете (ЗП, Скадовск) вместо 48 FPS выходило 16, с пределом 40 -- 11.
    // Меню, пауза (инвентарь, КПК, диалоги) и экран без уровня: кадр не меняется быстрее частоты экрана, а рисовался
    // 250+ раз в секунду -- 80% ядра и нагрев впустую. Предел -- частота экрана (не ниже 60), с тем же точным
    // ожиданием, что и у «Ограничения FPS» (прежний сон по миллисекундам не ложился на сетку кадров и тормозил ролики).
    int cap_value = (ps_fps_cap && ps_fps_cap_value > 0) ? ps_fps_cap_value : 0;
    if (!cap_value && g_android_idle_cap && (Paused() || g_pGameLevel == nullptr))
    {
        const int rate = int(psDeviceMode.RefreshRate);
        cap_value = rate >= 60 ? rate : 60;
    }
    // Экран загрузки: предел FPS растягивал прогрев (60 кадров при пределе 30 -- две секунды впустую).
    if (android_fast_load() && (dwPrecacheFrame || !g_loading_events.empty()))
        cap_value = 0;
    if (cap_value > 0 && !GEnv.isDedicatedServer)
    {
        using clock = std::chrono::steady_clock;
        static clock::time_point next{};
        const auto period = std::chrono::nanoseconds(1000000000ll / cap_value);
        const auto now = clock::now();
        if (next.time_since_epoch().count() == 0 || now >= next)
            next = now + period;
        else
        {
            // До срока без полутора миллисекунд -- сон, остаток -- в ожидании на ядре: сон Android просыпается
            // позже срока, и кадр выходил длиннее периода (60 превращались в 55-57).
            const auto spin = std::chrono::microseconds(1500);
            if (next - now > spin)
                std::this_thread::sleep_until(next - spin);
            while (clock::now() < next)
                std::this_thread::yield();
            s_cap_sleep_ns = u64(std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - now).count());
            next += period;
        }
    }
    else
#endif
    if (frameTime < updateDelta)
        Sleep(updateDelta - frameTime);

    if (!b_is_Active)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Свёрнутая игра не рисует, но цикл крутился на ~400 кадров в секунду: нагрев, батарея, и Honor/HyperOS
        // быстрее убивали процесс в фоне. События окна разбираются в начале каждого прохода: 50 мс не мешают.
        Sleep(50);
#else
        Sleep(1);
#endif
    }
}

void CRenderDevice::ProcessEvent(const SDL_Event& event)
{
    ZoneScoped;

    switch (event.type)
    {
    case SDL_DISPLAYEVENT:
    {
#if defined(XR_PLATFORM_ANDROID)
        // Событие экрана: смена ориентации, подключение, отключение. Каждое из
        // них ведёт либо к пересозданию рендера, либо к пересчёту окна -- и то
        // и другое обрывает поток касаний.
        Msg("* Android: событие экрана %u (дисплей %u), кадр %u",
            event.display.type, event.display.display, Device.dwFrame);
#endif
        switch (event.display.type)
        {
        case SDL_DISPLAYEVENT_ORIENTATION:
        case SDL_DISPLAYEVENT_CONNECTED:
        case SDL_DISPLAYEVENT_DISCONNECTED:
            CleanupVideoModes();
            FillVideoModes();
            if (event.display.display == psDeviceMode.Monitor && event.display.type != SDL_DISPLAYEVENT_CONNECTED)
                Reset();
            else
                UpdateWindowProps();
            break;
        } // switch (event.display.type)
        break;
    }
    case SDL_WINDOWEVENT:
    {
#if defined(XR_PLATFORM_ANDROID)
        Msg("* Android: событие окна %u, кадр %u", event.window.event, Device.dwFrame);

        // Поверхность может смениться под нами: пользователь меняет разрешение
        // экрана в настройках телефона, система отбирает и возвращает окно.
        // Цели рендера при этом остаются прежнего размера, и кадр уезжает в
        // угол экрана. Возврат из фона разбирается в x_ray.cpp: туда эти
        // события приходят первыми и дальше не идут.
        switch (event.window.event)
        {
        case SDL_WINDOWEVENT_SIZE_CHANGED:
        case SDL_WINDOWEVENT_RESIZED:
            CleanupVideoModes();
            FillVideoModes();
            Reset();
            return;
        } // switch (event.window.event)
#endif
        const auto window = SDL_GetWindowFromID(event.window.windowID);
        if (!window)
            break;
        ImGuiViewport* viewport = ImGui::FindViewportByPlatformHandle(window);
        if (!viewport)
            break;

        switch (event.window.event)
        {
        case SDL_WINDOWEVENT_MOVED:
        {
            if (window == m_sdlWnd)
            {
                UpdateWindowRects();
            }
            if (viewport)
                viewport->PlatformRequestMove = true;
            break;
        }

        case SDL_WINDOWEVENT_DISPLAY_CHANGED:
            psDeviceMode.Monitor = event.window.data1;
            break;

        case SDL_WINDOWEVENT_RESIZED:
            if (window == m_sdlWnd)
                UpdateWindowRects();
            break;

        case SDL_WINDOWEVENT_SIZE_CHANGED:
        {
            if (window == m_sdlWnd)
            {
                UpdateWindowRects();

                if (static_cast<int>(psDeviceMode.Width) == event.window.data1 &&
                    static_cast<int>(psDeviceMode.Height) == event.window.data2)
                    break; // we don't need to reset device if resolution wasn't really changed

                psDeviceMode.Width = event.window.data1;
                psDeviceMode.Height = event.window.data2;

                Reset();
            }
            if (viewport)
                viewport->PlatformRequestResize = true;

            break;
        }

        case SDL_WINDOWEVENT_CLOSE:
        {
            if (viewport)
                viewport->PlatformRequestClose = true;

            if (window == m_sdlWnd)
            {
                Engine.Event.Defer("KERNEL:disconnect");
                Engine.Event.Defer("KERNEL:quit");
            }
            break;
        }
        } // switch (event.window.event)
    }
    } // switch (event.type)

    editor().ProcessEvent(event);
}

void CRenderDevice::Run()
{
    ZoneScoped;

    g_bLoaded = false;
    Log("Starting engine...");

    // Startup timers and calculate timer delta
    dwTimeGlobal = 0;
    Timer_MM_Delta = 0;
    {
        const u32 time_mm = CPU::GetTicks();
        while (CPU::GetTicks() == time_mm)
            ; // wait for next tick
        const u32 time_system = CPU::GetTicks();
        const u32 time_local = TimerAsync();
        Timer_MM_Delta = time_system - time_local;
    }

#if defined(XR_PLATFORM_ANDROID)
    // The hide/show dance below works around a desktop SDL bug. On Android the
    // window is the single fullscreen surface owned by the Activity: hiding it
    // tears down the EGL surface behind the renderer, and showing it again does
    // not reliably bring that surface back -- the engine keeps running, and
    // presents nothing.
    UpdateWindowProps();

    // The frame loop draws only while b_is_Active, and that flag is set purely
    // from SDL window focus events. On Android those arrive for the Activity's
    // single surface before this loop starts listening, so the engine would
    // spin forever without ever presenting a frame -- exactly the black screen
    // this port was seeing.
    //
    // Activating explicitly is also the honest description of the platform: an
    // Android application runs only while it is in the foreground, and SDL
    // suspends the whole main loop when it is not.
    OnWindowActivate(m_sdlWnd, true);
#else
    SDL_HideWindow(m_sdlWnd); // workaround for SDL bug
    UpdateWindowProps();
    SDL_ShowWindow(m_sdlWnd);
    SDL_RaiseWindow(m_sdlWnd);
#endif
}

void CRenderDevice::Shutdown()
{
    ZoneScoped;
    seqAppEnd.Process();
}

u32 app_inactive_time = 0;
u32 app_inactive_time_start = 0;

void CRenderDevice::FrameMove()
{
    ZoneScoped;

    dwFrame++;
    Core.dwFrame = dwFrame;
#if defined(XR_PLATFORM_ANDROID)
    xr_stall_beat();
#endif
    dwTimeContinual = TimerMM.GetElapsed_ms() - app_inactive_time;

    fTimeDeltaReal = Timer.GetElapsed_sec();
    if (!_valid(fTimeDeltaReal))
        fTimeDeltaReal = EPS_S + EPS_S;
    Timer.Start(); // previous frame

    if (psDeviceFlags.test(rsConstantFPS))
    {
        // 20ms = 50fps
        // fTimeDelta = 0.020f;
        // fTimeGlobal += 0.020f;
        // dwTimeDelta = 20;
        // dwTimeGlobal += 20;
        // 33ms = 30fps
        fTimeDelta = 0.033f;
        fTimeGlobal += 0.033f;
        dwTimeDelta = 33;
        dwTimeGlobal += 33;
    }
    else
    {
        if (Paused())
            fTimeDelta = 0.0f;
        else
        {
            fTimeDelta = 0.1f * fTimeDelta + 0.9f * fTimeDeltaReal; // smooth random system activity - worst case ~7% error
            clamp(fTimeDelta, EPS_S + EPS_S, .1f); // limit to 10fps minimum
        }
        fTimeGlobal = TimerGlobal.GetElapsed_sec();
        const u32 _old_global = dwTimeGlobal;
        dwTimeGlobal = TimerGlobal.GetElapsed_ms();
        dwTimeDelta = dwTimeGlobal - _old_global;
    }
    ImGui::GetIO().DeltaTime = fTimeDeltaReal;

#if defined(XR_PLATFORM_ANDROID)
    const u64 t_ui = CPU::QPC();
#endif

    m_imgui_render->Frame();
    ImGui::NewFrame();

#if defined(XR_PLATFORM_ANDROID)
    const u64 t_game = CPU::QPC();
#endif

    // Frame move
    stats.EngineTotal.FrameStart();
    stats.EngineTotal.Begin();
    // TODO: HACK to test loading screen.
    // if(!g_bLoaded)

#if defined(XR_PLATFORM_ANDROID)
    xr_mark("кадр: логика");
    if (g_frame_profile)
    {
        // Кто из подписчиков кадра сколько стоит, в среднем за 60 кадров.
        struct entry
        {
            u64 ticks{};
            pcstr type{};
            u32 last_log_ms{};
        };
        static xr_map<pureFrame*, entry> acc;
        static u32 frames = 0;

        seqFrame.ProcessTimed([](pureFrame* object, u64 ticks)
        {
            auto& e = acc[object];
            e.ticks += ticks;
            if (!e.type)
                e.type = typeid(*object).name();
            // Всплеск одного подписчика -- рывок кадра: кто именно.
            const double ms = double(ticks) * 1000.0 / double(CPU::qpc_freq);
            // Не чаще раза в 2 с на подписчика: на слабом устройстве всплески шли каждый кадр.
            if (ms > 8.0 && (!e.last_log_ms || Device.dwTimeGlobal - e.last_log_ms > 2000))
            {
                e.last_log_ms = Device.dwTimeGlobal ? Device.dwTimeGlobal : 1;
                int status = 0;
                char* name = abi::__cxa_demangle(e.type, nullptr, nullptr, &status);
                Msg("* Кадр: подписчик %s %.1f мс", status == 0 && name ? name : e.type, ms);
                free(name);
            }
        });

        if (++frames >= 60)
        {
            xr_vector<entry> sorted;
            for (const auto& [object, e] : acc)
                sorted.push_back(e);
            std::sort(sorted.begin(), sorted.end(),
                [](const entry& a, const entry& b) { return a.ticks > b.ticks; });

            const double to_ms = 1000.0 / double(CPU::qpc_freq) / double(frames);
            Msg("* Android: подписчики кадра, мс на кадр (из %u):", u32(sorted.size()));
            for (size_t i = 0; i < sorted.size() && i < 8; ++i)
            {
                int status = 0;
                char* name = abi::__cxa_demangle(sorted[i].type, nullptr, nullptr, &status);
                Msg("*   %6.2f  %s", double(sorted[i].ticks) * to_ms, status == 0 && name ? name : sorted[i].type);
                free(name);
            }
            acc.clear();
            frames = 0;
        }
    }
    else
#endif
        seqFrame.Process();

    g_bLoaded = true;
    // else
    // seqFrame.Process(rp_Frame);
    stats.EngineTotal.End();
    stats.EngineTotal.FrameEnd();

#if defined(XR_PLATFORM_ANDROID)
    {
        // Игровой шаг против интерфейса: двадцать миллисекунд на кадр -- это
        // много для игры 2008 года, и надо знать, чьи они.
        static u64 accUI = 0, accGame = 0;
        static u32 samples = 0;

        const u64 t_end = CPU::QPC();
        accUI += t_game - t_ui;
        accGame += t_end - t_game;

        if (++samples >= 30)
        {
            const double ms = double(CPU::qpc_freq) / 1000.0 * double(samples);
            if (g_perf_log)
                Msg("* Android:   интерфейс %.1f мс | игровой шаг %.1f мс",
                    double(accUI) / ms, double(accGame) / ms);
            accUI = accGame = 0;
            samples = 0;
        }
    }
#endif

    ImGui::EndFrame();
}

ENGINE_API bool bShowPauseString = true;

void CRenderDevice::Pause(bool bOn, bool bTimer, bool bSound, [[maybe_unused]] pcstr reason)
{
    static int snd_emitters_ = -1;
    if (g_bBenchmark || GEnv.isDedicatedServer)
        return;

    if (bOn)
    {
        if (!Paused())
        {
            if (editor_mode())
                bShowPauseString = false;
#ifdef DEBUG
            else if (xr_strcmp(reason, "li_pause_key_no_clip") == 0)
                bShowPauseString = false;
#endif
            else
                bShowPauseString = true;
        }
        if (bTimer && (!g_pGamePersistent || g_pGamePersistent->CanBePaused()))
        {
            g_pauseMngr().Pause(true);
#ifdef DEBUG
            if (xr_strcmp(reason, "li_pause_key_no_clip") == 0)
                TimerGlobal.Pause(false);
#endif
        }
        if (bSound && GEnv.Sound)
            snd_emitters_ = GEnv.Sound->pause_emitters(true);
    }
    else
    {
        if (bTimer && g_pauseMngr().Paused())
        {
            fTimeDelta = EPS_S + EPS_S;
            g_pauseMngr().Pause(false);
        }
        if (bSound)
        {
            if (snd_emitters_ > 0) // avoid crash
                snd_emitters_ = GEnv.Sound->pause_emitters(false);
            else
            {
#ifdef DEBUG
                Log("GEnv.Sound->pause_emitters underflow");
#endif
            }
        }
    }
}

bool CRenderDevice::Paused() { return g_pauseMngr().Paused(); }

void CRenderDevice::OnWindowActivate(SDL_Window* window, bool activated)
{
    ZoneScoped;

    if (editor().GetState() == editor::ide::visible_state::full)
    {
        if (window != m_sdlWnd)
        {
            if (activated)
                editor().OnAppActivate();
            else
                editor().OnAppDeactivate();
        }
        return;
    }

    if (!GEnv.isDedicatedServer && activated)
        pInput->GrabInput(true);
    else
        pInput->GrabInput(false);

    b_is_Active = activated || psDeviceFlags.test(rsAlwaysActive);

    if (activated != b_is_InFocus)
    {
        b_is_InFocus = activated;
#if defined(XR_PLATFORM_ANDROID)
        xr_stall_background(!activated);
#endif
        if (b_is_InFocus)
        {
            TaskScheduler->Pause(false);
            seqAppActivate.Process();
            app_inactive_time += TimerMM.GetElapsed_ms() - app_inactive_time_start;
        }
        else
        {
            app_inactive_time_start = TimerMM.GetElapsed_ms();
            seqAppDeactivate.Process();
            TaskScheduler->Pause(true);
        }
    }
}

void CRenderDevice::time_factor(const float time_factor)
{
    Timer.time_factor(time_factor);
    TimerGlobal.time_factor(time_factor);
    if (!strstr(Core.Params, "-sound_constant_speed"))
        psSoundTimeFactor = time_factor; //--#SM+#--
}

void CRenderDevice::AddSeqFrame(pureFrame* f, bool mt)
{
    if (mt)
        seqFrameMT.Add(f, REG_PRIORITY_HIGH);
    else
        seqFrame.Add(f, REG_PRIORITY_LOW);
}

void CRenderDevice::RemoveSeqFrame(pureFrame* f)
{
    seqFrameMT.Remove(f);
    seqFrame.Remove(f);
}

void CRenderDevice::script_register(lua_State* luaState)
{
    using namespace luabind;
    module(luaState)
    [
        class_<CRenderDevice>("render_device")
            .def_readonly("width", &CRenderDevice::dwWidth)
            .def_readonly("height", &CRenderDevice::dwHeight)
            .def_readonly("time_delta", &CRenderDevice::dwTimeDelta)
            .def_readonly("f_time_delta", &CRenderDevice::fTimeDelta)
            .def_readonly("cam_pos", &CRenderDevice::vCameraPosition)
            .def_readonly("cam_dir", &CRenderDevice::vCameraDirection)
            .def_readonly("cam_top", &CRenderDevice::vCameraTop)
            .def_readonly("cam_right", &CRenderDevice::vCameraRight)
            //			.def_readonly("view",					&CRenderDevice::mView)
            //			.def_readonly("projection",				&CRenderDevice::mProject)
            //			.def_readonly("full_transform",			&CRenderDevice::mFullTransform)
            .def_readonly("fov", &CRenderDevice::fFOV)
            .def_readonly("aspect_ratio", &CRenderDevice::fASPECT)
            .def_readonly("precache_frame", &CRenderDevice::dwPrecacheFrame)
            .def_readonly("frame", &CRenderDevice::dwFrame)
            .def("time_global", +[](const CRenderDevice* self)
            {
                return (self->dwTimeGlobal);
            })
            .def("is_paused", +[](CRenderDevice* device)
            {
                return device->Paused();
            })
            .def("pause", +[](CRenderDevice* device, bool b)
            {
                device->Pause(b, TRUE, FALSE, "set_device_paused_script");
            }),

        def("app_ready", +[]()
        {
            return g_pGamePersistent->IsLoaded();
        }),
        def("device", +[]()
        {
            return &Device;
        }),
        def("time_global", +[]()
        {
            return Device.dwTimeGlobal;
        }),
        def("time_global_async", +[]()
        {
            return Device.TimerAsync_MMT();
        })
    ];
};

void CLoadScreenRenderer::Start(bool b_user_input)
{
    Device.seqFrame.Add(this, 0);
    Device.seqRender.Add(this, 0);
    m_registered = true;
    m_need_user_input = b_user_input;

    g_pGamePersistent->ShowLoadingScreen(true);
    g_pGamePersistent->LoadBegin();
}

void CLoadScreenRenderer::Stop()
{
    if (!m_registered)
        return;
    Device.seqFrame.Remove(this);
    Device.seqRender.Remove(this);

    m_registered = false;
    m_need_user_input = false;

    g_pGamePersistent->ShowLoadingScreen(false);
    g_pGamePersistent->LoadEnd();
}

void CLoadScreenRenderer::OnFrame()
{
    g_pGamePersistent->LoadStage(false);
}

void CLoadScreenRenderer::OnRender()
{
    g_pGamePersistent->load_draw_internal();
}
