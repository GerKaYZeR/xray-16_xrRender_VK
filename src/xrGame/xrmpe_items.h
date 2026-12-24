#pragma once

// xrMPE: серверные классы предметов и монстров, на которые ссылаются скрипты мода (se_item.script, se_monster.script).
// Игровой логики у них пока нет: это те же CSE_ALifeItem / CSE_ALifeMonsterBase, видимые из Lua под именами мода.

#include "xrServer_Objects_ALife_Items.h"
#include "xrServer_Objects_ALife_Monsters.h"

class CSE_ALifeItemGuitar : public CSE_ALifeItem
{
public:
    CSE_ALifeItemGuitar(LPCSTR section) : CSE_ALifeItem(section) {}
    ~CSE_ALifeItemGuitar() override = default;

public:
    DECLARE_SCRIPT_REGISTER_FUNCTION(CSE_ALifeItem);
};

class CSE_ALifeBloodsucker : public CSE_ALifeMonsterBase
{
public:
    CSE_ALifeBloodsucker(LPCSTR section) : CSE_ALifeMonsterBase(section) {}
    ~CSE_ALifeBloodsucker() override = default;

public:
    DECLARE_SCRIPT_REGISTER_FUNCTION(CSE_ALifeMonsterBase);
};
