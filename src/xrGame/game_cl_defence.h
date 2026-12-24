#pragma once

// xrMPE: режим «Defence». Пока скелет поверх Deathmatch (подключение, спавн, чат); правила режима -- в разработке
// (см. docs/xrmpe/RECON.md, классы game_sv/cl_Defence из xrGame.dll мода).
#include "game_cl_deathmatch.h"

class game_cl_Defence : public game_cl_Deathmatch
{
    typedef game_cl_Deathmatch inherited;

public:
    game_cl_Defence();
    ~game_cl_Defence() override = default;
};
