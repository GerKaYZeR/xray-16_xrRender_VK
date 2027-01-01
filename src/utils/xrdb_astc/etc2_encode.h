// Сжатие в ETC2: цвет RGB8 (8 байт на блок 4x4) и прозрачность EAC (ещё 8 байт). Эти форматы читают Adreno, Mali и PowerVR
// (часть OpenGL ES 3.0). Режимы цвета: раздельный, разностный, плоский (плавный переход); T и H не пишутся, и разборщик ниже
// (он нужен для проверки своего результата) их не читает. Медленно: около 0.2 Мпикс/с на поток.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdlib>

namespace etc2
{
inline const int color_table[8][2] = { { 2, 8 }, { 5, 17 }, { 9, 29 }, { 13, 42 }, { 18, 60 }, { 24, 80 }, { 33, 106 }, { 47, 183 } };
inline const int eac_table[16][8] = { { -3, -6, -9, -15, 2, 5, 8, 14 }, { -3, -7, -10, -13, 2, 6, 9, 12 }, { -2, -5, -8, -13, 1, 4, 7, 12 },
    { -2, -4, -6, -13, 1, 3, 5, 12 }, { -3, -6, -8, -12, 2, 5, 7, 11 }, { -3, -7, -9, -11, 2, 6, 8, 10 }, { -4, -7, -8, -11, 3, 6, 7, 10 },
    { -3, -5, -8, -11, 2, 4, 7, 10 }, { -2, -6, -8, -10, 1, 5, 7, 9 }, { -2, -5, -8, -10, 1, 4, 7, 9 }, { -2, -4, -8, -10, 1, 3, 7, 9 },
    { -2, -5, -7, -10, 1, 4, 6, 9 }, { -3, -4, -7, -10, 2, 3, 6, 9 }, { -1, -2, -3, -10, 0, 1, 2, 9 }, { -4, -6, -8, -9, 3, 5, 7, 8 },
    { -3, -5, -7, -9, 2, 4, 6, 8 } };

inline int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
inline void store(std::uint64_t v, std::uint8_t* out)
{
    for (int i = 0; i < 8; ++i)
        out[i] = std::uint8_t(v >> (56 - 8 * i));
}

// a -- 16 значений по строкам. Пустые точки (0) важнее прочих: след на пустом месте виден как край квадрата.
inline void eac_block(const std::uint8_t a[16], std::uint8_t* out)
{
    int mn = 255, mx = 0;
    for (int i = 0; i < 16; ++i)
        mn = std::min<int>(mn, a[i]), mx = std::max<int>(mx, a[i]);
    if (mn == mx) // множитель 0 запрещён: таблица 13, поправка 0
    {
        std::uint64_t v = std::uint64_t(mn) << 56 | std::uint64_t(1) << 52 | std::uint64_t(13) << 48;
        for (int i = 0; i < 16; ++i)
            v |= std::uint64_t(4) << (45 - 3 * i);
        return store(v, out);
    }
    long best = -1;
    std::uint64_t res = 0;
    for (int t = 0; t < 16; ++t)
    {
        const int span = eac_table[t][7] - eac_table[t][3], mid = (mx - mn) / span;
        for (int m = std::max(1, mid - 1); m <= std::min(15, mid + 3); ++m)
        {
            const int c = (mn - eac_table[t][3] * m + mx - eac_table[t][7] * m) / 2;
            for (int b = std::max(0, c - 14); b <= std::min(255, c + 14); ++b)
            {
                int p[8];
                for (int j = 0; j < 8; ++j)
                    p[j] = clamp255(b + eac_table[t][j] * m);
                long e = 0;
                std::uint64_t idx = 0;
                for (int x = 0; x < 4 && (best < 0 || e < best); ++x) // точки -- по столбцам
                    for (int y = 0; y < 4; ++y)
                    {
                        const int s = a[y * 4 + x];
                        int bd = 1 << 20, bj = 0;
                        for (int j = 0; j < 8; ++j)
                            if (const int d = (p[j] - s) * (p[j] - s); d < bd)
                                bd = d, bj = j;
                        e += long(bd) * (s == 0 ? 16 : 1);
                        idx = idx << 3 | unsigned(bj);
                    }
                if (best < 0 || e < best)
                    best = e, res = std::uint64_t(b) << 56 | std::uint64_t(m) << 52 | std::uint64_t(t) << 48 | idx;
            }
        }
    }
    store(res, out);
}

namespace detail
{
struct half { long err; int table; std::uint32_t idx; }; // idx: по два бита на точку, позиции как в формате

inline half fit(const std::uint8_t px[16][4], const int w[16], const int (*list)[2], const int base[3], long limit)
{
    half h{ limit, -1, 0 };
    for (int t = 0; t < 8; ++t)
    {
        long e = 0;
        std::uint32_t idx = 0;
        for (int k = 0; k < 8 && e < h.err; ++k)
        {
            const int x = list[k][0], y = list[k][1], n = y * 4 + x;
            long bd = 1L << 40;
            int bj = 0;
            for (int j = 0; j < 4; ++j)
            {
                const int m = (j & 2 ? -1 : 1) * color_table[t][j & 1];
                long d = 0;
                for (int c = 0; c < 3; ++c)
                {
                    const int q = clamp255(base[c] + m) - px[n][c];
                    d += q * q;
                }
                if (d < bd)
                    bd = d, bj = j;
            }
            e += bd * w[n];
            const int at = x * 4 + y;
            idx |= std::uint32_t(bj & 1) << at | std::uint32_t(bj >> 1) << (16 + at);
        }
        if (e < h.err)
            h = { e, t, idx };
    }
    return h;
}
inline int ex4(int v) { return v << 4 | v; }
inline int ex5(int v) { return v << 3 | v >> 2; }
inline int ex6(int v) { return v << 2 | v >> 4; }
inline int ex7(int v) { return v << 1 | v >> 6; }

inline bool planar(const std::uint8_t px[16][4], const int w[16], long& best, std::uint64_t& res)
{
    // наименьшие квадраты: c = O + x*(H-O)/4 + y*(V-O)/4
    double A[3][3] = {}, B[3][3] = {};
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
        {
            const double f[3] = { 1. - x / 4. - y / 4., x / 4., y / 4. }, k = w[y * 4 + x];
            for (int i = 0; i < 3; ++i)
            {
                for (int j = 0; j < 3; ++j)
                    A[i][j] += k * f[i] * f[j];
                for (int c = 0; c < 3; ++c)
                    B[i][c] += k * f[i] * px[y * 4 + x][c];
            }
        }
    for (int i = 0; i < 3; ++i) // Гаусс; матрица положительная
    {
        const double p = A[i][i];
        if (p < 1e-6)
            return false;
        for (int j = 0; j < 3; ++j)
            A[i][j] /= p, B[i][j] /= p;
        for (int r = 0; r < 3; ++r)
            if (r != i)
            {
                const double q = A[r][i];
                for (int j = 0; j < 3; ++j)
                    A[r][j] -= q * A[i][j], B[r][j] -= q * B[i][j];
            }
    }
    int q[3][3], v[3][3];
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 3; ++c)
        {
            const int top = c == 1 ? 127 : 63;
            q[i][c] = std::clamp(int(B[i][c] * top / 255. + .5), 0, top);
        }
    const auto error = [&]() {
        for (int i = 0; i < 3; ++i)
            for (int c = 0; c < 3; ++c)
                v[i][c] = c == 1 ? ex7(q[i][c]) : ex6(q[i][c]);
        long e = 0;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                for (int c = 0; c < 3; ++c)
                {
                    const int d = clamp255((x * (v[1][c] - v[0][c]) + y * (v[2][c] - v[0][c]) + 4 * v[0][c] + 2) >> 2) - px[y * 4 + x][c];
                    e += long(d) * d * w[y * 4 + x];
                }
        return e;
    };
    long e = error();
    for (int i = 0; i < 3; ++i) // подправить по шагу
        for (int c = 0; c < 3; ++c)
            for (int s = -1; s <= 1; s += 2)
            {
                const int old = q[i][c], n = old + s;
                if (n < 0 || n > (c == 1 ? 127 : 63))
                    continue;
                q[i][c] = n;
                if (const long t = error(); t < e)
                    e = t;
                else
                    q[i][c] = old;
            }
    if (e >= best)
        return false;
    const std::uint64_t ro = q[0][0], go = q[0][1], bo = q[0][2], rh = q[1][0], gh = q[1][1], bh = q[1][2], rv = q[2][0], gv = q[2][1], bv = q[2][2];
    const std::uint64_t bits = ro << 57 | (go >> 6) << 56 | (go & 63) << 49 | (bo >> 5) << 48 | (bo >> 3 & 3) << 43 | (bo & 7) << 39 |
        (rh >> 1) << 34 | std::uint64_t(1) << 33 | (rh & 1) << 32 | gh << 25 | bh << 19 | rv << 13 | gv << 6 | bv;
    // свободные биты: у красного и зелёного сумма без переполнения, у синего -- с ним (признак плоского режима)
    for (unsigned k = 0; k < 64; ++k)
    {
        const std::uint64_t t = bits | std::uint64_t(k & 1) << 63 | std::uint64_t(k >> 1 & 1) << 55 | std::uint64_t(k >> 2 & 7) << 45 |
            std::uint64_t(k >> 5 & 1) << 42;
        const auto sum = [&](int at) { const int d = int(t >> at & 7); return int(t >> (at + 3) & 31) + (d > 3 ? d - 8 : d); };
        const int r = sum(56), g = sum(48), b = sum(40);
        if (r >= 0 && r <= 31 && g >= 0 && g <= 31 && (b < 0 || b > 31))
        {
            best = e;
            res = t;
            return true;
        }
    }
    return false;
}
} // namespace detail

// px -- 16 точек RGBA по строкам, w -- вес точки (у прозрачных меньше).
inline void color_block(const std::uint8_t px[16][4], const int w[16], std::uint8_t* out)
{
    using namespace detail;
    long best = 1L << 50;
    std::uint64_t res = 0;
    for (int flip = 0; flip < 2; ++flip)
    {
        int list[2][8][2], avg[2][3];
        for (int s = 0; s < 2; ++s)
        {
            int n = 0;
            for (int y = 0; y < 4; ++y)
                for (int x = 0; x < 4; ++x)
                    if (((flip ? y : x) >> 1) == s)
                        list[s][n][0] = x, list[s][n++][1] = y;
            for (int c = 0; c < 3; ++c)
            {
                long sum = 0, k = 0;
                for (auto& p : list[s])
                    sum += long(px[p[1] * 4 + p[0]][c]) * w[p[1] * 4 + p[0]], k += w[p[1] * 4 + p[0]];
                avg[s][c] = int((sum + k / 2) / std::max(1L, k));
            }
        }
        for (int diff = 0; diff < 2; ++diff)
        {
            struct cand { half h; int q[3]; } best_half[2][27];
            int count[2] = {};
            const int top = diff ? 31 : 15;
            for (int s = 0; s < 2; ++s)
                for (int k = -1; k <= 1; ++k) // средний цвет и соседи по яркости
                {
                    cand c;
                    int base[3];
                    for (int i = 0; i < 3; ++i)
                    {
                        c.q[i] = std::clamp((avg[s][i] * top + 127) / 255 + k, 0, top);
                        base[i] = diff ? ex5(c.q[i]) : ex4(c.q[i]);
                    }
                    c.h = fit(px, w, list[s], base, 1L << 49);
                    best_half[s][count[s]++] = c;
                }
            for (int i = 0; i < count[0]; ++i)
                for (int j = 0; j < count[1]; ++j)
                {
                    const cand &a = best_half[0][i], &b = best_half[1][j];
                    if (a.h.err + b.h.err >= best)
                        continue;
                    std::uint64_t v = 0;
                    if (diff)
                    {
                        bool ok = true;
                        for (int c = 0; c < 3; ++c)
                        {
                            const int d = b.q[c] - a.q[c];
                            ok &= d >= -4 && d <= 3;
                            v = v << 8 | unsigned(a.q[c] << 3 | (d & 7));
                        }
                        if (!ok)
                            continue;
                    }
                    else
                        for (int c = 0; c < 3; ++c)
                            v = v << 8 | unsigned(a.q[c] << 4 | b.q[c]);
                    v = v << 8 | unsigned(a.h.table << 5 | b.h.table << 2 | diff << 1 | flip);
                    best = a.h.err + b.h.err;
                    res = v << 32 | a.h.idx | b.h.idx;
                }
        }
    }
    planar(px, w, best, res);
    store(res, out);
}

inline std::uint64_t load(const std::uint8_t* in)
{
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i)
        v = v << 8 | in[i];
    return v;
}

inline void eac_decode(const std::uint8_t* in, std::uint8_t a[16])
{
    const std::uint64_t v = load(in);
    const int base = int(v >> 56), mul = int(v >> 52 & 15), table = int(v >> 48 & 15);
    for (int i = 0; i < 16; ++i) // точки -- по столбцам
        a[(i & 3) * 4 + (i >> 2)] = std::uint8_t(clamp255(base + eac_table[table][v >> (45 - 3 * i) & 7] * mul));
}

// false -- режим T или H: такие блоки color_block не пишет.
inline bool color_decode(const std::uint8_t* in, std::uint8_t px[16][4])
{
    using namespace detail;
    const std::uint64_t v = load(in);
    const bool diff = v >> 33 & 1, flip = v >> 32 & 1;
    int base[2][3];
    for (int c = 0; c < 3; ++c)
    {
        const int b = int(v >> (56 - 8 * c) & 255);
        if (!diff)
        {
            base[0][c] = ex4(b >> 4);
            base[1][c] = ex4(b & 15);
            continue;
        }
        const int d = b & 7, second = (b >> 3) + (d > 3 ? d - 8 : d);
        if (second < 0 || second > 31)
        {
            if (c < 2)
                return false;
            const int o[3] = { ex6(int(v >> 57 & 63)), ex7(int((v >> 56 & 1) << 6 | (v >> 49 & 63))),
                ex6(int((v >> 48 & 1) << 5 | (v >> 43 & 3) << 3 | (v >> 39 & 7))) };
            const int h[3] = { ex6(int((v >> 34 & 31) << 1 | (v >> 32 & 1))), ex7(int(v >> 25 & 127)), ex6(int(v >> 19 & 63)) };
            const int w[3] = { ex6(int(v >> 13 & 63)), ex7(int(v >> 6 & 127)), ex6(int(v & 63)) };
            for (int i = 0; i < 16; ++i)
                for (int k = 0; k < 3; ++k)
                    px[i][k] = std::uint8_t(clamp255(((i & 3) * (h[k] - o[k]) + (i >> 2) * (w[k] - o[k]) + 4 * o[k] + 2) >> 2));
            return true;
        }
        base[0][c] = ex5(b >> 3);
        base[1][c] = ex5(second);
    }
    for (int x = 0; x < 4; ++x)
        for (int y = 0; y < 4; ++y)
        {
            const int half = (flip ? y : x) >> 1, at = x * 4 + y, table = int(v >> (half ? 34 : 37) & 7);
            const int m = (v >> (16 + at) & 1 ? -1 : 1) * color_table[table][v >> at & 1];
            for (int c = 0; c < 3; ++c)
                px[y * 4 + x][c] = std::uint8_t(clamp255(base[half][c] + m));
        }
    return true;
}
} // namespace etc2
