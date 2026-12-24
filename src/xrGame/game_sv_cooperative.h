#pragma once

// xrMPE: кооператив ЗП (до 4 игроков). Правила: без команд, очков, раундов и покупок; игроки сразу появляются
// в мире как Дегтярёв и напарники (секция [coop_team] из configs\mp\cooperative_game.ltx).
// Основа пока game_sv_Deathmatch (подключение, спавн, чат); A-Life и задания -- следующий шаг.

#include "game_sv_deathmatch.h"

class CALifeSimulator;

class game_sv_Cooperative : public game_sv_Deathmatch
{
    typedef game_sv_Deathmatch inherited;

protected:
    bool checkForTimeLimit() override { return false; }
    bool checkForFragLimit() override { return false; }
    bool checkForRoundStart() override { return false; }
    bool checkForRoundEnd() override { return false; }
    bool check_for_Anomalies() override { return false; }
    void check_for_WarmUp() override {}
    bool HasChampion() override { return false; }

public:
    game_sv_Cooperative();
    ~game_sv_Cooperative() override;

    void Create(shared_str& options) override;
    pcstr type_name() const override { return "cooperative"; }

    void LoadTeams() override;
    void LoadSkinsForTeam(const shared_str& caSection, TEAM_SKINS_NAMES* pTeamSkins) override;

    void OnPlayerConnectFinished(ClientID id_who) override;
    void RespawnPlayer(ClientID id_who, bool NoSpectator) override;
    void save_game(NET_Packet& net_packet, ClientID sender) override;

private:
    void purge_saved_players();
    BOOL CanHaveFriendlyFire() override;

    // Актёр из spawn-файла (герой одиночной игры) в игру не берётся, а становится точкой появления игроков.
    BOOL OnPreCreate(CSE_Abstract* E) override;
    void assign_RP(CSE_Abstract* E, game_PlayerState* ps_who) override;

    // A-Life сюжета ЗП работает на сервере (как в одиночной игре), клиенты получают объекты по сети.
    BOOL OnTouch(u16 eid_who, u16 eid_what, BOOL bForced = FALSE) override;
    void OnDetach(u16 eid_who, u16 eid_what) override;
    void OnCreate(u16 id_who) override;
    void on_death(CSE_Abstract* e_dest, CSE_Abstract* e_src) override;
    ALife::_TIME_ID GetStartGameTime() override;
    ALife::_TIME_ID GetGameTime() override;
    float GetGameTimeFactor() override;
    void SetGameTimeFactor(const float fTimeFactor) override;
    void SetGameTimeFactor(ALife::_TIME_ID GameTime, const float fTimeFactor) override;
    bool custom_sls_default() override { return !!m_alife_simulator; }
    void sls_default() override;
    shared_str level_name(const shared_str& server_options) const override;
    void switch_distance(NET_Packet& net_packet, ClientID sender) override;
    void teleport_object(NET_Packet& packet, u16 id) override;

    CALifeSimulator& alife() const { return *m_alife_simulator; }

private:
    CALifeSimulator* m_alife_simulator{};
    bool m_start_valid{};
    Fvector m_start_pos{};
    Fvector m_start_angle{};
};
