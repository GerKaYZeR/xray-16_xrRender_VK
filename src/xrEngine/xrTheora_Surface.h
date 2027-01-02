#ifndef xrTheora_SurfaceH
#define xrTheora_SurfaceH
#pragma once

#ifdef SDL_OUTPUT
#include <SDL.h>
#endif

// refs
class CTheoraStream;
class CVideoDecoder;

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
    // Ролик не Theora: видеоблок телефона или модуль xrMedia, разбор в своём потоке.
    CVideoDecoder* m_video{};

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

    // Файл ролика по имени текстуры без расширения. theora -- нашёлся старый ogm.
    static bool Find(string_path& path, pcstr name, bool& theora);
    // Ролик для предметов мира, его делает xrSdk: рядом лежит файл ИМЯ.video. Обычным шейдерам нужны готовые цвета,
    // а перевод из YUV есть только у шейдера заставок. У роликов самих игр такого файла нет.
    static bool PlainColors(pcstr path);
    // Размер кадра такого ролика, не открывая его для показа. Разметка роликов
    // задаёт вырез в точках старого ogm, а новый на его месте -- другого размера.
    static bool FrameSize(pcstr path, u32& width, u32& height);

    // Кадр из потока декодера отдаётся как есть, без копии в DecompressFrame:
    // точки B, G, R, A, строки без зазоров. false -- ролик Theora.
    using frame_sink = void (*)(void* context, const void* pixels, u32 width, u32 height);
    bool HardwareFrame(frame_sink sink, void* context);
    bool IsThreaded() const { return m_video != nullptr; }
    // Кадры -- прямо в отображённую память видеочипа (count слотов по кадру).
    void SetFrameMemory(void* const* slots, u32 count);
    // Слот со свежим кадром, отданный на копирование в этом кадре, или -1.
    int TakeFreshSlot();
};

#endif // xrTheora_SurfaceH
