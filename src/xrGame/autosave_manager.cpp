////////////////////////////////////////////////////////////////////////////
//	Module 		: autosave_manager.cpp
//	Created 	: 04.11.2004
//  Modified 	: 04.11.2004
//	Author		: Dmitriy Iassenev
//	Description : Autosave manager
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "autosave_manager.h"
#include "date_time.h"
#include "ai_space.h"
#include "Level.h"
#include "xrMessages.h"
#include "UIGameCustom.h"
#include "Actor.h"
#include "MainMenu.h"
#include "xrNetServer/NET_Messages.h"

extern LPCSTR alife_section;

CAutosaveManager::CAutosaveManager()
{
    u32 hours, minutes, seconds;
    LPCSTR section = alife_section;

    sscanf(pSettings->r_string(section, "autosave_interval"), "%d:%d:%d", &hours, &minutes, &seconds);
    m_autosave_interval = (u32)generate_time(1, 1, 1, hours, minutes, seconds);
    m_last_autosave_time = Device.dwTimeGlobal;

    sscanf(pSettings->r_string(section, "delay_autosave_interval"), "%d:%d:%d", &hours, &minutes, &seconds);
    m_delay_autosave_interval = (u32)generate_time(1, 1, 1, hours, minutes, seconds);

    m_not_ready_count = 0;

    shedule.t_min = 5000;
    shedule.t_max = 5000;
    shedule_register();
}

CAutosaveManager::~CAutosaveManager() { shedule_unregister(); }
float CAutosaveManager::shedule_Scale() const { return (.5f); }
#if defined(XR_PLATFORM_ANDROID)
#include <ctime>
extern ENGINE_API int g_autosave_timer;
// Интервал -- консольная переменная autosave_minutes (поле во вкладке «Игра», по умолчанию 5).
extern ENGINE_API int g_autosave_minutes;
extern ENGINE_API bool g_player_hud_hidden;

namespace
{
// Автосохранения по таймеру: «<имя> - autosave ЧЧ-ММ ДД.ММ.ГГГГ». Двоеточие в имени
// файла общая память Android не принимает, поэтому часы и минуты через дефис.

// Лимита на число таких сохранений нет: лишнее игрок удаляет сам.
} // namespace
#endif

#if defined(XR_PLATFORM_ANDROID)
void alife_poll_pending_save();
#endif

void CAutosaveManager::shedule_Update(u32 dt)
{
    inherited::shedule_Update(dt);
#if defined(XR_PLATFORM_ANDROID)
    alife_poll_pending_save();
#endif
#if defined(XR_PLATFORM_ANDROID)
    if (g_autosave_timer && ai().get_alife() && IsGameTypeSingle() && g_actor &&
        Device.dwTimeGlobal - m_last_autosave_time >= u32(std::max(1, g_autosave_minutes)) * 60000u)
    {
        // Не во время загрузки, паузы, мёртвым и пока интерфейс спрятан сценой.
        if (Device.dwPrecacheFrame || Device.Paused() || !Actor()->g_Alive() || g_player_hud_hidden ||
            !ready_for_autosave())
            return; // проверим снова через 5 секунд (шаг планировщика)
        m_last_autosave_time = Device.dwTimeGlobal;

        time_t now = time(nullptr);
        tm t{};
        localtime_r(&now, &t);
        string_path prefix, name;
        strconcat(sizeof(prefix), prefix, Core.UserName, " - autosave ");
        xr_sprintf(name, "%s%02d-%02d %02d.%02d.%04d", prefix, t.tm_hour, t.tm_min, t.tm_mday, t.tm_mon + 1,
            t.tm_year + 1900);
        Msg("* Автосохранение по таймеру: %s", name);

        NET_Packet net_packet;
        net_packet.w_begin(M_SAVE_GAME);
        net_packet.w_stringZ(name);
        net_packet.w_u8(0);
        Level().Send(net_packet, net_flags(TRUE));

        string_path dds, S1;
        strconcat(sizeof(dds), dds, name, ".dds");
        FS.update_path(S1, "$game_saves$", dds);
        MainMenu()->Screenshot(IRender::SM_FOR_GAMESAVE, S1);
        CurrentGameUI()->AddCustomStatic("autosave", true, 3.0f);
        return;
    }
#endif
#pragma todo("Plecha to Plecha : AUTOSAVE (do not forgive to enable it in release version:-))))!!!!")
    if (true)
        return;
    if (!ai().get_alife())
        return;

    if (last_autosave_time() + autosave_interval() >= Device.dwTimeGlobal)
        return;

    if (Device.dwPrecacheFrame || !g_actor || !ready_for_autosave() || !Actor()->g_Alive())
    {
        delay_autosave();
        return;
    }

    update_autosave_time();

    string_path temp;
    strconcat(sizeof(temp), temp, Core.UserName, " - ", "autosave");
    NET_Packet net_packet;
    net_packet.w_begin(M_SAVE_GAME);
    net_packet.w_stringZ(temp);
    net_packet.w_u8(0);
    Level().Send(net_packet, net_flags(TRUE));

    string_path S1;
    xr_strcat(temp, sizeof(temp), ".dds");
    FS.update_path(S1, "$game_saves$", temp);

    MainMenu()->Screenshot(IRender::SM_FOR_GAMESAVE, S1);
#ifdef XR_PLATFORM_WINDOWS
    SetFileAttributes(S1, FILE_ATTRIBUTE_HIDDEN);
#endif
    const bool compat = ClearSkyMode || ShadowOfChernobylMode;
    CurrentGameUI()->AddCustomStatic("autosave", true, compat ? 3.0f : -1.0f);
}

void CAutosaveManager::on_game_loaded() { m_last_autosave_time = Device.dwTimeGlobal; }
