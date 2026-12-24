// HUDCrosshair.cpp:  крестик прицела, отображающий текущую дисперсию
//
//////////////////////////////////////////////////////////////////////

#include "StdAfx.h"

#include "HUDCrosshair.h"
#if defined(XR_PLATFORM_ANDROID)
#include <sys/system_properties.h>
#endif
#include "xrUICore/ui_base.h"

CHUDCrosshair::CHUDCrosshair()
{
    hShader->create("hud" DELIMITER "crosshair");
    radius = 0;
}

CHUDCrosshair::~CHUDCrosshair() {}
void CHUDCrosshair::Load()
{
    //все размеры в процентах от длины экрана
    //длина крестика
    cross_length_perc = pSettings->r_float(HUD_CURSOR_SECTION, "cross_length");
    min_radius_perc = pSettings->r_float(HUD_CURSOR_SECTION, "min_radius");
    max_radius_perc = pSettings->r_float(HUD_CURSOR_SECTION, "max_radius");
    cross_color = pSettings->r_fcolor(HUD_CURSOR_SECTION, "cross_color").get();
}

//выставляет radius от min_radius до max_radius
void CHUDCrosshair::SetDispersion(float disp)
{
    Fvector4 r;
    Fvector R = {VIEWPORT_NEAR * _sin(disp), 0.f, VIEWPORT_NEAR};
    Device.mProject.transform(r, R);

    Fvector2 scr_size{ float(Device.dwWidth), float(Device.dwHeight) };
    float radius_pixels = _abs(r.x) * scr_size.x / 2.0f;
    target_radius = radius_pixels;
}

#ifdef DEBUG
void CHUDCrosshair::SetFirstBulletDispertion(float fbdisp)
{
    Fvector4 r;
    Fvector R = {VIEWPORT_NEAR * _sin(fbdisp), 0.f, VIEWPORT_NEAR};
    Device.mProject.transform(r, R);

    Fvector2 scr_size{ float(Device.dwWidth), float(Device.dwHeight) };
    fb_radius = _abs(r.x) * scr_size.x / 2.0f;
}

BOOL g_bDrawFirstBulletCrosshair = FALSE;

void CHUDCrosshair::OnRenderFirstBulletDispertion()
{
    VERIFY(g_bRendering);

    Fvector2 scr_size{ float(Device.dwWidth), float(Device.dwHeight) };
    Fvector2 center{ scr_size.x / 2.0f, scr_size.y / 2.0f };

    GEnv.UIRender->StartPrimitive(10, IUIRender::ptLineList, UI().m_currentPointType);

    u32 fb_cross_color = color_rgba(255, 0, 0, 255); // red

    float cross_length = /*cross_length_perc*/ 0.008f * scr_size.x;
    float min_radius = min_radius_perc * scr_size.x;
    float max_radius = max_radius_perc * scr_size.x;

    clamp(target_radius, min_radius, max_radius);

    float x_min = min_radius + fb_radius;
    float x_max = x_min + cross_length;

    float y_min = x_min;
    float y_max = x_max;

    // 0
    GEnv.UIRender->PushPoint(center.x, center.y + y_min, 0, fb_cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x, center.y + y_max, 0, fb_cross_color, 0, 0);
    // 1
    GEnv.UIRender->PushPoint(center.x, center.y - y_min, 0, fb_cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x, center.y - y_max, 0, fb_cross_color, 0, 0);
    // 2
    GEnv.UIRender->PushPoint(center.x + x_min, center.y, 0, fb_cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x + x_max, center.y, 0, fb_cross_color, 0, 0);
    // 3
    GEnv.UIRender->PushPoint(center.x - x_min, center.y, 0, fb_cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x - x_max, center.y, 0, fb_cross_color, 0, 0);

    // point
    GEnv.UIRender->PushPoint(center.x - 0.5f, center.y, 0, fb_cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x + 0.5f, center.y, 0, fb_cross_color, 0, 0);

    // render
    GEnv.UIRender->SetShader(*hShader);
    GEnv.UIRender->FlushPrimitive();
}
#endif

extern ENGINE_API bool g_bRendering;
extern ENGINE_API bool g_render_gpu_lines_broken; // Mali-G720: линии в 1 пиксель не рисуются (Environment.cpp)
void CHUDCrosshair::OnRender()
{
    VERIFY(g_bRendering);

    Fvector2 scr_size{ float(Device.dwWidth), float(Device.dwHeight) };
    Fvector2 center{ scr_size.x / 2.0f, scr_size.y / 2.0f };

#if defined(XR_PLATFORM_ANDROID)
    // Проверка на чипах, где линии рисуются: setprop debug.xray.crosshair_quads 1 -- крестик прямоугольниками,
    // 2 -- прямоугольниками в один обход (как в 1z35, для сверки).
    static const int quads_prop = []
    {
        char v[PROP_VALUE_MAX]{};
        return __system_property_get("debug.xray.crosshair_quads", v) > 0 ? atoi(v) : 0;
    }();
    if (g_render_gpu_lines_broken || quads_prop > 0)
    {
        // Линии в 1 пиксель на части драйверов Mali (Mali-G720, r49p1 beta; бета-тест 28.10, ЧН, Poco X8 Pro) не
        // рисуются: вызов есть, прицела на экране нет. Крестик рисуется узкими прямоугольниками; расстояние от
        // центра, посчитанное не числом (NaN/бесконечность от разброса оружия), заменяется минимальным.
        const float cross_len = cross_length_perc * scr_size.x;
        const float min_r = min_radius_perc * scr_size.x;
        const float max_r = max_radius_perc * scr_size.x;
        if (!(target_radius == target_radius) || target_radius > 1e6f || target_radius < -1e6f)
            target_radius = min_r;
        clamp(target_radius, min_r, max_r);
        if (!(radius == radius) || radius > 1e6f || radius < -1e6f)
            radius = target_radius;

        // Толщина -- ровно один пиксель, как у линии на остальных видеочипах (раньше половина толщины была не меньше
        // пикселя, т.е. штрихи выходили вдвое толще обычных; жалоба 4.11). Прямоугольники ложатся на сетку пикселей,
        // иначе узкий прямоугольник между центрами пикселей не рисуется вовсе.
        const float cx = floorf(center.x);
        const float cy = floorf(center.y);
        const float inner = floorf(min_r + radius + 0.5f);
        const float outer = inner + floorf(cross_len + 0.5f);

        // Каждый прямоугольник -- в обоих обходах: шейдер прицела (hud_crosshair.vs) не переворачивает ось Y, как
        // шейдер интерфейса, и обход треугольников у него обратный. В R2 к рисованию интерфейса остаётся включённым
        // отсечение граней (CULL_CCW из r2_R_render) -- крестик в один обход отсекался целиком (1z35: в R1 прицел
        // вернулся, в R2 нет; бета-тест 29.10, ЧН, Poco X8 Pro).
        GEnv.UIRender->StartPrimitive(60, IUIRender::ptTriList, UI().m_currentPointType);
        const auto quad = [&](float x0, float y0, float x1, float y1)
        {
            GEnv.UIRender->PushPoint(x0, y1, 0, cross_color, 0, 1);
            GEnv.UIRender->PushPoint(x0, y0, 0, cross_color, 0, 0);
            GEnv.UIRender->PushPoint(x1, y1, 0, cross_color, 1, 1);
            GEnv.UIRender->PushPoint(x1, y1, 0, cross_color, 1, 1);
            GEnv.UIRender->PushPoint(x0, y0, 0, cross_color, 0, 0);
            GEnv.UIRender->PushPoint(x1, y0, 0, cross_color, 1, 0);
            if (quads_prop == 2)
                return;
            GEnv.UIRender->PushPoint(x0, y0, 0, cross_color, 0, 0);
            GEnv.UIRender->PushPoint(x0, y1, 0, cross_color, 0, 1);
            GEnv.UIRender->PushPoint(x1, y1, 0, cross_color, 1, 1);
            GEnv.UIRender->PushPoint(x1, y0, 0, cross_color, 1, 0);
            GEnv.UIRender->PushPoint(x0, y0, 0, cross_color, 0, 0);
            GEnv.UIRender->PushPoint(x1, y1, 0, cross_color, 1, 1);
        };
        quad(cx, cy + 1 + inner, cx + 1, cy + 1 + outer); // вниз
        quad(cx, cy - outer, cx + 1, cy - inner); // вверх
        quad(cx + 1 + inner, cy, cx + 1 + outer, cy + 1); // вправо
        quad(cx - outer, cy, cx - inner, cy + 1); // влево
        quad(cx, cy, cx + 1, cy + 1); // точка
        GEnv.UIRender->SetShader(*hShader);
        GEnv.UIRender->FlushPrimitive();

        if (!fsimilar(target_radius, radius))
            radius = target_radius;
        return;
    }
#endif

    GEnv.UIRender->StartPrimitive(10, IUIRender::ptLineList, UI().m_currentPointType);

    float cross_length = cross_length_perc * scr_size.x;
    float min_radius = min_radius_perc * scr_size.x;
    float max_radius = max_radius_perc * scr_size.x;

    clamp(target_radius, min_radius, max_radius);

    float x_min = min_radius + radius;
    float x_max = x_min + cross_length;

    float y_min = x_min;
    float y_max = x_max;

    // 0
    GEnv.UIRender->PushPoint(center.x, center.y + y_min, 0, cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x, center.y + y_max, 0, cross_color, 0, 0);
    // 1
    GEnv.UIRender->PushPoint(center.x, center.y - y_min, 0, cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x, center.y - y_max, 0, cross_color, 0, 0);
    // 2
    GEnv.UIRender->PushPoint(center.x + x_min, center.y, 0, cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x + x_max, center.y, 0, cross_color, 0, 0);
    // 3
    GEnv.UIRender->PushPoint(center.x - x_min, center.y, 0, cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x - x_max, center.y, 0, cross_color, 0, 0);

    // point
    GEnv.UIRender->PushPoint(center.x - 0.5f, center.y, 0, cross_color, 0, 0);
    GEnv.UIRender->PushPoint(center.x + 0.5f, center.y, 0, cross_color, 0, 0);

    // render
    GEnv.UIRender->SetShader(*hShader);
    GEnv.UIRender->FlushPrimitive();

    if (!fsimilar(target_radius, radius))
    {
        // here was crosshair innertion emulation
        radius = target_radius;
    };
#ifdef DEBUG
    if (g_bDrawFirstBulletCrosshair)
        OnRenderFirstBulletDispertion();
#endif
}
