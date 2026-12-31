#pragma once

#include "SH_RT.h"

namespace xray::render::RENDER_NAMESPACE::PS
{
// Слои пыли и тумана, собранные в малом размере (PLAN 18.1): плитка m -- первые m спрайтов от камеры.
class particle_bake
{
    static constexpr u32 PLANES = 4, STEP = 8, EDGE = 1; // плитки лежат в ряд
    struct bake_plane
    {
        float z;   // глубина в виде камеры
        u32 count; // сколько ближайших спрайтов в плитке
        float weight; // вклад слоёв группы: непрозрачность x площадь
    };

    ref_rt rt;
    ref_geom geom;
    ref_shader s_put;
    ref_shader s_put_sky; // динамика: слои над небом, одна выборка
    bool folded{}; // в этом кадре слои мира кладёт combine_1, плитки уложены для него
    xr_vector<std::pair<shared_str, ref_shader>> s_add, s_alpha; // по текстурам
    bake_plane planes[PLANES]{};
    u32 count{};
    u32 tiles{};
    u32 usual{}; // плоскостей обычно: в статике 3 (каждая -- проход по экрану), в динамике 4 (каждая -- одна выборка)
    u32 tileW{}, tileH{};
    float viewW{}, viewH{};
    void set_depths();
    Fvector4 rect{}; // участок экрана в координатах отсечения: x0 y0 x1 y1

public:
    void create(u32 width, u32 height, u32 usualPlanes); // наибольший размер мира
    void prepare(u32 width, u32 height, bool fold = false); // до мира: своя малая цель
    void draw_planes(); // статика: плоскость на слой, глубина -- видеочипом
    bool fold_ready() const { return count && folded; } // динамика: слои возьмёт combine_1
    void fold(); // его константы
    void fold_constants(); // они же -- лампам, которые прибавляются к кадру после combine_1
    void draw_depth();  // динамика: один прямоугольник, глубина -- из карты положений
};
} // namespace xray::render::RENDER_NAMESPACE::PS
