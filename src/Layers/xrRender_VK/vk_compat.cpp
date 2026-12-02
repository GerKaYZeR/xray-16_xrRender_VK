#include "stdafx.h"
#include "vk_compat.hpp"
#include "xrEngine/IInputReceiver.h"
#include "xrScriptEngine/ScriptExporter.hpp"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "xrCore/xr_token.h"

namespace xray::render::RENDER_NAMESPACE
{
// ЗАЧЕМ: CGamePersistent() делает *Console->GetFVectorPtr("r2_dof").
// Без регистрации там nullptr и вылет. Сам DOF Vulkan пока не рисует.
static Fvector3 s_dof = Fvector3().set(-1.25f, 1.4f, 600.f);

// ЗАЧЕМ: окно "Опции" (видео) ищет список "_preset" (качество графики) и падает, если его нет.
// Сами пресеты Vulkan пока не применяет.
static u32 s_preset = 2;
static xr_token s_preset_tokens[] = {
    {"Minimum", 0}, {"Low", 1}, {"Default", 2}, {"High", 3}, {"Extreme", 4}, {nullptr, 0}};

void vk_compat_register_console()
{
    Fvector3 tw_min, tw_max;
    tw_min.set(-10000.f, -10000.f, -10000.f);
    tw_max.set(10000.f, 10000.f, 10000.f);
    CMD4(CCC_Vector3, "r2_dof", &s_dof, tw_min, tw_max);
    CMD3(CCC_Token, "_preset", &s_preset, s_preset_tokens);
}
} // namespace xray::render::RENDER_NAMESPACE
