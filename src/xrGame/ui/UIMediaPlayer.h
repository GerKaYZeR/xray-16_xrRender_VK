#pragma once

#include "xrUICore/Static/UIStatic.h"
#include "xrSound/Sound.h"
#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/UISequenceVideoItem.h"
#include "xrScriptEngine/script_space_forward.hpp"

// Проигрыватель для скриптов: окно, в котором идёт ролик со своей звуковой дорожкой, или просто музыка без картинки.
// Кадр вписывается в отведённое место с сохранением пропорций. Звук идёт и тогда, когда окно не на экране.
class CUIMediaPlayer final : public CUIStatic
{
    using inherited = CUIStatic;

    enum State
    {
        Stopped,
        Playing,
        Paused,
    };

    FactoryPtr<IUISequenceVideoItem> m_video;
    ref_sound m_sound;
    Frect m_box{}; // место под картинку; само окно -- кадр внутри него
    Fvector2 m_frame{}; // размер кадра в точках
    State m_state{ Stopped };
    bool m_has_video{};
    bool m_video_started{};
    u32 m_time{}; // мс от начала
    u32 m_last_tick{};
    float m_volume{ 1.f };

    void Fit();
    void StartSound();
    void Tick();

public:
    CUIMediaPlayer() : CUIStatic("Media player") {}
    ~CUIMediaPlayer() override;

    void SetBox(float x, float y, float width, float height);

    // Имя без расширения: ролик ищется в $game_textures$, звук -- в $game_sounds$, а если там нет -- в самом ролике.
    bool Open(pcstr name);
    void Close();

    void Play();
    void Pause();
    void Stop();
    bool Seek(u32 time_ms); // только звук без ролика

    bool IsPlaying();
    bool IsPaused() const { return m_state == Paused; }
    bool HasVideo() const { return m_has_video; }
    bool HasSound() const { return m_sound._handle() != nullptr; }
    u32 Time();
    u32 Length() const { return iFloor(m_sound.get_length_sec() * 1000.f); }
    void SetVolume(float volume);

    void Update() override;
    void Draw() override;

    pcstr GetDebugType() override { return "CUIMediaPlayer"; }

private:
    DECLARE_SCRIPT_REGISTER_FUNCTION(CUIStatic);
};
