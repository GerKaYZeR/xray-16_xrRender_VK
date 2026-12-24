#pragma once

// Модуль Vulkan-рендера. Собирает общий код рендера и файлы целей R2 из
// xrRenderPC_GL -- с USE_OGL (соглашения GL, см. vkCompat.h) и USE_VK (слой
// xrRenderVK вместо xrRenderGL).

#pragma warning(disable:4995)
#include "xrEngine/stdafx.h"
#pragma warning(default:4995)
#pragma warning(disable:4714)
#pragma warning( 4 : 4018 )
#pragma warning( 4 : 4244 )
#pragma warning(disable:4237)

#include "xrEngine/vis_common.h"
#include "xrEngine/Render.h"
#include "xrEngine/IGame_Level.h"

#include "xrParticles/psystem.h"

#include <vulkan/vulkan.h>
#include "Layers/xrRenderVK/vkCompat.h"

// Путь рендера тот же, что у GL-рендера: отложенный R2 с целями из
// xrRenderPC_GL. Проверки RENDER == R_GL в общем коде относятся и к Vulkan.
#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_GL

#include "Layers/xrRenderVK/CommonTypes.h"
#include "Layers/xrRenderVK/vkMemory.h"
#include "Layers/xrRenderVK/vkResources.h"

#include "Layers/xrRenderVK/vkHW.h"
#include "Layers/xrRenderVK/vkBackend.h"
#include "Layers/xrRender/Debug/dxPixEventWrapper.h"

#include "Layers/xrRender/Shader.h"

#include "Layers/xrRender/R_Backend.h"
#include "Layers/xrRender/R_Backend_Runtime.h"

#include "Layers/xrRender/Blender.h"
#include "Layers/xrRender/Blender_CLSID.h"

#include "Common/_d3d_extensions.h"

#include "Layers/xrRender/ResourceManager.h"
#include "Layers/xrRender/xrRender_console.h"

#include "r2.h"
#include "gl_rendertarget.h"

namespace xray::render::RENDER_NAMESPACE
{
IC void jitter(CBlender_Compile& C)
{
    C.r_Sampler("jitter0", JITTER(0), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter1", JITTER(1), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter2", JITTER(2), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
    C.r_Sampler("jitter3", JITTER(3), true, D3DTADDRESS_WRAP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
}
} // namespace xray::render::RENDER_NAMESPACE
