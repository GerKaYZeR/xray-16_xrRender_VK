#include "StdAfx.h"
#include "../xrAim_Assist/xrAim_Assist.h"

#include "xrEngine/CameraBase.h"
#include "xrEngine/xr_ioconsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "Include/xrRender/Kinematics.h"

#include "Actor.h"
#include "Level.h"
#include "entity_alive.h"

namespace xrAimAssist
{
    // --- Консольные крутилки ---
    static int   ps_aa_enabled      = 1;     // 0 = выкл, 1 = вкл
    static int   ps_aa_input_mode   = 0;     // 0 = все (тест), 1 = только геймпад/сенсор, 2 = только мышь
    static float ps_aa_fov_deg      = 8.0f;  // Радиус конуса захвата (градусы)
    static float ps_aa_max_dist     = 65.0f; // Максимальная дистанция (м)
    static float ps_aa_yaw_speed    = 4.5f;  // Скорость доведения по горизонтали (Yaw)
    static float ps_aa_pitch_speed  = 3.5f;  // Скорость доведения по вертикали (Pitch)
    static float ps_aa_slowdown     = 0.45f; // Вязкость прицела на цели (0.1..1.0)
    static float ps_aa_ads_snap     = 0.35f; // Подхват цели при нажатии зума (0.0..1.0)
    static int   ps_aa_head_mode    = 0;     // 0 = грудь (bip01_spine1), 1 = голова (bip01_head)
    static int   ps_aa_debug        = 0;     // Лог захвата в консоль

    // --- Внутреннее состояние ---
    static TargetInfo s_target{};
    static float      s_input_mag     = 0.0f;
    static float      s_mouse_rem_x   = 0.0f;
    static float      s_mouse_rem_y   = 0.0f;
    static bool       s_was_zooming   = false;
    static bool       s_cmds_inited   = false;

    static IC float WrapAngleSigned(float a)
    {
        while (a > PI)
            a -= PI_MUL_2;
        while (a < -PI)
            a += PI_MUL_2;
        return a;
    }

    static bool IsInputAllowed(bool is_mouse)
    {
        if (ps_aa_input_mode == 0)
            return true;
        if (ps_aa_input_mode == 1)
            return !is_mouse;
        if (ps_aa_input_mode == 2)
            return is_mouse;
        return false;
    }

    static bool GetTargetBoneWorldPos(CEntityAlive* entity, Fvector& out_pos, u16& out_bone)
    {
        if (!entity || !entity->Visual())
            return false;

        IKinematics* kin = PKinematics(entity->Visual());
        if (!kin)
            return false;

        static const shared_str s_head   = "bip01_head";
        static const shared_str s_neck   = "bip01_neck";
        static const shared_str s_spine1 = "bip01_spine1";
        static const shared_str s_spine  = "bip01_spine";
        static const shared_str s_pelvis = "bip01_pelvis";

        u16 bone_id = BI_NONE;
        if (ps_aa_head_mode)
        {
            bone_id = kin->LL_BoneID(s_head);
            if (bone_id == BI_NONE) bone_id = kin->LL_BoneID(s_neck);
            if (bone_id == BI_NONE) bone_id = kin->LL_BoneID(s_spine1);
        }
        else
        {
            bone_id = kin->LL_BoneID(s_spine1);
            if (bone_id == BI_NONE) bone_id = kin->LL_BoneID(s_spine);
            if (bone_id == BI_NONE) bone_id = kin->LL_BoneID(s_pelvis);
        }

        if (bone_id == BI_NONE)
            bone_id = kin->LL_GetBoneRoot();

        if (!kin->LL_GetBoneVisible(bone_id))
            return false;

        kin->CalculateBones(FALSE);
        const Fmatrix& bone_xform = kin->LL_GetTransform(bone_id);

        Fmatrix world_bone;
        world_bone.mul_43(entity->XFORM(), bone_xform);
        out_pos.set(world_bone.c);
        out_bone = bone_id;
        return true;
    }

    static bool HasLineOfSight(CActor* actor, CEntityAlive* target, const Fvector& cam_pos, const Fvector& bone_pos)
    {
        if (!g_pGameLevel)
            return false;

        Fvector dir;
        dir.sub(bone_pos, cam_pos);
        const float dist = dir.magnitude();
        if (dist <= 0.1f)
            return true;

        dir.div(dist);

        collide::rq_result R{};
        if (g_pGameLevel->ObjectSpace.RayPick(cam_pos, dir, dist, collide::rqtBoth, R, actor))
        {
            if (R.O == target || R.range >= (dist - 0.2f))
                return true;
            return false;
        }
        return true;
    }

    static TargetInfo ScanBestTarget(CActor* actor, CCameraBase* cam)
    {
        TargetInfo best{};
        if (!g_pGameLevel)
            return best;

        const Fvector cam_pos = cam->Position();
        Fvector cam_dir = cam->Direction();
        cam_dir.normalize_safe();

        const float fov_scale = actor->IsZoomAimingMode() ? 0.85f : 1.0f;
        const float max_rad   = deg2rad(ps_aa_fov_deg * fov_scale);
        const float cos_limit = _cos(max_rad);

        float best_score = FLT_MAX;

        const u32 obj_count = g_pGameLevel->Objects.o_count();
        for (u32 i = 0; i < obj_count; ++i)
        {
            IGameObject* obj = g_pGameLevel->Objects.o_get_by_iterator(i);
            if (!obj || obj == actor || obj->getDestroy())
                continue;

            CEntityAlive* entity = obj->cast_entity_alive();
            if (!entity || !entity->g_Alive())
                continue;

            if (!actor->is_relation_enemy(entity) && !entity->is_relation_enemy(actor))
                continue;

            const float rough_dist = cam_pos.distance_to(entity->Position());
            if (rough_dist > ps_aa_max_dist || rough_dist < 0.5f)
                continue;

            Fvector bone_pos;
            u16 bone_id = BI_NONE;
            if (!GetTargetBoneWorldPos(entity, bone_pos, bone_id))
                continue;

            Fvector to_bone;
            to_bone.sub(bone_pos, cam_pos);
            const float dist = to_bone.magnitude();
            if (dist > ps_aa_max_dist || dist < 0.5f)
                continue;

            to_bone.div(dist);

            const float dot = clamp(cam_dir.dotproduct(to_bone), -1.0f, 1.0f);
            if (dot < cos_limit)
                continue;

            const float angle_rad = acosf(dot);
            const float score = angle_rad + (dist / ps_aa_max_dist) * deg2rad(1.5f);
            if (score >= best_score)
                continue;

            if (!HasLineOfSight(actor, entity, cam_pos, bone_pos))
                continue;

            best_score     = score;
            best.entity    = entity;
            best.world_pos = bone_pos;
            best.angle_rad = angle_rad;
            best.distance  = dist;
            best.bone_id   = bone_id;
        }

        return best;
    }

    void RegisterConsoleCommands()
    {
        if (s_cmds_inited)
            return;
        s_cmds_inited = true;

        CMD4(CCC_Integer, "g_aim_assist",          &ps_aa_enabled,     0, 1);
        CMD4(CCC_Integer, "g_aim_assist_input",    &ps_aa_input_mode,  0, 2);
        CMD4(CCC_Float,   "g_aim_assist_fov",      &ps_aa_fov_deg,     1.0f, 35.0f);
        CMD4(CCC_Float,   "g_aim_assist_dist",     &ps_aa_max_dist,    5.0f, 200.0f);
        CMD4(CCC_Float,   "g_aim_assist_yaw",      &ps_aa_yaw_speed,   0.0f, 25.0f);
        CMD4(CCC_Float,   "g_aim_assist_pitch",    &ps_aa_pitch_speed, 0.0f, 25.0f);
        CMD4(CCC_Float,   "g_aim_assist_slowdown", &ps_aa_slowdown,    0.1f, 1.0f);
        CMD4(CCC_Float,   "g_aim_assist_ads_snap", &ps_aa_ads_snap,    0.0f, 1.0f);
        CMD4(CCC_Integer, "g_aim_assist_head",     &ps_aa_head_mode,   0, 1);
        CMD4(CCC_Integer, "g_aim_assist_debug",    &ps_aa_debug,       0, 1);
    }

    void Reset()
    {
        s_target      = TargetInfo{};
        s_input_mag   = 0.0f;
        s_mouse_rem_x = 0.0f;
        s_mouse_rem_y = 0.0f;
        s_was_zooming = false;
    }

    const TargetInfo& GetCurrentTarget()
    {
        return s_target;
    }

    void ApplySlowdown(float& dx, float& dy, bool is_mouse)
    {
        if (!ps_aa_enabled || !IsInputAllowed(is_mouse))
            return;

        const float mag = _sqrt(dx * dx + dy * dy);
        if (mag > s_input_mag)
            s_input_mag = mag;

        if (!s_target.entity)
            return;

        const float max_rad = deg2rad(ps_aa_fov_deg);
        if (s_target.angle_rad < max_rad)
        {
            const float t     = 1.0f - (s_target.angle_rad / max_rad);
            const float scale = 1.0f - t * (1.0f - ps_aa_slowdown);
            dx *= scale;
            dy *= scale;
        }
    }

    void ApplySlowdown(int& dx, int& dy, bool is_mouse)
    {
        if (!ps_aa_enabled || !IsInputAllowed(is_mouse))
            return;

        float fx = static_cast<float>(dx) + s_mouse_rem_x;
        float fy = static_cast<float>(dy) + s_mouse_rem_y;

        ApplySlowdown(fx, fy, is_mouse);

        dx = static_cast<int>(fx);
        dy = static_cast<int>(fy);
        s_mouse_rem_x = fx - static_cast<float>(dx);
        s_mouse_rem_y = fy - static_cast<float>(dy);
    }

    void Update(float dt)
    {
        if (!s_cmds_inited)
            RegisterConsoleCommands();

        CActor* actor = Actor();
        if (!ps_aa_enabled || !actor || !actor->g_Alive())
        {
            Reset();
            return;
        }

        if (actor->active_cam() != eacFirstEye)
        {
            Reset();
            return;
        }

        CCameraBase* cam = actor->cam_FirstEye();
        if (!cam)
            return;

        CEntityAlive* prev_entity = s_target.entity;
        s_target = ScanBestTarget(actor, cam);

        if (ps_aa_debug && s_target.entity && s_target.entity != prev_entity)
        {
            Msg("[xrAimAssist] Target locked: %s (dist=%.1fm, angle=%.2f deg)",
                s_target.entity->cName().c_str(), s_target.distance, rad2deg(s_target.angle_rad));
        }

        const bool is_zooming  = actor->IsZoomAimingMode();
        const bool just_zoomed = (is_zooming && !s_was_zooming);
        s_was_zooming = is_zooming;

        if (s_target.entity && dt > 0.0f)
        {
            Fvector to_target;
            to_target.sub(s_target.world_pos, cam->Position());
            const float dist = to_target.magnitude();

            if (dist > 0.5f)
            {
                to_target.div(dist);

                float target_yaw = 0.0f, target_pitch = 0.0f;
                to_target.getHP(target_yaw, target_pitch);

                const float diff_yaw   = WrapAngleSigned(target_yaw - cam->yaw);
                const float diff_pitch = target_pitch - cam->pitch;

                // 1. Подхват при входе в прицел (ADS Snap)
                if (just_zoomed && ps_aa_ads_snap > 0.001f)
                {
                    cam->yaw   += diff_yaw   * ps_aa_ads_snap;
                    cam->pitch += diff_pitch * ps_aa_ads_snap;
                }

                // 2. Плавное доведение (если игрок не срывает прицел резким движением)
                const float breakaway_limit = is_zooming ? 18.0f : 30.0f;
                if (s_input_mag < breakaway_limit)
                {
                    const float max_rad     = deg2rad(ps_aa_fov_deg);
                    const float edge_weight = clamp(1.0f - (s_target.angle_rad / max_rad) * 0.5f, 0.2f, 1.0f);

                    const float step_yaw   = clamp(ps_aa_yaw_speed   * edge_weight * dt, 0.0f, 1.0f);
                    const float step_pitch = clamp(ps_aa_pitch_speed * edge_weight * dt, 0.0f, 1.0f);

                    cam->yaw   += diff_yaw   * step_yaw;
                    cam->pitch += diff_pitch * step_pitch;
                }

                if (cam->bClampYaw)   cam->CheckLimYaw();
                if (cam->bClampPitch) cam->CheckLimPitch();
            }
        }

        s_input_mag = 0.0f;
    }
}
