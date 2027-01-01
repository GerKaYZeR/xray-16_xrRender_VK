#pragma once

#include "ParticleEffectDef.h"
#ifdef _EDITOR
#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/dxParticleCustom.h"
#else // _EDITOR
#include "Layers/xrRender/FBasicVisual.h"
#include "Layers/xrRender/dxParticleCustom.h"
#endif // _EDITOR

namespace xray::render::RENDER_NAMESPACE
{
namespace PS
{
class ECORE_API CParticleEffect : public dxParticleCustom
{
    //		friend void ParticleRenderStream( LPVOID lpvParams );
    friend class CPEDef;

protected:
    float m_fElapsedLimit;

    int m_HandleEffect;
    int m_HandleActionList;

    s32 m_MemDT;

    Fvector m_InitialPosition;

public:
    CPEDef* m_Def;
    Fmatrix m_XFORM;

protected:
    DestroyCallback m_DestroyCallback;
    CollisionCallback m_CollisionCallback;

public:
    enum
    {
        flRT_Playing = (1 << 0),
        flRT_DefferedStop = (1 << 1),
        flRT_XFORM = (1 << 2),
        flRT_HUDmode = (1 << 3),
    };
    Flags8 m_RT_Flags;

protected:
    BOOL SaveActionList(IWriter& F);
    BOOL LoadActionList(IReader& F);

    void RefreshShader();

public:
    CParticleEffect();
    virtual ~CParticleEffect();

    void OnFrame(u32 dt);

    u32 RenderTO();
    virtual void Render(CBackend& cmd_list, float LOD, bool use_fast_geo) override;

private:
    u32 ParticleRenderStream(FVF::LIT* pv, u32 count, PAPI::Particle* particles); // сколько спрайтов записано

public:
    virtual void Copy(dxRender_Visual* pFrom);

    virtual void OnDeviceCreate();
    virtual void OnDeviceDestroy();

    virtual void UpdateParent(const Fmatrix& m, const Fvector& velocity, BOOL bXFORM);

    BOOL Compile(CPEDef* def);

    CPEDef* GetDefinition() const { return m_Def; }
    // Частица, которая картинку не меняет: погасла по тому каналу, которым её смешивает шейдер эффекта.
    static bool Faint(u32 mode, u32 color)
    {
        constexpr u32 limit = 1; // 1/255 самого яркого цвета -- меньше шага экрана
        if (mode & CPEDef::faintAlpha)
            return (color >> 24) <= limit;
        if (mode & CPEDef::faintColor)
            return ((color >> 16) & 0xFF) <= limit && ((color >> 8) & 0xFF) <= limit && (color & 0xFF) <= limit;
        return false;
    }
    // Туман и пыль -- почти прозрачные спрайты без своего света. В тёмной ночи «Тени Чернобыля» (soc_night в
    // dxEnvironmentRender.cpp) они светились бы серым: гаснут вместе с небом. Плотные (огонь, взрывы) не меняются.
    static inline float s_HazeLight = 1.f;
    u32 HazeColor(u32 color) const
    {
#if RENDER == R_R1
        const u32 alpha = color >> 24;
        if (s_HazeLight < 0.99f && alpha < 96 && 0 == xr_stricmp(m_Def->m_ShaderName.c_str(), "particles\\blend"))
        {
            const u32 k = u32((alpha <= 48 ? s_HazeLight : s_HazeLight + (1.f - s_HazeLight) * float(alpha - 48) / 48.f) * 256.f);
            return (color & 0xFF000000) | ((((color & 0xFF00FF) * k) >> 8) & 0xFF00FF) | ((((color & 0xFF00) * k) >> 8) & 0xFF00);
        }
#endif
        return color;
    }
    // Спрайты, которые уже нарисованы одним собранным слоем (CRenderTarget::bake_prepare), -- по номерам, на один кадр.
    u64 m_BakedMask{};
    u32 m_BakedFrame{ u32(-1) };
    // Простые спрайты к камере: callback(номер, центр, верх, право, tc угла, tc угла, цвет). false -- эффект другой.
    template <typename Callback>
    bool ForEachSprite(Callback&& callback) const
    {
        if (!m_Def || !m_Def->m_Flags.is(CPEDef::dfSprite) || m_Def->m_Flags.is(CPEDef::dfAlignToPath) ||
            m_Def->m_Flags.is(CPEDef::dfCulling) || m_RT_Flags.is(flRT_HUDmode))
            return false;
        PAPI::Particle* particles = nullptr;
        u32 count = 0;
        PAPI::ParticleManager()->GetParticles(m_HandleEffect, particles, count);
        for (u32 i = 0; i < count && i < 64; ++i)
        {
            const PAPI::Particle& m = particles[i];
            float rx = m.size.x * .5f, ry = m.size.y * .5f;
            if (m_Def->m_Flags.is(CPEDef::dfVelocityScale))
            {
                const float speed = _sqrt(m.vel.x * m.vel.x + m.vel.y * m.vel.y + m.vel.z * m.vel.z);
                rx += speed * m_Def->m_VelocityScale.x;
                ry += speed * m_Def->m_VelocityScale.y;
            }
            Fvector p, right, top;
            p.set(m.pos.x, m.pos.y, m.pos.z);
            if (m_RT_Flags.is(flRT_XFORM))
                m_XFORM.transform_tiny(p);
            const float sina = std::sin(m.rot.x), cosa = std::cos(m.rot.x);
            right.set(Device.vCameraTop).mul(rx * sina).mad(Device.vCameraRight, rx * cosa);
            top.set(Device.vCameraTop).mul(ry * cosa).mad(Device.vCameraRight, -ry * sina);
            Fvector2 lt, rb;
            lt.set(0.f, 0.f);
            rb.set(1.f, 1.f);
            if (m_Def->m_Flags.is(CPEDef::dfFramed))
                m_Def->m_Frame.CalculateTC(iFloor(float(m.frame) / 255.f), lt, rb);
            callback(i, p, top, right, lt, rb, HazeColor(m.color));
        }
        return true;
    }
    // Где на самом деле нарисуются частицы: quad(центр, верх, право) -- спрайт с углами ±верх±право, sphere(центр,
    // радиус) -- для редких выравниваний. Те же размеры и поворот, что в ParticleRenderStream. false -- режим рук.
    // skip(цвет) -- какие частицы не считать.
    template <typename Quad, typename Sphere, typename Skip>
    bool ForEachBounds(Quad&& quad, Sphere&& sphere, Skip&& skip) const
    {
        if (m_RT_Flags.is(flRT_HUDmode))
            return false;
        PAPI::Particle* particles = nullptr;
        u32 count = 0;
        PAPI::ParticleManager()->GetParticles(m_HandleEffect, particles, count);
        const bool xform = m_RT_Flags.is(flRT_XFORM);
        for (u32 i = 0; i < count; ++i)
        {
            const PAPI::Particle& m = particles[i];
            if (skip(m.color))
                continue;
            float rx = m.size.x * .5f, ry = m.size.y * .5f;
            const float speed = _sqrt(m.vel.x * m.vel.x + m.vel.y * m.vel.y + m.vel.z * m.vel.z);
            if (m_Def->m_Flags.is(CPEDef::dfVelocityScale))
            {
                rx += speed * m_Def->m_VelocityScale.x;
                ry += speed * m_Def->m_VelocityScale.y;
            }
            Fvector p, T, R;
            p.set(m.pos.x, m.pos.y, m.pos.z);
            if (xform)
                m_XFORM.transform_tiny(p);
            if (m_Def->m_Flags.is(CPEDef::dfAlignToPath))
            {
                if (speed < EPS_S || m_Def->m_Flags.is(CPEDef::dfFaceAlign))
                {
                    sphere(p, _sqrt(rx * rx + ry * ry));
                    continue;
                }
                T.set(m.vel.x / speed, m.vel.y / speed, m.vel.z / speed);
                if (xform)
                    m_XFORM.transform_dir(T);
                R.crossproduct(T, Device.vCameraDirection).normalize_safe();
            }
            else
            {
                T = Device.vCameraTop;
                R = Device.vCameraRight;
            }
            const float sina = std::sin(m.rot.x), cosa = std::cos(m.rot.x);
            Fvector right, top;
            right.set(T).mul(rx * sina).mad(R, rx * cosa);
            top.set(T).mul(ry * cosa).mad(R, -ry * sina);
            quad(p, top, right);
        }
        return true;
    }
    int GetHandleEffect() const { return m_HandleEffect; }
    int GetHandleActionList() { return m_HandleActionList; }
    virtual void Play();
    virtual void Stop(BOOL bDefferedStop = TRUE);
    virtual BOOL IsPlaying() { return m_RT_Flags.is(flRT_Playing); }
    bool ParallelSafe() override
    {
        return m_Def && !m_CollisionCallback && !m_DestroyCallback &&
            !(m_Def->m_Flags.is(CPEDef::dfCollision) && m_Def->m_Flags.is(CPEDef::dfCollisionDyn));
    }
    virtual void SetHudMode(BOOL b) { m_RT_Flags.set(flRT_HUDmode, b); }
    virtual BOOL GetHudMode() { return m_RT_Flags.is(flRT_HUDmode); }
    virtual float GetTimeLimit()
    {
        VERIFY(m_Def);
        return m_Def->m_Flags.is(CPEDef::dfTimeLimit) ? m_Def->m_fTimeLimit : -1.f;
    }

    virtual const shared_str Name()
    {
        VERIFY(m_Def);
        return m_Def->m_Name;
    }

    void SetDestroyCB(DestroyCallback destroy_cb) { m_DestroyCallback = destroy_cb; }
    void SetCollisionCB(CollisionCallback collision_cb) { m_CollisionCallback = collision_cb; }
    void SetBirthDeadCB(PAPI::OnBirthParticleCB bc, PAPI::OnDeadParticleCB dc, void* owner, u32 p) const;

    virtual u32 ParticlesCount();
};
void OnEffectParticleBirth(void* owner, u32 param, PAPI::Particle& m, u32 idx);
void OnEffectParticleDead(void* owner, u32 param, PAPI::Particle& m, u32 idx);

extern const u32 uDT_STEP;
extern const float fDT_STEP;
}
//---------------------------------------------------------------------------
} // namespace xray::render::RENDER_NAMESPACE
