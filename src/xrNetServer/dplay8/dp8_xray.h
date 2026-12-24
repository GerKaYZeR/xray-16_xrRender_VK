#pragma once

// Мост X-Ray <-> dp8 (Android): GUID игры и строки движка (cp1251) <-> UTF-16 DirectPlay.

#include "dp8.h"

// {0218FA8B-515B-4bf2-9A5F-2F079D1759F3} -- NET_GUID из stdafx.h, байты GUID как в сети.
static constexpr u8 NET_GUID_BYTES[16] = {
    0x8B, 0xFA, 0x18, 0x02, 0x5B, 0x51, 0xF2, 0x4B, 0x9A, 0x5F, 0x2F, 0x07, 0x9D, 0x17, 0x59, 0xF3 };

// cp1251 0x80..0xBF; 0xC0..0xFF -- подряд с U+0410.
static constexpr char16_t dp8_cp1251_high[64] = {
    0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021, 0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C,
    0x040B, 0x040F, 0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x0098, 0x2122, 0x0459, 0x203A,
    0x045A, 0x045C, 0x045B, 0x045F, 0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7, 0x0401, 0x00A9,
    0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407, 0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
    0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x0457 };

inline std::u16string dp8_widen(pcstr text)
{
    std::u16string out;
    for (const u8* p = reinterpret_cast<const u8*>(text); p && *p; ++p)
    {
        if (*p < 0x80)
            out.push_back(char16_t(*p));
        else if (*p < 0xC0)
            out.push_back(dp8_cp1251_high[*p - 0x80]);
        else
            out.push_back(char16_t(0x0410 + (*p - 0xC0)));
    }
    return out;
}

inline xr_string dp8_narrow(const std::u16string& text)
{
    xr_string out;
    for (char16_t c : text)
    {
        if (c < 0x80)
        {
            out.push_back(char(c));
            continue;
        }
        if (c >= 0x0410 && c <= 0x044F)
        {
            out.push_back(char(0xC0 + (c - 0x0410)));
            continue;
        }
        char mapped = '?';
        for (u32 i = 0; i < 64; ++i)
        {
            if (dp8_cp1251_high[i] == c)
            {
                mapped = char(0x80 + i);
                break;
            }
        }
        out.push_back(mapped);
    }
    return out;
}

inline xr_string dp8_ip_string(const dp8::address& a)
{
    string64 text;
    xr_sprintf(text, "%u.%u.%u.%u", (a.ip >> 24) & 255, (a.ip >> 16) & 255, (a.ip >> 8) & 255, a.ip & 255);
    return text;
}
