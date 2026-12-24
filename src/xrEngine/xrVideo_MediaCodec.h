#pragma once

#if defined(XR_PLATFORM_ANDROID)
#include <thread>
#include <mutex>
#include <condition_variable>

struct AMediaExtractor;
struct AMediaCodec;

// Ролик mp4 (H.264/H.265) через аппаратный декодер Android.
//
// Theora разбирается процессором: кадр 1920x1088 стоил 8..25 мс, и заставка
// шла рывками. MediaCodec разбирает кадр на видеоблоке. Декодер живёт в своём
// потоке: поток кадра только говорит, какое время ролика нужно, и забирает
// готовые пиксели. Перевод из NV12 в пиксели текстуры -- тоже в потоке
// декодера, на NEON.
class CVideoMediaCodec
{
public:
    ~CVideoMediaCodec();

    // yuv_packed: пиксели для шейдера yuv2rgb (Y, U, V в каналах R, G, B), как
    // отдаёт CTheoraSurface, если видеокарта переводит цвет сама.
    bool Load(pcstr path, bool yuv_packed);
    // Только размер кадра -- из заголовка, декодер не создаётся.
    static bool ProbeSize(pcstr path, u32& width, u32& height);

    u32 Width() const { return m_width; }
    u32 Height() const { return m_height; }
    u32 DurationMs() const { return m_duration_ms; }

    // Нужен кадр на это время ролика (мс от начала); frame -- номер кадра рендера.
    void SetTarget(u32 time_ms, u64 frame);

    // Память под кадры снаружи -- отображённый буфер видеочипа: декодер пишет
    // точки прямо туда, и потоку кадра остаётся только команда копирования.
    // count слотов по Width()*Height() точек.
    void SetFrameMemory(void* const* slots, u32 count);
    // Слот со свежим кадром (и он отдан на копирование в кадре frame) или -1.
    int TakeFresh(u64 frame);
    // Есть кадр, ещё не отданный на показ.
    bool HasFresh();
    // Отдаёт последний кадр (B, G, R, A построчно, без зазоров) -- под замком.
    template <typename F>
    bool WithFrame(F&& use)
    {
        std::scoped_lock guard(m_lock);
        if (m_shown < 0)
            return false;
        m_fresh = false;
        use(m_slots[m_shown].pixels, m_width, m_height);
        return true;
    }
    // В начало ролика; возвращается, когда декодер уже перемотан.
    void Rewind();

private:
    void Worker();
    void Stop();
    bool FeedInput();
    void ReadOutputFormat();
    void Convert(const u8* src, size_t size, u32* dst) const;

    AMediaExtractor* m_extractor{};
    AMediaCodec* m_codec{};
    int m_fd{ -1 };

    u32 m_width{}, m_height{}, m_duration_ms{};
    bool m_yuv_packed{};

    // Раскладка выхода декодера -- из его формата.
    int m_color_format{};
    u32 m_stride{}, m_slice_height{};
    u32 m_crop_left{}, m_crop_top{};

    std::thread m_worker;
    std::mutex m_lock;
    std::condition_variable m_wake;
    u32 m_target{};
    bool m_target_changed{};
    bool m_rewind{};
    bool m_quit{};
    bool m_input_eos{}, m_output_eos{};

    // Кадр, вынутый из декодера, но ещё не наступивший: ждёт своего времени.
    ssize_t m_pending{ -1 };
    s64 m_pending_us{};
    s32 m_pending_offset{}, m_pending_size{};

    // Слоты под кадры. Слот, отданный на копирование, не трогаем, пока
    // видеочип может его читать: кадров в полёте -- до трёх.
    struct slot
    {
        u32* pixels{};
        u64 taken_frame{};
        bool taken{};
    };
    static constexpr u64 SLOT_DELAY = 4;
    xr_vector<slot> m_slots;
    xr_vector<u32> m_own[2]; // свои слоты, пока внешних нет
    u32 m_generation{};
    u64 m_frame{};
    int m_shown{ -1 };
    bool m_fresh{};
    bool m_busy{}; // декодер сейчас пишет в слот: память слотов менять нельзя
};
#endif
