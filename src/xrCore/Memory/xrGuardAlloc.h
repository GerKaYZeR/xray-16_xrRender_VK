#pragma once
// Выборочный «электрический забор» для поиска порчи кучи (use-after-free, переполнения, двойное освобождение).
//
// Каждое N-е выделение до страницы попадает на отдельную страницу с защитной страницей рядом (до или после, по
// случайному выбору); при освобождении страница закрывается целиком и держится в карантине. Любое обращение к
// закрытой странице -- SIGSEGV, обработчик печатает вид ошибки и стеки выделения и освобождения.
// Включается свойством debug.xray.guard (значение = N, например 40) или переменной окружения XR_GUARD; по умолчанию
// выключено и стоит одну проверку флага на выделение.
#include <cstddef>

namespace xr_guard
{
extern bool g_enabled;

void init();
// nullptr -- это выделение не выбрано, дальше обычный путь.
void* alloc_sampled(size_t size, size_t alignment) noexcept;
bool owns(const void* p) noexcept;
void release(void* p) noexcept; // только для owns(p)
size_t usable_size(const void* p) noexcept;

inline void* try_alloc(size_t size, size_t alignment = 16) noexcept
{
    return g_enabled ? alloc_sampled(size, alignment) : nullptr;
}
} // namespace xr_guard
