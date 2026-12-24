////////////////////////////////////////////////////////////////////////////
//	Module 		: stalker_get_distance_planner.h
//	Created 	: 25.07.2007
//  Modified 	: 25.07.2007
//	Author		: Dmitriy Iassenev
//	Description : Stalker get distance planner
////////////////////////////////////////////////////////////////////////////

#pragma once

#include "action_planner_action_script.h"
#include "legacy_save.h"

class CAI_Stalker;

class CStalkerGetDistancePlanner : public CActionPlannerActionScript<CAI_Stalker>
{
private:
    typedef CActionPlannerActionScript<CAI_Stalker> inherited;

private:
    void add_evaluators();
    void add_actions();

public:
    CStalkerGetDistancePlanner(CAI_Stalker* object = 0, LPCSTR action_name = "");
    virtual ~CStalkerGetDistancePlanner();
    virtual void setup(CAI_Stalker* object, CPropertyStorage* storage);
    // Планировщика нет в розничной ТЧ (у ЧН уже есть) -- в её сохранении для него ничего не записано (legacy_save.h).
    void load(IReader& packet) override
    {
        if (!(legacy_save::client_data_version() == legacy_save::SOC_RETAIL_VERSION))
            inherited::load(packet);
    }
};
