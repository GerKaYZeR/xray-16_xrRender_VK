#include "pch_script.h"

#include "UIMediaPlayer.h"

#include "xrEngine/xrTheora_Surface.h"
#include "Include/xrRender/UIRender.h"
#include "xrScriptEngine/ScriptExporter.hpp"

CUIMediaPlayer::~CUIMediaPlayer() { Close(); }

void CUIMediaPlayer::SetBox(float x, float y, float width, float height)
{
    m_box.set(x, y, x + width, y + height);
    Fit();
}

void CUIMediaPlayer::Fit()
{
    Frect rect = m_box;
    if (m_has_video && m_frame.x > 0.f && m_frame.y > 0.f && m_box.width() > 0.f && m_box.height() > 0.f)
    {
        // Интерфейс растянут на экран: пропорции считаем в точках экрана.
        const float kx = float(Device.dwWidth) / UI_BASE_WIDTH;
        const float ky = float(Device.dwHeight) / UI_BASE_HEIGHT;
        const float scale = std::min(m_box.width() * kx / m_frame.x, m_box.height() * ky / m_frame.y);
        const float width = m_frame.x * scale / kx;
        const float height = m_frame.y * scale / ky;
        rect.x1 += (m_box.width() - width) / 2;
        rect.y1 += (m_box.height() - height) / 2;
        rect.x2 = rect.x1 + width;
        rect.y2 = rect.y1 + height;
    }
    SetWndRect(rect);
}

bool CUIMediaPlayer::Open(pcstr name)
{
    Close();
    if (!name || !name[0])
        return false;

    string_path path;
    bool theora = false;
    // Запятая в имени текстуры разделяет список текстур шейдера.
    if (strchr(name, ','))
        Msg("! Проигрыватель: в имени ролика не должно быть запятой: %s", name);
    else if (CTheoraSurface::Find(path, name, theora))
    {
        u32 width = 0, height = 0;
        if (theora)
        {
            CTheoraSurface surface;
            if (surface.Load(path) && surface.Valid())
            {
                width = surface.Width(true);
                height = surface.Height(true);
            }
        }
        else if (!CTheoraSurface::FrameSize(path, width, height))
            width = height = 0;

        if (width && height)
        {
            m_has_video = true;
            m_frame.set(float(width), float(height));
            InitTexture(name);
            SetTextureRect(Frect().set(0.f, 0.f, m_frame.x, m_frame.y));
            SetStretchTexture(true);
            TextureOn();
        }
        else
            Msg("! Проигрыватель: ролик не разобран: %s", path);
    }

    if (sound_file_find(path, name))
        m_sound.create(name, st_Effect, sg_Undefined);

    Fit();
    return m_has_video || HasSound();
}

void CUIMediaPlayer::Close()
{
    Stop();
    m_sound.destroy();
    if (m_video->HasTexture())
        m_video->ResetTexture();
    if (m_has_video)
    {
        TextureOff();
        GetShader()->destroy(); // текстура ролика вместе с его декодером
    }
    m_has_video = false;
}

void CUIMediaPlayer::StartSound()
{
    if (!HasSound())
        return;
    m_sound.play_at_pos(nullptr, Fvector().set(0.f, 0.f, 0.f), sm_2D);
    m_sound.set_volume(m_volume);
    if (m_time > 0)
        m_sound.set_time(std::min(m_time / 1000.f, m_sound.get_length_sec()));
}

void CUIMediaPlayer::Play()
{
    if (m_state == Playing || (!m_has_video && !HasSound()))
        return;
    if (m_state == Stopped)
    {
        m_time = 0;
        m_video_started = false;
    }
    m_state = Playing;
    m_last_tick = Device.dwTimeContinual;
    // Ролик ждёт первой отрисовки окна, и звук -- вместе с ним.
    if (!m_has_video || m_video_started)
        StartSound();
}

void CUIMediaPlayer::Pause()
{
    if (m_state != Playing)
        return;
    Tick();
    if (m_state != Playing)
        return;
    m_state = Paused;
    m_sound.stop();
}

void CUIMediaPlayer::Stop()
{
    m_state = Stopped;
    m_sound.stop();
    if (m_video->HasTexture())
        m_video->video_Stop();
    m_video_started = false;
    m_time = 0;
}

bool CUIMediaPlayer::Seek(u32 time_ms)
{
    if (m_has_video || !HasSound() || m_state == Stopped)
        return false;
    m_time = std::min(time_ms, Length());
    if (m_state == Playing)
    {
        m_sound.stop();
        StartSound();
    }
    return true;
}

void CUIMediaPlayer::Tick()
{
    const u32 now = Device.dwTimeContinual;
    const u32 passed = now - m_last_tick;
    m_last_tick = now;
    if (m_state != Playing || (m_has_video && !m_video_started))
        return;

    const bool sound = m_sound._feedback() != nullptr;
    if (sound)
        m_time = std::max(m_time, m_sound._feedback()->play_time()); // пока звук не начался, время у него нулевое
    else
        m_time += passed; // дорожки нет или она короче ролика

    bool video = false;
    if (m_has_video && m_video->HasTexture())
    {
        m_video->video_Sync(m_time);
        video = m_video->video_IsPlaying();
    }
    if (!sound && !video)
        Stop();
}

bool CUIMediaPlayer::IsPlaying()
{
    Tick();
    return m_state == Playing;
}

u32 CUIMediaPlayer::Time()
{
    Tick();
    return m_time;
}

void CUIMediaPlayer::SetVolume(float volume)
{
    m_volume = clampr(volume, 0.f, 1.f);
    m_sound.set_volume(m_volume);
}

void CUIMediaPlayer::Update()
{
    inherited::Update();
    Tick();
}

void CUIMediaPlayer::Draw()
{
    if (m_has_video && !m_video_started && m_state == Playing && GetShader() && GetShader()->inited())
    {
        GEnv.UIRender->SetShader(*GetShader());
        m_video->CaptureTexture();
        m_video->video_Stop();
        m_video->video_Play(FALSE, 0);
        m_video_started = true;
        m_last_tick = Device.dwTimeContinual;
        StartSound();
    }
    // До первого кадра в текстуре пусто или остался последний кадр прошлого показа.
    if (m_has_video && !m_video_started)
        return;
    inherited::Draw();
}

void CUIMediaPlayer::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        class_<CUIMediaPlayer, CUIStatic>("CUIMediaPlayer")
            .def(constructor<>())
            .def("SetBox", &CUIMediaPlayer::SetBox)
            .def("Open", &CUIMediaPlayer::Open)
            .def("Close", &CUIMediaPlayer::Close)
            .def("Play", &CUIMediaPlayer::Play)
            .def("Pause", &CUIMediaPlayer::Pause)
            .def("Stop", &CUIMediaPlayer::Stop)
            .def("Seek", &CUIMediaPlayer::Seek)
            .def("IsPlaying", &CUIMediaPlayer::IsPlaying)
            .def("IsPaused", &CUIMediaPlayer::IsPaused)
            .def("HasVideo", &CUIMediaPlayer::HasVideo)
            .def("HasSound", &CUIMediaPlayer::HasSound)
            .def("Time", &CUIMediaPlayer::Time)
            .def("Length", &CUIMediaPlayer::Length)
            .def("SetVolume", &CUIMediaPlayer::SetVolume)
    ];
}
