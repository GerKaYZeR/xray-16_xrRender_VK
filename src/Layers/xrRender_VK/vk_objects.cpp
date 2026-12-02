#include "stdafx.h"
#include "vk_render.hpp"
#include "Include/xrRender/RenderVisual.h"
#include "Include/xrRender/ParticleCustom.h"
#include "Include/xrRender/Kinematics.h"
#include "Include/xrRender/KinematicsAnimated.h"

// Объекты-пустышки, которые рендерер отдаёт игре вместо nullptr: модели, частицы, свет, свечение.
// Они ничего не рисуют и почти ничего не умеют. Задача: игра не падает сразу, и мы видим, что ей нужно дальше.

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
// Блок памяти, заполненный нулями, для типов, которых мы пока не умеем создавать
// (кость, данные кости, движение и т.п.). Обращение к такому объекту читает нули.
template <typename T>
T& zero_ref()
{
    alignas(16) static unsigned char buffer[8192] = {};
    return *reinterpret_cast<T*>(buffer);
}

Fmatrix& identity_matrix()
{
    static Fmatrix m = []() {
        Fmatrix x;
        x.identity();
        return x;
    }();
    return m;
}

// Общий "кадр анимации", который отдаём вместо настоящего.
CBlend& dummy_blend()
{
    static CBlend b{};
    static bool inited = false;
    if (!inited)
    {
        b.speed = 1.f;
        b.timeTotal = 0.5f;
        b.blendPower = 1.f;
        b.blendAmount = 1.f;
        inited = true;
    }
    return b;
}

// ---------------------------------------------------------------- свет
class CVulkanLight final : public IRender_Light
{
    bool m_active = false;
    bool m_hud = false;

public:
    void set_type(LT) override {}
    void set_active(bool b) override { m_active = b; }
    bool get_active() override { return m_active; }
    void set_shadow(bool) override {}
    void set_volumetric(bool) override {}
    void set_volumetric_quality(float) override {}
    void set_volumetric_intensity(float) override {}
    void set_volumetric_distance(float) override {}
    void set_position(const Fvector&) override {}
    void set_rotation(const Fvector&, const Fvector&) override {}
    void set_cone(float) override {}
    void set_range(float) override {}
    void set_virtual_size(float) override {}
    void set_texture(pcstr) override {}
    void set_color(const Fcolor&) override {}
    void set_color(float, float, float) override {}
    void set_hud_mode(bool b) override { m_hud = b; }
    bool get_hud_mode() override { return m_hud; }
};

// ---------------------------------------------------------------- свечение
class CVulkanGlow final : public IRender_Glow
{
    bool m_active = false;

public:
    void set_active(bool b) override { m_active = b; }
    bool get_active() override { return m_active; }
    void set_position(const Fvector&) override {}
    void set_direction(const Fvector&) override {}
    void set_radius(float) override {}
    void set_texture(pcstr) override {}
    void set_color(const Fcolor&) override {}
    void set_color(float, float, float) override {}
};

// ---------------------------------------------------------------- освещённость объекта
class CVulkanObjectSpecific final : public IRender_ObjectSpecific
{
    float m_hemiCube[6] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};

public:
    void force_mode(u32) override {}
    float get_luminocity() override { return 0.5f; }
    float get_luminocity_hemi() override { return 0.5f; }
    float* get_luminocity_hemi_cube() override { return m_hemiCube; }
};

// ---------------------------------------------------------------- частицы
class CVulkanParticleVisual final : public IRenderVisual, public IParticleCustom
{
    vis_data m_vis{};
    shared_str m_name;
    bool m_playing = false;
    BOOL m_hud = FALSE;

public:
    explicit CVulkanParticleVisual(pcstr name) : m_name(name) {}

    // IRenderVisual
    vis_data& getVisData() override { return m_vis; }
    u32 getType() const override { return 0; }
    IParticleCustom* dcast_ParticleCustom() override { return this; }

    // IParticleCustom
    void OnDeviceCreate() override {}
    void OnDeviceDestroy() override {}
    void UpdateParent(const Fmatrix&, const Fvector&, BOOL) override {}
    void OnFrame(u32) override {}
    void Play() override { m_playing = true; }
    void Stop(BOOL) override { m_playing = false; }
    BOOL IsPlaying() override { return m_playing ? TRUE : FALSE; }
    u32 ParticlesCount() override { return 0; }
    float GetTimeLimit() override { return 1.0f; } // положительное значение: эффект не "вечный"
    const shared_str Name() override { return m_name; }
    void SetHudMode(BOOL b) override { m_hud = b; }
    BOOL GetHudMode() override { return m_hud; }
};

// ---------------------------------------------------------------- модель со скелетом и анимацией
// Один скелет из одной кости, ни одной настоящей анимации.
class CVulkanModelVisual final : public IRenderVisual, public IKinematics, public IKinematicsAnimated
{
    vis_data m_vis{};

public:
    // IRenderVisual
    vis_data& getVisData() override { return m_vis; }
    u32 getType() const override { return 0; }
    IKinematics* dcast_PKinematics() override { return this; }
    IKinematicsAnimated* dcast_PKinematicsAnimated() override { return this; }

    // IKinematics
    void Bone_Calculate(CBoneData*, Fmatrix*) override {}
    void Bone_GetAnimPos(Fmatrix& pos, u16, u8, bool) override { pos.identity(); }
    bool PickBone(const Fmatrix&, pick_result&, float, const Fvector&, const Fvector&, u16) override { return false; }
    void EnumBoneVertices(SEnumVerticesCallback&, u16) override {}

    u16 LL_BoneID(LPCSTR) override { return 0; }
    u16 LL_BoneID(const shared_str&) override { return 0; }
    LPCSTR LL_BoneName_dbg(u16) override { return "dummy"; }

    CInifile* LL_UserData() override { return nullptr; }
    accel* LL_Bones() override
    {
        static accel s_bones;
        return &s_bones;
    }

    CBoneInstance& LL_GetBoneInstance(u16) override { return zero_ref<CBoneInstance>(); }
    CBoneData& LL_GetData(u16) override { return zero_ref<CBoneData>(); }
    const IBoneData& GetBoneData(u16) const override { return zero_ref<IBoneData>(); }

    u16 LL_BoneCount() const override { return 1; }
    u16 LL_VisibleBoneCount() override { return 1; }

    Fmatrix& LL_GetTransform(u16) override { return identity_matrix(); }
    const Fmatrix& LL_GetTransform(u16) const override { return identity_matrix(); }
    Fmatrix& LL_GetTransform_R(u16) override { return identity_matrix(); }
    Fobb& LL_GetBox(u16) override { return zero_ref<Fobb>(); }
    const Fbox& GetBox() const override { return zero_ref<Fbox>(); }
    void LL_GetBindTransform(xr_vector<Fmatrix>& matrices) override { matrices.assign(1, identity_matrix()); }
    int LL_GetBoneGroups(xr_vector<xr_vector<u16>>&) override { return 0; }

    u16 LL_GetBoneRoot() override { return 0; }
    void LL_SetBoneRoot(u16) override {}

    BOOL LL_GetBoneVisible(u16) override { return TRUE; }
    void LL_SetBoneVisible(u16, BOOL, BOOL) override {}
    u64 LL_GetBonesVisible() override { return 1; }
    void LL_SetBonesVisible(u64) override {}

    // есть и в IKinematics, и в IKinematicsAnimated: одна функция закрывает обе
    void LL_AddTransformToBone(KinematicsABT::additional_bone_transform&) override {}
    void LL_ClearAdditionalTransform(u16) override {}

    void CalculateBones(BOOL) override {}
    void CalculateBones_Invalidate() override {}
    void Callback(UpdateCallback, void*) override {}

    void SetUpdateCallback(UpdateCallback) override {}
    void SetUpdateCallbackParam(void*) override {}
    UpdateCallback GetUpdateCallback() override { return nullptr; }
    void* GetUpdateCallbackParam() override { return nullptr; }

    IRenderVisual* dcast_RenderVisual() override { return this; }

    // IKinematicsAnimated
    void OnCalculateBones() override {}

    u32 LL_PartBlendsCount(u32) override { return 0; }
    CBlend* LL_PartBlend(u32, u32) override { return nullptr; }
    void LL_IterateBlends(IterateBlendsCallback&) override {}

    u16 LL_MotionsSlotCount() override { return 0; }
    const shared_motions& LL_MotionsSlot(u16) override { return zero_ref<shared_motions>(); }

    CMotionDef* LL_GetMotionDef(MotionID) override { return &zero_ref<CMotionDef>(); }
    CMotion* LL_GetRootMotion(MotionID) override { return &zero_ref<CMotion>(); }
    CMotion* LL_GetMotion(MotionID, u16) override { return &zero_ref<CMotion>(); }

    void LL_BuldBoneMatrixDequatize(const CBoneData*, u8, SKeyTable&) override {}
    void LL_BoneMatrixBuild(CBoneInstance&, const Fmatrix*, const SKeyTable&) override {}

    IBlendDestroyCallback* GetBlendDestroyCallback() override { return nullptr; }
    void SetBlendDestroyCallback(IBlendDestroyCallback*) override {}
    void SetUpdateTracksCalback(IUpdateTracksCallback*) override {}
    IUpdateTracksCallback* GetUpdateTracksCalback() override { return nullptr; }

    MotionID LL_MotionID(LPCSTR) override { return MotionID(); }
    u16 LL_PartID(LPCSTR) override { return 0; }

    CBlend* LL_PlayCycle(u16, MotionID, BOOL, float, float, float, BOOL, PlayCallback, LPVOID, u8) override
    {
        return &dummy_blend();
    }
    CBlend* LL_PlayCycle(u16, MotionID, BOOL, PlayCallback, LPVOID, u8) override { return &dummy_blend(); }
    void LL_CloseCycle(u16, u8) override {}
    void LL_SetChannelFactor(u16, float) override {}

    void UpdateTracks() override {}
    void LL_UpdateTracks(float, bool, bool) override {}

    MotionID ID_Cycle(LPCSTR) override { return MotionID(); }
    MotionID ID_Cycle_Safe(LPCSTR) override { return MotionID(); }
    MotionID ID_Cycle(shared_str) override { return MotionID(); }
    MotionID ID_Cycle_Safe(shared_str) override { return MotionID(); }
    CBlend* PlayCycle(LPCSTR, BOOL, PlayCallback, LPVOID, u8) override { return &dummy_blend(); }
    CBlend* PlayCycle(MotionID, BOOL, PlayCallback, LPVOID, u8) override { return &dummy_blend(); }
    CBlend* PlayCycle(u16, MotionID, BOOL, PlayCallback, LPVOID, u8) override { return &dummy_blend(); }

    MotionID ID_FX(LPCSTR) override { return MotionID(); }
    MotionID ID_FX_Safe(LPCSTR) override { return MotionID(); }
    CBlend* PlayFX(LPCSTR, float) override { return &dummy_blend(); }
    CBlend* PlayFX(MotionID, float) override { return &dummy_blend(); }
    CBlend* PlayFX_Safe(cpcstr, float) override { return &dummy_blend(); }

    const CPartition& partitions() const override { return zero_ref<CPartition>(); }

    float get_animation_length(MotionID) override { return 0.5f; }
};
} // namespace

IRender_ObjectSpecific* CVulkanRender::ros_create(IRenderable*) { return xr_new<CVulkanObjectSpecific>(); }
void CVulkanRender::ros_destroy(IRender_ObjectSpecific*& p) { xr_delete(p); }

IRender_Light* CVulkanRender::light_create() { return xr_new<CVulkanLight>(); }
IRender_Glow* CVulkanRender::glow_create() { return xr_new<CVulkanGlow>(); }

IRenderVisual* CVulkanRender::model_CreateParticles(pcstr name) { return xr_new<CVulkanParticleVisual>(name); }
IRenderVisual* CVulkanRender::model_Create(pcstr, IReader*) { return xr_new<CVulkanModelVisual>(); }
IRenderVisual* CVulkanRender::model_CreateChild(pcstr, IReader*) { return xr_new<CVulkanModelVisual>(); }
IRenderVisual* CVulkanRender::model_Duplicate(IRenderVisual*) { return xr_new<CVulkanModelVisual>(); }
void CVulkanRender::model_Delete(IRenderVisual*& V, bool) { xr_delete(V); }
} // namespace xray::render::RENDER_NAMESPACE
