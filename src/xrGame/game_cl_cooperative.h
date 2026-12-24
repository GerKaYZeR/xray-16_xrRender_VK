#pragma once

// xrMPE: клиент кооператива. Без выбора униформы, покупок и командных меток: игрока создаёт сервер.

#include "game_cl_deathmatch.h"

class game_cl_Cooperative : public game_cl_Deathmatch
{
    typedef game_cl_Deathmatch inherited;

public:
    game_cl_Cooperative();
    ~game_cl_Cooperative() override = default;

    pcstr type_name() const override { return "cooperative"; }
    BOOL CanCallSkinMenu() override { return FALSE; }
    BOOL CanCallBuyMenu() override { return FALSE; }
};
