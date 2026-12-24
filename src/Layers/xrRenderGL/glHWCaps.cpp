#include "stdafx.h"
#pragma hdrstop

#include "Layers/xrRender/HWCaps.h"
#if !defined(USE_VK) // у Vulkan-рендера свой CHW, он уже в stdafx.h
#include "glHW.h"
#endif

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
u32 GetGpuNum()
{
    return 2;
}
}

void CHWCaps::Update()
{
    // ***************** GEOMETRY
    geometry_major = 4;
    geometry_minor = 0;
    geometry_profile = "vs_4_0";
    geometry.bSoftware = FALSE;
    geometry.bPointSprites = FALSE;
    geometry.bNPatches = FALSE;
    u32 cnt = 256;
    clamp<u32>(cnt, 0, 256);
    geometry.dwRegisters = cnt;
    geometry.dwInstructions = 256;
    geometry.dwClipPlanes = _min(6, 15);
#if defined(USE_VK)
    // Выборки текстуры в вершинной стадии на этом драйвере нет.
    //
    // The Adreno driver refuses to build any pipeline whose vertex module
    // samples a texture -- vkCreateGraphicsPipelines returns VK_ERROR_UNKNOWN,
    // and it does so even with the fragment stage removed, while spirv-val
    // finds nothing wrong with the module. Four programs use it (the sky, the
    // scene combine and the depth downsample), and without them the scene came
    // out black. The shaders have a path for hardware without VTF -- the
    // tonemap scale is applied in the pixel stage instead -- so that is the one
    // taken here. Worth revisiting on a newer driver: see PROGRESS.md.
    geometry.bVTF = FALSE;
#else
    geometry.bVTF = (GLAD_GL_VERSION_3_0 || GLAD_GL_ARB_texture_float) && !strstr(Core.Params, "-novtf");
#endif

    // ***************** PIXEL processing
    raster_major = 4;
    raster_minor = 0;
    raster_profile = "ps_4_0";
    // XXX: review this
    raster.dwStages = 15; // Previuos value is 16, but it's out of bounds
    raster.bNonPow2 = TRUE;
    raster.bCubemap = TRUE;
    raster.dwMRT_count = 4;
    // raster.b_MRT_mixdepth		= FALSE;
    raster.b_MRT_mixdepth = TRUE;
    raster.dwInstructions = 256;
    //	TODO: GL: Find a way to detect cache size
    geometry.dwVertexCache = 24;

    // *******1********** Compatibility : vertex shader
    if (0 == raster_major)
        geometry_major = 0; // Disable VS if no PS

    //
    bTableFog = FALSE; // BOOL	(caps.RasterCaps&D3DPRASTERCAPS_FOGTABLE);

    // Detect if stencil available
    bStencil = TRUE;

    // Scissoring
    bScissor = TRUE;

    // Stencil relative caps
    soInc = D3DSTENCILOP_INCRSAT;
    soDec = D3DSTENCILOP_DECRSAT;
    dwMaxStencilValue = (1 << 8) - 1;

    // FFP lights
    max_ffp_lights = 0;

    // DEV INFO

    iGPUNum = GetGpuNum();

    useCombinedSamplers = true;
}
} // namespace xray::render::RENDER_NAMESPACE
