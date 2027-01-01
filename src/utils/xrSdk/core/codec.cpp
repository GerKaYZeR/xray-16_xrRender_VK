#include "codec.h"

#include <algorithm>
#include <array>

namespace xrsdk::codec
{
namespace
{
// Возвращает, сколько распаковано. done -- поток дошёл до своего конца без ошибок.
size_t lzo_run(const u8* ip, const u8* const ie, u8* const out, size_t size, bool& done)
{
    done = false;
    size_t op = 0;
    unsigned state = 0; // сколько литералов оставила прошлая команда: 0..3, 4 -- был длинный ряд
    const auto more = [&](size_t& len, size_t base) -> bool // длина, не влезшая в команду: нули по 255 и остаток
    {
        while (ip < ie && !*ip)
        {
            len += 255;
            ++ip;
        }
        if (ip >= ie)
            return false;
        len += base + *ip++;
        return true;
    };
    const auto literals = [&](size_t len) -> bool
    {
        const size_t n = std::min({ len, size_t(ie - ip), size - op });
        std::memcpy(out + op, ip, n);
        op += n;
        ip += n;
        return n == len;
    };
    if (ip < ie && *ip > 17)
    {
        const size_t len = *ip++ - 17u;
        if (!literals(len))
            return op;
        state = len < 4 ? unsigned(len) : 4;
    }
    while (ip < ie)
    {
        const unsigned t = *ip++;
        size_t len = 0, dist = 0;
        unsigned tail = 0;
        if (t < 16)
        {
            if (state == 0)
            {
                len = t;
                if (!t && !more(len, 15))
                    return op;
                if (!literals(len + 3))
                    return op;
                state = 4;
                continue;
            }
            if (ip >= ie)
                return op;
            tail = t & 3;
            dist = (t >> 2) + (size_t(*ip++) << 2) + (state == 4 ? 0x801 : 1);
            len = state == 4 ? 3 : 2;
        }
        else if (t >= 64)
        {
            if (ip >= ie)
                return op;
            tail = t & 3;
            dist = (t >> 2 & 7) + (size_t(*ip++) << 3) + 1;
            len = (t >> 5) + 1;
        }
        else
        {
            const unsigned mask = t >= 32 ? 31 : 7;
            len = t & mask;
            if (!len && !more(len, mask))
                return op;
            len += 2;
            if (ie - ip < 2)
                return op;
            const unsigned v = ip[0] | ip[1] << 8;
            ip += 2;
            tail = v & 3;
            dist = v >> 2;
            if (t >= 32)
                ++dist;
            else
            {
                dist += size_t(t & 8) << 11;
                if (!dist)
                {
                    done = true;
                    return op;
                }
                dist += 0x4000;
            }
        }
        if (dist > op)
            return op;
        for (; len && op < size; --len, ++op)
            out[op] = out[op - dist];
        if (len || !literals(tail))
            return op;
        state = tail;
    }
    return op;
}
} // namespace

bool lzo_unpack(const u8* src, size_t n, bytes& out, size_t size)
{
    out.resize(size);
    bool done = false;
    const size_t got = lzo_run(src, src + n, out.data(), size, done);
    return done && got == size;
}

size_t lzo_unpack_head(const u8* src, size_t n, u8* out, size_t size)
{
    bool done = false;
    return lzo_run(src, src + n, out, size, done);
}

bytes lzo_pack(const u8* src, size_t n)
{
    bytes o;
    o.reserve(n + n / 16 + 64);
    std::vector<u32> table(1 << 15, ~0u);
    const auto hash = [&](size_t i)
    {
        u32 v;
        std::memcpy(&v, src + i, 4);
        return v * 2654435761u >> 17;
    };
    const auto extra = [&](size_t v) // остаток длины: нули по 255 и последний байт 1..255
    {
        for (; v > 255; v -= 255)
            o.push_back(0);
        o.push_back(u8(v));
    };
    size_t from = 0; // начало ещё не записанных литералов
    const auto literals = [&](size_t to)
    {
        const size_t len = to - from;
        if (!len)
            return;
        if (o.empty() && len <= 238)
            o.push_back(u8(17 + len));
        else if (len <= 3)
            o[o.size() - 2] |= u8(len);
        else if (len <= 18)
            o.push_back(u8(len - 3));
        else
        {
            o.push_back(0);
            extra(len - 18);
        }
        o.insert(o.end(), src + from, src + to);
        from = to;
    };
    size_t i = 0;
    while (i + 4 <= n)
    {
        u32& slot = table[hash(i)];
        const size_t at = slot;
        slot = u32(i);
        const size_t dist = i - at;
        if (at == ~0u || dist > 0xBFFF || std::memcmp(src + at, src + i, 4) != 0 || (o.empty() && i == 0))
        {
            i += 1 + ((i - from) >> 6); // в несжимаемом месте шаг растёт
            continue;
        }
        size_t len = 4;
        while (i + len < n && src[at + len] == src[i + len])
            ++len;
        literals(i);
        if (len <= 8 && dist <= 0x800)
        {
            o.push_back(u8((len - 1) << 5 | ((dist - 1) & 7) << 2));
            o.push_back(u8((dist - 1) >> 3));
        }
        else
        {
            size_t d = dist - 1;
            if (dist <= 0x4000)
            {
                o.push_back(u8(len <= 33 ? 32 | (len - 2) : 32));
                if (len > 33)
                    extra(len - 33);
            }
            else
            {
                d = dist - 0x4000;
                const u8 high = u8((d & 0x4000) >> 11);
                o.push_back(u8(len <= 9 ? 16 | high | (len - 2) : 16 | high));
                if (len > 9)
                    extra(len - 9);
            }
            o.push_back(u8((d & 63) << 2));
            o.push_back(u8(d >> 6 & 255));
        }
        for (size_t k = i + 1; k < i + len && k + 4 <= n; k += len > 64 ? 8 : 2)
            table[hash(k)] = u32(k);
        i += len;
        from = i;
    }
    literals(n);
    o.insert(o.end(), { 17, 0, 0 });
    return o;
}

bool lzhuf_unpack(const u8* src, size_t n, bytes& out, size_t limit)
{
    constexpr int ring = 4096, ahead = 60, threshold = 2, chars = 256 - threshold + ahead, nodes = chars * 2 - 1, root = nodes - 1;
    out.clear();
    if (n < 4)
        return false;
    u32 size;
    std::memcpy(&size, src, 4);
    if (!size || size > limit)
        return false;

    // Старшие 6 бит расстояния -- готовый код Хаффмана длиной 3..8: 1, 3, 8, 12, 24 и 16 кодов каждой длины.
    static const auto position = []
    {
        std::array<std::array<u8, 2>, 256> t{};
        static const int count[6] = { 1, 3, 8, 12, 24, 16 };
        int at = 0, code = 0;
        for (int len = 3; len <= 8; ++len)
            for (int k = 0; k < count[len - 3]; ++k, ++code)
                for (int j = 0; j < 1 << (8 - len); ++j)
                    t[size_t(at++)] = { u8(code), u8(len) };
        return t;
    }();

    size_t ip = 4;
    unsigned bits = 0, have = 0;
    const auto fill = [&] { while (have <= 8) { bits |= unsigned(ip < n ? src[ip] : 0) << (8 - have); ++ip; have += 8; } };
    const auto bit = [&] { fill(); const unsigned v = bits >> 15 & 1; bits = bits << 1 & 0xFFFF; --have; return v; };
    const auto byte = [&] { fill(); const unsigned v = bits >> 8 & 255; bits = bits << 8 & 0xFFFF; have -= 8; return v; };

    std::vector<u32> freq(nodes + 1);
    std::vector<int> parent(nodes + chars + 1), son(nodes);
    for (int i = 0; i < chars; ++i)
    {
        freq[i] = 1;
        son[i] = i + nodes;
        parent[i + nodes] = i;
    }
    for (int i = 0, j = chars; j <= root; i += 2, ++j)
    {
        freq[j] = freq[i] + freq[i + 1];
        son[j] = i;
        parent[i] = parent[i + 1] = j;
    }
    freq[nodes] = 0xFFFF;
    parent[root] = 0;

    const auto rebuild = [&]
    {
        int j = 0;
        for (int i = 0; i < nodes; ++i)
            if (son[i] >= nodes)
            {
                freq[j] = (freq[i] + 1) / 2;
                son[j++] = son[i];
            }
        for (int i = 0, k = chars; k < nodes; i += 2, ++k)
        {
            const u32 f = freq[i] + freq[i + 1];
            int at = k;
            while (at > 0 && f < freq[at - 1])
                --at;
            for (int q = k; q > at; --q)
            {
                freq[q] = freq[q - 1];
                son[q] = son[q - 1];
            }
            freq[at] = f;
            son[at] = i;
        }
        for (int i = 0; i < nodes; ++i)
        {
            parent[son[i]] = i;
            if (son[i] < nodes)
                parent[son[i] + 1] = i;
        }
    };
    const auto update = [&](int c)
    {
        if (freq[root] == 0x4000)
            rebuild();
        c = parent[c + nodes];
        do
        {
            const u32 k = ++freq[c];
            int l = c + 1;
            if (k > freq[l])
            {
                while (k > freq[++l]) {}
                --l;
                freq[c] = freq[l];
                freq[l] = k;
                const int a = son[c], b = son[l];
                parent[a] = l;
                if (a < nodes)
                    parent[a + 1] = l;
                son[l] = a;
                parent[b] = c;
                if (b < nodes)
                    parent[b + 1] = c;
                son[c] = b;
                c = l;
            }
        } while ((c = parent[c]) != 0);
    };

    u8 text[ring];
    std::memset(text, 0x20, sizeof text);
    int r = ring - ahead;
    out.reserve(size);
    while (out.size() < size)
    {
        if (ip > n + 16) // вход кончился, а размера всё нет: не тот ключ или обрыв
            return false;
        int c = son[root];
        while (c < nodes)
            c = son[c + int(bit())];
        c -= nodes;
        update(c);
        if (c < 256)
        {
            out.push_back(text[r] = u8(c));
            r = (r + 1) & (ring - 1);
            continue;
        }
        unsigned i = byte();
        const int high = position[i][0] << 6;
        for (int j = position[i][1] - 2; j > 0; --j)
            i = (i << 1) + bit();
        const int from = r - (high | int(i & 63)) - 1, len = c - 255 + threshold;
        for (int k = 0; k < len; ++k)
        {
            const u8 v = text[(from + k) & (ring - 1)];
            out.push_back(v);
            text[r] = v;
            r = (r + 1) & (ring - 1);
        }
    }
    out.resize(size);
    return true;
}

namespace
{
struct Random
{
    u32 seed;
    u32 operator()(u32 range)
    {
        seed = 0x08088405u * seed + 1u;
        return u32(u64(seed) * range >> 32);
    }
};

struct Cipher
{
    std::array<u8, 256> to{}, back{};
    u32 seed = 0;

    explicit Cipher(Key key)
    {
        const bool russian = key == Key::russian;
        seed = russian ? 20031955 : 24031979;
        for (int i = 0; i < 256; ++i)
            to[size_t(i)] = u8(i);
        Random random{ russian ? 20091958u : 6011979u };
        for (int i = 0; i < (russian ? 2048 : 1024); ++i)
        {
            const u32 a = random(256);
            u32 b = random(256);
            while (a == b)
                b = random(256);
            std::swap(to[a], to[b]);
        }
        for (int i = 0; i < 256; ++i)
            back[to[size_t(i)]] = u8(i);
    }
};
} // namespace

void decrypt(bytes& data, Key key)
{
    if (key == Key::none)
        return;
    const Cipher c(key);
    Random random{ c.seed };
    for (u8& v : data)
        v = c.back[v ^ u8(random(256))];
}

void encrypt(bytes& data, Key key)
{
    if (key == Key::none)
        return;
    const Cipher c(key);
    Random random{ c.seed };
    for (u8& v : data)
        v = u8(c.to[v] ^ u8(random(256)));
}
} // namespace xrsdk::codec
