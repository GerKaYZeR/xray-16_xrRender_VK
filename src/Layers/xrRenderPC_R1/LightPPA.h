// LightPPA.h: interface for the CLightPPA class.
//
//////////////////////////////////////////////////////////////////////

#if !defined(AFX_LIGHTPPA_H__E5B97AC9_84A6_4773_9FEF_3BC5D1CEF8B6__INCLUDED_)
#define AFX_LIGHTPPA_H__E5B97AC9_84A6_4773_9FEF_3BC5D1CEF8B6__INCLUDED_
#pragma once

#include "Layers/xrRender/light.h"

namespace xray::render::RENDER_NAMESPACE
{

struct CLightR_Vertex
{
    Fvector P;
    Fvector N;
    float u0, v0;
    float u1, v1;
};

class CLightR_Manager
{
    xrXRC xrc;
    xr_vector<light*> selected_point;
    xr_vector<light*> selected_spot;

    // For FFP
    ref_shader hShader;
    ref_geom hGeom;

public:
    CLightR_Manager();
    virtual ~CLightR_Manager();

    void add(light* L);
    void render(u32 _priority);
    void render_point(u32 _priority);
    static Fbox r1p_walls(light& L);
    void grass_lamps(); // R1: лампы для вершинного шейдера травы (R1_GrassLight.cpp)
    void r1p_budget(); // R1P: сколько ламп перерисовывают мир (r1p_lamps)
    void render_spot(u32 _priority);
    bool r1p_ready() const { return r1p_collected == Device.dwFrame; }
    void collect_r1p(); // R1P: что освещает каждая лампа -- один обход на лампу, до отрисовки мира
    void render_ffp();

private:
    void render_ffp_light(const light& L);

    struct r1p_job
    {
        light* L;
        Fmatrix combine, tcgen;
        float scale;
        Fvector volume[8]; // что достаёт свет: прямоугольник на экране -- по нему
        bool hud;
        u8 bit; // см. CRender::r1p_lit
        u32 first, count; // предметы в r1p_lit.items
    };
    xr_vector<r1p_job> r1p_jobs;
    u32 r1p_collected{}; // кадр, для которого списки собраны
    bool setup_r1p(light& L, r1p_job& job) const;
    void render_r1p(u32 _priority);
    void trim_lite();
};

//////////////////////////////////////////////////////////////////////////
// binders for lighting
//////////////////////////////////////////////////////////////////////////
class cl_light_PR : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_light_C : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_light_XFORM : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};

} // namespace xray::render::RENDER_NAMESPACE

#endif // !defined(AFX_LIGHTPPA_H__E5B97AC9_84A6_4773_9FEF_3BC5D1CEF8B6__INCLUDED_)
