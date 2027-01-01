#pragma once

// Широкое дерево для лучей по уровню: узел держит сразу четыре коробки, сжатые до байта на границу, -- 64 байта, одна
// строка кэша, одна проверка вместо трёх узлов двоичного дерева OPCODE. Дети обходятся от ближнего, поэтому дальнее
// отсекается раньше. Двоичное дерево остаётся хозяином данных и отвечает за всё остальное (коробки, пирамиды, «все
// попадания»). Ответ тот же: при равной дальности побеждает треугольник, который двоичный обход встретил бы первым.
namespace CDB
{
struct alignas(16) WIDE_NODE
{
    static constexpr u32 EMPTY = u32(-1), LEAF = 0x80000000u;
    float origin[3];
    float scale[3];
    u8 lo[3][4], hi[3][4]; // границы детей: origin + scale * байт, с запасом наружу
    u32 child[4]; // LEAF + треугольник, номер узла или EMPTY
};
static_assert(sizeof(WIDE_NODE) == 64);

struct WIDE_TREE
{
    WIDE_NODE* nodes{};
    u32* order{}; // каким по счёту треугольник идёт в двоичном обходе
    size_t nodes_mapped{}, order_mapped{}; // сколько байт отображено из файла (0 -- куча)
    u32 count{};

    ~WIDE_TREE();
};

// Широкое дерево бывает только у коллизии уровня, а она одна. Поэтому оно лежит здесь, а не полем в MODEL: раскладку MODEL знает
// вся игра (уровень держит её внутри себя), и от нового поля пересобиралась бы она вся.
struct LEVEL_WIDE
{
    const MODEL* model{};
    WIDE_TREE* tree{};
};
extern LEVEL_WIDE g_level_wide;
inline const WIDE_TREE* wide_of(const MODEL* model) { return g_level_wide.model == model ? g_level_wide.tree : nullptr; }
void wide_drop(const MODEL* model); // модель меняется или уходит
} // namespace CDB
