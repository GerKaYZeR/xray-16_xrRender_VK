#include "stdafx.h"
#pragma hdrstop

#include "xrRender_console.h"
#include "xrCore/xr_token.h"
#include "xrCore/Animation/SkeletonMotions.hpp"

#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#ifdef XR_GPU_DEBUG
#include "Layers/xrRenderVK/vkGpuDebug.h"
#endif

#if RENDER != R_R1
#include "r__pixel_calculator.h"
#endif

#if defined(USE_DX11)
#include "Layers/xrRenderDX11/StateManager/dx11SamplerStateCache.h"
#endif

#if (RENDER == R_R3) || (RENDER == R_R4)
#   ifndef MASTER_GOLD
#   include "Layers/xrRenderDX11/3DFluid/dx113DFluidManager.h"
#   endif // MASTER_GOLD
#endif // (RENDER == R_R3) || (RENDER == R_R4)


namespace xray::render::RENDER_NAMESPACE
{
u32 ps_Preset = 2;
const xr_token qpreset_token[] =
{
    { "Minimum", 0 },
    { "Low", 1 },
    { "Default", 2 },
    { "High", 3 },
    { "Extreme", 4 },
    { nullptr, 0 }
};

// Размер карты теней солнца.
//
// Half the size was worth nothing while the frame was fill-bound: measured at
// 2560x1600 it changed 52.0 ms into 53.7, which is noise. Once the cascades
// stopped being redrawn every frame the bottleneck moved off fill, and the
// same change became worth a quarter of the frame -- 32.9 ms against 24.1,
// averaged over two runs each, back to back. The near cascade covers twenty
// metres, so 1024 still leaves fifty pixels to the metre where the player is
// actually looking.
#if defined(XR_PLATFORM_ANDROID)
u32 ps_r2_smapsize = 1024;
#else
u32 ps_r2_smapsize = 2048;
#endif
const xr_token qsmapsize_token[] =
{
#if !defined(MASTER_GOLD) || RENDER == R_R1
    { "256", 256 }, // Too bad for R2+
    { "512", 512 }, // But works
#endif
    { "1024", 1024 },
    { "1032", 1032 },
    { "1536", 1536 },
    { "2048", 2048 },
    { "2560", 2560 },
    { "3072", 3072 },
    { "3584", 3584 },
    { "4096", 4096 }, // XXX: runtime check for maximum smap-size on OpenGL
    { "5120", 5120 },
    { "6144", 6144 },
    { "7168", 7168 },
    { "8192", 8192 },
    { "9216", 9216 },
    { "10240", 10240 },
    { "11264", 11264 },
    { "12288", 12288 },
    { "13312", 13312 },
    { "14336", 14336 },
    { "15360", 15360 },
    { "16384", 16384 },
    { nullptr, 0 }
};

u32 ps_r_ssao_mode = ssao_mode_default;
const xr_token qssao_mode_token[] =
{
    { "disabled", ssao_mode_off },
    { "default",  ssao_mode_default },
    { "hdao",     ssao_mode_hdao },
    { "hbao",     ssao_mode_hbao },
    { nullptr,    0 }
};

u32 ps_r_sun_shafts = 2;
const xr_token qsun_shafts_token[] = {{"st_opt_off", 0}, {"st_opt_low", 1}, {"st_opt_medium", 2}, {"st_opt_high", 3}, {nullptr, 0}};

u32 ps_r_ssao = 0; // 25.10: по умолчанию выключен (решение пользователя)
const xr_token qssao_token[] = {{"st_opt_off", 0}, {"st_opt_low", 1}, {"st_opt_medium", 2}, {"st_opt_high", 3},
    {"st_opt_ultra", 4},
{nullptr, 0}};

u32 ps_r_sun_quality = 1; // = 0;
const xr_token qsun_quality_token[] = {{"st_opt_low", 0}, {"st_opt_medium", 1}, {"st_opt_high", 2},
#if defined(USE_DX11) || defined(USE_VK) // TODO: OGL: fix ultra and extreme settings
    // Мобильный аналог r4 (Vulkan): те же уровни, что на ПК.
    {"st_opt_ultra", 3}, {"st_opt_extreme", 4},
#endif // USE_DX11 || USE_VK
    {nullptr, 0}};

#if defined(XR_PLATFORM_ANDROID)
// В бинокле вода на весь экран, и трассировка отражений на каждом пикселе
// роняла кадр вдвое (замер в PROGRESS.md). Отражения: низко.
u32 ps_r_water_reflection = 1;
#else
u32 ps_r_water_reflection = 3;
#endif
const xr_token qwater_reflection_quality_token[] =
{
    { "st_opt_off", 0 },
    { "st_opt_low", 1 },
    { "st_opt_medium", 2 },
    { "st_opt_high", 3 },
    { "st_opt_ultra", 4 },
    { nullptr, -1 }
};

u32 ps_r3_msaa = 0; // = 0;
const xr_token qmsaa_token[] = {{"st_opt_off", 0}, {"2x", 1}, {"4x", 2}, {"8x", 3},
    {nullptr, 0}};

u32 ps_r3_msaa_atest = 0; // = 0;
const xr_token qmsaa__atest_token[] = {
    {"st_opt_off", 0}, {"st_opt_atest_msaa_dx10_0", 1}, {"st_opt_atest_msaa_dx10_1", 2}, {nullptr, 0}};

u32 ps_r3_minmax_sm = 3; // = 0;
const xr_token qminmax_sm_token[] = {{"off", 0}, {"on", 1}, {"auto", 2}, {"autodetect", 3}, {nullptr, 0}};

// “Off”
// “DX10.0 style [Standard]”
// “DX10.1 style [Higher quality]”

// Common
extern int psSkeletonUpdate;
extern float r__dtex_range;

Flags32 ps_r__common_flags = { RFLAG_ACTOR_SHADOW }; // All renders

int ps_r__rain_batch = 1; // dxRainRender.cpp: рождение капель пачкой
int ps_r__detail_rows = 1; // DetailManager.cpp: строки констант травы готовит задача расчёта
int ps_r__detail_sort = 0; // DetailManager.cpp: трава от ближней к дальней
int ps_r__detail_shadow_cull = 1; // DetailManager.cpp: отсечение травы по пирамиде карты теней
//int ps_r__Supersample = 1;
int ps_r__LightSleepFrames = 10;

float ps_r__Detail_l_ambient = 0.9f;
float ps_r__Detail_l_aniso = 0.25f;
float ps_r__Detail_density = 0.3f;
float ps_r__Detail_height = 1.f;
float ps_r__Detail_rainbow_hemi = 0.75f;

float ps_r__Tree_SBC = 1.5f; // scale bias correct

float ps_r__WallmarkTTL = 50.f;
float ps_r__WallmarkSHIFT = 0.0001f;
float ps_r__WallmarkSHIFT_V = 0.0001f;

float ps_r__GLOD_ssa_start = 256.f;
float ps_r__GLOD_ssa_end = 64.f;
float ps_r__LOD = 0.75f;
//float ps_r__LOD_Power = 1.5f;
float ps_r__ssaDISCARD = 3.5f; // RO
float ps_r__ssaDONTSORT = 32.f; // RO
float ps_r__ssaHZBvsTEX = 96.f; // RO

int ps_r__tf_Anisotropic = 8;
float ps_r__tf_Mipbias = 0.0f;

int ps_r__clear_models_on_unload = 0; // Alundaio

// R1
float ps_r1_ssaLOD_A = 64.f;
float ps_r1_ssaLOD_B = 48.f;
Flags32 ps_r1_flags = {R1FLAG_DLIGHTS}; // r1-only
float ps_r1_lmodel_lerp = 0.1f;
float ps_r1_dlights_clip = 40.f;
#if defined(XR_PLATFORM_ANDROID)
int ps_r1_dlight_scissor = 1; // R1: ножницы по экранной проекции источника (2 -- ось Y наоборот, для проверки)
#endif
float ps_r1_pps_u = 0.f;
float ps_r1_pps_v = 0.f;
int ps_r1_force_geomx = 0;

// R1-specific
int ps_r1_GlowsPerFrame = 16; // r1-only
float ps_r1_fog_luminance = 1.1f; // r1-only
int ps_r1_SoftwareSkinning = 0; // r1-only

// R2
bool ps_r2_sun_static = false;
bool ps_r2_advanced_pp = true; // advanced post process and effects

float ps_r2_ssaLOD_A = 64.f;
float ps_r2_ssaLOD_B = 48.f;

// R2-specific
Flags32 ps_r2_ls_flags = {R2FLAG_SUN
    //| R2FLAG_SUN_IGNORE_PORTALS
    | R2FLAG_EXP_DONT_TEST_UNSHADOWED | R2FLAG_USE_NVSTENCIL | R2FLAG_EXP_SPLIT_SCENE | R2FLAG_EXP_MT_CALC |
    R3FLAG_DYN_WET_SURF | R3FLAG_VOLUMETRIC_SMOKE
    //| R3FLAG_MSAA
    //| R3FLAG_MSAA_OPT
    | R3FLAG_GBUFFER_OPT | R2FLAG_DETAIL_BUMP | R2FLAG_DOF | R2FLAG_SOFT_PARTICLES | R2FLAG_SOFT_WATER |
    R2FLAG_STEEP_PARALLAX | R2FLAG_SUN_FOCUS | R2FLAG_SUN_TSM | R2FLAG_TONEMAP | R2FLAG_VOLUMETRIC_LIGHTS}; // r2-only

Flags32 ps_r2_ls_flags_ext = {
#if defined(XR_PLATFORM_ANDROID)
    // Обсчёт затенения берёт данные из отдельной полуразмерной карты глубины,
    // а не читает весь G-буфер по двадцать четыре раза на пиксель. Разница на
    // мобильном чипе -- 291 мс против 111 мс на кадр: почти всё время кадра
    // уходило именно сюда. Апстрим держит этот путь выключенным (строка ниже
    // закомментирована), потому что на настольной видеокарте разница мала.
    R2FLAGEXT_SSAO_OPT_DATA |
#endif
    R2FLAGEXT_SSAO_HALF_DATA | R2FLAGEXT_ENABLE_TESSELLATION | R3FLAGEXT_SSR_HALF_DEPTH
#if !defined(XR_PLATFORM_ANDROID)
    // Шум отражений в приближении бинокля выглядит «рассыпчатым».
    | R3FLAGEXT_SSR_JITTER
#endif
    };

float ps_r2_df_parallax_h = 0.02f;
float ps_r2_df_parallax_range = 75.f;
int ps_r__part_planes = 1; // статика: обычная пыль двумя плоскостями вместо трёх
int ps_r2_bloom_half = 0; // засветка пересчитывается через кадр
int ps_r2_distort_local = 1; // карта искажений -- только участок экрана, где они есть
int ps_r2_lamp_cull = 1; // грани ламп вне кадра, лампы за туманом и погасшие -- без карты теней и света
int ps_r2_lum_skip = 1; // тонмаппинг выключен: яркость кадра не считается, множитель всегда 1
int ps_r2_phase_profile = 0; // Android: разбивка кадра по фазам
// Раз в сколько кадров перерисовываются карты теней солнца.
//
// The sun is the most expensive thing in the frame, and all of it is the scene
// being drawn three more times, once per cascade. Drawing them every other
// frame is worth a third of the frame -- 44.5 ms down to 29.3 at 1408x880,
// measured -- and costs shadows that update at half the frame rate, which on
// static geometry is nothing at all and on a running man is a slight lag in
// his shadow. Three is faster again and starts to show.
//
// The cascade set is frozen as a whole, never one cascade at a time: the
// accumulation pass takes the transform of the previous cascade as the seam
// between them, and a cascade held still beside a moving one tears that seam
// open -- a black wedge with a straight edge across half the screen. The
// shadow map also has to be bound on the frames it is not drawn into;
// skipping that leaves the accumulation without state it depends on, and
// every other frame came out a third darker.
//
// Выключено: на устройстве это видно как мигание теней.
//
// Binding a shadow map clears it -- phase_smap_direct does that on every
// bind, and the bind cannot be skipped because the accumulation needs the
// target. So on the frames a cascade is not redrawn, the lighting reads an
// empty map and the sun shadows simply vanish, then come back on the next
// frame. At half the frame rate that is a flicker anyone can see, and it is
// what the player saw. The frame timings were real; the picture was not
// checked carefully enough, and a brightness measurement that did catch it
// was put down to the camera turning between shots.
//
// The saving is worth having -- a fifth of the frame -- so this stays as a
// switch, but it goes back to one until the map survives the frames it is not
// drawn into. Simply not clearing it is not enough: tried, and the frames came
// out alternating 93 and 55 in mean brightness, so the contents do not
// actually persist.
//
// Снова включено, и на этот раз честно.
//
// The flicker was never the amortisation: all three cascades drew into one
// shadow map, one after another, so a map that was not redrawn held the
// picture of a different cascade -- and had to be cleared on every bind to
// hide it. Now each cascade owns its map, a frame that does not redraw one
// simply leaves it alone, and what it holds is still its own. Measured with
// the camera held still, fourteen frames each: mean brightness 46.4 against
// 46.7. Worth 4.3 ms of 54.8, with a control repeating within 0.2.
//
// Снова единица.
//
// The race for the map's current slice was found and fixed -- the cascades are
// drawn one at a time now -- and the brightness of fourteen consecutive frames
// stopped giving it away. The player still sees a flicker, so something else
// is wrong that the measurement does not reach, and a correct picture is worth
// more than the 4.3 ms this saves. It stays available as
// r2_sun_cascade_period.
int ps_r2_sun_cascade_period = 1;

// Во сколько раз окно заморозки длиннее шага обновления ближнего каскада.
// Единица -- весь набор перерисовывается разом.
#if defined(XR_PLATFORM_ANDROID)
// Экономия на дальних каскадах снова включена: мигание при ней давал общий на
// бэкенды кэш констант (glr_constants_cache.h), а не сама экономия. Ближний
// каскад перерисовывается каждый кадр, дальние -- раз в три (PROGRESS.md,
// 2026-09-15).
int ps_r2_sun_cascade_window = 3;
#else
int ps_r2_sun_cascade_window = 1;
#endif
int ps_r2_sun_direct = 1; // 6.1: каскады солнца -- сразу в общую карту, без копии и без цветной цели
int ps_r2_lamp_onepass = 1; // лампы: сначала тени всех, потом весь свет одним проходом
int ps_r2_sun_smart = 1; // 6.1: дальние каскады -- по очереди и только когда камера сдвинулась
// Во сколько раз мельче рисуется мир.
//
// The frame waits on the GPU and the GPU waits on fill: a quarter of the
// pixels was worth 7.6 ms of 40, measured. The resolution presets buy that at
// the price of the interface, which shrinks with them. This scales the world
// alone -- the scene is drawn into smaller targets and stretched onto the
// screen at the last step, where a full-screen quad is drawn anyway -- and
// leaves every letter and every button where they were.
float ps_r__render_scale = 1.0f;
int ps_r__grass_shadow = 1; // «Тень от травы» (Android, r__grass_shadow): трава в карте теней солнца
int ps_vk_sun_combine = 1;
int ps_r1_fp16 = 1; // половинная точность у локальных half в пиксельных шейдерах r1 (r1_precision.h); действует после vid_restart
int ps_r2_fp16 = 1; // половинная точность (XR_MP) в шейдерах динамического освещения (shaders/gl); действует после vid_restart
int ps_r1_meshopt = 0; // порядок треугольников под кэш вершин при загрузке уровня (действует со следующей загрузки)
int ps_r1_vbsplit = 1; // раздельные потоки вершин для статики уровня (со следующей загрузки уровня)
int ps_r__part_fold = 1; // динамика: собранные слои пыли кладёт combine_1, а не отдельный проход
int ps_r__part_bake = 1; // слои пыли и тумана собираются в малой цели (PLAN 18.1)
int ps_r1_heat_local = 1; // R1: искажения участком вокруг источника, мир остаётся в картинке экрана (PLAN 4.18)
int ps_r1_distort = 1; // R1: искажения (вода, огонь, аномалии); 0 -- опыт для замеров
int ps_r1_proj_debug = 0; // отладка проектора R1: 1 -- ячейка без геометрии (только фон), 2 -- без проектора
int ps_r1_ros_debug = 0; // отладка: освещение объектов R1 в журнал раз в секунду (не сохраняется)
// R1/Vulkan: небо и облака после мира с проверкой глубины (-0,4 мс на baza). По умолчанию выключено: примерно в каждом
// десятом кадре небо закрашивало весь мир («текстуры мерцают», запись экрана 19.10); причина в дальнем диапазоне
// глубины вьюпорта неба не найдена, барьер между проходами не помог.
int ps_r1_sky_last = 1; // небо после мира: закрытое миром не закрашивается (−0,8 мс, 23.12)
int ps_r2_lamp_frame = 1; // свет ламп прибавляется сразу к кадру, без буфера света
int ps_r2_lamp_fast = 1; // лампы одной отрисовкой объёма, без двух отрисовок маски трафарета
int ps_r__solid_first = 1; // сначала сплошное (статика, модели), потом с проверкой прозрачности (листва)
// R1/Vulkan: карта искажений двухканальная (R8G8): читается только xy, вдвое меньше трафик. По умолчанию выкл. (21.10):
// на ней вокруг частиц аномалий (электра, гравитационные) проступали светлые прямоугольники -- квадраты на «Статическом».
int ps_r1_distort_rg = 0;
int ps_r1_shadows = 0; // R1: тень актёра (решение пользователя 12.10); проектор освещения моделей от него не зависит
int ps_r1p_sun_shadow = 1; // «Улучшенный R1»: тени от солнца (карта глубины)
float ps_r1_soc_night = 1.f; // «Тень Чернобыля», статическое освещение: ночи как в «Чистом небе» и «Зове Припяти»; 0 -- как в оригинале
int ps_r1p_sun_path = 1; // «Улучшенный R1»: солнце всходит на востоке и садится на западе; 0 -- стоит, как в картах света
float ps_r1p_sun_dist = 40.f; // половина стороны карты теней, м: больше -- дальше тени, но грубее край
int ps_r1p_sun_period = 1; // карта теней перерисовывается раз в столько кадров
int ps_r1p_sun_far_period = 3; // дальняя карта -- раз в столько кадров, ближняя -- в остальные; 1 -- обе каждый раз
float ps_r1p_sun_near = 10.f; // половина стороны ближней, чёткой карты, м; 0 -- только дальняя
int ps_r1p_shadow_16 = 1; // карты теней R1P в 16 бит (после vid_restart); 0 -- 24
int ps_r1p_shadow_live = 1; // тени движущихся -- каждый кадр поверх снятой раз неподвижной части; 0 -- карты целиком по очереди
int ps_r1p_world_lights = 1; // «Улучшенный R1»: лампы из набора R2 и свет костров (после загрузки уровня)
int ps_r1_spot_models = 1; // R1: то же для НПС, предметов и оружия в руках
int ps_r1_spot_merge = 1; // R1: фонарик игрока -- в шейдере мира, без второго рисования предмета
int ps_r1_light_cull = 1; // R1: треугольники вне света лампы не закрашиваются, прямоугольник -- по объёму света
int ps_r1_grass_lamps = 4; // R1: сколько ламп освещают траву, первым -- фонарь игрока; 0 -- трава без ламп, как в оригинале
int ps_r1p_torch_shadow = 1; // «Улучшенный R1»: тени от фонаря игрока
u32 ps_r1p_lamp_shadows = 10; // «Улучшенный R1»: сколько ближайших ламп дают тени
int ps_r1p_lamp_cut = 1; // лампа перерисовывает только треугольники, которые освещает
int ps_r1p_lamps_merge = 1; // лампы ложатся вместе с предметом, без второго его рисования
int ps_r1p_lamp_walls = 1; // стена вплотную к лампе отсекает всё, что за ней
// «Улучшенный R1»: сколько самых заметных ламп освещают мир, 0 -- все
#if defined(XR_PLATFORM_ANDROID)
u32 ps_r1p_lamps = 8;
#else
u32 ps_r1p_lamps = 0;
#endif
const xr_token qr1p_lamps_token[] = {{"3", 3}, {"5", 5}, {"8", 8}, {"12", 12}, {"16", 16}, {"ui_mm_r1p_lamps_all", 0}, {nullptr, 0}};
const xr_token qr1p_lamp_shadows_token[] = {{"st_opt_off", 0}, {"1", 1}, {"2", 2}, {"3", 3}, {"4", 4}, {"6", 6}, {"8", 8}, {"10", 10}, {nullptr, 0}};
u32 ps_r1p_parallax = 1; // «Улучшенный R1»: объём рельефа вблизи; 2 -- с перекрытием (дороже); из 0 -- после загрузки уровня
u32 ps_r_upscale = 1; // чем растягивать мир при «Разрешении рендеринга» меньше 100 % (upscale.h); действует сразу
int ps_r_upscale_sharp = 87;
const xr_token qr_upscale_token[] = {{"ui_upscale_linear", 0}, {"ui_upscale_sgsr", 1}, {"ui_upscale_fsr", 2}, {nullptr, 0}};
const xr_token qr1p_parallax_token[] = {{"st_opt_off", 0}, {"st_opt_medium", 1}, {"st_opt_high", 2}, {nullptr, 0}};
float ps_r1p_wet_dist = 35.f; // «Улучшенный R1»: лужи дальше стольких метров не рисуются (тают с 70 % дистанции)
int ps_r1p_refl_world = 1; // «Улучшенный R1»: в лужах и воде отражается мир вокруг: 1 -- зеркало каждый кадр, 2 -- карта 6x512, 0 -- только небо
float ps_r1p_refl_dist = 150.f; // дальность этой карты, м (60 м открытая местность не заполняла -- отражалось одно небо)
float ps_r1p_obj_light = 0.35f; // рассеянный свет ламп на дверях, предметах и НПС
float ps_r1p_shafts_power = 1.f; // «Улучшенный R1»: яркость лучей солнца (сами лучи -- r2_sun_shafts)
float ps_r1p_ao = 0.8f; // «Улучшенный R1»: затенение щелей, углов и стыков; 0 -- выключено
float ps_r1p_refl_power = 0.65f; // сила отражений в лужах и воде
float ps_r1p_water_shore = 0.2f; // вода у берега тает на такой глубине, м; 0 -- резкая граница
int ps_r1p_shore_map = 1; // мягкий берег -- по карте дна, а не по прошлому кадру
int ps_r_ssr_mode = 0; // отражения с экрана в лужах и воде (для мощных устройств): 0, 1 -- 8 шагов, 2 -- 12
const xr_token qr_ssr_mode_token[] = {{"st_opt_off", 0}, {"st_opt_medium", 1}, {"st_opt_high", 2}, {nullptr, 0}};
int ps_r1p_wet = 1; // «Улучшенный R1»: поверхности мокнут под дождём; 2 -- мокро всегда (настройка вида)
int ps_vk_sky_skip = 1; // combine_1 только по пикселям с геометрией (трафарет), небо не считается
int ps_r2_extra_passes = 0;  // Android: сколько пустых проходов добавить к кадру
int ps_r2_extra_progs = 0;   // Android: сколько лишних смен программы добавить
int ps_r2_extra_uniforms = 0; // Android: сколько лишних загрузок константы добавить

#if defined(XR_PLATFORM_ANDROID)
// Middle grey is the exposure the tone mapper aims for. It is raised here
// because the display gamma ramp that lifts the picture on a desktop does not
// exist on Android -- see ps_gamma in xr_ioc_cmd.cpp. Adjustable at runtime
// with r2_tonemap_middlegray if this reads as too bright.
float ps_r2_tonemap_middlegray = 1.7f;
#else
float ps_r2_tonemap_middlegray = 1.f; // r2-only
#endif
float ps_r2_tonemap_adaptation = 1.f; // r2-only
float ps_r2_tonemap_low_lum = 0.0001f; // r2-only
float ps_r2_tonemap_amount = 0.7f; // r2-only
float ps_r2_ls_bloom_kernel_g = 3.f; // r2-only
float ps_r2_ls_bloom_kernel_b = .7f; // r2-only
float ps_r2_ls_bloom_speed = 100.f; // r2-only
float ps_r2_ls_bloom_kernel_scale = .7f; // r2-only // gauss
float ps_r2_ls_dsm_kernel = .7f; // r2-only
float ps_r2_ls_psm_kernel = .7f; // r2-only
float ps_r2_ls_ssm_kernel = .7f; // r2-only
float ps_r2_ls_bloom_threshold = .00001f; // r2-only
Fvector ps_r2_aa_barier = {.8f, .1f, 0}; // r2-only
Fvector ps_r2_aa_weight = {.25f, .25f, 0}; // r2-only
float ps_r2_aa_kernel = .5f; // r2-only
float ps_r2_mblur = .0f; // .5f
int ps_r2_GI_depth = 1; // 1..5
int ps_r2_GI_photons = 16; // 8..64
float ps_r2_GI_clip = EPS_L; // EPS
float ps_r2_GI_refl = .9f; // .9f
float ps_r2_ls_depth_scale = 1.00001f; // 1.00001f
float ps_r2_ls_depth_bias = -0.0003f; // -0.0001f
float ps_r2_ls_squality = 1.0f; // 1.00f
float ps_r2_sun_tsm_projection = 0.3f; // 0.18f
float ps_r2_sun_tsm_bias = -0.2f;
float ps_r2_sun_near = 20.f; // 12.0f
float ps_r2_sun_near_border = 0.75f; // 1.0f
float ps_r2_sun_far = 100.f; // 180.f
float ps_r2_sun_depth_far_scale = 1.00000f; // 1.00001f
float ps_r2_sun_depth_far_bias = -0.00002f; // -0.0000f
float ps_r2_sun_depth_near_scale = 1.0000f; // 1.00001f
float ps_r2_sun_depth_near_bias = 0.00001f; // -0.00005f
float ps_r2_sun_lumscale = 1.0f; // 1.0f
float ps_r2_sun_lumscale_hemi = 1.0f; // 1.0f
float ps_r2_sun_lumscale_amb = 1.0f;
float ps_r2_gmaterial = 2.2f; //
float ps_r2_zfill = 0.25f; // .1f

float ps_r2_dhemi_sky_scale = 0.08f; // 1.5f
float ps_r2_dhemi_light_scale = 0.2f;
float ps_r2_dhemi_light_flow = 0.1f;
int ps_r2_dhemi_count = 5; // 5
int ps_r2_wait_sleep = 0;
int ps_r2_wait_timeout = 500;
#if defined(XR_PLATFORM_ANDROID)
// Ждать ли в начале рендера, пока видеочип доделает прошлый кадр. Ожидание
// выстраивает процессор и видеочип в очередь: кадр стоит их сумму, а не
// большее из двух. Ноль -- не ждать, кадры идут конвейером.
int ps_r2_wait_gpu = 1;
#endif

float ps_r2_lt_smooth = 1.f; // 1.f
float ps_r2_slight_fade = 0.5f; // 1.f

//  x - min (0), y - focus (1.4), z - max (100)
Fvector3 ps_r2_dof = Fvector3().set(-1.25f, 1.4f, 600.f);
float ps_r2_dof_sky = 30; //    distance to sky
float ps_r2_dof_kernel_size = 5.0f; //  7.0f

float ps_r3_dyn_wet_surf_near = 5.f; // 10.0f
float ps_r3_dyn_wet_surf_far = 20.f; // 30.0f
int ps_r3_dyn_wet_surf_sm_res = 256; // 256

u32 ps_steep_parallax = 0;
int ps_r__detail_radius = 49;

u32 dm_size = 24;
u32 dm_cache1_line = 12; //dm_size*2/dm_cache1_count
u32 dm_cache_line = 49; //dm_size+1+dm_size
u32 dm_cache_size = 2401; //dm_cache_line*dm_cache_line
float dm_fade = 47.5; //float(2*dm_size)-.5f;
u32 dm_current_size = 24;
u32 dm_current_cache1_line = 12; //dm_current_size*2/dm_cache1_count
u32 dm_current_cache_line = 49; //dm_current_size+1+dm_current_size
u32 dm_current_cache_size = 2401; //dm_current_cache_line*dm_current_cache_line
float dm_current_fade = 47.5; //float(2*dm_current_size)-.5f;

float ps_current_detail_density = 0.6f;
float ps_current_detail_height = 1.f;

int ps_r2_mt_calculate = 1;
// Каскады теней солнца -- в несколько потоков (только Vulkan).
//
// The renderer records each context into its own command buffer, so this works
// from the render's side. The engine is not ready for it yet: a skinned visual
// keeps one cache of where its vertices landed in the dynamic stream, and two
// contexts drawing the same model overwrite it under each other. Off until that
// is fixed; see PROGRESS.md for what is left.
int ps_r2_mt_sun = 0; // Vulkan: каскады солнца в параллельных контекстах. 4.10: на r4 (планшет) зависает кадр, на r2a эффекта нет -- выкл.
int ps_r2_mt_render = 1;

xr_token ext_quality_token[] = {{"qt_off", 0}, {"qt_low", 1}, {"qt_medium", 2},
    {"qt_high", 3}, {"qt_extreme", 4}, {nullptr, 0}};
//-AVO

//- Mad Max
float ps_r2_gloss_factor = 4.0f;
//- Mad Max

//AVO: detail draw radius
class CCC_detail_radius : public CCC_Integer
{
public:
    void apply()
    {
        dm_current_size = iFloor((float)ps_r__detail_radius / 4) * 2;
        dm_current_cache1_line = dm_current_size * 2 / 4; // assuming cache1_count = 4
        dm_current_cache_line = dm_current_size + 1 + dm_current_size;
        dm_current_cache_size = dm_current_cache_line * dm_current_cache_line;
        dm_current_fade = float(2 * dm_current_size) - .5f;
    }

    CCC_detail_radius(LPCSTR N, int* V, int _min = 0, int _max = 999) : CCC_Integer(N, V, _min, _max) {};

    void Execute(LPCSTR args) override
    {
        CCC_Integer::Execute(args);
        apply();
    }

    void GetStatus(TStatus& S) override
    {
        CCC_Integer::GetStatus(S);
    }
};
//-AVO

class CCC_tf_Aniso : public CCC_Integer
{
public:
    void apply()
    {
#if defined(USE_DX11)
        if (nullptr == HW.pDevice)
            return;
#endif
        int val = *value;
        clamp(val, 1, 16);
#if defined(USE_DX11)
        SSManager.SetMaxAnisotropy(val);
#elif defined(USE_OGL)
        // OGL: don't set aniso here because it will be updated after vid restart
#else
#   error No graphics API selected or enabled!
#endif
    }
    CCC_tf_Aniso(LPCSTR N, int* v) : CCC_Integer(N, v, 1, 16){};
    virtual void Execute(LPCSTR args)
    {
        CCC_Integer::Execute(args);
        apply();
    }
    virtual void GetStatus(TStatus& S)
    {
        CCC_Integer::GetStatus(S);
        apply();
    }
};
class CCC_tf_MipBias : public CCC_Float
{
public:
    void apply()
    {
#if defined(USE_DX11)
        if (nullptr == HW.pDevice)
            return;

        SSManager.SetMipLODBias(*value);
#endif
    }

    CCC_tf_MipBias(LPCSTR N, float* v) : CCC_Float(N, v, -3.f, +3.f) {}
    virtual void Execute(LPCSTR args)
    {
        CCC_Float::Execute(args);
        apply();
    }
    virtual void GetStatus(TStatus& S)
    {
        CCC_Float::GetStatus(S);
        apply();
    }
};
class CCC_R2GM : public CCC_Float
{
public:
    CCC_R2GM(LPCSTR N, float* v) : CCC_Float(N, v, 0.f, 4.f) { *v = 0; };
    virtual void Execute(LPCSTR args)
    {
        if (0 == xr_strcmp(args, "on"))
        {
            ps_r2_ls_flags.set(R2FLAG_GLOBALMATERIAL, TRUE);
        }
        else if (0 == xr_strcmp(args, "off"))
        {
            ps_r2_ls_flags.set(R2FLAG_GLOBALMATERIAL, FALSE);
        }
        else
        {
            CCC_Float::Execute(args);
            if (ps_r2_ls_flags.test(R2FLAG_GLOBALMATERIAL))
            {
                static LPCSTR name[4] = {"oren", "blin", "phong", "metal"};
                float mid = *value;
                int m0 = iFloor(mid) % 4;
                int m1 = (m0 + 1) % 4;
                float frc = mid - float(iFloor(mid));
                Msg("* material set to [%s]-[%s], with lerp of [%f]", name[m0], name[m1], frc);
            }
        }
    }
};
class CCC_Screenshot : public IConsole_Command
{
public:
    CCC_Screenshot(LPCSTR N) : IConsole_Command(N){};
    virtual void Execute(LPCSTR args)
    {
        if (GEnv.isDedicatedServer)
            return;

        string_path name;
        name[0] = 0;
        sscanf(args, "%s", name);
        LPCSTR image = xr_strlen(name) ? name : 0;
        RImplementation.Screenshot(IRender::SM_NORMAL, image);
    }
};

class CCC_ModelPoolStat : public IConsole_Command
{
public:
    CCC_ModelPoolStat(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/) { RImplementation.Models->dump(); }
};

class CCC_SSAO_Mode : public CCC_Token
{
public:
    CCC_SSAO_Mode(LPCSTR N, u32* V, const xr_token* T) : CCC_Token(N, V, T){};

    virtual void Execute(LPCSTR args)
    {
        CCC_Token::Execute(args);

        switch (*value)
        {
        case ssao_mode_off:
        {
            ps_r_ssao = 0;
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            break;
        }
        case ssao_mode_default:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HALF_DATA, 0);
            break;
        }
        case ssao_mode_hdao:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 1);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_OPT_DATA, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HALF_DATA, 0);
            break;
        }
        case ssao_mode_hbao:
        {
            if (ps_r_ssao == 0)
            {
                ps_r_ssao = 1;
            }
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 1);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
            ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_OPT_DATA, 1);
            break;
        }
        }
#if defined(XR_PLATFORM_ANDROID)
        // SSAO на Android выключен всегда (решение пользователя, 25.10): режим «по умолчанию» из user.ltx включал его заново
        // уже после r2_ssao st_opt_off.
        ps_r_ssao = 0; // ssao_forced_off
        ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HBAO, 0);
        ps_r2_ls_flags_ext.set(R2FLAGEXT_SSAO_HDAO, 0);
#endif
    }
};

// Уровень SSAO (r2_ssao): на Android всегда «выкл.», что бы ни выбрали в настройках, пресете или user.ltx.
class CCC_SSAO_Level : public CCC_Token
{
public:
    CCC_SSAO_Level(LPCSTR N, u32* V, const xr_token* T) : CCC_Token(N, V, T){};

    virtual void Execute(LPCSTR args)
    {
        CCC_Token::Execute(args);
#if defined(XR_PLATFORM_ANDROID)
        ps_r_ssao = 0;
#endif
    }
};

//-----------------------------------------------------------------------
class CCC_Preset : public CCC_Token
{
public:
    CCC_Preset(LPCSTR N, u32* V, const xr_token* T) : CCC_Token(N, V, T){};

    virtual void Execute(LPCSTR args)
    {
#if defined(XR_PLATFORM_ANDROID)
        // Окно настроек при «Принять» с изменённым разрешением заново применяло прежний пресет и этим сбрасывало все остальные
        // графические настройки (14.11). Тот же пресет повторно не загружаем: он и так применён.
        static bool loaded_once = false; // первый вызов (чтение user.ltx на старте) загружает пресет всегда
        const u32 before = *value;
        CCC_Token::Execute(args);
        if (loaded_once && *value == before)
            return;
        loaded_once = true;
#else
        CCC_Token::Execute(args);
#endif
        string_path _cfg;
        string_path cmd;

        switch (*value)
        {
        case 0: xr_strcpy(_cfg, "rspec_minimum.ltx"); break;
        case 1: xr_strcpy(_cfg, "rspec_low.ltx"); break;
        case 2: xr_strcpy(_cfg, "rspec_default.ltx"); break;
        case 3: xr_strcpy(_cfg, "rspec_high.ltx"); break;
        case 4: xr_strcpy(_cfg, "rspec_extreme.ltx"); break;
        }
        FS.update_path(_cfg, "$game_config$", _cfg);
        strconcat(sizeof(cmd), cmd, "cfg_load", " ", _cfg);
        Console->Execute(cmd);
    }
};

class CCC_memory_stats : public IConsole_Command
{
public:
    CCC_memory_stats(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = true; };
    virtual void Execute(LPCSTR /*args*/)
    {
        // TODO: OGL: Implement memory usage statistics.
#if defined(USE_DX11)
        u32 m_base = 0;
        u32 c_base = 0;
        u32 m_lmaps = 0;
        u32 c_lmaps = 0;

        RImplementation.ResourcesGetMemoryUsage(m_base, c_base, m_lmaps, c_lmaps);

        Msg("memory usage  mb \t \t video    \t managed      \t system \n");

        const float MiB = 1024*1024; // XXX: use it as common enum value (like in X-Ray 2.0)
        const u32* mem_usage = HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_vertex];

        float vb_video = mem_usage[D3DPOOL_DEFAULT] / MiB;
        float vb_managed = mem_usage[D3DPOOL_MANAGED] / MiB;
        float vb_system = mem_usage[D3DPOOL_SYSTEMMEM] / MiB;
        Msg("vertex buffer      \t \t %f \t %f \t %f ", vb_video, vb_managed, vb_system);

        float ib_video = mem_usage[D3DPOOL_DEFAULT] / MiB;
        float ib_managed = mem_usage[D3DPOOL_MANAGED] / MiB;
        float ib_system = mem_usage[D3DPOOL_SYSTEMMEM] / MiB;
        Msg("index buffer      \t \t %f \t %f \t %f ", ib_video, ib_managed, ib_system);

        float textures_video = (m_base+m_lmaps)/MiB;
        Msg("textures          \t \t %f \t %f \t %f ", textures_video, 0.f, 0.f);

        mem_usage = HW.stats_manager.memory_usage_summary[enum_stats_buffer_type_rtarget];
        float rt_video = mem_usage[D3DPOOL_DEFAULT] / MiB;
        float rt_managed = mem_usage[D3DPOOL_MANAGED] / MiB;
        float rt_system = mem_usage[D3DPOOL_SYSTEMMEM] / MiB;
        Msg("R-Targets         \t \t %f \t %f \t %f ", rt_video, rt_managed, rt_system);

        Msg("\nTotal             \t \t %f \t %f \t %f ", vb_video + ib_video + textures_video + rt_video,
            vb_managed + ib_managed + rt_managed, vb_system + ib_system + rt_system);
#endif // !USE_OGL
    }
};

class CCC_DumpResources final : public IConsole_Command
{
public:
    CCC_DumpResources(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        RImplementation.Models->dump();
        RImplementation.Resources->Dump(false);
    }
};

class CCC_MotionsStat final : public IConsole_Command
{
public:
    CCC_MotionsStat(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        g_pMotionsContainer->dump();
    }
};

class CCC_TexturesStat final : public IConsole_Command
{
public:
    CCC_TexturesStat(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }

    void Execute(pcstr /*args*/) override
    {
        RImplementation.Resources->_DumpMemoryUsage();
    }
};

#if RENDER != R_R1
class CCC_BuildSSA : public IConsole_Command
{
public:
    CCC_BuildSSA(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/)
    {
        r_pixel_calculator c;
        c.run();
    }
};
#endif

class CCC_DofFar : public CCC_Float
{
public:
    CCC_DofFar(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v < ps_r2_dof.y + 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value greater or equal to r2_dof_focus+0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_focus");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    //  CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_DofNear : public CCC_Float
{
public:
    CCC_DofNear(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v > ps_r2_dof.y - 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value less or equal to r2_dof_focus-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_focus");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    // CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_DofFocus : public CCC_Float
{
public:
    CCC_DofFocus(LPCSTR N, float* V, float _min = 0.0f, float _max = 10000.0f) : CCC_Float(N, V, _min, _max) {}
    virtual void Execute(LPCSTR args)
    {
        float v = float(atof(args));

        if (v > ps_r2_dof.z - 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value less or equal to r2_dof_far-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_far");
        }
        else if (v < ps_r2_dof.x + 0.1f)
        {
            char pBuf[256];
            _snprintf(pBuf, sizeof(pBuf) / sizeof(pBuf[0]), "float value greater or equal to r2_dof_far-0.1");
            Msg("~ Invalid syntax in call to '%s'", cName);
            Msg("~ Valid arguments: %s", pBuf);
            Console->Execute("r2_dof_near");
        }
        else
        {
            CCC_Float::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }

    //  CCC_Dof should save all data as well as load from config
    virtual void Save(IWriter* /*F*/) { ; }
};

class CCC_Dof : public CCC_Vector3
{
public:
    CCC_Dof(LPCSTR N, Fvector* V, const Fvector _min, const Fvector _max) : CCC_Vector3(N, V, _min, _max) { ; }
    virtual void Execute(LPCSTR args)
    {
        Fvector v;
        if (3 != sscanf(args, "%f,%f,%f", &v.x, &v.y, &v.z))
            InvalidSyntax();
        else if ((v.x > v.y - 0.1f) || (v.z < v.y + 0.1f))
        {
            InvalidSyntax();
            Msg("x <= y - 0.1");
            Msg("y <= z - 0.1");
        }
        else
        {
            CCC_Vector3::Execute(args);
            if (g_pGamePersistent)
                g_pGamePersistent->SetBaseDof(ps_r2_dof);
        }
    }
    virtual void GetStatus(TStatus& S) { xr_sprintf(S, "%f,%f,%f", value->x, value->y, value->z); }
    virtual void Info(TInfo& I)
    {
        xr_sprintf(I, "vector3 in range [%f,%f,%f]-[%f,%f,%f]", min.x, min.y, min.z, max.x, max.y, max.z);
    }
};

//  Allow real-time fog config reload
#if (RENDER == R_R3) || (RENDER == R_R4)
#   ifndef MASTER_GOLD
class CCC_Fog_Reload : public IConsole_Command
{
public:
    CCC_Fog_Reload(LPCSTR N) : IConsole_Command(N) { bEmptyArgsHandled = TRUE; };
    virtual void Execute(LPCSTR /*args*/) { FluidManager.UpdateProfiles(); }
};
#   endif // MASTER_GOLD
#endif // (RENDER == R_R3) || (RENDER == R_R4)

//-----------------------------------------------------------------------
void xrRender_initconsole()
{
    ZoneScoped;

    CMD3(CCC_Preset, "_preset", &ps_Preset, qpreset_token);

#if defined(USE_VK)
    // Отладочные переключатели в user.ltx не пишутся: включённые однажды, они
    // оставались бы включёнными у игрока.
    class CCC_DebugInteger final : public CCC_Integer
    {
    public:
        using CCC_Integer::CCC_Integer;
        void Save(IWriter*) override {}
    };
    class CCC_DebugString final : public CCC_String
    {
    public:
        using CCC_String::CCC_String;
        void Save(IWriter*) override {}
    };
    // Разбор одного кадра Vulkan-рендера: проходы и пропущенные отрисовки.
    CMD4(CCC_DebugInteger, "vk_trace", &g_vk_trace, 0, 1);
    CMD4(CCC_DebugInteger, "vk_profile", &g_vk_profile_req, 0, 2);
    // Кадр поворачивает рендер, а не система (Android).
    CMD4(CCC_Integer, "vk_prerotate", &g_vk_prerotate, 0, 1);
    // Итоговый проход -- прямо в картинку экрана, без прохода вывода.
    CMD4(CCC_Integer, "vk_direct", &g_vk_direct, 0, 1);
    // PLAN 4.11: итоговый проход прямо в экран с поворотом в вершинном шейдере, где драйвер не поворачивает сам
    // (нет VK_QCOM_render_pass_transform); 0 -- прежний отдельный проход поворота.
    CMD4(CCC_Integer, "vk_rotate_manual", &g_vk_rotate_manual, 0, 1);
    // Отправка и показ кадра в отдельном потоке (разгрузка потока кадра); 1 -- включено.
    CMD4(CCC_DebugInteger, "vk_material_cache", &g_vk_material_cache, 0, 1); // К115: готовые наборы материалов
    CMD4(CCC_DebugInteger, "vk_present_thread", &g_vk_present_thread, 0, 2); // 1 -- только когда кадр держит процессор, 2 -- всегда
    // Гамма, яркость, контраст и пост-обработка прямо в проходе в экран (чтение своего пикселя); 0 -- прежний путь.
    CMD4(CCC_DebugInteger, "vk_direct_fetch", &g_vk_direct_fetch, 0, 1); // не сохраняется в user.ltx
    CMD4(CCC_DebugInteger, "vk_direct_scene", &g_vk_direct_scene, 0, 1); // не сохраняется в user.ltx
    CMD4(CCC_DebugInteger, "vk_scene_depth_store", &g_vk_scene_depth_store, 0, 1);
    CMD4(CCC_Integer, "vk_bc_decode", &g_vk_bc_decode, 0, 2);
    // Переименовано из "vk_astc" (6.11): у игроков в user.ltx записано "vk_astc 1", а по умолчанию ASTC теперь выключен -- старая
    // строка при чтении игнорируется (неизвестная команда), а не включает его снова.
    CMD4(CCC_Integer, "vk_astc_conv", &g_vk_astc, 0, 2);
    CMD4(CCC_Integer, "vk_output_diag", &g_vk_output_diag, 0, 1); // диагностика вывода на экран (чёрный экран, 6.11)
    CMD4(CCC_DebugInteger, "r__rain_batch", &ps_r__rain_batch, 0, 1);
    CMD4(CCC_DebugInteger, "r__detail_rows", &ps_r__detail_rows, 0, 1); // строки экземпляров травы готовит рабочий поток
    extern int ps_r__cull_mt;
    CMD4(CCC_DebugInteger, "r__cull_mt", &ps_r__cull_mt, 0, 1); // обход статики рабочими потоками
    CMD4(CCC_DebugInteger, "r__detail_sort", &ps_r__detail_sort, 0, 1); // трава от ближней к дальней
    CMD4(CCC_DebugInteger, "r__detail_shadow_cull", &ps_r__detail_shadow_cull, 0, 1); // трава в картах теней -- по пирамиде карты
#if defined(XR_PLATFORM_ANDROID)
    // Отладка: отчёт меток видеочипа (какие проходы кадра он закончил) -- тот же, что пишется при его потере.
    {
        class CCC_VkCrumbs final : public IConsole_Command
        {
        public:
            CCC_VkCrumbs(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { vk_backend_crumbs_report(); }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_VkCrumbs, "vk_crumbs");
    }
#endif
    // Текстуры только при первом использовании: 0 -- все сразу, 1 -- всегда, 2 -- на чипах без BC (читается при загрузке уровня).
    CMD4(CCC_Integer, "vk_lazy_textures", &g_vk_lazy_textures, 0, 2);
    CMD4(CCC_Integer, "vk_evict_mb", &g_vk_evict_mb, 0, 100000);
    CMD4(CCC_Integer, "vk_tex_budget_mb", &g_vk_tex_budget_mb, 0, 100000);
    CMD4(CCC_Integer, "vk_tex_load_ms", &g_vk_tex_load_ms, 0, 1000);
    CMD4(CCC_Integer, "vk_tex_defer", &g_vk_tex_defer, 0, 1);
    CMD4(CCC_Integer, "vk_tex_preview", &g_vk_tex_preview, 0, 1);
    CMD4(CCC_Integer, "vk_tex_lite", &g_vk_tex_lite, 0, 1);
    CMD4(CCC_Integer, "vk_precache_far", &g_vk_precache_far, 0, 500);
    // Вершины SCALED во float (чипы без их поддержки, Adreno 750): 0 -- сами, 1 -- всегда (проверка), 2 -- никогда.
    // Читается при сборке конвейеров: менять до загрузки уровня.
    CMD4(CCC_DebugInteger, "vk_vertex_convert", &g_vk_vertex_convert, 0, 2);
    // PLAN 16.1: 1 -- SHORT2/4, которые чип не читает, идут как SNORM (без перевода во float), 0 -- прежний перевод.
    // Менять до загрузки уровня.
    CMD4(CCC_Integer, "vk_vertex_snorm", &g_vk_vertex_snorm, 0, 1);
    // 0 -- без VK_EXT_depth_clip_control, как на Mali (проверка того пути); со следующего запуска.
    CMD4(CCC_Integer, "vk_depth_clip", &g_vk_depth_clip, 0, 1);
    // Переменная частота закраски по содержимому кадра и её порог.
    CMD4(CCC_Integer, "vk_vrs", &g_vk_vrs, 0, 1);
    CMD4(CCC_Float, "vk_vrs_threshold", &g_vk_vrs_threshold, 0.f, 1.f);
    CMD4(CCC_DebugInteger, "vk_exp", &g_vk_exp, 0, 65535); // опыты для замеров, см. vkBackend.cpp
    CMD4(CCC_DebugInteger, "vk_merge", &g_vk_merge, 0, 1);
#ifdef XR_GPU_DEBUG
    // Отладчик GPU (xrRenderVK/vkGpuDebug.h)
    CMD4(CCC_DebugInteger, "vk_gpu_debug", &gpudbg::g_level, 0, 2);
    CMD4(CCC_DebugInteger, "vk_gpu_test", &gpudbg::g_test, 0, 8191);
    {
        class CCC_GpuReport final : public IConsole_Command
        {
        public:
            CCC_GpuReport(pcstr N) : IConsole_Command(N) { bEmptyArgsHandled = true; }
            void Execute(pcstr) override { gpudbg::report("отчёт по просьбе", 0); }
            void Save(IWriter*) override {}
        };
        CMD1(CCC_GpuReport, "vk_gpu_report");
    }
#endif
    CMD4(CCC_DebugInteger, "vk_clear_nodepth", &g_vk_clear_nodepth, 0, 1);
    CMD4(CCC_DebugInteger, "vk_depth_elide", &g_vk_depth_elide, 0, 1);
    CMD4(CCC_DebugInteger, "r2_lum_skip", &ps_r2_lum_skip, 0, 1);
    CMD4(CCC_DebugInteger, "vk_store_none", &g_vk_store_none, 0, 1);
    CMD4(CCC_DebugInteger, "vk_barrier_exact", &g_vk_barrier_exact, 0, 1);
    CMD4(CCC_DebugInteger, "vk_pso_warm", &g_vk_pso_warm, 0, 1);
    CMD4(CCC_DebugInteger, "vk_shader_save", &g_vk_shader_save, 0, 255);
    CMD3(CCC_DebugString, "vk_skip", g_vk_skip, sizeof(g_vk_skip)); // опыт: без отрисовок шейдера
    CMD4(CCC_Integer, "r__mip_smart", &g_vk_mip_smart, 0, 1); // один уровень текстуры вместо двух
    CMD4(CCC_Integer, "r__tex_soft", &g_vk_tex_soft, 0, 2); // текстуры мира чуть мягче, 0 -- как было
    CMD4(CCC_Integer, "r__aniso_smart", &g_vk_aniso_smart, 0, 1); // динамика: рельеф и узор 4x, остальное 8x; статика: 2x и 4x
    CMD4(CCC_Integer, "r__foliage_aniso", &g_vk_foliage_aniso, 0, 16); // деревья и трава: анизотропия не выше, 0 -- как у мира
    CMD4(CCC_Integer, "vk_env_blend", &g_vk_env_blend, 0, 1); // 16.2: кубмапы окружения погоды -- в один заранее
    CMD4(CCC_DebugInteger, "vk_smap_cull", &g_vk_smap_cull, 0, 2); // опыт: отсечение в карте теней
    CMD4(CCC_DebugInteger, "vk_proj_cull", &g_vk_proj_cull, 0, 2); // опыт: отсечение в атласе проектора R1
    // Солнце в combine_1 вместо своих проходов (читается при запуске рендера).
    CMD4(CCC_DebugInteger, "vk_sun_combine", &ps_vk_sun_combine, 0, 1);
    CMD4(CCC_DebugInteger, "vk_sky_skip", &ps_vk_sky_skip, 0, 1);
    // Список для меню опций; в консоли и в прежних user.ltx годится и число.
    class CCC_TokenOrNumber final : public CCC_Token
    {
    public:
        CCC_TokenOrNumber(pcstr name, u32* value, const xr_token* tokens) : CCC_Token(name, value, tokens) {}
        void Execute(pcstr args) override
        {
            for (const xr_token* tok = GetToken(); tok->name; ++tok)
            {
                string16 number;
                xr_sprintf(number, "%d", tok->id);
                if (!xr_strcmp(number, args))
                {
                    *value = u32(tok->id);
                    return;
                }
            }
            CCC_Token::Execute(args);
        }
    };
    // Галочка в опциях (CConsole::GetBool) вместо списка; слова из прежних user.ltx по-прежнему понятны.
    class CCC_IntegerOrToken final : public CCC_Integer
    {
        const xr_token* tokens;

    public:
        CCC_IntegerOrToken(pcstr name, int* value, int max, const xr_token* tokens) : CCC_Integer(name, value, 0, max), tokens(tokens) {}
        void Execute(pcstr args) override
        {
            for (const xr_token* tok = tokens; tok->name; ++tok)
            {
                if (!xr_stricmp(tok->name, args))
                {
                    *value = tok->id;
                    return;
                }
            }
            CCC_Integer::Execute(args);
        }
    };
    CMD4(CCC_Integer, "r1p_sun_shadow", &ps_r1p_sun_shadow, 0, 1);
    CMD4(CCC_Float, "r1_soc_night", &ps_r1_soc_night, 0.f, 1.f);
    CMD4(CCC_Integer, "r1p_sun_path", &ps_r1p_sun_path, 0, 1);
    CMD4(CCC_Float, "r1p_sun_dist", &ps_r1p_sun_dist, 15.f, 120.f);
    CMD4(CCC_Integer, "r1p_sun_period", &ps_r1p_sun_period, 1, 4);
    CMD4(CCC_Integer, "r1p_sun_far_period", &ps_r1p_sun_far_period, 1, 30);
    CMD4(CCC_Float, "r1p_sun_near", &ps_r1p_sun_near, 0.f, 30.f);
    CMD4(CCC_DebugInteger, "r1p_shadow_16", &ps_r1p_shadow_16, 0, 1);
    CMD4(CCC_Integer, "r1p_shadow_live", &ps_r1p_shadow_live, 0, 1);
    CMD4(CCC_Integer, "r1p_world_lights", &ps_r1p_world_lights, 0, 1);
#if defined(USE_VK)
    CMD4(CCC_DebugInteger, "r1_spot_models", &ps_r1_spot_models, 0, 1);
    CMD4(CCC_DebugInteger, "r1_spot_merge", &ps_r1_spot_merge, 0, 1);
    CMD4(CCC_DebugInteger, "r1_light_cull", &ps_r1_light_cull, 0, 1);
#endif
    CMD4(CCC_Integer, "r1_grass_lamps", &ps_r1_grass_lamps, 0, 4);
    CMD4(CCC_Integer, "r1p_torch_shadow", &ps_r1p_torch_shadow, 0, 1);
    CMD3(CCC_TokenOrNumber, "r1p_shadow_lamps", &ps_r1p_lamp_shadows, qr1p_lamp_shadows_token);
    CMD3(CCC_TokenOrNumber, "r1p_lamps", &ps_r1p_lamps, qr1p_lamps_token);
    CMD4(CCC_Integer, "r1p_lamp_cut", &ps_r1p_lamp_cut, 0, 1);
    CMD4(CCC_DebugInteger, "r1p_lamps_merge", &ps_r1p_lamps_merge, 0, 1);
    CMD4(CCC_Integer, "r1p_lamp_walls", &ps_r1p_lamp_walls, 0, 1);
    CMD3(CCC_TokenOrNumber, "r1p_parallax", &ps_r1p_parallax, qr1p_parallax_token);
    CMD4(CCC_Integer, "r1p_wet", &ps_r1p_wet, 0, 2);
    CMD4(CCC_Float, "r1p_wet_dist", &ps_r1p_wet_dist, 10.f, 100.f);
    CMD4(CCC_Integer, "r1p_refl_world", &ps_r1p_refl_world, 0, 2);
    CMD4(CCC_Float, "r1p_refl_dist", &ps_r1p_refl_dist, 100.f, 300.f);
    CMD4(CCC_Float, "r1p_obj_light", &ps_r1p_obj_light, 0.f, 1.f);
    CMD4(CCC_Float, "r1p_shafts_power", &ps_r1p_shafts_power, 0.f, 4.f);
    CMD4(CCC_Float, "r1p_ao", &ps_r1p_ao, 0.f, 1.f);
    CMD4(CCC_Float, "r1p_refl_power", &ps_r1p_refl_power, 0.1f, 1.f);
    CMD4(CCC_DebugInteger, "r1p_shore_map", &ps_r1p_shore_map, 0, 1);
    CMD4(CCC_Float, "r1p_water_shore", &ps_r1p_water_shore, 0.f, 1.f);
    CMD4(CCC_IntegerOrToken, "r_ssr_mode", &ps_r_ssr_mode, 2, qr_ssr_mode_token); // в опциях -- галочка
    CMD4(CCC_Integer, "r1_shadows", &ps_r1_shadows, 0, 1);
    CMD4(CCC_DebugInteger, "r1_distort_rg", &ps_r1_distort_rg, 0, 1); // со следующего vid_restart
    CMD4(CCC_DebugInteger, "r1_sky_last", &ps_r1_sky_last, 0, 1);
    CMD4(CCC_DebugInteger, "r__solid_first", &ps_r__solid_first, 0, 1);
    CMD4(CCC_DebugInteger, "r__part_planes", &ps_r__part_planes, 0, 1);
    CMD4(CCC_DebugInteger, "r2_lamp_cull", &ps_r2_lamp_cull, 0, 1);
    CMD4(CCC_Integer, "r2_foliage_soft", &g_vk_foliage_soft, 0, 1); // листва и трава без анизотропии
    CMD4(CCC_DebugInteger, "r2_distort_local", &ps_r2_distort_local, 0, 1);
    CMD4(CCC_Integer, "r2_bloom_half", &ps_r2_bloom_half, 0, 1);
    CMD4(CCC_DebugInteger, "r2_lamp_frame", &ps_r2_lamp_frame, 0, 1);
    CMD4(CCC_DebugInteger, "r2_lamp_fast", &ps_r2_lamp_fast, 0, 1);
    CMD4(CCC_DebugInteger, "r1_solid", &g_vk_r1_solid, 0, 1);
    CMD4(CCC_DebugInteger, "r1p_refl_lite", &g_vk_r1_lite, 0, 1);
    CMD4(CCC_DebugInteger, "r1p_hints", &g_vk_r1p_hints_on, 0, 1);
    CMD4(CCC_DebugInteger, "r1_fog_known", &g_vk_r1_fog, 0, 1);
    CMD4(CCC_DebugInteger, "r1_ros_debug", &ps_r1_ros_debug, 0, 1);
    CMD4(CCC_DebugInteger, "r1_proj_debug", &ps_r1_proj_debug, 0, 7);
    CMD4(CCC_DebugInteger, "r__part_bake", &ps_r__part_bake, 0, 1);
    CMD4(CCC_DebugInteger, "r__part_fold", &ps_r__part_fold, 0, 1);
    CMD4(CCC_DebugInteger, "r1_heat_local", &ps_r1_heat_local, 0, 1);
    CMD4(CCC_DebugInteger, "r1_distort", &ps_r1_distort, 0, 1);
    CMD4(CCC_Integer, "vb_split", &ps_r1_vbsplit, 0, 1);
    CMD4(CCC_Integer, "r1_meshopt", &ps_r1_meshopt, 0, 1);
    CMD4(CCC_Integer, "r1_fp16", &ps_r1_fp16, 0, 1);
    CMD4(CCC_Integer, "r2_fp16", &ps_r2_fp16, 0, 1);
    CMD4(CCC_DebugInteger, "r2_mt_lights", &g_vk_mt_lights, 0, R__NUM_PARALLEL_CONTEXTS); // тени пакета источников на рабочих потоках (вторичные буферы)
    CMD4(CCC_Integer, "vk_present_sharpen", &g_vk_present_sharpen, 0, 1); // резкость, когда кадр меньше панели
    CMD4(CCC_DebugInteger, "vk_lite_rate", &g_vk_lite_rate, 0, 2); // «Для слабых»: 0 -- 1x1, 1 -- 2x1, 2 -- 2x2
    // Значения цели по имени: vk_probe <имя> или vk_probe list <подстрока>.
    class CCC_VkProbe final : public IConsole_Command
    {
    public:
        CCC_VkProbe(pcstr N) : IConsole_Command(N) { bLowerCaseArgs = false; }
        void Execute(pcstr args) override { vk_backend_probe(args); }
    };
    CMD1(CCC_VkProbe, "vk_probe");
#endif
    CMD4(CCC_Integer, "rs_skeleton_update", &psSkeletonUpdate, 2, 128);
#ifndef MASTER_GOLD
    CMD1(CCC_DumpResources, "dump_resources");
    CMD1(CCC_MotionsStat, "stat_motions");
    CMD1(CCC_TexturesStat, "stat_textures");
#endif

    CMD4(CCC_Float, "r__dtex_range", &r__dtex_range, 5, 175);

    // Common
    CMD1(CCC_Screenshot, "screenshot");

#ifdef DEBUG
#if RENDER != R_R1
    CMD1(CCC_BuildSSA, "build_ssa");
#endif
    CMD4(CCC_Integer, "r__lsleep_frames", &ps_r__LightSleepFrames, 4, 30);
    CMD4(CCC_Float, "r__ssa_glod_start", &ps_r__GLOD_ssa_start, 128, 512);
    CMD4(CCC_Float, "r__ssa_glod_end", &ps_r__GLOD_ssa_end, 16, 96);
    CMD4(CCC_Float, "r__wallmark_shift_pp", &ps_r__WallmarkSHIFT, 0.0f, 1.f);
    CMD4(CCC_Float, "r__wallmark_shift_v", &ps_r__WallmarkSHIFT_V, 0.0f, 1.f);
    CMD1(CCC_ModelPoolStat, "stat_models");
#endif // DEBUG
    CMD4(CCC_Float, "r__wallmark_ttl", &ps_r__WallmarkTTL, 1.0f, 10.f * 60.f);

    CMD4(CCC_Integer, "r__supersample", &ps_r__Supersample, 1, 8);

    CMD4(CCC_Float, "r__geometry_lod", &ps_r__LOD, 0.1f, 2.f);
    //CMD4(CCC_Float, "r__geometry_lod_pow", &ps_r__LOD_Power, 0, 2);

    CMD4(CCC_Float, "r__detail_density", &ps_current_detail_density/*&ps_r__Detail_density*/, 0.1f, 0.99f);
    CMD4(CCC_detail_radius, "r__detail_radius", &ps_r__detail_radius, 49, 300);
    CMD4(CCC_Float, "r__detail_height", &ps_r__Detail_height, 1, 2);

#ifdef DEBUG
    CMD4(CCC_Float, "r__detail_l_ambient", &ps_r__Detail_l_ambient, .5f, .95f);
    CMD4(CCC_Float, "r__detail_l_aniso", &ps_r__Detail_l_aniso, .1f, .5f);
#endif // DEBUG

    CMD3(CCC_Mask, "r__actor_shadow", &ps_r__common_flags, RFLAG_ACTOR_SHADOW);

    CMD2(CCC_tf_Aniso, "r__tf_aniso", &ps_r__tf_Anisotropic); // {1..16}
    CMD2(CCC_tf_MipBias, "r1_tf_mipbias", &ps_r__tf_Mipbias); // {-3 +3}
    CMD2(CCC_tf_MipBias, "r2_tf_mipbias", &ps_r__tf_Mipbias); // {-3 +3}

    CMD4(CCC_Integer, "r__clear_models_on_unload", &ps_r__clear_models_on_unload, 0, 1); // Alundaio

    // R1
    CMD4(CCC_Float, "r1_ssa_lod_a", &ps_r1_ssaLOD_A, 16, 96);
    CMD4(CCC_Float, "r1_ssa_lod_b", &ps_r1_ssaLOD_B, 16, 64);
    CMD4(CCC_Float, "r1_lmodel_lerp", &ps_r1_lmodel_lerp, 0, 0.333f);
    CMD3(CCC_Mask, "r1_dlights", &ps_r1_flags, R1FLAG_DLIGHTS);
    CMD4(CCC_Float, "r1_dlights_clip", &ps_r1_dlights_clip, 10.f, 150.f);
#if defined(XR_PLATFORM_ANDROID)
#ifdef USE_VK
#endif
    CMD4(CCC_Integer, "r1_dlight_scissor", &ps_r1_dlight_scissor, 0, 2);
#endif
    CMD4(CCC_Float, "r1_pps_u", &ps_r1_pps_u, -1.f, +1.f);
    CMD4(CCC_Float, "r1_pps_v", &ps_r1_pps_v, -1.f, +1.f);
    CMD4(CCC_Integer, "r1_force_geomx", &ps_r1_force_geomx, 0, 1);

    // R1-specific
    CMD4(CCC_Integer, "r1_glows_per_frame", &ps_r1_GlowsPerFrame, 2, 32);
    CMD3(CCC_Mask, "r1_detail_textures", &ps_r2_ls_flags, R1FLAG_DETAIL_TEXTURES);

    CMD4(CCC_Float, "r1_fog_luminance", &ps_r1_fog_luminance, 0.2f, 5.f);

    // Software Skinning
    // 0 - disabled (renderer can override)
    // 1 - enabled
    // 2 - forced hardware skinning (renderer can not override)
    CMD4(CCC_Integer, "r1_software_skinning", &ps_r1_SoftwareSkinning, 0, 2);

    CMD3(CCC_Mask, "r1_ffp", &ps_r1_flags, R1FLAG_FFP);
    CMD3(CCC_Mask, "r1_ffp_lightmaps", &ps_r1_flags, R1FLAG_FFP_LIGHTMAPS);

    // R2
    CMD4(CCC_Float, "r2_ssa_lod_a", &ps_r2_ssaLOD_A, 16, 96);
    CMD4(CCC_Float, "r2_ssa_lod_b", &ps_r2_ssaLOD_B, 32, 64);

    // R2-specific
    CMD2(CCC_R2GM, "r2em", &ps_r2_gmaterial);
    CMD3(CCC_Mask, "r2_tonemap", &ps_r2_ls_flags, R2FLAG_TONEMAP);
    CMD4(CCC_Integer, "r2_phase_profile", &ps_r2_phase_profile, 0, 3);
    CMD4(CCC_Integer, "r2_sun_cascade_period", &ps_r2_sun_cascade_period, 1, 4);
    CMD4(CCC_Integer, "r2_sun_cascade_window", &ps_r2_sun_cascade_window, 1, 4);
    CMD3(CCC_Token, "r__upscale", &ps_r_upscale, qr_upscale_token);
    CMD4(CCC_Integer, "r__upscale_sharp", &ps_r_upscale_sharp, 0, 100);
    // 0 -- дальние зоны разом раз в 3 кадра; 1 -- порознь и по движению
    CMD4(CCC_Integer, "r2_sun_smart", &ps_r2_sun_smart, 0, 1);
#if defined(USE_VK)
    CMD4(CCC_DebugInteger, "r2_lamps_onepass", &ps_r2_lamp_onepass, 0, 1); // не сохраняется
    CMD4(CCC_DebugInteger, "r2_sky_far", &g_vk_sky_far, 0, 1); // не сохраняется
#endif
    CMD4(CCC_Integer, "r2_sun_direct", &ps_r2_sun_direct, 0, 1);
    CMD4(CCC_Float, "r__render_scale", &ps_r__render_scale, 0.4f, 1.0f);
    CMD4(CCC_Integer, "r2_extra_passes", &ps_r2_extra_passes, 0, 400);
    CMD4(CCC_Integer, "r2_extra_progs", &ps_r2_extra_progs, 0, 2000);
    CMD4(CCC_Integer, "r2_extra_uniforms", &ps_r2_extra_uniforms, 0, 100000);
    CMD4(CCC_Float, "r2_tonemap_middlegray", &ps_r2_tonemap_middlegray, 0.0f, 2.0f);
    CMD4(CCC_Float, "r2_tonemap_adaptation", &ps_r2_tonemap_adaptation, 0.01f, 10.0f);
    CMD4(CCC_Float, "r2_tonemap_lowlum", &ps_r2_tonemap_low_lum, 0.0001f, 1.0f);
    CMD4(CCC_Float, "r2_tonemap_amount", &ps_r2_tonemap_amount, 0.0000f, 1.0f);
    CMD4(CCC_Float, "r2_ls_bloom_kernel_scale", &ps_r2_ls_bloom_kernel_scale, 0.5f, 2.f);
    CMD4(CCC_Float, "r2_ls_bloom_kernel_g", &ps_r2_ls_bloom_kernel_g, 1.f, 7.f);
    CMD4(CCC_Float, "r2_ls_bloom_kernel_b", &ps_r2_ls_bloom_kernel_b, 0.01f, 1.f);
    CMD4(CCC_Float, "r2_ls_bloom_threshold", &ps_r2_ls_bloom_threshold, 0.f, 1.f);
    CMD4(CCC_Float, "r2_ls_bloom_speed", &ps_r2_ls_bloom_speed, 0.f, 100.f);
    CMD3(CCC_Mask, "r2_ls_bloom_fast", &ps_r2_ls_flags, R2FLAG_FASTBLOOM);
    CMD4(CCC_Float, "r2_ls_dsm_kernel", &ps_r2_ls_dsm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_psm_kernel", &ps_r2_ls_psm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_ssm_kernel", &ps_r2_ls_ssm_kernel, .1f, 3.f);
    CMD4(CCC_Float, "r2_ls_squality", &ps_r2_ls_squality, .5f, 1.f);

    CMD3(CCC_Mask, "r2_zfill", &ps_r2_ls_flags, R2FLAG_ZFILL);
    CMD4(CCC_Float, "r2_zfill_depth", &ps_r2_zfill, .001f, .5f);
    CMD3(CCC_Mask, "r2_allow_r1_lights", &ps_r2_ls_flags, R2FLAG_R1LIGHTS);

    //- Mad Max
    CMD4(CCC_Float, "r2_gloss_factor", &ps_r2_gloss_factor, .0f, 10.f);
//- Mad Max

#ifdef DEBUG
    CMD3(CCC_Mask, "r2_use_nvdbt", &ps_r2_ls_flags, R2FLAG_USE_NVDBT);
    CMD3(CCC_Mask, "r2_mt", &ps_r2_ls_flags, R2FLAG_EXP_MT_CALC);
#endif // DEBUG

    CMD3(CCC_Mask, "r2_sun", &ps_r2_ls_flags, R2FLAG_SUN);
#if defined(XR_PLATFORM_ANDROID)
    // «Тень от травы» (24.10): своя переменная r__grass_shadow, по умолчанию включена (где есть тени солнца). Прежний
    // r2_sun_details (флажок ТЧ в расширенных настройках) -- её второе имя: в user.ltx у всех лежит «off» по старому
    // умолчанию, поэтому при загрузке конфига он не действует и сам не сохраняется.
    class CCC_GrassShadowAlias final : public CCC_Integer
    {
    public:
        CCC_GrassShadowAlias(pcstr name, int* value) : CCC_Integer(name, value, 0, 1) {}
        void Execute(pcstr args) override
        {
            if (g_console_cfg_loading)
                return;
            if (!xr_strcmp(args, "on"))
                *value = 1;
            else if (!xr_strcmp(args, "off"))
                *value = 0;
            else
                CCC_Integer::Execute(args);
        }
        void GetStatus(TStatus& S) override { xr_strcpy(S, *value ? "on" : "off"); }
        void Save(IWriter*) override {}
    };
    CMD4(CCC_Integer, "r__grass_shadow", &ps_r__grass_shadow, 0, 1);
    CMD2(CCC_GrassShadowAlias, "r2_sun_details", &ps_r__grass_shadow);
#else
    CMD3(CCC_Mask, "r2_sun_details", &ps_r2_ls_flags, R2FLAG_SUN_DETAILS);
#endif
    CMD3(CCC_Mask, "r2_sun_focus", &ps_r2_ls_flags, R2FLAG_SUN_FOCUS);
    //CMD3(CCC_Mask, "r2_sun_static", &ps_r2_ls_flags, R2FLAG_SUN_STATIC);
    //CMD3(CCC_Mask, "r2_exp_splitscene", &ps_r2_ls_flags, R2FLAG_EXP_SPLIT_SCENE);
    //CMD3(CCC_Mask, "r2_exp_donttest_uns", &ps_r2_ls_flags, R2FLAG_EXP_DONT_TEST_UNSHADOWED);
    CMD3(CCC_Mask, "r2_exp_donttest_shad", &ps_r2_ls_flags, R2FLAG_EXP_DONT_TEST_SHADOWED);

    CMD3(CCC_Mask, "r2_sun_tsm", &ps_r2_ls_flags, R2FLAG_SUN_TSM);
    CMD4(CCC_Float, "r2_sun_tsm_proj", &ps_r2_sun_tsm_projection, .001f, 0.8f);
    CMD4(CCC_Float, "r2_sun_tsm_bias", &ps_r2_sun_tsm_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_near", &ps_r2_sun_near, 1.f, 150.f); //AVO: extended from 50.f to 150.f
#if RENDER != R_R1
    CMD4(CCC_Float, "r2_sun_far", &ps_r2_sun_far, 51.f, 180.f);
#endif
    CMD4(CCC_Float, "r2_sun_near_border", &ps_r2_sun_near_border, .5f, 1.0f);
    CMD4(CCC_Float, "r2_sun_depth_far_scale", &ps_r2_sun_depth_far_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_sun_depth_far_bias", &ps_r2_sun_depth_far_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_depth_near_scale", &ps_r2_sun_depth_near_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_sun_depth_near_bias", &ps_r2_sun_depth_near_bias, -0.5, +0.5);
    CMD4(CCC_Float, "r2_sun_lumscale", &ps_r2_sun_lumscale, -1.0, +3.0);
    CMD4(CCC_Float, "r2_sun_lumscale_hemi", &ps_r2_sun_lumscale_hemi, 0.0, +3.0);
    CMD4(CCC_Float, "r2_sun_lumscale_amb", &ps_r2_sun_lumscale_amb, 0.0, +3.0);

    CMD3(CCC_Mask, "r2_aa", &ps_r2_ls_flags, R2FLAG_AA);
    CMD4(CCC_Float, "r2_aa_kernel", &ps_r2_aa_kernel, 0.3f, 0.7f);
    CMD4(CCC_Float, "r2_mblur", &ps_r2_mblur, 0.0f, 1.0f);

    CMD3(CCC_Mask, "r2_gi", &ps_r2_ls_flags, R2FLAG_GI);
    CMD4(CCC_Float, "r2_gi_clip", &ps_r2_GI_clip, EPS, 0.1f);
    CMD4(CCC_Integer, "r2_gi_depth", &ps_r2_GI_depth, 1, 5);
    CMD4(CCC_Integer, "r2_gi_photons", &ps_r2_GI_photons, 8, 256);
    CMD4(CCC_Float, "r2_gi_refl", &ps_r2_GI_refl, EPS_L, 0.99f);

    CMD4(CCC_Integer, "r2_wait_sleep", &ps_r2_wait_sleep, 0, 1);
    CMD4(CCC_Integer, "r2_wait_timeout", &ps_r2_wait_timeout, 100, 1000);
#if defined(XR_PLATFORM_ANDROID)
    CMD4(CCC_Integer, "r2_wait_gpu", &ps_r2_wait_gpu, 0, 1);
#endif

#ifndef MASTER_GOLD
    CMD4(CCC_Integer, "r2_dhemi_count", &ps_r2_dhemi_count, 4, 25);
    CMD4(CCC_Float, "r2_dhemi_sky_scale", &ps_r2_dhemi_sky_scale, 0.0f, 100.f);
    CMD4(CCC_Float, "r2_dhemi_light_scale", &ps_r2_dhemi_light_scale, 0, 100.f);
    CMD4(CCC_Float, "r2_dhemi_light_flow", &ps_r2_dhemi_light_flow, 0, 1.f);
    CMD4(CCC_Float, "r2_dhemi_smooth", &ps_r2_lt_smooth, 0.f, 10.f);
    CMD3(CCC_Mask, "rs_hom_depth_draw", &ps_r2_ls_flags_ext, R_FLAGEXT_HOM_DEPTH_DRAW);
    CMD3(CCC_Mask, "r2_shadow_cascede_zcul", &ps_r2_ls_flags_ext, R2FLAGEXT_SUN_ZCULLING);
    CMD3(CCC_Mask, "r2_shadow_cascede_old", &ps_r2_ls_flags_ext, R2FLAGEXT_SUN_OLD);

#endif // DEBUG

    CMD4(CCC_Float, "r2_ls_depth_scale", &ps_r2_ls_depth_scale, 0.5, 1.5);
    CMD4(CCC_Float, "r2_ls_depth_bias", &ps_r2_ls_depth_bias, -0.5, +0.5);

    CMD4(CCC_Float, "r2_parallax_h", &ps_r2_df_parallax_h, .0f, .5f);
    //  CMD4(CCC_Float,     "r2_parallax_range",    &ps_r2_df_parallax_range,   5.0f,   175.0f  );

    CMD4(CCC_Float, "r2_slight_fade", &ps_r2_slight_fade, .2f, 1.f);
    CMD3(CCC_Token, "r2_smap_size", &ps_r2_smapsize, qsmapsize_token);

    Fvector tw_min, tw_max;
    tw_min.set(0, 0, 0);
    tw_max.set(1, 1, 1);
    CMD4(CCC_Vector3, "r2_aa_break", &ps_r2_aa_barier, tw_min, tw_max);

    tw_min.set(0, 0, 0);
    tw_max.set(1, 1, 1);
    CMD4(CCC_Vector3, "r2_aa_weight", &ps_r2_aa_weight, tw_min, tw_max);

    // Igor: Depth of field
    tw_min.set(-10000, -10000, 0);
    tw_max.set(10000, 10000, 10000);
    CMD4(CCC_Dof, "r2_dof", &ps_r2_dof, tw_min, tw_max);
    CMD4(CCC_DofNear, "r2_dof_near", &ps_r2_dof.x, tw_min.x, tw_max.x);
    CMD4(CCC_DofFocus, "r2_dof_focus", &ps_r2_dof.y, tw_min.y, tw_max.y);
    CMD4(CCC_DofFar, "r2_dof_far", &ps_r2_dof.z, tw_min.z, tw_max.z);

    CMD4(CCC_Float, "r2_dof_kernel", &ps_r2_dof_kernel_size, .0f, 10.f);
    CMD4(CCC_Float, "r2_dof_sky", &ps_r2_dof_sky, -10000.f, 10000.f);
    CMD3(CCC_Mask, "r2_dof_enable", &ps_r2_ls_flags, R2FLAG_DOF);

    //float ps_r2_dof_near = 0.f; // 0.f
    //float ps_r2_dof_focus = 1.4f; // 1.4f

    CMD3(CCC_Mask, "r2_volumetric_lights", &ps_r2_ls_flags, R2FLAG_VOLUMETRIC_LIGHTS);
    //CMD3(CCC_Mask, "r2_sun_shafts", &ps_r2_ls_flags, R2FLAG_SUN_SHAFTS);
    CMD3(CCC_Token, "r2_sun_shafts", &ps_r_sun_shafts, qsun_shafts_token);
    CMD3(CCC_SSAO_Mode, "r2_ssao_mode", &ps_r_ssao_mode, qssao_mode_token);
    CMD3(CCC_SSAO_Level, "r2_ssao", &ps_r_ssao, qssao_token);
    CMD3(CCC_Mask, "r2_ssao_blur", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_BLUR); // Need restart
    CMD3(CCC_Mask, "r2_ssao_opt_data", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_OPT_DATA); // Need restart
    CMD3(CCC_Mask, "r2_ssao_half_data", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HALF_DATA); // Need restart
    CMD3(CCC_Mask, "r2_ssao_hbao", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HBAO); // Need restart
    CMD3(CCC_Mask, "r2_ssao_hdao", &ps_r2_ls_flags_ext, R2FLAGEXT_SSAO_HDAO); // Need restart
    CMD3(CCC_Mask, "r4_enable_tessellation", &ps_r2_ls_flags_ext, R2FLAGEXT_ENABLE_TESSELLATION); // Need restart
    CMD3(CCC_Mask, "r4_wireframe", &ps_r2_ls_flags_ext, R2FLAGEXT_WIREFRAME); // Need restart
    CMD3(CCC_Mask, "r2_steep_parallax", &ps_r2_ls_flags, R2FLAG_STEEP_PARALLAX);
    CMD3(CCC_Mask, "r2_detail_bump", &ps_r2_ls_flags, R2FLAG_DETAIL_BUMP);

    CMD3(CCC_Token, "r2_sun_quality", &ps_r_sun_quality, qsun_quality_token);

    //Igor: need restart
    CMD3(CCC_Mask, "r2_soft_water", &ps_r2_ls_flags, R2FLAG_SOFT_WATER);
    CMD3(CCC_Mask, "r2_soft_particles", &ps_r2_ls_flags, R2FLAG_SOFT_PARTICLES);

    CMD3(CCC_Token, "r3_water_refl", &ps_r_water_reflection, qwater_reflection_quality_token);
    CMD3(CCC_Mask, "r3_water_refl_half_depth", &ps_r2_ls_flags_ext, R3FLAGEXT_SSR_HALF_DEPTH);
    CMD3(CCC_Mask, "r3_water_refl_jitter", &ps_r2_ls_flags_ext, R3FLAGEXT_SSR_JITTER);

    //CMD3(CCC_Mask, "r3_msaa", &ps_r2_ls_flags, R3FLAG_MSAA);
    CMD3(CCC_Token, "r3_msaa", &ps_r3_msaa, qmsaa_token);
    //CMD3(CCC_Mask, "r3_msaa_hybrid", &ps_r2_ls_flags, R3FLAG_MSAA_HYBRID);
    //CMD3(CCC_Mask, "r3_msaa_opt", &ps_r2_ls_flags, R3FLAG_MSAA_OPT);
    CMD3(CCC_Mask, "r3_gbuffer_opt", &ps_r2_ls_flags, R3FLAG_GBUFFER_OPT);
    CMD3(CCC_Mask, "r3_use_dx10_1", &ps_r2_ls_flags, (u32)R3FLAG_USE_DX10_1);
    //CMD3(CCC_Mask, "r3_msaa_alphatest", &ps_r2_ls_flags, (u32)R3FLAG_MSAA_ALPHATEST);
    CMD3(CCC_Token, "r3_msaa_alphatest", &ps_r3_msaa_atest, qmsaa__atest_token);
    CMD3(CCC_Token, "r3_minmax_sm", &ps_r3_minmax_sm, qminmax_sm_token);

//  Allow real-time fog config reload
#if (RENDER == R_R3) || (RENDER == R_R4)
#   ifndef MASTER_GOLD
    CMD1(CCC_Fog_Reload, "r3_fog_reload");
#   endif
#endif // (RENDER == R_R3) || (RENDER == R_R4)

    CMD3(CCC_Mask, "r3_dynamic_wet_surfaces", &ps_r2_ls_flags, R3FLAG_DYN_WET_SURF);
    CMD4(CCC_Float, "r3_dynamic_wet_surfaces_near", &ps_r3_dyn_wet_surf_near, 5, 70);
    CMD4(CCC_Float, "r3_dynamic_wet_surfaces_far", &ps_r3_dyn_wet_surf_far, 20, 100);
    CMD4(CCC_Integer, "r3_dynamic_wet_surfaces_sm_res", &ps_r3_dyn_wet_surf_sm_res, 64, 2048);

    CMD3(CCC_Mask, "r3_volumetric_smoke", &ps_r2_ls_flags, R3FLAG_VOLUMETRIC_SMOKE);
    CMD1(CCC_memory_stats, "render_memory_stats");

    //CMD3(CCC_Mask, "r2_sun_ignore_portals", &ps_r2_ls_flags, R2FLAG_SUN_IGNORE_PORTALS);

    CMD4(CCC_Integer, "r2_mt_calculate",    &ps_r2_mt_calculate, 0, 1);
    CMD4(CCC_Integer, "r2_mt_sun",          &ps_r2_mt_sun,       0, 1);
#if RENDER == R_R4
    CMD4(CCC_Integer, "r2_mt_render",       &ps_r2_mt_render,    0, 1);
#endif
}
} // namespace xray::render::RENDER_NAMESPACE
