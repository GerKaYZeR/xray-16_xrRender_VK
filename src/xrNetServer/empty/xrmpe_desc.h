#pragma once

// Описание игры xrMPE (737 байт), которое сервер шлёт клиенту сразу после рукопожатия (gns.h).
//
// Раскладка снята с живого пакета ПК-сервера xrMPE 0.9 (19.11.2026, E:\\X-Ray Multiplayer Extension):
//   0x000 [16]  тип игры: "coop" (кооператив)
//   0x010 [64]  имя карты ("zaton"; за нулём может лежать мусор от прежней длиннее строки)
//   0x050 [64]  версия карты ("1.0")
//   0x090 [512] download_url
//   0x290 [80]  имя аддона ("xrmpe_callofpripyat.addon")
//   0x2E0 [1]   флаг (у кооператива 1)

#include "NET_Common.h"

namespace xrmpe
{
constexpr u32 DESC_SIZE = 737;
constexpr u32 OFF_TYPE = 0x00, OFF_MAP = 0x10, OFF_VERSION = 0x50, OFF_URL = 0x90, OFF_ADDON = 0x290, OFF_FLAG = 0x2E0;
constexpr u32 LEN_TYPE = 16, LEN_MAP = 64, LEN_VERSION = 64, LEN_URL = 512, LEN_ADDON = 80;

// Имя аддона из «-addon=имя» (так же, как у ПК-клиента); пусто, если не задано.
inline xr_string addon_name()
{
    xr_string out;
    if (pcstr p = strstr(Core.Params, "-addon="))
    {
        p += 7;
        while (*p && *p != ' ' && *p != '\t')
            out.push_back(*p++);
    }
    return out;
}

// Режим игры из строки запуска сервера «карта/режим/...»: cooperative -> "coop", остальное как есть.
inline xr_string game_type_from_options(pcstr options)
{
    xr_string out;
    if (pcstr p = options ? strchr(options, '/') : nullptr)
    {
        ++p;
        while (*p && *p != '/')
            out.push_back(*p++);
    }
    if (out == "cooperative")
        out = "coop";
    return out;
}

inline void put(u8* dst, u32 len, pcstr src)
{
    std::memset(dst, 0, len);
    if (src)
        std::strncpy(reinterpret_cast<char*>(dst), src, len - 1);
}

inline void encode(const GameDescriptionData& g, pcstr game_type, pcstr addon, u8* out)
{
    std::memset(out, 0, DESC_SIZE);
    put(out + OFF_TYPE, LEN_TYPE, game_type);
    put(out + OFF_MAP, LEN_MAP, g.map_name);
    put(out + OFF_VERSION, LEN_VERSION, g.map_version);
    put(out + OFF_URL, LEN_URL, g.download_url);
    put(out + OFF_ADDON, LEN_ADDON, addon);
    out[OFF_FLAG] = 1;
}

inline void decode(const u8* in, GameDescriptionData& g, string128& addon)
{
    std::memset(&g, 0, sizeof(g));
    std::strncpy(g.map_name, reinterpret_cast<const char*>(in + OFF_MAP), LEN_MAP - 1);
    std::strncpy(g.map_version, reinterpret_cast<const char*>(in + OFF_VERSION), LEN_VERSION - 1);
    std::strncpy(g.download_url, reinterpret_cast<const char*>(in + OFF_URL), LEN_URL - 1);
    addon[0] = 0;
    std::strncpy(addon, reinterpret_cast<const char*>(in + OFF_ADDON), LEN_ADDON - 1);
    addon[LEN_ADDON] = 0;
}
} // namespace xrmpe
