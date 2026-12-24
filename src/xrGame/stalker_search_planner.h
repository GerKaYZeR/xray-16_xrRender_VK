////////////////////////////////////////////////////////////////////////////
//	Module 		: stalker_search_planner.h
//	Created 	: 03.10.2007
//  Modified 	: 03.10.2007
//	Author		: Dmitriy Iassenev
//	Description : Stalker search planner
////////////////////////////////////////////////////////////////////////////

#ifndef STALKER_SEARCH_PLANNER_H_INCLUDED
#define STALKER_SEARCH_PLANNER_H_INCLUDED

#include "action_planner_action_script.h"
#include "legacy_save.h"

class CAI_Stalker;

class CStalkerSearchPlanner : public CActionPlannerActionScript<CAI_Stalker>
{
private:
    typedef CActionPlannerActionScript<CAI_Stalker> inherited;

private:
    void add_evaluators();
    void add_actions();

public:
    CStalkerSearchPlanner(CAI_Stalker* object = 0, LPCSTR action_name = "");
    virtual void setup(CAI_Stalker* object, CPropertyStorage* storage);
    virtual void update();
    virtual void initialize();
    virtual void finalize();
    // Планировщика нет в розничной ТЧ (у ЧН уже есть) -- в её сохранении для него ничего не записано (legacy_save.h).
    void load(IReader& packet) override
    {
        if (!(legacy_save::client_data_version() == legacy_save::SOC_RETAIL_VERSION))
            inherited::load(packet);
    }
};

#endif // STALKER_SEARCH_PLANNER_H_INCLUDED
