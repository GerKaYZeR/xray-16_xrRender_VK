#include "StdAfx.h"
#include "aim_assist.h"

#include "Actor.h"
#include "Inventory.h"
#include "Weapon.h"
#include "WeaponKnife.h"
#include "WeaponBinoculars.h"
#include "WeaponMagazinedWGrenade.h"
#include "UIGameCustom.h"
#include "Level.h"
#include "ai/monsters/basemonster/base_monster.h"
#include "ai/stalker/ai_stalker.h"
#include "ai/crow/ai_crow.h"
#include "xrEngine/CameraBase.h"
#include "xrEngine/xr_input.h"
#include "Include/xrRender/Kinematics.h"
#include "xrMaterialSystem/GameMtlLib.h"

// Помощь в прицеливании.
//
// Пальцем точно целиться трудно, и мобильные шутеры доводят прицел сами.
// Enhanced Edition держала для этого настройки (autoaim_enabled, сила,
// «сопровождение цели») и пределы скорости доворота камеры
// (autoaim_speed_x/y = 0.5, 3.14 рад/с в system.ltx), но сама логика жила в
// её исполняемом файле. Здесь она написана заново по тем же пределам.
//
// Уровни:
//  - слабая: доводит к голове, только если прицел уже почти на ней;
//  - средняя: то же, но срабатывает с большего расстояния от цели;
//  - сильная: срабатывает издалека, а по воронам -- в точку упреждения, куда
//    пуля долетит одновременно с птицей.
// Цели -- только враги: сталкеры с враждебным отношением и мутанты. Нейтралы
// и друзья не трогаются.
//
// Решения пользователя 28.09:
//  - только те враги, которых видит сам игрок: луч от камеры проходит
//    сквозь материалы так же, как зрение ИИ (прозрачность материала), и
//    стена, камень, машина цель закрывают;
//  - точка -- голова (основание черепа), а не ближайшая часть тела;
//  - если игрок сам уводит прицел от цели, помощь не тянет его обратно:
//    на полсекунды она отключается.
#if defined(XR_PLATFORM_ANDROID)
u32 g_aim_assist = 2; // на планшете -- средняя
// У геймпада -- своя настройка (как в Enhanced Edition): выбор для пальца её не меняет.
u32 g_aim_assist_pad = 2;
#else
u32 g_aim_assist = 0;
#endif
#if defined(XR_PLATFORM_ANDROID)
int g_aim_autofire = 0;
int g_aim_no_recoil = 0;
int g_aim_crows = 0;
#endif
int g_aim_assist_debug = 0; // 1 -- в журнал: что закрывает каждую цель (материалы на луче), раз в полсекунды
int g_aim_assist_bush = 4; // граней листвы на луче, сквозь которые помощь ещё работает (aim_assist_bush)

namespace
{
struct assist_level
{
    float cone_deg;  // насколько близко к цели должен быть прицел, чтобы помочь
    float keep_deg;  // и насколько далеко уже выбранную цель ещё держать
    float range;     // дальше этого не помогаем
    float crow_range; // вороны -- до этого расстояния
    float gain;      // как быстро доводит (доля ошибки в секунду)
    bool limbs;      // руки и ноги -- тоже цели
    bool crows;      // вороны, с упреждением
    float speed;     // во сколько раз быстрее доворот: слабая -- как раньше, средняя и сильная -- быстрее (25.10)
};

constexpr assist_level kLevels[4] =
{
    {},
    { 2.5f, 3.5f, 25.f, 0.f, 4.f, false, false, 1.f },  // слабая
    { 5.5f, 7.5f, 40.f, 0.f, 6.f, false, false, 1.6f },  // средняя
    { 12.f, 15.f, 60.f, 80.f, 9.f, false, true, 2.4f },  // сильная
};

// Пределы скорости доворота -- из system.ltx Enhanced Edition.
constexpr float kSpeedMin = 0.5f;
constexpr float kSpeedMax = 3.14f;

enum class target_kind : u8
{
    human,
    monster,
    crow,
};

// Движение ворон: скорость -- по смещению между кадрами, сглаженная.
struct motion
{
    Fvector position{};
    Fvector velocity{};
    u32 time{};
    float seconds{}; // точное время -- для скорости: миллисекунды на 120 Гц дают до 10% ошибки
};
xr_map<u16, motion> s_motion;
u16 s_target = u16(-1);
// Точка, к которой доводим (сглаженная), и номер точки тела (голова, грудь, таз) у текущей цели.
// Без этого точка прыгала между головой и грудью, а у мечущегося полтергейста -- за ним, и камера мелко
// дёргалась каждый кадр, а инерция худа раскачивала оружие (20.10, видео бетатестера из X-18 и X-16).
Fvector s_aim_point{};
u32 s_point_index = u32(-1);
// Ошибка меньше этой -- не доводим: иначе камера повторяет каждое покачивание кости цели.
constexpr float kDeadZone = 0.006f; // ~0,35 градуса

// Куда нужно было смотреть в прошлом кадре -- чтобы знать, как быстро цель
// уходит из прицела (только для ворон).
struct aim_history
{
    u16 target{ u16(-1) };
    float yaw{}, pitch{};
    float yaw_rate{}, pitch_rate{}; // рад/с, сглаженные
};
aim_history s_history;

// Углы камеры сразу после нашей доводки: всё, на что они изменились к
// следующему кадру, -- рука игрока.
struct user_input
{
    bool valid{};
    float yaw{}, pitch{};
    u32 suppressed_until{};
};
user_input s_user;

// Сколько пропускает луч до цели: 1 -- чисто, 0 -- закрыто.
struct sight_params
{
    IGameObject* target;
    float vis;
    int foliage{}; // граней листвы на луче
};
// Строже, чем у ИИ (0.4): ИИ видит сквозь листву и решётки, а игрок цель за
// ними не различает, и прицел тянуло к невидимому врагу (решение 2.10).
constexpr float kSightThreshold = 0.6f;
// Материал, сквозь который игрок цель не различает, закрывает её целиком, как стена: у куста прозрачность
// 0.7, и одна его грань гасила видимость лишь до 0.7 -- кабан за кустом оставался «виден» (решение пользователя
// 13.10: за кустами помощи нет). Сквозь почти прозрачное (сетка-рабица 0.95, стекло объектов 1.0) -- видно.
constexpr float kSeeThrough = 0.9f;

// Отладка (aim_assist_debug 1): что встретил луч.
xr_string s_sight_trace;

// Насколько выше кости головы целиться в человека, м.
constexpr float kHumanHeadLift = 0.08f;

bool sight_callback(collide::rq_result& result, LPVOID data)
{
    auto* params = static_cast<sight_params*>(data);
    if (result.O == params->target)
        return true; // своё тело цель не закрывает
    float vis = 1.f;
    if (result.O)
    {
        // Любой другой объект -- человек, мутант, труп, ящик, машина -- игрок
        // насквозь не видит, как бы ни звался материал его кости.
        vis = 0.f;
    }
    else
    {
        const CDB::TRI* tri = Level().ObjectSpace.GetStaticTris() + result.element;
        const SGameMtl* mtl = GMLib.GetMaterialByIdx(tri->material);
        vis = mtl->fVisTransparencyFactor < kSeeThrough ? 0.f : mtl->fVisTransparencyFactor;
        // Листва (проходимый материал с неполной прозрачностью): сквозь редкий куст врага видно, сквозь пышный --
        // нет (решение пользователя 19.10 вместо «за кустами помощи нет» от 13.10). Густоту меряем числом граней
        // листвы на луче: редкий куст луч прошивает через пару граней, пышный -- через много.
        if (mtl->Flags.is(SGameMtl::flPassable) && mtl->fVisTransparencyFactor < kSeeThrough)
            vis = ++params->foliage <= g_aim_assist_bush ? 1.f : 0.f;
        // Материал, который пуля не пробивает (стена, бетон, кирпич), закрывает цель, что бы ни стояло у него в
        // «прозрачности для зрения»: помощь работала через стены (18.10). Проходимое (кусты) и простреливаемое
        // (сетка, стекло) -- по прозрачности, как прежде.
        if (!mtl->Flags.is(SGameMtl::flPassable) && mtl->fShootFactor < 0.5f)
            vis = 0.f;
        if (g_aim_assist_debug)
        {
            char sf[64];
            xr_sprintf(sf, " (vis %.2f shoot %.2f pass %d, листва %d)", mtl->fVisTransparencyFactor, mtl->fShootFactor,
                int(mtl->Flags.is(SGameMtl::flPassable)), params->foliage);
            s_sight_trace += " ";
            s_sight_trace += mtl->m_Name.c_str();
            s_sight_trace += sf;
        }
    }
    if (g_aim_assist_debug && result.O)
    {
        s_sight_trace += " obj:";
        s_sight_trace += result.O->cName().c_str();
    }
    params->vis *= vis;
    return params->vis > kSightThreshold;
}

bool enemy_of(CActor* actor, IGameObject* object, target_kind& kind)
{
    if (object == actor)
        return false;
    if (auto crow = smart_cast<CAI_Crow*>(object))
    {
        kind = target_kind::crow;
        return crow->g_Alive();
    }
    auto alive = smart_cast<CEntityAlive*>(object);
    if (!alive || !alive->g_Alive())
        return false;
    if (auto monster = smart_cast<CBaseMonster*>(object))
    {
        kind = target_kind::monster;
        // Красная подсветка -- это отношение, а не нападение: у баржи Ноя пёсевдопёс помечен врагом,
        // но не тронет, пока не выстрелят в него или в Ноя. Целимся только в тех, кто нас уже
        // выбрал целью.
        return monster->EnemyMan.get_enemy() == actor;
    }
    if (auto stalker = smart_cast<CAI_Stalker*>(object))
    {
        kind = target_kind::human;
        // Раненый лежит и просит аптечку -- он уже не опасен, не целимся.
        if (stalker->wounded())
            return false;
#if defined(XR_PLATFORM_ANDROID)
        // Халецкий (командир военных, «komandir_military»): помощь на него отключена совсем
        // (решение пользователя 18.10 -- она тянула к нему даже через стену).
        {
            string64 nm;
            xr_strcpy(nm, stalker->cName().c_str());
            xr_strlwr(nm);
            if (strstr(nm, "komandir_military") || strstr(nm, "halec") || strstr(nm, "halek"))
                return false;
        }
#endif
        return stalker->is_relation_enemy(actor);
    }
    return false;
}

// Точки тела для проверки видимости.
void body_points(IGameObject* object, xr_vector<Fvector>& out)
{
    out.clear();
    IKinematics* bones = object->Visual() ? object->Visual()->dcast_PKinematics() : nullptr;
    if (!bones)
        return;
    for (pcstr name : { "bip01_head", "bip01_spine2", "bip01_pelvis", "bip01_l_forearm", "bip01_r_forearm" })
    {
        const u16 id = bones->LL_BoneID(name);
        if (id == BI_NONE)
            continue;
        Fmatrix m;
        m.mul_43(object->XFORM(), bones->LL_GetTransform(id));
        out.push_back(m.c);
    }
}

void aim_points(IGameObject* object, target_kind kind, const assist_level& level, xr_vector<Fvector>& out)
{
    out.clear();
    IKinematics* bones = object->Visual() ? object->Visual()->dcast_PKinematics() : nullptr;
    const auto bone = [&](pcstr name)
    {
        const u16 id = bones->LL_BoneID(name);
        if (id == BI_NONE)
            return;
        Fmatrix m;
        m.mul_43(object->XFORM(), bones->LL_GetTransform(id));
        out.push_back(m.c);
    };
    if (kind != target_kind::crow && bones)
    {
        bone("bip01_head");
        // Кость головы -- основание черепа: пули уходили в шею. У людей точка -- выше, к середине головы
        // (решение пользователя 13.10). Вверх по миру: стоя, присев и в укрытии голова держится прямо.
        if (kind == target_kind::human && !out.empty())
            out.back().y += kHumanHeadLift;
        // Голова за укрытием -- целимся в то, что видно: грудь, затем таз (проверка видимости -- при выборе).
        bone("bip01_spine2");
        bone("bip01_pelvis");
        if (out.empty())
            bone("bip01_spine1");
        if (level.limbs)
        {
            bone("bip01_l_forearm");
            bone("bip01_r_forearm");
            bone("bip01_l_calf");
            bone("bip01_r_calf");
        }
    }
    if (out.empty())
    {
        Fvector centre;
        object->Center(centre);
        out.push_back(centre);
    }
}

// Сколько летит пуля до расстояния distance. Модель -- как у пуль движка
// (Level_Bullet_Manager): скорость падает линейно, v = v0 * (1 - k t), откуда
// путь x = v0 * (t - k t^2 / 2).
float flight_time(float distance, float speed, float resistance)
{
    if (speed <= 1.f)
        return 0.f;
    if (resistance <= EPS)
        return distance / speed;
    const float share = 2.f * resistance * distance / speed;
    if (share >= 1.f)
        return 1.f / resistance; // дальше пуля не долетает
    return (1.f - _sqrt(1.f - share)) / resistance;
}

// Куда целиться по вороне, чтобы пуля и птица встретились.
Fvector lead_point(const Fvector& from, const Fvector& at, const Fvector& velocity, CWeapon* weapon)
{
    static const float gravity = pSettings->line_exist("bullet_manager", "gravity_const")
        ? pSettings->r_float("bullet_manager", "gravity_const") : 9.81f;
    static const float default_resistance = pSettings->line_exist("bullet_manager", "air_resistance_k")
        ? pSettings->r_float("bullet_manager", "air_resistance_k") : 0.f;
    // Скорость и сопротивление -- как их берёт выстрел (CShootingObject,
    // CCartridge): скорость из секции оружия, сопротивление -- патрона,
    // умноженное на множитель оружия.
    const shared_str& section = weapon->cNameSect();
    const float speed = pSettings->line_exist(section, "bullet_speed") ? pSettings->r_float(section, "bullet_speed")
                                                                        : 1000.f;
    float resistance = default_resistance;
    if (weapon->GetAmmoType() < weapon->m_ammoTypes.size())
    {
        const shared_str& ammo = weapon->m_ammoTypes[weapon->GetAmmoType()];
        if (pSettings->line_exist(ammo, "k_air_resistance"))
            resistance = pSettings->r_float(ammo, "k_air_resistance");
    }
    if (pSettings->line_exist(section, "air_resistance_factor"))
        resistance *= pSettings->r_float(section, "air_resistance_factor");

    Fvector point = at;
    float t = 0.f;
    for (int i = 0; i < 4; ++i)
    {
        t = flight_time(from.distance_to(point), speed, resistance);
        point.mad(at, velocity, t);
    }
    // Пуля за это время опустится -- берём выше на столько же.
    point.y += 0.5f * gravity * t * t;
    return point;
}

#if defined(XR_PLATFORM_ANDROID)
// «Мирные враги» для автоогня: помечены враждебными, но не нападают (Халецкий, рядовой Овечко, псособака
// Лесси). Помощь на Халецкого и так не тянет -- автоогонь проверяет ещё раз, по имени и профилю.
bool peaceful_enemy(IGameObject* object)
{
    string256 nm;
    xr_strcpy(nm, object->cName().c_str());
    if (auto owner = smart_cast<CInventoryOwner*>(object))
    {
        xr_strcat(nm, " ");
        xr_strcat(nm, owner->CharacterInfo().Profile().c_str());
    }
    xr_strlwr(nm);
    for (pcstr key : { "komandir_military", "halec", "halek", "ovechk", "lessie", "lassie", "lessi_" })
        if (strstr(nm, key))
            return true;
    return false;
}

// Автоогонь: держим «огонь» оружия, пока прицел на цели.
u16 s_autofire_weapon = u16(-1);
u32 s_autofire_since = 0;

void autofire_release()
{
    if (s_autofire_weapon == u16(-1))
        return;
    if (auto w = smart_cast<CWeapon*>(Level().Objects.net_Find(s_autofire_weapon)))
        w->Action(kWPN_FIRE, CMD_STOP);
    s_autofire_weapon = u16(-1);
}

// Автоматический огонь -- очередями, как стреляет человек: 0,35 с огня, 0,25 с пауза (22.10, бетатестер ЗП:
// «сильно интенсивно стреляет»). Непрерывная очередь уводила ствол отдачей выше цели, а огонь продолжался.
constexpr u32 AUTOFIRE_BURST_MS = 350;
constexpr u32 AUTOFIRE_PAUSE_MS = 250;
u32 s_autofire_pause_until = 0;

// Диагностика автоогня (18.11, Poco X5, ЗП: «прицел красный, огня нет»): причина, по которой выстрел не пошёл, пишется в журнал
// при смене причины, но не чаще раза в 1,2 с. По строкам «Автоогонь:» видно, какое условие держит спуск.
static void af_diag(const char* reason, CWeapon* weapon, float error, float cone, float dist)
{
    static const char* last = nullptr;
    static u32 last_ms = 0;
    const u32 now = Device.dwTimeGlobal;
    if (last == reason && now - last_ms < 1200)
        return;
    if (last != reason || now - last_ms >= 1200)
    {
        last = reason;
        last_ms = now;
        Msg("* Автоогонь: %s | оружие id %u состояние %d режим %d патронов %d | ошибка %.2f град, конус %.2f град, дистанция %.1f м",
            reason, weapon ? u32(weapon->ID()) : 0u, weapon ? int(weapon->GetState()) : -1,
            weapon ? weapon->GetCurrentFireMode() : -9, weapon ? int(weapon->GetAmmoElapsed()) : -1, rad2deg(error),
            rad2deg(cone), dist);
    }
}
static float s_af_error = 0.f, s_af_cone = 0.f, s_af_dist = 0.f;
static void af_gate(const char* reason) { af_diag(reason, nullptr, 0.f, 0.f, 0.f); }

void autofire_hold(CWeapon* weapon)
{
    if (Device.dwTimeGlobal < s_autofire_pause_until)
    {
        af_diag("пауза между очередями", weapon, s_af_error, s_af_cone, s_af_dist);
        return;
    }
    // Спуск нажат давно, а оружие не стреляет и не перезаряжается: команда «огонь» не принята (состояние оружия)
    if (s_autofire_weapon == weapon->ID() && Device.dwTimeGlobal - s_autofire_since > 600 &&
        weapon->GetState() != CWeapon::eFire && weapon->GetCurrentFireMode() <= 0)
        af_diag("огонь нажат, но оружие не стреляет (состояние не «огонь»)", weapon, s_af_error, s_af_cone, s_af_dist);
    if (s_autofire_weapon != weapon->ID())
    {
        autofire_release();
        weapon->Action(kWPN_FIRE, CMD_START);
        s_autofire_weapon = weapon->ID();
        s_autofire_since = Device.dwTimeGlobal;
        return;
    }
    if (weapon->GetCurrentFireMode() <= 0 && Device.dwTimeGlobal - s_autofire_since > AUTOFIRE_BURST_MS)
    {
        autofire_release();
        s_autofire_pause_until = Device.dwTimeGlobal + AUTOFIRE_PAUSE_MS;
        return;
    }
    // Одиночный огонь (пистолеты, винтовки, режим «1»): спуск отпускаем и жмём снова, как палец по кнопке.
    if (weapon->GetCurrentFireMode() > 0 && weapon->GetState() == CWeapon::eIdle &&
        Device.dwTimeGlobal - s_autofire_since > 120)
    {
        weapon->Action(kWPN_FIRE, CMD_STOP);
        weapon->Action(kWPN_FIRE, CMD_START);
        s_autofire_since = Device.dwTimeGlobal;
    }
}
#endif

#if defined(XR_PLATFORM_ANDROID)
// Автоогонь не стреляет, если у линии огня живой не-враг (нейтрал, друг, напарник): пуля с разбросом или
// промах задевали союзника и убивали его (бетатестеры 22.10). Зазор -- полметра плюс разброс на этой дальности.
bool friend_in_line_of_fire(CActor* actor, const Fvector& from, const Fvector& to, IGameObject* target)
{
    Fvector dir;
    dir.sub(to, from);
    const float len = dir.magnitude();
    if (len < EPS_L)
        return false;
    dir.div(len);
    const u32 count = Level().Objects.o_count();
    for (u32 i = 0; i < count; ++i)
    {
        IGameObject* object = Level().Objects.o_get_by_iterator(i);
        if (!object || object == actor || object == target)
            continue;
        auto stalker = smart_cast<CAI_Stalker*>(object);
        if (!stalker || !stalker->g_Alive() || stalker->is_relation_enemy(actor))
            continue;
        Fvector center;
        object->Center(center);
        Fvector rel;
        rel.sub(center, from);
        const float along = rel.dotproduct(dir);
        if (along < 0.f || along > len + 3.f) // за спиной или далеко за целью
            continue;
        Fvector closest;
        closest.mad(from, dir, along);
        const float clearance = 0.5f + along * 0.02f;
        // Человек -- вертикальный столб: по высоте допуск шире (центр на уровне пояса, рост ~1,8 м).
        const float dx = center.x - closest.x, dz = center.z - closest.z, dy = center.y - closest.y;
        if (dx * dx + dz * dz < clearance * clearance && std::abs(dy) < 0.9f + clearance)
        {
            static u32 s_logged_until = 0;
            if (Device.dwTimeGlobal > s_logged_until)
            {
                s_logged_until = Device.dwTimeGlobal + 2000;
                Msg("* Автоогонь: не стреляю -- на линии огня %s (не враг)", object->cName().c_str());
            }
            return true;
        }
    }
    return false;
}
#endif

bool line_of_sight(CActor* actor, const Fvector& from, const Fvector& to, IGameObject* target)
{
    Fvector dir;
    dir.sub(to, from);
    const float distance = dir.magnitude();
    if (distance < EPS_L)
        return true;
    dir.div(distance);
    // Как зрение ИИ (Feel::Vision): статика, объекты и препятствия, и каждый
    // пересечённый материал гасит видимость своей прозрачностью.
    // Без отсечения задних граней: перекрытие, на которое луч попал снизу,
    // с отсечением его пропускало, и цель за стеной оказывалась «видимой».
    const collide::ray_defs ray(from, dir, distance, 0,
        collide::rq_target(collide::rqtStatic | collide::rqtObject | collide::rqtObstacle));
    sight_params params{ target, 1.f };
    static collide::rq_results storage;
    storage.r_clear();
    Level().ObjectSpace.RayQuery(storage, ray, sight_callback, &params, nullptr, actor);
    return params.vis > kSightThreshold;
}
} // namespace

#if defined(XR_PLATFORM_ANDROID)
bool aim_assist_active()
{
    if (!pInput)
        return false;
    if (pInput->IsCurrentInputTypeController())
        return g_aim_assist_pad != 0;
    return pInput->TouchIsPrimary() && g_aim_assist != 0;
}

void aim_assist_after_recoil(CCameraBase* camera)
{
    if (s_user.valid && camera)
    {
        s_user.yaw = camera->yaw;
        s_user.pitch = camera->pitch;
    }
}

// Отдача (подброс камеры эффектором выстрела и возврат) -- не рука игрока и не ошибка прицела. Раньше помощь
// подтягивала камеру к цели, пока подброс ещё не вернулся, и срезала его (жалоба «отдача не как в оригинале»).
// Теперь, пока эффектор активен и ещё 150 мс после, камеру помощь не крутит (цель и автоогонь считаются).
static u32 s_recoil_until = 0;

void aim_assist_note_recoil(bool active)
{
    if (active)
        s_recoil_until = Device.dwTimeGlobal + 150;
}

void aim_assist_release() { autofire_release(); }
#endif

void aim_assist_update(CActor* actor, CCameraBase* camera, float dt)
{
#if defined(XR_PLATFORM_ANDROID)
    // Автоогонь держится, только пока этот кадр его подтверждает: любой ранний выход отпускает спуск.
    bool autofire_now = false;
    struct autofire_guard
    {
        bool& on;
        ~autofire_guard()
        {
            if (!on)
                autofire_release();
        }
    } autofire_scope{ autofire_now };
#endif
    u32 strength = g_aim_assist;
#if defined(XR_PLATFORM_ANDROID)
    // Мышью целятся сами -- помогаем пальцу (aim_assist) и геймпаду (aim_assist_pad).
    if (!pInput)
        return;
    if (pInput->IsCurrentInputTypeController())
        strength = g_aim_assist_pad;
    else if (!pInput->TouchIsPrimary())
    {
        if (g_aim_autofire)
            af_gate("ввод не сенсорный (экран не основной ввод)");
        return;
    }
#endif
    if (!strength || strength >= std::size(kLevels) || dt <= 0.f || !actor || !camera)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (g_aim_autofire && !strength)
            af_gate("помощь в прицеливании выключена (сила 0) -- автоогонь не работает");
#endif
        return;
    }
    if (!actor->g_Alive() || Device.Paused())
        return;

    auto weapon = smart_cast<CWeapon*>(actor->inventory().ActiveItem());
    if (!weapon || smart_cast<CWeaponKnife*>(weapon) || smart_cast<CWeaponBinoculars*>(weapon))
        return;

    const assist_level& level = kLevels[strength];
    const Fvector from = camera->Position();
    const Fvector view = camera->Direction();

    // Рука игрока за кадр: насколько камера ушла от того места, где мы её
    // оставили. Быстро уводит от цели -- помощь на полсекунды замолкает.
    const u32 now_ms = Device.dwTimeGlobal;
    float user_yaw = 0.f, user_pitch = 0.f;
    if (s_user.valid)
    {
        user_yaw = angle_normalize_signed(camera->yaw - s_user.yaw);
        user_pitch = angle_normalize_signed(camera->pitch - s_user.pitch);
    }
    s_user.valid = false;
    // Часы игры после загрузки сохранения начинаются заново: старая метка из прошлой сессии
    // отключала бы помощь надолго (дальше полусекунды отсчёт вперёд не бывает).
    if (s_user.suppressed_until > now_ms + 600)
        s_user.suppressed_until = 0;
#if defined(XR_PLATFORM_ANDROID)
    // Метка отдачи из прошлой сессии (часы игры начались заново) -- сбросить.
    if (s_recoil_until > now_ms + 600)
        s_recoil_until = 0;
    const bool recoil_busy = now_ms < s_recoil_until;
    // Отдача сама уводит камеру -- это не рука игрока: чуть дольше самой отдачи «увод от цели» не считается.
    // Раньше после первого выстрела из мощного оружия с сильной отдачей (Чейзер-13, Отбойник) помощь замолкала на
    // полсекунды (бетатестеры, 5.11).
    const bool recoil_recent = now_ms < s_recoil_until + 350;
#else
    const bool recoil_busy = false;
    const bool recoil_recent = false;
#endif
    if (now_ms < s_user.suppressed_until)
    {
#if defined(XR_PLATFORM_ANDROID)
        if (g_aim_autofire)
            af_gate("помощь приостановлена: игрок ведёт прицел от цели");
#endif
        s_target = u16(-1);
        s_history.target = u16(-1);
        return;
    }
    const float cone = deg2rad(level.cone_deg);
    const float keep = deg2rad(level.keep_deg);

    static xr_vector<IGameObject*> nearby;
    static xr_vector<Fvector> points;
    nearby.clear();
    Level().ObjectSpace.GetNearest(nearby, from, std::max(level.range, level.crow_range), actor);

    const u32 now = Device.dwTimeGlobal;
    IGameObject* best = nullptr;
    Fvector best_point{};
    u32 best_index = u32(-1);
    float best_angle = flt_max;

    for (IGameObject* object : nearby)
    {
        target_kind kind;
        if (!enemy_of(actor, object, kind))
            continue;
#if defined(XR_PLATFORM_ANDROID)
        // Вороны -- отдельным переключателем (21.10), на любой силе; в ТЧ ворон не убить.
        if (kind == target_kind::crow && (!g_aim_crows || ShadowOfChernobylMode))
            continue;
#else
        if (kind == target_kind::crow && !level.crows)
            continue;
#endif

        // Уже выбранную цель держим дольше -- иначе прицел прыгал бы между
        // соседями.
        const bool current = object->ID() == s_target;
        const float limit = current ? keep : cone;

        // Грубая проверка по центру: далеко от прицела -- дальше не смотрим.
        Fvector centre;
        object->Center(centre);
        Fvector to_centre;
        to_centre.sub(centre, from);
        const float centre_distance = to_centre.magnitude();
        if (centre_distance < 1.f)
            continue;
        // Далеко -- не помогаем: примагничивание к едва видной точке сбивает прицел.
        if (centre_distance > (kind == target_kind::crow ? std::max(level.crow_range, 80.f) : level.range))
            continue;
        // Цель должна быть видна: луч к её центру не должен упираться в камень
        // или стену. Проверяется до частей тела, чтобы не ловить выглядывающую
        // из-за укрытия руку.
        if (g_aim_assist_debug)
            s_sight_trace.clear();
        // Видна ли цель: хватит любой части тела (голова, грудь, таз, центр) -- враг «немного за кустиками»
        // виден частью и цель (14.10); целиком скрытый за кустом -- нет (кабаны за кустами, 13.10).
        bool seen = line_of_sight(actor, from, centre, object);
        if (!seen && kind != target_kind::crow)
        {
            static xr_vector<Fvector> body;
            body_points(object, body);
            for (const Fvector& bp : body)
                if (line_of_sight(actor, from, bp, object))
                {
                    seen = true;
                    break;
                }
        }
        if (g_aim_assist_debug)
        {
            static u32 next_dump = 0;
            static u16 dumped = u16(-1);
            if (now >= next_dump || dumped != object->ID())
            {
                Msg("* Помощь в прицеливании [отладка]: %s, %.1f м -- %s;%s", object->cName().c_str(), centre_distance,
                    seen ? "видна" : "закрыта", s_sight_trace.empty() ? " чисто" : s_sight_trace.c_str());
                next_dump = now + 500;
                dumped = object->ID();
            }
        }
        if (!seen)
            continue;
        to_centre.div(centre_distance);
        const float margin = std::atan2(object->Radius(), centre_distance);
        if (view.dotproduct(to_centre) < std::cos(limit + margin + deg2rad(10.f)))
            continue;

        if (kind == target_kind::crow)
        {
            motion& m = s_motion[object->ID()];
            const float seconds = Device.fTimeGlobal;
            if (m.time && now - m.time < 500 && seconds - m.seconds > EPS_L)
            {
                Fvector v;
                v.sub(centre, m.position).div(seconds - m.seconds);
                m.velocity.lerp(m.velocity, v, 0.3f);
            }
            m.position = centre;
            m.time = now;
            m.seconds = Device.fTimeGlobal;
            points.clear();
            points.push_back(lead_point(from, centre, m.velocity, weapon));
        }
        else
            aim_points(object, kind, level, points);

        for (const Fvector& p : points)
        {
            Fvector to;
            to.sub(p, from);
            const float distance = to.magnitude();
            if (distance < EPS_L)
                continue;
            to.div(distance);
            float angle = std::acos(std::clamp(view.dotproduct(to), -1.f, 1.f));
            // Вблизи (бетатестер 20.10: «вблизи аим трекер ломается») враг закрывает пол-экрана: прицел на животе, а
            // голова -- в 20 градусах, за конусом, и цель терялась, хотя прицел на ней. Конус для точек тела --
            // с запасом на размер цели, как и грубая проверка по центру выше (на 10 м запас ~5 град, на 2 м -- ~25).
            if (angle > limit + margin)
                continue;
            // Ближний враг важнее дальнего за ним (14.10): угол взвешен расстоянием, на 10 м вес 1, на 40 м -- 2.5.
            float score = angle * (0.5f + distance / 20.f);
            // Голова в приоритете: грудь и таз -- только если голова не видна или далеко от прицела. Ближе 4 м -- без
            // приоритета, ближайшая к прицелу точка: иначе камеру рвало с груди на голову через пол-экрана.
            if (&p != &points.front() && centre_distance > 4.f)
                score *= 1.6f;
            if (current)
                score *= 0.7f;
            // Та же точка тела, что и в прошлом кадре, -- ещё сильнее: не прыгать между головой и грудью.
            if (current && u32(&p - points.data()) == s_point_index)
                score *= 0.6f;
            if (score < best_angle && line_of_sight(actor, from,
                    kind == target_kind::crow ? centre : p, object))
            {
                best_angle = score;
                best = object;
                best_point = p;
                best_index = u32(&p - points.data());
            }
        }
    }

    // Забытые вороны.
    for (auto it = s_motion.begin(); it != s_motion.end();)
        it = now - it->second.time > 2000 ? s_motion.erase(it) : std::next(it);

    if (!best)
    {
        s_target = u16(-1);
        s_history.target = u16(-1);
        return;
    }
    const bool crow = smart_cast<CAI_Crow*>(best) != nullptr;
    // Сглаживание точки: та же цель и та же точка тела -- точка догоняет новое место за ~0,1 с (у ворон
    // своя доводка с упреждением, её не трогаем).
    if (!crow && best->ID() == s_target && best_index == s_point_index)
        s_aim_point.lerp(s_aim_point, best_point, std::min(1.f, dt * 10.f));
    else
        s_aim_point = best_point;
    s_point_index = best_index;
    if (!crow)
        best_point = s_aim_point;

    // Нужные углы -- так же, как их считает CCameraFirstEye::UpdateLookat.
    Fvector dir;
    dir.sub(best_point, from);
    Fmatrix basis;
    basis.identity();
    basis.k.normalize_safe(dir);
    Fvector::generate_orthonormal_basis(basis.k, basis.j, basis.i);
    Fvector xyz;
    basis.getXYZi(xyz);

    // Ворона летит, и точка упреждения всё время уходит. Одна пропорциональная
    // доводка за ней не успевает: отставание -- угловая скорость птицы,
    // делённая на усиление; на 30 м это больше метра, пуля проходит мимо.
    // Поэтому для ворон камера ещё и поворачивается вместе с целью -- на её
    // угловую скорость, а доводка убирает только остаток. Отдача, разброс и
    // полёт пули не меняются -- только камера.
    if (crow && s_history.target == s_target && dt > EPS)
    {
        const float yaw_rate = angle_normalize_signed(xyz.y - s_history.yaw) / dt;
        const float pitch_rate = angle_normalize_signed(xyz.x - s_history.pitch) / dt;
        s_history.yaw_rate += (yaw_rate - s_history.yaw_rate) * 0.35f;
        s_history.pitch_rate += (pitch_rate - s_history.pitch_rate) * 0.35f;
    }
    else
        s_history.yaw_rate = s_history.pitch_rate = 0.f;
    s_history.target = crow ? s_target : u16(-1);
    s_history.yaw = xyz.y;
    s_history.pitch = xyz.x;

    if (crow && !recoil_busy)
    {
        const float follow = kSpeedMax * dt;
        camera->yaw += std::clamp(s_history.yaw_rate * dt, -follow, follow);
        camera->pitch += std::clamp(s_history.pitch_rate * dt, -follow, follow);
    }

    const float dyaw = angle_normalize_signed(xyz.y - camera->yaw);
    const float dpitch = angle_normalize_signed(xyz.x - camera->pitch);
    const float error = _sqrt(dyaw * dyaw + dpitch * dpitch);

    // Игрок ведёт прицел прочь от цели (быстрее 0.6 рад/с, и не к ней) --
    // значит, целится в другое место: не мешаем.
    const float user_speed = _sqrt(user_yaw * user_yaw + user_pitch * user_pitch) / dt;
    if (!crow && !recoil_recent && user_speed > 0.6f && error > EPS && (user_yaw * dyaw + user_pitch * dpitch) < 0.f)
    {
        s_user.suppressed_until = now_ms + 500;
        s_target = u16(-1);
        return;
    }
    if (s_target != best->ID())
    {
        auto st = smart_cast<CAI_Stalker*>(best);
        Msg("* Помощь в прицеливании: цель %s (id %u), раненый=%d, здоровье=%.2f", best->cName().c_str(), u32(best->ID()),
            st ? int(st->wounded()) : -1, smart_cast<CEntityAlive*>(best) ? smart_cast<CEntityAlive*>(best)->GetfHealth() : -1.f);
    }
    s_target = best->ID();
#if defined(XR_PLATFORM_ANDROID)
    // Автоогонь (21.10): прицел уже на цели -- в пределах её размера на этом расстоянии, не меньше 1 градуса.
    // Не по воронам и не по «мирным врагам»; нож, бинокль, болт и гранаты сюда не доходят (не CWeapon или
    // отсеяны выше), подствольник сам не стреляет.
    if (g_aim_autofire && !crow && !peaceful_enemy(best) && weapon->GetAmmoElapsed() > 0 &&
        (!CurrentGameUI() || !CurrentGameUI()->TopInputReceiver()))
    {
        const float dist = from.distance_to(best_point);
        // Конус -- по размеру цели (полширины туловища ~0,22 м), не меньше 0,4 градуса: прежний 1 градус на 30 м --
        // полметра мимо цели, и автоогонь стрелял, когда прицел был уже над противником (22.10).
        const float hit_cone = std::max(deg2rad(0.4f), std::atan2(0.22f, std::max(dist, 0.5f)));
        auto gl = smart_cast<CWeaponMagazinedWGrenade*>(weapon);
        s_af_error = error;
        s_af_cone = hit_cone;
        s_af_dist = dist;
        if (error > hit_cone)
            af_diag("прицел мимо цели (ошибка больше конуса)", weapon, error, hit_cone, dist);
        else if (gl && gl->m_bGrenadeMode)
            af_diag("включён подствольник", weapon, error, hit_cone, dist);
        else if (friend_in_line_of_fire(actor, from, best_point, best))
            af_diag("на линии огня свой/нейтрал", weapon, error, hit_cone, dist);
        else
        {
            autofire_now = true;
            autofire_hold(weapon);
        }
    }
    else if (g_aim_autofire && !crow)
    {
        // Цель есть, а условия автоогня не выполнены -- причина в журнал
        const char* why = peaceful_enemy(best) ? "цель «мирная»" : weapon->GetAmmoElapsed() <= 0 ? "в магазине нет патронов" :
            "открыто окно (инвентарь/КПК/диалог)";
        af_diag(why, weapon, 0.f, 0.f, 0.f);
    }
    // Пока идёт стрельба, доводка вдвое сильнее: отдача (её не трогаем) уводит камеру каждый выстрел,
    // и у скорострельных (АК-74У) обычной доводки не хватало (бетатестеры ЗП 21.10).
    const bool firing = weapon->GetState() == CWeapon::eFire;
#else
    const bool firing = false;
#endif
    // Гистерезис: доводка начинается, когда ошибка больше мёртвой зоны, и идёт плавно, пока ошибка не станет втрое
    // меньше. Прежде скорость была не ниже kSpeedMin (0,5 рад/с), и мелкую ошибку чуть больше зоны (0,35 град)
    // доводка закрывала за один кадр -- рывком; цель покачивается, ошибка снова копится, и рывки шли один за другим:
    // постоянная мелкая тряска камеры, а с ней и оружия (видео бетатестера, Янтарь, 20.10; замер на планшете:
    // поворот за кадр равнялся всей ошибке, 0,35-0,38 град).
    static bool tracking = false;
    if (crow)
        tracking = error >= EPS;
    else if (!tracking && error >= kDeadZone)
        tracking = true;
    else if (tracking && error < kDeadZone * 0.3f)
        tracking = false;
    if (!tracking)
    {
        s_user = { true, camera->yaw, camera->pitch, s_user.suppressed_until };
        return;
    }
    if (recoil_busy)
    {
        // Идёт отдача: камеру не трогаем -- подброс и возврат остаются такими, как в оригинале.
        s_user = { true, camera->yaw, camera->pitch, s_user.suppressed_until };
        return;
    }
    // Плавно: каждый кадр -- доля ошибки (1 - e^(-gain*dt)), не зависит от частоты кадров. Минимальная скорость --
    // только для большой ошибки (больше 3 град), чтобы далёкий доворот не тянулся.
    float step = 1.f - std::exp(-level.gain * level.speed * (firing ? 2.f : 1.f) * dt);
    if (error > deg2rad(3.f))
        step = std::max(step, std::min(1.f, kSpeedMin * level.speed * dt / error));
    step = std::min(step, kSpeedMax * level.speed * dt / error);
    camera->yaw += dyaw * step;
    camera->pitch += dpitch * step;
    // aim_assist_debug 2: каждый кадр -- ошибка и поворот камеры, сделанный помощью (тряска оружия, 20.10).
    if (g_aim_assist_debug >= 2)
        Msg("* Помощь в прицеливании [кадр]: dt %.4f, ошибка %.3f град, поворот %.3f град", dt, rad2deg(error),
            rad2deg(error * step));
    s_user = { true, camera->yaw, camera->pitch, s_user.suppressed_until };
}
