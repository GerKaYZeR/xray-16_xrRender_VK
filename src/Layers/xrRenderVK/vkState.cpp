#include "stdafx.h"
#include <atomic>
#include "vkState.h"

#include <mutex>

namespace xray::render::RENDER_NAMESPACE
{
vkState* vkState::Create()
{
    return xr_new<vkState>();
}

void vkState::Apply(CBackend& cmd_list)
{
    cmd_list.set_CullMode(cullMode);
    cmd_list.set_Z(depthStencil.DepthEnable);
    cmd_list.set_ZFunc(depthStencil.DepthFunc);
    cmd_list.set_Stencil(
        depthStencil.StencilEnable,
        depthStencil.StencilFunc,
        depthStencil.StencilRef,
        depthStencil.StencilMask,
        depthStencil.StencilWriteMask,
        depthStencil.StencilFailOp,
        depthStencil.StencilPassOp,
        depthStencil.StencilDepthFailOp
    );
    cmd_list.set_ColorWriteEnable(blend.ColorMask);

    // Запись глубины, смешивание и сэмплеры вызовом не применяются: они входят
    // в ключ конвейера и в набор дескрипторов, а те собираются при отрисовке.
    vk_backend_set_state(cmd_list.context_id, this);
}

void vkState::Release()
{
    vk_backend_forget_state(this);
    vkState* self = this;
    xr_delete(self);
}

void vkState::UpdateRenderState(u32 name, u32 value)
{
    switch (name)
    {
    case D3DRS_CULLMODE: cullMode = (D3DCULL)value; break;

    case D3DRS_ZENABLE: depthStencil.DepthEnable = value ? TRUE : FALSE; break;
    case D3DRS_ZWRITEENABLE: depthStencil.DepthWriteMask = value ? TRUE : FALSE; break;
    case D3DRS_ZFUNC: depthStencil.DepthFunc = (D3DCMPFUNC)value; break;

    case D3DRS_STENCILENABLE: depthStencil.StencilEnable = value ? TRUE : FALSE; break;
    case D3DRS_STENCILMASK: depthStencil.StencilMask = value; break;
    case D3DRS_STENCILWRITEMASK: depthStencil.StencilWriteMask = value; break;
    case D3DRS_STENCILFAIL: depthStencil.StencilFailOp = (D3DSTENCILOP)value; break;
    case D3DRS_STENCILZFAIL: depthStencil.StencilDepthFailOp = (D3DSTENCILOP)value; break;
    case D3DRS_STENCILPASS: depthStencil.StencilPassOp = (D3DSTENCILOP)value; break;
    case D3DRS_STENCILFUNC: depthStencil.StencilFunc = (D3DCMPFUNC)value; break;
    case D3DRS_STENCILREF: depthStencil.StencilRef = value; break;

    case D3DRS_SRCBLEND: blend.SrcBlend = (D3DBLEND)value; break;
    case D3DRS_DESTBLEND: blend.DestBlend = (D3DBLEND)value; break;
    case D3DRS_BLENDOP: blend.BlendOp = (D3DBLENDOP)value; break;
    case D3DRS_SRCBLENDALPHA: blend.SrcBlendAlpha = (D3DBLEND)value; break;
    case D3DRS_DESTBLENDALPHA: blend.DestBlendAlpha = (D3DBLEND)value; break;
    case D3DRS_BLENDOPALPHA: blend.BlendOpAlpha = (D3DBLENDOP)value; break;
    case D3DRS_ALPHABLENDENABLE: blend.BlendEnable = value ? TRUE : FALSE; break;

    case D3DRS_COLORWRITEENABLE:
    case D3DRS_COLORWRITEENABLE1:
    case D3DRS_COLORWRITEENABLE2:
    case D3DRS_COLORWRITEENABLE3:
        blend.ColorMask = value;
        break;

    case XRDX11RS_ALPHATOCOVERAGE: blend.AlphaToCoverage = value ? TRUE : FALSE; break;

    case D3DRS_ALPHATESTENABLE: alphaTest = value != 0; break;

    case D3DRS_FOGENABLE: fog = value != 0; break;

    case D3DRS_LIGHTING:
    case D3DRS_ALPHAREF:
        // Устарело, как и в GL-рендере.
        break;

    default:
        VERIFY(!"Render state not implemented");
        break;
    }
}

void vkState::UpdateSamplerState(u32 stage, u32 name, u32 value)
{
    if (stage >= CTexture::mtMaxCombinedShaderTextures)
        return;

    vk_sampler_desc& sampler = samplers[stage];
    sampler.used = true;

    switch (name)
    {
    case D3DSAMP_ADDRESSU: sampler.addressU = value; break;
    case D3DSAMP_ADDRESSV: sampler.addressV = value; break;
    case D3DSAMP_ADDRESSW: sampler.addressW = value; break;
    case D3DSAMP_BORDERCOLOR: sampler.borderColor = value; break;
    case D3DSAMP_MAGFILTER: sampler.magFilter = value; break;
    case D3DSAMP_MINFILTER: sampler.minFilter = value; break;
    case D3DSAMP_MIPFILTER: sampler.mipFilter = value; break;
    case D3DSAMP_MIPMAPLODBIAS: break; // смещение берётся из ps_r__tf_Mipbias при создании сэмплера
    case D3DSAMP_MAXMIPLEVEL: sampler.maxMipLevel = value; break;
    case D3DSAMP_MAXANISOTROPY: sampler.maxAnisotropy = value; break;
    case XRDX11SAMP_COMPARISONFILTER: sampler.compare = value != 0; break;
    case XRDX11SAMP_COMPARISONFUNC: sampler.compareFunc = value; break;
    default:
        VERIFY(!"Sampler state not implemented");
        break;
    }
}

// --- Сэмплеры -----------------------------------------------------------------

namespace
{
struct sampler_entry
{
    vk_sampler_desc desc;
    float bias{};
    VkSampler sampler{};
};

vk_spin_lock sampler_lock;
xr_vector<sampler_entry> sampler_cache;
// Поколение таблицы сэмплеров: растёт при её очистке (vk_samplers_shutdown). Память потока (vk_sampler_get)
// сверяет его, чтобы не вернуть уничтоженный сэмплер.
std::atomic<u32> sampler_generation{ 0 };

bool same_sampler(const vk_sampler_desc& a, const vk_sampler_desc& b)
{
    return a.addressU == b.addressU && a.addressV == b.addressV && a.addressW == b.addressW &&
        a.borderColor == b.borderColor && a.magFilter == b.magFilter && a.minFilter == b.minFilter &&
        a.mipFilter == b.mipFilter && a.maxMipLevel == b.maxMipLevel && a.maxAnisotropy == b.maxAnisotropy &&
        a.compare == b.compare && a.compareFunc == b.compareFunc && a.soft == b.soft;
}

VkSamplerAddressMode address_mode(u32 mode)
{
    switch (mode)
    {
    case D3DTADDRESS_MIRROR: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case D3DTADDRESS_CLAMP: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case D3DTADDRESS_BORDER: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    case 5: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; // D3DTADDRESS_MIRRORONCE
    default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

VkFilter filter_of(u32 filter)
{
    return filter == D3DTEXF_POINT || filter == D3DTEXF_NONE ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

VkCompareOp compare_op(u32 func)
{
    // Функция сравнения приходит то в терминах D3D, то уже переведённой в GL
    // (как её отдавал GL-рендеру i_Comparison). Порядок значений у обоих один.
    if (func >= GL_NEVER && func <= GL_ALWAYS)
        func = func - GL_NEVER + D3DCMP_NEVER;
    switch (func)
    {
    case D3DCMP_NEVER: return VK_COMPARE_OP_NEVER;
    case D3DCMP_LESS: return VK_COMPARE_OP_LESS;
    case D3DCMP_EQUAL: return VK_COMPARE_OP_EQUAL;
    case D3DCMP_LESSEQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case D3DCMP_GREATER: return VK_COMPARE_OP_GREATER;
    case D3DCMP_NOTEQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    case D3DCMP_ALWAYS: return VK_COMPARE_OP_ALWAYS;
    default: return VK_COMPARE_OP_LESS_OR_EQUAL;
    }
}

VkBorderColor border_of(u32 color)
{
    // У Vulkan только три цвета границы; ближайший из них.
    if (color_get_A(color) == 0)
        return VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if ((color & 0x00ffffff) == 0)
        return VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    return VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
}
} // namespace

VkSampler vk_sampler_get(const vk_sampler_desc& desc)
{
    if (!HW.device)
        return VK_NULL_HANDLE;

    const float bias = ps_r__tf_Mipbias;

    // Память потока на несколько последних сэмплеров (21.12, PLAN 14.1): запрос идёт на каждую текстуру каждой
    // отрисовки со сменой набора текстур, а таблица общая -- под замком и с перебором. Совпадение -- без замка.
    struct recent_sampler
    {
        vk_sampler_desc desc;
        float bias;
        VkSampler sampler;
    };
    static constexpr u32 RECENT = 8;
    thread_local recent_sampler recent[RECENT]{};
    thread_local u32 recentNext = 0;
    thread_local u32 recentGeneration = u32(-1);
    const u32 generation = sampler_generation.load(std::memory_order_acquire);
    if (recentGeneration != generation)
    {
        for (recent_sampler& r : recent)
            r.sampler = VK_NULL_HANDLE;
        recentNext = 0;
        recentGeneration = generation;
    }
    for (const recent_sampler& r : recent)
        if (r.sampler && r.bias == bias && same_sampler(r.desc, desc))
            return r.sampler;
    const auto remember = [&](VkSampler sampler)
    {
        if (!sampler)
            return sampler;
        recent[recentNext] = { desc, bias, sampler };
        recentNext = (recentNext + 1) % RECENT;
        return sampler;
    };

    std::scoped_lock guard(sampler_lock);
    for (const sampler_entry& entry : sampler_cache)
    {
        if (entry.bias == bias && same_sampler(entry.desc, desc))
            return remember(entry.sampler);
    }

    VkSamplerCreateInfo info{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
    info.magFilter = filter_of(desc.magFilter);
    info.minFilter = filter_of(desc.minFilter);
    info.mipmapMode = (desc.mipFilter == D3DTEXF_LINEAR || desc.mipFilter == D3DTEXF_ANISOTROPIC)
        ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU = address_mode(desc.addressU);
    info.addressModeV = address_mode(desc.addressV);
    info.addressModeW = address_mode(desc.addressW);
    info.mipLodBias = std::min(bias + 0.25f * float(desc.soft), HW.gpuProperties.limits.maxSamplerLodBias);
    const bool anisotropic = desc.minFilter == D3DTEXF_ANISOTROPIC || desc.magFilter == D3DTEXF_ANISOTROPIC;
    info.anisotropyEnable = anisotropic && desc.maxAnisotropy > 1 ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = std::min(float(std::max(desc.maxAnisotropy, 1u)), HW.gpuProperties.limits.maxSamplerAnisotropy);
    info.compareEnable = desc.compare ? VK_TRUE : VK_FALSE;
    info.compareOp = compare_op(desc.compareFunc);
    info.minLod = float(desc.maxMipLevel);
    info.maxLod = desc.mipFilter == D3DTEXF_NONE ? info.minLod : VK_LOD_CLAMP_NONE;
    info.borderColor = border_of(desc.borderColor);

    VkSampler sampler = VK_NULL_HANDLE;
    if (vkCreateSampler(HW.device, &info, nullptr, &sampler) != VK_SUCCESS)
    {
        Log("! Vulkan: vkCreateSampler failed");
        return VK_NULL_HANDLE;
    }
    sampler_cache.push_back({ desc, bias, sampler });
    return remember(sampler);
}

void vk_samplers_shutdown()
{
    std::scoped_lock guard(sampler_lock);
    if (HW.device)
    {
        for (const sampler_entry& entry : sampler_cache)
            vkDestroySampler(HW.device, entry.sampler, nullptr);
    }
    sampler_cache.clear();
    sampler_generation.fetch_add(1, std::memory_order_release);
}
} // namespace xray::render::RENDER_NAMESPACE
