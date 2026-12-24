#include "StdAfx.h"
#include "game_sv_defence.h"
#include "xrServer_Objects_ALife_Monsters.h"

game_sv_Defence::game_sv_Defence() { m_type = eGameIDDefence; }

BOOL game_sv_Defence::OnPreCreate(CSE_Abstract* E)
{
    // Трупы сталкеров на картах «Обороны» (декор): им нужна ИИ-карта уровня, которую мобильный движок для этих карт не грузит.
    // Живые мутанты волн создаются отдельно, их это не касается.
    if (smart_cast<CSE_ALifeHumanStalker*>(E))
    {
        Msg("* defence: объект %s (сталкер) пропущен", E->name_replace());
        return FALSE;
    }
    return inherited::OnPreCreate(E);
}
