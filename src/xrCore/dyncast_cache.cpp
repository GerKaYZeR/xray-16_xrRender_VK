// Кэш dynamic_cast (Android).
//
// __dynamic_cast из libc++abi обходит граф наследования при каждом вызове; в профиле ТЧ на Poco это ~4% времени
// главного потока (кроссы IGameObject/ISpatial, переходы luabind::detail::dynamic_cast_<...>, smart_cast без
// специализации). Результат приведения зависит только от тройки (динамический тип объекта, статический тип
// источника, целевой тип): смещение от полного объекта до найденного подобъекта (или «нет») постоянно. Поэтому
// первый раз считаем настоящей функцией, дальше берём смещение из таблицы.
//
// Библиотека движка не содержит libc++abi (символ приходит из libSDL2.so), так что собственное определение
// перекрывает его для всех вызовов из libmain.so; настоящая функция берётся через RTLD_NEXT.
#if defined(__ANDROID__)
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <dlfcn.h>

namespace
{
using real_fn = void* (*)(const void*, const void*, const void*, ptrdiff_t);

std::atomic<real_fn> g_real{ nullptr };

real_fn real_dynamic_cast()
{
    real_fn fn = g_real.load(std::memory_order_acquire);
    if (!fn)
    {
        fn = reinterpret_cast<real_fn>(dlsym(RTLD_NEXT, "__dynamic_cast"));
        g_real.store(fn, std::memory_order_release);
    }
    return fn;
}

struct Entry
{
    std::atomic<uint32_t> state; // 0 пусто, 1 пишется, 2 готово (после этого запись не меняется)
    const void* dyn;
    const void* src;
    const void* dst;
    ptrdiff_t delta;
};

constexpr size_t TABLE_SIZE = 8192; // степень двойки; .bss, страницы занимаются по мере использования
constexpr size_t PROBES = 4;
constexpr ptrdiff_t NO_RESULT = PTRDIFF_MIN;
Entry g_table[TABLE_SIZE];

inline size_t slot_of(const void* dyn, const void* src, const void* dst)
{
    uint64_t h = uint64_t(uintptr_t(dyn)) * 0x9E3779B97F4A7C15ull;
    h ^= (uint64_t(uintptr_t(src)) >> 4) * 0xC2B2AE3D27D4EB4Full;
    h ^= (uint64_t(uintptr_t(dst)) >> 4) * 0x165667B19E3779F9ull;
    return size_t(h >> 40) & (TABLE_SIZE - 1);
}
} // namespace

extern "C" __attribute__((visibility("default"))) void* __dynamic_cast(
    const void* p, const void* src, const void* dst, ptrdiff_t hint)
{
    const real_fn real = real_dynamic_cast();
    if (!p)
        return real(p, src, dst, hint);

    // Схема Itanium: перед таблицей виртуальных функций -- type_info и смещение до полного объекта.
    const void* const* vptr = *reinterpret_cast<const void* const* const*>(p);
    const void* dyn = vptr[-1];
    const ptrdiff_t top = reinterpret_cast<ptrdiff_t>(vptr[-2]);
    const char* complete = static_cast<const char*>(p) + top;

    const size_t first = slot_of(dyn, src, dst);
    for (size_t k = 0; k < PROBES; ++k)
    {
        Entry& e = g_table[(first + k) & (TABLE_SIZE - 1)];
        const uint32_t st = e.state.load(std::memory_order_acquire);
        if (st == 0)
            break;
        if (st == 2 && e.dyn == dyn && e.src == src && e.dst == dst)
            return e.delta == NO_RESULT ? nullptr : const_cast<char*>(complete) + e.delta;
    }

    void* r = real(p, src, dst, hint);
    for (size_t k = 0; k < PROBES; ++k)
    {
        Entry& e = g_table[(first + k) & (TABLE_SIZE - 1)];
        uint32_t expected = 0;
        if (e.state.compare_exchange_strong(expected, 1, std::memory_order_acq_rel))
        {
            e.dyn = dyn;
            e.src = src;
            e.dst = dst;
            e.delta = r ? static_cast<char*>(r) - complete : NO_RESULT;
            e.state.store(2, std::memory_order_release);
            break;
        }
    }
    return r;
}
#endif
