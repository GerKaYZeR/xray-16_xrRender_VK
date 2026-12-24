#pragma once

namespace xray::render::RENDER_NAMESPACE
{
//////////////////////////////////////////////////////////////////////////
class CRT : public xr_resource_named
{
public:
    enum : u32 // extends xr_resource_flagged flags
    {
        /*RF_REGISTERED = xr_resource_flagged::RF_REGISTERED,*/
        CreateUAV = 1 << 1, // Self descriptive. DX11-specific.
        CreateSurface = 1 << 2, // Creates depth-stencil or offscreen plain surface instead of texture. DX9-specific.
        CreateBase = 1 << 3, // Creates basic RTV from backbuffer or DSV (depending on format)
    };

    CRT() = default;
    ~CRT();
    void create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount = 1, u32 slices_num = 1, Flags32 flags = {});
    void destroy();
    void reset_begin();
    void reset_end();
    BOOL valid() { return !!pTexture; }

#if defined(USE_OGL)
    void select_slice(int slice);
#endif
    void set_slice_read(int slice);
    void set_slice_write(u32 context_id, int slice);

    void resolve_into(CRT& destination) const; // only RTs with same format supported

public:
#if defined(USE_DX11)
    ID3DTexture2D* pSurface{};
    ID3DRenderTargetView* pRT{};
    ID3DDepthStencilView* pZRT[R__NUM_CONTEXTS]{};
    ID3DDepthStencilView* dsv_all{};
    xr_vector<ID3DDepthStencilView*> dsv_per_slice;
    ID3D11UnorderedAccessView* pUAView{};
#elif defined(USE_OGL)
    GLuint pRT{};
    GLuint pZRT{};
    GLenum target{};
#if defined(USE_VK)
    // Срез, выбранный контекстом записи.
    //
    // Каскады теней рисуются в нескольких потоках, каждый в свой срез карты.
    // Пока выбранный срез был один на всю цель, потоки переключали его друг
    // под другом и рисовали не туда. Теперь выбор принадлежит контексту, а
    // общее поле остаётся для целей без срезов и для чтения.
    GLuint pContextRT[R__NUM_CONTEXTS]{};
    GLuint rt_for(u32 context_id) const
    {
        return pContextRT[context_id] ? pContextRT[context_id] : pZRT;
    }
#else
    GLuint rt_for(u32 /*context_id*/) const { return pZRT; }
#endif
    // Срезы: отдельная текстура на каждый, а не слои одной.
    //
    // OpenGL has array textures, but sampling a slice of one means a shader
    // that takes a layer index, and the shadow map is sampled from a dozen
    // shaders written for a plain 2D sampler. Separate textures give the same
    // thing -- a cascade whose picture is its own and survives a frame it was
    // not drawn into -- and change nothing above this line.
    xr_vector<GLuint> pSliceRT;
#else
#   error No graphics API selected or enabled!
#endif

    ref_texture pTexture;

    u32 dwWidth{};
    u32 dwHeight{};
    D3DFORMAT fmt{};
    u32 sampleCount{};
    u32 n_slices{};

    u64 _order{};
};

struct resptrcode_crt : public resptr_base<CRT>
{
    void create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount = 1, Flags32 flags = {})
    {
        create(Name, w, h, f, SampleCount, 1, flags);
    }
    void create(LPCSTR Name, u32 w, u32 h, D3DFORMAT f, u32 SampleCount, u32 slices_num, Flags32 flags);
    void destroy() { _set(nullptr); }
};
typedef resptr_core<CRT, resptrcode_crt> ref_rt;

/*	//	DX10 cut
//////////////////////////////////////////////////////////////////////////
class		CRTC	:	public xr_resource_named	{
public:
    IDirect3DCubeTexture9*	pSurface;
    IDirect3DSurface9*		pRT[6];
    ref_texture				pTexture;

    u32						dwSize;
    D3DFORMAT				fmt;

    u64						_order;

    CRTC					();
    ~CRTC					();

    void				create			(LPCSTR name, u32 size, D3DFORMAT f);
    void				destroy			();
    void				reset_begin		();
    void				reset_end		();
    IC BOOL				valid			()	{ return !pTexture; }
};
struct 		resptrcode_crtc	: public resptr_base<CRTC>
{
    void				create			(LPCSTR Name, u32 size, D3DFORMAT f);
    void				destroy			()	{ _set(NULL);		}
};
typedef	resptr_core<CRTC,resptrcode_crtc>		ref_rtc;
*/
} // namespace xray::render::RENDER_NAMESPACE
