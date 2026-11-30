#pragma once

#include "xrCore/xrCore.h"
#include "xrEngine/Render.h"
#include "Include/xrRender/UIRender.h"
#include "vk_core.hpp"

namespace xray::render::RENDER_NAMESPACE
{
class CVulkanRender final : public IRender
{
public:
    VkDeviceContext ctx{};

    GenerationLevel GetGeneration() const override { return GENERATION_R2; }
    BackendAPI GetBackendAPI() const override { return BackendAPI::D3D11; }
    bool is_sun_static() override { return false; }
    u32 get_dx_level() override { return 0x000B0000; }

    void create() override {}
    void destroy() override {}
    void reset_begin() override {}
    void reset_end() override {}

    void level_Load(IReader*) override {}
    void level_Unload() override {}

    HRESULT shader_compile(pcstr, IReader*, pcstr, pcstr, u32, void*&) override
    {
        return static_cast<HRESULT>(0x80004005);
    }
    void DumpStatistics(IGameFont&, IPerformanceAlert*) override {}

    pcstr getShaderPath() override { return "vk\\"; }
    IRenderVisual* getVisual(int) override { return nullptr; }
    xrImTextureData GetImGuiTextureId(pcstr) override { return {}; }

    void add_Visual(u32, IRenderable*, IRenderVisual*, Fmatrix&) override {}
    void add_StaticWallmark(const wm_shader&, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void add_StaticWallmark(IWallMarkArray*, const Fvector&, float, CDB::TRI*, Fvector*) override {}
    void clear_static_wallmarks() override {}
    void add_SkeletonWallmark(const Fmatrix*, IKinematics*, IWallMarkArray*, const Fvector&, const Fvector&, float) override {}

    IRender_ObjectSpecific* ros_create(IRenderable*) override { return nullptr; }
    void ros_destroy(IRender_ObjectSpecific*&) override {}

    IRender_Light* light_create() override { return nullptr; }
    IRender_Glow* glow_create() override { return nullptr; }

    IRenderVisual* model_CreateParticles(pcstr) override { return nullptr; }
    IRenderVisual* model_Create(pcstr, IReader* = nullptr) override { return nullptr; }
    IRenderVisual* model_CreateChild(pcstr, IReader*) override { return nullptr; }
    IRenderVisual* model_Duplicate(IRenderVisual*) override { return nullptr; }
    void model_Delete(IRenderVisual*&, bool = false) override {}
    void model_Logging(bool) override {}
    void models_Prefetch() override {}
    void models_Clear(bool) override {}

    bool occ_visible(vis_data&) override { return true; }
    bool occ_visible(Fbox&) override { return true; }
    bool occ_visible(sPoly&) override { return true; }

    void Calculate() override {}
    void Render() override {}
    void RenderMenu() override {}
    void BeforeWorldRender() override {}
    void AfterWorldRender() override {}

    void Screenshot(ScreenshotMode = SM_NORMAL, pcstr = nullptr) override {}
    void SetPostProcessParams(const SPPInfo&) override {}

    void setGamma(float) override {}
    void setBrightness(float) override {}
    void setContrast(float) override {}
    void updateGamma() override {}

    void ObtainRequiredWindowFlags(u32& windowFlags) override;
    void Create(SDL_Window* hWnd, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;
    void Reset(SDL_Window* hWnd, u32& dwWidth, u32& dwHeight, float& fWidth_2, float& fHeight_2) override;
    void Destroy() override;
    void OnDeviceCreate(pcstr) override {}
    void OnDeviceDestroy(bool) override {}
    void SetupStates() override {}

    void overdrawBegin() override {}
    void overdrawEnd() override {}

    void DeferredLoad(bool) override {}
    void ResourcesDeferredUpload() override {}
    void ResourcesDeferredUnload() override {}
    void ResourcesGetMemoryUsage(u32& m_base, u32& c_base, u32& m_lmaps, u32& c_lmaps) override
    {
        m_base = c_base = m_lmaps = c_lmaps = 0;
    }
    void ResourcesDestroyNecessaryTextures() override {}
    void ResourcesStoreNecessaryTextures() override {}
    void ResourcesDumpMemoryUsage() override {}

    bool HWSupportsShaderYUV2RGB() override { return false; }

    DeviceState GetDeviceState() override { return DeviceState::Normal; }
    bool GetForceGPU_REF() override { return false; }
    u32 GetCacheStatPolys() override { return 0; }
    void OnCameraUpdated() override {}

    void Begin() override;
    void Clear() override {}
    void End() override;
    void ClearTarget() override {}

    void SetCacheXform(Fmatrix&, Fmatrix&) override {}
    void OnAssetsChanged() override {}

    RenderContext GetCurrentContext() const override { return PrimaryContext; }
    void MakeContextCurrent(RenderContext) override {}
};

class CVulkanUIRender final : public IUIRender
{
    std::vector<VkUiVertex> m_verts;
    std::vector<VkUiVertex> m_list;
    ePrimitiveType m_primType = ptNone;
    ePointType m_pointType = pttNone;
    VkDescriptorSet m_currentSet = VK_NULL_HANDLE; // текстура текущего шейдера

public:
    void CreateUIGeom() override {}
    void DestroyUIGeom() override {}
    void SetShader(IUIShader& shader) override;
    void SetAlphaRef(int) override {}
    void SetScissor(Irect* = nullptr) override {}
    void PushPoint(float x, float y, float z, u32 C, float u, float v) override;
    void StartPrimitive(u32 iMaxVerts, ePrimitiveType primType, ePointType pointType) override;
    void FlushPrimitive() override;
    LPCSTR UpdateShaderName(LPCSTR, LPCSTR sh_name) override { return sh_name; }
    void CacheSetXformWorld(const Fmatrix&) override {}
    void CacheSetCullMode(CullMode) override {}
};

extern CVulkanRender RImplementation;
extern CVulkanUIRender UIRenderImpl;
} // namespace xray::render::RENDER_NAMESPACE
