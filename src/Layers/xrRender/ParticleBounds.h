#pragma once

#include "ParticleEffect.h"
#include "r__dsgraph_types.h"

namespace xray::render::RENDER_NAMESPACE::PS
{
// Границы на экране в координатах отсечения (-1..1); пусто, пока x0 > x1.
struct screen_bounds
{
    static constexpr float zNear = 0.05f; // ближе отсечения: спрайт целиком перед ним не рисуется
    float x0 = 2.f, y0 = 2.f, x1 = -2.f, y1 = -2.f;

    void whole() { x0 = y0 = -1.f, x1 = y1 = 1.f; }
    void point(const Fvector& v, float z)
    {
        const Fmatrix& P = Device.mProject;
        const float x = v.x * P._11 / z + P._31, y = v.y * P._22 / z + P._32;
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    void sphere(const Fvector& center, float r)
    {
        Fvector v;
        Device.mView.transform_tiny(v, center);
        if (v.z + r <= zNear)
            return; // целиком за камерой
        if (v.z - r <= zNear)
            return whole(); // камера внутри
        for (const float z : { v.z - r, v.z + r })
        {
            point({ v.x - r, v.y - r, z }, z);
            point({ v.x + r, v.y + r, z }, z);
        }
    }
    void quad(const Fvector& center, const Fvector& top, const Fvector& right)
    {
        Fvector corner[4];
        u32 behind = 0;
        for (u32 i = 0; i < 4; ++i)
        {
            Fvector w = center;
            w.mad(top, i & 1 ? 1.f : -1.f).mad(right, i & 2 ? 1.f : -1.f);
            Device.mView.transform_tiny(corner[i], w);
            behind += corner[i].z <= zNear ? 1 : 0;
        }
        if (behind == 4)
            return;
        if (behind)
            return whole();
        for (const Fvector& v : corner)
            point(v, v.z);
    }
    float area() const // доля экрана
    {
        const float w = std::min(x1, 1.f) - std::max(x0, -1.f), h = std::min(y1, 1.f) - std::max(y0, -1.f);
        return w > 0.f && h > 0.f ? w * h * .25f : 0.f;
    }
};
} // namespace xray::render::RENDER_NAMESPACE::PS
