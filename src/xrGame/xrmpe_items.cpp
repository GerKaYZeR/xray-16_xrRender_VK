#include "pch_script.h"

#include "xrmpe_items.h"
#include "xrServer_script_macroses.h"

void CSE_ALifeItemGuitar::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        luabind_class_item1(CSE_ALifeItemGuitar, "cse_alife_item_guitar", CSE_ALifeItem)
    ];
}

void CSE_ALifeBloodsucker::script_register(lua_State* luaState)
{
    using namespace luabind;

    module(luaState)
    [
        luabind_class_monster1(CSE_ALifeBloodsucker, "cse_alife_bloodsucker", CSE_ALifeMonsterBase)
    ];
}
