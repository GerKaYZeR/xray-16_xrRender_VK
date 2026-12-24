#include "stdafx.h"
#pragma hdrstop // huh?
#include "xrCore/Threading/Lock.hpp"

struct auth_options
{
    xr_vector<shared_str> ignore;
    xr_vector<shared_str> important;
};

void auth_entry(void* p) { FS.auth_runtime(p); }
void CLocatorAPI::auth_generate(xr_vector<shared_str>& ignore, xr_vector<shared_str>& important)
{
    auth_options* _o = xr_new<auth_options>();
    _o->ignore = ignore;
    _o->important = important;

    FS.auth_runtime(_o);
}

#if defined(XR_PLATFORM_ANDROID)
u64 CLocatorAPI::auth_get_vanilla()
{
    m_auth_lock->Enter();
    const u64 code = m_auth_code_vanilla;
    m_auth_lock->Leave();
    return code;
}

// Сверка файлов оригинального ЧН 1.5.10. Список -- из строк его xrNetServer.dll
// (fill_auth_check_params): без проверки скриптов, звуков и прицелов (их
// добавили в ЗП), из конфигов исключены localization.ltx, fonts.ltx,
// items.ltx, text и gameplay; сверяются конфиги и шейдеры.
u64 CLocatorAPI::auth_get_original_cs(u32 variant)
{
    const bool with_settings = variant & 1;
    const u32 what = (variant >> 1) & 3;
    xr_vector<xr_string> ignore, check;
    string_path p;
    ignore.emplace_back(get_path("$app_data_root$")->m_Path);
    for (pcstr n : { "localization.ltx", "fonts.ltx", "items.ltx", "text", "gameplay" })
        ignore.emplace_back(update_path(p, "$game_config$", n));
    if (what != 1)
        check.emplace_back(update_path(p, "$game_config$", ""));
    if (what != 2)
        check.emplace_back(update_path(p, "$game_shaders$", ""));

    u64 code = 0;
    if (with_settings) // CRC разобранного system.ltx -- в ЗП есть, в ЧН, возможно, нет
    {
        CMemoryWriter writer;
        pSettingsAuth->save_as(writer);
        code = crc32(writer.pointer(), writer.size());
    }
    {
        // Отладка: CRC из заголовка архива против CRC32 содержимого.
        u32 shown = 0;
        for (const auto& [name, entry] : m_archive_crcs)
        {
            if (shown >= 6 || !strstr(name.c_str(), "configs") || !entry.size_real)
                continue;
            if (IReader* r = r_open(name.c_str()))
            {
                Msg("~ сверка: %s -- заголовок 0x%08x, содержимое 0x%08x, размер %u/%u", name.c_str(), entry.crc,
                    crc32(r->pointer(), r->length()), entry.size_real, u32(r->length()));
                r_close(r);
                ++shown;
            }
        }
    }
    u32 matched[4]{};
    for (const auto& [name, entry] : m_archive_crcs)
    {
        bool skip = false;
        for (const xr_string& s : ignore)
            if (strstr(name.c_str(), s.c_str()))
                skip = true;
        if (skip || !entry.size_real)
            continue;
        for (size_t i = 0; i < check.size(); ++i)
            if (strstr(name.c_str(), check[i].c_str()))
            {
                code ^= u64(entry.crc);
                ++matched[i & 3];
            }
    }
    if (variant == 0)
    {
        for (size_t i = 0; i < check.size(); ++i)
            Msg("~ сверка ЧН: [%s] -- %u файлов", check[i].c_str(), matched[i & 3]);
        for (const auto& [name, entry] : m_archive_crcs)
            if (strstr(name.c_str(), "shaders"))
            {
                Msg("~ сверка ЧН: пример шейдера [%s]", name.c_str());
                break;
            }
    }
    return code;
}

#endif

u64 CLocatorAPI::auth_get()
{
    m_auth_lock->Enter(); // huh? What's the point of enter+leave, except slow things down?
    m_auth_lock->Leave();
    return m_auth_code;
}

void CLocatorAPI::auth_runtime(void* params)
{
	m_auth_lock->Enter();
    auth_options* _o = (auth_options*)params;

    CMemoryWriter writer;
    pSettingsAuth->save_as(writer);
    m_auth_code = crc32(writer.pointer(), writer.size());
#if defined(XR_PLATFORM_ANDROID)
    m_auth_code_vanilla = m_auth_code;
    for (const auto& [name, entry] : m_archive_crcs)
    {
        bool skip = false;
        for (const shared_str& s : _o->ignore)
            if (strstr(name.c_str(), s.c_str()))
                skip = true;
        if (skip || !entry.size_real)
            continue;
        for (const shared_str& s : _o->important)
            if (strstr(name.c_str(), s.c_str()))
                m_auth_code_vanilla ^= u64(entry.crc);
    }
#endif

#ifdef DEBUG
    if (strstr(Core.Params, "auth_debug"))
    {
        string_path tmp_path;
        update_path(tmp_path, "$app_data_root$", "auth_psettings.ltx");
        IWriter* tmp_dst = w_open(tmp_path);
        pSettingsAuth->save_as(*tmp_dst, false);
        w_close(tmp_dst);
    }
#endif

    bool do_break = false;

#ifdef DEBUG
    bool b_extern_auth = !!strstr(Core.Params, "asdf");
    if (!b_extern_auth)
#endif // DEBUG
    {
        for (auto it = m_files.begin(); it != m_files.end(); ++it)
        {
            const file& f = *it;

            // test for skip
            BOOL bSkip = FALSE;
            for (size_t s = 0; s < _o->ignore.size(); s++)
            {
                if (strstr(f.name, _o->ignore[s].c_str()))
                    bSkip = TRUE;
            }

            if (bSkip)
                continue;

            // test for important
            for (size_t s = 0; s < _o->important.size(); s++)
            {
                if ((f.size_real != 0) && strstr(f.name, _o->important[s].c_str()))
                {
                    // crc for file
                    IReader* r = FS.r_open(f.name);
                    if (!r)
                    {
                        do_break = true;
                        break;
                    }
                    u32 crc = crc32(r->pointer(), r->length());

#ifdef DEBUG
                    if (strstr(Core.Params, "auth_debug"))
                        Msg("auth %s = 0x%08x", f.name, crc);
#endif // DEBUG

                    FS.r_close(r);
                    m_auth_code ^= u64(crc);
                }
            }

            if (do_break)
                break;
        }
#ifdef DEBUG
        Msg("auth_code = %d", m_auth_code);
#endif // DEBUG
    }
#ifdef DEBUG
    else
    {
        string64 c_auth_code;
        sscanf(strstr(Core.Params, "asdf ") + 5, "%[^ ] ", c_auth_code);
        m_auth_code = atoll(c_auth_code);
    }
#endif // DEBUG
    xr_delete(_o);

	m_auth_lock->Leave();
}
