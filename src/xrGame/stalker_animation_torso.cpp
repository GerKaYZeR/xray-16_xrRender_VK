////////////////////////////////////////////////////////////////////////////
//	Module 		: stalker_torso_animation.cpp
//	Created 	: 19.11.2004
//  Modified 	: 19.11.2004
//	Author		: Dmitriy Iassenev
//	Description : Torso animations for monster "Stalker"
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "stalker_animation_manager.h"
#include "ai/stalker/ai_stalker.h"
#include "Inventory.h"
#include "Weapon.h"
#include "Missile.h"
#include "object_handler_space.h"
#include "object_handler_planner.h"
#include "stalker_movement_manager_smart_cover.h"
#include "EntityCondition.h"
#include "stalker_animation_data.h"
#include "stalker_animation_manager_impl.h"

const u32 need_look_back_time_interval = 2000;

// Выбор анимации по таблице: пустая строка таблицы (мод с укороченным набором анимаций НПС, 18.11: ТЧ, Galaxy A36, адрес 0x4 в
// unknown_object_animation) раньше давала разыменование нуля. Теперь -- пустой MotionID, анимация просто не назначается.
static MotionID anim_motion_at(const xr_vector<CAniVector>& v, size_t k, size_t i)
{
    if (k >= v.size() || i >= v[k].A.size())
        return MotionID();
    return v[k].A[i];
}

MotionID CStalkerAnimationManager::aim_animation(
    const u32& slot, const xr_vector<CAniVector>& animation, const u32& index) const
{
    if (!m_special_danger_move)
        return (anim_motion_at(animation, 6, index));

    if (slot != 2)
        return (anim_motion_at(animation, 6, index));

    if (animation[6].A.size() < 7)
    {
		//Alundaio: No need for message as many npcs have special danger move and very few don't
#ifndef MASTER_GOLD
        Msg("! cannot find special danger animations for object with visual %s", object().cNameVisual().c_str());
#endif
		//-Alundaio
        return (anim_motion_at(animation, 6, index));
    }

    switch (index)
    {
    case 0: return (anim_motion_at(animation, 6, 4));
    case 2: return (anim_motion_at(animation, 6, 5));
    case 3: return (anim_motion_at(animation, 6, 6));
    default: NODEFAULT;
    }

#ifdef DEBUG
    return (MotionID());
#endif // DEBUG
}

void CStalkerAnimationManager::torso_play_callback(CBlend* blend)
{
    CAI_Stalker* object = (CAI_Stalker*)blend->CallbackParam;
    VERIFY(object);

    CStalkerAnimationManager& animation = object->animation();
    CStalkerAnimationPair& pair = animation.torso();
    pair.on_animation_end();

    if (animation.m_looking_back)
    {
        animation.m_change_direction_time = Device.dwTimeGlobal + need_look_back_time_interval;
        animation.m_looking_back = 0;
    }
}

MotionID CStalkerAnimationManager::no_object_animation(const EBodyState& body_state) const
{
    const CAI_Stalker& stalker = object();
    const stalker_movement_manager_smart_cover& movement = stalker.movement();
    const xr_vector<CAniVector>& animation = m_data_storage->m_part_animations.A[body_state].m_torso.A[0].A;

    if (eMentalStateFree == movement.mental_state())
    {
        VERIFY3(eBodyStateStand == movement.body_state(), "Cannot run FREE animations, when body state is not stand!",
            stalker.cName().c_str());

        if (standing())
            return (anim_motion_at(animation, 9, 1));

        return (anim_motion_at(animation, 7 + movement.movement_type(), 1));
    }

    if (standing())
        return (aim_animation(0, animation, 0));

    if (eMovementTypeWalk == movement.movement_type())
        return (aim_animation(0, animation, 2));

    VERIFY(eMovementTypeRun == movement.movement_type());
    return (aim_animation(0, animation, 3));
}

MotionID CStalkerAnimationManager::unknown_object_animation(u32 slot, const EBodyState& body_state) const
{
    // animation shortcuts
    typedef CStalkerAnimationState STATE;
    const xr_vector<STATE>& part_animations = m_data_storage->m_part_animations.A;
    const xr_vector<CAniVector>& animation = part_animations[body_state].m_torso.A[slot].A;
    const xr_vector<CAniVector>& animation_stand = part_animations[eBodyStateStand].m_torso.A[slot].A;

    // stalker shortcuts
    const CAI_Stalker& stalker = object();
    const stalker_movement_manager_smart_cover& movement = stalker.movement();
    u32 id = stalker.CObjectHandler::planner().current_action_state_id();

    switch (id)
    {
    case ObjectHandlerSpace::eWorldOperatorFire1:
    case ObjectHandlerSpace::eWorldOperatorFire2:
    case ObjectHandlerSpace::eWorldOperatorAim1:
    case ObjectHandlerSpace::eWorldOperatorAim2:
    case ObjectHandlerSpace::eWorldOperatorAimingReady1:
    case ObjectHandlerSpace::eWorldOperatorAimingReady2:
    case ObjectHandlerSpace::eWorldOperatorQueueWait1:
    case ObjectHandlerSpace::eWorldOperatorQueueWait2:
    {
        if (standing())
            return (aim_animation(slot, animation, 0));

        if (eMovementTypeWalk == movement.movement_type())
        {
            if ((body_state == eBodyStateStand) && (slot == 2) && need_look_back())
                return (anim_motion_at(animation, 13 + m_looking_back - 1, 1));
            else
                return (aim_animation(slot, animation, 0));
        }

        if ((body_state == eBodyStateStand) && (slot == 2) && need_look_back())
            return (anim_motion_at(animation, 13 + m_looking_back - 1, 0));

        VERIFY(eMovementTypeRun == movement.movement_type());
        return (aim_animation(slot, animation, 3));
    }

    case ObjectHandlerSpace::eWorldOperatorStrapping: return (anim_motion_at(animation_stand, 11, 0));
    case ObjectHandlerSpace::eWorldOperatorUnstrapping: return (anim_motion_at(animation_stand, 12, 0));
    case ObjectHandlerSpace::eWorldOperatorStrapping2Idle: return (anim_motion_at(animation_stand, 11, 1));
    case ObjectHandlerSpace::eWorldOperatorUnstrapping2Idle: return (anim_motion_at(animation_stand, 12, 1));
    }

    if (eMentalStateFree == movement.mental_state())
    {
        VERIFY3(eBodyStateStand == movement.body_state(), "Cannot run FREE animation when body state is not stand!",
            object().cName().c_str());

        if (standing())
            return (anim_motion_at(animation, 9, 1));

        return (anim_motion_at(animation, 7 + movement.movement_type(), 1));
    }

    if (standing())
        return (aim_animation(slot, animation, 0));

    if (eMovementTypeWalk == movement.movement_type())
        return (aim_animation(slot, animation, 2));

    VERIFY(eMovementTypeRun == movement.movement_type());

    if (eBodyStateStand == movement.body_state())
        return (aim_animation(slot, animation, 3));

    return (aim_animation(slot, animation, 3));
}

MotionID CStalkerAnimationManager::weapon_animation(u32 slot, const EBodyState& body_state)
{
    const xr_vector<CAniVector>& animation = m_data_storage->m_part_animations.A[body_state].m_torso.A[slot].A;

    switch (m_weapon->GetState())
    {
    case CWeapon::eReload:
    {
        switch (m_weapon->GetReloadState())
        {
        case CWeapon::eSubstateReloadBegin: return (anim_motion_at(animation, 4, 0));
        case CWeapon::eSubstateReloadInProcess: return (anim_motion_at(animation, 4, 1));
        case CWeapon::eSubstateReloadEnd: return (anim_motion_at(animation, 4, 2));

        default: NODEFAULT;
        }
#ifdef DEBUG
        return (anim_motion_at(animation, 4, 0));
#endif
    }
    case CWeapon::eShowing: return (torso().select(animation[0].A));
    case CWeapon::eHiding: return (torso().select(animation[3].A));
    case CWeapon::eHidden: return (no_object_animation(body_state));
    case CWeapon::eFire:
    case CWeapon::eFire2:
    {
        CAI_Stalker& stalker = object();
        stalker_movement_manager_smart_cover& movement = stalker.movement();
        if (standing())
            return (anim_motion_at(animation, 1, 0));

        if (eMovementTypeWalk == movement.movement_type())
        {
            if ((body_state == eBodyStateStand) && (slot == 2) && need_look_back())
                return (anim_motion_at(animation, 13 + m_looking_back - 1, 1 /**1**/));
            else
                return (anim_motion_at(animation, 1, 0 /**2**/));
        }

        if ((body_state == eBodyStateStand) && (slot == 2) && need_look_back())
            return (anim_motion_at(animation, 13 + m_looking_back - 1, 0));

        VERIFY(eMovementTypeRun == movement.movement_type());
        return (anim_motion_at(animation, 1, 3));
    }
    }

    return (unknown_object_animation(slot, body_state));
}

MotionID CStalkerAnimationManager::missile_animation(u32 slot, const EBodyState& body_state)
{
    VERIFY(m_missile);

    //	if (body_state == eBodyStateCrouch)
    //		slot						= 0;

    const xr_vector<CAniVector>& animation = m_data_storage->m_part_animations.A[body_state].m_torso.A[slot].A;
    //	const xr_vector<CAniVector>		&animation =
    // m_data_storage->m_part_animations.A[eBodyStateStand].m_torso.A[slot].A;

    switch (m_missile->GetState())
    {
    case CMissile::eShowing: {
#ifdef DEBUG
        if (animation[0].A.empty())
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (torso().select(animation[0].A));
    }
    case CMissile::eHiding: {
#ifdef DEBUG
        if (animation[3].A.empty())
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (torso().select(animation[3].A));
    }
    case CMissile::eThrowStart:
    {
//			Msg						("CMissile::eThrowStart");
#ifdef DEBUG
        if (animation[1].A.empty())
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 1, 0));
    }
    case CMissile::eReady:
    {
//			Msg						("CMissile::eReady");
#ifdef DEBUG
        if (animation[1].A.size() < 2)
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 1, 1));
    }
    case CMissile::eThrow:
    {
//			Msg						("CMissile::eThrow");
#ifdef DEBUG
        if (animation[1].A.size() < 3)
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 1, 2));
    }
    case CMissile::eThrowEnd: {
#ifdef DEBUG
        if (animation[6].A.empty())
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        //			Msg						("CMissile::eThrowEnd");
        return (anim_motion_at(animation, 6, 0));
    }
    case CMissile::eBore: {
#ifdef DEBUG
        if (animation[1].A.size() < 2)
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 1, 1));
    }
    case CMissile::eHidden: {
#ifdef DEBUG
        if (animation[6].A.empty())
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 6, 0));
    }
    case CMissile::eIdle:
    default:
    {
        CAI_Stalker& stalker = object();
        stalker_movement_manager_smart_cover& movement = stalker.movement();
        if (standing())
        {
#ifdef DEBUG
            if (animation[6].A.empty())
            {
                Msg("! visual %s", object().cNameVisual().c_str());
            }
#endif // #ifdef DEBUG
            return (anim_motion_at(animation, 6, 0));
        }

        if (eMovementTypeWalk == movement.movement_type())
        {
#ifdef DEBUG
            if (animation[6].A.size() < 3)
            {
                Msg("! visual %s", object().cNameVisual().c_str());
            }
#endif // #ifdef DEBUG
            return (anim_motion_at(animation, 6, 2));
        }

#ifdef DEBUG
        if (animation[6].A.size() < 4)
        {
            Msg("! visual %s", object().cNameVisual().c_str());
        }
#endif // #ifdef DEBUG
        return (anim_motion_at(animation, 6, 3));
    }
    }
}

MotionID CStalkerAnimationManager::assign_torso_animation()
{
    EBodyState body_state = this->body_state();

    if (!object().inventory().ActiveItem())
        return (no_object_animation(body_state));

    fill_object_info();

    if (m_weapon)
    {
        if (!strapped())
            return (weapon_animation(object_slot(), body_state));

        return (no_object_animation(body_state));
    }

    if (m_missile)
        return (missile_animation(object_slot(), body_state));

    return (unknown_object_animation(object_slot(), body_state));
}
