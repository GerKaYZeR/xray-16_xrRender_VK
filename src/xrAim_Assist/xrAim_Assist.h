#pragma once

class CEntityAlive;

namespace xrAimAssist
{
    struct TargetInfo
    {
        CEntityAlive* entity = nullptr;
        Fvector world_pos    = { 0.f, 0.f, 0.f };
        float angle_rad      = FLT_MAX;
        float distance       = FLT_MAX;
        u16 bone_id          = BI_NONE;
    };

    void RegisterConsoleCommands();
    void Reset();
    void Update(float dt);

    // Для осей контроллера / сенсора (float)
    void ApplySlowdown(float& dx, float& dy, bool is_mouse = false);
    // Для мыши (int с сохранением дробного остатка)
    void ApplySlowdown(int& dx, int& dy, bool is_mouse = true);

    const TargetInfo& GetCurrentTarget();
}
