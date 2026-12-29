#pragma once

#include <thread>
#include <mutex>
#include <condition_variable>

// Ролик, который разбирается в своём потоке. Поток кадра только говорит, какое время нужно, и забирает готовые точки.
// Разбирают наследники: CVideoMediaCodec -- видеоблоком телефона, CVideoSoftware -- процессором (модуль xrMedia).
class CVideoDecoder
{
public:
    virtual ~CVideoDecoder() = default;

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
    // В начало ролика.
    void Rewind();

protected:
    virtual void Worker() = 0;
    void StartWorker(); // размеры кадра уже известны
    void StopWorker(); // наследник зовёт из своего деструктора

    // Свободный слот под кадр: не показанный и не читаемый видеочипом. -1 -- все заняты.
    int AcquireSlot(u32*& pixels, u32& generation);
    void PublishSlot(int index, u32 generation, bool written);

    u32 m_width{}, m_height{}, m_duration_ms{};
    bool m_yuv_packed{};
    bool m_rewind_waits{ true }; // Rewind возвращается, когда декодер уже перемотан

    std::mutex m_lock;
    std::condition_variable m_wake;
    u32 m_target{};
    bool m_target_changed{};
    bool m_rewind{};
    bool m_quit{};

private:
    std::thread m_worker;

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
