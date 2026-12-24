#include "stdafx.h"
#pragma hdrstop // huh?
#include "Threading/Lock.hpp"
#include "xr_file_backed.h"

using namespace std;

XRCORE_API smem_container* g_pSharedMemoryContainer = nullptr;

namespace
{
// Записи общей памяти (в основном ключи анимаций, десятки МБ) на Android лежат не в куче, а в кусках по 4 МБ,
// отображённых из удалённых временных файлов: все записи доступны как раньше, но страницы, к которым игра не
// обращается, система может забрать. Кусок освобождается, когда в нём не осталось живых записей. Всё под lock
// контейнера. Не вышло получить кусок -- запись идёт в кучу.
struct smem_segment
{
    u8* base;
    size_t used;
    u32 live;
};
constexpr size_t SEGMENT_SIZE = 4 * 1024 * 1024;
constexpr size_t SEGMENT_MAX_VALUE = SEGMENT_SIZE / 4;
xr_vector<smem_segment> s_segments;

void* value_alloc(size_t size)
{
    const size_t need = (size + 15) & ~size_t(15);
    if (need <= SEGMENT_MAX_VALUE)
    {
        if (s_segments.empty() || s_segments.back().used + need > SEGMENT_SIZE)
        {
            static bool failed = false;
            if (!failed)
            {
                if (void* p = xr_file_backed::segment(SEGMENT_SIZE))
                    s_segments.push_back({ static_cast<u8*>(p), 0, 0 });
                else
                    failed = true;
            }
        }
        if (!s_segments.empty() && s_segments.back().used + need <= SEGMENT_SIZE)
        {
            smem_segment& s = s_segments.back();
            void* p = s.base + s.used;
            s.used += need;
            ++s.live;
            return p;
        }
    }
    return xr_malloc(size);
}

void value_free(void* p)
{
    for (size_t i = 0; i < s_segments.size(); ++i)
    {
        smem_segment& s = s_segments[i];
        if (p < s.base || p >= s.base + SEGMENT_SIZE)
            continue;
        if (--s.live == 0)
        {
            if (i + 1 == s_segments.size())
                s.used = 0; // текущий кусок переиспользуется с начала
            else
            {
                xr_file_backed::release(s.base, SEGMENT_SIZE);
                s_segments.erase(s_segments.begin() + i);
            }
        }
        return;
    }
    xr_free(p);
}
} // namespace

smem_container::smem_container()
#ifdef CONFIG_PROFILE_LOCKS
    : lock(MUTEX_PROFILE_ID(smem_container))
#endif // CONFIG_PROFILE_LOCKS
{
}

smem_container::~smem_container()
{
    clean();
}

smem_value* smem_container::dock(u32 dwCRC, u32 dwLength, void* ptr)
{
    VERIFY(dwCRC && dwLength && ptr);

    ScopeLock scope(&lock);
    smem_value* result = nullptr;

    // записи с тем же CRC и длиной сравниваются побайтово
    const u64 key = make_key(dwCRC, dwLength);
    const auto range = container.equal_range(key);
    for (auto it = range.first; it != range.second; ++it)
    {
        if (0 == memcmp(it->second->value, ptr, dwLength))
        {
            result = it->second;
            break;
        }
    }

    // if not found - create new entry
    if (nullptr == result)
    {
        result = (smem_value*)value_alloc(sizeof(smem_value) + dwLength);
        result->dwReference = 0;
        result->dwCRC = dwCRC;
        result->dwLength = dwLength;
        CopyMemory(result->value, ptr, dwLength);
        container.emplace(key, result);
    }

    // exit
    return result;
}

void smem_container::clean()
{
    ScopeLock scope(&lock);
    for (auto it = container.begin(); it != container.end();)
    {
        if (0 == it->second->dwReference)
        {
            smem_value* v = it->second;
            value_free(v);
            it = container.erase(it);
        }
        else
            ++it;
    }
}

void smem_container::dump()
{
    ScopeLock scope(&lock);
    FILE* F = fopen("x:\\$smem_dump$.txt", "w");
    for (auto& entry : container)
    {
        const smem_value* v = entry.second;
        fprintf(F, "%4u : crc[%6x], %u bytes\n", v->dwReference, v->dwCRC, v->dwLength);
    }
    fclose(F);
}

size_t smem_container::stat_economy() const
{
    ptrdiff_t counter = 0;
    {
        ScopeLock scope(&lock);
        counter -= sizeof(*this);
        counter -= sizeof(cdb::allocator_type);
        constexpr ptrdiff_t node_size = 20; // XXX: refactor
        for (auto& entry : container)
        {
            const smem_value* v = entry.second;
            counter -= 16;
            counter -= node_size;
            counter += ptrdiff_t((ptrdiff_t(v->dwReference) - 1) * ptrdiff_t(v->dwLength));
        }
    }

    return size_t(counter / ptrdiff_t(1024));
}
