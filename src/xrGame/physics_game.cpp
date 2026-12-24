#include "StdAfx.h"
#include "ParticlesObject.h"
#include "xrMaterialSystem/GameMtlLib.h"
#include "Level.h"
#include "GamePersistent.h"
#include "xrPhysics/ExtendedGeom.h"
#include "PhysicsGamePars.h"

#include "xrPhysics/PhysicsExternalCommon.h"
#include "PHSoundPlayer.h"
#include "PhysicsShellHolder.h"
#include "xrPhysics/PHCommander.h"
#include "xrPhysics/MathUtils.h"
#include "xrPhysics/IPHWorld.h"

#include "xrPhysics/PHReqComparer.h"

#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/WallMarkArray.h"
//#ifdef	DEBUG

//#endif
///////////////////////////////////////////////////////////////////////////////////////////////////////
///////////////////////////////////////////////////////////////////////////////////////////////////////
static const float PARTICLE_EFFECT_DIST = 70.f;
static const float SOUND_EFFECT_DIST = 70.f;
const float mass_limit =
    10000.f; // some conventional value used as evaluative param (there is no code restriction on mass)
//////////////////////////////////////////////////////////////////////////////////
static const float SQUARE_PARTICLE_EFFECT_DIST = PARTICLE_EFFECT_DIST * PARTICLE_EFFECT_DIST;
static const float SQUARE_SOUND_EFFECT_DIST = SOUND_EFFECT_DIST * SOUND_EFFECT_DIST;
namespace
{
// Лимит контактных частиц: без него собаки на ступеньках/куча тел давали до 4000 CParticlesObject за кадр
// (cop_b Б8, Honor 70: FPS 9-11). Не больше max_per_frame новых частиц за кадр на весь мир, не чаще раза в
// min_interval мс на одну геометрию, и не больше max_pending ещё не запущенных в этом кадре частиц.
std::mutex s_ps_gate_lock;
xr_unordered_map<const dxGeomUserData*, u32> s_ps_gate_last;
u32 s_ps_gate_frame = u32(-1);
u32 s_ps_gate_count = 0;
constexpr u32 ps_gate_max_per_frame = 6;
constexpr u32 ps_gate_min_interval = 250;
constexpr size_t ps_gate_max_pending = 24;

bool contact_particles_allowed(const dxGeomUserData* data)
{
    const u32 now = Device.dwTimeGlobal;
    const u32 frame = Device.dwFrame;
    std::scoped_lock guard(s_ps_gate_lock);
    if (frame != s_ps_gate_frame)
    {
        s_ps_gate_frame = frame;
        s_ps_gate_count = 0;
    }
    if (s_ps_gate_count >= ps_gate_max_per_frame)
        return false;
    if (data)
    {
        if (s_ps_gate_last.size() > 512)
            s_ps_gate_last.clear();
        u32& last = s_ps_gate_last[data];
        if (last && last <= now && now - last < ps_gate_min_interval)
            return false;
        last = now;
    }
    ++s_ps_gate_count;
    return true;
}
} // namespace

class CPHParticlesPlayCall : public CPHAction
{
    LPCSTR ps_name;

protected:
    dContactGeom c;

public:
    CPHParticlesPlayCall(const dContactGeom& contact, bool invert_n, LPCSTR psn)
    {
        ps_name = psn;
        c = contact;
        if (invert_n)
        {
            c.normal[0] = -c.normal[0];
            c.normal[1] = -c.normal[1];
            c.normal[2] = -c.normal[2];
        }
    }
    virtual void run()
    {
        if (GamePersistent().ps_needtoplay.size() >= ps_gate_max_pending)
            return;
        CParticlesObject* ps = CParticlesObject::Create(ps_name, TRUE);

        Fmatrix pos;
        Fvector zero_vel = {0.f, 0.f, 0.f};
        pos.k.set(*((Fvector*)c.normal));
        Fvector::generate_orthonormal_basis(pos.k, pos.j, pos.i);
        pos.c.set(*((Fvector*)c.pos));

        ps->UpdateParent(pos, zero_vel);
        GamePersistent().ps_needtoplay.push_back(ps);
    };
    virtual bool obsolete() const { return false; }
};
static const float minimal_plane_distance_between_liquid_particles = 0.2f;
class CPHLiquidParticlesPlayCall : public CPHParticlesPlayCall, public CPHReqComparerV
{
    u32 remove_time;
    bool b_called;

public:
    CPHLiquidParticlesPlayCall(const dContactGeom& contact, bool invert_n, LPCSTR psn)
        : CPHParticlesPlayCall(contact, invert_n, psn), b_called(false)
    {
        static const u32 time_to_call_remove = 3000;
        remove_time = Device.dwTimeGlobal + time_to_call_remove;
    }
    const Fvector& position() const { return cast_fv(c.pos); }
private:
    virtual bool compare(const CPHReqComparerV* v) const { return v->compare(this); }
    virtual void run()
    {
        if (b_called)
            return;
        b_called = true;
        CPHParticlesPlayCall::run();
    }
    virtual bool obsolete() const { return Device.dwTimeGlobal > remove_time; }
};

class CPHLiquidParticlesCondition : public CPHCondition, public CPHReqComparerV
{
private:
    virtual bool compare(const CPHReqComparerV* v) const { return v->compare(this); }
    virtual bool is_true() { return true; }
    virtual bool obsolete() const { return false; }
};
class CPHFindLiquidParticlesComparer : public CPHReqComparerV
{
    Fvector m_position;

public:
    CPHFindLiquidParticlesComparer(const Fvector& position) : m_position(position) {}
private:
    virtual bool compare(const CPHReqComparerV* v) const { return v->compare(this); }
    virtual bool compare(const CPHLiquidParticlesCondition* v) const { return true; }
    virtual bool compare(const CPHLiquidParticlesPlayCall* v) const
    {
        VERIFY(v);

        Fvector disp = Fvector().sub(m_position, v->position());
        return disp.x * disp.x + disp.z * disp.z <
            (minimal_plane_distance_between_liquid_particles * minimal_plane_distance_between_liquid_particles);
    }
};

// class CPHLiquidParticlesComparer :
//	public CPHReqComparerV
//{
//	virtual bool			compare							(const	CPHReqComparerV* v)					const	{return
// v->compare(this);}
//	virtual bool			compare							(const	CPHOnesConditionSelfCmpTrue* v)		const	{return
// true;}
//
//};

class CPHWallMarksCall : public CPHAction
{
    // ref_shader pWallmarkShader;
    wm_shader pWallmarkShader;
    Fvector pos;
    CDB::TRI* T;

public:
    // CPHWallMarksCall(const Fvector &p,CDB::TRI* Tri,ref_shader s)
    CPHWallMarksCall(const Fvector& p, CDB::TRI* Tri, const wm_shader& s)
    {
        pWallmarkShader = s;
        pos.set(p);
        T = Tri;
    }
    virtual void run()
    {
        //добавить отметку на материале
        GEnv.Render->add_StaticWallmark(pWallmarkShader, pos, 0.09f, T, Level().ObjectSpace.GetStaticVerts());
    };
    virtual bool obsolete() const { return false; }
};


#if defined(XR_PLATFORM_ANDROID)
// Брошенный предмет иногда «дрожит» на месте: физика каждый шаг находит новый удар о землю, и каждый удар
// играл громкий звук столкновения -- он повторялся без конца (решение пользователя 13.10, все части).
// Считаем звуки ударов на объект: не чаще раза в 0.2 с, а если за 2 с набралось больше 8 ударов, а сам
// предмет почти не сдвинулся -- это дрожь: звуки предмета глушатся на 4 с, а его физика усыпляется
// (после текущего шага, через ph_commander -- посреди шага отключать тело нельзя).
namespace
{
struct contact_noise
{
    u32 last_sound{};
    u32 window_start{};
    u32 hits{};
    Fvector window_pos{};
    u32 muted_until{};
};
// Ключ -- сама геометрия (dxGeomUserData), а не предмет: ph_ref_object у геометрии может висеть на уже
// удалённом предмете (вылет 16.10 на S26: виртуальный вызов по занулённой таблице), так что в обработчике
// удара по нему ходить нельзя. Предмет ищется по указателю среди живых объектов уже после шага физики.
xr_unordered_map<const dxGeomUserData*, contact_noise> s_contact_noise;
std::mutex s_contact_noise_lock;

class CPHCalmJitter final : public CPHAction
{
    IPhysicsShellHolder* m_ref;

public:
    explicit CPHCalmJitter(IPhysicsShellHolder* ref) : m_ref(ref) {}
    void run() override
    {
        CPhysicsShellHolder* holder = nullptr;
        for (u32 i = 0, n = Level().Objects.o_count(); i < n; ++i)
        {
            auto* h = smart_cast<CPhysicsShellHolder*>(Level().Objects.o_get_by_iterator(i));
            if (h && static_cast<IPhysicsShellHolder*>(h) == m_ref)
            {
                holder = h;
                break;
            }
        }
        if (holder && !holder->getDestroy() && !holder->character_physics_support() && holder->PPhysicsShell() &&
            holder->PPhysicsShell()->isActive())
        {
            holder->PPhysicsShell()->set_LinearVel(Fvector().set(0.f, 0.f, 0.f));
            holder->PPhysicsShell()->set_AngularVel(Fvector().set(0.f, 0.f, 0.f));
            holder->PPhysicsShell()->Disable();
            Msg("* Физика: %s дрожал на месте -- усыплён", holder->cName().c_str());
        }
    }
    bool obsolete() const override { return false; }
};

// true -- звук удара можно играть. Предмет не разыменовывается (см. выше); персонажей отсеивает тип физ. объекта.
bool contact_sound_allowed(dxGeomUserData* data, const dContactGeom* c)
{
    if (!data || !data->ph_ref_object || (data->ph_object && data->ph_object->CastType() == CPHObject::tpCharacter))
        return true; // персонажи -- шаги, падения: их не трогаем
    const Fvector pos = cast_fv(c->pos);
    const u32 now = Device.dwTimeGlobal;
    IPhysicsShellHolder* calm_ref = nullptr;
    bool allowed = true;
    {
        std::scoped_lock guard(s_contact_noise_lock);
        if (s_contact_noise.size() > 512)
            s_contact_noise.clear();
        contact_noise& n = s_contact_noise[data];
        if (now < n.muted_until)
            return false;
        if (now - n.window_start > 2000 || n.window_start > now)
        {
            n.window_start = now;
            n.hits = 0;
            n.window_pos = pos;
        }
        ++n.hits;
        if (n.hits > 8 && n.window_pos.distance_to(pos) < 0.5f)
        {
            n.muted_until = now + 4000;
            n.hits = 0;
            calm_ref = data->ph_ref_object;
            allowed = false;
        }
        else if (now - n.last_sound < 200 && n.last_sound <= now)
            allowed = false;
        if (allowed)
            n.last_sound = now;
    }
    if (calm_ref)
        Level().ph_commander().add_call(xr_new<CPHOnesCondition>(), xr_new<CPHCalmJitter>(calm_ref));
    return allowed;
}

// Вылет ЧН 2.11 (АТП, штурм): play_object разыменовывал ph_ref_object прямо в шаге физики, а предмет к этому
// моменту уже удалён -- виртуальный вызов по занулённой таблице (адрес 0x1b8). Звук ставится в очередь, а
// предмет ищется среди живых объектов по указателю уже после шага (так же, как в CPHCalmJitter).
class CPHPlayObjectSound final : public CPHAction
{
    IPhysicsShellHolder* m_ref;
    SGameMtlPair* m_pair;
    Fvector m_pos;

public:
    CPHPlayObjectSound(IPhysicsShellHolder* ref, SGameMtlPair* pair, const Fvector& pos)
        : m_ref(ref), m_pair(pair), m_pos(pos) {}
    void run() override
    {
        for (u32 i = 0, n = Level().Objects.o_count(); i < n; ++i)
        {
            auto* h = smart_cast<CPhysicsShellHolder*>(Level().Objects.o_get_by_iterator(i));
            if (!h || static_cast<IPhysicsShellHolder*>(h) != m_ref)
                continue;
            if (h->getDestroy() || (!h->m_pPhysicsShell && !h->character_physics_support()))
                return;
            if (CPHSoundPlayer* sp = h->ph_sound_player())
                sp->Play(m_pair, m_pos);
            return;
        }
    }
    bool obsolete() const override { return false; }
};
} // namespace
#endif

static void play_object(dxGeomUserData* data, SGameMtlPair* mtl_pair, const dContactGeom* c)
{
    VERIFY(data);
    VERIFY(mtl_pair);
    VERIFY(c);

    auto* phShell = static_cast<CPhysicsShellHolder*>(data->ph_ref_object);
    if (!phShell)
        return;
    if (!phShell->m_pPhysicsShell && !phShell->character_physics_support() || phShell->getDestroy())
        return;

    if (CPHSoundPlayer* sp = phShell->ph_sound_player())
        sp->Play(mtl_pair, *(Fvector*)c->pos);
}

template <class Pars>
IC bool play_liquid_particle_criteria(dxGeomUserData& data, float vel_cret)
{
    if (vel_cret > Pars::vel_cret_particles)
        return true;

    bool controller = !!data.ph_object && data.ph_object->CastType() == CPHObject::tpCharacter;

    return !controller && vel_cret > Pars::vel_cret_particles / 4.f;

    // return false;
    // if( !data.ph_ref_object || !data.ph_ref_object->ObjectPPhysicsShell() )
    //	return false;
    // if( data.ph_ref_object->ObjectPPhysicsShell()->HasTracedGeoms() )
    //	return false;
}

template <class Pars>
void play_particles(float vel_cret, dxGeomUserData* data, const dContactGeom* c, bool b_invert_normal,
    const SGameMtl* static_mtl, LPCSTR ps_name)
{
    VERIFY(c);
    VERIFY(static_mtl);
    bool liquid = !!static_mtl->Flags.test(SGameMtl::flLiquid);

    bool play_liquid = liquid && play_liquid_particle_criteria<Pars>(*data, vel_cret);
    bool play_not_liquid = !liquid && vel_cret > Pars::vel_cret_particles;

    if ((play_not_liquid || play_liquid) && !contact_particles_allowed(data))
        return;

    if (play_not_liquid)
        Level().ph_commander().add_call(xr_new<CPHOnesCondition>(), xr_new<CPHParticlesPlayCall>(*c, b_invert_normal, ps_name));
    else if (play_liquid)
    {
        CPHFindLiquidParticlesComparer find(cast_fv(c->pos));
        if (!Level().ph_commander().has_call(&find, &find))
            Level().ph_commander().add_call(
                xr_new<CPHLiquidParticlesCondition>(), xr_new<CPHLiquidParticlesPlayCall>(*c, b_invert_normal, ps_name));
    }
}

template <class Pars>
void TContactShotMark(CDB::TRI* T, dContactGeom* c)
{
    dxGeomUserData* data = 0;
    float vel_cret = 0;
    bool b_invert_normal = false;
    if (!T || !c)
        return;
    if (!ContactShotMarkGetEffectPars(c, data, vel_cret, b_invert_normal))
        return;
    Fvector to_camera;
    to_camera.sub(cast_fv(c->pos), Device.vCameraPosition);
    float square_cam_dist = to_camera.square_magnitude();
    if (data)
    {
        SGameMtlPair* mtl_pair = GMLib.GetMaterialPairByIndices(T->material, data->material);
        if (mtl_pair)
        {
            if (vel_cret > Pars::vel_cret_wallmark && !mtl_pair->CollideMarks->empty())
            {
                wm_shader WallmarkShader = mtl_pair->CollideMarks->GenerateWallmark();
                Level().ph_commander().add_call(
                    xr_new<CPHOnesCondition>(), xr_new<CPHWallMarksCall>(*((Fvector*)c->pos), T, WallmarkShader));
            }
            if (square_cam_dist < SQUARE_SOUND_EFFECT_DIST)
            {
                SGameMtl* static_mtl = GMLib.GetMaterialByIdx(T->material);
                VERIFY(static_mtl);
                if (!static_mtl)
                    return;
                if (!static_mtl->Flags.test(SGameMtl::flPassable))
                {
                    if (vel_cret > Pars::vel_cret_sound)
                    {
#if defined(XR_PLATFORM_ANDROID)
                        if (!mtl_pair->CollideSounds.empty() && contact_sound_allowed(data, c))
#else
                        if (!mtl_pair->CollideSounds.empty())
#endif
                        {
                            float volume = collide_volume_min +
                                vel_cret * (collide_volume_max - collide_volume_min) /
                                    (_sqrt(mass_limit) * default_l_limit - Pars::vel_cret_sound);
                            ref_sound& randSound =
                                mtl_pair->CollideSounds[Random.randI(mtl_pair->CollideSounds.size())];
                            randSound.play_no_feedback(0, 0, 0, ((Fvector*)c->pos), &volume);
                        }
                    }
                }
                else
                {
                    if (data->ph_ref_object && !mtl_pair->CollideSounds.empty()
#if defined(XR_PLATFORM_ANDROID)
                        && contact_sound_allowed(data, c)
#endif
                    )
                    {
#if defined(XR_PLATFORM_ANDROID)
                        Level().ph_commander().add_call(xr_new<CPHOnesCondition>(),
                            xr_new<CPHPlayObjectSound>(data->ph_ref_object, mtl_pair, cast_fv(c->pos)));
#else
                        play_object(data, mtl_pair, c);
#endif
                    }
                }
            }
            if (square_cam_dist < SQUARE_PARTICLE_EFFECT_DIST && !mtl_pair->CollideParticles.empty())
            {
                SGameMtl* static_mtl = GMLib.GetMaterialByIdx(T->material);
                VERIFY(static_mtl);
                if (!static_mtl)
                    return;
                LPCSTR ps_name = mtl_pair->CollideParticles[::Random.randI(0, mtl_pair->CollideParticles.size())].c_str();
                play_particles<Pars>(vel_cret, data, c, b_invert_normal, static_mtl, ps_name);
            }
        }
    }
}

ContactCallbackFun* ContactShotMark = &TContactShotMark<EffectPars>;
ContactCallbackFun* CharacterContactShotMark = &TContactShotMark<CharacterEffectPars>;
