#include "stdafx.h"
#include "vk_compat.hpp"
#include "xrEngine/IInputReceiver.h"
#include "xrScriptEngine/ScriptExporter.hpp"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"

namespace xray::render::RENDER_NAMESPACE
{
// ЗАЧЕМ: CGamePersistent() делает *Console->GetFVectorPtr("r2_dof").
// Без регистрации там nullptr и вылет. Сам DOF Vulkan пока не рисует.
static Fvector3 s_dof = Fvector3().set(-1.25f, 1.4f, 600.f);

void vk_compat_register_console()
{
    Fvector3 tw_min, tw_max;
    tw_min.set(-10000.f, -10000.f, -10000.f);
    tw_max.set(10000.f, 10000.f, 10000.f);
    CMD4(CCC_Vector3, "r2_dof", &s_dof, tw_min, tw_max);
}
} // namespace xray::render::RENDER_NAMESPACE
