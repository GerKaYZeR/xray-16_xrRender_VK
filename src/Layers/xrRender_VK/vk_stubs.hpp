#pragma once

#include "xrCore/xrCore.h"
#include "xrEngine/Render.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/ImGuiRender.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/DrawUtils.h"

namespace xray::render::RENDER_NAMESPACE
{
class CVulkanImGuiRender final : public IImGuiRender
{
public:
    void Copy(IImGuiRender&) override {}
    void Frame() override {}
    void Render(ImDrawData*) override {}
    void OnDeviceCreate(ImGuiContext*) override {}
    void OnDeviceDestroy() override {}
    void OnDeviceResetBegin() override {}
    void OnDeviceResetEnd() override {}
};

class CVulkanFontRender final : public IFontRender
{
public:
    void Initialize(cpcstr, cpcstr) override {}
    void OnRender(CGameFont&) override {}
};

class CVulkanUIShader final : public IUIShader
{
    bool m_inited = false;

public:
    void Copy(IUIShader& _in) override
    {
        m_inited = static_cast<const CVulkanUIShader&>(_in).m_inited;
    }
    void create(LPCSTR, LPCSTR = nullptr) override { m_inited = true; }
    bool inited() override { return m_inited; }
    void destroy() override { m_inited = false; }
    bool operator==(const IUIShader& other) const override { return this == &other; }
    bool GetBaseTextureResolution(Fvector2& res) override
    {
        res.set(1.f, 1.f);
        return true;
    }
    xrImTextureData GetImGuiTextureId() override { return {}; }
};

class CVulkanDU final : public CDUInterface
{
public:
    void DrawCross(const Fvector&, float, float, float, float, float, float, u32, BOOL = false) override {}
    void DrawCross(const Fvector&, float, u32, BOOL = false) override {}
    void DrawFlag(const Fvector&, float, float, float, float, u32, BOOL) override {}
    void DrawRomboid(const Fvector&, float, u32) override {}
    void DrawJoint(const Fvector&, float, u32) override {}
    void DrawSpotLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void DrawDirectionalLight(const Fvector&, const Fvector&, float, float, u32) override {}
    void DrawPointLight(const Fvector&, float, u32) override {}
    void DrawSound(const Fvector&, float, u32) override {}
    void DrawLineSphere(const Fvector&, float, u32, BOOL) override {}
    void dbgDrawPlacement(const Fvector&, int, u32, LPCSTR = 0, u32 = 0xffffffff) override {}
    void dbgDrawVert(const Fvector&, u32, LPCSTR = 0) override {}
    void dbgDrawEdge(const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void dbgDrawFace(const Fvector&, const Fvector&, const Fvector&, u32, LPCSTR = 0) override {}
    void DrawFace(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawLine(const Fvector&, const Fvector&, u32) override {}
    void DrawLink(const Fvector&, const Fvector&, float, u32) override {}
    void DrawFaceNormal(const Fvector&, const Fvector&, const Fvector&, float, u32) override {}
    void DrawFaceNormal(const Fvector*, float, u32) override {}
    void DrawFaceNormal(const Fvector&, const Fvector&, float, u32) override {}
    void DrawSelectionBox(const Fvector&, const Fvector&, u32* = 0) override {}
    void DrawSelectionBoxB(const Fbox&, u32* = 0) override {}
    void DrawIdentSphere(BOOL, BOOL, u32, u32) override {}
    void DrawIdentSpherePart(BOOL, BOOL, u32, u32) override {}
    void DrawIdentCone(BOOL, BOOL, u32, u32) override {}
    void DrawIdentCylinder(BOOL, BOOL, u32, u32) override {}
    void DrawIdentBox(BOOL, BOOL, u32, u32) override {}
    void DrawBox(const Fvector&, const Fvector&, BOOL, BOOL, u32, u32) override {}
    void DrawAABB(const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawAABB(const Fmatrix&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawOBB(const Fmatrix&, const Fobb&, u32, u32) override {}
    void DrawSphere(const Fmatrix&, const Fvector&, float, u32, u32, BOOL, BOOL) override {}
    void DrawSphere(const Fmatrix&, const Fsphere&, u32, u32, BOOL, BOOL) override {}
    void DrawCylinder(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void DrawCone(const Fmatrix&, const Fvector&, const Fvector&, float, float, u32, u32, BOOL, BOOL) override {}
    void DrawPlane(const Fvector&, const Fvector2&, const Fvector&, u32, u32, BOOL, BOOL, BOOL) override {}
    void DrawPlane(const Fvector&, const Fvector&, const Fvector2&, u32, u32, BOOL, BOOL, BOOL) override {}
    void DrawRectangle(const Fvector&, const Fvector&, const Fvector&, u32, u32, BOOL, BOOL) override {}
    void DrawGrid() override {}
    void DrawPivot(const Fvector&, float = 5.f) override {}
    void DrawAxis(const Fmatrix&) override {}
    void DrawObjectAxis(const Fmatrix&, float, BOOL) override {}
    void DrawSelectionRect(const Ivector2&, const Ivector2&) override {}
    void DrawIndexedPrimitive(int, u32, const Fvector&, const Fvector*, const u32&, const u32*, const u32&, const u32&, float = 1.0f) override {}
    void OutText(const Fvector&, LPCSTR, u32 = 0xFF000000, u32 = 0xFF909090) override {}
    void OnDeviceDestroy() override {}
};

class CVulkanRenderFactory final : public IRenderFactory
{
public:
    IUISequenceVideoItem* CreateUISequenceVideoItem() override { return nullptr; }
    void DestroyUISequenceVideoItem(IUISequenceVideoItem*) override {}

    IUIShader* CreateUIShader() override { return xr_new<CVulkanUIShader>(); }
    void DestroyUIShader(IUIShader* pObject) override { xr_delete(pObject); }

    IStatGraphRender* CreateStatGraphRender() override { return nullptr; }
    void DestroyStatGraphRender(IStatGraphRender*) override {}

#ifdef DEBUG
    IObjectSpaceRender* CreateObjectSpaceRender() override { return nullptr; }
    void DestroyObjectSpaceRender(IObjectSpaceRender*) override {}
#endif

    IWallMarkArray* CreateWallMarkArray() override { return nullptr; }
    void DestroyWallMarkArray(IWallMarkArray*) override {}

    IEnvironmentRender* CreateEnvironmentRender() override { return nullptr; }
    void DestroyEnvironmentRender(IEnvironmentRender*) override {}

    IEnvDescriptorRender* CreateEnvDescriptorRender() override { return nullptr; }
    void DestroyEnvDescriptorRender(IEnvDescriptorRender*) override {}

    IRainRender* CreateRainRender() override { return nullptr; }
    void DestroyRainRender(IRainRender*) override {}

    ILensFlareRender* CreateLensFlareRender() override { return nullptr; }
    void DestroyLensFlareRender(ILensFlareRender*) override {}

    IImGuiRender* CreateImGuiRender() override { return xr_new<CVulkanImGuiRender>(); }
    void DestroyImGuiRender(IImGuiRender* pObject) override { xr_delete(pObject); }

    IThunderboltRender* CreateThunderboltRender() override { return nullptr; }
    void DestroyThunderboltRender(IThunderboltRender*) override {}

    IThunderboltDescRender* CreateThunderboltDescRender() override { return nullptr; }
    void DestroyThunderboltDescRender(IThunderboltDescRender*) override {}

    IFlareRender* CreateFlareRender() override { return nullptr; }
    void DestroyFlareRender(IFlareRender*) override {}

    IFontRender* CreateFontRender() override { return xr_new<CVulkanFontRender>(); }
    void DestroyFontRender(IFontRender* pObject) override { xr_delete(pObject); }
};

extern CVulkanRenderFactory RenderFactoryImpl;
extern CVulkanDU DUImpl;
} // namespace xray::render::RENDER_NAMESPACE
