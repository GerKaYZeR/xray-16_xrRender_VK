#pragma once

// Свет фонаря и ламп на траве (R1_GrassLight.cpp).

namespace xray::render::RENDER_NAMESPACE
{
constexpr u32 R1_GRASS_LAMPS = 4; // столько же -- в common.h

struct r1_grass_light
{
    // На лампу три вектора: xyz -- место, w -- 1/дальность^2 (0 -- конец списка); xyz -- цвет, w -- 1/tg^2 половины угла
    // прожектора (0 -- светит во все стороны); xyz -- направление прожектора.
    Fvector4 lamps[R1_GRASS_LAMPS * 3]{};

    void collect(const xr_vector<light*>& spots, const xr_vector<light*>& points);
};

class cl_r1_grass_lamps final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
} // namespace xray::render::RENDER_NAMESPACE
