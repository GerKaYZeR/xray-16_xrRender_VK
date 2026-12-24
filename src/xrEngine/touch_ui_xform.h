#pragma once

#if defined(XR_PLATFORM_ANDROID)
// Масштаб и прозрачность части интерфейса: миникарты и худа справа внизу
// (размер и прозрачность им задают в редакторе сенсорного управления).
//
// Пока включено, всё, что рисует интерфейс, сжимается к опоре (пиксели
// экрана) и множится по альфе: вершины (dxUIRender::PushPoint), строки
// шрифтов (CGameFont::MasterOut) и ножницы (UICore::PushScissor). Так окна
// игры масштабируются целиком, не зная об этом, вместе с текстом и
// обрезкой карты.
struct TouchUiXform
{
    bool on{};
    float ax{}, ay{}; // опора, пиксели экрана
    float k{ 1.f };
    float ty{};       // сдвиг по вертикали после сжатия, пиксели
    float alpha{ 1.f };
    // Сужение точками зоны из редактора (22.10, решение пользователя: точки сужают и рисунок, и зону касания) --
    // после всего остального, к опоре зоны: у миникарты левый верхний угол, у худа правый край и нижняя (верхняя,
    // если худ вверху) грань. Зона касания (TouchMapRect, TouchHudRect) сужается к тем же опорам.
    float px{}, py{}, sx{ 1.f }, sy{ 1.f };

    void apply(float& x, float& y) const
    {
        x = ax + (x - ax) * k;
        y = ay + (y - ay) * k + ty;
        x = px + (x - px) * sx;
        y = py + (y - py) * sy;
    }
    u32 apply(u32 c) const
    {
        return color_rgba(color_get_R(c), color_get_G(c), color_get_B(c), u32(float(color_get_A(c)) * alpha));
    }
};
extern ENGINE_API TouchUiXform g_touch_ui_xform;

// Худ справа (здоровье, выносливость, патроны, значки зон): внизу, как в ЧН,
// или вверху -- переключатель «Перетащить интерфейс вверх» (touch_hud_up).
// s -- плавный переход 0..1 (TouchHudUpT). Возвращает опору сжатия и сдвиг,
// чтобы верх худа лёг на верх экрана; k -- размер худа из редактора.
extern ENGINE_API int g_touch_hud_up;
// Top of the HUD panel in UI units (of 768), taken from the markup by
// CUIHudStatesWnd: what TouchHudPlace lifts to the top of the screen.
extern ENGINE_API float g_touch_hud_top_ui;
extern ENGINE_API float TouchHudUpT();
extern ENGINE_API void TouchHudPlace(float s, float& ax, float& ay, float& ty);

// Внутри блока TouchUiXformScope: сузить рисунок миникарты / худа точками зоны.
extern ENGINE_API void TouchUiSqueezeMap();
extern ENGINE_API void TouchUiSqueezeHud();

// На время блока: включить, по выходе -- выключить.
struct TouchUiXformScope
{
    TouchUiXformScope(float ax, float ay, float k, float alpha, float ty = 0.f)
    {
        g_touch_ui_xform.ty = ty;
        g_touch_ui_xform.ax = ax;
        g_touch_ui_xform.ay = ay;
        g_touch_ui_xform.k = k;
        g_touch_ui_xform.alpha = alpha;
        g_touch_ui_xform.on = true;
    }
    ~TouchUiXformScope()
    {
        g_touch_ui_xform.on = false;
        g_touch_ui_xform.sx = g_touch_ui_xform.sy = 1.f;
    }
    TouchUiXformScope(const TouchUiXformScope&) = delete;
    TouchUiXformScope& operator=(const TouchUiXformScope&) = delete;
};
#endif

#if defined(XR_PLATFORM_ANDROID)
// Счётчик FPS: место из редактора раскладки (доли экрана, < 0 -- справа сверху) и его рамка в пикселях.
extern ENGINE_API float g_touch_fps_x, g_touch_fps_y;
// Размер счётчика (щипок в редакторе): высота букв -- 0.025 высоты экрана * размер; ширина надписи «000 FPS» в
// высотах букв -- её меряет Stats.cpp шрифтом счётчика, рамка ложится ровно по надписи.
extern ENGINE_API float g_touch_fps_scale, g_touch_fps_aspect;
constexpr float TOUCH_FPS_SCALE_MIN = 0.5f, TOUCH_FPS_SCALE_MAX = 4.f;
extern ENGINE_API Frect TouchFpsRect();
#endif
