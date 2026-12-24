// glHW.cpp: implementation of the OpenGL specialisation of CHW.
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"

#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/AndroidOverride.h"
#endif

// Счётчик загрузок констант; определён здесь, объявлен в glr_constants_cache.h.
u32 g_gl_uniform_calls = 0;
#pragma hdrstop

#include "glHW.h"
#include "glr_screenshot.h"

#if defined(XR_PLATFORM_ANDROID)
#include <EGL/egl.h>
#include <time.h>
#endif
#include "xrEngine/XR_IOConsole.h"

namespace xray::render::RENDER_NAMESPACE
{
CHW HW;

void CALLBACK OnDebugCallback(GLenum /*source*/, GLenum /*type*/, GLuint id, GLenum severity, GLsizei /*length*/,
    const GLchar* message, const void* /*userParam*/)
{
    if (severity != GL_DEBUG_SEVERITY_NOTIFICATION)
        Log(message, id);
}

static_assert(std::is_same_v<decltype(&OnDebugCallback), GLDEBUGPROC>);

void UpdateVSync()
{
    if (psDeviceFlags.test(rsVSync))
    {
        // Try adaptive vsync first
        if (SDL_GL_SetSwapInterval(-1) == -1)
            SDL_GL_SetSwapInterval(1);
    }
    else
    {
        SDL_GL_SetSwapInterval(0);
    }
}

CHW::CHW()
{
    if (!ThisInstanceIsGlobal())
        return;

    Device.seqAppActivate.Add(this);
    Device.seqAppDeactivate.Add(this);
}

CHW::~CHW()
{
    if (!ThisInstanceIsGlobal())
        return;

    Device.seqAppActivate.Remove(this);
    Device.seqAppDeactivate.Remove(this);
}

void CHW::OnAppActivate()
{
    if (m_window)
    {
        SDL_RestoreWindow(m_window);
    }
}

void CHW::OnAppDeactivate()
{
#if defined(XR_PLATFORM_ANDROID)
    return; // см. vkHW.cpp: свернуть окно на Android -- открыть домашний экран
#endif
    if (m_window)
    {
        if (psDeviceMode.WindowStyle == rsFullscreen || psDeviceMode.WindowStyle == rsFullscreenBorderless)
            SDL_MinimizeWindow(m_window);
    }
}

//////////////////////////////////////////////////////////////////////
// Construction/Destruction
//////////////////////////////////////////////////////////////////////
void CHW::CreateDevice(SDL_Window* hWnd)
{
    ZoneScoped;

    m_window = hWnd;

    R_ASSERT(m_window);

    // Choose the closest pixel format
    SDL_DisplayMode mode;
    SDL_GetWindowDisplayMode(m_window, &mode);
    mode.format = SDL_PIXELFORMAT_RGBA8888;
    // Apply the pixel format to the device context
    SDL_SetWindowDisplayMode(m_window, &mode);

    Caps.fTarget = D3DFMT_A8R8G8B8;
    Caps.fDepth = D3DFMT_D24S8;

    // Create the context
    m_context = SDL_GL_CreateContext(m_window);
    if (m_context == nullptr)
    {
        Log("! OpenGL: could not create drawing context:", SDL_GetError());
        return;
    }

    if (MakeContextCurrent(IRender::PrimaryContext) != 0)
    {
        Log("! OpenGL: could not make context current:", SDL_GetError());
        return;
    }

#if defined(XR_PLATFORM_ANDROID)
    // No loader on Android: libGLESv3 provides the ES 3.2 entry points
    // directly, so there is nothing to resolve. Report what we actually got
    // instead -- the driver is free to hand back a lower version than asked
    // for, and finding that out here beats debugging it a frame later.
    {
        pcstr renderer = reinterpret_cast<pcstr>(glGetString(GL_RENDERER));
        pcstr vendor   = reinterpret_cast<pcstr>(glGetString(GL_VENDOR));
        pcstr glVer    = reinterpret_cast<pcstr>(glGetString(GL_VERSION));
        pcstr glsl     = reinterpret_cast<pcstr>(glGetString(GL_SHADING_LANGUAGE_VERSION));
        Msg("* GLES: %s / %s", vendor ? vendor : "?", renderer ? renderer : "?");
        Msg("* GLES: %s, GLSL %s", glVer ? glVer : "?", glsl ? glsl : "?");

        GLint major = 0, minor = 0;
        glGetIntegerv(GL_MAJOR_VERSION, &major);
        glGetIntegerv(GL_MINOR_VERSION, &minor);
        if (major < 3 || (major == 3 && minor < 2))
        {
            Msg("! OpenGL ES 3.2 is required, got %d.%d", major, minor);
            return;
        }
    }
#else
    int version;
    {
        ZoneScopedN("gladLoadGL");
        version = gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress));
    }
    if (version == 0)
    {
        Log("! OpenGL: could not initialize GLAD.");
        if (const auto err = SDL_GetError())
            Log("SDL Error:", err);
        return;
    }
#endif

    if (ThisInstanceIsGlobal())
    {
        UpdateVSync();

#ifdef DEBUG
        if (glDebugMessageCallback)
        {
            CHK_GL(glEnable(GL_DEBUG_OUTPUT));
            CHK_GL(glDebugMessageCallback((GLDEBUGPROC)OnDebugCallback, nullptr));
        }
#endif // DEBUG
    }

    int iMaxVTFUnits, iMaxCTIUnits;
    glGetIntegerv(GL_MAX_VERTEX_TEXTURE_IMAGE_UNITS, &iMaxVTFUnits);
    glGetIntegerv(GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS, &iMaxCTIUnits);

    AdapterName = reinterpret_cast<pcstr>(glGetString(GL_RENDERER));
    OpenGLVersionString = reinterpret_cast<pcstr>(glGetString(GL_VERSION));
    ShadingVersion = reinterpret_cast<pcstr>(glGetString(GL_SHADING_LANGUAGE_VERSION));

    Msg("* GPU vendor: [%s] device: [%s]", glGetString(GL_VENDOR), AdapterName);
    Msg("* GPU OpenGL version: %s", OpenGLVersionString);
    Msg("* GPU OpenGL shading language version: %s", ShadingVersion);
    Msg("* GPU OpenGL VTF units: [%d] CTI units: [%d]", iMaxVTFUnits, iMaxCTIUnits);

    ComputeShadersSupported = false; // XXX: Implement compute shaders support

    if (glGenFramebuffers && glBindFramebuffer)
        UpdateViews();
}

void CHW::DestroyDevice()
{
    CHK_GL(glDeleteFramebuffers(1, &pFB));
    pFB = 0;

    const auto context = SDL_GL_GetCurrentContext();
    if (context == m_context)
        SDL_GL_MakeCurrent(nullptr, nullptr);

    SDL_GL_DeleteContext(m_context);
    m_context = nullptr;
}

//////////////////////////////////////////////////////////////////////
// Resetting device
//////////////////////////////////////////////////////////////////////
void CHW::Reset()
{
    ZoneScoped;

    CHK_GL(glDeleteFramebuffers(1, &pFB));
    pFB = 0;
    UpdateViews();

    UpdateVSync();
}

void CHW::SetPrimaryAttributes(u32& windowFlags)
{
    windowFlags |= SDL_WINDOW_OPENGL;

#if defined(XR_PLATFORM_ANDROID)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif

    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);

    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    if (!strstr(Core.Params, "-no_gl_context"))
    {
#if defined(XR_PLATFORM_ANDROID)
        // ES 3.2 is the floor for this port: the renderer relies on separate
        // shader objects and vertex attribute binding (ES 3.1) plus geometry
        // shaders and sample variables (ES 3.2).
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
#endif
    }
}

IRender::RenderContext CHW::GetCurrentContext() const
{
    const auto context = SDL_GL_GetCurrentContext();
    if (context == m_context)
        return IRender::PrimaryContext;
    return IRender::NoContext;
}

int CHW::MakeContextCurrent(IRender::RenderContext context) const
{
    switch (context)
    {
    case IRender::NoContext:
        return SDL_GL_MakeCurrent(nullptr, nullptr);

    case IRender::PrimaryContext:
        return SDL_GL_MakeCurrent(m_window, m_context);

    default:
        NODEFAULT;
    }
    return -1;
}

void CHW::UpdateViews()
{
    // Create the default framebuffer
    glGenFramebuffers(1, &pFB);
    CHK_GL(glBindFramebuffer(GL_FRAMEBUFFER, pFB));

    BackBufferCount = 1;
}

void CHW::BeginScene() { }
void CHW::EndScene() { }

void CHW::Present()
{
#if defined(XR_PLATFORM_ANDROID)
    // ВРЕМЕННЫЙ ЗАМЕР. Кадр целиком против времени, проведённого в переносе
    // кадра на экран: если почти всё уходит туда, упираемся в видеочип и в
    // разрешение, если нет -- в свой код на процессоре.
    static u64 frames = 0, lastReport = 0, sumFrame = 0, sumPresent = 0, prevEnd = 0;
    const u64 frameStart = CPU::QPC();
    if (prevEnd)
        sumFrame += frameStart - prevEnd;

    // Сколько из этого поток действительно считал, а сколько спал.
    //
    // Wall time alone cannot tell a present that sleeps on the GPU from one
    // where the driver is busy on this thread turning the frame's commands
    // into a submission. The thread's own CPU clock can: it stops while the
    // thread waits.
    const auto thread_cpu_ns = []
    {
        timespec ts;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return u64(ts.tv_sec) * 1000000000ull + u64(ts.tv_nsec);
    };
    static u64 cpuPrevEnd = 0, sumFrameCpu = 0, sumPresentCpu = 0;
    const u64 cpuStart = thread_cpu_ns();
    if (cpuPrevEnd)
        sumFrameCpu += cpuStart - cpuPrevEnd;
#endif
#if defined(XR_PLATFORM_ANDROID)
    // Сколько стоит смена шейдерной программы. За кадр их около двухсот
    // пятидесяти, и это единственное, что осталось в подозреваемых.
    if (ps_r2_extra_progs > 0)
    {
        const GLuint current = RCache.get_program();
        for (int i = 0; i < ps_r2_extra_progs; ++i)
        {
            glUseProgram(0);
            glUseProgram(current);
        }
    }

    // Сколько стоит одна загрузка константы. За кадр их около семи тысяч.
    //
    // A program of its own, with one 4x4 matrix, gets N uploads of a value
    // that changes every time, so the driver cannot drop them as redundant.
    // The first version looked for a suitable uniform in whatever program was
    // bound at present time, found none, and measured nothing. The previous
    // program is bound back afterwards, which is also what the shared constant
    // cache believes is bound.
    if (ps_r2_extra_uniforms > 0)
    {
        static GLuint probe = 0;
        static GLint location = -1;
        if (!probe)
        {
            const auto compile = [](GLenum type, const char* source)
            {
                const GLuint shader = glCreateShader(type);
                glShaderSource(shader, 1, &source, nullptr);
                glCompileShader(shader);
                return shader;
            };
            const GLuint vs = compile(GL_VERTEX_SHADER,
                "#version 320 es\nuniform mat4 m;\nvoid main() { gl_Position = m * vec4(1.0); }\n");
            const GLuint fs = compile(GL_FRAGMENT_SHADER,
                "#version 320 es\nprecision mediump float;\nout vec4 c;\nvoid main() { c = vec4(1.0); }\n");
            probe = glCreateProgram();
            glAttachShader(probe, vs);
            glAttachShader(probe, fs);
            glLinkProgram(probe);
            glDeleteShader(vs);
            glDeleteShader(fs);
            location = glGetUniformLocation(probe, "m");
            Msg("* Android: проба загрузки констант -- программа %u, константа %d", probe, location);
        }
        if (location >= 0)
        {
            const GLuint previous = RCache.get_program();
            glUseProgram(probe);
            GLfloat value[16]{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };
            for (int i = 0; i < ps_r2_extra_uniforms; ++i)
            {
                value[12] = GLfloat(i);
                glUniformMatrix4fv(location, 1, GL_FALSE, value);
            }
            glUseProgram(previous);
        }
    }

    // Сколько стоит сам проход.
    //
    // Ninety render passes a frame, and the frame barely responds to how many
    // pixels each of them covers -- so the question is what a pass boundary
    // costs on its own. This adds empty ones: bind, clear a single pixel,
    // bind the other, again. The slope of frame time against the count is the
    // answer, and it is the only way to know whether merging passes is worth
    // the surgery. Off by default.
    if (ps_r2_extra_passes > 0)
    {
        static GLuint probeFB[2] = { 0, 0 };
        if (!probeFB[0])
        {
            glGenFramebuffers(2, probeFB);
            for (int i = 0; i < 2; ++i)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, probeFB[i]);
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                    GL_TEXTURE_2D, RCache.get_present_FB() ? 0 : 0, 0);
            }
        }

        glEnable(GL_SCISSOR_TEST);
        glScissor(0, 0, 1, 1);
        for (int i = 0; i < ps_r2_extra_passes; ++i)
        {
            glBindFramebuffer(GL_FRAMEBUFFER, RCache.get_present_FB());
            glClear(GL_COLOR_BUFFER_BIT);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glClear(GL_COLOR_BUFFER_BIT);
        }
        glDisable(GL_SCISSOR_TEST);
    }
#endif

#if 0 // kept for historical reasons
    RImplementation.Target->phase_flip();
#else
    // Читаем из того буфера, в который движок писал последним, а не из
    // единственного бывшего pFB: с появлением кэша готовых буферов кадр
    // оказывается в одном из них, и чтение из старого давало застывшую
    // картинку -- ровно то, на чём споткнулись две прошлые попытки.
    const GLuint readFB = RCache.get_present_FB();

    glBindFramebuffer(GL_READ_FRAMEBUFFER, readFB);

    // Единственное место в кадре, где картинка заведомо цела: дальше её
    // выводят на экран и объявляют ненужной.
    ScreenshotCaptureGameSave();

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
#if defined(XR_PLATFORM_ANDROID)
    // The frame is rendered at whatever vid_mode asked for and stretched onto
    // the panel here. Linear rather than nearest: this is a rescale, not a
    // copy, and point sampling a 1280-wide frame onto a 2560-wide panel looks
    // like exactly what it is.
    int surfaceWidth = int(Device.dwWidth), surfaceHeight = int(Device.dwHeight);
    SDL_GL_GetDrawableSize(m_window, &surfaceWidth, &surfaceHeight);

    {
        static u32 lastReport = 0;
        static int lastW = 0, lastH = 0;
        if (surfaceWidth != lastW || surfaceHeight != lastH)
        {
            lastReport = Device.dwTimeContinual;
            lastW = surfaceWidth;
            lastH = surfaceHeight;
            int winW = 0, winH = 0;
            SDL_GetWindowSize(m_window, &winW, &winH);
            Msg("* Android: поверхность %dx%d, окно %dx%d, рисуем %ux%u, "
                "контекст свой %d, окно своё %d",
                surfaceWidth, surfaceHeight, winW, winH, Device.dwWidth, Device.dwHeight,
                int(SDL_GL_GetCurrentContext() == m_context),
                int(SDL_GL_GetCurrentWindow() == m_window));
        }
    }
    glBlitFramebuffer(
        0, 0, Device.dwWidth, Device.dwHeight,
        0, 0, surfaceWidth, surfaceHeight,
        GL_COLOR_BUFFER_BIT,
        (surfaceWidth == int(Device.dwWidth) && surfaceHeight == int(Device.dwHeight))
            ? GL_NEAREST : GL_LINEAR);
#else
    glBlitFramebuffer(
        0, 0, Device.dwWidth, Device.dwHeight,
        0, 0, Device.dwWidth, Device.dwHeight,
        GL_COLOR_BUFFER_BIT, GL_NEAREST);
#endif
#endif

#if defined(XR_PLATFORM_ANDROID)
    // The frame has been copied to the screen, so nothing in the render target
    // it came from is wanted any more -- neither the colour, which is redrawn
    // from scratch next frame, nor the depth, which is cleared before it.
    //
    // On a tile-based GPU that matters more than it sounds. The chip works on
    // one tile of the screen at a time in fast on-chip memory, and at the end
    // of a pass it writes that tile out to main memory in case someone reads
    // it later. Saying outright that no one will lets it skip the write for
    // every tile of every attachment. At 2560x1600 with a deferred renderer
    // that is tens of megabytes of traffic a frame that buys nothing.
    {
        static const GLenum discard[] = { GL_COLOR_ATTACHMENT0, GL_DEPTH_STENCIL_ATTACHMENT };
        glBindFramebuffer(GL_FRAMEBUFFER, readFB);
        glInvalidateFramebuffer(GL_FRAMEBUFFER, 2, discard);
    }
#endif

    SDL_ClearError();
    SDL_GL_SwapWindow(m_window);

#if defined(XR_PLATFORM_ANDROID)
    {
        cpcstr swapError = SDL_GetError();
        if (swapError && swapError[0])
        {
            const EGLDisplay dpy = eglGetCurrentDisplay();
            const EGLSurface draw = eglGetCurrentSurface(EGL_DRAW);
            EGLint sw = -1, sh = -1;
            if (dpy != EGL_NO_DISPLAY && draw != EGL_NO_SURFACE)
            {
                eglQuerySurface(dpy, draw, EGL_WIDTH, &sw);
                eglQuerySurface(dpy, draw, EGL_HEIGHT, &sh);
            }
            Msg("! Android EGL: вывод не удался -- дисплей %s, поверхность %s, "
                "размер %dx%d, ошибка egl 0x%04x, sdl [%s]",
                dpy == EGL_NO_DISPLAY ? "нет" : "есть",
                draw == EGL_NO_SURFACE ? "нет" : "есть",
                sw, sh, u32(eglGetError()), swapError);
        }
    }
#endif

    CurrentBackBuffer = (CurrentBackBuffer + 1) % BackBufferCount;

#if defined(XR_PLATFORM_ANDROID)
    prevEnd = CPU::QPC();
    sumPresent += prevEnd - frameStart;
    {
        const u64 cpuEnd = thread_cpu_ns();
        sumPresentCpu += cpuEnd - cpuStart;
        sumFrameCpu += cpuEnd - cpuStart;
        cpuPrevEnd = cpuEnd;
    }
    ++frames;
    // Раз в 30 кадров, а не в 300: на трёх кадрах в секунду отчёт раз в
    // полторы минуты означал один замер на прогон, и среднее считать было не
    // из чего.
    if (frames - lastReport >= 30)
    {
        const double freq = double(CPU::qpc_freq) / 1000.0; // тиков в миллисекунде
        const double n = double(frames - lastReport);
        Msg("* Android: кадр %.1f мс (%.0f к/с) | вывод %.1f мс | ожидание видеочипа: "
            "синхронизация %.1f мс, occlusion %.1f мс | вызовов %u, полигонов %u, деталей %u | %ux%u",
            double(sumFrame) / n / freq, 1000.0 * n * freq / double(sumFrame ? sumFrame : 1),
            double(sumPresent) / n / freq,
            RImplementation.BasicStats.WaitS.result,
            RImplementation.BasicStats.Wait.result,
            RCache.stat.render.calls, RCache.stat.render.polys, RImplementation.BasicStats.DetailCount,
            Device.dwWidth, Device.dwHeight);
        // Температура в каждом отчёте: горячий планшет отдаёт кадр на
        // четверть хуже холодного при тех же настройках, и без этой
        // подписи два замера подряд сравнивают нагрев, а не правку.
        Msg("* Android:   кристалл %d °C | счёт потока: кадр %.1f мс, вывод %.1f мс",
            android_soc_temp(), double(sumFrameCpu) / n / 1e6, double(sumPresentCpu) / n / 1e6);
        sumFrameCpu = 0;
        sumPresentCpu = 0;
        Msg("* Android:   буфер %u | перепривязок %u | программ %u | констант %u",
            RCache.stat.gl_fbo_binds, RCache.stat.gl_attachments,
            RCache.stat.gl_programs, g_gl_uniform_calls / 30);
        g_gl_uniform_calls = 0;

        lastReport = frames;
        sumFrame = 0;
        sumPresent = 0;

        // Команды, положенные рядом с игровыми данными, применяются на
        // ходу -- так два варианта настроек можно чередовать внутри
        // одного прогона, при одной и той же температуре.
        android_poll_console();
    }
#endif
}

DeviceState CHW::GetDeviceState() const
{
    //  TODO: OGL: Implement GetDeviceState
    return DeviceState::Normal;
}

std::pair<u32, u32> CHW::GetSurfaceSize()
{
    return
    {
        psDeviceMode.Width,
        psDeviceMode.Height
    };
}

bool CHW::ThisInstanceIsGlobal() const
{
    return this == &HW;
}

void CHW::BeginPixEvent(pcstr name) const
{
    if (glPushDebugGroup)
        glPushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, name);
}

void CHW::EndPixEvent() const
{
    if (glPushDebugGroup)
        glPopDebugGroup();
}
} // namespace xray::render::RENDER_NAMESPACE
