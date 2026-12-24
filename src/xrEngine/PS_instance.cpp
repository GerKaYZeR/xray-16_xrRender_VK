//----------------------------------------------------
// file: TempObject.cpp
//----------------------------------------------------
#include "stdafx.h"
#pragma hdrstop

#include "PS_instance.h"
#include "IGame_Persistent.h"
#include "xrCore/Threading/TaskManager.hpp"
#include <atomic>
#include <thread>

ENGINE_API int ps_particles_mt = 1;
namespace
{
std::atomic<bool> s_particles_window{ false };
std::atomic<u32> s_particles_running{ 0 };
} // namespace

void particles_mt_wait()
{
    while (s_particles_running.load())
    {
        if (!TaskScheduler || !TaskScheduler->ExecuteOneTask())
            std::this_thread::yield();
    }
}

void particles_mt_window(bool open)
{
    s_particles_window.store(open);
    if (!open)
        particles_mt_wait();
}

// Счётчик растёт до проверки окна: рендер, закрыв окно, увидит задачу, даже если она ставится в этот самый момент.
bool particles_mt_begin()
{
    if (!ps_particles_mt || !TaskScheduler || !s_particles_window.load())
        return false;
    s_particles_running.fetch_add(1);
    if (!s_particles_window.load())
    {
        s_particles_running.fetch_sub(1);
        return false;
    }
    return true;
}

void particles_mt_end() { s_particles_running.fetch_sub(1); }

CPS_Instance::CPS_Instance(bool destroy_on_game_load)
    : SpatialBase(g_pGamePersistent->SpatialSpace), m_destroy_on_game_load(destroy_on_game_load)
{
    g_pGamePersistent->ps_active.insert(this);
    renderable.pROS_Allowed = false;

    m_iLifeTime = int_max;
    m_bAutoRemove = true;
    m_bDead = false;
}
extern ENGINE_API bool g_bRendering;

//----------------------------------------------------
CPS_Instance::~CPS_Instance()
{
    VERIFY(!g_bRendering);
    auto it = g_pGamePersistent->ps_active.find(this);
    VERIFY(it != g_pGamePersistent->ps_active.end());
    g_pGamePersistent->ps_active.erase(it);

    [[maybe_unused]] auto it2 = std::find(g_pGamePersistent->ps_destroy.begin(), g_pGamePersistent->ps_destroy.end(), this);
    VERIFY(it2 == g_pGamePersistent->ps_destroy.end());

    spatial_unregister();
    shedule_unregister();
}
//----------------------------------------------------
void CPS_Instance::shedule_Update(u32 dt)
{
    ZoneScoped;

    if (renderable.pROS)
        GEnv.Render->ros_destroy(renderable.pROS); //. particles doesn't need ROS

    ScheduledBase::shedule_Update(dt);
    m_iLifeTime -= dt;

    // remove???
    if (m_bDead)
        return;
    if (m_bAutoRemove && m_iLifeTime <= 0)
        PSI_destroy();
}
//----------------------------------------------------
void CPS_Instance::PSI_destroy()
{
    m_bDead = true;
    m_iLifeTime = 0;
    g_pGamePersistent->ps_destroy.push_back(this);
}
//----------------------------------------------------
void CPS_Instance::PSI_internal_delete()
{
    CPS_Instance* self = this;
    xr_delete(self);
}
