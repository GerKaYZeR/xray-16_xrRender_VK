////////////////////////////////////////////////////////////////////////////
//	Module 		: alife_spawn_registry_inline.h
//	Created 	: 15.01.2003
//  Modified 	: 12.05.2004
//	Author		: Dmitriy Iassenev
//	Description : ALife spawn registry inline functions
////////////////////////////////////////////////////////////////////////////

#pragma once

IC const CALifeSpawnHeader& CALifeSpawnRegistry::header() const { return (m_header); }
IC void CALifeSpawnRegistry::assign_artefact_position(
    CSE_ALifeAnomalousZone* anomaly, CSE_ALifeDynamicObject* object) const
{
    object->m_tGraphID = anomaly->m_tGraphID;
    VERIFY3(anomaly->m_artefact_spawn_count, "Anomaly is outside of the AI-map but is used for artefact generation : ",
        anomaly->name_replace());
    // Аномалия вне ai-карты (в game.spawn мода нет позиций артефактов для неё) или индекс вышел за таблицу: в релизе
    // VERIFY3 выше не работает, и читалась чужая память -- SIGSEGV в spawn_artefacts при новой игре (ТЧ + мод, 18.11).
    // Артефакт остаётся в точке аномалии, в журнале -- какая зона и какие числа.
    if (!anomaly->m_artefact_spawn_count ||
        anomaly->m_artefact_position_offset + anomaly->m_artefact_spawn_count > m_artefact_spawn_positions.size())
    {
        Msg("! Аномалия [%s]: нет позиций артефактов (число %u, смещение %u, всего позиций %u) -- артефакт в точке аномалии",
            anomaly->name_replace(), u32(anomaly->m_artefact_spawn_count), u32(anomaly->m_artefact_position_offset),
            u32(m_artefact_spawn_positions.size()));
        object->o_Position = anomaly->o_Position;
        object->m_tNodeID = anomaly->m_tNodeID;
        object->m_fDistance = 0.f;
        return;
    }
    u32 index = anomaly->m_artefact_position_offset + anomaly->randI(anomaly->m_artefact_spawn_count);
    object->o_Position = m_artefact_spawn_positions[index].level_point();
    object->m_tNodeID = m_artefact_spawn_positions[index].level_vertex_id();
    object->m_fDistance = m_artefact_spawn_positions[index].distance();
#ifdef DEBUG
    if (psAI_Flags.test(aiALife))
    {
        Msg("[LSS] Zone %s[%f][%f][%f] %d: generated artefact position %s[%f][%f][%f]", anomaly->name_replace(),
            VPUSH(anomaly->o_Position), anomaly->m_artefact_position_offset, object->name_replace(),
            VPUSH(object->o_Position));
    }
#endif
}

IC const CALifeSpawnRegistry::SPAWN_GRAPH& CALifeSpawnRegistry::spawns() const { return (m_spawns); }
IC void CALifeSpawnRegistry::process_spawns(SPAWN_IDS& spawns)
{
    std::sort(spawns.begin(), spawns.end());
    spawns.erase(std::unique(spawns.begin(), spawns.end()), spawns.end());
}

IC const ALife::_SPAWN_ID& CALifeSpawnRegistry::spawn_id(const ALife::_SPAWN_STORY_ID& spawn_story_id) const
{
    SPAWN_STORY_IDS::const_iterator I = m_spawn_story_ids.find(spawn_story_id);
    VERIFY2(I != m_spawn_story_ids.end(), "Spawn story id cannot be found");
    return ((*I).second);
}
