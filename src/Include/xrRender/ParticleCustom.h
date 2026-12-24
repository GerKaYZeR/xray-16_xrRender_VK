#ifndef ParticleCustom_included
#define ParticleCustom_included
#pragma once

class IParticleCustom
{
public:
    virtual ~IParticleCustom() { ; }
    virtual void OnDeviceCreate() = 0;
    virtual void OnDeviceDestroy() = 0;

    virtual void UpdateParent(const Fmatrix& m, const Fvector& velocity, BOOL bXFORM) = 0;
    virtual void OnFrame(u32 dt) = 0;
    // Можно ли обновлять (OnFrame) на рабочем потоке: обновление трогает только сам эффект -- не рождает и не
    // удаляет дочерние эффекты, не зовёт обратных вызовов игры, не ищет столкновений с подвижными объектами.
    virtual bool ParallelSafe() { return false; }

    virtual void Play() = 0;
    virtual void Stop(BOOL bDefferedStop = TRUE) = 0;
    virtual BOOL IsPlaying() = 0;

    virtual u32 ParticlesCount() = 0;

    virtual float GetTimeLimit() = 0;
    virtual BOOL IsLooped() { return GetTimeLimit() < 0.f; }
    virtual const shared_str Name() = 0;
    virtual void SetHudMode(BOOL b) = 0;
    virtual BOOL GetHudMode() = 0;
};

#endif //	ParticleCustom_included
