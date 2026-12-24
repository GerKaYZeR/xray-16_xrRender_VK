#include "StdAfx.h"
#include "alife_space.h"
#include "Hit.h"

#include "xrCore/Animation/Bone.hpp"
#include "xrMessages.h"
#include "Level.h"
#include "xrPhysics/MathUtils.h"
#include "xrEngine/xr_object.h"

#if defined(XR_PLATFORM_ANDROID)
#include "xrNetServer/NET_Shared.h"

// Попадание у оригинального ЧН 1.5.10 (по дампам публичных серверов):
// после силы -- ещё 4 байта (обычно нули), а типы попаданий -- в порядке
// Тени Чернобыля: 2 удар, 3 рана, 4 радиация, 5 пси, 6 химия, 7 взрыв,
// 8 огнестрел.
static constexpr u16 cs_hit_types[] = { ALife::eHitTypeBurn, ALife::eHitTypeShock, ALife::eHitTypeStrike,
    ALife::eHitTypeWound, ALife::eHitTypeRadiation, ALife::eHitTypeTelepatic, ALife::eHitTypeChemicalBurn,
    ALife::eHitTypeExplosion, ALife::eHitTypeFireWound, ALife::eHitTypeWound_2, ALife::eHitTypePhysicStrike,
    ALife::eHitTypeLightBurn }; // 10 -- физический удар, как в ТЧ (у ЧН звуков light_burn нет)

u16 net_cs_hit_type_in(u16 cs) { return cs < std::size(cs_hit_types) ? cs_hit_types[cs] : u16(ALife::eHitTypeMax); }
u16 net_cs_hit_type_out(u16 ours)
{
    for (u16 i = 0; i < std::size(cs_hit_types); ++i)
        if (cs_hit_types[i] == ours)
            return i;
    return ours;
}
// Мы -- клиент сервера 1.5.10. На своём сервере попадания от клиентов
// оригинала переводятся на входе (xrServer::cs_translate_in).
static bool hit_cs_format() { return g_net_original_cs; }
#endif

SHit::SHit(float powerA, Fvector& dirA, IGameObject* whoA, u16 elementA, Fvector p_in_bone_spaceA, float impulseA,
    ALife::EHitType hit_typeA, float armor_piercingA, bool AimBullet) : Time(0), DestID(0), weaponID(0)
{
    power = powerA;
    dir.set(dirA);
    who = whoA;
    if (whoA)
        whoID = whoA->ID();
    else
        whoID = 0;
    boneID = elementA;
    p_in_bone_space.set(p_in_bone_spaceA);
    impulse = impulseA;

    hit_type = hit_typeA;
    armor_piercing = armor_piercingA;
    PACKET_TYPE = 0;
    BulletID = 0;
    SenderID = 0;
    aim_bullet = AimBullet;
    add_wound = true;
}

SHit::SHit() { invalidate(); }
void SHit::invalidate()
{
    Time = 0;
    PACKET_TYPE = 0;
    DestID = 0;

    power = -phInfinity;
    dir.set(-phInfinity, -phInfinity, -phInfinity);
    who = NULL;
    whoID = 0;
    weaponID = 0;

    boneID = BI_NONE;
    p_in_bone_space.set(-phInfinity, -phInfinity, -phInfinity);

    impulse = -phInfinity;
    hit_type = ALife::eHitTypeMax;

    armor_piercing = 0.0f;
    BulletID = 0;
    SenderID = 0;
    aim_bullet = false;
    add_wound = false;
}

bool SHit::is_valide() const { return hit_type != ALife::eHitTypeMax; }
void SHit::GenHeader(u16 PacketType, u16 ID)
{
    DestID = ID;
    PACKET_TYPE = PacketType;
    Time = Level().timeServer();
};

void SHit::Read_Packet(NET_Packet Packet)
{
    u16 type_dummy;
    Packet.r_begin(type_dummy);
    Packet.r_u32(Time);
    Packet.r_u16(PACKET_TYPE);
    Packet.r_u16(DestID);
    Read_Packet_Cont(Packet);
};

void SHit::Read_Packet_Cont(NET_Packet Packet)
{
    Packet.r_u16(whoID);
    Packet.r_u16(weaponID);
    Packet.r_dir(dir);
    Packet.r_float(power);
#if defined(XR_PLATFORM_ANDROID)
    const bool cs = hit_cs_format();
    if (cs)
        std::ignore = Packet.r_u32(); // у 1.5.10 -- лишнее поле после силы
#endif
    Packet.r_u16(boneID);
    Packet.r_vec3(p_in_bone_space);
    Packet.r_float(impulse);
    if (IsGameTypeSingle())
        aim_bullet = Packet.r_u16() != 0;
    else
        aim_bullet = false;
    hit_type = (ALife::EHitType)Packet.r_u16(); // hit type
#if defined(XR_PLATFORM_ANDROID)
    if (cs)
        hit_type = (ALife::EHitType)net_cs_hit_type_in(u16(hit_type));
#endif

    if (hit_type == ALife::eHitTypeFireWound)
    {
        Packet.r_float(armor_piercing);
    }
    if (PACKET_TYPE == GE_HIT_STATISTIC)
    {
        Packet.r_u32(BulletID);
        Packet.r_u32(SenderID);
    }
}

void SHit::Write_Packet_Cont(NET_Packet& Packet)
{
    Packet.w_u16(whoID);
    Packet.w_u16(weaponID);
    Packet.w_dir(dir);
    Packet.w_float(power);
#if defined(XR_PLATFORM_ANDROID)
    const bool cs = hit_cs_format();
    if (cs)
        Packet.w_u32(0);
#endif
    Packet.w_u16(boneID);
    Packet.w_vec3(p_in_bone_space);
    Packet.w_float(impulse);
    if (IsGameTypeSingle())
        Packet.w_u16(aim_bullet != 0);
#if defined(XR_PLATFORM_ANDROID)
    if (cs)
        Packet.w_u16(net_cs_hit_type_out(u16(hit_type & 0xffff)));
    else
#endif
    Packet.w_u16(u16(hit_type & 0xffff));
    if (hit_type == ALife::eHitTypeFireWound)
    {
        Packet.w_float(armor_piercing);
    }
    if (PACKET_TYPE == GE_HIT_STATISTIC)
    {
        Packet.w_u32(BulletID);
        Packet.w_u32(SenderID);
    }
}
void SHit::Write_Packet(NET_Packet& Packet)
{
    Packet.w_begin(M_EVENT);
    Packet.w_u32(Time);
    Packet.w_u16(u16(PACKET_TYPE & 0xffff));
    Packet.w_u16(u16(DestID & 0xffff));

    Write_Packet_Cont(Packet);
};

#ifdef DEBUG
void SHit::_dump()
{
    Msg("SHit::_dump()---begin");
    Log("power=", power);
    Log("impulse=", impulse);
    Log("dir=", dir);
    Log("whoID=", whoID);
    Log("weaponID=", weaponID);
    Log("element=", boneID);
    Log("p_in_bone_space=", p_in_bone_space);
    Log("hit_type=", (int)hit_type);
    Log("armor_piercing=", armor_piercing);
    Msg("SHit::_dump()---end");
}
#endif
