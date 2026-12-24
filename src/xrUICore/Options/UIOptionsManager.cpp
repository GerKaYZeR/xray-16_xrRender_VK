#include "pch.hpp"
#include "UIOptionsManager.h"
#include <algorithm>
#include "UIOptionsItem.h"
#include "xrEngine/XR_IOConsole.h"

CUIOptionsManager::CUIOptionsManager() : m_restart_flags(0) {}
void CUIOptionsManager::RegisterItem(CUIOptionsItem* item, const shared_str& group)
{
    groups_it it = m_groups.find(group);

    if (m_groups.end() != it)
    {
        // Повторная регистрация того же элемента (окно опций мода строится дважды): при удалении снимался только
        // один указатель, второй оставался висеть -- вызов SetCurrentOptValue по чужой памяти (Poco F7 Ultra, 21.11)
        if (std::find((*it).second.begin(), (*it).second.end(), item) == (*it).second.end())
            (*it).second.push_back(item);
    }
    else
    {
        group_name gr_name = group;
        items_list list;

        list.push_back(item);
        m_groups.insert(std::make_pair(gr_name, list));
    }
}

void CUIOptionsManager::UnRegisterItem(CUIOptionsItem* item)
{
    for (groups_it it = m_groups.begin(); it != m_groups.end(); ++it)
    {
        auto& list = (*it).second;
        list.erase(std::remove(list.begin(), list.end(), item), list.end());
    }
}

// Мод может обращаться к группе настроек, в которой ни один элемент не создался (вкладка шейдеров SSFX без своих полей):
// раньше -- вылет «invalid group name», теперь запись в журнал и пропуск.
static void gs_missing_group(const shared_str& group)
{
    static xr_vector<shared_str> reported;
    if (std::find(reported.begin(), reported.end(), group) == reported.end())
    {
        reported.push_back(group);
        Msg("! Опции: группа [%s] пуста -- пропуск", group.c_str());
    }
}

void CUIOptionsManager::SendMessage2Group(const shared_str& group, const char* message)
{
    groups_it it = m_groups.find(group);

    if (m_groups.end() == it)
        return gs_missing_group(group);

    for (u32 i = 0; i < (*it).second.size(); i++)
        (*it).second[i]->OnMessage(message);
}

void CUIOptionsManager::SaveBackupValues(const shared_str& group)
{
    groups_it it = m_groups.find(group);

    if (m_groups.end() == it)
        return gs_missing_group(group);

    for (u32 i = 0; i < (*it).second.size(); i++)
    {
        (*it).second[i]->SaveBackUpOptValue();
    }
}

void CUIOptionsManager::SetCurrentValues(const shared_str& group)
{
    groups_it it = m_groups.find(group);

    if (m_groups.end() == it)
        return gs_missing_group(group);

    for (u32 i = 0; i < (*it).second.size(); i++)
        (*it).second[i]->SetCurrentOptValue();
}

void CUIOptionsManager::SaveValues(const shared_str& group)
{
    groups_it it = m_groups.find(group);

    if (m_groups.end() == it)
        return gs_missing_group(group);

    for (u32 i = 0; i < (*it).second.size(); i++)
    {
        CUIOptionsItem* oi = (*it).second[i];
        if (oi->IsChangedOptValue())
        {
            Msg("* Опции: %s -- изменено, записываем", group.c_str());
            oi->SaveOptValue();
            // Принятое значение становится новым исходным: окно опций остаётся открытым, и без этого
            // возврат флажка к прежнему состоянию (включили, приняли, выключили) считался «без изменений»
            // и не записывался -- инверсия мыши не выключалась.
            oi->SaveBackUpOptValue();
        }
    }
}

void CUIOptionsManager::UndoGroup(const shared_str& group)
{
    groups_it it = m_groups.find(group);
    if (m_groups.end() == it)
        return gs_missing_group(group);

    for (u32 i = 0; i < (*it).second.size(); i++)
    {
        CUIOptionsItem* oi = (*it).second[i];
        if (oi->IsChangedOptValue())
            oi->UndoOptValue();
    }
}

void CUIOptionsManager::OptionsPostAccept()
{
    if (m_restart_flags & e_vid_restart)
        Console->Execute("vid_restart");

    if (m_restart_flags & e_snd_restart)
        Console->Execute("snd_restart");

    if (m_restart_flags & e_ui_restart)
        Console->Execute("ui_restart");

    m_restart_flags &= ~e_vid_restart;
    m_restart_flags &= ~e_snd_restart;
    m_restart_flags &= ~e_ui_restart;
}

void CUIOptionsManager::DoVidRestart() { m_restart_flags |= e_vid_restart; }
void CUIOptionsManager::DoSndRestart() { m_restart_flags |= e_snd_restart; }
void CUIOptionsManager::DoUIRestart() { m_restart_flags |= e_ui_restart; }
void CUIOptionsManager::DoSystemRestart() { m_restart_flags |= e_system_restart; }
