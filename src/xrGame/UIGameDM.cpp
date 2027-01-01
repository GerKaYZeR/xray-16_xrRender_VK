#include "StdAfx.h"

#include "UIGameDM.h"

#include "ui/UISkinSelector.h"
#include "ui/UIPdaWnd.h"
#include "ui/KillMessageStruct.h"
#include "Level.h"
#include "game_cl_base.h"
#include "Spectator.h"
#include "Inventory.h"
#include "InventoryOwner.h"
#include "xrServer_Objects_ALife_Items.h"
#include "xrEngine/xr_level_controller.h"
#include "xrUICore/XML/xrUIXmlParser.h"
#include "game_cl_deathmatch.h"
#include "ui/UIMoneyIndicator.h"
#include "ui/UIRankIndicator.h"
#include "ui/UIVoteStatusWnd.h"
#include "ui/UIActorMenu.h"
#include "ui/UIHelper.h"
#include "UITeamPanels.h"
#include "Common/object_broker.h"
#include "entity_alive.h"
#include "xrUICore/ProgressBar/UIProgressBar.h"
#include "xrServerEntities/game_base_space.h"

constexpr pcstr TEAM_PANELS_DM_XML_NAME = "ui_team_panels_dm.xml";

//--------------------------------------------------------------------
CUIGameDM::CUIGameDM()
{
    m_game = NULL;
    m_voteStatusWnd = NULL;
}

//--------------------------------------------------------------------
void CUIGameDM::SetClGame(game_cl_GameState* g)
{
    inherited::SetClGame(g);
    m_game = smart_cast<game_cl_Deathmatch*>(g);
    R_ASSERT(m_game);

    UpdateTeamPanels();
}

void CUIGameDM::Init(int stage)
{
    if (stage == 0)
    { // shared
        m_pTeamPanels = xr_new<UITeamPanels>();
        m_pMoneyIndicator = xr_new<CUIMoneyIndicator>();
        m_pMoneyIndicator->SetAutoDelete(true);
        m_pRankIndicator = xr_new<CUIRankIndicator>();
        m_pRankIndicator->SetAutoDelete(true);
        m_pFragLimitIndicator = xr_new<CUIStatic>("Frag limit indicator");
        m_pFragLimitIndicator->SetAutoDelete(true);

        inherited::Init(stage);
        m_time_caption = UIHelper::CreateStatic(*MsgConfig, "mp_timelimit", Window);
        m_spectrmode_caption = UIHelper::CreateStatic(*MsgConfig, "mp_spetatormode", Window);
        m_spectator_caption = UIHelper::CreateStatic(*MsgConfig, "mp_spectator", Window);
        m_pressjump_caption = UIHelper::CreateStatic(*MsgConfig, "mp_pressjump", Window);
        m_pressbuy_caption = UIHelper::CreateStatic(*MsgConfig, "mp_pressbuy", Window);
        m_round_result_caption = UIHelper::CreateStatic(*MsgConfig, "mp_round_result", Window);
        m_force_respawn_time_caption = UIHelper::CreateStatic(*MsgConfig, "mp_force_respawn_time", Window);
        m_demo_play_caption = UIHelper::CreateStatic(*MsgConfig, "mp_demo_play", Window);
        m_warm_up_caption = UIHelper::CreateStatic(*MsgConfig, "mp_warm_up", Window);
    }
    if (stage == 1)
    { // unique
        m_pTeamPanels->Init(TEAM_PANELS_DM_XML_NAME, "team_panels_wnd");
        CUIXml uiXml;
        uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "ui_game_dm.xml");
        CUIXmlInit::InitWindow(uiXml, "global", 0, Window, false);
        m_pMoneyIndicator->InitFromXML(uiXml);
        m_pRankIndicator->InitFromXml(uiXml);
        CUIXmlInit::InitStatic(uiXml, "fraglimit", 0, m_pFragLimitIndicator);
        InitHudSquad();
    }
    if (stage == 2)
    { // after
        inherited::Init(stage);
        Window->AttachChild(m_pMoneyIndicator);
        Window->AttachChild(m_pRankIndicator);
        Window->AttachChild(m_pFragLimitIndicator);
    }
};

void CUIGameDM::InitHudSquad()
{
    CUIXml xml;
    if (!xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "ui_game_xrmpe.xml", false))
    {
        Msg("! xrMPE: ui_game_xrmpe.xml не загрузился, панель отряда выключена");
        return;
    }
    Msg("* xrMPE: панель отряда: ui_game_xrmpe.xml загружен");
    m_hud_squad = UIHelper::CreateNormalWindow(xml, "hud_squad", Window, false);
    if (!m_hud_squad)
        return;
    // на телефоне справа стоят кнопки управления, поэтому панель отряда -- слева, под значком рюкзака
    m_hud_squad->SetWndPos(Fvector2().set(14.f, 330.f));
    for (int i = 0; i < kSquadRows; ++i)
    {
        string64 path;
        xr_sprintf(path, "hud_squad:member_%d", i);
        m_squad_row[i] = UIHelper::CreateNormalWindow(xml, path, m_hud_squad, false);
        if (!m_squad_row[i])
            continue;
        m_squad_hp[i] = UIHelper::CreateProgressBar(xml, "squad_member:progress_bar_health", m_squad_row[i], false);
        m_squad_dead[i] = UIHelper::CreateStatic(xml, "squad_member:status_icons:dead_icon", m_squad_row[i], false);
        m_squad_wounded[i] = UIHelper::CreateStatic(xml, "squad_member:status_icons:wounded_icon", m_squad_row[i], false);
        if (m_squad_dead[i])
            m_squad_dead[i]->SetWndPos(Fvector2().set(215.f, 6.f));
        if (m_squad_wounded[i])
            m_squad_wounded[i]->SetWndPos(Fvector2().set(215.f, 6.f));
        m_squad_name[i] = UIHelper::CreateStatic(xml, "squad_member:info_line:name", m_squad_row[i], false);
        if (m_squad_name[i])
        {
            // как в моде: имя над полоской здоровья
            const float bar_y = m_squad_hp[i] ? m_squad_hp[i]->GetWndPos().y : 40.f;
            m_squad_name[i]->SetWndPos(Fvector2().set(2.f, bar_y - 24.f));
            m_squad_name[i]->SetWndSize(Fvector2().set(220.f, 25.f));
            m_squad_name[i]->TextItemControl()->SetTextAlignment(CGameFont::alLeft);
        }
        m_squad_row[i]->Show(false);
    }
    string_path marker;
    FS.update_path(marker, "$fs_root$", "xrmpe_hud_self");
    convert_path_separators(marker);
    struct stat marker_st;
    m_squad_show_self = stat(marker, &marker_st) == 0;
    m_hud_squad->Show(false);
}

void CUIGameDM::UpdateHudSquad()
{
    if (!m_hud_squad || !m_game)
        return;
    const bool coop = m_game->Type() == eGameIDCooperative || m_game->Type() == eGameIDDefence;
    static bool logged = false;
    if (!logged)
    {
        logged = true;
        Msg("* xrMPE: панель отряда: тип игры %d, игроков %u, строк %p", (int)m_game->Type(), (u32)m_game->players.size(), m_squad_row[0]);
    }
    m_hud_squad->Show(coop);
    if (!coop)
        return;
    int row = 0;
    for (auto& it : m_game->players)
    {
        game_PlayerState* ps = it.second;
        if (!ps || ps->IsSkip() || ps->testFlag(GAME_PLAYER_FLAG_SPECTATOR))
            continue;
        if (ps == m_game->local_player && !m_squad_show_self)
            continue;
        if (row >= kSquadRows)
            break;
        if (!m_squad_row[row])
        {
            ++row;
            continue;
        }
        float health = 1.f;
        bool known = false;
        if (CEntityAlive* ea = smart_cast<CEntityAlive*>(Level().Objects.net_Find(ps->GameID)))
        {
            health = ea->GetfHealth();
            known = true;
        }
        const bool dead = ps->testFlag(GAME_PLAYER_FLAG_VERY_VERY_DEAD) || (known && health <= 0.f);
        const bool wounded = known && !dead && health < 0.3f;
        m_squad_row[row]->Show(true);
        if (m_squad_name[row])
        {
            m_squad_name[row]->TextItemControl()->SetText(ps->getName());
            m_squad_name[row]->TextItemControl()->SetTextColor(dead ? color_rgba(150, 150, 150, 255) :
                    wounded ? color_rgba(220, 70, 60, 255) : color_rgba(235, 235, 235, 255));
        }
        if (m_squad_hp[row])
            m_squad_hp[row]->SetProgressPos(dead ? 0.f : clampr(health, 0.f, 1.f) * 100.f);
        if (m_squad_dead[row])
            m_squad_dead[row]->Show(dead);
        if (m_squad_wounded[row])
            m_squad_wounded[row]->Show(wounded);
        ++row;
    }
    static u32 last_log = 0;
    if (Device.dwTimeGlobal - last_log > 5000)
    {
        last_log = Device.dwTimeGlobal;
        Msg("* xrMPE: панель отряда: показано строк %d, self=%d, поз (%.0f, %.0f) размер (%.0f, %.0f), видима=%d", row, (int)m_squad_show_self,
            m_hud_squad->GetWndPos().x, m_hud_squad->GetWndPos().y, m_hud_squad->GetWidth(), m_hud_squad->GetHeight(), (int)m_hud_squad->IsShown());
        for (auto& it : m_game->players)
            if (it.second)
                Msg("*   игрок %s flags=0x%x skip=%d local=%d", it.second->getName(), (u32)it.second->flags__, (int)it.second->IsSkip(), (int)(it.second == m_game->local_player));
    }
    for (; row < kSquadRows; ++row)
        if (m_squad_row[row])
            m_squad_row[row]->Show(false);
}

void CUIGameDM::UnLoad()
{
    inherited::UnLoad();
    xr_delete(m_pTeamPanels);
    xr_delete(m_voteStatusWnd);
}

CUIGameDM::~CUIGameDM() {}
void CUIGameDM::SetTimeMsgCaption(LPCSTR str) { m_time_caption->SetTextST(str); }
void CUIGameDM::ShowFragList(bool bShow)
{
    if (bShow && m_pTeamPanels)
        AddDialogToRender(m_pTeamPanels);
    else
        RemoveDialogToRender(m_pTeamPanels);
}

void CUIGameDM::ShowPlayersList(bool bShow)
{
    if (bShow && m_pTeamPanels)
        AddDialogToRender(m_pTeamPanels);
    else
        RemoveDialogToRender(m_pTeamPanels);
}

void CUIGameDM::SetSpectrModeMsgCaption(LPCSTR str) { m_spectrmode_caption->SetTextST(str); }
void CUIGameDM::SetSpectatorMsgCaption(LPCSTR str) { m_spectator_caption->SetTextST(str); }
void CUIGameDM::SetPressJumpMsgCaption(LPCSTR str) { m_pressjump_caption->SetTextST(str); }
void CUIGameDM::SetPressBuyMsgCaption(LPCSTR str) { m_pressbuy_caption->SetTextST(str); }
void CUIGameDM::SetRoundResultCaption(LPCSTR str) { m_round_result_caption->SetTextST(str); }
void CUIGameDM::SetForceRespawnTimeCaption(LPCSTR str) { m_force_respawn_time_caption->SetTextST(str); }
void CUIGameDM::SetDemoPlayCaption(LPCSTR str) { m_demo_play_caption->SetTextST(str); }
void CUIGameDM::SetWarmUpCaption(LPCSTR str) { m_warm_up_caption->SetTextST(str); }
void CUIGameDM::SetVoteMessage(LPCSTR str)
{
    if (!str)
    {
        xr_delete(m_voteStatusWnd);
    }
    else
    {
        if (!m_voteStatusWnd)
        {
            CUIXml uiXml;
            uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "ui_game_dm.xml");
            m_voteStatusWnd = xr_new<UIVoteStatusWnd>();
            m_voteStatusWnd->InitFromXML(uiXml);
        }
        m_voteStatusWnd->Show(true);
        m_voteStatusWnd->SetVoteMsg(str);
    }
};

void CUIGameDM::SetVoteTimeResultMsg(LPCSTR str)
{
    if (m_voteStatusWnd)
        m_voteStatusWnd->SetVoteTimeResultMsg(str);
}

#if defined(XR_PLATFORM_ANDROID)
// Сетевая игра: звание и деньги стоят в правом верхнем углу, где при худе
// наверху лежит наш худ. Блок уезжает под худ (решение пользователя 3.10).
extern ENGINE_API int g_touch_hud_up;
static void TouchPlaceMpIndicators(CUIWindow* money, CUIWindow* rank)
{
    if (!money || !rank)
        return;
    const bool up = g_touch_hud_up != 0;
    // Худ вверху: звание и деньги -- по центру под счётом (решение пользователя 3.10).
    const float total = rank->GetWidth() + money->GetWidth();
    const float y = up ? 46.f : 4.f;
    const float mx = up ? (UI_BASE_WIDTH - total) * 0.5f + rank->GetWidth() - 17.5f : 920.f;
    const float rx = mx - rank->GetWidth();
    if (money->GetWndPos().x != mx || money->GetWndPos().y != y)
        money->SetWndPos(Fvector2().set(mx, y));
    if (rank->GetWndPos().x != rx || rank->GetWndPos().y != y)
        rank->SetWndPos(Fvector2().set(rx, y));
}
#endif

void CUIGameDM::OnFrame()
{
    inherited::OnFrame();
    UpdateHudSquad();
    // xrMPE: в кооперативе и Defence нет очков, денег и званий -- индикаторы Deathmatch скрыты
    if (m_game && (m_game->Type() == eGameIDCooperative || m_game->Type() == eGameIDDefence))
    {
        if (m_pFragLimitIndicator)
            m_pFragLimitIndicator->Show(false);
        if (m_pMoneyIndicator)
            m_pMoneyIndicator->Show(false);
        if (m_pRankIndicator)
            m_pRankIndicator->Show(false);
    }
#if defined(XR_PLATFORM_ANDROID)
    TouchPlaceMpIndicators(m_pMoneyIndicator, m_pRankIndicator);
#endif
    if (m_voteStatusWnd && m_voteStatusWnd->IsShown())
        m_voteStatusWnd->Update();
}

void CUIGameDM::Render()
{
    inherited::Render();
    if (m_voteStatusWnd && m_voteStatusWnd->IsShown())
        m_voteStatusWnd->Draw();
}

void CUIGameDM::DisplayMoneyChange(LPCSTR deltaMoney) { m_pMoneyIndicator->SetMoneyChange(deltaMoney); }
void CUIGameDM::DisplayMoneyBonus(KillMessageStruct* bonus) { m_pMoneyIndicator->AddBonusMoney(*bonus); }
void CUIGameDM::ChangeTotalMoneyIndicator(LPCSTR newMoneyString) { m_pMoneyIndicator->SetMoneyAmount(newMoneyString); }
void CUIGameDM::SetRank(s16 team, u8 rank) { m_pRankIndicator->SetRank(u8(m_game->ModifyTeam(team)), rank); };
void CUIGameDM::SetFraglimit(int local_frags, int fraglimit)
{
    string64 str;
    if (fraglimit)
        xr_sprintf(str, "%d/%d", local_frags, fraglimit);
    else
        xr_sprintf(str, "%d", local_frags);

    m_pFragLimitIndicator->SetText(str);
}

void CUIGameDM::UpdateTeamPanels()
{
    m_pTeamPanels->NeedUpdatePanels();
    m_pTeamPanels->NeedUpdatePlayers();
}
