#pragma once

// xrMPE: режим «Defence». Пока скелет поверх Deathmatch (подключение, спавн, чат); правила режима -- в разработке
// (см. docs/xrmpe/RECON.md, классы game_sv/cl_Defence из xrGame.dll мода).
#include "game_sv_deathmatch.h"

class game_sv_Defence : public game_sv_Deathmatch
{
    typedef game_sv_Deathmatch inherited;

public:
    game_sv_Defence();
    ~game_sv_Defence() override = default;

    BOOL OnPreCreate(CSE_Abstract* E) override;
};
