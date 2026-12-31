#include "stdafx.h"
#pragma hdrstop

#include "../xrRender/ResourceManager.h"
#include "vkTextureUtils.h"

namespace xray::render::RENDER_NAMESPACE
{
CRT::~CRT()
{
    destroy();

    RImplementation.Resources->_DeleteRT(this);
}

void CRT::select_slice(int slice)
{
    if (pSliceRT.empty())
        return;

    VERIFY(slice >= 0 && u32(slice) < pSliceRT.size());
    pRT = pZRT = pSliceRT[slice];
    if (pTexture)
    {
        pTexture->surface_set(target, pRT);
        pTexture->curr_slice = slice;
    }
}

// Чтение среза -- общее: текстуру читают шейдеры, и делается это из потока
// кадра, когда каскады уже нарисованы.
void CRT::set_slice_read(int slice) { select_slice(slice); }

// Запись -- своя у каждого контекста: каскады рисуются в нескольких потоках.
void CRT::set_slice_write(u32 context_id, int slice)
{
    if (pSliceRT.empty())
        return;
    VERIFY(slice >= 0 && u32(slice) < pSliceRT.size());
    VERIFY(context_id < R__NUM_CONTEXTS);
    pContextRT[context_id] = pSliceRT[slice];
}

void CRT::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 slices_num /*=1*/, Flags32 /*flags = {}*/)
{
    if (pRT)
        return;

    R_ASSERT(Name && Name[0] && w && h);
    _order = CPU::QPC();

    dwWidth = w;
    dwHeight = h;
    fmt = f;
    sampleCount = SampleCount;

    const VkPhysicalDeviceLimits& limits = HW.gpuProperties.limits;
    if (limits.maxFramebufferWidth && (w > limits.maxFramebufferWidth || h > limits.maxFramebufferHeight))
        return;

    RImplementation.Resources->Evict();

    target = (SampleCount > 1) ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;

    n_slices = _max(1u, slices_num);
    pSliceRT.resize(n_slices > 1 ? n_slices : 0);

    const VkFormat format = vk_format_from_d3d(f);
    vk_texture_kind kind = vk_format_has_depth(format) ? vk_texture_depth_target : vk_texture_color_target;
#if RENDER != R_R1
    // Глубину мира читают из цели положения, сама она -- только вложение.
    if (kind == vk_texture_depth_target && SampleCount <= 1 && 0 == xr_strcmp(Name, "$user$base_depth"))
        kind = vk_texture_depth_private;
#endif

    for (u32 i = 0; i < n_slices; ++i)
    {
        const GLuint name = vk_texture_create(target, w, h, SampleCount > 1 ? SampleCount : 1, 1, format, kind);
        vk_texture_set_name(name, Name);
        if (i == 0)
            pRT = name;
        if (!pSliceRT.empty())
            pSliceRT[i] = name;
    }

    pTexture = RImplementation.Resources->_CreateTexture(Name);
    pTexture->surface_set(target, pRT);

    pZRT = pRT;
}

void CRT::destroy()
{
    if (pTexture._get())
    {
        pTexture->surface_set(target, 0);
        pTexture = nullptr;
    }
    if (pSliceRT.empty())
        vk_texture_destroy(pRT);
    else
    {
        for (GLuint name : pSliceRT)
            vk_texture_destroy(name);
        pSliceRT.clear();
    }
    pRT = pZRT = 0;
    for (GLuint& slice : pContextRT)
        slice = 0;
}

void CRT::reset_begin()
{
    destroy();
}

void CRT::reset_end()
{
    create(cName.c_str(), dwWidth, dwHeight, fmt, sampleCount, n_slices, { dwFlags });
}

void vk_backend_resolve(GLuint source, GLuint destination); // vkBackend.cpp

void CRT::resolve_into(CRT& destination) const
{
    // MSAA: сэмплы -- в обычную цель того же размера (vkCmdResolveImage).
    vk_backend_resolve(pRT, destination.pRT);
}

void resptrcode_crt::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 slices_num /*=1*/, Flags32 flags /*= {}*/)
{
    _set(RImplementation.Resources->_CreateRT(Name, w, h, f, SampleCount, slices_num, flags));
}
} // namespace xray::render::RENDER_NAMESPACE
