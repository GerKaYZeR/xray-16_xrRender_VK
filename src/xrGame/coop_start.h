#pragma once

// xrMPE: точка появления игроков кооператива -- герой из spawn-файла (A-Life его не создаёт).

#include "xrServerEntities/alife_space.h"
#include "xrCore/_vector3d.h"

struct SCoopStart
{
    bool valid{};
    GameGraph::_GRAPH_ID game_vertex{};
    u32 level_vertex{};
    Fvector position{};
    Fvector angle{};
    string64 level{}; // название карты из строки запуска («zaton»)
};

extern SCoopStart g_coop_start;
// Имя сохранения кооператива, которое нужно загрузить («load=» в строке запуска сервера); пусто -- новая игра.
extern char g_coop_load[64];
