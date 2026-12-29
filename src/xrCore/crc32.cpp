#include "stdafx.h"
#pragma hdrstop

#include <array>
#include <cstring>

#if defined(XR_ARCHITECTURE_ARM64) && (defined(XR_PLATFORM_ANDROID) || defined(XR_PLATFORM_LINUX))
#include <arm_acle.h>
#include <asm/hwcap.h>
#include <sys/auxv.h>
#define CRC32_ARM_HARDWARE
#endif

// Reflects CRC bits in the lookup table
constexpr u32 reflect(u32 ref, char ch) noexcept
{
    // Used only by Init_CRC32_Table().

    u32 value(0);

    // Swap bit 0 for bit 7
    // bit 1 for bit 6, etc.
    for (int i = 1; i < (ch + 1); i++)
    {
        if (ref & 1)
            value |= 1 << (ch - i);
        ref >>= 1;
    }
    return value;
}

constexpr std::array<u32, 256> generate_crc32_lookup_table() noexcept
{
    std::array<u32, 256> crc32_table{};

    // This is the official polynomial used by CRC-32
    // in PKZip, WinZip and Ethernet.
    u32 ulPolynomial = 0x04c11db7;

    // 256 values representing ASCII character codes.
    for (int i = 0; i <= 0xFF; i++)
    {
        crc32_table[i] = reflect(i, 8) << 24;
        for (int j = 0; j < 8; j++)
            crc32_table[i] = (crc32_table[i] << 1) ^ (crc32_table[i] & (1 << 31) ? ulPolynomial : 0);
        crc32_table[i] = reflect(crc32_table[i], 32);
    }

    return crc32_table;
}

// Lookup table array
static constexpr auto crc32_table = generate_crc32_lookup_table();

// Таблицы для разбора по 8 байт сразу: [0] -- прежняя, остальные -- она же, продвинутая на 1..7 байт.
constexpr std::array<std::array<u32, 256>, 8> generate_crc32_slicing_tables() noexcept
{
    std::array<std::array<u32, 256>, 8> tables{};
    tables[0] = generate_crc32_lookup_table();
    for (u32 i = 0; i < 256; ++i)
        for (u32 t = 1; t < 8; ++t)
            tables[t][i] = (tables[t - 1][i] >> 8) ^ tables[0][tables[t - 1][i] & 0xFF];
    return tables;
}

static constexpr auto crc32_slicing = generate_crc32_slicing_tables();

#ifdef CRC32_ARM_HARDWARE
// Команды процессора считают ту же сумму (многочлен 0x04c11db7, отражённый).
__attribute__((target("crc"))) static u32 crc32_hardware(u32 crc, const u8* data, size_t len)
{
    for (; len >= 8; data += 8, len -= 8)
    {
        u64 block;
        std::memcpy(&block, data, sizeof(block));
        crc = __crc32d(crc, block);
    }
    while (len--)
        crc = __crc32b(crc, *data++);
    return crc;
}
#endif

// Сумма файлов уровня -- десятки мегабайт: по одному байту она занимала заметную часть загрузки (30.12).
static u32 crc32_update(u32 crc, const u8* data, size_t len)
{
#ifdef CRC32_ARM_HARDWARE
    static const bool hardware = (getauxval(AT_HWCAP) & HWCAP_CRC32) != 0;
    if (hardware)
        return crc32_hardware(crc, data, len);
#endif
#if defined(XR_ARCHITECTURE_X86) || defined(XR_ARCHITECTURE_X64) || defined(XR_ARCHITECTURE_ARM64)
    // Порядок байтов -- от младшего.
    for (; len >= 8; data += 8, len -= 8)
    {
        u32 lo, hi;
        std::memcpy(&lo, data, sizeof(lo));
        std::memcpy(&hi, data + 4, sizeof(hi));
        lo ^= crc;
        crc = crc32_slicing[7][lo & 0xFF] ^ crc32_slicing[6][(lo >> 8) & 0xFF] ^ crc32_slicing[5][(lo >> 16) & 0xFF] ^
            crc32_slicing[4][lo >> 24] ^ crc32_slicing[3][hi & 0xFF] ^ crc32_slicing[2][(hi >> 8) & 0xFF] ^
            crc32_slicing[1][(hi >> 16) & 0xFF] ^ crc32_slicing[0][hi >> 24];
    }
#endif
    while (len--)
        crc = (crc >> 8) ^ crc32_table[(crc & 0xFF) ^ *data++];
    return crc;
}

u32 crc32(const void* P, u32 len)
{
    // Pass a text string to this function and it will return the CRC.

    // Once the lookup table has been filled in by the two functions above,
    // this function creates all CRCs using only the lookup table.

    // Be sure to use unsigned variables,
    // because negative values introduce high bits
    // where zero bits are required.

    // Start out with all bits set high.
    const u32 ulCRC = crc32_update(0xffffffff, static_cast<const u8*>(P), len);

    // Exclusive OR the result with the beginning value.
    return ulCRC ^ 0xffffffff;
}

u32 crc32(const void* P, u32 len, u32 starting_crc)
{
    const u32 ulCRC = crc32_update(0xffffffff ^ starting_crc, static_cast<const u8*>(P), len);

    return ulCRC ^ 0xffffffff;
}

u32 path_crc32(const char* path, u32 len)
{
    u32 ulCRC = 0xffffffff;
    u8* buffer = (u8*)path;

    while (len--)
    {
        const u8 c = *buffer;
        if (c != '/' && c != _DELIMITER)
        {
            ulCRC = (ulCRC >> 8) ^ crc32_table[(ulCRC & 0xFF) ^ *buffer];
        }

        ++buffer;
    }

    return ulCRC ^ 0xffffffff;
}
