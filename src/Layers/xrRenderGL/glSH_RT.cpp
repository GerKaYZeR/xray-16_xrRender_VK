#include "stdafx.h"
#pragma hdrstop

#include "../xrRender/ResourceManager.h"
#include "glTextureUtils.h"

namespace xray::render::RENDER_NAMESPACE
{
CRT::~CRT()
{
    destroy();

    // release external reference
    RImplementation.Resources->_DeleteRT(this);
}

// Сделать срез текущим -- и для отрисовки в него, и для выборки из него.
//
// Every cascade used to draw into the same map and be lit from it before the
// next one overwrote it, which is why the map had to be cleared on every bind
// and could never survive a frame. With a texture of its own each cascade
// keeps what was drawn into it.
void CRT::select_slice(int slice)
{
    if (pSliceRT.empty())
        return;

    VERIFY(slice >= 0 && u32(slice) < pSliceRT.size());
    pRT = pZRT = pSliceRT[slice];
    if (pTexture)
    {
        pTexture->surface_set(target, pRT);
        // Сказать движку, что под тем же именем теперь другая текстура.
        //
        // The backend skips binding a texture it believes is already bound,
        // and all three cascade maps live behind one texture object: swapping
        // the surface underneath it changed nothing, so every cascade was lit
        // from whichever map happened to be bound first, and which one that
        // was changed from frame to frame. That is what the flickering
        // shadows were. The DX11 side keeps this number for the same reason.
        pTexture->curr_slice = slice;
    }
}

void CRT::set_slice_read(int slice) { select_slice(slice); }
void CRT::set_slice_write(u32 /*context_id*/, int slice) { select_slice(slice); }

void CRT::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 slices_num /*=1*/, Flags32 /*flags = {}*/)
{
    if (pRT) return;

    R_ASSERT(Name && Name[0] && w && h);
    _order = CPU::QPC(); //Device.GetTimerGlobal()->GetElapsed_clk();

    //HRESULT		_hr;

    dwWidth = w;
    dwHeight = h;
    fmt = f;
    sampleCount = SampleCount;

    // Get caps
    GLint max_width, max_height;
#ifdef XR_PLATFORM_APPLE
    // https://developer.apple.com/library/archive/documentation/GraphicsImaging/Conceptual/OpenGL-MacProgGuide/opengl_offscreen/opengl_offscreen.html
    CHK_GL(glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_width));
    max_height = max_width;
 #else
    CHK_GL(glGetIntegerv(GL_MAX_FRAMEBUFFER_WIDTH, &max_width));
    CHK_GL(glGetIntegerv(GL_MAX_FRAMEBUFFER_HEIGHT, &max_height));
 #endif

    // Check width-and-height of render target surface
    // XXX: While seemingly silly, assert w/h are positive?
    if (w > u32(max_width)) return;
    if (h > u32(max_height)) return;

    RImplementation.Resources->Evict();

    target = (SampleCount > 1) ? GL_TEXTURE_2D_MULTISAMPLE : GL_TEXTURE_2D;

    n_slices = _max(1u, slices_num);
    pSliceRT.resize(n_slices > 1 ? n_slices : 0);

    for (u32 i = 0; i < n_slices; ++i)
    {
        GLuint name = 0;
        glGenTextures(1, &name);
        CHK_GL(glBindTexture(target, name));
        if (SampleCount > 1)
            CHK_GL(glTexImage2DMultisample(GL_TEXTURE_2D_MULTISAMPLE, SampleCount,
                glTextureUtils::ConvertTextureFormat(fmt), w, h, GL_FALSE));
        else
            CHK_GL(glTexStorage2D(GL_TEXTURE_2D, 1, glTextureUtils::ConvertTextureFormat(fmt), w, h));

        if (i == 0)
            pRT = name;
        if (!pSliceRT.empty())
            pSliceRT[i] = name;
    }

    pTexture = RImplementation.Resources->_CreateTexture(Name);
    pTexture->surface_set(target, pRT);

    // OpenGL doesn't differentiate between color and depth targets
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
        CHK_GL(glDeleteTextures(1, &pRT));
    else
    {
        CHK_GL(glDeleteTextures(GLsizei(pSliceRT.size()), pSliceRT.data()));
        pSliceRT.clear();
    }
    pRT = pZRT = 0;
}

void CRT::reset_begin()
{
    destroy();
}

void CRT::reset_end()
{
    // Число срезов и признаки -- каждое на своё место.
    //
    // This used to pass the flags where the slice count goes, which the
    // compiler accepted because both are plain integers, so a target came back
    // from a reset with the wrong number of slices and no flags at all.
    create(cName.c_str(), dwWidth, dwHeight, fmt, sampleCount, n_slices, { dwFlags });
}

void CRT::resolve_into(CRT& destination) const
{
    glReadBuffer(GL_COLOR_ATTACHMENT0);
    glDrawBuffer(GL_COLOR_ATTACHMENT1);

    constexpr GLenum buffers[] = { GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1 };
    RCache.set_RT(pRT, 0);
    RCache.set_RT(destination.pRT, 1);

    [[maybe_unused]] GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    VERIFY(status == GL_FRAMEBUFFER_COMPLETE);
    CHK_GL(glDrawBuffers(std::size(buffers), buffers));

    CHK_GL(glBlitFramebuffer(0, 0, dwWidth, dwHeight, 0, 0, destination.dwWidth, destination.dwHeight,
        GL_COLOR_BUFFER_BIT, GL_NEAREST));
}

void resptrcode_crt::create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount /*= 1*/, u32 slices_num /*=1*/, Flags32 flags /*= {}*/)
{
    _set(RImplementation.Resources->_CreateRT(Name, w, h, f, SampleCount, slices_num, flags));
}
} // namespace xray::render::RENDER_NAMESPACE
