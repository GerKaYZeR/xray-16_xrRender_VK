#pragma once

#include "../xrRender/SH_Texture.h"

namespace xray::render::RENDER_NAMESPACE
{
struct vk_depth_stencil_desc
{
    BOOL DepthEnable{ TRUE };
    BOOL DepthWriteMask{ TRUE };
    D3DCMPFUNC DepthFunc{ D3DCMP_LESSEQUAL };
    BOOL StencilEnable{ TRUE };
    u32 StencilMask{ 0xFFFFFFFF };
    u32 StencilWriteMask{ 0xFFFFFFFF };
    D3DSTENCILOP StencilFailOp{ D3DSTENCILOP_KEEP };
    D3DSTENCILOP StencilDepthFailOp{ D3DSTENCILOP_KEEP };
    D3DSTENCILOP StencilPassOp{ D3DSTENCILOP_KEEP };
    D3DCMPFUNC StencilFunc{ D3DCMP_ALWAYS };
    u32 StencilRef{};
};

struct vk_blend_desc
{
    BOOL BlendEnable{ TRUE };
    D3DBLEND SrcBlend{ D3DBLEND_ONE };
    D3DBLEND DestBlend{ D3DBLEND_ZERO };
    D3DBLENDOP BlendOp{ D3DBLENDOP_ADD };
    D3DBLEND SrcBlendAlpha{ D3DBLEND_ONE };
    D3DBLEND DestBlendAlpha{ D3DBLEND_ZERO };
    D3DBLENDOP BlendOpAlpha{ D3DBLENDOP_ADD };
    u32 ColorMask{ 0xF };
    BOOL AlphaToCoverage{ FALSE }; // XRDX11RS_ALPHATOCOVERAGE (MSAA)
};

// Описание сэмплера в терминах D3D, как его записывают блендеры. В VkSampler
// превращается при сборке набора дескрипторов (этап 4).
struct vk_sampler_desc
{
    bool used{};
    u32 addressU{ D3DTADDRESS_WRAP };
    u32 addressV{ D3DTADDRESS_WRAP };
    u32 addressW{ D3DTADDRESS_WRAP };
    u32 borderColor{};
    u32 magFilter{ D3DTEXF_LINEAR };
    u32 minFilter{ D3DTEXF_LINEAR };
    u32 mipFilter{ D3DTEXF_LINEAR };
    u32 maxMipLevel{};
    u32 maxAnisotropy{ 1 };
    bool compare{};
    u32 compareFunc{ D3DCMP_LESSEQUAL };
    u32 soft{}; // уровень текстуры мельче на столько четвертей ступени (r__tex_soft)
};

class CBackend;

// Блок состояния прохода: то, что GL-рендер применяет вызовами GL сразу, а
// Vulkan-рендер запоминает, чтобы собрать из него ключ конвейера.
class vkState
{
public:
    vkState() = default;

    static vkState* Create();

    // Состояние ложится в бэкенд того контекста, что рисует: контекстов
    // несколько, и пишут они в разных потоках.
    void Apply(CBackend& cmd_list);
    void Release();

    void UpdateRenderState(u32 name, u32 value);
    void UpdateSamplerState(u32 stage, u32 name, u32 value);

public:
    D3DCULL cullMode{ D3DCULL_CCW };
    vk_depth_stencil_desc depthStencil;
    vk_blend_desc blend;
    vk_sampler_desc samplers[CTexture::mtMaxCombinedShaderTextures];
    bool fog{};       // туман прохода (R1: r1_ps_final)
    bool alphaTest{}; // проход проверяет прозрачность (R1: r1_ps_final); без неё годится шейдер без discard
    // Сплошной проход: ни проверки прозрачности, ни смешивания.
    bool Solid() const
    {
        return !alphaTest && (!blend.BlendEnable || (blend.SrcBlend == D3DBLEND_ONE && blend.DestBlend == D3DBLEND_ZERO));
    }
};
} // namespace xray::render::RENDER_NAMESPACE
