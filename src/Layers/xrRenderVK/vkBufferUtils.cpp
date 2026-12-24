#include "stdafx.h"
#include "Layers/xrRender/BufferUtils.h"
#include "vkResources.h"

#include <FlexibleVertexFormat.h>

namespace xray::render::RENDER_NAMESPACE
{
u32 GetFVFVertexSize(u32 FVF)
{
    return static_cast<u32>(::FVF::ComputeVertexSize(FVF));
}

u32 GetDeclVertexSize(const VertexElement* decl, u32 Stream)
{
    return static_cast<u32>(::FVF::ComputeVertexSize(decl, Stream));
}

u32 GetDeclLength(const VertexElement* decl)
{
    return static_cast<u32>(::FVF::GetDeclLength(decl));
}

void ConvertVertexDeclaration(const VertexElement* /*dxdecl*/, SDeclaration* /*decl*/)
{
    // Объявление уже лежит в SDeclaration::dcl_code и в таблице объявлений
    // (vk_decl_create). Формат вершин конвейера строится из него на этапе 3.
}

void SetGLVertexPointer(SDeclaration* /*decl*/)
{
}

// Буферы -- в общей памяти, видимой и процессору, и видеочипу (vkResources.cpp).
// Промежуточная копия в памяти процесса нужна только тем, кто читает данные
// обратно (allowReadBack), как и у GL-рендера.

//-----------------------------------------------------------------------------
VertexStagingBuffer::~VertexStagingBuffer()
{
    Destroy();
}

namespace
{
struct vb_split_entry
{
    VertexBufferHandle rest;
    u32 stride;
};
std::mutex g_vb_split_lock;
std::unordered_map<VertexBufferHandle, vb_split_entry> g_vb_split;
} // namespace

void vb_split_register(VertexBufferHandle pos, VertexBufferHandle rest, u32 restStride)
{
    std::scoped_lock lock(g_vb_split_lock);
    g_vb_split[pos] = { rest, restStride };
}

bool vb_split_lookup(VertexBufferHandle pos, VertexBufferHandle& rest, u32& restStride)
{
    std::scoped_lock lock(g_vb_split_lock);
    const auto it = g_vb_split.find(pos);
    if (it == g_vb_split.end())
        return false;
    rest = it->second.rest;
    restStride = it->second.stride;
    return true;
}

void vb_split_clear()
{
    std::scoped_lock lock(g_vb_split_lock);
    g_vb_split.clear();
}

void VertexStagingBuffer::Create(size_t size, bool allowReadBack /*= false*/)
{
    m_Size = size;
    m_AllowReadBack = allowReadBack;

    m_HostBuffer = xr_alloc<u8>(size);
    AddRef();
}

bool VertexStagingBuffer::IsValid() const
{
    return !!m_DeviceBuffer;
}

void* VertexStagingBuffer::Map(size_t offset /*= 0*/, size_t size /*= 0*/, bool read /*= false*/)
{
#if defined(XR_PLATFORM_ANDROID)
    if (!m_HostBuffer && m_DeviceBuffer && read)
        return const_cast<void*>(vk_buffer_peek(m_DeviceBuffer, offset)); // тот же адрес, что дала бы копия
#endif
    VERIFY2(m_HostBuffer, "Buffer wasn't created or already discarded");
    VERIFY2(!read || m_AllowReadBack, "Can't read from write only buffer");
    VERIFY2((size + offset) <= m_Size, "Map region is too large");
    UNUSED(size, read);

    return static_cast<u8*>(m_HostBuffer) + offset;
}

void VertexStagingBuffer::Unmap(bool doFlush /*= false*/)
{
    if (!doFlush)
        return;

    VERIFY2(!m_DeviceBuffer, "Attempting to upload buffer twice");
    VERIFY(m_HostBuffer && m_Size);

    m_DeviceBuffer = vk_buffer_create(m_HostBuffer, m_Size, false, false);

    if (!m_AllowReadBack)
        DiscardHostBuffer();
}

VertexBufferHandle VertexStagingBuffer::GetBufferHandle() const
{
    return m_DeviceBuffer;
}

void VertexStagingBuffer::Destroy()
{
    DiscardHostBuffer();
    m_Size = 0;

    if (m_DeviceBuffer)
    {
        vk_buffer_destroy(m_DeviceBuffer);
        m_DeviceBuffer = 0;
    }
}

#if defined(XR_PLATFORM_ANDROID)
void VertexStagingBuffer::ReleaseReadBackCopy()
{
    // Буфер уже залит в память, видимую процессору: вторая копия в куче только занимает ОЗУ. Читают её после
    // загрузки понемногу (следы пуль, попадание по костям).
    if (m_DeviceBuffer && m_AllowReadBack)
        DiscardHostBuffer();
}
#endif

void VertexStagingBuffer::DiscardHostBuffer()
{
    if (m_HostBuffer)
        xr_free(m_HostBuffer);
}

size_t VertexStagingBuffer::GetSystemMemoryUsage() const
{
    return m_HostBuffer ? m_Size : 0;
}

size_t VertexStagingBuffer::GetVideoMemoryUsage() const
{
    return vk_buffer_size(m_DeviceBuffer);
}

//-----------------------------------------------------------------------------
IndexStagingBuffer::~IndexStagingBuffer()
{
    Destroy();
}

void IndexStagingBuffer::Create(size_t size, bool allowReadBack /*= false*/, bool /*managed = true*/)
{
    m_Size = size;
    m_AllowReadBack = allowReadBack;

    m_HostBuffer = xr_alloc<u8>(size);
    AddRef();
}

bool IndexStagingBuffer::IsValid() const
{
    return !!m_DeviceBuffer;
}

void* IndexStagingBuffer::Map(size_t offset /*= 0*/, size_t size /*= 0*/, bool read /*= false*/)
{
#if defined(XR_PLATFORM_ANDROID)
    if (!m_HostBuffer && m_DeviceBuffer && read)
        return const_cast<void*>(vk_buffer_peek(m_DeviceBuffer, offset)); // тот же адрес, что дала бы копия
#endif
    VERIFY2(m_HostBuffer, "Buffer wasn't created or already discarded");
    VERIFY2(!read || m_AllowReadBack, "Can't read from write only buffer");
    VERIFY2((size + offset) <= m_Size, "Map region is too large");
    UNUSED(size, read);

    return static_cast<u8*>(m_HostBuffer) + offset;
}

void IndexStagingBuffer::Unmap(bool doFlush /*= false*/)
{
    if (!doFlush)
        return;

    VERIFY2(!m_DeviceBuffer, "Attempting to upload buffer twice");
    VERIFY(m_HostBuffer && m_Size);

    m_DeviceBuffer = vk_buffer_create(m_HostBuffer, m_Size, true, false);

    if (!m_AllowReadBack)
        DiscardHostBuffer();
}

IndexBufferHandle IndexStagingBuffer::GetBufferHandle() const
{
    return m_DeviceBuffer;
}

void IndexStagingBuffer::Destroy()
{
    DiscardHostBuffer();
    m_Size = 0;

    if (m_DeviceBuffer)
    {
        vk_buffer_destroy(m_DeviceBuffer);
        m_DeviceBuffer = 0;
    }
}

#if defined(XR_PLATFORM_ANDROID)
void IndexStagingBuffer::ReleaseReadBackCopy()
{
    // Буфер уже залит в память, видимую процессору: вторая копия в куче только занимает ОЗУ. Читают её после
    // загрузки понемногу (следы пуль, попадание по костям).
    if (m_DeviceBuffer && m_AllowReadBack)
        DiscardHostBuffer();
}
#endif

void IndexStagingBuffer::DiscardHostBuffer()
{
    if (m_HostBuffer)
        xr_free(m_HostBuffer);
}

size_t IndexStagingBuffer::GetSystemMemoryUsage() const
{
    return m_HostBuffer ? m_Size : 0;
}

size_t IndexStagingBuffer::GetVideoMemoryUsage() const
{
    return vk_buffer_size(m_DeviceBuffer);
}

//-----------------------------------------------------------------------------
VertexStreamBuffer::~VertexStreamBuffer()
{
    Destroy();
}

void VertexStreamBuffer::Create(size_t size)
{
    m_DeviceBuffer = vk_buffer_create(nullptr, size, false, true);
    AddRef();
}

void VertexStreamBuffer::Destroy()
{
    if (m_DeviceBuffer == 0)
        return;

    vk_buffer_destroy(m_DeviceBuffer);
    m_DeviceBuffer = 0;
}

void* VertexStreamBuffer::Map(size_t offset, size_t size, bool flush /*= false*/)
{
    VERIFY(m_DeviceBuffer);
    return vk_buffer_map(m_DeviceBuffer, offset, size, flush);
}

void VertexStreamBuffer::Unmap()
{
    VERIFY(m_DeviceBuffer);
    vk_buffer_unmap(m_DeviceBuffer);
}

bool VertexStreamBuffer::IsValid() const
{
    return !!m_DeviceBuffer;
}

//-----------------------------------------------------------------------------
IndexStreamBuffer::~IndexStreamBuffer()
{
    Destroy();
}

void IndexStreamBuffer::Create(size_t size)
{
    m_DeviceBuffer = vk_buffer_create(nullptr, size, true, true);
    AddRef();
}

void IndexStreamBuffer::Destroy()
{
    if (m_DeviceBuffer == 0)
        return;

    vk_buffer_destroy(m_DeviceBuffer);
    m_DeviceBuffer = 0;
}

void* IndexStreamBuffer::Map(size_t offset, size_t size, bool flush /*= false*/)
{
    VERIFY(m_DeviceBuffer);
    return vk_buffer_map(m_DeviceBuffer, offset, size, flush);
}

void IndexStreamBuffer::Unmap()
{
    VERIFY(m_DeviceBuffer);
    vk_buffer_unmap(m_DeviceBuffer);
}

bool IndexStreamBuffer::IsValid() const
{
    return !!m_DeviceBuffer;
}
} // namespace xray::render::RENDER_NAMESPACE
