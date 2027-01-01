#pragma once

extern ENGINE_API int ps_r__Supersample;
// С каким значением r__supersample созданы цели рендера (-1 -- рендер его не запоминает). Если игрок сменил значение
// на ходу (пресет «Максимальная» в настройках, без перезапуска видео), цели остаются прежнего размера, и меню
// рисовалось крошечным: на несовпадение отвечает сброс устройства (D3DXRenderBase::GetDeviceState).
extern ENGINE_API int ps_r__Supersample_applied;

namespace xray::render::RENDER_NAMESPACE
{
// Common
extern ECORE_API u32 ps_r_sun_shafts; //=	0;
extern ECORE_API const xr_token qsun_shafts_token[];

extern ECORE_API u32 ps_r2_smapsize;
extern ECORE_API const xr_token qsmapsize_token[];

extern ECORE_API u32 ps_r_ssao; //	=	0;
extern ECORE_API const xr_token qssao_token[];

extern ECORE_API u32 ps_r_ssao_mode;
extern ECORE_API const xr_token qssao_mode_token[];

enum
{
    ssao_mode_off,
    ssao_mode_default,
    ssao_mode_hdao,
    ssao_mode_hbao,
};

extern ECORE_API u32 ps_r_sun_quality; //	=	0;
extern ECORE_API u32 ps_r_water_reflection; //	=	0;
extern ECORE_API const xr_token qsun_quality_token[];
extern ECORE_API const xr_token qwater_reflection_quality_token[];

extern ECORE_API u32 ps_r3_msaa; //	=	0;
extern ECORE_API const xr_token qmsaa_token[];

extern ECORE_API u32 ps_r3_msaa_atest; //=	0;
extern ECORE_API const xr_token qmsaa__atest_token[];

extern ECORE_API u32 ps_r3_minmax_sm; //	=	0;
extern ECORE_API const xr_token qminmax_sm_token[];

extern ECORE_API int ps_r__LightSleepFrames;

extern ECORE_API float ps_r__Detail_l_ambient;
extern ECORE_API float ps_r__Detail_l_aniso;
extern ECORE_API float ps_r__Detail_density;
extern ECORE_API float ps_r__Detail_height;

extern ECORE_API float ps_r__Tree_SBC; // scale bias correct

extern ECORE_API float ps_r__WallmarkTTL;
extern ECORE_API float ps_r__WallmarkSHIFT;
extern ECORE_API float ps_r__WallmarkSHIFT_V;

extern ECORE_API float ps_r__GLOD_ssa_start;
extern ECORE_API float ps_r__GLOD_ssa_end;
extern ECORE_API float ps_r__LOD;
//.extern ECORE_API	float		ps_r__LOD_Power		;
extern ECORE_API float ps_r__ssaDISCARD;
extern ECORE_API float ps_r__ssaDONTSORT;
extern ECORE_API float ps_r__ssaHZBvsTEX;
extern ECORE_API int ps_r__tf_Anisotropic;
extern ECORE_API float ps_r__tf_Mipbias;

extern ECORE_API int ps_r__clear_models_on_unload;

enum
{
    RFLAG_ACTOR_SHADOW = 1 << 0,
};

extern ECORE_API Flags32 ps_r__common_flags;

// R1
extern ECORE_API float ps_r1_ssaLOD_A;
extern ECORE_API float ps_r1_ssaLOD_B;
extern ECORE_API float ps_r1_lmodel_lerp;
extern ECORE_API int ps_r1_shadows;
extern ECORE_API int ps_r1_distort_rg;
extern ECORE_API int ps_r1_sky_last;
extern ECORE_API int ps_r2_lamp_fast;
extern ECORE_API int ps_r2_lamp_frame;
extern ECORE_API int ps_r2_lamp_cull;
extern ECORE_API int ps_r2_bloom_half;
extern ECORE_API int ps_r2_distort_local;
extern ECORE_API int ps_r__part_planes;
extern ECORE_API int ps_r__solid_first;
extern ECORE_API int ps_r1_ros_debug;
extern ECORE_API int ps_r1_proj_debug;
extern ECORE_API int ps_r__part_bake;
extern ECORE_API int ps_r__part_fold;
extern ECORE_API int ps_r1_heat_local;
extern ECORE_API int ps_r1_distort;
extern ECORE_API float ps_r1_dlights_clip;
#if defined(XR_PLATFORM_ANDROID)
extern ECORE_API int ps_r1_dlight_scissor;
#endif
extern ECORE_API float ps_r1_pps_u;
extern ECORE_API float ps_r1_pps_v;
extern ECORE_API int ps_r1_force_geomx;

// R1-specific
extern ECORE_API int ps_r1_GlowsPerFrame; // r1-only
extern ECORE_API Flags32 ps_r1_flags; // r1-only

extern ECORE_API float ps_r1_fog_luminance; // 1.f r1-only
extern ECORE_API int ps_r1_SoftwareSkinning; // r1-only

enum
{
    R1FLAG_DLIGHTS = (1 << 0),
    R1FLAG_FFP = (1 << 1), // don't use shaders, only fixed-function pipeline or software processing
    R1FLAG_FFP_LIGHTMAPS = (1 << 2),
};

// Ветки фиксированного конвейера r1 (постоянное освещение, карты освещения
// через FFP). В модуле R1 на Vulkan их нет -- там всегда шейдеры.
#if defined(USE_VK) && RENDER == R_R1
#define R1_FFP_CONSTANT_LIGHTING() false
#define R1_FFP_LIGHTMAPS() false
#else
#define R1_FFP_CONSTANT_LIGHTING() (!ps_r1_flags.is_any(R1FLAG_FFP_LIGHTMAPS | R1FLAG_DLIGHTS))
#define R1_FFP_LIGHTMAPS() ps_r1_flags.test(R1FLAG_FFP_LIGHTMAPS)
#endif

// R2
extern ECORE_API bool ps_r2_sun_static;
extern ECORE_API bool ps_r2_advanced_pp; // advanced post process and effects

extern ECORE_API float ps_r2_ssaLOD_A;
extern ECORE_API float ps_r2_ssaLOD_B;

// R2-specific
extern ECORE_API Flags32 ps_r2_ls_flags; // r2-only
extern ECORE_API Flags32 ps_r2_ls_flags_ext;
extern ECORE_API float ps_r2_df_parallax_h; // r2-only
extern ECORE_API float ps_r2_df_parallax_range; // r2-only
extern ECORE_API float ps_r2_gmaterial; // r2-only
extern ECORE_API int ps_r2_phase_profile;
extern ECORE_API int ps_r2_sun_cascade_period;
extern ECORE_API int ps_r2_sun_cascade_window;
extern ECORE_API int ps_r2_sun_smart;
extern ECORE_API int ps_r2_sun_direct;
extern ECORE_API int ps_r2_lamp_onepass;
extern ECORE_API float ps_r__render_scale;
extern ECORE_API int ps_r__grass_shadow;
// Трава в карте теней солнца: на Android -- «Тень от травы» (r__grass_shadow), иначе флаг r2_sun_details.
#if defined(XR_PLATFORM_ANDROID)
#define R2_SUN_DETAILS_ON() (ps_r__grass_shadow != 0)
#else
#define R2_SUN_DETAILS_ON() (ps_r2_ls_flags.test(R2FLAG_SUN_DETAILS))
#endif
extern ECORE_API int ps_vk_sun_combine;
extern ECORE_API int ps_vk_sky_skip;
extern ECORE_API int ps_r1p_sun_shadow;
extern ECORE_API int ps_r1p_sun_path;
extern ECORE_API float ps_r1_soc_night;
extern ECORE_API float ps_r1p_sun_dist;
extern ECORE_API int ps_r1p_sun_period;
extern ECORE_API int ps_r1p_sun_far_period;
extern ECORE_API float ps_r1p_sun_near;
extern ECORE_API int ps_r1p_shadow_live;
extern ECORE_API int ps_r1p_world_lights;
extern ECORE_API int ps_r1_spot_merge;
extern ECORE_API int ps_r1_spot_models;
extern ECORE_API int ps_r1_light_cull;
extern ECORE_API int ps_r1p_torch_shadow;
extern ECORE_API u32 ps_r1p_lamp_shadows;
extern ECORE_API u32 ps_r1p_lamps;
extern ECORE_API int ps_r1p_lamps_merge;
extern ECORE_API int ps_r1p_lamp_walls;
extern ECORE_API int ps_r1_grass_lamps;
extern ECORE_API int ps_r1p_lamp_cut;
extern ECORE_API u32 ps_r1p_parallax;
extern ECORE_API int ps_r1p_shadow_16;
extern ECORE_API u32 ps_r_upscale; // растяжка кадра меньше экрана: 0 -- обычная, 1 -- SGSR 1, 2 -- FSR 1
extern ECORE_API int ps_r_upscale_sharp; // резкость растяжки, 0-100
// Для шейдеров (upscale_sharp): RCAS -- множитель 0-1, SGSR 1 -- сила края от 1. На 87 -- значения авторов: 2^-0.2 и 2.
inline float upscale_sharpness(bool rcas)
{
    return float(ps_r_upscale_sharp) / (rcas ? 100.f : 87.f) + (rcas ? 0.f : 1.f);
}
extern ECORE_API int ps_r1p_wet;
extern ECORE_API float ps_r1p_wet_dist;
extern ECORE_API int ps_r1p_refl_world;
extern ECORE_API float ps_r1p_refl_dist;
extern ECORE_API float ps_r1p_obj_light;
extern ECORE_API float ps_r1p_shafts_power;
extern ECORE_API float ps_r1p_ao;
extern ECORE_API float ps_r1p_refl_power;
extern ECORE_API float ps_r1p_water_shore;
extern ECORE_API int ps_r1p_shore_map;
extern ECORE_API int ps_r_ssr_mode;
extern ECORE_API const xr_token qr_ssr_mode_token[];
extern ECORE_API int ps_r1_vbsplit;
extern ECORE_API int ps_r1_meshopt;
extern ECORE_API int ps_r1_fp16;
extern ECORE_API int ps_r2_fp16;
extern ECORE_API int ps_r2_extra_passes;
extern ECORE_API int ps_r2_extra_progs;
extern ECORE_API int ps_r2_extra_uniforms;
extern ECORE_API float ps_r2_tonemap_middlegray; // r2-only
extern ECORE_API float ps_r2_tonemap_adaptation; // r2-only
extern ECORE_API float ps_r2_tonemap_low_lum; // r2-only
extern ECORE_API float ps_r2_tonemap_amount; // r2-only
extern ECORE_API float ps_r2_ls_bloom_kernel_scale; // r2-only	// gauss
extern ECORE_API float ps_r2_ls_bloom_kernel_g; // r2-only	// gauss
extern ECORE_API float ps_r2_ls_bloom_kernel_b; // r2-only	// bilinear
extern ECORE_API float ps_r2_ls_bloom_threshold; // r2-only
extern ECORE_API float ps_r2_ls_bloom_speed; // r2-only
extern ECORE_API float ps_r2_ls_dsm_kernel; // r2-only
extern ECORE_API float ps_r2_ls_psm_kernel; // r2-only
extern ECORE_API float ps_r2_ls_ssm_kernel; // r2-only
extern ECORE_API Fvector ps_r2_aa_barier; // r2-only
extern ECORE_API Fvector ps_r2_aa_weight; // r2-only
extern ECORE_API float ps_r2_aa_kernel; // r2-only
extern ECORE_API float ps_r2_mblur; // .5f
extern ECORE_API int ps_r2_GI_depth; // 1..5
extern ECORE_API int ps_r2_GI_photons; // 8..256
extern ECORE_API float ps_r2_GI_clip; // EPS
extern ECORE_API float ps_r2_GI_refl; // .9f
extern ECORE_API float ps_r2_ls_depth_scale; // 1.0f
extern ECORE_API float ps_r2_ls_depth_bias; // -0.0001f
extern ECORE_API float ps_r2_ls_squality; // 1.0f
extern ECORE_API float ps_r2_sun_near; // 10.0f
extern ECORE_API float ps_r2_sun_near_border; // 1.0f
extern ECORE_API float ps_r2_sun_far;
extern ECORE_API float ps_r2_sun_tsm_projection; // 0.2f
extern ECORE_API float ps_r2_sun_tsm_bias; // 0.0001f
extern ECORE_API float ps_r2_sun_depth_far_scale; // 1.00001f
extern ECORE_API float ps_r2_sun_depth_far_bias; // -0.0001f
extern ECORE_API float ps_r2_sun_depth_near_scale; // 1.00001f
extern ECORE_API float ps_r2_sun_depth_near_bias; // -0.0001f
extern ECORE_API float ps_r2_sun_lumscale; // 0.5f
extern ECORE_API float ps_r2_sun_lumscale_hemi; // 1.0f
extern ECORE_API float ps_r2_sun_lumscale_amb; // 1.0f
extern ECORE_API float ps_r2_zfill; // .1f

extern ECORE_API float ps_r2_dhemi_sky_scale; // 1.5f
extern ECORE_API float ps_r2_dhemi_light_scale; // 1.f
extern ECORE_API float ps_r2_dhemi_light_flow; // .1f
extern ECORE_API int ps_r2_dhemi_count; // 5
extern ECORE_API float ps_r2_slight_fade; // 1.f
extern ECORE_API int ps_r2_wait_sleep;
extern ECORE_API int ps_r2_wait_timeout;
#if defined(XR_PLATFORM_ANDROID)
extern ECORE_API int ps_r2_wait_gpu;
#endif

//	x - min (0), y - focus (1.4), z - max (100)
extern ECORE_API Fvector3 ps_r2_dof;
extern ECORE_API float ps_r2_dof_sky; //	distance to sky
extern ECORE_API float ps_r2_dof_kernel_size; //	7.0f

extern ECORE_API float ps_r3_dyn_wet_surf_near; // 10.0f
extern ECORE_API float ps_r3_dyn_wet_surf_far; // 30.0f
extern ECORE_API int ps_r3_dyn_wet_surf_sm_res; // 256

enum
{
    R2FLAG_SUN = (1 << 0),
    R2FLAG_SUN_FOCUS = (1 << 1),
    R2FLAG_SUN_TSM = (1 << 2),
    R2FLAG_SUN_DETAILS = (1 << 3),
    R2FLAG_TONEMAP = (1 << 4),
    R2FLAG_AA = (1 << 5),
    R2FLAG_GI = (1 << 6),
    R2FLAG_FASTBLOOM = (1 << 7),
    R2FLAG_GLOBALMATERIAL = (1 << 8),
    R2FLAG_ZFILL = (1 << 9),
    R2FLAG_R1LIGHTS = (1 << 10),
    R2FLAG_SUN_IGNORE_PORTALS = (1 << 11),

    //	R2FLAG_SUN_STATIC			= (1<<12),

    R2FLAG_EXP_SPLIT_SCENE = (1 << 13),
    R2FLAG_EXP_DONT_TEST_UNSHADOWED = (1 << 14),
    R2FLAG_EXP_DONT_TEST_SHADOWED = (1 << 15),

    R2FLAG_USE_NVDBT = (1 << 16),
    R2FLAG_USE_NVSTENCIL = (1 << 17),

    R2FLAG_EXP_MT_CALC = (1 << 18),

    R2FLAG_SOFT_WATER = (1 << 19), //	Igor: need restart
    R2FLAG_SOFT_PARTICLES = (1 << 20), //	Igor: need restart
    R2FLAG_VOLUMETRIC_LIGHTS = (1 << 21),
    R2FLAG_STEEP_PARALLAX = (1 << 22),
    R2FLAG_DOF = (1 << 23),

    R1FLAG_DETAIL_TEXTURES = (1 << 24),

    R2FLAG_DETAIL_BUMP = (1 << 25),

    R3FLAG_DYN_WET_SURF = (1 << 26),
    R3FLAG_VOLUMETRIC_SMOKE = (1 << 27),

    // R3FLAG_MSAA					= (1<<28),
    R3FLAG_MSAA_HYBRID = (1 << 28),
    R3FLAG_MSAA_OPT = (1 << 29),
    R3FLAG_GBUFFER_OPT = (1 << 30),
    R3FLAG_USE_DX10_1 = (1 << 31),
    // R3FLAG_MSAA_ALPHATEST		= (1<<31),
};

enum
{
    R2FLAGEXT_SSAO_BLUR = (1 << 0),
    R2FLAGEXT_SSAO_OPT_DATA = (1 << 1),
    R2FLAGEXT_SSAO_HALF_DATA = (1 << 2),
    R2FLAGEXT_SSAO_HBAO = (1 << 3),
    R2FLAGEXT_SSAO_HDAO = (1 << 4),
    R2FLAGEXT_ENABLE_TESSELLATION = (1 << 5),
    R2FLAGEXT_WIREFRAME = (1 << 6),
    R_FLAGEXT_HOM_DEPTH_DRAW = (1 << 7),
    R2FLAGEXT_SUN_ZCULLING = (1 << 8),
    R2FLAGEXT_SUN_OLD = (1 << 9),
    R3FLAGEXT_SSR_HALF_DEPTH = (1 << 10),
    R3FLAGEXT_SSR_JITTER = (1 << 11),
};

extern void xrRender_initconsole();
extern BOOL xrRender_test_hw();
} // namespace xray::render::RENDER_NAMESPACE
