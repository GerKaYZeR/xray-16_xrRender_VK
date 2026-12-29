#pragma once

#if defined(XR_PLATFORM_ANDROID)
#include "xrVideo_Decoder.h"

struct AMediaExtractor;
struct AMediaCodec;

// Ролик mp4 (H.264/H.265) через аппаратный декодер Android.
//
// Theora разбирается процессором: кадр 1920x1088 стоил 8..25 мс, и заставка
// шла рывками. MediaCodec разбирает кадр на видеоблоке. Декодер живёт в своём
// потоке: поток кадра только говорит, какое время ролика нужно, и забирает
// готовые пиксели. Перевод из NV12 в пиксели текстуры -- тоже в потоке
// декодера, на NEON.
class CVideoMediaCodec final : public CVideoDecoder
{
public:
    ~CVideoMediaCodec() override;

    // yuv_packed: пиксели для шейдера yuv2rgb (Y, U, V в каналах R, G, B), как
    // отдаёт CTheoraSurface, если видеокарта переводит цвет сама.
    bool Load(pcstr path, bool yuv_packed);
    // Только размер кадра -- из заголовка, декодер не создаётся.
    static bool ProbeSize(pcstr path, u32& width, u32& height);

private:
    void Worker() override;
    void Stop();
    bool FeedInput();
    void ReadOutputFormat();
    void Convert(const u8* src, size_t size, u32* dst) const;

    AMediaExtractor* m_extractor{};
    AMediaCodec* m_codec{};
    int m_fd{ -1 };

    // Раскладка выхода декодера -- из его формата.
    int m_color_format{};
    u32 m_stride{}, m_slice_height{};
    u32 m_crop_left{}, m_crop_top{};

    bool m_input_eos{}, m_output_eos{};

    // Кадр, вынутый из декодера, но ещё не наступивший: ждёт своего времени.
    ssize_t m_pending{ -1 };
    s64 m_pending_us{};
    s32 m_pending_offset{}, m_pending_size{};
};
#endif
