#pragma once
// 32-битный ARM: чтение и запись по невыровненному адресу.
//
// Движок берёт числа прямо из файлов и сетевых пакетов, адреса там любые. Одиночные ldr и str процессор терпит, а vldr,
// vldm, ldrd, ldm и vld1 с подсказкой выравнивания дают SIGBUS. 64-битная сборка таких отказов не знает, ядро Android
// их не исправляет. Обработчик делает работу команды сам и идёт дальше. Один отказ стоит микросекунды, поэтому места
// считаются: частые (см. align_fix_report в журнале) надо чинить в самом движке.

#if defined(XR_PLATFORM_ANDROID) && defined(__arm__)

#define XR_ALIGN_FIX 1

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <sys/ucontext.h>

namespace xr_align
{
struct Place
{
    uint32_t pc;
    uint32_t count;
};
inline Place g_places[256]{};
inline uint32_t g_total = 0;

inline void count(uint32_t pc)
{
    __atomic_fetch_add(&g_total, 1u, __ATOMIC_RELAXED);
    for (uint32_t i = 0, at = (pc >> 1) * 2654435761u >> 24; i < 16; ++i, at = (at + 1) & 255)
    {
        uint32_t seen = __atomic_load_n(&g_places[at].pc, __ATOMIC_RELAXED);
        if (!seen && __atomic_compare_exchange_n(&g_places[at].pc, &seen, pc, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED))
            seen = pc;
        if (seen == pc)
        {
            __atomic_fetch_add(&g_places[at].count, 1u, __ATOMIC_RELAXED);
            return;
        }
    }
}

// Побайтно и через volatile: иначе компилятор вправе собрать из этого такую же команду, и отказ случится уже здесь.
inline void copy(void* to, const void* from, uint32_t size)
{
    auto* d = static_cast<volatile uint8_t*>(to);
    auto* s = static_cast<const volatile uint8_t*>(from);
    while (size--)
        *d++ = *s++;
}

inline void move(bool load, uint32_t at, void* reg, uint32_t size)
{
    void* mem = reinterpret_cast<void*>(at);
    load ? copy(reg, mem, size) : copy(mem, reg, size);
}

// Регистры VFP/NEON лежат в uc_regspace блоками «метка, размер, данные».
inline uint8_t* vfp_regs(ucontext_t* uc)
{
    auto* p = reinterpret_cast<uint32_t*>(uc->uc_regspace);
    auto* end = p + sizeof(uc->uc_regspace) / 4;
    while (p + 2 < end && p[0] && p[1] >= 8)
    {
        if (p[0] == 0x56465001)
            return reinterpret_cast<uint8_t*>(p + 2);
        p += p[1] / 4;
    }
    return nullptr;
}

// Команда выполнена вместо процессора -- true; незнакомая -- false, дальше обычный разбор вылета.
inline bool fix(ucontext_t* uc)
{
    auto& mc = uc->uc_mcontext;
    auto* r = reinterpret_cast<uint32_t*>(&mc.arm_r0);
    const bool thumb = mc.arm_cpsr & 0x20;
    const uint32_t pc = mc.arm_pc;
    uint32_t op, len = 4;
    if (thumb)
    {
        uint16_t h[2];
        copy(&h[0], reinterpret_cast<void*>(pc), 2);
        if ((h[0] & 0xF800) < 0xE800) // 16-битная
        {
            if ((h[0] & 0xF000) != 0xC000)
                return false;
            const uint32_t rn = h[0] >> 8 & 7;
            const bool load = h[0] & 0x800;
            uint32_t at = r[rn];
            for (uint32_t i = 0; i < 8; ++i)
                if (h[0] >> i & 1)
                {
                    move(load, at, &r[i], 4);
                    at += 4;
                }
            if (!load || !(h[0] >> rn & 1))
                r[rn] = at;
            op = 0;
            len = 2;
        }
        else
        {
            copy(&h[1], reinterpret_cast<void*>(pc + 2), 2);
            op = uint32_t(h[0]) << 16 | h[1];
        }
    }
    else
        copy(&op, reinterpret_cast<void*>(pc), 4);

    const uint32_t rn = op >> 16 & 15;
    const bool load = op >> 20 & 1, wb = op >> 21 & 1, up = op >> 23 & 1, pre = op >> 24 & 1;
    if (len == 2)
        ;
    else if (rn == 15)
        return false;
    else if ((op & 0x0E000E00) == 0x0C000A00 && (op >> 28) != 15) // vldr, vstr, vldm, vstm
    {
        uint8_t* v = vfp_regs(uc);
        const bool dbl = op >> 8 & 1;
        const uint32_t vd = op >> 12 & 15, d = op >> 22 & 1, imm = (op & 255) * 4;
        if (!v)
            return false;
        uint8_t* reg = v + (dbl ? (d << 4 | vd) * 8 : (vd << 1 | d) * 4);
        const uint32_t room = uint32_t(v + 256 - reg);
        if (pre && !wb)
            move(load, up ? r[rn] + imm : r[rn] - imm, reg, dbl ? 8 : 4);
        else if (pre != up)
        {
            const uint32_t size = dbl ? imm & ~7u : imm;
            if (size > room)
                return false;
            move(load, pre ? r[rn] - imm : r[rn], reg, size);
            if (wb)
                r[rn] = pre ? r[rn] - imm : r[rn] + imm;
        }
        else
            return false;
    }
    else if ((op & 0xFF100000) == (thumb ? 0xF9000000u : 0xF4000000u))
    {
        // vld1, vst1. Здесь бит 21 -- загрузка, бит 23 -- одна дорожка.
        uint8_t* v = vfp_regs(uc);
        const bool ld = op >> 21 & 1;
        if (!v)
            return false;
        const uint32_t reg = (op >> 22 & 1) << 4 | (op >> 12 & 15), rm = op & 15;
        uint32_t size;
        if (!up)
        {
            const uint32_t type = op >> 8 & 15;
            const uint32_t n = type == 7 ? 1 : type == 10 ? 2 : type == 6 ? 3 : type == 2 ? 4 : 0;
            if (!n || reg + n > 32)
                return false;
            size = n * 8;
            move(ld, r[rn], v + reg * 8, size);
        }
        else if ((op >> 8 & 3) != 0)
            return false;
        else if ((op >> 10 & 3) != 3)
        {
            const uint32_t lg = op >> 10 & 3;
            size = 1u << lg;
            move(ld, r[rn], v + reg * 8 + ((op >> 4 & 15) >> (lg + 1)) * size, size);
        }
        else
        {
            const uint32_t n = 1 + (op >> 5 & 1);
            size = 1u << (op >> 6 & 3);
            if (!ld || size > 4 || reg + n > 32)
                return false;
            uint8_t one[4];
            copy(one, reinterpret_cast<void*>(r[rn]), size);
            for (uint32_t i = 0; i < n * 8; i += size)
                copy(v + reg * 8 + i, one, size);
        }
        if (rm != 15)
            r[rn] += rm == 13 ? size : r[rm];
    }
    else if (thumb && (op & 0xFE400000) == 0xE8400000 && (pre || wb)) // ldrd, strd
    {
        const uint32_t imm = (op & 255) * 4, moved = up ? r[rn] + imm : r[rn] - imm, at = pre ? moved : r[rn];
        const uint32_t a = op >> 12 & 15, b = op >> 8 & 15;
        if (a > 14 || b > 14)
            return false;
        uint32_t pair[2] = { r[a], r[b] };
        move(load, at, pair, 8);
        if (wb)
            r[rn] = moved;
        if (load)
        {
            r[a] = pair[0];
            r[b] = pair[1];
        }
    }
    else if (thumb && (op & 0xFE400000) == 0xE8000000 && pre != up) // ldm, stm
    {
        if (op >> 15 & 1)
            return false;
        const uint32_t bytes = uint32_t(__builtin_popcount(op & 0xFFFF)) * 4, base = r[rn];
        uint32_t at = pre ? base - bytes : base;
        for (uint32_t i = 0; i < 15; ++i)
            if (op >> i & 1)
            {
                move(load, at, &r[i], 4);
                at += 4;
            }
        if (wb && !(load && (op >> rn & 1)))
            r[rn] = pre ? base - bytes : base + bytes;
    }
    else
        return false;

    count(pc);
    mc.arm_pc = pc + len;
    // Внутри блока IT: условие этой команды отработано, к следующей.
    if (thumb)
    {
        uint32_t it = (mc.arm_cpsr >> 8 & 0xFC) | (mc.arm_cpsr >> 25 & 3);
        if (it)
        {
            it = it & 7 ? (it & 0xE0) | (it << 1 & 0x1F) : 0;
            mc.arm_cpsr = (mc.arm_cpsr & ~0x0600FC00u) | (it & 0xFC) << 8 | (it & 3) << 25;
        }
    }
    return true;
}

inline bool handle(int sig, siginfo_t* info, void* ucv)
{
    return sig == SIGBUS && info && info->si_code == BUS_ADRALN && ucv && fix(static_cast<ucontext_t*>(ucv));
}

// Отказы с прошлого отчёта: всего и самые частые места (адрес в libmain.so, по нему llvm-symbolizer даёт строку).
inline bool report(char* text, size_t size)
{
    static uint32_t was_total = 0, was[256]{};
    const uint32_t total = __atomic_load_n(&g_total, __ATOMIC_RELAXED);
    if (total == was_total)
        return false;
    int used = snprintf(text, size, "%u", total - was_total);
    was_total = total;
    uint32_t now[256];
    for (int i = 0; i < 256; ++i)
    {
        const uint32_t c = __atomic_load_n(&g_places[i].count, __ATOMIC_RELAXED);
        now[i] = c - was[i];
        was[i] = c;
    }
    for (int n = 0; n < 10 && used > 0 && size_t(used) < size; ++n)
    {
        int best = 0;
        for (int i = 1; i < 256; ++i)
            if (now[i] > now[best])
                best = i;
        if (!now[best])
            break;
        Dl_info di{};
        const uint32_t pc = g_places[best].pc;
        const bool known = dladdr(reinterpret_cast<void*>(pc), &di) && di.dli_fbase;
        used += snprintf(text + used, size - used, "%s %x x%u", n ? "," : " |", known ? pc - uint32_t(di.dli_fbase) : pc, now[best]);
        now[best] = 0;
    }
    return true;
}
} // namespace xr_align

#endif
