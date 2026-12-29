#include "stdafx.h"
#pragma hdrstop

#include "ResourceManager.h"
#include "Blender_Recorder.h"
#include "Blender.h"

namespace xray::render::RENDER_NAMESPACE
{
void fix_texture_name(pstr fn);

void CBlender_Compile::r_Pass(LPCSTR _vs, LPCSTR _ps, bool bFog, BOOL bZtest, BOOL bZwrite,
    BOOL bABlend, D3DBLEND abSRC, D3DBLEND abDST, BOOL aTest, u32 aRef)
{
    RS.Invalidate();
#if defined(USE_VK) && RENDER == R_R1
    r1_aref = u32(-1);
    r1_fog = false;
    r1_zfill_ok = !bABlend && !aTest && bZtest && bZwrite && _vs &&
        (0 == strcmp(_vs, "lmap") || 0 == strcmp(_vs, "vert"));
    if (r1_zfill_ok)
        xr_strcpy(r1_vs_name, _vs);
#endif
    ctable.clear();
    passTextures.clear();
    passMatrices.clear();
    passConstants.clear();
    dwStage = 0;

    // Setup FF-units (Z-buffer, blender)
    PassSET_ZB(bZtest, bZwrite);
    PassSET_Blend(bABlend, abSRC, abDST, aTest, aRef);
    PassSET_LightFog(FALSE, bFog);

    // Create shaders
#if defined(USE_OGL)
    dest.pp = RImplementation.Resources->_CreatePP(_vs, _ps, "null", "null", "null");
    if (GLAD_GL_ARB_separate_shader_objects || !dest.pp->pp)
#endif
    {
        dest.ps = RImplementation.Resources->_CreatePS(_ps);
        ctable.merge(&dest.ps->constants);
        u32 flags = 0;
#if defined(USE_DX11)
        if (dest.ps->constants.dx9compatibility)
            flags |= D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY;
#endif
        dest.vs = RImplementation.Resources->_CreateVS(_vs, flags);
        ctable.merge(&dest.vs->constants);
        dest.gs = RImplementation.Resources->_CreateGS("null");
#ifdef USE_DX11
        dest.hs = RImplementation.Resources->_CreateHS("null");
        dest.ds = RImplementation.Resources->_CreateDS("null");
        dest.cs = RImplementation.Resources->_CreateCS("null");
#endif
    }
#if defined(USE_OGL)
    RImplementation.Resources->_LinkPP(dest);
    ctable.merge(&dest.pp->constants);
#endif

    // Last Stage - disable
    if (0 == xr_stricmp(_ps, "null"))
    {
        RS.SetTSS(0, D3DTSS_COLOROP, D3DTOP_DISABLE);
        RS.SetTSS(0, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    }
}

void CBlender_Compile::r_Constant(LPCSTR name, R_constant_setup* s)
{
    R_ASSERT(s);
    ref_constant C = ctable.get(name);
    if (C)
        C->handler = s;
}

void CBlender_Compile::r_ColorWriteEnable(bool cR, bool cG, bool cB, bool cA)
{
    u8 Mask = 0;
    Mask |= cR ? D3DCOLORWRITEENABLE_RED : 0;
    Mask |= cG ? D3DCOLORWRITEENABLE_GREEN : 0;
    Mask |= cB ? D3DCOLORWRITEENABLE_BLUE : 0;
    Mask |= cA ? D3DCOLORWRITEENABLE_ALPHA : 0;

    RS.SetRS(D3DRS_COLORWRITEENABLE, Mask);
    RS.SetRS(D3DRS_COLORWRITEENABLE1, Mask);
    RS.SetRS(D3DRS_COLORWRITEENABLE2, Mask);
    RS.SetRS(D3DRS_COLORWRITEENABLE3, Mask);
}

u32 CBlender_Compile::i_Sampler(LPCSTR _name) const
{
    string256 name;
    xr_strcpy(name, _name);
    fix_texture_name(name);

    // Find index
    ref_constant C = ctable.get(name, ctable.dx9compatibility ? RC_sampler : u16(-1));
    if (!C)
        return u32(-1);

    R_ASSERT(C->type == RC_sampler);
    u32 stage = C->samp.index;

    // Create texture
    // while (stage>=passTextures.size())	passTextures.push_back		(NULL);
    return stage;
}

void CBlender_Compile::i_Texture(u32 s, LPCSTR name)
{
    if (name)
        passTextures.emplace_back(s, ref_texture(RImplementation.Resources->_CreateTexture(name)));
}

void CBlender_Compile::i_Projective(u32 s, bool b)
{
    if (b)
        RS.SetTSS(s, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE | D3DTTFF_PROJECTED);
    else
        RS.SetTSS(s, D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE);
}

void CBlender_Compile::i_Address(u32 s, u32 address)
{
    RS.SetSAMP(s, D3DSAMP_ADDRESSU, address);
    RS.SetSAMP(s, D3DSAMP_ADDRESSV, address);
    RS.SetSAMP(s, D3DSAMP_ADDRESSW, address);
}
void CBlender_Compile::i_BorderColor(u32 s, u32 color) { RS.SetSAMP(s, D3DSAMP_BORDERCOLOR, color); }
void CBlender_Compile::i_Filter_Min(u32 s, u32 f) { RS.SetSAMP(s, D3DSAMP_MINFILTER, f); }
void CBlender_Compile::i_Filter_Mip(u32 s, u32 f) { RS.SetSAMP(s, D3DSAMP_MIPFILTER, f); }
void CBlender_Compile::i_Filter_Mag(u32 s, u32 f) { RS.SetSAMP(s, D3DSAMP_MAGFILTER, f); }
void CBlender_Compile::i_Filter_Aniso(u32 s, u32 f) { RS.SetSAMP(s, D3DSAMP_MAXANISOTROPY, f); }
void CBlender_Compile::i_Filter(u32 s, u32 _min, u32 _mip, u32 _mag)
{
    i_Filter_Min(s, _min);
    i_Filter_Mip(s, _mip);
    i_Filter_Mag(s, _mag);
#if defined(USE_OGL)
    if (_min == D3DTEXF_ANISOTROPIC && _mag == D3DTEXF_ANISOTROPIC)
        i_Filter_Aniso(s, ps_r__tf_Anisotropic);
#endif
}

u32 CBlender_Compile::r_Sampler(
    LPCSTR _name, LPCSTR texture, bool b_ps1x_ProjectiveDivide, u32 address, u32 fmin, u32 fmip, u32 fmag)
{
    dwStage = i_Sampler(_name);
    if (u32(-1) != dwStage)
    {
#if defined(USE_DX11)
        r_dx11Texture(_name, texture, true);
#elif defined(USE_OGL)
        i_Texture(dwStage, texture);
#else
#   error No graphics API selected or enabled!
#endif

        // force ANISO-TF for "s_base"
        if ((0 == xr_strcmp(_name, "s_base")) && (fmin == D3DTEXF_LINEAR))
        {
            fmin = D3DTEXF_ANISOTROPIC;
            fmag = D3DTEXF_ANISOTROPIC;
        }

        if (0 == xr_strcmp(_name, "s_base_hud"))
        {
            fmin = D3DTEXF_GAUSSIANQUAD; // D3DTEXF_PYRAMIDALQUAD; //D3DTEXF_ANISOTROPIC; //D3DTEXF_LINEAR;
            // //D3DTEXF_POINT; //D3DTEXF_NONE
            fmag = D3DTEXF_GAUSSIANQUAD; // D3DTEXF_PYRAMIDALQUAD; //D3DTEXF_ANISOTROPIC; //D3DTEXF_LINEAR;
            // //D3DTEXF_POINT; //D3DTEXF_NONE;
        }

        if ((0 == xr_strcmp(_name, "s_detail")) && (fmin == D3DTEXF_LINEAR))
        {
            fmin = D3DTEXF_ANISOTROPIC;
            fmag = D3DTEXF_ANISOTROPIC;
        }

#if defined(USE_OGL)
        if (0 == xr_strcmp(_name, "s_position"))
        {
            address = D3DTADDRESS_CLAMP;
            fmin = D3DTEXF_POINT;
            fmip = D3DTEXF_NONE;
            fmag = D3DTEXF_POINT;
        }

        if (0 == xr_strcmp(_name, "s_smap") || 0 == xr_strcmp(_name, "s_lsmap"))
        {
            address = D3DTADDRESS_CLAMP;
            fmip = D3DTEXF_NONE;
        }
#endif

        // Sampler states
        i_Address(dwStage, address);
        i_Filter(dwStage, fmin, fmip, fmag);
        //.i_Filter				(dwStage,D3DTEXF_POINT,D3DTEXF_POINT,D3DTEXF_POINT); // show pixels
        if (dwStage < 4)
            i_Projective(dwStage, b_ps1x_ProjectiveDivide);
    }
    return dwStage;
}

void CBlender_Compile::r_Sampler_rtf(LPCSTR name, LPCSTR texture, bool b_ps1x_ProjectiveDivide)
{
    r_Sampler(name, texture, b_ps1x_ProjectiveDivide, D3DTADDRESS_CLAMP, D3DTEXF_POINT, D3DTEXF_NONE, D3DTEXF_POINT);
}
void CBlender_Compile::r_Sampler_clf(LPCSTR name, LPCSTR texture, bool b_ps1x_ProjectiveDivide)
{
    r_Sampler(name, texture, b_ps1x_ProjectiveDivide, D3DTADDRESS_CLAMP, D3DTEXF_LINEAR, D3DTEXF_NONE, D3DTEXF_LINEAR);
}
void CBlender_Compile::r_Sampler_clw(LPCSTR name, LPCSTR texture, bool b_ps1x_ProjectiveDivide)
{
    u32 s = r_Sampler(
        name, texture, b_ps1x_ProjectiveDivide, D3DTADDRESS_CLAMP, D3DTEXF_LINEAR, D3DTEXF_NONE, D3DTEXF_LINEAR);
    if (u32(-1) != s)
        RS.SetSAMP(s, D3DSAMP_ADDRESSW, D3DTADDRESS_WRAP);
}

#if defined(USE_VK) && RENDER == R_R1
// x -- порог альфа-теста (0..1, отрицательный -- без теста), y -- туман (0/1).
// Экземпляр на каждое сочетание: привязка константы общая для прохода.
class cl_r1_ffp final : public R_constant_setup
{
public:
    float aref{ -1.f };
    float fog{};
    void setup(CBackend& cmd_list, R_constant* C) override { cmd_list.set_c(C, aref, fog, 0.f, 0.f); }
};

static R_constant_setup* r1_ffp_binder(u32 aref, bool fog)
{
    static cl_r1_ffp binders[257][2];
    const u32 idx = aref > 255 ? 256 : aref;
    cl_r1_ffp& b = binders[idx][fog ? 1 : 0];
    b.aref = idx == 256 ? -1.f : float(idx) / 255.f;
    b.fog = fog ? 1.f : 0.f;
    return &b;
}
#endif

#if defined(USE_VK) && RENDER == R_R1
void CBlender_Compile::r1_bind_ffp()
{
    r_Constant("r1_ffp", r1_ffp_binder(r1_aref, r1_fog));
    // Карту теней солнца объявляют все освещённые солнцем шейдеры R1P; привязка одна на оба пути (PassEnd и r_End).
    if (ps_r1p)
    {
        r_Sampler_cmp("s_smap", r1p_RT_smap_depth);
        r_Sampler_cmp("s_lsmap", r1p_RT_lsmap); // фонарь и лампы: только в проходах света
        r_Sampler_clf("s_wsky0", r2_T_sky0); // небо в лужах
        r_Sampler_clf("s_wsky1", r2_T_sky1);
    }
}

void CBlender_Compile::r1p_smap_pass(pcstr vs, const shared_str& base, int aref)
{
    if (!ps_r1p)
        return;
    const bool test = aref >= 0;
    r_Pass(vs, test ? "r1p_smap" : "null", false, TRUE, TRUE, FALSE, D3DBLEND_ONE, D3DBLEND_ZERO, test, test ? u32(aref) : 0);
    r_CullMode(D3DCULL_NONE);
    r_ColorWriteEnable(false, false, false, false);
    if (test)
        r_Sampler("s_base", base);
    r_End();
}
#endif

#if defined(USE_VK) && RENDER == R_R1 && defined(XR_PLATFORM_ANDROID)
// Проход глубины: тот же вершинный шейдер (положение считается так же, глубина совпадает бит в бит),
// пустой пиксельный, цвет не пишется, текстур нет. RS ещё хранит состояние основного прохода.
void CBlender_Compile::r1_make_zfill(ref_pass& main_pass)
{
    if (main_pass->zfill)
        return;
    r_ColorWriteEnable(false, false, false, false);
    ctable.clear();
    passTextures.clear();
    PassSET_Shaders(r1_vs_name, "null"); // программа (vs + пустой ps) и константы вершинного шейдера
    SetMapping();
    dest.constants = RImplementation.Resources->_CreateConstantTable(ctable);
    dest.state = RImplementation.Resources->_CreateState(RS.GetContainer());
    dest.T = RImplementation.Resources->_CreateTextureList(passTextures);
    main_pass->zfill = RImplementation.Resources->_CreatePass(dest);
}
#endif

void CBlender_Compile::r_End()
{
#if defined(USE_VK) && RENDER == R_R1
    r1_bind_ffp();
#endif
    SetMapping();
    dest.constants = RImplementation.Resources->_CreateConstantTable(ctable);
    dest.state = RImplementation.Resources->_CreateState(RS.GetContainer());
    dest.T = RImplementation.Resources->_CreateTextureList(passTextures);
    dest.C = nullptr;
    dest.M = nullptr;
    ref_pass main_pass = RImplementation.Resources->_CreatePass(dest);
#if defined(USE_VK) && RENDER == R_R1 && defined(XR_PLATFORM_ANDROID)
    if (r1_zfill_ok)
        r1_make_zfill(main_pass);
#endif
    SH->passes.push_back(main_pass);
}
} // namespace xray::render::RENDER_NAMESPACE
