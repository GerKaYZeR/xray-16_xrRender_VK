////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_story_registry.cpp
//	Created 	: 02.06.2004
//  Modified 	: 02.06.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife story registry
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "alife_story_registry.h"
#include "xrServer_Objects_ALife.h"
#include "ai_space.h"
#include "xrAICore/Navigation/game_graph.h"

CALifeStoryRegistry::~CALifeStoryRegistry() {}
void CALifeStoryRegistry::add(ALife::_STORY_ID id, CSE_ALifeDynamicObject* object, bool no_assert)
{
    if (id == INVALID_STORY_ID)
        return;

#if defined(XR_PLATFORM_ANDROID)
    // «Повелитель Зоны» (Тень Чернобыля) записывал своему переходу-телепорту story_id, равный ID перехода.
    // Сохранение с таким переходом не загружалось, если число совпадало с сюжетным номером другого объекта
    // (R_ASSERT ниже), а без совпадения переход занимал чужой номер. Сюжетным он не бывает: номер снимается.
    if (object->m_story_id == object->ID && smart_cast<CSE_ALifeLevelChanger*>(object))
    {
        Msg("* Переход [%s] из «Повелителя Зоны»: сюжетный номер [%u] снят", object->name_replace(), id);
        object->m_story_id = INVALID_STORY_ID;
        return;
    }
#endif

#ifdef DEBUG
    Msg("Adding Story item ID [%u], Object [%s] at level [%s]", id, object->name_replace(),
        ai().game_graph().header().level(ai().game_graph().vertex(object->m_tGraphID)->level_id()).name().c_str());
#endif

    auto I = m_objects.find(id);
    if (I != m_objects.end())
    {
        R_ASSERT2(no_assert, "Specified story object is already in the Story registry!");
        return;
    }

    m_objects.insert(std::make_pair(id, object));
}
