// Rain.h: interface for the CRain class.
//
//////////////////////////////////////////////////////////////////////

#ifndef RainH
#define RainH
#pragma once

#include "xrCDB/xr_collide_defs.h"

#include "Include/xrRender/FactoryPtr.h"
#include "Include/xrRender/RainRender.h"

// refs
class ENGINE_API IRender_DetailModel;

namespace xray::render
{
namespace render_r4
{
class dxRainRender;
}
namespace render_gl
{
class dxRainRender;
}
namespace render_vk
{
class dxRainRender;
}
namespace render_vk_r1
{
class dxRainRender;
}

} // namespace xray::render

class ENGINE_API CEffect_Rain
{
    friend class xray::render::render_r4::dxRainRender;
    friend class xray::render::render_gl::dxRainRender;
    friend class xray::render::render_vk::dxRainRender;
    friend class xray::render::render_vk_r1::dxRainRender;

private:
    struct Item
    {
        Fvector P;
        Fvector Phit;
        Fvector D;
        float fSpeed;
        u32 dwTime_Life;
        u32 dwTime_Hit;
        u32 uv_set;
        void invalidate() { dwTime_Life = 0; }
    };
    struct Particle
    {
        Particle *next, *prev;
        Fmatrix mXForm;
        Fsphere bounds;
        float time;
    };
    enum States
    {
        stIdle = 0,
        stWorking
    };

private:
    // Visualization (rain) and (drops)
    FactoryPtr<IRainRender> m_pRender;

    // Data and logic
    xr_vector<Item> items;
    States state;

    // Particles
    xr_vector<Particle> particle_pool;
    Particle* particle_active;
    Particle* particle_idle;

    // Sounds
    ref_sound snd_Ambient;

    // Utilities
    void p_create();
    void p_destroy();

    void p_remove(Particle* P, Particle*& LST);
    void p_insert(Particle* P, Particle*& LST);
    int p_size(Particle* LST);
    Particle* p_allocate();
    void p_free(Particle* P);

    // Some methods
    void Born(Item& dest, float radius);
    void BornPrepare(Item& dest, float radius);
    // Рождение пачки капель за кадр: статическая часть луча -- параллельно (Rain.cpp).
    void BornBatch(Item* const* items, size_t count, float radius);
    void Hit(Fvector& pos);
    bool RayPick(const Fvector& s, const Fvector& d, float& range, collide::rq_target tgt);
    void RenewItem(Item& dest, float height, bool bHit);

public:
    CEffect_Rain();
    ~CEffect_Rain();

    void Render();
    void OnFrame();
};

#endif // RainH
