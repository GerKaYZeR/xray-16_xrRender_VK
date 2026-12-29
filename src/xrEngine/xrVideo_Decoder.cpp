#include "stdafx.h"
#include "xrVideo_Decoder.h"

void CVideoDecoder::StartWorker()
{
    for (auto& frame : m_own)
    {
        frame.resize(size_t(m_width) * m_height);
        m_slots.push_back({ frame.data() });
    }
    m_worker = std::thread([this]
    {
        xrDebug::OnThreadSpawn();
        Worker();
    });
}

void CVideoDecoder::StopWorker()
{
    if (!m_worker.joinable())
        return;
    {
        std::scoped_lock guard(m_lock);
        m_quit = true;
    }
    m_wake.notify_all();
    m_worker.join();
}

int CVideoDecoder::AcquireSlot(u32*& pixels, u32& generation)
{
    std::scoped_lock guard(m_lock);
    generation = m_generation;
    for (int i = 0; i < int(m_slots.size()); ++i)
    {
        const slot& s = m_slots[i];
        if (i != m_shown && (!s.taken || s.taken_frame + SLOT_DELAY <= m_frame))
        {
            pixels = s.pixels;
            m_busy = true;
            return i;
        }
    }
    pixels = nullptr;
    return -1;
}

void CVideoDecoder::PublishSlot(int index, u32 generation, bool written)
{
    {
        std::scoped_lock guard(m_lock);
        m_busy = false;
        if (written && generation == m_generation)
        {
            m_slots[index].taken = false;
            m_shown = index;
            m_fresh = true;
        }
    }
    m_wake.notify_all();
}

void CVideoDecoder::SetTarget(u32 time_ms, u64 frame)
{
    {
        std::scoped_lock guard(m_lock);
        if (m_target == time_ms && m_frame == frame)
            return;
        m_frame = frame;
        m_target = time_ms;
        m_target_changed = true;
    }
    m_wake.notify_all();
}

void CVideoDecoder::SetFrameMemory(void* const* slots, u32 count)
{
    std::unique_lock guard(m_lock);
    // Прежнюю память могут освободить сразу после возврата: дождаться конца записи в неё.
    m_wake.wait(guard, [this] { return !m_busy; });
    m_slots.clear();
    for (u32 i = 0; i < count; ++i)
        m_slots.push_back({ static_cast<u32*>(slots[i]) });
    ++m_generation; // кадр, который сейчас переводится в старый слот, не публикуем
    m_shown = -1;
    m_fresh = false;
}

int CVideoDecoder::TakeFresh(u64 frame)
{
    std::scoped_lock guard(m_lock);
    if (!m_fresh || m_shown < 0)
        return -1;
    m_fresh = false;
    slot& s = m_slots[m_shown];
    s.taken = true;
    s.taken_frame = frame;
    return m_shown;
}

bool CVideoDecoder::HasFresh()
{
    std::scoped_lock guard(m_lock);
    return m_fresh;
}

void CVideoDecoder::Rewind()
{
    std::unique_lock guard(m_lock);
    if (!m_worker.joinable())
        return;
    m_rewind = true;
    m_target = 0;
    m_fresh = false;
    ++m_generation; // кадр, который переводится сейчас, -- ещё с прежнего места
    m_wake.notify_all();
    if (m_rewind_waits)
        m_wake.wait(guard, [this] { return !m_rewind || m_quit; });
}
