#include "stdafx.h"
#include "vk_texture.hpp"
#include "xrCore/LocatorAPI.h"
#include <cstdio>
#include <cctype>
#include <cstring>

static bool contains_nocase(const char* text, const char* part)
{
    const size_t n = std::strlen(part);
    for (; *text; ++text)
    {
        size_t i = 0;
        while (i < n && text[i] &&
               std::tolower(static_cast<unsigned char>(text[i])) == std::tolower(static_cast<unsigned char>(part[i])))
            ++i;
        if (i == n)
            return true;
    }
    return false;
}

// Пишет в лог, какие файлы движок видит в папке (архивы тоже).
// filter: показывать только имена с этой подстрокой, nullptr = все.
static void log_folder(const char* folder, const char* filter)
{
    xr_vector<pstr>* list = FS.file_list_open("$game_textures$", folder);
    if (!list)
    {
        Msg("[xRender-VK] LIST folder '%s': list failed", folder);
        return;
    }
    Msg("[xRender-VK] LIST folder '%s' filter '%s': %u files total", folder, filter ? filter : "-",
        static_cast<u32>(list->size()));
    for (pstr name : *list)
    {
        if (!filter || contains_nocase(name, filter))
            Msg("[xRender-VK] LIST %s", name);
    }
    FS.file_list_close(list);
}

void vk_dds_probe(const char* name)
{
    if (!name || !name[0])
        return;

    static bool s_listed = false;
    if (!s_listed)
    {
        s_listed = true;
        log_folder("intro\\", nullptr);
        log_folder("ui\\", "cursor");
        log_folder("ui\\", "ani");
        log_folder("ui\\", "video");
    }

    string_path fn;
    if (!FS.exist(fn, "$game_textures$", name, ".dds"))
    {
        Msg("[xRender-VK] DDS '%s': file not found", name);
        return;
    }

    IReader* file = FS.r_open(fn);
    if (!file)
    {
        Msg("[xRender-VK] DDS '%s': cannot open", name);
        return;
    }

    u32 h[32] = {}; // 128 байт: 'DDS ' + заголовок
    const size_t length = file->length();
    if (length >= sizeof(h))
        file->r(h, sizeof(h));
    FS.r_close(file);

    if (length < sizeof(h) || h[0] != 0x20534444)
    {
        Msg("[xRender-VK] DDS '%s': not a DDS file", name);
        return;
    }

    const u32 height = h[3];
    const u32 width = h[4];
    const u32 mips = h[7] ? h[7] : 1;

    char fmt[96];
    if (h[20] & 0x4) // формат задан четырьмя буквами (DXT1, DXT5 и т.д.)
    {
        const char cc[5] = {char(h[21]), char(h[21] >> 8), char(h[21] >> 16), char(h[21] >> 24), 0};
        std::snprintf(fmt, sizeof(fmt), "fourcc %s", cc);
    }
    else // несжатый
    {
        std::snprintf(fmt, sizeof(fmt), "raw %u bit R%08x G%08x B%08x A%08x",
                      h[22], h[23], h[24], h[25], h[26]);
    }

    Msg("[xRender-VK] DDS '%s': %ux%u mips=%u %s size=%u KB", name, width, height, mips, fmt,
        static_cast<u32>(length / 1024));
}
