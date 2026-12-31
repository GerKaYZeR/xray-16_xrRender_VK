#pragma once

// Мобильный рендер «Статическое освещение» (аналог r1 с ПК) -- только
// Android. Код R1 из истории репозитория (удалён из апстрима вместе с DX9 в
// 7082931be) поверх слоя Vulkan: USE_OGL (соглашения GL, см. vkCompat.h) и
// USE_VK, как у модуля xrRenderPC_VK. См. PROGRESS.md.

#pragma warning(disable:4995)
#include "xrEngine/stdafx.h"
#pragma warning(default:4995)

#include "xrEngine/vis_common.h"
#include "xrEngine/Render.h"
#include "xrEngine/IGame_Level.h"

#include "xrParticles/psystem.h"

#include "volk.h"
#include "../xrRenderVK/vk_adreno.h"
#include "Layers/xrRenderVK/vkCompat.h"

#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_R1

#include "Layers/xrRenderVK/CommonTypes.h"
#include "Layers/xrRenderVK/vkMemory.h"
#include "Layers/xrRenderVK/vkResources.h"

#include "Layers/xrRenderVK/vkHW.h"
#include "Layers/xrRenderVK/vkBackend.h"
#include "Layers/xrRender/Debug/dxPixEventWrapper.h"

#include "Layers/xrRender/BufferUtils.h"

#include "Layers/xrRender/Shader.h"

#include "Layers/xrRender/R_Backend.h"
#include "Layers/xrRender/R_Backend_Runtime.h"

#include "Layers/xrRender/Blender.h"
#include "Layers/xrRender/Blender_CLSID.h"

#include "Common/_d3d_extensions.h"

#include "Layers/xrRender/ResourceManager.h"
#include "Layers/xrRender/xrRender_console.h"

namespace xray::render::RENDER_NAMESPACE
{
extern u32 ps_vk_lite; // «Для слабых устройств» (xrRender_R1.cpp)
// Улучшенный R1 (xrRender_R1.cpp): 1 -- renderer_vk_r1p: пер-пиксельные нормали, спекуляр, тени; 2 -- полный
// (renderer_vk_r1pf): ещё параллакс, намокание, лужи, отражения и лучи солнца.
extern u32 ps_r1p;
inline bool r1p_full() { return ps_r1p > 1; }
inline bool r1p_parallax_on() { return r1p_full() && ps_r1p_parallax; }
}
#include "FStaticRender.h"

namespace xray::render::RENDER_NAMESPACE
{
// Имя карты bump для renderer_vk_r1p. Если у базовой текстуры bump не задан,
// возвращается нейтральная ed_dummy_bump: несвязанный s_bump в Vulkan даёт
// белую заглушку и портит пер-пиксельную нормаль. При ps_r1p == 0 -- пустая строка.
inline shared_str r1p_bump_texture(const shared_str& base)
{
    if (!ps_r1p)
        return shared_str();
    shared_str bump = base.empty() ? shared_str() : RImplementation.Resources->m_textures_description.GetBumpName(base);
    if (bump.empty())
        bump = "ed" DELIMITER "ed_dummy_bump";
    return bump;
}

// Карта высот того же рельефа (альфа *_bump#); при выключенном параллаксе не грузится -- пустое имя.
inline shared_str r1p_height_texture(const shared_str& base)
{
    if (!r1p_parallax_on())
        return shared_str();
    string_path name;
    return strconcat(sizeof(name), name, r1p_bump_texture(base).c_str(), "#");
}
} // namespace xray::render::RENDER_NAMESPACE

#define TEX_POINT_ATT "internal" DELIMITER "internal_light_attpoint"
#define TEX_SPOT_ATT "internal" DELIMITER "internal_light_attclip"
