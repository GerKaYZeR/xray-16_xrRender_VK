#pragma once

namespace xray::render::RENDER_NAMESPACE
{

// Base targets
#define r1_RT_base "$user$base_"
#define r1_RT_base_depth "$user$base_depth"

#define r1_RT_generic "$user$rendertarget"

#define rt_RT_color_map "$user$rendertarget_color_map"
#define r1_RT_upscale "$user$upscale"
#define rt_RT_distort "$user$distort"

#define r1_RT_depth "$user$depth" // surface

// Used in LightShadows
#define r1_RT_shadow "$user$shadow"
#define r1_RT_temp "$user$temp"
#define rt_RT_temp_zb "$user$temp_zb" // surface

// R1P: карта глубины солнца
#define r1p_RT_smap_depth "$user$smap_depth"
// R1P: атлас глубины фонаря и ламп
#define r1p_RT_lsmap "$user$r1p_lsmap"
#define r1p_RT_smap_static "$user$r1p_smap_static" // неподвижное из карт солнца, раскладка та же
#define r1p_RT_lsmap_static "$user$r1p_lsmap_static" // неподвижное вокруг ламп, раскладка как у $user$r1p_lsmap
#define r1p_RT_refl "$user$r1p_refl" // карта мира для отражений: 3x2 грани
#define r1p_RT_face "$user$r1p_face"
#define r1p_RT_face_zb "$user$r1p_face_zb"
#define r1p_RT_ssr "$user$r1p_ssr" // прошлый кадр вполовину (снизу) и затенение углов (сверху), в альфе -- глубина
#define r1p_T_shore "$user$r1p_shore" // карта дна у берега (R1P_Shore.cpp)
#define r1p_RT_shafts "$user$r1p_shafts" // лучи солнца вполовину
#define R1P_REFL_FACE 512
#define R1P_WATER_CELL 4.f // клетка сетки уровня воды, м
#define R1P_MIRROR_W 1024 // зеркало луж и воды: наибольший размер
#define R1P_MIRROR_H 576
#define R1P_REFL_DYNAMIC 8 // подвижных предметов в отражениях с экрана; столько же в common.h
constexpr u32 R1P_GROUND_POINTS = 16; // точек вокруг игрока, по которым ищется высота земли для зеркала

#define r1_RT_async_ss "$user$async_ss" // surface

#define r2_T_sky0 "$user$sky0"
#define r2_T_sky1 "$user$sky1"

#define r2_T_envs0 "$user$env_s0"
#define r2_T_envs1 "$user$env_s1"

#define r2_RT_luminance_cur "$user$tonemap" // --- result

static constexpr auto c_ldynamic_props = "L_dynamic_props";
static constexpr auto c_r1p_obj_light = "r1p_obj_light";
static constexpr auto c_r1p_obj_dir = "r1p_obj_dir";
static constexpr auto c_sbase = "s_base";
static constexpr auto c_ssky0 = "s_sky0";
static constexpr auto c_ssky1 = "s_sky1";
static constexpr auto c_sclouds0 = "s_clouds0";
static constexpr auto c_sclouds1 = "s_clouds1";
} // namespace xray::render::RENDER_NAMESPACE
