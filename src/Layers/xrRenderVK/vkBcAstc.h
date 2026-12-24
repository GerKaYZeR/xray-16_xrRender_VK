// BC1/BC2/BC3 -> ASTC 4x4 без перекодирования: каждый блок BC перекладывается в блок ASTC с теми же опорными цветами
// и теми же индексами. Цвета опор (565 -> 8 бит) переносятся точно; промежуточные 1/3 и 2/3 BC1 в ASTC -- веса
// 21/64 и 43/64 (отличие не больше 1-2 из 255 при самых далёких опорах), середина трёхцветного блока -- вес 32/64
// (точно). Блок, который так не переложить (трёхцветный BC1 с чёрной точкой среди трёх разных цветов; BC2/BC3 с
// разной альфой внутри блока), -- отказ, текстура тогда распаковывается в RGBA8, как раньше.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <algorithm>
#include <array>

namespace bc_astc
{
using u8 = std::uint8_t;
using u32 = std::uint32_t;

inline int test_mode = 0; // только для проверки, см. block_to_astc

inline void expand565(u32 c, u8 out[4])
{
    const u32 r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = u8((r << 3) | (r >> 2));
    out[1] = u8((g << 2) | (g >> 4));
    out[2] = u8((b << 3) | (b >> 2));
    out[3] = 255;
}

// Запись битов в 128-битный блок.
struct block_bits
{
    u8 b[16]{};
    void put(u32 pos, u32 count, u32 value)
    {
        for (u32 i = 0; i < count; ++i)
            if ((value >> i) & 1)
                b[(pos + i) >> 3] |= u8(1u << ((pos + i) & 7));
    }
    // Поток весов идёт от старшего бита блока вниз.
    void put_rev(u32 pos, u32 count, u32 value)
    {
        for (u32 i = 0; i < count; ++i)
            if ((value >> i) & 1)
            {
                const u32 p = 127 - (pos + i);
                b[p >> 3] |= u8(1u << (p & 7));
            }
    }
};

// Пять тритов -> 8 бит (обращение таблицы декодирования ASTC).
inline const u8* trit_encode_table()
{
    static u8 table[243];
    static bool ready = false;
    if (!ready)
    {
        bool have[243] = {};
        for (u32 T = 0; T < 256; ++T)
        {
            const auto bit = [&](u32 i) { return (T >> i) & 1; };
            u32 C, t0, t1, t2, t3, t4;
            if (((T >> 2) & 7) == 7)
            {
                C = (((T >> 5) & 7) << 2) | (T & 3);
                t4 = 2;
                t3 = 2;
            }
            else
            {
                C = T & 31;
                if (((T >> 5) & 3) == 3)
                {
                    t4 = 2;
                    t3 = bit(7);
                }
                else
                {
                    t4 = bit(7);
                    t3 = (T >> 5) & 3;
                }
            }
            if ((C & 3) == 3)
            {
                t2 = 2;
                t1 = (C >> 4) & 1;
                t0 = (((C >> 3) & 1) << 1) | (((C >> 2) & 1) & ~((C >> 3) & 1) & 1);
            }
            else if (((C >> 2) & 3) == 3)
            {
                t2 = 2;
                t1 = 2;
                t0 = C & 3;
            }
            else
            {
                t2 = (C >> 4) & 1;
                t1 = (C >> 2) & 3;
                t0 = (((C >> 1) & 1) << 1) | ((C & 1) & ~((C >> 1) & 1) & 1);
            }
            const u32 key = t0 + 3 * (t1 + 3 * (t2 + 3 * (t3 + 3 * t4)));
            if (key < 243 && !have[key])
            {
                have[key] = true;
                table[key] = u8(T);
            }
        }
        ready = true;
    }
    return table;
}

// Один блок: опоры e0/e1 (RGBA8), веса 0..levels-1 по 16 пикселям, levels 3 или 4.
inline void pack_block(u8 e0[4], u8 e1[4], u8 w[16], u32 levels, u8 out[16])
{
    const u32 maxw = levels - 1;
    // Порядок опор: сумма RGB второй не меньше первой, иначе декодер включит «сжатие к синему».
    if (u32(e1[0]) + e1[1] + e1[2] < u32(e0[0]) + e0[1] + e0[2])
    {
        u8 t[4];
        memcpy(t, e0, 4);
        memcpy(e0, e1, 4);
        memcpy(e1, t, 4);
        for (int i = 0; i < 16; ++i)
            w[i] = u8(maxw - w[i]);
    }
    const bool alpha = e0[3] != 255 || e1[3] != 255;
    block_bits bb;
    // Режим блока: сетка весов 4x4, без второй плоскости; R = 4 (четыре уровня) или 3 (три, триты).
    bb.put(0, 11, levels == 4 ? 66u : 81u);
    bb.put(11, 2, 0); // один раздел
    bb.put(13, 4, alpha ? 12u : 8u); // LDR RGB(A), прямые опоры
    u32 pos = 17;
    const u32 values = alpha ? 4 : 3;
    for (u32 c = 0; c < values; ++c)
    {
        bb.put(pos, 8, e0[c]);
        bb.put(pos + 8, 8, e1[c]);
        pos += 16;
    }
    if (levels == 4)
    {
        for (u32 i = 0; i < 16; ++i)
            bb.put_rev(2 * i, 2, w[i]);
    }
    else
    {
        const u8* table = trit_encode_table();
        u32 wpos = 0;
        for (u32 g = 0; g < 16; g += 5)
        {
            u32 t[5] = {};
            for (u32 k = 0; k < 5 && g + k < 16; ++k)
                t[k] = w[g + k];
            const u32 T = table[t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])))];
            const u32 n = g + 5 <= 16 ? 8 : (8 * (16 - g) + 4) / 5;
            bb.put_rev(wpos, n, T);
            wpos += n;
        }
    }
    memcpy(out, bb.b, 16);
}

// Разбиение 4x4 на два раздела по номеру seed (функция из спецификации ASTC / astc-encoder, малый блок).
inline u32 hash52(u32 p)
{
    p ^= p >> 15;
    p *= 0xEEDE0891u;
    p ^= p >> 5;
    p += p << 16;
    p ^= p >> 7;
    p ^= p >> 3;
    p ^= p << 6;
    p ^= p >> 17;
    return p;
}
inline u32 partition2_of(u32 seed, u32 x, u32 y)
{
    x <<= 1;
    y <<= 1;
    seed += 1024;
    const u32 rnum = hash52(seed);
    u32 s1 = rnum & 0xF, s2 = (rnum >> 4) & 0xF, s3 = (rnum >> 8) & 0xF, s4 = (rnum >> 12) & 0xF;
    s1 *= s1;
    s2 *= s2;
    s3 *= s3;
    s4 *= s4;
    u32 sh1, sh2;
    if (seed & 1)
    {
        sh1 = (seed & 2) ? 4 : 5;
        sh2 = 5;
    }
    else
    {
        sh1 = 5;
        sh2 = (seed & 2) ? 4 : 5;
    }
    s1 >>= sh1;
    s2 >>= sh2;
    s3 >>= sh1;
    s4 >>= sh2;
    const u32 a = (s1 * x + s2 * y + (rnum >> 14)) & 0x3F;
    const u32 b = (s3 * x + s4 * y + (rnum >> 10)) & 0x3F;
    return a >= b ? 0 : 1;
}
// Маска «пиксель во втором разделе» для каждого из 1024 разбиений.
inline const std::uint16_t* partition2_masks()
{
    static std::uint16_t masks[1024];
    static bool ready = false;
    if (!ready)
    {
        for (u32 s = 0; s < 1024; ++s)
        {
            std::uint16_t m = 0;
            for (u32 i = 0; i < 16; ++i)
                if (partition2_of(s, i & 3, i >> 2))
                    m |= std::uint16_t(1u << i);
            masks[s] = m;
        }
        ready = true;
    }
    return masks;
}

// Веса тритами (три уровня) в поток весов.
inline void put_trit_weights(block_bits& bb, const u8 w[16])
{
    const u8* table = trit_encode_table();
    u32 wpos = 0;
    for (u32 g = 0; g < 16; g += 5)
    {
        u32 t[5] = {};
        for (u32 k = 0; k < 5 && g + k < 16; ++k)
            t[k] = w[g + k];
        const u32 T = table[t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])))];
        const u32 n = g + 5 <= 16 ? 8 : (8 * (16 - g) + 4) / 5;
        bb.put_rev(wpos, n, T);
        wpos += n;
    }
}

// Трёхцветный блок BC1 с чёрной точкой (alpha -- её альфа: 0 у BC1 с прозрачностью, 255 у непрозрачного) и тремя
// разными цветами: два раздела ASTC, веса 0/½/1. Раздел «линия» -- c0..c1 с серединой (RGB, CEM 8), раздел «чёрный»
// -- только чёрные пиксели (яркость+альфа, CEM 4). Режимы разные: 2 бита режима второго раздела лежат под весами,
// опорам остаётся 71 бит -- 7 бит на значение (128 уровней, отклонение не больше 1 из 255). false -- нет разбиения,
// у которого чёрный раздел совпадает с чёрными пикселями.
inline bool pack_black_block_la(const u8 e0[4], const u8 e1[4], u32 idx, u8 alpha, u8 out[16])
{
    const std::uint16_t* masks = partition2_masks();
    std::uint16_t isBlack = 0;
    for (u32 i = 0; i < 16; ++i)
        if (((idx >> (2 * i)) & 3) == 3)
            isBlack |= std::uint16_t(1u << i);
    const auto uq7 = [](u32 q) { return u32((q << 1) | (q >> 6)); };
    const auto q7 = [&](u8 v)
    {
        u32 best = u32(v) >> 1;
        for (u32 q = best > 0 ? best - 1 : 0; q <= best + 1 && q < 128; ++q)
            if (std::abs(int(uq7(q)) - int(v)) < std::abs(int(uq7(best)) - int(v)))
                best = q;
        return best;
    };
    for (u32 s = 0; s < 1024; ++s)
    {
        u32 blackPart;
        if (masks[s] == isBlack)
            blackPart = 1;
        else if (std::uint16_t(~masks[s]) == isBlack)
            blackPart = 0;
        else
            continue;
        u32 line[2][3];
        for (int c = 0; c < 3; ++c)
        {
            line[0][c] = q7(e0[c]);
            line[1][c] = q7(e1[c]);
        }
        const bool swap = uq7(line[1][0]) + uq7(line[1][1]) + uq7(line[1][2]) <
            uq7(line[0][0]) + uq7(line[0][1]) + uq7(line[0][2]);
        u8 w[16];
        for (u32 i = 0; i < 16; ++i)
        {
            const u32 p = (idx >> (2 * i)) & 3;
            u32 wt = p == 3 ? 0 : p == 0 ? 0 : p == 1 ? 2 : 1;
            if (p != 3 && swap)
                wt = 2 - wt;
            w[i] = u8(wt);
        }
        if (swap)
            for (int c = 0; c < 3; ++c)
            {
                const u32 t = line[0][c];
                line[0][c] = line[1][c];
                line[1][c] = t;
            }
        block_bits bb;
        bb.put(0, 11, 81u); // 4x4, три уровня весов
        bb.put(11, 2, 1); // два раздела
        bb.put(13, 10, s);
        // Режимы разделов: базовый класс 1 (CEM 4..7), у линии +1 (CEM 8), номер внутри класса 0 у обоих.
        const u32 cLine = 1, cBlack = 0;
        const u32 c0 = blackPart == 0 ? cBlack : cLine, c1 = blackPart == 1 ? cBlack : cLine;
        bb.put(23, 6, 2u | (c0 << 2) | (c1 << 3)); // M0 = 0 в битах 4-5; M1 = 0 -- под весами (там нули)
        u32 pos = 29;
        for (u32 part = 0; part < 2; ++part)
        {
            if (part == blackPart)
            {
                const u32 a = q7(alpha);
                bb.put(pos, 7, 0);
                bb.put(pos + 7, 7, 0);
                bb.put(pos + 14, 7, a);
                bb.put(pos + 21, 7, a);
                pos += 28;
            }
            else
                for (int c = 0; c < 3; ++c)
                {
                    bb.put(pos, 7, line[0][c]);
                    bb.put(pos + 7, 7, line[1][c]);
                    pos += 14;
                }
        }
        put_trit_weights(bb, w);
        memcpy(out, bb.b, 16);
        return true;
    }
    return false;
}

// То же для BC1 с прозрачной точкой, когда чёрный раздел не совпал с чёрными пикселями: раздел «чёрный» -- RGBA
// (CEM 12) от прозрачного чёрного до цвета X, линия -- RGB (CEM 8). 14 значений на 71 бит -- 5 бит на значение:
// красный и синий 565 переносятся точно, зелёный и середина -- с отклонением до 4 из 255 (только в таких блоках).
inline bool pack_black_block_rgba(const u8 e0[4], const u8 e1[4], u32 idx, u8 out[16])
{
    const std::uint16_t* masks = partition2_masks();
    std::uint16_t isBlack = 0, isC[3] = {};
    for (u32 i = 0; i < 16; ++i)
    {
        const u32 p = (idx >> (2 * i)) & 3;
        if (p == 3)
            isBlack |= std::uint16_t(1u << i);
        else
            isC[p == 0 ? 0 : p == 1 ? 1 : 2] |= std::uint16_t(1u << i);
    }
    const auto uq5 = [](u32 q) { return u32((q << 3) | (q >> 2)); };
    const auto q5 = [&](u32 v)
    {
        u32 best = v >> 3;
        for (u32 q = best > 0 ? best - 1 : 0; q <= best + 1 && q < 32; ++q)
            if (std::abs(int(uq5(q)) - int(v)) < std::abs(int(uq5(best)) - int(v)))
                best = q;
        return best;
    };
    for (u32 s = 0; s < 1024; ++s)
    {
        for (u32 blackPart = 0; blackPart < 2; ++blackPart)
        {
            const std::uint16_t inBlack = blackPart ? masks[s] : std::uint16_t(~masks[s]);
            if ((isBlack & ~inBlack) != 0)
                continue;
            int x = -1;
            bool ok = true;
            for (int c = 0; c < 3 && ok; ++c)
                if (isC[c] & inBlack)
                {
                    if (x < 0)
                        x = c;
                    else
                        ok = false;
                }
            if (!ok)
                continue;
            u32 line[2][3], blk[2][4];
            for (int c = 0; c < 3; ++c)
            {
                line[0][c] = q5(e0[c]);
                line[1][c] = q5(e1[c]);
                blk[0][c] = 0;
                blk[1][c] = q5(x == 0 ? e0[c] : x == 1 ? e1[c] : x == 2 ? (u32(e0[c]) + e1[c]) / 2 : 0);
            }
            blk[0][3] = 0;
            blk[1][3] = x >= 0 ? 31 : 0;
            const bool swap = uq5(line[1][0]) + uq5(line[1][1]) + uq5(line[1][2]) <
                uq5(line[0][0]) + uq5(line[0][1]) + uq5(line[0][2]);
            u8 w[16];
            for (u32 i = 0; i < 16; ++i)
            {
                const u32 p = (idx >> (2 * i)) & 3;
                u32 wt;
                if (inBlack & (1u << i))
                    wt = p == 3 ? 0 : 2;
                else
                {
                    wt = p == 0 ? 0 : p == 1 ? 2 : 1;
                    if (swap)
                        wt = 2 - wt;
                }
                w[i] = u8(wt);
            }
            if (swap)
                for (int c = 0; c < 3; ++c)
                {
                    const u32 t = line[0][c];
                    line[0][c] = line[1][c];
                    line[1][c] = t;
                }
            block_bits bb;
            bb.put(0, 11, 81u);
            bb.put(11, 2, 1);
            bb.put(13, 10, s);
            // Базовый класс 2 (CEM 8..11): линия +0 (CEM 8), чёрный +1 (CEM 12); номера внутри класса 0.
            const u32 c0 = blackPart == 0 ? 1u : 0u, c1 = blackPart == 1 ? 1u : 0u;
            bb.put(23, 6, 3u | (c0 << 2) | (c1 << 3));
            u32 pos = 29;
            for (u32 part = 0; part < 2; ++part)
            {
                if (part == blackPart)
                    for (int c = 0; c < 4; ++c)
                    {
                        bb.put(pos, 5, blk[0][c]);
                        bb.put(pos + 5, 5, blk[1][c]);
                        pos += 10;
                    }
                else
                    for (int c = 0; c < 3; ++c)
                    {
                        bb.put(pos, 5, line[0][c]);
                        bb.put(pos + 5, 5, line[1][c]);
                        pos += 10;
                    }
            }
            put_trit_weights(bb, w);
            memcpy(out, bb.b, 16);
            return true;
        }
    }
    return false;
}

// Трёхцветный блок BC1 с непрозрачной чёрной точкой и тремя разными цветами: два раздела ASTC, веса 0/½/1 (триты).
// Раздел «линия» -- c0..c1 с серединой, раздел «чёрный» -- чёрный..X (X -- c0, c1 или середина: такие пиксели
// можно отнести и к нему). Опоры при двух разделах -- 6 бит на канал (64 уровня; зелёный 565 переносится точно,
// красный и синий -- с отклонением до 3 из 255), чёрный -- точно. false -- подходящего разбиения нет.
inline bool pack_black_block(const u8 e0[4], const u8 e1[4], u32 idx, u8 out[16])
{
    const std::uint16_t* masks = partition2_masks();
    std::uint16_t isBlack = 0, isC[3] = {}; // c0, c1, середина
    for (u32 i = 0; i < 16; ++i)
    {
        const u32 p = (idx >> (2 * i)) & 3;
        if (p == 3)
            isBlack |= std::uint16_t(1u << i);
        else
            isC[p == 0 ? 0 : p == 1 ? 1 : 2] |= std::uint16_t(1u << i);
    }
    // 6 бит с повторением старших битов -- как распакует декодер.
    const auto uq6 = [](u32 q) { return u8((q << 2) | (q >> 4)); };
    const auto q6 = [&](u8 v)
    {
        u32 best = u32(v) >> 2;
        for (u32 q = best > 0 ? best - 1 : 0; q <= best + 1 && q < 64; ++q)
            if (std::abs(int(uq6(q)) - int(v)) < std::abs(int(uq6(best)) - int(v)))
                best = q;
        return best;
    };
    for (u32 s = 0; s < 1024; ++s)
    {
        for (u32 blackPart = 0; blackPart < 2; ++blackPart)
        {
            const std::uint16_t inBlack = blackPart ? masks[s] : std::uint16_t(~masks[s]);
            if ((isBlack & ~inBlack) != 0)
                continue; // чёрный пиксель попал в раздел линии
            // Цвета, попавшие в чёрный раздел: допустим один -- X.
            int x = -1;
            bool ok = true;
            for (int c = 0; c < 3 && ok; ++c)
                if (isC[c] & inBlack)
                {
                    if (x < 0)
                        x = c;
                    else
                        ok = false;
                }
            if (!ok)
                continue;
            // Значения опор: раздел 0, затем раздел 1; в каждом r0 r1 g0 g1 b0 b1 (6 бит).
            u32 lineQ[2][3], blackQ[2][3];
            for (int c = 0; c < 3; ++c)
            {
                lineQ[0][c] = q6(e0[c]);
                lineQ[1][c] = q6(e1[c]);
                blackQ[0][c] = 0;
                const u8 xv = x == 0 ? e0[c] : x == 1 ? e1[c] : x == 2 ? u8((u32(e0[c]) + e1[c]) / 2) : 0;
                blackQ[1][c] = q6(xv);
            }
            // Порядок опор линии по суммам распакованных значений.
            bool lineSwap = uq6(lineQ[1][0]) + uq6(lineQ[1][1]) + uq6(lineQ[1][2]) <
                u32(uq6(lineQ[0][0])) + uq6(lineQ[0][1]) + uq6(lineQ[0][2]);
            u8 w[16];
            for (u32 i = 0; i < 16; ++i)
            {
                const u32 p = (idx >> (2 * i)) & 3;
                u32 wt;
                if (inBlack & (1u << i))
                    wt = p == 3 ? 0 : 2; // X -- на конце 1
                else
                {
                    wt = p == 0 ? 0 : p == 1 ? 2 : 1;
                    if (lineSwap)
                        wt = 2 - wt;
                }
                w[i] = u8(wt);
            }
            if (lineSwap)
                for (int c = 0; c < 3; ++c)
                {
                    const u32 t = lineQ[0][c];
                    lineQ[0][c] = lineQ[1][c];
                    lineQ[1][c] = t;
                }
            block_bits bb;
            bb.put(0, 11, 81u); // 4x4, три уровня весов
            bb.put(11, 2, 1); // два раздела
            bb.put(13, 10, s);
            bb.put(23, 6, 8u << 2); // общий CEM 8 для обоих разделов
            u32 pos = 29;
            for (u32 part = 0; part < 2; ++part)
            {
                const u32 (*q)[3] = (part == blackPart) ? blackQ : lineQ;
                for (int c = 0; c < 3; ++c)
                {
                    bb.put(pos, 6, q[0][c]);
                    bb.put(pos + 6, 6, q[1][c]);
                    pos += 12;
                }
            }
            const u8* table = trit_encode_table();
            u32 wpos = 0;
            for (u32 g = 0; g < 16; g += 5)
            {
                u32 t[5] = {};
                for (u32 k = 0; k < 5 && g + k < 16; ++k)
                    t[k] = w[g + k];
                const u32 T = table[t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])))];
                const u32 n = g + 5 <= 16 ? 8 : (8 * (16 - g) + 4) / 5;
                bb.put_rev(wpos, n, T);
                wpos += n;
            }
            memcpy(out, bb.b, 16);
            return true;
        }
    }
    return false;
}

// Допустимое отклонение BC3 с разной альфой внутри блока (карты нормалей с глянцем в альфе, листва), из 255.
// 0 -- такие блоки не перекладываются (текстура распаковывается в RGBA8). По умолчанию 24 (см. vkTexture.cpp,
// debug.xray.astc_bc3). Цвет переносится с отклонением до 8, альфа -- до порога.
inline thread_local int bc3_threshold = 24; // свой у каждого потока: текстуры грузятся параллельно

// 48 уровней опор ASTC (трит + 4 бита): значение 0..255 по индексу v = трит*16 + 4 бита (разжатие по спецификации).
inline const u8* unq48()
{
    static const auto table = []
    {
        std::array<u8, 48> t{};
        for (u32 v = 0; v < 48; ++v)
        {
            const u32 D = v >> 4, m = v & 15;
            const u32 a = m & 1, b = (m >> 3) & 1, c = (m >> 2) & 1, d = (m >> 1) & 1; // порядок битов сверен с эталоном ARM
            const u32 A = a ? 0x1FFu : 0u;
            const u32 B = (b << 8) | (c << 7) | (d << 6) | (b << 2) | (c << 1) | d;
            u32 T = D * 23 + B;
            T ^= A;
            T = (A & 0x80) | (T >> 2);
            t[v] = u8(T);
        }
        return t;
    }();
    return table.data();
}
// Ближайший индекс 48 уровней к значению 0..255.
inline u8 q48_nearest(int v)
{
    static const auto lut = []
    {
        std::array<u8, 256> l{};
        const u8* t = unq48();
        for (int x = 0; x < 256; ++x)
        {
            int best = 0;
            for (int i = 1; i < 48; ++i)
                if (std::abs(int(t[i]) - x) < std::abs(int(t[best]) - x))
                    best = i;
            l[x] = u8(best);
        }
        return l;
    }();
    return lut[v < 0 ? 0 : v > 255 ? 255 : v];
}

// BC3 -> ASTC 4x4 с двумя плоскостями весов (2 бита каждая): плоскость 0 -- цвет (4 уровня BC3 как есть), плоскость 1 -- альфа
// (8 уровней BC3 сжимаются до 4, опоры подбираются заново). Опоры RGBA по 48 уровней (45 бит), режим блока 1090, CEM 12,
// выбор плоскости (альфа = 3) в битах 62-63. false -- блок не укладывается в порог bc3_threshold.
inline bool pack_bc3_dual(const u8* in, u8 out[16])
{
    if (bc3_threshold <= 0)
        return false;
    // Точная альфа BC3.
    const int a0 = in[0], a1 = in[1];
    int lv[8];
    lv[0] = a0;
    lv[1] = a1;
    if (a0 > a1)
        for (int i = 1; i < 7; ++i)
            lv[1 + i] = ((7 - i) * a0 + i * a1) / 7;
    else
    {
        for (int i = 1; i < 5; ++i)
            lv[1 + i] = ((5 - i) * a0 + i * a1) / 5;
        lv[6] = 0;
        lv[7] = 255;
    }
    std::uint64_t abits = 0;
    for (int i = 0; i < 6; ++i)
        abits |= std::uint64_t(in[2 + i]) << (8 * i);
    int A[16], lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i)
    {
        A[i] = lv[(abits >> (3 * i)) & 7];
        lo = std::min(lo, A[i]);
        hi = std::max(hi, A[i]);
    }
    // Цвет BC3.
    const u8* color = in + 8;
    u8 p0[4], p1[4];
    expand565(u32(color[0]) | (u32(color[1]) << 8), p0);
    expand565(u32(color[2]) | (u32(color[3]) << 8), p1);
    const u32 cidx = u32(color[4]) | (u32(color[5]) << 8) | (u32(color[6]) << 16) | (u32(color[7]) << 24);
    int pal[4][3];
    for (int c = 0; c < 3; ++c)
    {
        pal[0][c] = p0[c];
        pal[1][c] = p1[c];
        pal[2][c] = (2 * p0[c] + p1[c]) / 3;
        pal[3][c] = (p0[c] + 2 * p1[c]) / 3;
    }
    const u8* uq = unq48();
    static const int W4[4] = { 0, 21, 43, 64 };
    const auto mix = [](int e0, int e1, int w)
    {
        const int c0 = e0 * 257, c1 = e1 * 257;
        return ((c0 * (64 - w) + c1 * w + 32) >> 6) >> 8;
    };
    // Альфа: опоры от min/max, до трёх уточнений по методу наименьших квадратов, всё в 48 уровнях.
    u8 qa0 = q48_nearest(lo), qa1 = q48_nearest(hi);
    u8 aw[16];
    for (int it = 0; it < 3; ++it)
    {
        const int e0 = uq[qa0], e1 = uq[qa1];
        double s = 0, u = 0, v = 0, bx = 0, by = 0;
        for (int i = 0; i < 16; ++i)
        {
            int best = 0, bd = 1 << 30;
            for (int k = 0; k < 4; ++k)
            {
                const int d = std::abs(mix(e0, e1, W4[k]) - A[i]);
                if (d < bd)
                {
                    bd = d;
                    best = k;
                }
            }
            aw[i] = u8(best);
            const double w = W4[best] / 64.0;
            s += (1 - w) * (1 - w);
            u += (1 - w) * w;
            v += w * w;
            bx += (1 - w) * A[i];
            by += w * A[i];
        }
        const double det = s * v - u * u;
        if (it == 2 || lo == hi || std::fabs(det) < 1e-9)
            break;
        const double n0 = (bx * v - by * u) / det, n1 = (by * s - bx * u) / det;
        const u8 q0 = q48_nearest(int(std::lround(n0))), q1 = q48_nearest(int(std::lround(n1)));
        if (q0 == qa0 && q1 == qa1)
            break;
        qa0 = q0;
        qa1 = q1;
    }
    int amax = 0;
    for (int i = 0; i < 16; ++i)
        amax = std::max(amax, std::abs(mix(uq[qa0], uq[qa1], W4[aw[i]]) - A[i]));
    if (amax > bc3_threshold)
        return false;
    // Цвет: опоры 565 -> 48 уровней, веса 0, 1/3, 2/3, 1 -> 0, 21, 43, 64.
    u8 q0[3], q1[3];
    for (int c = 0; c < 3; ++c)
    {
        q0[c] = q48_nearest(p0[c]);
        q1[c] = q48_nearest(p1[c]);
    }
    static const u8 map4[4] = { 0, 3, 1, 2 };
    u8 cw[16];
    for (int i = 0; i < 16; ++i)
        cw[i] = map4[(cidx >> (2 * i)) & 3];
    // Порядок опор: сумма RGB второй не меньше первой (иначе декодер включит «сжатие к синему»).
    if (uq[q1[0]] + uq[q1[1]] + uq[q1[2]] < uq[q0[0]] + uq[q0[1]] + uq[q0[2]])
    {
        for (int c = 0; c < 3; ++c)
            std::swap(q0[c], q1[c]);
        for (int i = 0; i < 16; ++i)
            cw[i] = u8(3 - cw[i]);
    }
    // Проверка цвета против точного BC3.
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 3; ++c)
            if (std::abs(mix(uq[q0[c]], uq[q1[c]], W4[cw[i]]) - pal[(cidx >> (2 * i)) & 3][c]) > 8)
                return false;
    block_bits bb;
    bb.put(0, 11, 1090u); // 4x4, 2 бита весов, две плоскости
    bb.put(11, 2, 0); // один раздел
    bb.put(13, 4, 12u); // CEM 12: RGBA, прямые опоры
    const u8 vals[8] = { q0[0], q1[0], q0[1], q1[1], q0[2], q1[2], qa0, qa1 };
    const u8* table = trit_encode_table();
    u32 pos = 17;
    for (u32 g = 0; g < 8; g += 5)
    {
        const u32 cnt = std::min(5u, 8u - g);
        u32 t[5] = {}, m[5] = {};
        for (u32 k = 0; k < cnt; ++k)
        {
            t[k] = vals[g + k] >> 4;
            m[k] = vals[g + k] & 15;
        }
        const u32 T = table[t[0] + 3 * (t[1] + 3 * (t[2] + 3 * (t[3] + 3 * t[4])))];
        // m0, T[1:0], m1, T[3:2], m2, T[4], m3, T[6:5], m4, T[7]
        bb.put(pos, 4, m[0]);
        pos += 4;
        bb.put(pos, 2, T & 3);
        pos += 2;
        if (cnt > 1)
        {
            bb.put(pos, 4, m[1]);
            pos += 4;
            bb.put(pos, 2, (T >> 2) & 3);
            pos += 2;
        }
        if (cnt > 2)
        {
            bb.put(pos, 4, m[2]);
            pos += 4;
            bb.put(pos, 1, (T >> 4) & 1);
            pos += 1;
        }
        if (cnt > 3)
        {
            bb.put(pos, 4, m[3]);
            pos += 4;
            bb.put(pos, 2, (T >> 5) & 3);
            pos += 2;
        }
        if (cnt > 4)
        {
            bb.put(pos, 4, m[4]);
            pos += 4;
            bb.put(pos, 1, (T >> 7) & 1);
            pos += 1;
        }
    }
    bb.put(62, 2, 3u); // вторая плоскость -- альфа
    for (u32 i = 0; i < 16; ++i)
    {
        bb.put_rev(2 * (2 * i), 2, cw[i]);
        bb.put_rev(2 * (2 * i + 1), 2, aw[i]);
    }
    memcpy(out, bb.b, 16);
    return true;
}

// kind -- как в vk_bc_decode_level: 1 BC1 с прозрачной точкой, 6 BC1 с непрозрачной чёрной, 2 BC2, 3 BC3.
inline bool block_to_astc(u8 kind, const u8* in, u8 out[16])
{
    const u8* color = (kind == 2 || kind == 3) ? in + 8 : in;
    const bool four = kind == 2 || kind == 3;
    u8 alphaConst = 255;
    if (kind == 2)
    {
        const u32 a0 = in[0] & 15;
        for (int i = 0; i < 16; ++i)
            if (((in[i / 2] >> (4 * (i & 1))) & 15) != a0)
                return false;
        alphaConst = u8(a0 * 17);
    }
    else if (kind == 3)
    {
        // Альфа BC3: значение для всех 16 индексов одно и то же.
        const u32 a0 = in[0], a1 = in[1];
        u8 pal[8];
        pal[0] = u8(a0);
        pal[1] = u8(a1);
        if (a0 > a1)
            for (u32 i = 1; i < 7; ++i)
                pal[1 + i] = u8(((7 - i) * a0 + i * a1) / 7);
        else
        {
            for (u32 i = 1; i < 5; ++i)
                pal[1 + i] = u8(((5 - i) * a0 + i * a1) / 5);
            pal[6] = 0;
            pal[7] = 255;
        }
        std::uint64_t bits = 0;
        for (int i = 0; i < 6; ++i)
            bits |= std::uint64_t(in[2 + i]) << (8 * i);
        const u8 first = pal[bits & 7];
        for (int i = 1; i < 16; ++i)
            if (pal[(bits >> (3 * i)) & 7] != first)
                return pack_bc3_dual(in, out);
        alphaConst = first;
    }
    const u32 c0 = u32(color[0]) | (u32(color[1]) << 8);
    const u32 c1 = u32(color[2]) | (u32(color[3]) << 8);
    const u32 idx = u32(color[4]) | (u32(color[5]) << 8) | (u32(color[6]) << 16) | (u32(color[7]) << 24);
    u8 e0[4], e1[4], w[16];
    expand565(c0, e0);
    expand565(c1, e1);
    e0[3] = e1[3] = alphaConst;
    if (four || c0 > c1)
    {
        static const u8 map4[4] = { 0, 3, 1, 2 };
        for (int i = 0; i < 16; ++i)
            w[i] = map4[(idx >> (2 * i)) & 3];
        pack_block(e0, e1, w, 4, out);
        return true;
    }
    bool used3 = false;
    for (int i = 0; i < 16; ++i)
        used3 |= ((idx >> (2 * i)) & 3) == 3;
    // Проверка двухраздельных блоков на видеочипе (setprop debug.xray.astc_test): обычные трёхцветные блоки идут
    // через путь «чёрного» блока (1 -- RGBA-раздел, 2 -- общий CEM 8), где разбиение найдётся. Ошибка раскладки
    // битов дала бы мусор по всему экрану, а не в редких блоках.
    if (!used3 && test_mode == 1 && pack_black_block_rgba(e0, e1, idx, out))
        return true;
    if (!used3 && test_mode == 2 && pack_black_block(e0, e1, idx, out))
        return true;
    if (!used3)
    {
        static const u8 map3[3] = { 0, 2, 1 };
        for (int i = 0; i < 16; ++i)
            w[i] = map3[(idx >> (2 * i)) & 3];
        pack_block(e0, e1, w, 3, out);
        return true;
    }
    // Трёхцветный блок с чёрной точкой: переложим, только если цветов всего два.
    u8 pal[4][4];
    memcpy(pal[0], e0, 4);
    memcpy(pal[1], e1, 4);
    for (int c = 0; c < 3; ++c)
        pal[2][c] = u8((pal[0][c] + pal[1][c]) / 2);
    pal[2][3] = 255;
    pal[3][0] = pal[3][1] = pal[3][2] = 0;
    pal[3][3] = kind == 6 ? 255 : 0;
    int distinct[2] = { -1, -1 };
    int nd = 0;
    for (int i = 0; i < 16; ++i)
    {
        const int p = int((idx >> (2 * i)) & 3);
        bool known = false;
        for (int k = 0; k < nd; ++k)
            known |= 0 == memcmp(pal[distinct[k]], pal[p], 4);
        if (!known)
        {
            if (nd == 2)
                return pack_black_block_la(e0, e1, idx, kind == 6 ? 255 : 0, out) ||
                    (kind == 6 ? pack_black_block(e0, e1, idx, out) : pack_black_block_rgba(e0, e1, idx, out));
            distinct[nd++] = p;
        }
    }
    if (nd == 1)
        distinct[1] = distinct[0];
    u8 a[4], b[4];
    memcpy(a, pal[distinct[0]], 4);
    memcpy(b, pal[distinct[1]], 4);
    for (int i = 0; i < 16; ++i)
        w[i] = 0 == memcmp(pal[(idx >> (2 * i)) & 3], a, 4) ? 0 : 3;
    pack_block(a, b, w, 4, out);
    return true;
}

// Уровень текстуры: блоки BC подряд -> блоки ASTC 4x4 подряд (то же число блоков). false -- не перекладывается.
inline bool level_to_astc(u8 kind, u32 w, u32 h, const void* src, size_t srcSize, u8* dst)
{
    const u32 bw = (w + 3) / 4, bh = (h + 3) / 4;
    const u32 blockBytes = (kind == 1 || kind == 6) ? 8 : 16;
    if (size_t(bw) * bh * blockBytes > srcSize)
        return false;
    const u8* in = static_cast<const u8*>(src);
    for (size_t i = 0, n = size_t(bw) * bh; i < n; ++i)
        if (!block_to_astc(kind, in + i * blockBytes, dst + i * 16))
            return false;
    return true;
}
} // namespace bc_astc
