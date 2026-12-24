#pragma once

// Vulkan-рендер собирает те же файлы целей R2 (gl_rendertarget_*.cpp,
// r2_R_sun.cpp, rgl_shaders.cpp), и компилятор находит этот stdafx.h рядом
// с ними раньше своего. Под USE_VK он передаёт слово модулю Vulkan.
#if defined(USE_VK)
#   include "Layers/xrRenderPC_VK/stdafx.h"
#else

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

#if defined(XR_PLATFORM_ANDROID)
// No loader step on Android: libGLESv3 exports every OpenGL ES 3.2 entry
// point, so the functions link directly and gladLoadGL() is skipped.
//
// This is deliberate rather than merely convenient. A desktop-only call that
// ES does not have -- glPolygonMode, glMapBuffer, glDrawBuffer and friends --
// becomes a compile error here, instead of the null function pointer glad
// would hand back and crash on somewhere deep in a frame.
#   include <GLES3/gl32.h>
#   include <GLES2/gl2ext.h>
#   include "Layers/xrRenderGL/glCompat_Android.h"
#else
#   include "glad/gl.h"
#   include <SDL_opengl.h>
#   include <SDL_opengl_glext.h>
#endif

#define R_GL 0
#define R_R1 1
#define R_R2 2
#define R_R3 3
#define R_R4 4
#define RENDER R_GL

#include "Layers/xrRenderGL/CommonTypes.h"

#include "Layers/xrRenderGL/glHW.h"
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
#endif // USE_VK
