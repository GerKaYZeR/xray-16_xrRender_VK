#include "stdafx.h"
#pragma hdrstop

#include "Blender_Shadow_World.h"

#if RENDER != R_R1
#error "The blender can't be used in this renderer generation"
#endif

namespace xray::render::RENDER_NAMESPACE
{
CBlender_ShWorld::CBlender_ShWorld()
{
    description.CLS = B_SHADOW_WORLD;
}

LPCSTR CBlender_ShWorld::getComment()
{
    return "INTERNAL: shadow projecting";
}

void CBlender_ShWorld::Compile(CBlender_Compile& C)
{
    IBlender::Compile(C);

#if defined(USE_VK)
    // Фиксированного конвейера нет: без шейдеров проход рисовался чужим
    // конвейером (тени -- чёрные многоугольники). То же, что этап DX9 ниже.
    C.r_Pass("r1_shadow_world", "r1_shadow_world", false, TRUE, FALSE, TRUE, D3DBLEND_DESTCOLOR, D3DBLEND_ZERO);
    C.r_Sampler_clf("s_base", C.L_textures[0].c_str());
    C.r_End();
    return;
#endif

    C.PassBegin();
    {
        C.PassSET_ZB(true, false);
        C.PassSET_Blend_MUL();

        // Stage0 - Base texture
        C.StageBegin();
        C.StageSET_Color(D3DTA_TEXTURE, D3DTOP_ADD, D3DTA_DIFFUSE);
        C.StageSET_Alpha(D3DTA_TEXTURE, D3DTOP_ADD, D3DTA_DIFFUSE);
        C.Stage_Texture("$base0");
        C.Stage_Matrix("$null", 0);
        C.Stage_Constant("$null");
        C.StageEnd();
    }
    C.PassEnd();
}
} // namespace xray::render::RENDER_NAMESPACE
