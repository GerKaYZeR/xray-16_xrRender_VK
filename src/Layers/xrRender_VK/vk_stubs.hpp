#pragma once

#include "Include/xrRender/StatGraphRender.h"
#include "Include/xrRender/EnvironmentRender.h"
#include "Include/xrRender/RainRender.h"
#include "Include/xrRender/LensFlareRender.h"
#include "Include/xrRender/ThunderboltRender.h"
#include "Include/xrRender/ThunderboltDescRender.h"
#include "Include/xrRender/WallMarkArray.h"
#include "Include/xrRender/UISequenceVideoItem.h"
#include "xrCore/xrCore.h"
#include "xrEngine/Render.h"
#include "Include/xrRender/RenderFactory.h"
#include "Include/xrRender/ImGuiRender.h"
#include "Include/xrRender/FontRender.h"
#include "Include/xrRender/UIShader.h"
#include "Include/xrRender/DrawUtils.h"
#include "vk_texture.hpp"

namespace xray::render::RENDER_NAMESPACE
{
	
class CVulkanImGuiRender final : public IImGuiRender

{
    // В новом ImGui (1.92+) за текстуры шрифтов отвечает бэкенд.
    // Пока мы ничего не рисуем, поэтому только подтверждаем запросы ImGui.
    static void EnableTextureSupport()
    {
        if (ImGui::GetCurrentContext())
            ImGui::GetIO().BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    }

public:
    void Copy(IImGuiRender&) override {}
    void Frame() override { EnableTextureSupport(); }

    void Render(ImDrawData* drawData) override
    {
        if (!drawData || !drawData->Textures)
            return;

        for (ImTextureData* tex : *drawData->Textures)
        {
            if (tex->Status == ImTextureStatus_WantCreate)
            {
                // ВРЕМЕННО: настоящую текстуру создадим, когда научимся рисовать
                tex->SetTexID((ImTextureID)(intptr_t)1);
                tex->SetStatus(ImTextureStatus_OK);
            }
            else if (tex->Status == ImTextureStatus_WantUpdates)
            {
                tex->SetStatus(ImTextureStatus_OK);
            }
            else if (tex->Status == ImTextureStatus_WantDestroy && tex->UnusedFrames > 0)
            {
                tex->SetTexID((ImTextureID)0);
                tex->SetStatus(ImTextureStatus_Destroyed);
            }
        }
    }

    void OnDeviceCreate(ImGuiContext* context) override
    {
        if (context)
            ImGui::SetCurrentContext(context);
        EnableTextureSupport();
    }
    void OnDeviceDestroy() override {}
    void OnDeviceResetBegin() override {}
    void OnDeviceResetEnd() override {}
};

class CVulkanFontRender final : public IFontRender
{
    std::string m_tex; // имя текстуры шрифта

public:
    void Initialize(cpcstr, cpcstr texture) override { m_tex = texture ? texture : ""; }
    void OnRender(CGameFont& owner) override;
};

class CVulkanUIShader final : public IUIShader
{
    bool m_inited = false;
    std::string m_tex;

public:
    void Copy(IUIShader& _in) override
    {
        const auto& other = static_cast<const CVulkanUIShader&>(_in);
        m_inited = other.m_inited;
        m_tex = other.m_tex;
    }
    void create(LPCSTR, LPCSTR tex = nullptr) override
    {
        m_tex = tex ? tex : "";
        m_inited = true;
    }
    bool inited() override { return m_inited; }
    void destroy() override
    {
        m_inited = false;
        m_tex.clear();
    }
    bool operator==(const IUIShader& other) const override { return this == &other; }
    bool GetBaseTextureResolution(Fvector2& res) override
    {
        res.set(1.f, 1.f);
        return true;
    }
    xrImTextureData GetImGuiTextureId() override { return {}; }
    const char* TextureName() const { return m_tex.c_str(); }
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

class CVulkanStatGraphRender final : public IStatGraphRender
{
public:
    void Copy(IStatGraphRender&) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void OnRender(CStatGraph&) override {}
};

class CVulkanEnvDescriptorRender final : public IEnvDescriptorRender
{
public:
    void Copy(IEnvDescriptorRender&) override {}
    void OnDeviceCreate(CEnvDescriptor&) override {}
    void OnDeviceDestroy() override {}
};

class CVulkanEnvironmentRender final : public IEnvironmentRender
{
public:
    void Copy(IEnvironmentRender&) override {}
    void RenderSky(CEnvironment&) override {}
    void RenderClouds(CEnvironment&) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void Clear() override {}
    void lerp(CEnvDescriptorMixer&, IEnvDescriptorRender*, IEnvDescriptorRender*) override {}
    particles_systems::library_interface const& particles_systems_library() override
    {
        // ВРЕМЕННО: настоящего объекта пока нет, это заглушка.
        // Если движок вызовет этот метод, будет вылет именно здесь.
        return *static_cast<particles_systems::library_interface const*>(nullptr);
    }
};

class CVulkanRainRender final : public IRainRender
{
    Fsphere m_bounds{};

public:
    void Copy(IRainRender&) override {}
    void Render(CEffect_Rain&) override {}
    const Fsphere& GetDropBounds() const override { return m_bounds; }
};

class CVulkanFlareRender final : public IFlareRender
{
public:
    void Copy(IFlareRender&) override {}
    void CreateShader(LPCSTR, LPCSTR) override {}
    void DestroyShader() override {}
};

class CVulkanLensFlareRender final : public ILensFlareRender
{
public:
    void Copy(ILensFlareRender&) override {}
    void Render(CLensFlare&, BOOL, BOOL, BOOL) override {}
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
};

class CVulkanThunderboltRender final : public IThunderboltRender
{
public:
    void Copy(IThunderboltRender&) override {}
    void Render(CEffect_Thunderbolt&) override {}
};

class CVulkanThunderboltDescRender final : public IThunderboltDescRender
{
public:
    void Copy(IThunderboltDescRender&) override {}
    void CreateModel(LPCSTR) override {}
    void DestroyModel() override {}
};

class CVulkanWallMarkArray final : public IWallMarkArray
{
public:
    void Copy(IWallMarkArray&) override {}
    void AppendMark(LPCSTR) override {}
    void clear() override {}
    bool empty() override { return true; }
    wm_shader GenerateWallmark() override { return wm_shader(); }
};

class CVulkanUISequenceVideoItem final : public IUISequenceVideoItem
{
public:
    void Copy(IUISequenceVideoItem&) override {}
    bool HasTexture() override { return false; }
    void CaptureTexture() override {}
    void ResetTexture() override {}
    BOOL video_IsPlaying() override { return FALSE; }
    void video_Sync(u32) override {}
    void video_Play(BOOL, u32 = 0xFFFFFFFF) override {}
    void video_Stop() override {}
};

class CVulkanRenderFactory final : public IRenderFactory
{
public:
    IUISequenceVideoItem* CreateUISequenceVideoItem() override { return xr_new<CVulkanUISequenceVideoItem>(); }
    void DestroyUISequenceVideoItem(IUISequenceVideoItem* pObject) override { xr_delete(pObject); }

    IUIShader* CreateUIShader() override { return xr_new<CVulkanUIShader>(); }
    void DestroyUIShader(IUIShader* pObject) override { xr_delete(pObject); }

    IStatGraphRender* CreateStatGraphRender() override { return xr_new<CVulkanStatGraphRender>(); }
    void DestroyStatGraphRender(IStatGraphRender* pObject) override { xr_delete(pObject); }

#ifdef DEBUG
    IObjectSpaceRender* CreateObjectSpaceRender() override { return nullptr; }
    void DestroyObjectSpaceRender(IObjectSpaceRender*) override {}
#endif

    IWallMarkArray* CreateWallMarkArray() override { return xr_new<CVulkanWallMarkArray>(); }
    void DestroyWallMarkArray(IWallMarkArray* pObject) override { xr_delete(pObject); }

    IEnvironmentRender* CreateEnvironmentRender() override { return xr_new<CVulkanEnvironmentRender>(); }
    void DestroyEnvironmentRender(IEnvironmentRender* pObject) override { xr_delete(pObject); }

    IEnvDescriptorRender* CreateEnvDescriptorRender() override { return xr_new<CVulkanEnvDescriptorRender>(); }
    void DestroyEnvDescriptorRender(IEnvDescriptorRender* pObject) override { xr_delete(pObject); }

    IRainRender* CreateRainRender() override { return xr_new<CVulkanRainRender>(); }
    void DestroyRainRender(IRainRender* pObject) override { xr_delete(pObject); }

    ILensFlareRender* CreateLensFlareRender() override { return xr_new<CVulkanLensFlareRender>(); }
    void DestroyLensFlareRender(ILensFlareRender* pObject) override { xr_delete(pObject); }

    IImGuiRender* CreateImGuiRender() override { return xr_new<CVulkanImGuiRender>(); }
    void DestroyImGuiRender(IImGuiRender* pObject) override { xr_delete(pObject); }

    IThunderboltRender* CreateThunderboltRender() override { return xr_new<CVulkanThunderboltRender>(); }
    void DestroyThunderboltRender(IThunderboltRender* pObject) override { xr_delete(pObject); }

    IThunderboltDescRender* CreateThunderboltDescRender() override { return xr_new<CVulkanThunderboltDescRender>(); }
    void DestroyThunderboltDescRender(IThunderboltDescRender* pObject) override { xr_delete(pObject); }

    IFlareRender* CreateFlareRender() override { return xr_new<CVulkanFlareRender>(); }
    void DestroyFlareRender(IFlareRender* pObject) override { xr_delete(pObject); }

    IFontRender* CreateFontRender() override { return xr_new<CVulkanFontRender>(); }
    void DestroyFontRender(IFontRender* pObject) override { xr_delete(pObject); }
};

extern CVulkanRenderFactory RenderFactoryImpl;
extern CVulkanDU DUImpl;
} // namespace xray::render::RENDER_NAMESPACE
