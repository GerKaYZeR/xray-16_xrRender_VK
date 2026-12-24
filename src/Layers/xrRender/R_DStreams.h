#pragma once
#include <mutex>

#include "BufferUtils.h"

namespace xray::render::RENDER_NAMESPACE
{
// Поток динамических вершин -- один на все контексты записи.
//
// With parallel recording the same stream is locked from several threads at
// once: each was handed the same position, wrote over the other's vertices and
// drew from an offset that meant nothing. The stream is small and the data
// written through it is small too, so a lock held from Lock to Unlock costs
// less than giving every context its own buffer -- and the threads are busy
// with their own command buffers the rest of the time.
class ECORE_API _VertexStream
{
    std::mutex mUse;
    VertexStreamBuffer pVB;
    u32 mSize{}; // size in bytes
    u32 mPosition{}; // position in bytes
    u32 mDiscardID{}; // ID of discard - usually for caching
#ifdef DEBUG
    u32 dbg_lock{};
#endif

public:
    VertexBufferHandle old_pVB{};

public:
    _VertexStream() = default;
    ~_VertexStream() = default;

    void Create();
    void Destroy();
    void reset_begin();
    void reset_end();

    VertexBufferHandle Buffer() const { return pVB; }
    u32 DiscardID() const { return mDiscardID; }
    void Flush() { mPosition = mSize; }
    void* Lock(u32 vl_Count, u32 Stride, u32& vOffset);
    void Unlock(u32 Count, u32 Stride);
    std::mutex& use_lock() { return mUse; }
    u32 GetSize() const { return mSize; }

private:
    void _clear()
    {
        mSize = 0;
        mPosition = 0;
        mDiscardID = 0;
#ifdef DEBUG
        dbg_lock = 0;
#endif
    }
};

class ECORE_API _IndexStream
{
    std::mutex mUse;
    IndexStreamBuffer pIB;
    u32 mSize{}; // real size (usually mCount, aligned on 512b boundary)
    u32 mPosition{};
    u32 mDiscardID{};

public:
    IndexBufferHandle old_pIB{};

public:
    _IndexStream() = default;
    ~_IndexStream() = default;

    void Create();
    void Destroy();
    void reset_begin();
    void reset_end();

    IndexBufferHandle Buffer() const { return pIB; }
    u32 DiscardID() const { return mDiscardID; }
    void Flush() { mPosition = mSize; }
    u16* Lock(u32 Count, u32& vOffset);
    void Unlock(u32 RealCount);
    u32 GetSize() const { return mSize; }

private:
    void _clear()
    {
        mSize = 0;
        mPosition = 0;
        mDiscardID = 0;
    }
};
} // namespace xray::render::RENDER_NAMESPACE
