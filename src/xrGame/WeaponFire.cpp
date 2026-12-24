// WeaponFire.cpp: implementation of the CWeapon class.
// function responsible for firing with CWeapon
//////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "Weapon.h"
#include "ParticlesObject.h"
#include "Entity.h"
#include "Actor.h"
#include "CustomMonster.h"
#include "aim_assist.h"
#include "xrMaterialSystem/GameMtlLib.h"
#include "ai/stalker/ai_stalker.h"
#include "agent_manager.h"
#include "memory_manager.h"
#include "visual_memory_manager.h"
#include "enemy_manager.h"

#include "ActorEffector.h"
#include "EffectorShot.h"

#include "Level_Bullet_Manager.h"

#include "game_cl_mp.h"

#define FLAME_TIME 0.05f

float _nrand(float sigma)
{
#define ONE_OVER_SIGMA_EXP (1.0f / 0.7975f)

    if (sigma == 0)
        return 0;

    float y;
    do
    {
        y = -logf(Random.randF());
    } while (Random.randF() > expf(-_sqr(y - 1.0f) * 0.5f));
    if (rand() & 0x1)
        return y * sigma * ONE_OVER_SIGMA_EXP;
    else
        return -y * sigma * ONE_OVER_SIGMA_EXP;
}

void random_dir(Fvector& tgt_dir, const Fvector& src_dir, float dispersion)
{
    float sigma = dispersion / 3.f;
    float alpha = clampr(_nrand(sigma), -dispersion, dispersion);
    float theta = Random.randF(0, PI);
    float r = tan(alpha);
    Fvector U, V, T;
    Fvector::generate_orthonormal_basis(src_dir, U, V);
    U.mul(r * _sin(theta));
    V.mul(r * _cos(theta));
    T.add(U, V);
    tgt_dir.add(src_dir, T).normalize();
}

float CWeapon::GetWeaponDeterioration() { return conditionDecreasePerShot; };
void CWeapon::FireTrace(const Fvector& P, const Fvector& D)
{
    VERIFY(m_magazine.size());

    CCartridge& l_cartridge = m_magazine.back();
    //	Msg("ammo - %s", l_cartridge.m_ammoSect.c_str());
    VERIFY(u16(-1) != l_cartridge.bullet_material_idx);
    //-------------------------------------------------------------
    bool is_tracer = m_bHasTracers && !!l_cartridge.m_flags.test(CCartridge::cfTracer);
    if (is_tracer && !IsGameTypeSingle())
        is_tracer = is_tracer /*&& (m_magazine.size() % 3 == 0)*/ && !IsSilencerAttached();

    l_cartridge.m_flags.set(CCartridge::cfTracer, is_tracer);
    if (m_u8TracerColorID != u8(-1))
        l_cartridge.param_s.u8ColorID = m_u8TracerColorID;
    //-------------------------------------------------------------
    //повысить изношенность оружия с учетом влияния конкретного патрона
    //	float Deterioration = GetWeaponDeterioration();
    //	Msg("Deterioration = %f", Deterioration);
    if (!(psActorFlags.test(AF_NO_WEAPON_WEAR) && smart_cast<CActor*>(H_Parent())))
        ChangeCondition(-GetWeaponDeterioration() * l_cartridge.param_s.impair);

    float fire_disp = 0.f;
    CActor* tmp_actor = NULL;
    if (!IsGameTypeSingle())
    {
        tmp_actor = smart_cast<CActor*>(Level().CurrentControlEntity());
        if (tmp_actor)
        {
            CEntity::SEntityState state;
            tmp_actor->g_State(state);
            if (m_first_bullet_controller.is_bullet_first(state.fVelocity))
            {
                fire_disp = m_first_bullet_controller.get_fire_dispertion();
                m_first_bullet_controller.make_shot();
            }
        }
    }
    if (fsimilar(fire_disp, 0.f))
    {
        // CActor* tmp_actor = smart_cast<CActor*>(Level().CurrentControlEntity());
        if (H_Parent() && (H_Parent() == tmp_actor))
        {
            fire_disp = tmp_actor->GetFireDispertion();
        }
        else
        {
            fire_disp = GetFireDispersion(true);
        }
    }

    bool SendHit = SendHitAllowed(H_Parent());

    // Ствол НПС, стоящего вплотную к стене или за углом, высовывается сквозь неё, и пуля рождалась уже по ту
    // сторону: НПС попадал в игрока сквозь стену, а ответные выстрелы игрока (из глаз) упирались в неё
    // (решение пользователя 13.10, сохранение «Стрельба сквозь стену»). Если между глазами стрелка и дулом
    // лежит статика -- пуля вылетает из глаз и проходит стену по правилам материала, как у игрока.
    Fvector fire_pos = P;
    if (const auto shooter = smart_cast<CCustomMonster*>(H_Parent()); shooter && !smart_cast<CActor*>(shooter))
    {
        const Fvector eye = shooter->eye_matrix.c;
        Fvector to_muzzle;
        to_muzzle.sub(P, eye);
        const float dist = to_muzzle.magnitude();
        if (dist > EPS_L && dist < 3.f && _valid(eye))
        {
            to_muzzle.div(dist);
            collide::rq_result hit;
            if (Level().ObjectSpace.RayPick(eye, to_muzzle, dist, collide::rqtStatic, hit, shooter) && hit.range < dist)
            {
                fire_pos = eye;
                if (g_aim_assist_debug)
                    Msg("* Выстрел %s: дуло за стеной (%.2f м из %.2f), пуля из глаз", shooter->cName().c_str(),
                        hit.range, dist);
            }
        }
    }

    if (g_aim_assist_debug)
    {
        if (const auto stalker = smart_cast<CAI_Stalker*>(H_Parent()); stalker && Actor())
        {
            // У погибшего стрелка (выстрел в момент смерти) зрительной памяти уже нет.
            const u32 seen = stalker->g_Alive() ? stalker->memory().visual().visible_object_time_last_seen(Actor()) : u32(-1);
            // Что лежит между глазами стрелка и центром игрока (материалы статики и прозрачность для зрения).
            Fvector to;
            Fvector ac;
            Actor()->Center(ac);
            to.sub(ac, stalker->eye_matrix.c);
            const float len = to.magnitude();
            string512 mats = "";
            if (len > EPS_L)
            {
                to.div(len);
                collide::ray_defs rd(stalker->eye_matrix.c, to, len, 0, collide::rqtStatic);
                collide::rq_results rs;
                Level().ObjectSpace.RayQuery(rs, rd, nullptr, nullptr, nullptr, stalker);
                for (const collide::rq_result& r : *rs.r_get())
                {
                    const CDB::TRI* tri = Level().ObjectSpace.GetStaticTris() + r.element;
                    const SGameMtl* m = GMLib.GetMaterialByIdx(tri->material);
                    string128 one;
                    xr_sprintf(one, " %s(%.2f@%.1f)", m->m_Name.c_str(), m->fVisTransparencyFactor, r.range);
                    xr_strcat(mats, one);
                }
            }
            Msg("* Выстрел: на луче зрения%s", mats[0] ? mats : " ничего");
            Msg("* Выстрел %s по %s: видит игрока сейчас=%d, видел %d мс назад", stalker->cName().c_str(),
                stalker->memory().enemy().selected() ? stalker->memory().enemy().selected()->cName().c_str() : "-",
                int(stalker->memory().visual().visible_right_now(Actor())),
                seen == u32(-1) ? -1 : int(Device.dwTimeGlobal - seen));
        }
    }

    //выстерлить пулю (с учетом возможной стрельбы дробью)
    for (int i = 0; i < l_cartridge.param_s.buckShot; ++i)
    {
        FireBullet(fire_pos, D, fire_disp, l_cartridge, H_Parent()->ID(), ID(), SendHit, iAmmoElapsed);
    }

    StartShotParticles();

    if (m_bLightShotEnabled)
        Light_Start();

    // Ammo
    m_magazine.pop_back();
    --iAmmoElapsed;

    VERIFY((u32)iAmmoElapsed == m_magazine.size());
}

void CWeapon::StopShooting()
{
    //	SetPending			(TRUE);

    //принудительно останавливать зацикленные партиклы
    if (m_pFlameParticles && m_pFlameParticles->IsLooped())
        StopFlameParticles();

    bWorking = false;
}

void CWeapon::FireEnd()
{
    CShootingObject::FireEnd();
    StopShotEffector();
}

void CWeapon::StartFlameParticles2()
{
    CShootingObject::StartParticles(m_pFlameParticles2, m_sFlameParticles2.c_str(), get_LastFP2());
}
void CWeapon::StopFlameParticles2() { CShootingObject::StopParticles(m_pFlameParticles2); }
void CWeapon::UpdateFlameParticles2()
{
    if (m_pFlameParticles2)
        CShootingObject::UpdateParticles(m_pFlameParticles2, get_LastFP2());
}
