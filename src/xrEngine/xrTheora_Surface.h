#ifndef xrTheora_SurfaceH
#define xrTheora_SurfaceH
#pragma once

#ifdef SDL_OUTPUT
#include <SDL.h>
#endif

// refs
class CTheoraStream;
#if defined(XR_PLATFORM_ANDROID)
class CVideoMediaCodec;
#endif

class ENGINE_API CTheoraSurface
{
#ifdef SDL_OUTPUT
    // SDL Video playback structures
    SDL_Surface* sdl_screen;
    SDL_Overlay* sdl_yuv_overlay;
    SDL_Rect sdl_rect;
#endif
    CTheoraStream* m_rgb;
    CTheoraStream* m_alpha;
#if defined(XR_PLATFORM_ANDROID)
    // Ролик mp4 -- вместо Theora, аппаратным декодером.
    CVideoMediaCodec* m_hw{};
#endif

    u32 tm_start;
    u32 tm_play;
    u32 tm_total;
    bool ready;
    bool bShaderYUV2RGB;
    int prefetch;

public:
    bool playing;
    bool looped;

protected:
    void Reset();

#ifdef SDL_OUTPUT
    void open_sdl_video();
    void write_sdl_video();
#endif
public:
    CTheoraSurface();
    virtual ~CTheoraSurface();

    bool Valid();
    bool Load(const char* fname);

    bool Update(u32 _time);
    void DecompressFrame(u32* dst, u32 _width, int& count);

    void Play(bool _looped, u32 _time);
    void Pause(bool _pause) { playing = !_pause; }
    void Stop()
    {
        playing = false;
        Reset();
    }
    bool IsPlaying() { return playing; }
    u32 Width(bool bRealSize);
    u32 Height(bool bRealSize);

#if defined(XR_PLATFORM_ANDROID)
    // Размер кадра ролика mp4, не открывая его для показа. Разметка роликов
    // задаёт вырез в точках старого ogm, а mp4 на его месте -- другого размера.
    static bool Mp4FrameSize(pcstr path, u32& width, u32& height);
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Кадр аппаратного декодера отдаётся как есть, без копии в DecompressFrame:
    // точки B, G, R, A, строки без зазоров. false -- ролик не аппаратный.
    using frame_sink = void (*)(void* context, const void* pixels, u32 width, u32 height);
    bool HardwareFrame(frame_sink sink, void* context);
    bool IsHardware() const { return m_hw != nullptr; }
    // Кадры -- прямо в отображённую память видеочипа (count слотов по кадру).
    void SetFrameMemory(void* const* slots, u32 count);
    // Слот со свежим кадром, отданный на копирование в этом кадре, или -1.
    int TakeFreshSlot();
#endif
};

#endif // xrTheora_SurfaceH
