////////////////////////////////////////////////////////////////////////////
//	Module 		: script_effector.cpp
//	Created 	: 06.02.2004
//  Modified 	: 06.02.2004
//	Author		: Dmitriy Iassenev
//	Description : XRay Script effector class
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"

#include "script_effector.h"
#include "Actor.h"
#include "ActorEffector.h"

CScriptEffector::~CScriptEffector()
{
#ifdef DEBUG
    Log("CScriptEffector::~CScriptEffector() called");
#endif
}

bool CScriptEffector::Process(SPPInfo& pp) { return (!!process(&pp)); }
bool CScriptEffector::process(SPPInfo* pp) { return (!!inherited::Process(*pp)); }
// Без актёра (скрипт мода ставит эффектор, пока уровень ещё грузится: Gunslinger, перенос database -> gamedata,
// 24.10) прежде был вылет по пустому указателю. Теперь такой эффектор просто не ставится.
void CScriptEffector::Add()
{
    if (!Actor())
    {
        Msg("! Скрипт ставит эффектор %d до появления актёра -- пропущен", int(m_tEffectorType));
        return;
    }
    Actor()->Cameras().AddPPEffector(this);
}
void CScriptEffector::Remove()
{
    if (Actor())
        Actor()->Cameras().RemovePPEffector(m_tEffectorType);
}
