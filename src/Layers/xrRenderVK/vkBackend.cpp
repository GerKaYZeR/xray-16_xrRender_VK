#include "stdafx.h"
#pragma hdrstop

#include "vkBackend.h"
#include "xrCore/Threading/TaskManager.hpp"
#include "vkState.h"
#include "vkTextureUtils.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/AndroidOverride.h"
#include "xrEngine/PerfReport.h"
#endif

#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <thread>

namespace xray::render::RENDER_NAMESPACE
{
int g_vk_trace = 0;
int g_vk_profile = 0;
// Просьба из консоли (vk_profile): 0 -- нет, 1 -- подробный замер короткими окнами (90 кадров раз в 3600: журнал для
// оптимизации почти без потери FPS -- сплошной замер съедал около 20% кадра, 24.10), 2 -- сплошной. g_vk_profile --
// то, что действует в этом кадре (vkHW.cpp).
int g_vk_profile_req = 0;
int g_vk_prerotate = 1;
int g_vk_direct = 1;
int g_vk_scene_depth_store = 0; // опыт: 1 -- глубина мира выгружается в память (нужна, только если проход мира разорвётся)
int g_vk_direct_scene = 1; // R1: мир кадра без пост-обработки -- прямо в картинку экрана
// Мобильные текстуры: BC1 (и BC2/BC3 с ровной альфой в блоке) на чипах без BC -- в ASTC 4x4 тем же блоком, без
// перекодирования (8 бит на пиксель вместо 32 у распаковки в RGBA8). 0 -- выключено (распаковка, как раньше).
// 6.11: по умолчанию ВЫКЛЮЧЕНО -- у части игроков (Mali) перевод BC -> ASTC давал белые текстуры. 1 -- включить (vk_astc 1):
// перевод при загрузке и фоновая перепаковка архивов (vk_astc_repack_start проверяет это же значение).
int g_vk_astc = 1; // 7.11: снова включено по просьбе пользователя (Pixel 7: 3 ГБ RGBA8, нехватка памяти, фризы до 7 с); vk_astc_on 0 выключает

// Результаты последних vkAcquireNextImageKHR / vkQueuePresentKHR и счётчики (vk_backend_output_diag).
static std::atomic<int> g_diag_acquire_last{ 0 }, g_diag_present_last{ 0 };
static std::atomic<u32> g_diag_acquire_sub{ 0 }, g_diag_present_sub{ 0 }, g_diag_lost{ 0 }, g_diag_presented{ 0 };
static void vk_diag_acquire(VkResult r)
{
    g_diag_acquire_last = int(r);
    if (r == VK_SUBOPTIMAL_KHR)
        ++g_diag_acquire_sub;
    else if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR)
        ++g_diag_lost;
}
static void vk_diag_present(VkResult r)
{
    g_diag_present_last = int(r);
    if (r == VK_SUBOPTIMAL_KHR)
        ++g_diag_present_sub;
    else if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR)
        ++g_diag_lost;
    else if (r == VK_SUCCESS)
        ++g_diag_presented;
}
int g_vk_bc_decode = 0; // 1 -- BC на процессоре для всех текстур, 2 -- для небольших (проверка пути для чипов без BC)
// Текстуры без предзагрузки (CResourceManager::DeferredUpload): 0 -- грузить все сразу, 1 -- только при первом
// использовании, 2 -- так на чипах без BC (Mali) и при vk_bc_decode 1.
int g_vk_lazy_textures = 2;
// Бюджет видеопамяти, МБ (0 -- без него): MIUI закрывает игру, занявшую больше 1,5 ГБ видеопамяти (Poco X4 GT, Mali:
// 3 ГБ распакованных текстур в Зове Припяти, 24.10). Выше бюджета давно не показанные текстуры выгружаются.
int g_vk_tex_budget_mb = 1200;
// Сколько миллисекунд за кадр можно тратить на загрузку текстур при ленивой загрузке (0 -- без ограничения).
int g_vk_tex_load_ms = 30;
// 7.11: серые заглушки и уменьшенные копии вместо текстуры (отложенная загрузка, vk_defer_load) по умолчанию ВЫКЛЮЧЕНЫ: игрок не
// должен видеть серое. Текстура грузится сразу (готовую на рабочем потоке берём, не готовую -- ждём недолго). 1 -- прежний режим.
int g_vk_tex_defer = 1; // 7.11 (вечер): короткая отложенная загрузка + упреждающая подготовка; 0 -- грузить в кадре сразу (рывки)
int g_vk_tex_preview = 0; // уменьшенные копии («мыло») вместо серого -- по умолчанию выключены
int g_vk_tex_lite = 1; // 11.11: вместо серой заглушки -- маленькая копия из кэша в ОЗУ (до 64 px), полная подгружается следом; 0 -- серая
static u64 g_spike_present_ticks = 0, g_spike_acquire_ticks = 0, g_spike_submit_ticks = 0; // разбор рывка: куски последнего кадра
int g_vk_precache_far = 90; // м: дальность прогрева при ленивых текстурах
int g_vk_evict_mb = 600; // свободно меньше -- давно не нужные текстуры выгружаются (CTexture::vk_evict_unused)
// Вершины в форматах SCALED (UBYTE4, SHORT2, SHORT4 -- координаты текстур уровня и моделей, индексы костей): 0 -- переводить
// во float, только если чип их не читает, 1 -- всегда (проверка пути на любом чипе), 2 -- никогда.
int g_vk_vertex_convert = 0;
int g_vk_depth_clip = 1; // 0 -- не включать VK_EXT_depth_clip_control (проверка пути Mali), читается при создании устройства
bool g_vk_capture_pending = false;
// Гамма, яркость, контраст и баланс из настроек (CGammaControl::Update):
// 1/гамма, контраст/2, яркость/2, -, баланс r, g, b, -. По умолчанию -- без изменений.
float g_vk_gamma[8] = { 1.f, 0.5f, 0.5f, 0.f, 1.f, 1.f, 1.f, 1.f };
// Переменная частота закраски по содержимому (VRS): 0 -- выключена.
// «Для слабых устройств»: геометрия мира закрашивается блоками 2x1 (1) или 2x2 (2). Решение 4.10: допустимая уступка
// качеству только в этом режиме. g_vk_lite_on выставляет R1 при выборе режима.
int g_vk_present_sharpen = 1; // резкость при растяжении кадра на панель (vk_present_sharpen)
int g_vk_lite_rate = 0; // опыт: без выигрыша на Adreno 810 (кадр не упирается в закраску), по умолчанию выкл.
int g_vk_lite_on = 0;
// Тени пакета локальных источников -- во вторичных буферах на рабочих потоках (r2_R_lights.cpp, 29.10).
// Значение -- сколько источников пишется разом (не больше параллельных контекстов); 0 -- прежний путь: всё пишет
// поток кадра.
int g_vk_mt_lights = R__NUM_PARALLEL_CONTEXTS;
int g_vk_qscan = 0; // опыт: 1 -- старый обход всей таблицы запросов при сбросе половины пула
int g_vk_vrs = 0; // по умолчанию выключено: крупные блоки закраски видны как «пиксели»
// Порог разницы яркости соседних пикселей готового кадра (0..1), ниже которого
// блок 2x2 закрашивается одним запуском шейдера.
float g_vk_vrs_threshold = 0.06f;
// Отладочные опыты для замеров (vk_exp), картинку не берегут: 1 -- цвет без
// загрузки, 2 -- глубина без загрузки, 4 -- глубина без выгрузки, 8 -- без
// отрисовок, 16 -- ножницы 1x1 (только вершины), 32 -- проход на отрисовку,
// 64 -- считать запуски фрагментного шейдера, 128 -- считать фрагменты.
// Слияние проходов по подмножеству целей (0 -- выкл., для сравнения). С 10.11 включено: на Mali каждая лишняя
// загрузка и выгрузка глубины полноэкранного прохода стоит ~0,5 мс (ТЧ R2, Poco X4 GT: видеочип 14,x -> 12,6 мс).
int g_vk_merge = 1;
// Отложенная очистка одного цвета, вытесненная другой очисткой, исполняется проходом без глубины: глубину в нём
// никто не читает и не пишет, а её загрузка и выгрузка на плиточном чипе -- полный проход по памяти.
int g_vk_clear_nodepth = 1;
// Проход без глубины, когда она ему не нужна (0 -- выкл.). Движок привязывает буфер глубины почти к каждому
// проходу, в том числе к тем, где ни одна отрисовка её не проверяет и не пишет (пост-обработка, интерфейс).
// На плиточном чипе привязанная глубина -- это её загрузка в плитки и выгрузка обратно, ~0,5 мс на полноэкранный
// проход (Mali-G610). Бэкенд запоминает по каждому проходу кадра (цели + порядковый номер), нужна ли была глубина;
// если её долго никто не трогал, проход открывается без неё. Отрисовка, которой глубина всё же понадобилась,
// переоткрывает проход уже с глубиной (цвет при этом загружается из памяти) -- картинка не меняется никогда.
int g_vk_depth_elide = 1;
// Предсборка конвейеров (0 -- выкл.). Конвейер, собранный посреди игры, -- рывок кадра на 3-40 мс. Бэкенд ведёт
// список собранных конвейеров (имя программы, раскладка вершин, состояние) и хранит его рядом с кэшем конвейеров.
// Как только пара «программа + раскладка вершин» встретилась в кадре первый раз, остальные её конвейеры из списка
// (другие проходы, смешивание, глубина) собираются на рабочем потоке заранее.
int g_vk_pso_warm = 1;
int g_vk_exp = 0;
int g_vk_exp2 = 0; // опыт 4.10 (тайловый G-буфер): 1 -- к проходу G-буфера добавляется третье вложение (накопитель), чтобы увидеть, как растут плитки
static GLuint g_exp2_accum = 0;
string64 g_vk_skip = "-";
// Опыт: отсечение граней в проходах карты теней (0 -- как задано, 1 -- наоборот, 2 -- без отсечения).
int g_vk_smap_cull = 0;
int g_vk_proj_cull = 0; // опыт: отсечение в атласе проектора R1 ($user$projector): 1 -- обратное, 2 -- без отсечения

// Разбор рывков: что случилось за кадр (сбрасывается при выводе).
std::atomic<u32> g_vk_hitch_sets{}, g_vk_hitch_kept{}, g_vk_hitch_drops{}, g_vk_hitch_invalidations{};
std::atomic<u32> g_vk_hitch_pipelines{};
std::atomic<u32> g_vk_uploads{};
std::atomic<u64> g_vk_upload_bytes{}, g_vk_upload_ticks{};

namespace
{
constexpr u32 COLOR_SLOTS = 3;
constexpr VkDeviceSize UNIFORM_ARENA_SIZE = 2 * 1024 * 1024;
constexpr u32 POOL_SETS = 512;
// Запросов перекрытия за кадр -- сотни; у каждого кадра в полёте свой набор
// мест, иначе сброс затёр бы ответы, которые движок ещё не прочитал.
constexpr u32 QUERY_SLOTS = 2048;
// Ключ набора: программа, буфер констант, представления и сэмплеры.
constexpr size_t VK_SET_KEY_MAX = sizeof(GLuint) + sizeof(VkBuffer) +
    VK_MAX_TEXTURE_STAGES * (sizeof(VkImageView) + sizeof(VkSampler));

// Кусок памяти под константы кадра. Набор дескрипторов ссылается на буфер
// целиком, а место в нём задаётся динамическим смещением при привязке.
struct vk_arena
{
    VkBuffer buffer{};
    vk_allocation memory;
    VkDeviceSize used{};
};

// Всё, что живёт ровно один кадр и освобождается разом, когда кадр закончился.
struct vk_slot
{
    xr_vector<VkDescriptorPool> pools;
    size_t pool{};
    xr_vector<vk_arena> arenas;
    size_t arena{};
};

struct vk_pipeline_key
{
    GLuint program;
    GLuint declaration;
    u32 stride;
    u32 stride2;
    u32 topologyClass;
    VkFormat color[COLOR_SLOTS];
    VkFormat depth;
    u32 blendEnable;
    u32 srcBlend;
    u32 destBlend;
    u32 blendOp;
    u32 srcBlendAlpha;
    u32 destBlendAlpha;
    u32 blendOpAlpha;
    u32 colorMask;
    u32 shadingRate; // проход с картой частоты закраски
    u32 samples; // MSAA: сэмплов у вложений прохода
    u32 alphaToCoverage;
    u64 renderPass; // итоговый проход прямо в экран: обычный проход Vulkan, не динамический
    u32 offSlots;   // цели открытого прохода, в которые отрисовка не пишет (слияние проходов): маска записи 0
    u32 legacyState; // запасной путь (Vulkan 1.2): cull, обход, топология, глубина, трафарет; в пути 1.3 всегда 0
    u32 vertexFix; // целые форматы SCALED вершин переведены во float (чип их не читает, см. vertex_fix_of)
};

struct vk_pipeline_hash
{
    size_t operator()(const vk_pipeline_key& key) const
    {
        const auto* bytes = reinterpret_cast<const u8*>(&key);
        u64 hash = 1469598103934665603ull;
        for (size_t i = 0; i < sizeof(key); ++i)
        {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
        return size_t(hash);
    }
};

struct vk_pipeline_equal
{
    bool operator()(const vk_pipeline_key& a, const vk_pipeline_key& b) const
    {
        return 0 == std::memcmp(&a, &b, sizeof(a));
    }
};

VkCompareOp compare_of(u32 func)
{
    switch (func)
    {
    case D3DCMP_NEVER: return VK_COMPARE_OP_NEVER;
    case D3DCMP_LESS: return VK_COMPARE_OP_LESS;
    case D3DCMP_EQUAL: return VK_COMPARE_OP_EQUAL;
    case D3DCMP_LESSEQUAL: return VK_COMPARE_OP_LESS_OR_EQUAL;
    case D3DCMP_GREATER: return VK_COMPARE_OP_GREATER;
    case D3DCMP_NOTEQUAL: return VK_COMPARE_OP_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL: return VK_COMPARE_OP_GREATER_OR_EQUAL;
    default: return VK_COMPARE_OP_ALWAYS;
    }
}

VkStencilOp stencil_of(u32 op)
{
    switch (op)
    {
    case D3DSTENCILOP_KEEP: return VK_STENCIL_OP_KEEP;
    case D3DSTENCILOP_ZERO: return VK_STENCIL_OP_ZERO;
    case D3DSTENCILOP_REPLACE: return VK_STENCIL_OP_REPLACE;
    case D3DSTENCILOP_INCRSAT: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
    case D3DSTENCILOP_DECRSAT: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
    case D3DSTENCILOP_INVERT: return VK_STENCIL_OP_INVERT;
    case D3DSTENCILOP_INCR: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
    case D3DSTENCILOP_DECR: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
    default: return VK_STENCIL_OP_KEEP;
    }
}

VkBlendFactor blend_of(u32 factor)
{
    switch (factor)
    {
    case D3DBLEND_ZERO: return VK_BLEND_FACTOR_ZERO;
    case D3DBLEND_ONE: return VK_BLEND_FACTOR_ONE;
    case D3DBLEND_SRCCOLOR: return VK_BLEND_FACTOR_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case D3DBLEND_SRCALPHA: return VK_BLEND_FACTOR_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case D3DBLEND_DESTALPHA: return VK_BLEND_FACTOR_DST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case D3DBLEND_DESTCOLOR: return VK_BLEND_FACTOR_DST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case D3DBLEND_SRCALPHASAT: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    default: return VK_BLEND_FACTOR_ONE;
    }
}

VkBlendOp blend_op_of(u32 op)
{
    switch (op)
    {
    case D3DBLENDOP_SUBTRACT: return VK_BLEND_OP_SUBTRACT;
    case D3DBLENDOP_REVSUBTRACT: return VK_BLEND_OP_REVERSE_SUBTRACT;
    case D3DBLENDOP_MIN: return VK_BLEND_OP_MIN;
    case D3DBLENDOP_MAX: return VK_BLEND_OP_MAX;
    default: return VK_BLEND_OP_ADD;
    }
}

VkPrimitiveTopology topology_of(u32 primitive)
{
    switch (primitive)
    {
    case D3DPT_POINTLIST: return VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    case D3DPT_LINELIST: return VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    case D3DPT_LINESTRIP: return VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
    case D3DPT_TRIANGLESTRIP: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    case D3DPT_TRIANGLEFAN: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
    default: return VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    }
}

// Топологию можно менять, не пересобирая конвейер, только внутри её класса.
u32 topology_class_of(u32 primitive)
{
    switch (primitive)
    {
    case D3DPT_POINTLIST: return 2;
    case D3DPT_LINELIST:
    case D3DPT_LINESTRIP: return 1;
    default: return 0;
    }
}

// --- Запасной путь без dynamic rendering и extended dynamic state (Vulkan 1.2) ---
//
// Состояния, которые путь 1.3 задаёт командами vkCmdSet*, здесь входят в
// конвейер, а значит -- в его ключ. Упаковка в одно слово: ключ сравнивается и
// хэшируется целиком на каждой отрисовке.
constexpr u32 LEGACY_VALID = 1u << 31;

u32 legacy_state_pack(u32 cullMode, bool frontCcw, u32 primitive, bool hasDepth, bool hasStencil, u32 zEnable,
    u32 zWrite, u32 zFunc, u32 stencilEnable, u32 stencilFunc, u32 stencilFail, u32 stencilPass, u32 stencilZFail)
{
    u32 v = LEGACY_VALID;
    v |= cullMode == D3DCULL_NONE ? 0u : cullMode == D3DCULL_CW ? 1u : 2u;
    v |= (frontCcw ? 1u : 0u) << 2;
    v |= u32(topology_of(primitive)) << 3;
    // Глубина и трафарет без своего вложения в проходе не действуют; выключенные
    // не различаются по остальным полям -- меньше лишних конвейеров.
    if (hasDepth && zEnable)
    {
        v |= 1u << 6;
        v |= (zWrite ? 1u : 0u) << 7;
        v |= u32(compare_of(zFunc)) << 8;
    }
    if (hasStencil && stencilEnable)
    {
        v |= 1u << 11;
        v |= u32(compare_of(stencilFunc)) << 12;
        v |= u32(stencil_of(stencilFail)) << 15;
        v |= u32(stencil_of(stencilPass)) << 18;
        v |= u32(stencil_of(stencilZFail)) << 21;
    }
    return v;
}

// Номер входа вершинного шейдера по назначению D3D. Таблица та же, что у
// GL-рендера (glBufferUtils.cpp), и те же номера стоят в шейдерах.
int vertex_location(u32 usage, u32 index)
{
    static const int base[] = { 3, -1, -1, 5, -1, 8, 4, 6, -1, 3, 0, 7, -1, -1 };
    if (usage >= std::size(base) || base[usage] < 0)
        return -1;
    return base[usage] + int(index);
}

// Формат атрибута. Ненормализованные целые GL превращал в float при чтении, в
// Vulkan то же делают форматы SCALED.
VkFormat vertex_format(u32 type)
{
    switch (type)
    {
    case D3DDECLTYPE_FLOAT1: return VK_FORMAT_R32_SFLOAT;
    case D3DDECLTYPE_FLOAT2: return VK_FORMAT_R32G32_SFLOAT;
    case D3DDECLTYPE_FLOAT3: return VK_FORMAT_R32G32B32_SFLOAT;
    case D3DDECLTYPE_FLOAT4: return VK_FORMAT_R32G32B32A32_SFLOAT;
#if RENDER == R_R1
    // Шейдеры r1 писались под DX9, где D3DCOLOR читается как BGRA сам.
    // Формат BGRA для вершин обязателен в Vulkan -- каналы переставит видеочип.
    case D3DDECLTYPE_D3DCOLOR: return VK_FORMAT_B8G8R8A8_UNORM;
#else
    case D3DDECLTYPE_D3DCOLOR: return VK_FORMAT_R8G8B8A8_UNORM;
#endif
    case D3DDECLTYPE_UBYTE4: return VK_FORMAT_R8G8B8A8_USCALED;
    case D3DDECLTYPE_SHORT2: return VK_FORMAT_R16G16_SSCALED;
    case D3DDECLTYPE_SHORT4: return VK_FORMAT_R16G16B16A16_SSCALED;
    case D3DDECLTYPE_UBYTE4N: return VK_FORMAT_R8G8B8A8_UNORM;
    case D3DDECLTYPE_SHORT2N: return VK_FORMAT_R16G16_SNORM;
    case D3DDECLTYPE_SHORT4N: return VK_FORMAT_R16G16B16A16_SNORM;
    case D3DDECLTYPE_USHORT2N: return VK_FORMAT_R16G16_UNORM;
    case D3DDECLTYPE_USHORT4N: return VK_FORMAT_R16G16B16A16_UNORM;
    case D3DDECLTYPE_FLOAT16_2: return VK_FORMAT_R16G16_SFLOAT;
    case D3DDECLTYPE_FLOAT16_4: return VK_FORMAT_R16G16B16A16_SFLOAT;
    default: return VK_FORMAT_UNDEFINED;
    }
}

// --- Вершины в форматах SCALED на чипах, которые их не читают -----------------
//
// Форматы SCALED для вершин Vulkan не обязывает поддерживать. Драйвер Adreno 750 (Xiaomi 14, 1.3.128) их не читает:
// координаты текстур геометрии уровня (SHORT4) приходили мусором -- земля полосами, стены плоские и тёмные
// (журнал бетатестера, 19.10). Такие атрибуты один раз переводятся на процессоре во float: копия буфера вершин
// с новой раскладкой, конвейер читает её. Остальные атрибуты копируются как есть.

u32 decl_type_size(u32 type)
{
    switch (type)
    {
    case D3DDECLTYPE_FLOAT1: return 4;
    case D3DDECLTYPE_FLOAT2: return 8;
    case D3DDECLTYPE_FLOAT3: return 12;
    case D3DDECLTYPE_FLOAT4: return 16;
    case D3DDECLTYPE_D3DCOLOR:
    case D3DDECLTYPE_UBYTE4:
    case D3DDECLTYPE_SHORT2:
    case D3DDECLTYPE_UBYTE4N:
    case D3DDECLTYPE_SHORT2N:
    case D3DDECLTYPE_USHORT2N:
    case D3DDECLTYPE_FLOAT16_2: return 4;
    case D3DDECLTYPE_SHORT4:
    case D3DDECLTYPE_SHORT4N:
    case D3DDECLTYPE_USHORT4N:
    case D3DDECLTYPE_FLOAT16_4: return 8;
    default: return 0;
    }
}

// Переводится ли атрибут этого типа во float.
bool vertex_type_converted(u32 type)
{
    VkFormat format;
    int slot;
    switch (type)
    {
    case D3DDECLTYPE_UBYTE4: format = VK_FORMAT_R8G8B8A8_USCALED; slot = 0; break;
    case D3DDECLTYPE_SHORT2: format = VK_FORMAT_R16G16_SSCALED; slot = 1; break;
    case D3DDECLTYPE_SHORT4: format = VK_FORMAT_R16G16B16A16_SSCALED; slot = 2; break;
    default: return false;
    }
    if (g_vk_vertex_convert == 2)
        return false;
    if (g_vk_vertex_convert == 1)
        return true;
    static std::atomic<int> supported[3] = { -1, -1, -1 };
    int known = supported[slot].load(std::memory_order_relaxed);
    if (known < 0)
    {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(HW.gpu, format, &properties);
        known = (properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) ? 1 : 0;
        if (supported[slot].exchange(known) < 0 && !known)
            Msg("~ Vulkan: формат вершин %d не читается чипом -- такие вершины переводятся во float", int(format));
    }
    return known == 0;
}

VkFormat vertex_converted_format(u32 type)
{
    return type == D3DDECLTYPE_SHORT2 ? VK_FORMAT_R32G32_SFLOAT : VK_FORMAT_R32G32B32A32_SFLOAT;
}

struct vk_vertex_fix
{
    struct item
    {
        u8 stream;
        u8 type;
        u8 converted;
        u16 src;  // смещение в исходной вершине
        u16 dst;  // смещение в переведённой
        u16 size; // размер в исходной
    };
    GLuint dcl{};
    bool needed{};
    u32 stride[2]{}; // шаг переведённых вершин по потокам
    xr_vector<item> items;
    const item* find(u32 stream, u32 offset) const
    {
        for (const item& i : items)
            if (i.stream == stream && i.src == offset)
                return &i;
        return nullptr;
    }
};

vk_spin_lock g_vertex_fix_lock;
xr_unordered_map<const SDeclaration*, vk_vertex_fix> g_vertex_fixes;

// Раскладка вершин с атрибутами SCALED, переведёнными во float; nullptr -- переводить нечего.
const vk_vertex_fix* vertex_fix_of(const SDeclaration* decl)
{
    if (!decl || g_vk_vertex_convert == 2)
        return nullptr;
    std::scoped_lock lock(g_vertex_fix_lock);
    vk_vertex_fix& fix = g_vertex_fixes[decl];
    if (fix.dcl != decl->dcl || fix.items.empty())
    {
        fix = vk_vertex_fix{};
        fix.dcl = decl->dcl;
        for (const VertexElement& element : decl->dcl_code)
        {
            if (element.Stream == 0xFF)
                break;
            if (element.Stream > 1)
                continue;
            const u32 size = decl_type_size(element.Type);
            if (!size)
            {
                fix.items.clear();
                fix.needed = false;
                break;
            }
            vk_vertex_fix::item i{};
            i.stream = u8(element.Stream);
            i.type = u8(element.Type);
            i.converted = vertex_type_converted(element.Type) ? 1 : 0;
            i.src = u16(element.Offset);
            i.size = u16(size);
            fix.items.push_back(i);
            fix.needed |= i.converted != 0;
        }
        // Новые смещения -- в порядке исходных, у каждого потока свой шаг.
        std::stable_sort(fix.items.begin(), fix.items.end(),
            [](const vk_vertex_fix::item& a, const vk_vertex_fix::item& b)
            { return a.stream != b.stream ? a.stream < b.stream : a.src < b.src; });
        for (vk_vertex_fix::item& i : fix.items)
        {
            i.dst = u16(fix.stride[i.stream]);
            fix.stride[i.stream] += i.converted ? (i.type == D3DDECLTYPE_SHORT2 ? 8u : 16u) : i.size;
        }
        if (fix.items.empty())
            fix.items.push_back({}); // признак «уже посчитано, переводить нечего»
    }
    return fix.needed ? &fix : nullptr;
}

void convert_vertices(const u8* src, u32 srcStride, u8* dst, u32 dstStride, size_t count, const vk_vertex_fix& fix,
    u32 stream)
{
    for (size_t v = 0; v < count; ++v)
    {
        const u8* in = src + v * srcStride;
        u8* out = dst + v * dstStride;
        for (const vk_vertex_fix::item& i : fix.items)
        {
            if (i.stream != stream || u32(i.src) + i.size > srcStride)
                continue;
            if (!i.converted)
            {
                std::memcpy(out + i.dst, in + i.src, i.size);
                continue;
            }
            float f[4];
            if (i.type == D3DDECLTYPE_UBYTE4)
            {
                for (int k = 0; k < 4; ++k)
                    f[k] = float(in[i.src + k]);
                std::memcpy(out + i.dst, f, 16);
            }
            else
            {
                const int n = i.type == D3DDECLTYPE_SHORT2 ? 2 : 4;
                for (int k = 0; k < n; ++k)
                {
                    s16 s;
                    std::memcpy(&s, in + i.src + 2 * k, 2);
                    f[k] = float(s);
                }
                std::memcpy(out + i.dst, f, size_t(n) * 4);
            }
        }
    }
}

// Переведённые копии буферов вершин: по исходному буферу (его VkBuffer и счёту записей), раскладке и потоку.
struct vk_converted_vertices
{
    GLuint source{};
    VkBuffer sourceBuffer{};
    u32 writes{};
    const vk_vertex_fix* fix{};
    u32 stream{};
    GLuint id{};
    VkBuffer buffer{};
};
vk_spin_lock g_converted_lock;
xr_vector<vk_converted_vertices> g_converted;
u32 g_converted_dynamic_logged = 0;

VkBuffer converted_vertices(GLuint source, u32 srcStride, const vk_vertex_fix& fix, u32 stream)
{
    vk_buffer info;
    if (!source || !srcStride || !vk_buffer_info(source, info) || !info.buffer || !info.memory.mapped)
        return VK_NULL_HANDLE;
    GLuint stale = 0;
    {
        std::scoped_lock lock(g_converted_lock);
        for (vk_converted_vertices& c : g_converted)
        {
            if (c.source != source || c.fix != &fix || c.stream != stream)
                continue;
            if (c.sourceBuffer == info.buffer && c.writes == info.writes)
                return c.buffer;
            stale = c.id;
            c = g_converted.back();
            g_converted.pop_back();
            break;
        }
    }
    if (stale)
        vk_buffer_destroy(stale);

    const size_t count = info.size / srcStride;
    const u32 dstStride = fix.stride[stream];
    if (!count || !dstStride)
        return VK_NULL_HANDLE;
    if (info.dynamic && g_converted_dynamic_logged < 5)
    {
        ++g_converted_dynamic_logged;
        Msg("~ Vulkan: перевод вершин динамического буфера %u (%u вершин) -- будет повторяться при каждой записи",
            source, u32(count));
    }
    const GLuint id = vk_buffer_create(nullptr, count * dstStride, false, false);
    if (!id)
        return VK_NULL_HANDLE;
    void* out = vk_buffer_map(id, 0, count * dstStride);
    convert_vertices(static_cast<const u8*>(info.memory.mapped), srcStride, static_cast<u8*>(out), dstStride, count, fix,
        stream);
    VkBuffer buffer = VK_NULL_HANDLE;
    void* mapped = nullptr;
    vk_buffer_brief_info(id, buffer, mapped);

    std::scoped_lock lock(g_converted_lock);
    g_converted.push_back({ source, info.buffer, info.writes, &fix, stream, id, buffer });
    return buffer;
}

bool vk_ok(VkResult result, pcstr what)
{
    if (result == VK_SUCCESS)
        return true;
    if (result == VK_ERROR_DEVICE_LOST)
        vk_fatal(what, int(result));
    Msg("! Vulkan: %s failed (%d)", what, int(result));
    return false;
}

void image_layout(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess,
    VkAccessFlags dstAccess, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage)
{
    VkImageMemoryBarrier barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    barrier.srcAccessMask = srcAccess;
    barrier.dstAccessMask = dstAccess;
    vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}

// Объекты, на которые могут ссылаться уже отправленные кадры.
struct vk_retired
{
    u64 frame{};
    VkDescriptorPool pool{};
    VkPipeline pipeline{};
    VkPipelineLayout layout{};
    VkDescriptorSetLayout setLayout{};
    VkShaderModule vertex{};
    VkShaderModule fragment{};
};

// Состояние одного контекста записи.
//
// Движок умеет рисовать в несколько потоков: каскады теней солнца и дождь
// получают свои контексты (R_dsgraph_structure), каждый со своим CBackend. В
// OpenGL это было бесполезно -- контекст один и принадлежит потоку, -- и
// параллельная отрисовка была выключена на все API, кроме DX11. В Vulkan
// команды пишутся в свой буфер на каждый поток, и всё, что здесь лежит, у
// каждого контекста своё: буфер команд, открытый проход, кэши состояний и
// наборов, кольцо констант. Общими остаются программы, конвейеры и запросы.
struct vk_context
{
    u32 id{};
    bool recording{};
    VkCommandBuffer cmd{};

    // Метки времени видеочипа (vk_profile): что открыто, что в нём было, чем закрылось.
    string256 tsOpen{};
    u32 tsPassDraws{};
    string512 tsPassProgs{};
    string256 tsEndWhy{};
    s32 occOpen{ -1 };
    // Состояния отрисовок прохода (vk_profile): что мешает раннему отсеву глубины.
    u32 stZ{}, stBlend{}, stMask{}, stNoZW{}, stStencil{};
    s32 occDone{ -1 };

    // Свой пул команд: в Vulkan пул нельзя трогать из двух потоков разом.
    // Буферов на кадр может быть несколько: поток кадра разрезает свою запись
    // там, где в неё вклиниваются параллельные контексты.
    struct frame_commands
    {
        VkCommandPool pool{};
        xr_vector<VkCommandBuffer> buffers;
        size_t used{};
        // Вторичные буферы (vk_backend_secondary_*): из того же пула, свой список.
        xr_vector<VkCommandBuffer> secondaries;
        size_t secondaryUsed{};
    } commands[CHW::FRAMES_IN_FLIGHT];
    u64 frame{ u64(-1) };

    vk_slot slots[CHW::FRAMES_IN_FLIGHT];

    bool passOpen{};
    // Запись идёт во вторичный буфер внутри прохода потока кадра (vk_backend_secondary_begin): проход «открыт» с
    // начала записи, ни открыть другой, ни закрыть его, ни поставить барьер этот буфер не может.
    bool secondary{};
    VkCommandBuffer secondaryCmd{}; // дописанный вторичный буфер, ждёт vk_backend_secondary_execute
    // Проход потока кадра открыт для вторичных буферов: своих отрисовок в него писать нельзя.
    bool passSecondary{};
    bool passDirect{}; // итоговый проход рисуется прямо в картинку экрана
    bool passScene{};  // ...вместе с глубиной: в проходе мир кадра (vk_backend_scene_direct)
    bool passVrs{}; // к проходу подключена карта частоты закраски
    u32 passSamples{ 1 }; // MSAA: сэмплов у вложений прохода
    bool passSmap{}; // проход рисует карту теней (опыт vk_smap_cull)
    bool passProjector{}; // проход рисует атлас проектора R1 (vk_proj_cull)
    GLuint passColor[COLOR_SLOTS]{};
    GLuint passDepth{};
    u64 frameTs{ u64(-1) }; // кадр, для которого сняты метки времени
    VkFormat passColorFormat[COLOR_SLOTS]{};
    VkFormat passDepthFormat{};
    // Проход без ненужной глубины (g_vk_depth_elide)
    struct elide_entry
    {
        GLuint color[COLOR_SLOTS]{};
        GLuint depth{};
        u32 ordinal{}; // который по счёту проход с этими целями в кадре
        u32 quiet{};   // сколько проходов подряд глубина не понадобилась
        u32 misses{};  // сколько раз прогноз не сбылся
    };
    static constexpr u32 ELIDE_MAX = 96;
    static constexpr u32 ELIDE_QUIET = 90; // проходов подряд без глубины, после которых она не привязывается
    static constexpr u32 ELIDE_MISSES = 6; // столько промахов -- и проход больше не трогаем
    elide_entry elide[ELIDE_MAX];
    u32 elideCount{};
    struct elide_seen
    {
        GLuint color[COLOR_SLOTS]{};
        GLuint depth{};
        u32 count{};
    };
    elide_seen elideSeen[ELIDE_MAX];
    u32 elideSeenCount{};
    u64 elideFrame{ u64(-1) };
    s32 passElideSlot{ -1 };
    s32 forceSlot{ -1 };
    bool forceDepth{};      // проход переоткрывается с глубиной
    bool passDepthElided{}; // глубина прохода не привязана
    bool passDepthUsed{};   // хоть одна отрисовка (или очистка) прохода тронула глубину или трафарет

    // Очистка целиком, ещё не исполненная (vk_backend_clear). Проход с ней
    // откроется при первой отрисовке в те же цели, а очистки подряд -- цвета,
    // потом глубины -- сольются в одну: каждое вложение начнётся с очистки, и
    // ни одно не будет читаться из памяти. Исполняется раньше всего, что
    // закрывает проход или читает цели (pass_end).
    bool clearPending{};
    // Цели и текстуры, которых касалась текущая запись параллельного
    // контекста: по ним поток кадра решает, должна ли его отложенная
    // очистка исполниться раньше этих буферов (imm_sync).
    static constexpr u32 TOUCHED_MAX = 24;
    GLuint touched[TOUCHED_MAX]{};
    u32 touchedCount{};
    bool touchedOverflow{};
    GLuint clearColorTarget[COLOR_SLOTS]{};
    GLuint clearDepthTarget{};
    bool clearHasColor{};
    bool clearHasDepth{};
    bool clearHasStencil{};
    Fcolor clearColorValue{};
    float clearDepthValue{};
    u8 clearStencilValue{};
    u32 passWidth{};
    u32 passHeight{};

    VkViewport viewport{};
    bool scissorEnabled{};
    VkRect2D scissor{};
    const vkState* state{};

    VkPipeline boundPipeline{};
    VkPipelineLayout boundLayout{};
    // Привязанные буферы -- сами VkBuffer, а не имена: динамический буфер при
    // сбросе содержимого получает новый VkBuffer под тем же именем.
    VkBuffer boundIndexBuffer{};
    // Памятка «имя буфера -> VkBuffer» последних отрисовок: верна, пока таблица буферов не менялась.
    struct buffer_memo
    {
        GLuint id{};
        u64 version{};
        VkBuffer buffer{};
    };
    buffer_memo memoVertex, memoVertex2, memoIndex;
    VkBuffer boundVertexBuffer{};
    VkBuffer boundVertexBuffer2{};
    u32 boundVertexStride{};

    // Состояния, уже записанные в командный буфер. Кадр -- это полторы тысячи
    // отрисовок, и почти все идут с теми же значениями, что и предыдущая: за
    // каждое лишнее vkCmdSet* платит процессор, а он здесь и есть предел.
    struct dynamic_state
    {
        u32 cull{ u32(-1) };
        u32 shadingRate{ u32(-1) };
        u32 topology{ u32(-1) };
        u32 zEnable{ u32(-1) };
        u32 zFunc{ u32(-1) };
        u32 depthWrite{ u32(-1) };
        u32 stencilEnable{ u32(-1) };
        u32 stencilFunc{ u32(-1) };
        u32 stencilFail{ u32(-1) };
        u32 stencilPass{ u32(-1) };
        u32 stencilZFail{ u32(-1) };
        u32 stencilRef{ u32(-1) };
        u32 stencilMask{ u32(-1) };
        u32 stencilWriteMask{ u32(-1) };
        VkViewport viewport{ -1.f, -1.f, -1.f, -1.f, -1.f, -1.f };
        VkRect2D scissor{ { -1, -1 }, { 0, 0 } };
        bool frontFace{};
        bool frontFaceCcw{};
        // Начало командного буфера: динамические состояния в нём ещё не заданы,
        // и сравнение с запомненным значением ничего не значит.
        //
        // The engine hands over 0xFFFFFFFF for a depth test that is simply on,
        // and that is exactly what the "impossible" guard value held: the state
        // matched the cache, no command went out, and the buffer began with the
        // test undefined.
        bool fresh{ true };
    } state_cache;

    // Из чего складывается набор дескрипторов предыдущей отрисовки: программа,
    // блок состояния, указатели текстур и место констант. При совпадении не
    // нужно ни искать текстуры, ни подбирать сэмплеры.
    struct draw_inputs
    {
        GLuint program{};
        const vkState* state{};
        VkBuffer globalsBuffer{};
        u32 globalsOffset{ u32(-1) };
        u32 count{};
        const CTexture* textures[VK_MAX_TEXTURE_STAGES]{};
    } lastInputs;
    VkDescriptorSet setCached{};
    VkDescriptorSet boundSet{};
    u32 boundOffset{ u32(-1) };
    u32 setReused{};

    // Наборы дескрипторов, живущие дольше кадра. У каждого контекста свои:
    // общий кэш пришлось бы запирать на каждой отрисовке, а это ровно то место,
    // ради которого всё и затевалось.
    struct set_entry
    {
        u32 size{};
        u8 key[VK_SET_KEY_MAX]{};
        VkDescriptorSet set{};
    };
    std::unordered_map<u64, set_entry> setCache;
    xr_vector<VkDescriptorPool> keptPools;
    size_t keptPool{};
    u64 setsGeneration{};

    // Последняя программа и последний конвейер: общие таблицы под замком, а
    // подряд идущие отрисовки почти всегда просят то же самое.
    GLuint lastProgramId{};
    vk_program_runtime* lastProgram{};
    vk_pipeline_key lastPipelineKey{};
    VkPipeline lastPipeline{};

    u32 draws{};
    u32 passes{};
    u32 skipped{};
    u32 clearsOnLoad{};

    // Кто пишет в этот контекст. Два потока в одном контексте -- это порча
    // командного буфера, и найти её потом почти нечем.
    std::atomic<u64> owner{};
};

struct vk_backend_data
{
    bool initialized{};
    u64 frame{};

    vk_context contexts[R__NUM_CONTEXTS];

    // Общее на все контексты: таблицы под замком, запросы, заглушки.
    vk_spin_lock tables;
    std::unordered_map<vk_pipeline_key, VkPipeline, vk_pipeline_hash, vk_pipeline_equal> pipelines;
    std::unordered_map<GLuint, vk_program_runtime*> programs;
    VkPipelineCache pipelineCache{};
    size_t pipelineCacheSavedSize = 0;
    u32 pipelineCacheSaveFrame = 0;

    std::mutex retiredLock;
    xr_vector<vk_retired> retired;

    // Порядок, в котором буферы кадра уйдут на видеочип: запись потока кадра
    // разрезается там, где в неё вклиниваются параллельные контексты.
    std::mutex orderLock;
    xr_vector<VkCommandBuffer> order;

    // Проход, в который встанут вторичные буферы (vk_backend_secondary_prepare): цели и то, что из них
    // наследуют буферы. Пишет поток кадра до раздачи работы, рабочие потоки только читают.
    struct secondary_pass
    {
        bool ready{};
        GLuint color[COLOR_SLOTS]{};
        GLuint depth{};
        VkFormat colorFormat[COLOR_SLOTS]{};
        VkFormat depthFormat{ VK_FORMAT_UNDEFINED };
        VkFormat stencilFormat{ VK_FORMAT_UNDEFINED };
        u32 samples{ 1 };
        u32 width{}, height{};
        bool smap{}, projector{};
        // Запасной путь (классические проходы): буферы наследуют совместимый проход -- те же форматы.
        VkRenderPass legacyPass{};
    } secondaryPass;
    // Буферы параллельных контекстов, дописанные и ждущие своего места в
    // очереди. Ставит их туда поток кадра: разрезать свою запись он должен сам,
    // рабочий поток не знает, в каком она состоянии.
    xr_vector<VkCommandBuffer> pending;
    // Чего касались буферы из pending (под orderLock).
    static constexpr u32 PENDING_TOUCHED_MAX = 64;
    GLuint pendingTouched[PENDING_TOUCHED_MAX]{};
    u32 pendingTouchedCount{};
    bool pendingTouchedOverflow{};

    // Поколение кэшей наборов. Растёт, когда исчезает текстура или программа;
    // каждый контекст сбрасывает свой кэш, когда видит, что отстал. Общего
    // флага мало: его гасил первый же контекст, а остальные оставались со
    // ссылками на удалённые представления.
    std::atomic<u64> setsGeneration{ 1 };

    GLuint dummy2D{};
    GLuint dummyCube{};
    GLuint dummy3D{};
    GLuint dummyDepth{};
    VkBuffer zeroVertex{};
    GLuint zeroVertexId{};

    u64 drawTicks{};       // время процессора внутри vk_backend_draw за кадр
    u64 textureTicks{};    // из них -- на разбор текстур и сэмплеров
    u64 descriptorTicks{}; // из них -- на выделение и запись наборов
    u64 pipelineTicks{};   // из них -- на поиск конвейера
    u64 stateTicks{};      // из них -- на динамические состояния
    u64 acquireTicks{};    // ожидание картинки цепочки показа
    u64 submitTicks{};     // отправка кадра на видеочип
    u64 presentTicks{};    // сам вывод на экран
    u64 fenceTicks{};      // ожидание ограждения в начале кадра
    u64 presentPartTicks[7]{};
    // Время видеочипа по проходам (vk_profile): метка в начале каждого прохода
    // и в конце кадра, по 64 на слот кадра.
    // Цели, которые после прохода читает шейдер. Их раскладку для чтения ставим
    // сразу по закрытии прохода: иначе первое же чтение внутри следующего прохода
    // рвёт его ради барьера, и тайловый видеочип лишний раз выгружает и снова
    // загружает все его цели. Список набирается сам, по первым таким разрывам.
    // Проход вывода: кадр в изображение цепочки показа, с поворотом под панель.
    struct present_pass
    {
        VkFormat format{ VK_FORMAT_UNDEFINED };
        VkDescriptorSetLayout setLayout{};
        VkPipelineLayout layout{};
        VkPipeline pipeline{};
        VkDescriptorPool pool{};
        VkDescriptorSet sets[CHW::FRAMES_IN_FLIGHT]{};
        VkSampler sampler{};
        bool failed{};
    } presentPass;

    // Итоговый проход -- прямо в картинку экрана (vk_direct).
    //
    // Экран у планшета физически портретный, и готовый кадр уходил на него
    // отдельным проходом вывода: прочитать цель вывода целиком и записать её
    // повёрнутой. На 2560x1600 это 1,2-1,5 мс видеочипа каждый кадр, ради
    // одного поворота. Здесь итоговый проход (сведение кадра и интерфейс) сразу
    // открывается на картинке экрана, а поворачивает его драйвер
    // (VK_QCOM_render_pass_transform): позицию, область вывода, ножницы и
    // gl_FragCoord он переводит сам. Переворот по вертикали -- отрицательной
    // высотой области вывода. Картинка та же, до пикселя.
    struct direct_screen
    {
        bool armed{};   // движок: следующий проход в цель вывода -- итоговый
        bool active{};  // картинка экрана этого кадра получена, в неё рисуют
        bool started{}; // первый проход в неё уже был -- дальше только загрузка
        u32 imageIndex{};
        GLuint target{}; // цель вывода прошлого кадра
        VkFormat format{ VK_FORMAT_UNDEFINED };
        VkRenderPass passClear{};
        VkRenderPass passLoad{};
        VkRenderPass passPresent{}; // запасной путь: проход вывода (содержимое не нужно)
        // Мир прямо в экран: цвет картинки экрана + собственная глубина (размер картинки цепочки, т. е. повёрнутый).
        bool sceneArmed{};  // движок: первый проход в (sceneRt, sceneZb) -- мир кадра
        bool sceneActive{}; // мир этого кадра рисуется в картинку экрана
        GLuint sceneRt{};
        GLuint sceneZb{};
        VkRenderPass sceneClear{};
        VkRenderPass sceneLoad{};
        VkImage sceneDepth{};
        VkImageView sceneDepthView{};
        vk_allocation sceneDepthMemory;
        VkFormat sceneDepthFormat{ VK_FORMAT_UNDEFINED };
        VkExtent2D sceneDepthExtent{};
        VkSwapchainKHR sceneSwapchain{};
        u32 sceneSerial{};
        int sceneDepthStored{ -1 }; // g_vk_scene_depth_store, с которым собраны проходы
        xr_vector<VkFramebuffer> sceneFramebuffers;
        VkSwapchainKHR swapchain{};
        u32 serial{}; // HW.swapchainSerial, при котором собраны кадровые буферы
        xr_vector<VkFramebuffer> framebuffers;
        bool failed{};
    } direct;

    // Карта частоты закраски: тайл на texel пикселей, значение -- (log2 w << 2) | log2 h.
    // Строится в конце кадра по готовому кадру и служит следующему.
    struct shading_rate_map
    {
        VkImage image{};
        VkImageView view{};
        vk_allocation memory;
        VkExtent2D extent{};
        VkExtent2D texel{};
        VkImage blocks{};
        VkImageView blocksView{};
        vk_allocation blocksMemory;
        VkExtent2D blocksExtent{};
        u32 width{}, height{}; // размер кадра, под который построена
        struct stage
        {
            VkDescriptorSetLayout setLayout{};
            VkPipelineLayout layout{};
            VkPipeline pipeline{};
            VkDescriptorPool pool{};
            VkDescriptorSet sets[CHW::FRAMES_IN_FLIGHT]{};
        } blocksStage, tilesStage;
        bool ready{};  // в карте -- прошлый кадр, раскладка для чтения
        bool failed{};
    } vrs;

    static constexpr u32 READ_AFTER_MAX = 32;
    std::atomic<GLuint> readAfter[READ_AFTER_MAX]{};
    std::atomic<u32> readAfterCount{};
    std::mutex readAfterLock;

    // Текстуры, которые проход мира в экран (direct.scene) встретил не в раскладке для чтения. Внутри этого
    // прохода раскладку не поменять, а закрыть его посреди мира нельзя: глубина мира в память не выгружается,
    // и после переоткрытия небо рисовалось поверх мира (мир «мигал»). Такие текстуры переводятся в раскладку для
    // чтения перед открытием прохода мира -- в следующих кадрах; в кадре, где встретились, -- заглушка.
    static constexpr u32 SCENE_READ_MAX = 64;
    GLuint sceneRead[SCENE_READ_MAX]{};
    u32 sceneReadCount{};
    std::mutex sceneReadLock;

    static constexpr u32 TS_MAX = 1024;
    VkQueryPool tsPool{};
    // Время кадра на видеочипе целиком (perf_report): метка в начале первого буфера кадра и перед выводом.
    VkQueryPool gpuFramePool{};
    bool gpuFrameStarted[CHW::FRAMES_IN_FLIGHT]{};
    bool gpuFrameWritten[CHW::FRAMES_IN_FLIGHT]{};
    std::atomic<u32> tsCount[CHW::FRAMES_IN_FLIGHT]{};
    string512 tsLabel[CHW::FRAMES_IN_FLIGHT][TS_MAX]{};
    // Число фрагментов прохода (запрос видимости на весь проход): мера перерисовки.
    VkQueryPool occPool{};
    VkQueryPool occPoolSamples{};
    VkQueryPool occPoolShaded{}; // запуски фрагментного шейдера (vk_exp 64)
    std::atomic<u32> occCount[CHW::FRAMES_IN_FLIGHT]{};
    s32 tsOccOf[CHW::FRAMES_IN_FLIGHT][TS_MAX]{};
    struct ts_entry
    {
        xr_string label;
        double ms{};
        double samples{};
    };
    xr_vector<ts_entry> tsAcc;
    u32 tsFrames{};
    u32 queryIssued{};
    u32 queryAnswered{};
    u32 queryHidden{};

    VkQueryPool queryPool{};
    bool queryPrecise{};
    u32 queryNext{};        // следующее свободное место
    s32 queryActive{ -1 };  // место запроса, открытого прямо сейчас
    GLuint queryPending{};  // запрос ждёт первой отрисовки, чтобы начаться
    struct query_record
    {
        u32 slot{ u32(-1) };
        u64 frame{ u64(-1) };
        bool written{};
        bool empty{};       // между началом и концом не было ни одной отрисовки
    };
    std::unordered_map<GLuint, query_record> queries;
    // Запросы с ответом на видеочипе: сброс половины пула идёт по этому списку, а не по всей таблице
    // (на r2a таблица -- тысячи записей, обход стоил ~12% процессорного времени кадра).
    xr_vector<std::pair<GLuint, u32>> queriesWritten;
};

vk_backend_data& B()
{
    static vk_backend_data backend;
    return backend;
}

// Контекст по номеру; номер приходит из CBackend вместе с отрисовкой.
vk_context& C(u32 id)
{
    vk_backend_data& b = B();
    if (id >= R__NUM_CONTEXTS)
        id = CHW::IMM_CTX_ID;
    vk_context& context = b.contexts[id];
    context.id = id;
    return context;
}

vk_context& imm()
{
    return C(CHW::IMM_CTX_ID);
}

// В каком контексте пишет этот поток.
//
// Occlusion queries do not carry a context: the engine asks for one around the
// draws it has just issued, from whatever thread issued them. The thread knows
// which context that was, so the query goes there -- putting it in the frame
// thread's buffer from a worker is writing into a command buffer someone else
// owns, which is how this was found.
thread_local u32 t_context = CHW::IMM_CTX_ID;

u64 this_thread()
{
    return u64(std::hash<std::thread::id>{}(std::this_thread::get_id()));
}

void retire(vk_retired&& item)
{
    vk_backend_data& b = B();
    std::scoped_lock guard(b.retiredLock);
    item.frame = b.frame;
    b.retired.push_back(std::move(item));
}

void collect(bool all)
{
    vk_backend_data& b = B();
    std::scoped_lock guard(b.retiredLock);
    const u64 keep = CHW::FRAMES_IN_FLIGHT + 1;
    for (size_t i = 0; i < b.retired.size();)
    {
        vk_retired& item = b.retired[i];
        if (!all && b.frame < item.frame + keep)
        {
            ++i;
            continue;
        }
        if (item.pool)
            vkDestroyDescriptorPool(HW.device, item.pool, nullptr);
        if (item.pipeline)
            vkDestroyPipeline(HW.device, item.pipeline, nullptr);
        if (item.layout)
            vkDestroyPipelineLayout(HW.device, item.layout, nullptr);
        if (item.setLayout)
            vkDestroyDescriptorSetLayout(HW.device, item.setLayout, nullptr);
        if (item.vertex)
            vkDestroyShaderModule(HW.device, item.vertex, nullptr);
        if (item.fragment)
            vkDestroyShaderModule(HW.device, item.fragment, nullptr);
        b.retired[i] = std::move(b.retired.back());
        b.retired.pop_back();
    }
}

// Место под константы отрисовки в кольце кадра.
bool arena_suballocate(vk_context& c, u32 size, VkBuffer& buffer, u32& offset, void*& data)
{
    vk_backend_data& b = B();
    vk_slot& slot = c.slots[HW.frameSlot];
    const VkDeviceSize align = std::max<VkDeviceSize>(HW.gpuProperties.limits.minUniformBufferOffsetAlignment, 16);
    const VkDeviceSize need = (VkDeviceSize(size) + align - 1) & ~(align - 1);
    if (need > UNIFORM_ARENA_SIZE)
        return false;

    while (slot.arena < slot.arenas.size())
    {
        vk_arena& arena = slot.arenas[slot.arena];
        const VkDeviceSize start = (arena.used + align - 1) & ~(align - 1);
        if (start + need <= UNIFORM_ARENA_SIZE)
        {
            arena.used = start + need;
            buffer = arena.buffer;
            offset = u32(start);
            data = static_cast<u8*>(arena.memory.mapped) + start;
            return true;
        }
        ++slot.arena;
    }

    vk_arena arena;
    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = UNIFORM_ARENA_SIZE;
    info.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (!vk_ok(vkCreateBuffer(HW.device, &info, nullptr, &arena.buffer), "vkCreateBuffer (uniforms)"))
        return false;

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(HW.device, arena.buffer, &requirements);
    if (!vk_memory_allocate(requirements, vk_memory_usage::host, arena.memory) ||
        !vk_ok(vkBindBufferMemory(HW.device, arena.buffer, arena.memory.memory, arena.memory.offset), "bind uniforms"))
    {
        vkDestroyBuffer(HW.device, arena.buffer, nullptr);
        return false;
    }

    slot.arena = slot.arenas.size();
    slot.arenas.push_back(arena);
    vk_arena& added = slot.arenas.back();
    added.used = need;
    buffer = added.buffer;
    offset = 0;
    data = added.memory.mapped;
    return true;
}

VkDescriptorSet descriptor_allocate(vk_context& c, VkDescriptorSetLayout layout)
{
    vk_backend_data& b = B();
    ++g_vk_hitch_sets;
    vk_slot& slot = c.slots[HW.frameSlot];

    for (;;)
    {
        if (slot.pool < slot.pools.size())
        {
            VkDescriptorSetAllocateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            info.descriptorPool = slot.pools[slot.pool];
            info.descriptorSetCount = 1;
            info.pSetLayouts = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            const VkResult result = vkAllocateDescriptorSets(HW.device, &info, &set);
            if (result == VK_SUCCESS)
                return set;
            if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
            {
                vk_ok(result, "vkAllocateDescriptorSets");
                return VK_NULL_HANDLE;
            }
            ++slot.pool;
            continue;
        }

        const VkDescriptorPoolSize sizes[] = {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, POOL_SETS },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, POOL_SETS * 4 },
        };
        VkDescriptorPoolCreateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        info.maxSets = POOL_SETS;
        info.poolSizeCount = u32(std::size(sizes));
        info.pPoolSizes = sizes;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (!vk_ok(vkCreateDescriptorPool(HW.device, &info, nullptr, &pool), "vkCreateDescriptorPool"))
            return VK_NULL_HANDLE;
        slot.pool = slot.pools.size();
        slot.pools.push_back(pool);
    }
}

void query_finish(vk_context& c)
{
    vk_backend_data& b = B();
    if (b.queryActive < 0)
        return;
    vkCmdEndQuery(c.cmd, b.queryPool, u32(b.queryActive));
    b.queryActive = -1;
}

// Набор из постоянного запаса: он переживает кадр и освобождается только
// вместе со всем кэшем.
VkDescriptorSet descriptor_allocate_kept(vk_context& c, VkDescriptorSetLayout layout)
{
    ++g_vk_hitch_kept;
    vk_backend_data& b = B();
    for (;;)
    {
        if (c.keptPool < c.keptPools.size())
        {
            VkDescriptorSetAllocateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            info.descriptorPool = c.keptPools[c.keptPool];
            info.descriptorSetCount = 1;
            info.pSetLayouts = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            const VkResult result = vkAllocateDescriptorSets(HW.device, &info, &set);
            if (result == VK_SUCCESS)
                return set;
            if (result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL)
            {
                vk_ok(result, "vkAllocateDescriptorSets (постоянный)");
                return VK_NULL_HANDLE;
            }
            ++c.keptPool;
            continue;
        }

        const VkDescriptorPoolSize sizes[] = {
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, POOL_SETS },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, POOL_SETS * 4 },
        };
        VkDescriptorPoolCreateInfo info{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        info.maxSets = POOL_SETS;
        info.poolSizeCount = u32(std::size(sizes));
        info.pPoolSizes = sizes;
        VkDescriptorPool pool = VK_NULL_HANDLE;
        if (!vk_ok(vkCreateDescriptorPool(HW.device, &info, nullptr, &pool), "vkCreateDescriptorPool (постоянный)"))
            return VK_NULL_HANDLE;
        c.keptPool = c.keptPools.size();
        c.keptPools.push_back(pool);
    }
}

// Всё, на что наборы ссылаются, могло исчезнуть: запас уходит на отложенное
// удаление целиком, а кэш очищается.
void descriptor_cache_drop(vk_context& c)
{
    ++g_vk_hitch_drops;
    vk_backend_data& b = B();
    for (VkDescriptorPool pool : c.keptPools)
    {
        vk_retired item;
        item.pool = pool;
        retire(std::move(item));
    }
    c.keptPools.clear();
    c.keptPool = 0;
    c.setCache.clear();
    c.setCached = VK_NULL_HANDLE;
    c.lastInputs = vk_context::draw_inputs{};
    c.setsGeneration = b.setsGeneration.load();
}

void pending_flush(vk_context& c, pcstr why, bool detach = false);

void touch(vk_context& c, GLuint id)
{
    if (!id || c.id == CHW::IMM_CTX_ID)
        return;
    for (u32 i = 0; i < c.touchedCount; ++i)
        if (c.touched[i] == id)
            return;
    if (c.touchedCount < vk_context::TOUCHED_MAX)
        c.touched[c.touchedCount++] = id;
    else
        c.touchedOverflow = true;
}

// Касается ли набор целей отложенной очистки: хоть одно общее изображение.
bool pending_overlaps(const vk_context& c, const GLuint color[COLOR_SLOTS], GLuint depth)
{
    if (!c.clearPending)
        return false;
    const auto hit = [&](GLuint id)
    {
        return id && (id == c.clearDepthTarget || id == c.clearColorTarget[0] || id == c.clearColorTarget[1] ||
            id == c.clearColorTarget[2]);
    };
    return hit(depth) || hit(color[0]) || hit(color[1]) || hit(color[2]);
}

static string128 g_scene_end_why{}; // почему закрылся проход мира в экран (см. переоткрытие в begin)

// Метки видеочипа: после каждого прохода основного контекста видеочип сам пишет номер прохода в память, видную
// процессору. Если видеочип «потерялся» (VK_ERROR_DEVICE_LOST -- старые драйверы Mali на динамическом освещении,
// Tecno Pova 6, 21.10), журнал скажет, какой проход он закончил последним и на каком встал. Стоит одну
// vkCmdFillBuffer на проход.
namespace crumbs
{
constexpr u32 PASSES = 128;
VkBuffer buffer{};
vk_allocation memory{};
bool failed{};
u32 frame{}, index{};
char labels[2][PASSES][112]{};
u32 labelFrame[2]{};
} // namespace crumbs

void crumbs_mark(vk_context& c, pcstr why)
{
    if (crumbs::failed || !HW.device)
        return;
    if (!crumbs::buffer)
    {
        VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = 16;
        info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkMemoryRequirements req;
        if (vkCreateBuffer(HW.device, &info, nullptr, &crumbs::buffer) != VK_SUCCESS)
        {
            crumbs::failed = true;
            return;
        }
        vkGetBufferMemoryRequirements(HW.device, crumbs::buffer, &req);
        if (!vk_memory_allocate(req, vk_memory_usage::host, crumbs::memory) || !crumbs::memory.mapped ||
            vkBindBufferMemory(HW.device, crumbs::buffer, crumbs::memory.memory, crumbs::memory.offset) != VK_SUCCESS)
        {
            crumbs::failed = true;
            return;
        }
        std::memset(crumbs::memory.mapped, 0, 16);
    }
    const u32 frame = Device.dwFrame & 0xFFFFFF;
    if (frame != crumbs::frame)
    {
        crumbs::frame = frame;
        crumbs::index = 0;
        crumbs::labelFrame[frame & 1] = frame;
    }
    if (crumbs::index >= crumbs::PASSES)
        return;
    const u32 i = crumbs::index++;
    vk_texture info;
    pcstr target = c.passColor[0] && vk_texture_info(c.passColor[0], info) && info.name.c_str() ? info.name.c_str() :
        c.passDirect ? "экран" : c.passDepth ? "только глубина" : "?";
    xr_sprintf(crumbs::labels[frame & 1][i], "%s, целей %u%s, конец: %s", target,
        u32(!!c.passColor[0]) + u32(!!c.passColor[1]) + u32(!!c.passColor[2]), c.passDepth ? " + глубина" : "", why);
    vkCmdFillBuffer(c.cmd, crumbs::buffer, 0, 4, (frame << 8) | (i + 1));
}

void pass_end(vk_context& c, pcstr why = "?")
{
    vk_backend_data& b = B();
    if (!c.passOpen || c.secondary)
        return;
    c.passSecondary = false;
    if (c.passElideSlot >= 0)
    {
        vk_context::elide_entry& e = c.elide[c.passElideSlot];
        if (c.passDepthUsed)
            e.quiet = 0;
        else if (e.quiet < 1000000)
            ++e.quiet;
    }
    c.passElideSlot = -1;
    c.passDepthElided = false;
    c.passDepthUsed = false;
    if (c.passScene)
        xr_strcpy(g_scene_end_why, why);
    if (g_vk_profile)
        xr_strcpy(c.tsEndWhy, why);
    if (g_vk_trace)
        Msg("~ Vulkan: конец прохода (%s)", why);
    if (c.occOpen >= 0)
    {
        vkCmdEndQuery(c.cmd, b.occPool, HW.frameSlot * vk_backend_data::TS_MAX + u32(c.occOpen));
        c.occDone = c.occOpen;
        c.occOpen = -1;
    }
    query_finish(c);
    if (c.passDirect)
    {
        vkCmdEndRenderPass(c.cmd);
        c.passDirect = false;
        c.passScene = false;
    }
    else if (HW.legacyRendering)
        vkCmdEndRenderPass(c.cmd);
    else
        HW.cmdEndRendering(c.cmd);
    c.passOpen = false;
#if defined(XR_PLATFORM_ANDROID)
    if (&c == &imm())
        crumbs_mark(c, why);
#endif

    const u32 readAfter = b.readAfterCount.load(std::memory_order_acquire);
    const auto read_after = [&](GLuint id)
    {
        if (!id)
            return;
        for (u32 i = 0; i < readAfter; ++i)
        {
            if (b.readAfter[i].load(std::memory_order_relaxed) == id)
            {
                vk_texture_barrier(c.cmd, id, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
                return;
            }
        }
    };
    if (readAfter)
    {
        for (const GLuint id : c.passColor)
            read_after(id);
        read_after(c.passDepth);
    }
    c.boundPipeline = VK_NULL_HANDLE;
    c.boundVertexBuffer = VK_NULL_HANDLE;
    c.boundVertexBuffer2 = VK_NULL_HANDLE;
    c.boundIndexBuffer = VK_NULL_HANDLE;
}

// Метка времени видеочипа; label -- что за отрезок она закрывает. Метки всех
// контекстов лежат в одном пуле; порядок на видеочипе восстанавливается по времени.
void ts_write(vk_context& c, pcstr label)
{
    vk_backend_data& b = B();
    if (!g_vk_profile || !b.tsPool || !c.recording)
        return;
    const u32 slot = HW.frameSlot;
    const u32 n = b.tsCount[slot].fetch_add(1);
    if (n >= vk_backend_data::TS_MAX)
        return;
    vkCmdWriteTimestamp(c.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, b.tsPool, slot * vk_backend_data::TS_MAX + n);
    xr_sprintf(b.tsLabel[slot][n], "к%u %s [%u: %s] <%s> z%x см%u маск%u беззап%u траф%u", c.id, label, c.tsPassDraws,
        c.tsPassProgs, c.tsEndWhy, c.stZ, c.stBlend, c.stMask, c.stNoZW, c.stStencil);
    c.stZ = c.stBlend = c.stMask = c.stNoZW = c.stStencil = 0;
    b.tsOccOf[slot][n] = c.occDone;
    c.occDone = -1;
    c.tsEndWhy[0] = 0;
    c.tsPassDraws = 0;
    c.tsPassProgs[0] = 0;
}

// Время кадра на видеочипе (perf_report): прошлый кадр этого слота уже дождались (ограждение), его метки готовы.
// Две метки на кадр против тысячи у vk_profile -- замер почти ничего не стоит и включён всегда.
void gpu_frame_begin(vk_context& c) // change
{
#if defined(XR_PLATFORM_ANDROID)
    vk_backend_data& b = B();
    if (!b.gpuFramePool)
        return;
    const u32 slot = HW.frameSlot;
    if (b.gpuFrameWritten[slot])
    {
        u64 values[2]{};
        if (vkGetQueryPoolResults(HW.device, b.gpuFramePool, slot * 2, 2, sizeof(values), values, sizeof(u64),
                VK_QUERY_RESULT_64_BIT) == VK_SUCCESS && values[1] > values[0])
        {
            g_perf_gpu_ms = float(double(values[1] - values[0]) * double(HW.gpuProperties.limits.timestampPeriod) / 1e6);
        }
        b.gpuFrameWritten[slot] = false;
    }
    b.gpuFrameStarted[slot] = false;
    if (g_perf_report <= 0)
    {
        g_perf_gpu_ms = -1.f;
        return;
    }
    vkCmdResetQueryPool(c.cmd, b.gpuFramePool, slot * 2, 2);
    vkCmdWriteTimestamp(c.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, b.gpuFramePool, slot * 2);
    b.gpuFrameStarted[slot] = true;
#else
    (void)c;
#endif  
}  // this block

void gpu_frame_end(vk_context& c)
{
    vk_backend_data& b = B();
    const u32 slot = HW.frameSlot;
    if (!b.gpuFramePool || !b.gpuFrameStarted[slot])
        return;
    vkCmdWriteTimestamp(c.cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, b.gpuFramePool, slot * 2 + 1);
    b.gpuFrameStarted[slot] = false;
    b.gpuFrameWritten[slot] = true;
}

// Результаты прошлого использования слота: ограждение уже дождались.
void ts_collect(vk_context& c)
{
    gpu_frame_begin(c);
    vk_backend_data& b = B();
    const u32 slot = HW.frameSlot;
    const u32 n = std::min(b.tsCount[slot].load(), vk_backend_data::TS_MAX);
    if (b.tsPool && n >= 2)
    {
        u64 values[vk_backend_data::TS_MAX]{};
        if (vkGetQueryPoolResults(HW.device, b.tsPool, slot * vk_backend_data::TS_MAX, n, sizeof(values), values,
                sizeof(u64), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
        {
            u32 order[vk_backend_data::TS_MAX];
            for (u32 i = 0; i < n; ++i)
                order[i] = i;
            std::stable_sort(order, order + n, [&](u32 l, u32 r) { return values[l] < values[r]; });
            u64 samples[vk_backend_data::TS_MAX]{};
            const u32 occN = std::min(b.occCount[slot].load(), vk_backend_data::TS_MAX);
            if (b.occPool && occN)
            {
                vkGetQueryPoolResults(HW.device, b.occPool, slot * vk_backend_data::TS_MAX, occN, sizeof(samples),
                    samples, sizeof(u64), VK_QUERY_RESULT_64_BIT);
            }
            const double period = double(HW.gpuProperties.limits.timestampPeriod) / 1e6; // нс -> мс
            for (u32 i = 1; i < n; ++i)
            {
                const double ms = double(values[order[i]] - values[order[i - 1]]) * period;
                pcstr label = b.tsLabel[slot][order[i]];
                const s32 occ = b.tsOccOf[slot][order[i]];
                const double px = occ >= 0 && u32(occ) < occN ? double(samples[occ]) : 0.0;
                auto it = std::find_if(b.tsAcc.begin(), b.tsAcc.end(), [&](const auto& e) { return e.label == label; });
                if (it == b.tsAcc.end())
                    b.tsAcc.push_back({ label, ms, px });
                else
                {
                    it->ms += ms;
                    it->samples += px;
                }
            }
            if (++b.tsFrames >= 30)
            {
                double total = 0;
                for (const auto& e : b.tsAcc)
                    total += e.ms;
                Msg("* Vulkan: видеочип %.2f мс на кадр по проходам:", total / b.tsFrames);
                for (const auto& e : b.tsAcc)
                {
                    if (e.ms / b.tsFrames >= 0.05)
                        Msg("*   %5.2f  %5.2fM  %s", e.ms / b.tsFrames, e.samples / b.tsFrames / 1e6, e.label.c_str());
                }
                b.tsAcc.clear();
                b.tsFrames = 0;
            }
        }
    }
    b.tsCount[slot] = 0;
    b.occCount[slot] = 0;
    if (b.tsPool && g_vk_profile)
    {
        vkCmdResetQueryPool(c.cmd, b.tsPool, slot * vk_backend_data::TS_MAX, vk_backend_data::TS_MAX);
        b.occPool = (g_vk_exp & 64) && b.occPoolShaded ? b.occPoolShaded : b.occPoolSamples;
        if (b.occPool)
            vkCmdResetQueryPool(c.cmd, b.occPool, slot * vk_backend_data::TS_MAX, vk_backend_data::TS_MAX);
        xr_strcpy(c.tsOpen, "до первого прохода");
        ts_write(c, "начало");
    }
}

// Ожидание потока кадра: в профиль и в счёт ожиданий кадра для ADPF.
void frame_wait(u64& profileTicks, u64 started)
{
    const u64 spent = CPU::QPC() - started;
    if (g_vk_profile)
        profileTicks += spent;
#if defined(XR_PLATFORM_ANDROID)
    g_frame_wait_ticks += spent;
#endif
}

// Начало кадра: общее на все контексты делается один раз.
void frame_start()
{
    vk_backend_data& b = B();
    CHW::FrameContext& frame = HW.frames[HW.frameSlot];
    const u64 fenceStarted = CPU::QPC();
    vk_wait_fence(frame.fence, "ожидание кадра");
    frame_wait(b.fenceTicks, fenceStarted);
    vkResetFences(HW.device, 1, &frame.fence);

    {
        std::scoped_lock guard(b.orderLock);
        b.order.clear();
        b.pending.clear();
        b.pendingTouchedCount = 0;
        b.pendingTouchedOverflow = false;
    }

    b.drawTicks = 0;
    b.textureTicks = 0;
    b.descriptorTicks = 0;
    b.pipelineTicks = 0;
    b.stateTicks = 0;
    b.acquireTicks = 0;
    b.submitTicks = 0;
    b.presentTicks = 0;
    b.fenceTicks = 0;
    b.queryIssued = 0;
    b.queryAnswered = 0;
    b.queryHidden = 0;
}

// Запись контекста: свой буфер команд и свои кэши на этот кадр.
VkCommandBuffer context_begin(vk_context& c)
{
    vk_backend_data& b = B();
    if (!b.initialized || !HW.device)
        return VK_NULL_HANDLE;
    if (c.recording)
        return c.cmd;

    // Первым в кадре приходит поток кадра -- он и делает общую часть.
    if (c.id == CHW::IMM_CTX_ID && c.frame != b.frame)
        frame_start();

    vk_context::frame_commands& commands = c.commands[HW.frameSlot];
    if (!commands.pool)
    {
        VkCommandPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        poolInfo.queueFamilyIndex = HW.queueFamily;
        if (!vk_ok(vkCreateCommandPool(HW.device, &poolInfo, nullptr, &commands.pool), "vkCreateCommandPool"))
            return VK_NULL_HANDLE;
    }

    // Новый кадр в этом слоте -- все буферы контекста свободны разом.
    if (c.frame != b.frame)
    {
        c.frame = b.frame;
        vkResetCommandPool(HW.device, commands.pool, 0);
        commands.used = 0;
        commands.secondaryUsed = 0;

        vk_slot& slot = c.slots[HW.frameSlot];
        for (VkDescriptorPool pool : slot.pools)
            vkResetDescriptorPool(HW.device, pool, 0);
        slot.pool = 0;
        for (vk_arena& arena : slot.arenas)
            arena.used = 0;
        slot.arena = 0;

        if (c.setsGeneration != b.setsGeneration.load())
            descriptor_cache_drop(c);

        c.draws = 0;
        c.passes = 0;
        c.skipped = 0;
        c.clearsOnLoad = 0;
        c.setReused = 0;
    }

    if (c.secondary)
    {
        // Вторичный буфер: проход уже открыт потоком кадра, буфер его продолжает.
        const vk_backend_data::secondary_pass& sp = b.secondaryPass;
        if (commands.secondaryUsed >= commands.secondaries.size())
        {
            VkCommandBufferAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
            allocInfo.commandPool = commands.pool;
            allocInfo.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY;
            allocInfo.commandBufferCount = 1;
            VkCommandBuffer fresh = VK_NULL_HANDLE;
            if (!vk_ok(vkAllocateCommandBuffers(HW.device, &allocInfo, &fresh), "vkAllocateCommandBuffers"))
                return VK_NULL_HANDLE;
            commands.secondaries.push_back(fresh);
        }
        c.cmd = commands.secondaries[commands.secondaryUsed++];

        VkCommandBufferInheritanceRenderingInfo rendering{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_RENDERING_INFO };
        rendering.colorAttachmentCount = COLOR_SLOTS;
        rendering.pColorAttachmentFormats = sp.colorFormat;
        rendering.depthAttachmentFormat = sp.depthFormat;
        rendering.stencilAttachmentFormat = sp.stencilFormat;
        rendering.rasterizationSamples = VkSampleCountFlagBits(sp.samples);
        VkCommandBufferInheritanceInfo inheritance{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO };
        if (HW.legacyRendering)
        {
            inheritance.renderPass = sp.legacyPass;
            inheritance.subpass = 0;
        }
        else
            inheritance.pNext = &rendering;
        VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT | VK_COMMAND_BUFFER_USAGE_RENDER_PASS_CONTINUE_BIT;
        beginInfo.pInheritanceInfo = &inheritance;
        vkBeginCommandBuffer(c.cmd, &beginInfo);
        c.touchedCount = 0;
        c.touchedOverflow = false;

        c.owner.store(this_thread());
        t_context = c.id;
        c.recording = true;
        c.clearPending = false;
        c.passOpen = true;
        c.passDirect = false;
        c.passScene = false;
        c.passVrs = false;
        c.passSecondary = false;
        c.occOpen = -1;
        std::memcpy(c.passColor, sp.color, sizeof(c.passColor));
        c.passDepth = sp.depth;
        std::memcpy(c.passColorFormat, sp.colorFormat, sizeof(c.passColorFormat));
        c.passDepthFormat = sp.depthFormat;
        c.passSamples = sp.samples;
        c.passWidth = sp.width;
        c.passHeight = sp.height;
        c.passSmap = sp.smap;
        c.passProjector = sp.projector;
        c.boundPipeline = VK_NULL_HANDLE;
        c.boundVertexBuffer = VK_NULL_HANDLE;
        c.boundVertexBuffer2 = VK_NULL_HANDLE;
        c.boundIndexBuffer = VK_NULL_HANDLE;
        c.state_cache = vk_context::dynamic_state{};
        c.lastInputs = vk_context::draw_inputs{};
        c.setCached = VK_NULL_HANDLE;
        c.boundSet = VK_NULL_HANDLE;
        c.boundOffset = u32(-1);
        c.lastProgramId = 0;
        c.lastProgram = nullptr;
        c.lastPipeline = VK_NULL_HANDLE;
        ++c.passes;
        return c.cmd;
    }

    if (commands.used >= commands.buffers.size())
    {
        VkCommandBufferAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
        allocInfo.commandPool = commands.pool;
        allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        VkCommandBuffer fresh = VK_NULL_HANDLE;
        if (!vk_ok(vkAllocateCommandBuffers(HW.device, &allocInfo, &fresh), "vkAllocateCommandBuffers"))
            return VK_NULL_HANDLE;
        commands.buffers.push_back(fresh);
    }
    c.cmd = commands.buffers[commands.used++];

    VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(c.cmd, &beginInfo);
    c.touchedCount = 0;
    c.touchedOverflow = false;

    c.recording = true;
    if (c.id == CHW::IMM_CTX_ID && c.frameTs != b.frame)
    {
        c.frameTs = b.frame;
        ts_collect(c);
    }
    else if (g_vk_profile)
    {
        ts_write(c, "перерыв (до начала буфера)");
        xr_strcpy(c.tsOpen, "начало буфера");
    }
    c.recording = false;

    // Места запросов этого кадра освобождаются в потоке кадра: ответы прошлого
    // кадра движок ещё читает, и они лежат в другой половине.
    if (c.id == CHW::IMM_CTX_ID && b.queryPool && b.queryNext / QUERY_SLOTS != HW.frameSlot % 2)
    {
        const u32 half = HW.frameSlot % 2;
        vkCmdResetQueryPool(c.cmd, b.queryPool, half * QUERY_SLOTS, QUERY_SLOTS);
        if (g_vk_qscan)
        {
            for (auto& query : b.queries)
                if (query.second.written && query.second.slot / QUERY_SLOTS == half)
                    query.second.written = false;
            b.queriesWritten.clear();
        }
        size_t keep = 0;
        for (const auto& entry : b.queriesWritten)
        {
            // Устаревшие записи (запрос выдан заново -- место в пуле другое) выбрасываются: раньше список рос без предела.
            const auto it = b.queries.find(entry.first);
            if (it == b.queries.end() || !it->second.written || it->second.slot != entry.second)
                continue;
            if (it->second.slot / QUERY_SLOTS == half)
                it->second.written = false;
            else
                b.queriesWritten[keep++] = entry;
        }
        b.queriesWritten.resize(keep);
        b.queryNext = half * QUERY_SLOTS;
        b.queryActive = -1;
        b.queryPending = 0;
    }

    c.owner.store(this_thread());
    t_context = c.id;
    c.recording = true;
    c.passOpen = false;
    c.boundPipeline = VK_NULL_HANDLE;
    c.boundVertexBuffer = VK_NULL_HANDLE;
    c.boundVertexBuffer2 = VK_NULL_HANDLE;
    c.boundIndexBuffer = VK_NULL_HANDLE;
    c.state_cache = vk_context::dynamic_state{};
    c.lastInputs = vk_context::draw_inputs{};
    c.setCached = VK_NULL_HANDLE;
    c.boundSet = VK_NULL_HANDLE;
    c.boundOffset = u32(-1);
    c.lastProgramId = 0;
    c.lastProgram = nullptr;
    c.lastPipeline = VK_NULL_HANDLE;
    return c.cmd;
}

// Запись контекста закончена: её буфер встаёт в очередь кадра.
//
// Вызывающий держит orderLock: закрывать запись из двух потоков разом нельзя --
// командный буфер этого не терпит, и драйвер падает.
void context_finish_locked(vk_context& c)
{
    vk_backend_data& b = B();
    // Отложенные очистки исполнены раньше, вне замка (imm_sync, конец
    // контекста, вывод). Сюда доходит только запись, уже открытая, -- открытие
    // прохода в ней замка не берёт.
    if (c.clearPending && c.recording)
        pending_flush(c, "конец записи");
    if (!c.recording)
        return;
    pass_end(c, "конец буфера");
    ts_write(c, c.tsOpen);
    xr_strcpy(c.tsOpen, "после конца буфера");
    vkEndCommandBuffer(c.cmd);
    c.recording = false;
    b.order.push_back(c.cmd);
}

void context_finish(vk_context& c)
{
    std::scoped_lock guard(B().orderLock);
    context_finish_locked(c);
}

// Поток кадра дошёл до следующей команды: если параллельные контексты успели
// дописаться, их буферы встают в очередь перед тем, что он запишет дальше.
// Разрез делает он сам -- рабочий поток не знает, в каком состоянии его запись.
void imm_sync()
{
    vk_backend_data& b = B();
    vk_context& c = imm();
    // Отложенная очистка потока кадра записана раньше, чем встанут буферы
    // параллельных контекстов, -- и исполниться должна раньше них. Под замком
    // её не исполнить: открытие записи само может его взять (frame_start).
    // Буферы, записанные параллельно, от этой очистки не зависят -- движок не
    // ждал их, когда её отдавал, -- кроме случая, когда они касаются тех же
    // целей: тогда она исполняется, как и была записана, раньше них.
    if (c.clearPending)
    {
        bool overlap = false;
        {
            std::scoped_lock guard(b.orderLock);
            if (!b.pending.empty())
            {
                overlap = b.pendingTouchedOverflow;
                for (u32 j = 0; j < b.pendingTouchedCount && !overlap; ++j)
                {
                    const GLuint id = b.pendingTouched[j];
                    overlap = id == c.clearDepthTarget || id == c.clearColorTarget[0] ||
                        id == c.clearColorTarget[1] || id == c.clearColorTarget[2];
                }
            }
        }
        if (overlap)
            pending_flush(c, "поток кадра");
    }

    std::scoped_lock guard(b.orderLock);
    if (b.pending.empty())
        return;

    if (c.recording)
        context_finish_locked(c);
    for (VkCommandBuffer cmd : b.pending)
        b.order.push_back(cmd);
    b.pending.clear();
    b.pendingTouchedCount = 0;
    b.pendingTouchedOverflow = false;
}

// Проход по набору целей. Открывается лениво: смена целей без отрисовки не
// стоит ничего, а это половина обращений к целям за кадр.
// Чем очистить цели при открытии прохода. Плиточному ускорителю это значит
// «плитки не читать»: содержимое всё равно пойдёт под замену.
struct vk_pass_clear
{
    const Fcolor* color{};
    const float* depth{};
    const u8* stencil{};
};

// Проходы и кадровые буферы для итогового прохода прямо в экран: пересоздаются
// вместе с цепочкой показа (Reset её пересоздаёт после простоя видеочипа).
bool direct_prepare()
{
    vk_backend_data& b = B();
    vk_backend_data::direct_screen& d = b.direct;
    if (d.failed)
        return false;
    if (d.passLoad && d.swapchain == HW.swapchain && d.serial == HW.swapchainSerial && d.format == HW.swapchainFormat &&
        d.framebuffers.size() == HW.swapchainViews.size())
        return true;

    // Цепочка другая -- картинка, полученная из прежней, недействительна.
    d.active = false;
    d.started = false;

    for (VkFramebuffer framebuffer : d.framebuffers)
        vkDestroyFramebuffer(HW.device, framebuffer, nullptr);
    d.framebuffers.clear();
    if (d.format != HW.swapchainFormat)
    {
        if (d.passClear)
            vkDestroyRenderPass(HW.device, d.passClear, nullptr);
        if (d.passLoad)
            vkDestroyRenderPass(HW.device, d.passLoad, nullptr);
        if (d.passPresent)
            vkDestroyRenderPass(HW.device, d.passPresent, nullptr);
        d.passClear = d.passLoad = d.passPresent = VK_NULL_HANDLE;
    }

    if (!d.passLoad)
    {
        for (int i = 0; i < (HW.legacyRendering ? 3 : 2); ++i)
        {
            const bool first = i == 0;
            const bool present = i == 2; // запасной путь: вывод кадра, прежнее содержимое не нужно
            VkAttachmentDescription attachment{};
            attachment.format = HW.swapchainFormat;
            attachment.samples = VK_SAMPLE_COUNT_1_BIT;
            attachment.loadOp = first ? VK_ATTACHMENT_LOAD_OP_CLEAR
                : present             ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                      : VK_ATTACHMENT_LOAD_OP_LOAD;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            attachment.initialLayout = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

            // Проход в экран -- одно вложение: число целей прохода, смешивания конвейера (pipeline_build, key.renderPass)
            // и вложений совпадает. Раньше было три слота с пустыми ссылками -- на PowerVR/Unisoc (itel) драйвер падал
            // внутри vkCreateGraphicsPipelines на первом конвейере меню.
            const VkAttachmentReference refs[1] = { { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL } };
            VkSubpassDescription subpass{};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = refs;

            // Картинку экрана ждут на выводе цвета -- там же, где кадр ждёт
            // её получения (семафор в vkQueueSubmit).
            VkSubpassDependency dependency{};
            dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
            dependency.dstSubpass = 0;
            dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dependency.srcAccessMask = (first || present) ? 0 : VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

            VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
            // Без этого флага драйвер поворот не делает: область прохода
            // (альбомная) не влезала в кадровый буфер экрана (портретный),
            // и на экран не попадало ничего.
            if (HW.hasRenderPassTransform)
                info.flags = VK_RENDER_PASS_CREATE_TRANSFORM_BIT_QCOM;
            info.attachmentCount = 1;
            info.pAttachments = &attachment;
            info.subpassCount = 1;
            info.pSubpasses = &subpass;
            info.dependencyCount = 1;
            info.pDependencies = &dependency;
            if (!vk_ok(vkCreateRenderPass(HW.device, &info, nullptr,
                           first ? &d.passClear : present ? &d.passPresent : &d.passLoad),
                    "vkCreateRenderPass (итоговый проход)"))
            {
                d.failed = true;
                return false;
            }
        }
    }

    d.framebuffers.resize(HW.swapchainViews.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < HW.swapchainViews.size(); ++i)
    {
        VkFramebufferCreateInfo info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        info.renderPass = d.passLoad;
        info.attachmentCount = 1;
        info.pAttachments = &HW.swapchainViews[i];
        info.width = HW.swapchainExtent.width;
        info.height = HW.swapchainExtent.height;
        info.layers = 1;
        if (!vk_ok(vkCreateFramebuffer(HW.device, &info, nullptr, &d.framebuffers[i]),
                "vkCreateFramebuffer (итоговый проход)"))
        {
            d.failed = true;
            return false;
        }
    }
    d.swapchain = HW.swapchain;
    d.serial = HW.swapchainSerial;
    d.format = HW.swapchainFormat;
    return true;
}

// Проходы, глубина и кадровые буферы мира прямо в экран. Пересоздаются при смене цепочки, формата глубины или
// размера (глубина -- размера картинки цепочки: с поворотом драйвером это повёрнутый размер).
bool scene_prepare(VkFormat depthFormat)
{
    vk_backend_data::direct_screen& d = B().direct;
    if (d.sceneClear && d.sceneSwapchain == HW.swapchain && d.sceneSerial == d.serial &&
        d.sceneDepthFormat == depthFormat && d.sceneDepthStored == g_vk_scene_depth_store && d.sceneFramebuffers.size() == HW.swapchainViews.size() &&
        d.sceneDepthExtent.width == HW.swapchainExtent.width && d.sceneDepthExtent.height == HW.swapchainExtent.height)
        return true;

    if (d.sceneClear || d.sceneDepth)
        vk_device_wait_idle();
    for (VkFramebuffer framebuffer : d.sceneFramebuffers)
        vkDestroyFramebuffer(HW.device, framebuffer, nullptr);
    d.sceneFramebuffers.clear();
    if (d.sceneClear)
        vkDestroyRenderPass(HW.device, d.sceneClear, nullptr);
    if (d.sceneLoad)
        vkDestroyRenderPass(HW.device, d.sceneLoad, nullptr);
    d.sceneClear = d.sceneLoad = VK_NULL_HANDLE;
    if (d.sceneDepthView)
        vkDestroyImageView(HW.device, d.sceneDepthView, nullptr);
    if (d.sceneDepth)
    {
        vkDestroyImage(HW.device, d.sceneDepth, nullptr);
        vk_memory_free(d.sceneDepthMemory);
    }
    d.sceneDepthView = VK_NULL_HANDLE;
    d.sceneDepth = VK_NULL_HANDLE;

    const auto fail = [&](pcstr what)
    {
        Msg("! Vulkan: мир прямо в экран не собран (%s) -- прежний путь", what);
        g_vk_direct_scene = 0;
        return false;
    };

    VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = depthFormat;
    imageInfo.extent = { HW.swapchainExtent.width, HW.swapchainExtent.height, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!vk_ok(vkCreateImage(HW.device, &imageInfo, nullptr, &d.sceneDepth), "vkCreateImage (глубина мира в экран)"))
        return fail("глубина");
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(HW.device, d.sceneDepth, &requirements);
    if (!vk_memory_allocate(requirements, vk_memory_usage::device, d.sceneDepthMemory, false))
    {
        vkDestroyImage(HW.device, d.sceneDepth, nullptr);
        d.sceneDepth = VK_NULL_HANDLE;
        return fail("память глубины");
    }
    vkBindImageMemory(HW.device, d.sceneDepth, d.sceneDepthMemory.memory, d.sceneDepthMemory.offset);
    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image = d.sceneDepth;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = depthFormat;
    viewInfo.subresourceRange = { vk_format_has_stencil(depthFormat)
            ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)
            : VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT),
        0, 1, 0, 1 };
    if (!vk_ok(vkCreateImageView(HW.device, &viewInfo, nullptr, &d.sceneDepthView), "vkCreateImageView (глубина мира)"))
        return fail("представление глубины");

    for (int i = 0; i < 2; ++i)
    {
        const bool first = i == 0;
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = HW.swapchainFormat;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = first ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[1].format = depthFormat;
        attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = first ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        // Глубина нужна только внутри прохода мира: после него её никто не читает -- в память не выгружается.
        attachments[1].storeOp = g_vk_scene_depth_store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].stencilLoadOp = first ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[1].stencilStoreOp = g_vk_scene_depth_store ? VK_ATTACHMENT_STORE_OP_STORE : VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = first ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        // Мир в экран -- одно цветовое вложение (см. итоговый проход выше): число целей совпадает с pipeline_build.
        const VkAttachmentReference refs[1] = { { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL } };
        const VkAttachmentReference depthRef{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = refs;
        subpass.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependency.dstStageMask = dependency.srcStageMask;
        dependency.srcAccessMask = first ? 0
            : (VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
        if (HW.hasRenderPassTransform)
            info.flags = VK_RENDER_PASS_CREATE_TRANSFORM_BIT_QCOM;
        info.attachmentCount = 2;
        info.pAttachments = attachments;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        info.dependencyCount = 1;
        info.pDependencies = &dependency;
        if (!vk_ok(vkCreateRenderPass(HW.device, &info, nullptr, first ? &d.sceneClear : &d.sceneLoad),
                "vkCreateRenderPass (мир в экран)"))
            return fail("render pass");
    }

    d.sceneFramebuffers.resize(HW.swapchainViews.size(), VK_NULL_HANDLE);
    for (size_t i = 0; i < HW.swapchainViews.size(); ++i)
    {
        const VkImageView views[2] = { HW.swapchainViews[i], d.sceneDepthView };
        VkFramebufferCreateInfo info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        info.renderPass = d.sceneLoad;
        info.attachmentCount = 2;
        info.pAttachments = views;
        info.width = HW.swapchainExtent.width;
        info.height = HW.swapchainExtent.height;
        info.layers = 1;
        if (!vk_ok(vkCreateFramebuffer(HW.device, &info, nullptr, &d.sceneFramebuffers[i]),
                "vkCreateFramebuffer (мир в экран)"))
            return fail("кадровый буфер");
    }
    d.sceneSwapchain = HW.swapchain;
    d.sceneSerial = d.serial;
    d.sceneDepthFormat = depthFormat;
    d.sceneDepthStored = g_vk_scene_depth_store;
    d.sceneDepthExtent = HW.swapchainExtent;
    return true;
}

// Можно ли итоговому проходу в цель target рисовать прямо в экран: проход
// вывода ничего, кроме поворота и переворота, делать не должен (гамма,
// карта частоты закраски, растяжка), и кадр не нужен снимку.
// Гамма, контраст, яркость или баланс цвета заданы игроком не по умолчанию.
static bool gamma_active()
{
    static constexpr float identity[8] = { 1.f, 0.5f, 0.5f, 0.f, 1.f, 1.f, 1.f, 1.f };
    for (int i = 0; i < 8; ++i)
    {
        if (i != 3 && std::abs(g_vk_gamma[i] - identity[i]) > 1e-4f)
            return true;
    }
    return false;
}

bool direct_eligible(const vk_texture& target)
{
    if (!g_vk_direct || g_vk_vrs || g_vk_capture_pending || !HW.SwapchainUsable() || target.samples > 1)
        return false;
    if (gamma_active())
        return false;
    const VkSurfaceTransformFlagBitsKHR transform = HW.swapchainTransform;
    const bool quarter = transform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
        transform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    if (transform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR && transform != VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR &&
        !quarter)
        return false;
    if (transform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR && !HW.hasRenderPassTransform)
        return false;
    const u32 width = quarter ? HW.swapchainExtent.height : HW.swapchainExtent.width;
    const u32 height = quarter ? HW.swapchainExtent.width : HW.swapchainExtent.height;
    return width == target.width && height == target.height;
}

// Картинка экрана -- уже сейчас, а не в конце кадра: итоговый проход рисует в неё.
bool direct_acquire()
{
    vk_backend_data& b = B();
    CHW::FrameContext& frame = HW.frames[HW.frameSlot];
    u32 index = 0;
    const u64 started = CPU::QPC();
    const VkResult result =
        vkAcquireNextImageKHR(HW.device, HW.swapchain, UINT64_MAX, frame.imageAcquired, VK_NULL_HANDLE, &index);
    frame_wait(b.acquireTicks, started);
    g_spike_acquire_ticks = CPU::QPC() - started;
    vk_diag_acquire(result);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR)
    {
        HW.SwapchainLost();
        return false;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
    {
        vk_ok(result, "vkAcquireNextImageKHR (итоговый проход)");
        return false;
    }
    if (index >= b.direct.framebuffers.size())
        return false;
    b.direct.imageIndex = index;
    b.direct.active = true;
    b.direct.started = false;
    return true;
}

// --- Запасной путь: классические render pass и imageless framebuffer ---
//
// Проход описывается форматами и операциями загрузки/выгрузки; для конвейера
// важны только форматы (совместимость проходов), для начала прохода -- всё.
// Кадровый буфер без изображений (imageless) зависит лишь от форматов и
// размера: представления подставляются при начале прохода, и пересоздавать
// его при смене текстуры не нужно.
struct vk_legacy_compat
{
    VkFormat color[COLOR_SLOTS];
    VkFormat depth;
    u32 samples;
};

struct vk_legacy_pass_key
{
    vk_legacy_compat compat;
    u32 colorOps[COLOR_SLOTS]; // загрузка | выгрузка << 8
    u32 depthOps;              // глубина: загрузка | выгрузка << 8; трафарет: << 16 и << 24
};

struct vk_legacy_fb_key
{
    vk_legacy_compat compat;
    u32 width;
    u32 height;
    VkImageView views[COLOR_SLOTS + 1]; // только без imageless framebuffer (HW.imagelessFramebuffer == false)
};

template <typename T>
struct vk_bytes_hash
{
    size_t operator()(const T& key) const
    {
        const auto* bytes = reinterpret_cast<const u8*>(&key);
        u64 hash = 1469598103934665603ull;
        for (size_t i = 0; i < sizeof(key); ++i)
        {
            hash ^= bytes[i];
            hash *= 1099511628211ull;
        }
        return size_t(hash);
    }
};

template <typename T>
struct vk_bytes_equal
{
    bool operator()(const T& a, const T& b) const { return 0 == std::memcmp(&a, &b, sizeof(T)); }
};

struct vk_legacy_cache
{
    std::mutex lock;
    std::unordered_map<vk_legacy_pass_key, VkRenderPass, vk_bytes_hash<vk_legacy_pass_key>,
        vk_bytes_equal<vk_legacy_pass_key>> passes;
    std::unordered_map<vk_legacy_fb_key, VkFramebuffer, vk_bytes_hash<vk_legacy_fb_key>,
        vk_bytes_equal<vk_legacy_fb_key>> framebuffers;
};

vk_legacy_cache& legacy_cache()
{
    static vk_legacy_cache cache;
    return cache;
}
} // namespace (временно закрыт: функция ниже видна из vkResources.cpp)

void vk_defer_destroy_framebuffer(VkFramebuffer framebuffer);

// Изображение удаляется: кадровые буферы, которые на него ссылались (путь без imageless), -- тоже, но после того,
// как кадры в полёте их отработают.
void vk_backend_forget_view(VkImageView view)
{
    if (!view)
        return;
    vk_legacy_cache& cache = legacy_cache();
    std::scoped_lock guard(cache.lock);
    for (auto it = cache.framebuffers.begin(); it != cache.framebuffers.end();)
    {
        bool uses = false;
        for (VkImageView v : it->first.views)
            uses |= v == view;
        if (uses)
        {
            vk_defer_destroy_framebuffer(it->second);
            it = cache.framebuffers.erase(it);
        }
        else
            ++it;
    }
}

namespace
{

void legacy_cache_destroy()
{
    vk_legacy_cache& cache = legacy_cache();
    std::scoped_lock guard(cache.lock);
    for (auto& entry : cache.framebuffers)
        vkDestroyFramebuffer(HW.device, entry.second, nullptr);
    cache.framebuffers.clear();
    for (auto& entry : cache.passes)
        vkDestroyRenderPass(HW.device, entry.second, nullptr);
    cache.passes.clear();
}

VkRenderPass legacy_pass_get(const vk_legacy_pass_key& key)
{
    vk_legacy_cache& cache = legacy_cache();
    std::scoped_lock guard(cache.lock);
    const auto found = cache.passes.find(key);
    if (found != cache.passes.end())
        return found->second;

    VkAttachmentDescription attachments[COLOR_SLOTS + 1]{};
    VkAttachmentReference colorRefs[COLOR_SLOTS];
    VkAttachmentReference depthRef{};
    u32 count = 0;
    const VkSampleCountFlagBits samples = VkSampleCountFlagBits(std::max(key.compat.samples, 1u));
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
    {
        colorRefs[i] = { VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED };
        if (key.compat.color[i] == VK_FORMAT_UNDEFINED)
            continue;
        VkAttachmentDescription& a = attachments[count];
        a.format = key.compat.color[i];
        a.samples = samples;
        a.loadOp = VkAttachmentLoadOp(key.colorOps[i] & 0xFF);
        a.storeOp = VkAttachmentStoreOp((key.colorOps[i] >> 8) & 0xFF);
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        // Раскладку ставят барьеры движка до начала прохода (vk_texture_barrier),
        // как и в пути 1.3: проход её не меняет.
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorRefs[i] = { count, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
        ++count;
    }
    const bool hasDepth = key.compat.depth != VK_FORMAT_UNDEFINED;
    if (hasDepth)
    {
        VkAttachmentDescription& a = attachments[count];
        a.format = key.compat.depth;
        a.samples = samples;
        a.loadOp = VkAttachmentLoadOp(key.depthOps & 0xFF);
        a.storeOp = VkAttachmentStoreOp((key.depthOps >> 8) & 0xFF);
        a.stencilLoadOp = VkAttachmentLoadOp((key.depthOps >> 16) & 0xFF);
        a.stencilStoreOp = VkAttachmentStoreOp((key.depthOps >> 24) & 0xFF);
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthRef = { count, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL };
        ++count;
    }

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = COLOR_SLOTS;
    subpass.pColorAttachments = colorRefs;
    subpass.pDepthStencilAttachment = hasDepth ? &depthRef : nullptr;

    // Запись предыдущего прохода в те же вложения -- раньше загрузки и записи этого.
    // Раскладки и чтение шейдером до и после прохода по-прежнему ведут барьеры движка.
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependency.dstStageMask = dependency.srcStageMask;
    dependency.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    VkRenderPassCreateInfo info{ VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO };
    info.attachmentCount = count;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 1;
    info.pDependencies = &dependency;
    VkRenderPass pass = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateRenderPass(HW.device, &info, nullptr, &pass), "vkCreateRenderPass (запасной путь)"))
        return VK_NULL_HANDLE;
    cache.passes.emplace(key, pass);
    return pass;
}

VkFramebuffer legacy_framebuffer_get(VkRenderPass pass, const vk_legacy_compat& compat, u32 width, u32 height,
    const VkImageView* views, u32 viewCount)
{
    vk_legacy_cache& cache = legacy_cache();
    vk_legacy_fb_key key{};
    key.compat = compat;
    key.width = width;
    key.height = height;
    if (!HW.imagelessFramebuffer)
        for (u32 i = 0; i < viewCount && i < COLOR_SLOTS + 1; ++i)
            key.views[i] = views[i];
    std::scoped_lock guard(cache.lock);
    const auto found = cache.framebuffers.find(key);
    if (found != cache.framebuffers.end())
        return found->second;

    if (!HW.imagelessFramebuffer)
    {
        VkFramebufferCreateInfo info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
        info.renderPass = pass;
        info.attachmentCount = viewCount;
        info.pAttachments = views;
        info.width = width;
        info.height = height;
        info.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        if (!vk_ok(vkCreateFramebuffer(HW.device, &info, nullptr, &framebuffer), "vkCreateFramebuffer (запасной путь, с изображениями)"))
            return VK_NULL_HANDLE;
        cache.framebuffers.emplace(key, framebuffer);
        return framebuffer;
    }

    VkFramebufferAttachmentImageInfo images[COLOR_SLOTS + 1];
    VkFormat formats[COLOR_SLOTS + 1];
    u32 count = 0;
    const auto add = [&](VkFormat format, VkImageUsageFlags usage)
    {
        formats[count] = format;
        images[count] = VkFramebufferAttachmentImageInfo{ VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENT_IMAGE_INFO };
        images[count].usage = usage;
        images[count].width = width;
        images[count].height = height;
        images[count].layerCount = 1;
        images[count].viewFormatCount = 1;
        images[count].pViewFormats = &formats[count];
        ++count;
    };
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        if (compat.color[i] != VK_FORMAT_UNDEFINED)
            add(compat.color[i], vk_color_target_usage);
    if (compat.depth != VK_FORMAT_UNDEFINED)
        add(compat.depth, vk_depth_target_usage);

    VkFramebufferAttachmentsCreateInfo attachments{ VK_STRUCTURE_TYPE_FRAMEBUFFER_ATTACHMENTS_CREATE_INFO };
    attachments.attachmentImageInfoCount = count;
    attachments.pAttachmentImageInfos = images;
    VkFramebufferCreateInfo info{ VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO };
    info.pNext = &attachments;
    info.flags = VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT;
    info.renderPass = pass;
    info.attachmentCount = count;
    info.width = width;
    info.height = height;
    info.layers = 1;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateFramebuffer(HW.device, &info, nullptr, &framebuffer), "vkCreateFramebuffer (запасной путь)"))
        return VK_NULL_HANDLE;
    cache.framebuffers.emplace(key, framebuffer);
    return framebuffer;
}

bool pass_apply(vk_context& c, const GLuint color[COLOR_SLOTS], GLuint depth,
    const vk_pass_clear& clearIn = {}, bool secondaryContents = false)
{
    vk_backend_data& b = B();
    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return false;

    // Вторичный буфер пишет только в цели прохода, который его исполнит.
    if (c.secondary)
    {
        if (c.passDepth == depth && 0 == std::memcmp(c.passColor, color, sizeof(c.passColor)) && !clearIn.color &&
            !clearIn.depth && !clearIn.stencil)
            return true;
        static std::atomic<u32> reported{};
        if (reported.fetch_add(1) < 8)
            Msg("! Vulkan: вторичный буфер просит другие цели (%u/%u/%u, глубина %u) -- отрисовка пропущена", color[0],
                color[1], color[2], depth);
        return false;
    }
    // В проход для вторичных буферов своих отрисовок не пишут: он закрывается, следующий откроется загрузкой.
    if (c.passOpen && c.passSecondary)
        pass_end(c, "после вторичных буферов");

    if (!secondaryContents && c.passOpen && c.passDepth == depth &&
        0 == std::memcmp(c.passColor, color, sizeof(c.passColor)))
        return true;
    // Слияние проходов (4.10): отрисовка в подмножество целей открытого прохода (первая цель та же, лишние
    // вложения она не трогает) идёт в тот же проход. Раньше солнечный диск (generic0) между небом (generic0 +
    // generic1) и сведением кадра разрывал проход, и обе цели заново грузились из памяти.
    if (!secondaryContents && c.passOpen && !c.passDirect && g_vk_merge && depth && c.passDepth == depth && color[0] &&
        color[0] == c.passColor[0])
    {
        bool subset = true;
        for (u32 i = 1; i < COLOR_SLOTS; ++i)
            if (color[i] && color[i] != c.passColor[i])
                subset = false;
        if (subset && !c.clearPending)
            return true;
    }

    // Отложенная очистка этих же целей становится загрузкой прохода; чужая
    // исполняется сейчас, своим проходом, -- раньше всего, что будет дальше.
    vk_pass_clear clear = clearIn;
    Fcolor pendingColor;
    float pendingDepth = 1.f;
    u8 pendingStencil = 0;
    if (c.clearPending)
    {
        const bool samePending = c.clearDepthTarget == depth &&
            0 == std::memcmp(c.clearColorTarget, color, sizeof(c.clearColorTarget));
        if (samePending && !clearIn.color && !clearIn.depth && !clearIn.stencil)
        {
            c.clearPending = false;
            pendingColor = c.clearColorValue;
            pendingDepth = c.clearDepthValue;
            pendingStencil = c.clearStencilValue;
            clear.color = c.clearHasColor ? &pendingColor : nullptr;
            clear.depth = c.clearHasDepth ? &pendingDepth : nullptr;
            clear.stencil = c.clearHasStencil ? &pendingStencil : nullptr;
        }
        else if (pending_overlaps(c, color, depth))
            pending_flush(c, "другие цели");
        // Иначе проход её не касается, и она ждёт своего.
    }

    pass_end(c, "смена целей");

    vk_texture colorTexture[COLOR_SLOTS];
    bool hasColor[COLOR_SLOTS]{};
    u32 width = UINT32_MAX;
    u32 height = UINT32_MAX;
    bool any = false;

    for (u32 i = 0; i < COLOR_SLOTS; ++i)
    {
        hasColor[i] = color[i] && vk_texture_info(color[i], colorTexture[i]) && colorTexture[i].image;
        if (!hasColor[i])
            continue;
        width = std::min(width, colorTexture[i].width);
        height = std::min(height, colorTexture[i].height);
        any = true;
    }

    // Опыт: в проходе G-буфера -- третье вложение (накопитель, очистка в плитке, без выгрузки).
    GLuint colorExt[COLOR_SLOTS] = { color[0], color[1], color[2] };
    bool expExtra = false;
    if (g_vk_exp2 && hasColor[0] && hasColor[1] && !hasColor[2] && colorTexture[0].name.c_str() &&
        0 == xr_strcmp(colorTexture[0].name.c_str(), "$user$position") && g_exp2_accum &&
        vk_texture_info(g_exp2_accum, colorTexture[2]) && colorTexture[2].image)
    {
        hasColor[2] = true;
        colorExt[2] = g_exp2_accum;
        expExtra = true;
    }
    if (hasColor[0] && colorTexture[0].name.c_str() && 0 == xr_strcmp(colorTexture[0].name.c_str(), "$user$accum"))
        g_exp2_accum = color[0];
    vk_texture depthTexture;
    bool hasDepth = depth && vk_texture_info(depth, depthTexture) && depthTexture.image;
    if (hasDepth)
    {
        width = std::min(width, depthTexture.width);
        height = std::min(height, depthTexture.height);
        any = true;
    }

    if (!any || !width || !height)
        return false;

    // Мир кадра (R1 без пост-обработки) -- прямо в картинку экрана, с собственной глубиной.
    vk_backend_data::direct_screen& direct = b.direct;
    if (!secondaryContents && direct.sceneArmed && g_vk_direct_scene && &c == &imm() && color[0] && color[0] == direct.sceneRt && depth &&
        depth == direct.sceneZb && hasColor[0] && !hasColor[1] && !hasColor[2] && hasDepth && depthTexture.samples == 1 &&
        direct_eligible(colorTexture[0]) && direct_prepare() && scene_prepare(depthTexture.format) &&
        (direct.active || direct_acquire()))
    {
        if (direct.imageIndex >= direct.sceneFramebuffers.size() || !direct.sceneFramebuffers[direct.imageIndex])
        {
            direct.active = false;
            return false;
        }
        const bool first = !direct.started;
        // Проход мира закрылся посреди мира: глубина до разрыва в память не выгружена, после переоткрытия небо
        // рисуется поверх мира. Дальше глубина выгружается (проходы пересоберутся в следующем кадре).
        if (!first && !g_vk_scene_depth_store)
        {
            g_vk_scene_depth_store = 1;
            Msg("! Vulkan: проход мира в экран переоткрыт (%s) -- глубина мира теперь выгружается", g_scene_end_why);
        }
        VkClearValue clearValues[2]{};
        clearValues[0].color = clear.color
            ? VkClearColorValue{ { clear.color->r, clear.color->g, clear.color->b, clear.color->a } }
            : VkClearColorValue{ { 0.f, 0.f, 0.f, 1.f } };
        clearValues[1].depthStencil = { clear.depth ? *clear.depth : 1.0f, clear.stencil ? u32(*clear.stencil) : 0u };
        VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        begin.renderPass = first ? direct.sceneClear : direct.sceneLoad;
        begin.framebuffer = direct.sceneFramebuffers[direct.imageIndex];
        begin.renderArea = { { 0, 0 }, { width, height } }; // до поворота: его делает драйвер
        begin.clearValueCount = 2;
        begin.pClearValues = clearValues;
        VkRenderPassTransformBeginInfoQCOM transform{ VK_STRUCTURE_TYPE_RENDER_PASS_TRANSFORM_BEGIN_INFO_QCOM };
        transform.transform = HW.swapchainTransform;
        if (HW.hasRenderPassTransform)
            begin.pNext = &transform;

        // Текстуры, встреченные проходом мира не в раскладке для чтения (см. sceneRead), -- до прохода.
        {
            std::scoped_lock lock(b.sceneReadLock);
            for (u32 i = 0; i < b.sceneReadCount; ++i)
                vk_texture_barrier(cmd, b.sceneRead[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        }
        ts_write(c, c.tsOpen);
        if (g_vk_profile)
            xr_sprintf(c.tsOpen, "мир -> экран {%c}", first ? 'C' : 'L');
#if defined(XR_PLATFORM_ANDROID)
        xr_mark("vk: проход мир -> экран %ux%u", width, height);
#endif
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        direct.started = true;
        direct.sceneActive = true;

        for (u32 i = 0; i < COLOR_SLOTS; ++i)
            c.passColorFormat[i] = VK_FORMAT_UNDEFINED;
        c.passColorFormat[0] = HW.swapchainFormat;
        c.passDepthFormat = depthTexture.format;
        c.passSamples = 1;
        c.passSmap = false;
        c.passProjector = false;
        c.passVrs = false;
        c.passDirect = true;
        c.passScene = true;
        c.occOpen = -1;
        c.passOpen = true;
        c.lastInputs = vk_context::draw_inputs{};
        c.setCached = VK_NULL_HANDLE;
        c.boundSet = VK_NULL_HANDLE;
        c.boundOffset = u32(-1);
        std::memcpy(c.passColor, color, sizeof(c.passColor));
        c.passDepth = depth;
        c.passWidth = width;
        c.passHeight = height;
        c.boundPipeline = VK_NULL_HANDLE;
        c.boundVertexBuffer = VK_NULL_HANDLE;
        c.boundVertexBuffer2 = VK_NULL_HANDLE;
        c.boundIndexBuffer = VK_NULL_HANDLE;
        ++c.passes;
        return true;
    }

    // Итоговый проход -- прямо в картинку экрана (см. direct_screen).
    if (!secondaryContents && direct.armed && &c == &imm() && color[0] && color[0] == direct.target && hasColor[0] && !hasColor[1] &&
        !hasColor[2] && direct_eligible(colorTexture[0]) && direct_prepare() && (direct.active || direct_acquire()))
    {
        const bool first = !direct.started;
        VkClearValue clearValue{};
        if (clear.color)
            clearValue.color = VkClearColorValue{ { clear.color->r, clear.color->g, clear.color->b, clear.color->a } };
        VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        begin.renderPass = first ? direct.passClear : direct.passLoad;
        if (direct.imageIndex >= direct.framebuffers.size() || !direct.framebuffers[direct.imageIndex])
        {
            direct.active = false;
            return false;
        }
        begin.framebuffer = direct.framebuffers[direct.imageIndex];
        begin.renderArea = { { 0, 0 }, { width, height } }; // до поворота: его делает драйвер
        begin.clearValueCount = 1;
        begin.pClearValues = &clearValue;
        VkRenderPassTransformBeginInfoQCOM transform{ VK_STRUCTURE_TYPE_RENDER_PASS_TRANSFORM_BEGIN_INFO_QCOM };
        transform.transform = HW.swapchainTransform;
        if (HW.hasRenderPassTransform)
            begin.pNext = &transform;

        ts_write(c, c.tsOpen);
        if (g_vk_profile)
            xr_sprintf(c.tsOpen, "экран (итоговый проход) {%c}", first ? 'C' : 'L');
#if defined(XR_PLATFORM_ANDROID)        
        xr_mark("vk: итоговый проход в экран %ux%u", width, height);
#endif        
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        direct.started = true;

        for (u32 i = 0; i < COLOR_SLOTS; ++i)
            c.passColorFormat[i] = VK_FORMAT_UNDEFINED;
        c.passColorFormat[0] = HW.swapchainFormat;
        c.passDepthFormat = VK_FORMAT_UNDEFINED;
        c.passSamples = 1;
        c.passSmap = false;
        c.passProjector = false;
        c.passVrs = false;
        c.passDirect = true;
        c.passScene = false;
        c.occOpen = -1;
        c.passOpen = true;
        c.lastInputs = vk_context::draw_inputs{};
        c.setCached = VK_NULL_HANDLE;
        c.boundSet = VK_NULL_HANDLE;
        c.boundOffset = u32(-1);
        std::memcpy(c.passColor, color, sizeof(c.passColor));
        c.passDepth = depth;
        c.passWidth = width;
        c.passHeight = height;
        c.boundPipeline = VK_NULL_HANDLE;
        c.boundVertexBuffer = VK_NULL_HANDLE;
        c.boundVertexBuffer2 = VK_NULL_HANDLE;
    c.boundVertexBuffer2 = VK_NULL_HANDLE;
        c.boundIndexBuffer = VK_NULL_HANDLE;
        ++c.passes;
        return true;
    }

    // Глубина, которая проходу не нужна, не привязывается (см. g_vk_depth_elide). Только поток кадра, только
    // обычные проходы: вторичные буферы и проходы в экран сюда не доходят.
    s32 elideSlot = -1;
    bool depthElided = false;
    if (hasDepth && hasColor[0] && !secondaryContents && &c == &imm())
    {
        if (c.forceDepth)
            elideSlot = c.forceSlot;
        else
        {
            if (c.elideFrame != b.frame)
            {
                c.elideFrame = b.frame;
                c.elideSeenCount = 0;
            }
            // Порядковый номер прохода с этими целями в кадре
            u32 ordinal = 0;
            bool counted = false;
            for (u32 i = 0; i < c.elideSeenCount; ++i)
            {
                vk_context::elide_seen& seen = c.elideSeen[i];
                if (seen.depth == depth && 0 == std::memcmp(seen.color, color, sizeof(seen.color)))
                {
                    ordinal = seen.count++;
                    counted = true;
                    break;
                }
            }
            if (!counted && c.elideSeenCount < vk_context::ELIDE_MAX)
            {
                vk_context::elide_seen& seen = c.elideSeen[c.elideSeenCount++];
                std::memcpy(seen.color, color, sizeof(seen.color));
                seen.depth = depth;
                seen.count = 1;
                counted = true;
            }
            if (counted)
            {
                for (u32 i = 0; i < c.elideCount; ++i)
                {
                    const vk_context::elide_entry& e = c.elide[i];
                    if (e.ordinal == ordinal && e.depth == depth && 0 == std::memcmp(e.color, color, sizeof(e.color)))
                    {
                        elideSlot = s32(i);
                        break;
                    }
                }
                if (elideSlot < 0 && c.elideCount < vk_context::ELIDE_MAX)
                {
                    elideSlot = s32(c.elideCount++);
                    vk_context::elide_entry& e = c.elide[elideSlot];
                    e = vk_context::elide_entry{};
                    std::memcpy(e.color, color, sizeof(e.color));
                    e.depth = depth;
                    e.ordinal = ordinal;
                }
            }
            if (g_vk_depth_elide && elideSlot >= 0 && !clear.depth && !clear.stencil &&
                depthTexture.layout != VK_IMAGE_LAYOUT_UNDEFINED && depthTexture.samples == 1 &&
                colorTexture[0].samples == 1 && colorTexture[0].width == width && colorTexture[0].height == height &&
                c.elide[elideSlot].quiet >= vk_context::ELIDE_QUIET &&
                c.elide[elideSlot].misses < vk_context::ELIDE_MISSES)
            {
                depthElided = true;
                hasDepth = false;
            }
        }
    }

    // Слотов всегда три, лишние -- без представления: так проход и конвейер
    // сходятся по числу целей без лишнего ключа.
    VkRenderingAttachmentInfo attachments[COLOR_SLOTS];
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
    {
        attachments[i] = VkRenderingAttachmentInfo{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
        c.passColorFormat[i] = VK_FORMAT_UNDEFINED;
        if (!hasColor[i])
            continue;
        const bool undefined = colorTexture[i].layout == VK_IMAGE_LAYOUT_UNDEFINED;
        vk_texture_barrier(cmd, colorExt[i], VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        attachments[i].imageView = colorTexture[i].view;
        attachments[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachments[i].loadOp = (undefined || clear.color) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                           : VK_ATTACHMENT_LOAD_OP_LOAD;
        attachments[i].clearValue.color = clear.color
            ? VkClearColorValue{ { clear.color->r, clear.color->g, clear.color->b, clear.color->a } }
            : VkClearColorValue{ { 0.f, 0.f, 0.f, 0.f } };
        attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        if ((g_vk_exp & 1) && attachments[i].loadOp == VK_ATTACHMENT_LOAD_OP_LOAD)
            attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        if (expExtra && i == 2)
        {
            attachments[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            attachments[i].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        }
        c.passColorFormat[i] = colorTexture[i].format;

    }

    // Глубина и трафарет -- два вложения, даже когда изображение одно: ClearZB
    // бывает двух видов, и тот, что чистит только глубину, не должен стирать
    // трафарет -- по нему проходы освещения решают, каких пикселей касаться.
    VkRenderingAttachmentInfo depthAttachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    VkRenderingAttachmentInfo stencilAttachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    c.passDepthFormat = VK_FORMAT_UNDEFINED;
    if (hasDepth)
    {
        const bool undefined = depthTexture.layout == VK_IMAGE_LAYOUT_UNDEFINED;
        const bool clearDepth = clear.depth != nullptr;
        vk_texture_barrier(cmd, depth, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        depthAttachment.imageView = depthTexture.attachmentView ? depthTexture.attachmentView : depthTexture.view;
        depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthAttachment.loadOp = (undefined || clearDepth) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                           : VK_ATTACHMENT_LOAD_OP_LOAD;
        depthAttachment.clearValue.depthStencil = { clear.depth ? *clear.depth : 1.0f,
            clear.stencil ? *clear.stencil : 0u };
        depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;

        stencilAttachment = depthAttachment;
        stencilAttachment.loadOp = (undefined || clear.stencil) ? VK_ATTACHMENT_LOAD_OP_CLEAR
                                                                : VK_ATTACHMENT_LOAD_OP_LOAD;
        if (g_vk_exp & 2)
        {
            if (depthAttachment.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD)
                depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            if (stencilAttachment.loadOp == VK_ATTACHMENT_LOAD_OP_LOAD)
                stencilAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        }
        if (g_vk_exp & 4)
            depthAttachment.storeOp = stencilAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        c.passDepthFormat = depthTexture.format;
    }
    c.passSmap = hasDepth && depthTexture.name.c_str() && 0 == xr_strcmp(depthTexture.name.c_str(), "$user$smap_depth");
    c.passProjector = hasColor[0] && colorTexture[0].name.c_str() && 0 == xr_strcmp(colorTexture[0].name.c_str(), "$user$projector");
    // MSAA: сэмплы у всех вложений одного прохода одинаковые (так их создаёт движок).
    c.passSamples = 1;
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        if (hasColor[i])
            c.passSamples = std::max(c.passSamples, colorTexture[i].samples);
    if (hasDepth)
        c.passSamples = std::max(c.passSamples, depthTexture.samples);

    VkRenderingInfo info{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    if (secondaryContents)
        info.flags = VK_RENDERING_CONTENTS_SECONDARY_COMMAND_BUFFERS_BIT;
    info.renderArea = { { 0, 0 }, { width, height } };
    info.layerCount = 1;
    info.colorAttachmentCount = COLOR_SLOTS;
    info.pColorAttachments = attachments;
    info.pDepthAttachment = hasDepth ? &depthAttachment : nullptr;
    info.pStencilAttachment = (hasDepth && vk_format_has_stencil(depthTexture.format)) ? &stencilAttachment : nullptr;

    // Карта частоты закраски -- только к полноэкранным целям цвета: освещение
    // и сведение кадра. G-буфер хранит положение и нормаль, их размазывать нельзя.
    VkRenderingFragmentShadingRateAttachmentInfoKHR rateAttachment{
        VK_STRUCTURE_TYPE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_INFO_KHR };
    c.passVrs = false;
    if (!secondaryContents && g_vk_vrs && b.vrs.ready && hasColor[0] && width == b.vrs.width && height == b.vrs.height &&
        colorTexture[0].name.c_str())
    {
        pcstr name = colorTexture[0].name.c_str();
        if (0 == xr_strcmp(name, "$user$accum") || 0 == xr_strcmp(name, "$user$generic0") ||
            0 == xr_strcmp(name, "$user$base_0"))
        {
            rateAttachment.imageView = b.vrs.view;
            rateAttachment.imageLayout = VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
            rateAttachment.shadingRateAttachmentTexelSize = b.vrs.texel;
            info.pNext = &rateAttachment;
            c.passVrs = true;
        }
    }
    ts_write(c, c.tsOpen);
    if (g_vk_profile)
    {
        const auto nm = [&](int i) { return hasColor[i] && colorTexture[i].name.c_str() ? colorTexture[i].name.c_str() : "-"; };
        // Чем начинается каждое вложение: C -- очистка, L -- загрузка из
        // памяти, D -- без разницы, «-» -- вложения нет.
        const auto op = [](bool has, VkAttachmentLoadOp load)
        { return !has ? '-' : load == VK_ATTACHMENT_LOAD_OP_CLEAR ? 'C' : load == VK_ATTACHMENT_LOAD_OP_LOAD ? 'L' : 'D'; };
        xr_sprintf(c.tsOpen, "%s %s %s | %s {%c%c%c|%c%c}", nm(0), nm(1), nm(2),
            hasDepth && depthTexture.name.c_str() ? depthTexture.name.c_str() : "-",
            op(hasColor[0], attachments[0].loadOp), op(hasColor[1], attachments[1].loadOp),
            op(hasColor[2], attachments[2].loadOp), op(hasDepth, depthAttachment.loadOp),
            op(hasDepth && vk_format_has_stencil(depthTexture.format), stencilAttachment.loadOp));
    }
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        if (hasColor[i])
            touch(c, color[i]);
    if (hasDepth)
        touch(c, depth);
    if (HW.legacyRendering)
    {
        vk_legacy_pass_key passKey{};
        VkImageView views[COLOR_SLOTS + 1];
        VkClearValue clears[COLOR_SLOTS + 1]{};
        u32 viewCount = 0;
        for (u32 i = 0; i < COLOR_SLOTS; ++i)
        {
            passKey.compat.color[i] = c.passColorFormat[i];
            if (!hasColor[i])
                continue;
            passKey.colorOps[i] = u32(attachments[i].loadOp) | (u32(attachments[i].storeOp) << 8);
            clears[viewCount] = attachments[i].clearValue;
            views[viewCount++] = attachments[i].imageView;
        }
        passKey.compat.depth = c.passDepthFormat;
        passKey.compat.samples = c.passSamples;
        if (hasDepth)
        {
            const bool stencil = vk_format_has_stencil(depthTexture.format);
            passKey.depthOps = u32(depthAttachment.loadOp) | (u32(depthAttachment.storeOp) << 8) |
                (u32(stencil ? stencilAttachment.loadOp : VK_ATTACHMENT_LOAD_OP_DONT_CARE) << 16) |
                (u32(stencil ? stencilAttachment.storeOp : VK_ATTACHMENT_STORE_OP_DONT_CARE) << 24);
            clears[viewCount] = depthAttachment.clearValue;
            views[viewCount++] = depthAttachment.imageView;
        }
        const VkRenderPass pass = legacy_pass_get(passKey);
        const VkFramebuffer framebuffer =
            pass ? legacy_framebuffer_get(pass, passKey.compat, width, height, views, viewCount) : VK_NULL_HANDLE;
        if (!framebuffer)
            return false;
        VkRenderPassAttachmentBeginInfo attachmentBegin{ VK_STRUCTURE_TYPE_RENDER_PASS_ATTACHMENT_BEGIN_INFO };
        attachmentBegin.attachmentCount = viewCount;
        attachmentBegin.pAttachments = views;
        VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
        begin.pNext = HW.imagelessFramebuffer ? &attachmentBegin : nullptr;
        begin.renderPass = pass;
        begin.framebuffer = framebuffer;
        begin.renderArea = { { 0, 0 }, { width, height } };
        begin.clearValueCount = viewCount;
        begin.pClearValues = clears;
#if defined(XR_PLATFORM_ANDROID)        
        xr_mark("vk: проход %ux%u, целей %u", width, height, viewCount);
#endif        
        vkCmdBeginRenderPass(cmd, &begin,
            secondaryContents ? VK_SUBPASS_CONTENTS_SECONDARY_COMMAND_BUFFERS : VK_SUBPASS_CONTENTS_INLINE);
    }
    else
    {
#if defined(XR_PLATFORM_ANDROID)		
        xr_mark("vk: проход %ux%u", width, height);
#endif        
        HW.cmdBeginRendering(cmd, &info);
    }
    c.occOpen = -1;
    if (!secondaryContents && g_vk_profile && (g_vk_exp & (64 | 128)) && b.occPool && !b.queryPending &&
        b.queryActive < 0)
    {
        const u32 k = b.occCount[HW.frameSlot].fetch_add(1);
        if (k < vk_backend_data::TS_MAX)
        {
            vkCmdBeginQuery(cmd, b.occPool, HW.frameSlot * vk_backend_data::TS_MAX + k,
                b.queryPrecise && b.occPool == b.occPoolSamples ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
            c.occOpen = s32(k);
        }
    }

    if (g_vk_trace)
        Msg("~ Vulkan: проход %u/%u/%u, глубина %u (загрузка %d), %ux%u, форматы %d/%d/%d/%d", color[0], color[1], color[2], depth, hasDepth ? int(depthAttachment.loadOp) : -1,
            width, height, int(c.passColorFormat[0]), int(c.passColorFormat[1]), int(c.passColorFormat[2]),
            int(c.passDepthFormat));

    c.passOpen = true;
    c.passSecondary = secondaryContents;
    c.passElideSlot = elideSlot;
    c.passDepthElided = depthElided;
    c.passDepthUsed = hasDepth && (clear.depth || clear.stencil);
    c.lastInputs = vk_context::draw_inputs{};
    c.setCached = VK_NULL_HANDLE;
    c.boundSet = VK_NULL_HANDLE;
    c.boundOffset = u32(-1);
    std::memcpy(c.passColor, color, sizeof(c.passColor));
    c.passDepth = depth;
    c.passWidth = width;
    c.passHeight = height;
    c.boundPipeline = VK_NULL_HANDLE;
    c.boundVertexBuffer = VK_NULL_HANDLE;
    c.boundVertexBuffer2 = VK_NULL_HANDLE;
    c.boundIndexBuffer = VK_NULL_HANDLE;
    ++c.passes;
    return true;
}

VkShaderModule shader_module(const xr_vector<u32>& code)
{
    if (code.empty())
        return VK_NULL_HANDLE;
    VkShaderModuleCreateInfo info{ VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO };
    info.codeSize = code.size() * sizeof(u32);
    info.pCode = code.data();
    VkShaderModule module = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateShaderModule(HW.device, &info, nullptr, &module), "vkCreateShaderModule"))
        return VK_NULL_HANDLE;
    return module;
}

// Проход вывода собирается при первом кадре и заново -- при смене формата
// цепочки показа. Не собрался -- кадр идёт копированием, без поворота.
constexpr pcstr PRESENT_VERTEX = R"(#version 450
layout(location = 0) out vec2 dst;
void main()
{
    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));
    dst = p;
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

constexpr pcstr PRESENT_FRAGMENT = R"(#version 450
layout(location = 0) in vec2 dst;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(push_constant) uniform Transform { vec4 m; vec2 t; vec2 pad; vec4 gamma; vec4 balance; } transform;
void main()
{
    vec2 uv = vec2(dot(transform.m.xy, dst), dot(transform.m.zw, dst)) + transform.t;
    vec3 c = texture(frame, uv).rgb;
    if (transform.pad.x > 0.0)
    {
        // Кадр меньше панели (режим «Для слабых устройств»: рисуем на части пикселей): контрастно-адаптивная
        // резкость по крестику из пяти выборок (CAS, AMD, MIT) возвращает чёткость, потерянную при растяжении.
        vec2 px = transform.pad;
        vec3 b = texture(frame, uv + vec2(0.0, -px.y)).rgb;
        vec3 d = texture(frame, uv + vec2(-px.x, 0.0)).rgb;
        vec3 f = texture(frame, uv + vec2(px.x, 0.0)).rgb;
        vec3 h = texture(frame, uv + vec2(0.0, px.y)).rgb;
        vec3 mn = min(min(min(d, c), min(f, b)), h);
        vec3 mx = max(max(max(d, c), max(f, b)), h);
        vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));
        vec3 w = -amp * 0.18;
        c = clamp(((b + d + f + h) * w + c) / (1.0 + 4.0 * w), 0.0, 1.0);
    }
    // Гамма, яркость и контраст из настроек -- та же формула, что строила
    // таблицу гаммы окна (CGammaControl::GenLUT); на Android таблицы у окна нет.
    // gamma: x -- 1/гамма, y -- контраст/2, z -- яркость/2.
    c = (transform.gamma.y + 0.5) * pow(max(c, vec3(0.0)), vec3(transform.gamma.x)) +
        (transform.gamma.z - 0.5) * 0.5 - transform.gamma.y * 0.5 + 0.25;
    color = vec4(clamp(c * transform.balance.rgb, 0.0, 1.0), 1.0);
}
)";

bool present_pass_prepare(VkFormat format)
{
    vk_backend_data::present_pass& pass = B().presentPass;
    if (pass.pipeline && pass.format == format)
        return true;
    if (pass.failed)
        return false;

    const auto fail = [&](pcstr what)
    {
        Msg("! Vulkan: проход вывода не собран (%s) -- кадр идёт копированием", what);
        pass.failed = true;
        return false;
    };
    if (HW.legacyRendering && (!direct_prepare() || !B().direct.passPresent))
        return fail("render pass экрана");

    if (!pass.setLayout)
    {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = 0;
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings = &binding;
        if (!vk_ok(vkCreateDescriptorSetLayout(HW.device, &layoutInfo, nullptr, &pass.setLayout), "set layout"))
            return fail("раскладка набора");

        VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float) * 16 };
        VkPipelineLayoutCreateInfo pipelineLayout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
        pipelineLayout.setLayoutCount = 1;
        pipelineLayout.pSetLayouts = &pass.setLayout;
        pipelineLayout.pushConstantRangeCount = 1;
        pipelineLayout.pPushConstantRanges = &range;
        if (!vk_ok(vkCreatePipelineLayout(HW.device, &pipelineLayout, nullptr, &pass.layout), "pipeline layout"))
            return fail("раскладка конвейера");

        VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, CHW::FRAMES_IN_FLIGHT };
        VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
        poolInfo.maxSets = CHW::FRAMES_IN_FLIGHT;
        poolInfo.poolSizeCount = 1;
        poolInfo.pPoolSizes = &size;
        if (!vk_ok(vkCreateDescriptorPool(HW.device, &poolInfo, nullptr, &pass.pool), "descriptor pool"))
            return fail("запас наборов");
        for (VkDescriptorSet& set : pass.sets)
        {
            VkDescriptorSetAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
            allocInfo.descriptorPool = pass.pool;
            allocInfo.descriptorSetCount = 1;
            allocInfo.pSetLayouts = &pass.setLayout;
            if (!vk_ok(vkAllocateDescriptorSets(HW.device, &allocInfo, &set), "descriptor set"))
                return fail("набор");
        }

        // Кадр и изображение цепочки одного размера: выборка попадает в центры
        // текселей, и линейный фильтр отдаёт их без смешивания.
        VkSamplerCreateInfo samplerInfo{ VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO };
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (!vk_ok(vkCreateSampler(HW.device, &samplerInfo, nullptr, &pass.sampler), "sampler"))
            return fail("сэмплер");
    }

    xr_vector<u32> vertexCode, fragmentCode;
    if (!vk_compile_internal("present", PRESENT_VERTEX, PRESENT_FRAGMENT, vertexCode, fragmentCode))
        return fail("шейдеры");
    const VkShaderModule vertex = shader_module(vertexCode);
    const VkShaderModule fragment = shader_module(fragmentCode);
    if (!vertex || !fragment)
    {
        if (vertex)
            vkDestroyShaderModule(HW.device, vertex, nullptr);
        if (fragment)
            vkDestroyShaderModule(HW.device, fragment, nullptr);
        return fail("модули шейдеров");
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depthStencil{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
        VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blend;
    static const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamic.dynamicStateCount = u32(std::size(dynamicStates));
    dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;

    VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    info.pNext = &rendering;
    if (HW.legacyRendering)
    {
        // Запасной путь: проход вывода -- обычный render pass (см. direct_prepare).
        info.pNext = nullptr;
        info.renderPass = B().direct.passPresent;
        info.subpass = 0;
    }
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = pass.layout;

    if (pass.pipeline)
    {
        vk_device_wait_idle();
        vkDestroyPipeline(HW.device, pass.pipeline, nullptr);
        pass.pipeline = VK_NULL_HANDLE;
    }
    const bool created = vk_ok(vkCreateGraphicsPipelines(HW.device, B().pipelineCache, 1, &info, nullptr,
        &pass.pipeline), "vkCreateGraphicsPipelines (вывод)");
    vkDestroyShaderModule(HW.device, vertex, nullptr);
    vkDestroyShaderModule(HW.device, fragment, nullptr);
    if (!created)
        return fail("конвейер");
    pass.format = format;
    return true;
}

// Карта частоты закраски строится по готовому кадру в два прохода.
//
// Первый -- блоки 4x4 пикселя: для каждого блока, есть ли внутри его четвёрок
// 2x2 разница яркости соседних пикселей выше порога по горизонтали и по
// вертикали. Второй -- тайлы карты: блок закрашивается грубо, только если
// все четвёрки тайла однородны по той же оси. В один проход, где тайл 16x16
// разбирал один запуск шейдера, карта стоила 4 мс: 9000 запусков по 192
// выборки подряд -- видеочип простаивал в ожидании памяти.
//
// Значение карты -- (log2 w << 2) | log2 h: по обеим осям -- 2x2, по одной --
// 2x1 или 1x2. Кадр запаздывает на один, как у FidelityFX Variable Shading.
constexpr u32 VRS_BLOCK = 4;

constexpr pcstr RATE_BLOCKS_FRAGMENT = R"(#version 450
layout(location = 0) in vec2 dst;
layout(location = 0) out uint flags;
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(push_constant) uniform Params { vec2 inverse; float threshold; } params;
float luma(vec4 r, vec4 g, vec4 b, int i)
{
    return dot(vec3(r[i], g[i], b[i]), vec3(0.299, 0.587, 0.114));
}
void main()
{
    ivec2 origin = ivec2(gl_FragCoord.xy) * 4;
    float dx = 0.0;
    float dy = 0.0;
    for (int j = 0; j < 4; j += 2)
    {
        for (int i = 0; i < 4; i += 2)
        {
            // Точка на стыке четырёх текселей: gather отдаёт всю четвёрку.
            vec2 uv = (vec2(origin + ivec2(i, j)) + 1.0) * params.inverse;
            vec4 r = textureGather(frame, uv, 0);
            vec4 g = textureGather(frame, uv, 1);
            vec4 b = textureGather(frame, uv, 2);
            // Порядок gather: w -- (0,0), z -- (1,0), x -- (0,1), y -- (1,1).
            float l00 = luma(r, g, b, 3);
            float l10 = luma(r, g, b, 2);
            float l01 = luma(r, g, b, 0);
            float l11 = luma(r, g, b, 1);
            dx = max(dx, max(abs(l00 - l10), abs(l01 - l11)));
            dy = max(dy, max(abs(l00 - l01), abs(l10 - l11)));
        }
    }
    flags = (dx < params.threshold ? 4u : 0u) | (dy < params.threshold ? 1u : 0u);
}
)";

constexpr pcstr RATE_TILES_FRAGMENT = R"(#version 450
layout(location = 0) in vec2 dst;
layout(location = 0) out uint rate;
layout(set = 0, binding = 0) uniform usampler2D blocks;
layout(push_constant) uniform Params { ivec2 span; ivec2 limit; } params;
void main()
{
    ivec2 origin = ivec2(gl_FragCoord.xy) * params.span;
    uint acc = 5u;
    for (int j = 0; j < params.span.y; ++j)
        for (int i = 0; i < params.span.x; ++i)
            acc &= texelFetch(blocks, min(origin + ivec2(i, j), params.limit), 0).r;
    rate = acc;
}
)";

bool shading_rate_stage(vk_backend_data::shading_rate_map::stage& stage, pcstr name, pcstr fragmentSource,
    u32 pushSize)
{
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    if (!vk_ok(vkCreateDescriptorSetLayout(HW.device, &layoutInfo, nullptr, &stage.setLayout), "set layout"))
        return false;
    VkPushConstantRange range{ VK_SHADER_STAGE_FRAGMENT_BIT, 0, pushSize };
    VkPipelineLayoutCreateInfo pipelineLayout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pipelineLayout.setLayoutCount = 1;
    pipelineLayout.pSetLayouts = &stage.setLayout;
    pipelineLayout.pushConstantRangeCount = 1;
    pipelineLayout.pPushConstantRanges = &range;
    if (!vk_ok(vkCreatePipelineLayout(HW.device, &pipelineLayout, nullptr, &stage.layout), "pipeline layout"))
        return false;
    VkDescriptorPoolSize size{ VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, CHW::FRAMES_IN_FLIGHT };
    VkDescriptorPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
    poolInfo.maxSets = CHW::FRAMES_IN_FLIGHT;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    if (!vk_ok(vkCreateDescriptorPool(HW.device, &poolInfo, nullptr, &stage.pool), "descriptor pool"))
        return false;
    for (VkDescriptorSet& set : stage.sets)
    {
        VkDescriptorSetAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
        allocInfo.descriptorPool = stage.pool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &stage.setLayout;
        if (!vk_ok(vkAllocateDescriptorSets(HW.device, &allocInfo, &set), "descriptor set"))
            return false;
    }

    xr_vector<u32> vertexCode, fragmentCode;
    if (!vk_compile_internal(name, PRESENT_VERTEX, fragmentSource, vertexCode, fragmentCode))
        return false;
    const VkShaderModule vertex = shader_module(vertexCode);
    const VkShaderModule fragment = shader_module(fragmentCode);
    if (!vertex || !fragment)
    {
        if (vertex)
            vkDestroyShaderModule(HW.device, vertex, nullptr);
        if (fragment)
            vkDestroyShaderModule(HW.device, fragment, nullptr);
        return false;
    }

    const VkFormat format = VK_FORMAT_R8_UINT;
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex;
    stages[0].pName = "main";
    stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment;
    stages[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vertexInput{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.lineWidth = 1.f;
    VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depthStencil{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    VkPipelineColorBlendAttachmentState blend{};
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    VkPipelineColorBlendStateCreateInfo colorBlend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments = &blend;
    static const VkDynamicState dynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamic.dynamicStateCount = u32(std::size(dynamicStates));
    dynamic.pDynamicStates = dynamicStates;
    VkPipelineRenderingCreateInfo rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachmentFormats = &format;
    VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    info.pNext = &rendering;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = stage.layout;
    const bool created = vk_ok(vkCreateGraphicsPipelines(HW.device, B().pipelineCache, 1, &info, nullptr,
        &stage.pipeline), "vkCreateGraphicsPipelines (VRS)");
    vkDestroyShaderModule(HW.device, vertex, nullptr);
    vkDestroyShaderModule(HW.device, fragment, nullptr);
    return created;
}

bool shading_rate_image(VkImage& image, VkImageView& view, vk_allocation& memory, VkExtent2D extent,
    VkImageUsageFlags usage)
{
    if (image)
    {
        vk_device_wait_idle();
        vkDestroyImageView(HW.device, view, nullptr);
        vkDestroyImage(HW.device, image, nullptr);
        vk_memory_free(memory);
        image = VK_NULL_HANDLE;
        view = VK_NULL_HANDLE;
    }
    VkImageCreateInfo imageInfo{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    imageInfo.imageType = VK_IMAGE_TYPE_2D;
    imageInfo.format = VK_FORMAT_R8_UINT;
    imageInfo.extent = { extent.width, extent.height, 1 };
    imageInfo.mipLevels = 1;
    imageInfo.arrayLayers = 1;
    imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
    imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
    imageInfo.usage = usage;
    if (!vk_ok(vkCreateImage(HW.device, &imageInfo, nullptr, &image), "vkCreateImage (VRS)"))
        return false;
    VkMemoryRequirements requirements{};
    vkGetImageMemoryRequirements(HW.device, image, &requirements);
    if (!vk_memory_allocate(requirements, vk_memory_usage::device, memory, false))
        return false;
    vkBindImageMemory(HW.device, image, memory.memory, memory.offset);
    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = VK_FORMAT_R8_UINT;
    viewInfo.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
    return vk_ok(vkCreateImageView(HW.device, &viewInfo, nullptr, &view), "vkCreateImageView (VRS)");
}

bool shading_rate_prepare(u32 width, u32 height)
{
    vk_backend_data::shading_rate_map& map = B().vrs;
    if (map.failed)
        return false;
    if (map.image && map.width == width && map.height == height)
        return true;

    const auto fail = [&](pcstr what)
    {
        Msg("! Vulkan: карта частоты закраски не собрана (%s) -- VRS выключен", what);
        map.failed = true;
        map.ready = false;
        return false;
    };

    VkFormatProperties formatProps{};
    vkGetPhysicalDeviceFormatProperties(HW.gpu, VK_FORMAT_R8_UINT, &formatProps);
    const VkFormatFeatureFlags need = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
        VK_FORMAT_FEATURE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    if ((formatProps.optimalTilingFeatures & need) != need)
        return fail("R8_UINT не годится для карты");

    map.texel = HW.shadingRateTexel.width ? HW.shadingRateTexel : VkExtent2D{ 16, 16 };
    map.extent = { (width + map.texel.width - 1) / map.texel.width, (height + map.texel.height - 1) / map.texel.height };
    map.blocksExtent = { (width + VRS_BLOCK - 1) / VRS_BLOCK, (height + VRS_BLOCK - 1) / VRS_BLOCK };
    if (!shading_rate_image(map.image, map.view, map.memory, map.extent,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR))
        return fail("карта");
    if (!shading_rate_image(map.blocks, map.blocksView, map.blocksMemory, map.blocksExtent,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT))
        return fail("карта блоков");
    map.width = width;
    map.height = height;
    map.ready = false;

    if (!map.blocksStage.pipeline &&
        !shading_rate_stage(map.blocksStage, "shading_rate_blocks", RATE_BLOCKS_FRAGMENT, sizeof(float) * 3))
        return fail("проход блоков");
    if (!map.tilesStage.pipeline &&
        !shading_rate_stage(map.tilesStage, "shading_rate_tiles", RATE_TILES_FRAGMENT, sizeof(s32) * 4))
        return fail("проход тайлов");
    Msg("* Vulkan: карта частоты закраски %ux%u (тайл %ux%u), блоки %ux%u", map.extent.width, map.extent.height,
        map.texel.width, map.texel.height, map.blocksExtent.width, map.blocksExtent.height);
    return true;
}

void shading_rate_pass(VkCommandBuffer cmd, vk_backend_data::shading_rate_map::stage& stage, VkImageView source,
    VkImageView targetView, VkExtent2D extent, const void* push, u32 pushSize)
{
    const VkDescriptorSet set = stage.sets[HW.frameSlot];
    VkDescriptorImageInfo image{ B().presentPass.sampler, source, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
    write.dstSet = set;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image;
    vkUpdateDescriptorSets(HW.device, 1, &write, 0, nullptr);

    VkRenderingAttachmentInfo attachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
    attachment.imageView = targetView;
    attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
    rendering.renderArea = { { 0, 0 }, extent };
    rendering.layerCount = 1;
    rendering.colorAttachmentCount = 1;
    rendering.pColorAttachments = &attachment;
    HW.cmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{ 0.f, 0.f, float(extent.width), float(extent.height), 0.f, 1.f };
    const VkRect2D scissor{ { 0, 0 }, extent };
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, stage.pipeline);
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, stage.layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, stage.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, pushSize, push);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    HW.cmdEndRendering(cmd);
}

// Кадр target уже в раскладке для чтения шейдером.
void shading_rate_build(VkCommandBuffer cmd, const vk_texture& target)
{
    vk_backend_data::shading_rate_map& map = B().vrs;
    if (!shading_rate_prepare(target.width, target.height))
        return;

    // Блоки: прошлый кадр читал их во втором проходе -- ждём и пишем заново.
    image_layout(cmd, map.blocks, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    const struct
    {
        float inverse[2];
        float threshold;
    } blocksParams{ { 1.f / float(target.width), 1.f / float(target.height) }, g_vk_vrs_threshold };
    shading_rate_pass(cmd, map.blocksStage, target.view, map.blocksView, map.blocksExtent, &blocksParams,
        sizeof(blocksParams));
    image_layout(cmd, map.blocks, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);

    // Тайлы: прошлый кадр читал карту как карту частоты.
    image_layout(cmd, map.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    const struct
    {
        s32 span[2];
        s32 limit[2];
    } tilesParams{ { s32(map.texel.width / VRS_BLOCK), s32(map.texel.height / VRS_BLOCK) },
        { s32(map.blocksExtent.width) - 1, s32(map.blocksExtent.height) - 1 } };
    shading_rate_pass(cmd, map.tilesStage, map.blocksView, map.view, map.extent, &tilesParams, sizeof(tilesParams));
    image_layout(cmd, map.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_FRAGMENT_SHADING_RATE_ATTACHMENT_READ_BIT_KHR, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR);
    map.ready = true;
}

// Куда в кадре смотрит пиксель изображения цепочки: uv = m * dst + t, где dst --
// доля ширины и высоты изображения цепочки от левого верхнего угла. Вместе с
// поворотом -- переворот по вертикали: у целей рендера строка 0 -- низ картинки.
void present_transform(VkSurfaceTransformFlagBitsKHR transform, float (&m)[8])
{
    const auto set = [&](float a, float b, float c, float d, float tx, float ty)
    {
        m[0] = a; m[1] = b; m[2] = c; m[3] = d; m[4] = tx; m[5] = ty; m[6] = 0.f; m[7] = 0.f;
    };
    switch (transform)
    {
    case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: set(0.f, 1.f, 1.f, 0.f, 0.f, 0.f); break;
    case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: set(-1.f, 0.f, 0.f, 1.f, 1.f, 0.f); break;
    case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: set(0.f, -1.f, -1.f, 0.f, 1.f, 1.f); break;
    default: set(1.f, 0.f, 0.f, -1.f, 0.f, 1.f); break;
    }
}

// Программа в терминах Vulkan: модули, раскладка набора дескрипторов, место под
// значения констант. Собирается при первой отрисовке с ней и живёт с программой.
vk_program_runtime* program_build(GLuint id)
{
    vk_program info;
    if (!vk_program_get(id, info))
        return nullptr;

    auto* runtime = xr_new<vk_program_runtime>();
    runtime->id = id;
    runtime->name = info.name;
    runtime->globalsSize = info.globalsSize;
    for (vk_program_runtime::context_globals& globals : runtime->contexts)
        globals.values.assign(info.globalsSize, u8(0));
    runtime->globalsBinding = info.globalsBinding;
    runtime->inputs = info.inputs;

    // Номера стадий -- плотные, по порядку привязок: ровно так их раздаёт
    // таблица констант (vkr_constants.cpp), и по ним приходят текстуры.
    xr_vector<const vk_program_uniform*> samplers;
    for (const vk_program_uniform& uniform : info.uniforms)
    {
        if (uniform.kind == vk_uniform_sampler)
            samplers.push_back(&uniform);
    }
    std::stable_sort(samplers.begin(), samplers.end(), [](const vk_program_uniform* a, const vk_program_uniform* b)
    {
        return a->binding < b->binding;
    });

    xr_vector<VkDescriptorSetLayoutBinding> bindings;
    if (info.globalsSize && runtime->globalsBinding >= 0)
    {
        VkDescriptorSetLayoutBinding binding{};
        binding.binding = u32(runtime->globalsBinding);
        binding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings.push_back(binding);
    }

    u16 stage = 0;
    for (const vk_program_uniform* uniform : samplers)
    {
        vk_program_runtime::sampler_slot slot;
        slot.binding = uniform->binding;
        slot.stage = stage++;
        slot.dim = uniform->samplerDim;
        slot.shadow = uniform->samplerShadow;
        runtime->samplers.push_back(slot);

        VkDescriptorSetLayoutBinding binding{};
        binding.binding = u32(uniform->binding);
        binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        binding.descriptorCount = 1;
        binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        bindings.push_back(binding);
    }

    VkDescriptorSetLayoutCreateInfo layoutInfo{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
    layoutInfo.bindingCount = u32(bindings.size());
    layoutInfo.pBindings = bindings.data();
    if (!vk_ok(vkCreateDescriptorSetLayout(HW.device, &layoutInfo, nullptr, &runtime->setLayout), "set layout"))
        return runtime;

    VkPipelineLayoutCreateInfo pipelineLayout{ VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
    pipelineLayout.setLayoutCount = 1;
    pipelineLayout.pSetLayouts = &runtime->setLayout;
    if (!vk_ok(vkCreatePipelineLayout(HW.device, &pipelineLayout, nullptr, &runtime->layout), "pipeline layout"))
        return runtime;

    runtime->vertex = shader_module(info.spirvVertex);
    runtime->fragment = shader_module(info.spirvFragment);
    runtime->valid = runtime->vertex && runtime->fragment && runtime->layout;
    if (!runtime->valid)
        Msg("! Vulkan: program %s is not usable", runtime->name.c_str());
    return runtime;
}

// Конвейер. В ключ идёт только то, что в Vulkan нельзя менять на лету:
// программа, формат вершин, класс топологии, форматы целей и смешивание.
static void vk_pipeline_mark_path(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "vk_pipeline_building.mark");
    for (char* c = path; *c; ++c)
        if (*c == 0x5c)
            *c = '/';
}

static bool vk_append_line(pcstr path, pcstr line)
{
    FILE* f = fopen(path, "ab");
    if (!f)
        return false;
    fputs(line, f);
    fputc('\n', f);
    fclose(f);
    return true;
}

// Маркер «сборка конвейеров идёт»: пишется перед каждым из первых 64 конвейеров (имя программы), снимается после 64-го.
// Если при следующем запуске он есть -- процесс упал внутри драйвера на первых конвейерах (itel/Unisoc/PowerVR).
static void vk_pipeline_mark_begin(pcstr name = "1")
{
    string_path path;
    vk_pipeline_mark_path(path);
    if (FILE* f = fopen(path, "wb"))
    {
        fputs(name, f);
        fclose(f);
    }
}

// PowerVR: драйвер падает внутри vkCreateGraphicsPipelines на отдельных программах (BXM-8-256 и GE8322 -- на видео
// меню yuv2rgb), и игра не запускается вовсе. Программа, на сборке которой упали два запуска подряд, больше не
// собирается: её отрисовки пропускаются. Список -- vk_skip_programs.txt рядом с маркером, не длиннее восьми.
static xr_vector<shared_str> g_vk_skip_programs;

static void vk_skip_path(string_path& path, pcstr file)
{
    FS.update_path(path, "$app_data_root$", file);
    for (char* c = path; *c; ++c)
        if (*c == 0x5c)
            *c = '/';
}

static void vk_skip_programs_init(pcstr crashed)
{
    string_path list, candidate;
    vk_skip_path(list, "vk_skip_programs.txt");
    vk_skip_path(candidate, "vk_skip_candidate.txt");
    g_vk_skip_programs.clear();
    if (HW.gpuProperties.vendorID != 0x1010)
        return;
    char line[256];
    if (FILE* f = fopen(list, "rb"))
    {
        while (g_vk_skip_programs.size() < 8 && fgets(line, sizeof line, f))
        {
            line[strcspn(line, "\r\n")] = 0;
            if (line[0])
                g_vk_skip_programs.emplace_back(line);
        }
        fclose(f);
    }
    if (!crashed || !crashed[0] || 0 == xr_strcmp(crashed, "1"))
        return;
    char previous[256]{};
    if (FILE* f = fopen(candidate, "rb"))
    {
        if (fgets(previous, sizeof previous, f))
            previous[strcspn(previous, "\r\n")] = 0;
        fclose(f);
    }
    if (0 != xr_strcmp(previous, crashed))
    {
        if (FILE* f = fopen(candidate, "wb"))
        {
            fputs(crashed, f);
            fclose(f);
        }
        return;
    }
    remove(candidate);
    if (g_vk_skip_programs.size() < 8 && vk_append_line(list, crashed))
        g_vk_skip_programs.emplace_back(crashed);
}

static bool vk_program_skipped(const shared_str& name)
{
    for (const shared_str& skipped : g_vk_skip_programs)
        if (skipped == name)
            return true;
    return false;
}

static void vk_pipeline_mark_end()
{
    string_path path;
    vk_pipeline_mark_path(path);
    remove(path);
}

VkPipeline pipeline_build(const vk_pipeline_key& key, const vk_program_runtime& program,
    const xr_vector<VertexElement>& elements, const vk_vertex_fix* fix, bool background);

VkPipeline pipeline_build(const vk_pipeline_key& key, const vk_program_runtime& program, const SDeclaration* decl)
{
    return pipeline_build(key, program, decl->dcl_code, key.vertexFix ? vertex_fix_of(decl) : nullptr, false);
}

// background: сборка заранее на рабочем потоке -- не рывок кадра, в счётчик рывков и журнал не идёт.
VkPipeline pipeline_build(const vk_pipeline_key& key, const vk_program_runtime& program,
    const xr_vector<VertexElement>& elements, const vk_vertex_fix* fix, bool background)
{
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = VkPipelineShaderStageCreateInfo{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = program.vertex;
    stages[0].pName = "main";
    stages[1] = VkPipelineShaderStageCreateInfo{ VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO };
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = program.fragment;
    stages[1].pName = "main";

    xr_vector<VkVertexInputAttributeDescription> attributes;
    bool provided[32]{};
    for (const VertexElement& element : elements)
    {
        if (element.Stream == 0xFF)
            break;
        if (element.Stream > 1)
            continue;
        const int location = vertex_location(element.Usage, element.UsageIndex);
        VkFormat format = vertex_format(element.Type);
        u32 offset = element.Offset;
        if (fix)
        {
            // Копия вершин с атрибутами SCALED во float (converted_vertices).
            const vk_vertex_fix::item* item = fix->find(element.Stream, element.Offset);
            if (!item)
                continue;
            offset = item->dst;
            if (item->converted)
                format = vertex_converted_format(element.Type);
        }
        if (location < 0 || location >= 32 || format == VK_FORMAT_UNDEFINED)
            continue;
        VkVertexInputAttributeDescription attribute{};
        attribute.location = u32(location);
        attribute.binding = element.Stream;
        attribute.format = format;
        attribute.offset = offset;
        attributes.push_back(attribute);
        provided[location] = true;
    }

    // Вход шейдера, которого нет в формате вершин: в GL он читался как нули, в
    // Vulkan привязки без источника не бывает -- даётся буфер нулей с шагом 0.
    bool needsZero = false;
    for (const vk_program_input& input : program.inputs)
    {
        if (input.location < 0 || input.location >= 32 || provided[input.location])
            continue;
        static const VkFormat byComponents[] = { VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32_SFLOAT, VK_FORMAT_R32G32_SFLOAT,
            VK_FORMAT_R32G32B32_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT };
        VkVertexInputAttributeDescription attribute{};
        attribute.location = u32(input.location);
        attribute.binding = 2;
        attribute.format = byComponents[std::clamp(input.components, 1, 4)];
        attribute.offset = 0;
        attributes.push_back(attribute);
        provided[input.location] = true;
        needsZero = true;
    }

    // Привязки: 0 -- первый поток, 1 -- второй (разделённая геометрия; без неё просто не используется),
    // 2 -- буфер нулей для входов шейдера без источника.
    VkVertexInputBindingDescription bindings[3]{};
    bindings[0].binding = 0;
    bindings[0].stride = key.stride;
    bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    bindings[1].binding = 1;
    bindings[1].stride = key.stride2 ? key.stride2 : 4;
    bindings[1].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    bindings[2].binding = 2;
    bindings[2].stride = 0;
    bindings[2].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    // Лишние привязки без атрибутов Vulkan допускает, но проще отдать только нужные: список -- подряд
    // от нулевой, поэтому при втором потоке или нулях передаются все три.
    VkPipelineVertexInputStateCreateInfo vertexInput{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    vertexInput.vertexBindingDescriptionCount = (needsZero || key.stride2) ? 3 : 1;
    vertexInput.pVertexBindingDescriptions = bindings;
    vertexInput.vertexAttributeDescriptionCount = u32(attributes.size());
    vertexInput.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo assembly{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    assembly.topology = key.topologyClass == 2 ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
        : key.topologyClass == 1 ? VK_PRIMITIVE_TOPOLOGY_LINE_LIST : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    // Глубина в NDC [-1, 1], как в GL: иначе пришлось бы править все проекции.
    VkPipelineViewportDepthClipControlCreateInfoEXT depthClip{
        VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_DEPTH_CLIP_CONTROL_CREATE_INFO_EXT };
    depthClip.negativeOneToOne = VK_TRUE;

    VkPipelineViewportStateCreateInfo viewport{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    viewport.viewportCount = 1;
    viewport.scissorCount = 1;
    if (HW.hasDepthClipControl)
        viewport.pNext = &depthClip;

    VkPipelineRasterizationStateCreateInfo raster{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.f;

    VkPipelineMultisampleStateCreateInfo multisample{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    // MSAA: сэмплов -- как у вложений прохода. Шейдер с gl_SampleID (освещение
    // по сэмплам) SPIR-V сам переводит в закраску каждого сэмпла.
    multisample.rasterizationSamples = VkSampleCountFlagBits(std::max(key.samples, 1u));
    multisample.alphaToCoverageEnable = key.alphaToCoverage ? VK_TRUE : VK_FALSE;

    VkPipelineDepthStencilStateCreateInfo depthStencil{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };

    VkPipelineColorBlendAttachmentState blends[COLOR_SLOTS]{};
    for (VkPipelineColorBlendAttachmentState& blend : blends)
    {
        blend.blendEnable = key.blendEnable ? VK_TRUE : VK_FALSE;
        blend.srcColorBlendFactor = blend_of(key.srcBlend);
        blend.dstColorBlendFactor = blend_of(key.destBlend);
        blend.colorBlendOp = blend_op_of(key.blendOp);
        blend.srcAlphaBlendFactor = blend_of(key.srcBlendAlpha);
        blend.dstAlphaBlendFactor = blend_of(key.destBlendAlpha);
        blend.alphaBlendOp = blend_op_of(key.blendOpAlpha);
        blend.colorWriteMask = VkColorComponentFlags(key.colorMask & 0xF);
    }
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        if (key.offSlots & (1u << i))
            blends[i].colorWriteMask = 0;

    VkPipelineColorBlendStateCreateInfo colorBlend{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    // Конвейер для прохода в экран (key.renderPass) -- одно вложение, как у самого прохода.
    colorBlend.attachmentCount = key.renderPass ? 1u : COLOR_SLOTS;
    colorBlend.pAttachments = blends;

    static const VkDynamicState dynamicStates[] = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_CULL_MODE, VK_DYNAMIC_STATE_FRONT_FACE,
        VK_DYNAMIC_STATE_PRIMITIVE_TOPOLOGY, VK_DYNAMIC_STATE_DEPTH_TEST_ENABLE, VK_DYNAMIC_STATE_DEPTH_WRITE_ENABLE,
        VK_DYNAMIC_STATE_DEPTH_COMPARE_OP, VK_DYNAMIC_STATE_STENCIL_TEST_ENABLE, VK_DYNAMIC_STATE_STENCIL_OP,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK, VK_DYNAMIC_STATE_STENCIL_REFERENCE,
        VK_DYNAMIC_STATE_FRAGMENT_SHADING_RATE_KHR, // последним: есть не везде
    };
    VkPipelineDynamicStateCreateInfo dynamic{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynamic.dynamicStateCount = u32(std::size(dynamicStates)) - (HW.hasShadingRate ? 0 : 1);
    dynamic.pDynamicStates = dynamicStates;

    // Запасной путь: расширенных динамических состояний нет, всё, кроме
    // трафаретных масок, лежит в конвейере.
    static const VkDynamicState legacyDynamicStates[] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK, VK_DYNAMIC_STATE_STENCIL_WRITE_MASK,
        VK_DYNAMIC_STATE_STENCIL_REFERENCE };
    const u32 fixed = key.legacyState;
    if (fixed & LEGACY_VALID)
    {
        dynamic.dynamicStateCount = u32(std::size(legacyDynamicStates));
        dynamic.pDynamicStates = legacyDynamicStates;
        assembly.topology = VkPrimitiveTopology((fixed >> 3) & 7);
        const u32 cull = fixed & 3;
        raster.cullMode = cull == 0 ? VK_CULL_MODE_NONE : cull == 1 ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT;
        raster.frontFace = (fixed & 4) ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
        depthStencil.depthTestEnable = (fixed >> 6) & 1 ? VK_TRUE : VK_FALSE;
        depthStencil.depthWriteEnable = (fixed >> 7) & 1 ? VK_TRUE : VK_FALSE;
        depthStencil.depthCompareOp = VkCompareOp((fixed >> 8) & 7);
        depthStencil.stencilTestEnable = (fixed >> 11) & 1 ? VK_TRUE : VK_FALSE;
        VkStencilOpState stencil{};
        stencil.compareOp = VkCompareOp((fixed >> 12) & 7);
        stencil.failOp = VkStencilOp((fixed >> 15) & 7);
        stencil.passOp = VkStencilOp((fixed >> 18) & 7);
        stencil.depthFailOp = VkStencilOp((fixed >> 21) & 7);
        depthStencil.front = depthStencil.back = stencil;
    }

    VkPipelineRenderingCreateInfo rendering{ VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO };
    rendering.colorAttachmentCount = COLOR_SLOTS;
    rendering.pColorAttachmentFormats = key.color;
    rendering.depthAttachmentFormat = key.depth;
    rendering.stencilAttachmentFormat = vk_format_has_stencil(key.depth) ? key.depth : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo info{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    info.pNext = &rendering;
    if (key.renderPass)
    {
        // Итоговый проход прямо в экран -- обычный проход Vulkan.
        info.pNext = nullptr;
        info.renderPass = VkRenderPass(key.renderPass);
        info.subpass = 0;
    }
    else if (fixed & LEGACY_VALID)
    {
        // Любой проход тех же форматов совместим: берём тот, что загружает и сохраняет.
        vk_legacy_pass_key passKey{};
        for (u32 i = 0; i < COLOR_SLOTS; ++i)
            passKey.compat.color[i] = key.color[i];
        passKey.compat.depth = key.depth;
        passKey.compat.samples = key.samples;
        info.pNext = nullptr;
        info.renderPass = legacy_pass_get(passKey);
        info.subpass = 0;
        if (!info.renderPass)
            return VK_NULL_HANDLE;
    }
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInput;
    info.pInputAssemblyState = &assembly;
    info.pViewportState = &viewport;
    info.pRasterizationState = &raster;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlend;
    info.pDynamicState = &dynamic;
    info.layout = program.layout;
    if (key.shadingRate)
        info.flags |= VK_PIPELINE_CREATE_RENDERING_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;

    VkPipeline pipeline = VK_NULL_HANDLE;
    const u64 createStarted = CPU::QPC();
    if (!background)
        ++g_vk_hitch_pipelines;
#if defined(XR_PLATFORM_ANDROID)        
    xr_mark_event("vk: сборка конвейера %s", program.name.c_str());
#endif    
    // Первые конвейеры: имя шейдера пишем в журнал до вызова драйвера (падение внутри драйвера на itel/Unisoc/PowerVR
    // оставляет в журнале, на чём упало) и ставим маркер «сборка идёт» -- см. vk_backend_init.
    static std::atomic<u32> firstPipelines{};
    const u32 firstIdx = firstPipelines.fetch_add(1);
    if (firstIdx < 6)
        Msg("* Vulkan: первый конвейер #%u: %s (цели %d/%d/%d, глубина %d, в экран %d)", firstIdx, program.name.c_str(),
            int(key.color[0]), int(key.color[1]), int(key.color[2]), int(key.depth), key.renderPass ? 1 : 0);
    if (vk_program_skipped(program.name))
    {
        Msg("! Vulkan: конвейер %s пропущен -- на нём драйвер этого видеочипа ронял игру", program.name.c_str());
        return VK_NULL_HANDLE;
    }
    if (firstIdx < 64)
        vk_pipeline_mark_begin(program.name.c_str());
    const VkResult created = vkCreateGraphicsPipelines(HW.device, B().pipelineCache, 1, &info, nullptr, &pipeline);
    if (firstIdx == 63)
        vk_pipeline_mark_end();
    // Сборка конвейера посреди игры -- рывок кадра: видно, какой и сколько стоил.
    const double createMs = double(CPU::QPC() - createStarted) * 1000.0 / double(CPU::qpc_freq);
    if (createMs > 2.0 && !background)
        Msg("~ Vulkan: конвейер %s собирался %.1f мс", program.name.c_str(), createMs);
    if (!vk_ok(created,
            "vkCreateGraphicsPipelines"))
    {
        Msg("! Vulkan: конвейер %s: шаг %u, топология %u, цели %d/%d/%d, глубина %d, смешивание %u (%u/%u), маска %u",
            program.name.c_str(), key.stride, key.topologyClass, int(key.color[0]), int(key.color[1]),
            int(key.color[2]), int(key.depth), key.blendEnable, key.srcBlend, key.destBlend, key.colorMask);
        for (const VkVertexInputAttributeDescription& attribute : attributes)
            Msg("!   атрибут: место %u, привязка %u, формат %d, смещение %u", attribute.location, attribute.binding,
                int(attribute.format), attribute.offset);
        for (const vk_program_input& input : program.inputs)
            Msg("!   вход шейдера: место %d, компонент %d", input.location, input.components);

        vk_program_dump(key.program);

        return VK_NULL_HANDLE;
    }
    return pipeline;
}

// ---- Предсборка конвейеров (g_vk_pso_warm)
namespace
{
struct vk_warm_record
{
    u64 name; // хеш имени программы
    u64 decl; // хеш раскладки вершин
    u32 pass; // 0 -- обычный проход, 1 -- итоговый в экран, 2 -- мир в экран
    u32 pad;
    vk_pipeline_key key; // без имён программы, описания и прохода: они у каждого запуска свои
};

struct vk_warm_state
{
    std::mutex lock;
    xr_vector<vk_warm_record> records;
    std::unordered_set<u64> known;     // хеши записей
    std::unordered_set<u64> requested; // (программа, описание вершин) -- предсборка уже запрошена
    bool dirty{};
    std::atomic<u32> running{};
    std::atomic<u32> built{};
};

vk_warm_state& warm()
{
    static vk_warm_state state;
    return state;
}

u64 warm_fnv(const void* data, size_t size, u64 hash = 1469598103934665603ull)
{
    const u8* bytes = static_cast<const u8*>(data);
    for (size_t i = 0; i < size; ++i)
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

u64 warm_decl_hash(const xr_vector<VertexElement>& elements)
{
    u64 hash = 1469598103934665603ull;
    for (const VertexElement& element : elements)
    {
        if (element.Stream == 0xFF)
            break;
        hash = warm_fnv(&element, sizeof(element), hash);
    }
    return hash;
}

constexpr u32 WARM_MAGIC = 0x57505358; // «XSPW»
constexpr u32 WARM_VERSION = 1;

void warm_path(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "vk_pipeline_list.bin");
    for (char* c = path; *c; ++c)
        if (*c == 0x5c) // обратная косая
            *c = '/';
}

struct vk_warm_job
{
    xr_vector<vk_pipeline_key> keys;
    xr_vector<VertexElement> elements;
    vk_vertex_fix fix;
    bool hasFix{};
    const vk_program_runtime* runtime{};
    GLuint program{};
};

void warm_job_run(vk_warm_job* job)
{
    vk_backend_data& b = B();
    for (const vk_pipeline_key& key : job->keys)
    {
        if (key.vertexFix && !job->hasFix)
            continue;
        const VkPipeline pipeline =
            pipeline_build(key, *job->runtime, job->elements, key.vertexFix ? &job->fix : nullptr, true);
        if (!pipeline)
            continue;
        bool kept = false;
        {
            std::scoped_lock guard(b.tables);
            const auto it = b.programs.find(job->program);
            if (it != b.programs.end() && it->second == job->runtime)
                kept = b.pipelines.emplace(key, pipeline).second;
        }
        if (kept)
            warm().built.fetch_add(1);
        else
            vkDestroyPipeline(HW.device, pipeline, nullptr); // никем не привязан: поток кадра успел собрать сам
    }
    xr_delete(job);
    warm().running.fetch_sub(1);
}

// Годится ли запись списка этому запуску. Список общий для всех драйверов телефона: Turnip идёт путём 1.3, системный
// Adreno -- запасным. Ключ пути 1.3 на запасном пути давал конвейер без прохода (renderPass = 0), и драйвер падал
// внутри vkCreateGraphicsPipelines. Чужие записи остаются в списке -- пригодятся, когда драйвер вернут.
// current -- ключ, только что собранный потоком кадра для той же программы и раскладки вершин.
bool warm_key_usable(const vk_pipeline_key& key, const vk_pipeline_key& current)
{
    if (((key.legacyState & LEGACY_VALID) != 0) != HW.legacyRendering)
        return false;
    if (key.vertexFix != current.vertexFix)
        return false;
    if (key.shadingRate && !HW.hasShadingRateAttachment)
        return false;
    const auto supported = [](VkFormat format, VkFormatFeatureFlags feature)
    {
        if (format == VK_FORMAT_UNDEFINED)
            return true;
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(HW.gpu, format, &properties);
        return (properties.optimalTilingFeatures & feature) != 0;
    };
    for (const VkFormat format : key.color)
        if (!supported(format, VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT))
            return false;
    return supported(key.depth, VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
}

// Поток кадра только что собрал конвейер (промах кэша): записать его в список и, если пара «программа + раскладка
// вершин» встретилась впервые, собрать остальные её конвейеры из списка на рабочем потоке. Зовётся под b.tables.
void warm_on_build(vk_backend_data& b, const vk_pipeline_key& key, const vk_program_runtime& runtime,
    const SDeclaration* decl)
{
    if (!g_vk_pso_warm || !decl || !runtime.name.c_str() || !TaskScheduler)
        return;
    u32 pass = 0;
    if (key.renderPass)
    {
        if (key.renderPass == u64(b.direct.passLoad))
            pass = 1;
        else if (key.renderPass == u64(b.direct.sceneLoad))
            pass = 2;
        else
            return;
    }
    vk_warm_record record{};
    record.name = warm_fnv(runtime.name.c_str(), xr_strlen(runtime.name.c_str()));
    record.decl = warm_decl_hash(decl->dcl_code);
    record.pass = pass;
    record.key = key;
    record.key.program = 0;
    record.key.declaration = 0;
    record.key.renderPass = 0;
    const u64 hash = warm_fnv(&record, sizeof(record));

    vk_warm_state& w = warm();
    vk_warm_job* job = nullptr;
    {
        std::scoped_lock guard(w.lock);
        if (w.known.insert(hash).second)
        {
            w.records.push_back(record);
            w.dirty = true;
        }
        const u64 pair = (u64(key.program) << 32) | u64(key.declaration);
        if (!w.requested.insert(pair).second)
            return;
        for (const vk_warm_record& r : w.records)
        {
            if (r.name != record.name || r.decl != record.decl)
                continue;
            if (!warm_key_usable(r.key, key))
                continue;
            vk_pipeline_key k = r.key;
            k.program = key.program;
            k.declaration = key.declaration;
            if (r.pass == 1)
                k.renderPass = u64(b.direct.passLoad);
            else if (r.pass == 2)
                k.renderPass = u64(b.direct.sceneLoad);
            if (r.pass && !k.renderPass)
                continue;
            if (b.pipelines.find(k) != b.pipelines.end())
                continue;
            if (!job)
                job = xr_new<vk_warm_job>();
            job->keys.push_back(k);
        }
    }
    if (!job)
        return;
    job->elements = decl->dcl_code;
    if (const vk_vertex_fix* fix = vertex_fix_of(decl))
    {
        job->fix = *fix;
        job->hasFix = true;
    }
    job->runtime = &runtime;
    job->program = key.program;
    w.running.fetch_add(1);
    TaskScheduler->AddTask([job] { warm_job_run(job); });
}

// Программы и устройство нельзя трогать, пока идёт предсборка.
void warm_wait()
{
    vk_warm_state& w = warm();
    while (w.running.load())
    {
        if (!TaskScheduler || !TaskScheduler->ExecuteOneTask())
            std::this_thread::yield();
    }
}

void warm_load()
{
    vk_warm_state& w = warm();
    std::scoped_lock guard(w.lock);
    w.records.clear();
    w.known.clear();
    w.requested.clear();
    w.dirty = false;
    string_path path;
    warm_path(path);
    FILE* f = fopen(path, "rb");
    if (!f)
        return;
    u32 header[4]{};
    if (fread(header, sizeof(header), 1, f) == 1 && header[0] == WARM_MAGIC && header[1] == WARM_VERSION &&
        header[2] == u32(sizeof(vk_warm_record)) && header[3] <= 65536)
    {
        w.records.resize(header[3]);
        if (header[3] && fread(w.records.data(), sizeof(vk_warm_record), header[3], f) != header[3])
            w.records.clear();
        for (const vk_warm_record& r : w.records)
            w.known.insert(warm_fnv(&r, sizeof(r)));
    }
    fclose(f);
    Msg("* Vulkan: список конвейеров для предсборки прочитан, записей %u", u32(w.records.size()));
}

void warm_save()
{
    vk_warm_state& w = warm();
    xr_vector<vk_warm_record> records;
    {
        std::scoped_lock guard(w.lock);
        if (!w.dirty)
            return;
        w.dirty = false;
        records = w.records;
    }
    if (records.size() > 65536)
        return;
    string_path path, tmp;
    warm_path(path);
    strconcat(sizeof(tmp), tmp, path, ".tmp");
    if (FILE* f = fopen(tmp, "wb"))
    {
        const u32 header[4] = { WARM_MAGIC, WARM_VERSION, u32(sizeof(vk_warm_record)), u32(records.size()) };
        const bool ok = fwrite(header, sizeof(header), 1, f) == 1 &&
            (records.empty() || fwrite(records.data(), sizeof(vk_warm_record), records.size(), f) == records.size());
        fclose(f);
        if (ok)
            rename(tmp, path);
        else
            remove(tmp);
    }
}
} // namespace

// Можно ли читать формат с линейным фильтром. Mali-G57 32-битные float (R32F -- яркость для адаптации глаза, 1x1)
// линейно не фильтрует; выборка с линейным сэмплером там не определена и давала ноль: экспозиция уходила в потолок,
// картинка «пересвечена» (Infinix Hot 50, 20.10). Adreno такие форматы фильтрует.
bool vk_format_linear_filterable(VkFormat format)
{
    static std::mutex lock;
    static std::unordered_map<int, bool> known;
    std::scoped_lock guard(lock);
    const auto it = known.find(int(format));
    if (it != known.end())
        return it->second;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(HW.gpu, format, &properties);
    const bool ok = (properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    known.emplace(int(format), ok);
    if (!ok)
        Msg("~ Vulkan: формат %d не фильтруется линейно -- такие текстуры читаются точечной выборкой", int(format));
    return ok;
}

// Сэмплер для текстуры: линейный фильтр на формате, который его не поддерживает, -- точечная выборка (для текстуры
// 1x1 результат тот же; иначе выборка не определена вовсе).
const vk_sampler_desc& sampler_for_texture(const vk_sampler_desc& desc, GLuint surface, vk_sampler_desc& storage)
{
    const auto linear = [](u32 f) { return f == D3DTEXF_LINEAR || f == D3DTEXF_ANISOTROPIC; };
    if (!surface || !(linear(desc.magFilter) || linear(desc.minFilter) || linear(desc.mipFilter)))
        return desc;
    vk_texture_brief brief;
    if (!vk_texture_brief_info(surface, brief) || vk_format_has_depth(brief.format) || vk_format_linear_filterable(brief.format))
        return desc;
    storage = desc;
    storage.magFilter = D3DTEXF_POINT;
    storage.minFilter = D3DTEXF_POINT;
    if (storage.mipFilter != D3DTEXF_NONE)
        storage.mipFilter = D3DTEXF_POINT;
    storage.maxAnisotropy = 1;
    return storage;
}

// Текстура для чтения шейдером. Привязок без источника в Vulkan не бывает, и
// подходящей текстуры может не оказаться: её не загрузили, она другого вида или
// в неё прямо сейчас рисуют. Тогда ставится заглушка -- как пустая привязка GL.
VkImageView sampled_view(vk_context& c, GLuint id, const vk_draw_desc& draw, int dim, bool shadow,
    pcstr program, u16 stage)
{
    vk_backend_data& b = B();
    if (c.clearPending && id &&
        (id == c.clearDepthTarget || id == c.clearColorTarget[0] || id == c.clearColorTarget[1] ||
            id == c.clearColorTarget[2]))
    {
        pending_flush(c, "чтение цели");
        pass_end(c, "очистка перед чтением");
    }
    vk_texture_brief texture;
    GLuint use = id;
    bool ok = id && vk_texture_brief_info(id, texture) && texture.image && texture.view;

    if (ok)
    {
        const int kind = texture.target == GL_TEXTURE_3D ? 1 : texture.target == GL_TEXTURE_CUBE_MAP ? 2 : 0;
        if (kind != dim || (shadow && !vk_format_has_depth(texture.format)))
            ok = false;
    }
    if (ok && (id == draw.depth || id == draw.color[0] || id == draw.color[1] || id == draw.color[2]))
        ok = false;
    // Опыт 32768: G-буфер и накопитель света читаются из заглушки 1x1 --
    // потолок выигрыша, если бы проходы света брали их из плиточной памяти.
    if (ok && (g_vk_exp & 32768))
    {
        vk_texture full;
        if (vk_texture_info(id, full) && full.name.c_str() &&
            (0 == xr_strcmp(full.name.c_str(), "$user$position") || 0 == xr_strcmp(full.name.c_str(), "$user$albedo") ||
                0 == xr_strcmp(full.name.c_str(), "$user$accum")))
            ok = false;
    }

    if (!ok)
    {
        if (g_vk_trace)
        {
            vk_texture had;
            const bool known = id && vk_texture_info(id, had);
            UNUSED(had);
            Msg("~ Vulkan: %s, стадия %u: заглушка вместо текстуры %u '%s' (вид %d, тень %d, цель 0x%x)",
                program, stage, id, known ? had.name.c_str() : "?", dim, int(shadow),
                known ? u32(had.target) : 0u);
        }
        use = shadow ? b.dummyDepth : dim == 1 ? b.dummy3D : dim == 2 ? b.dummyCube : b.dummy2D;
        if (!use || !vk_texture_brief_info(use, texture) || !texture.image)
            return VK_NULL_HANDLE;
    }

    // Проход мира в экран не закрывается ради смены раскладки (см. sceneRead): заглушка в этом кадре, перевод --
    // перед проходом мира в следующих.
    if (c.passOpen && c.passScene && texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    {
        {
            std::scoped_lock lock(b.sceneReadLock);
            bool known = false;
            for (u32 i = 0; i < b.sceneReadCount; ++i)
                known |= b.sceneRead[i] == use;
            if (!known && b.sceneReadCount < vk_backend_data::SCENE_READ_MAX)
            {
                b.sceneRead[b.sceneReadCount++] = use;
                vk_texture full;
                Msg("~ Vulkan: в проходе мира текстура '%s' не для чтения (%s) -- переводится до прохода",
                    vk_texture_info(use, full) && full.name.c_str() ? full.name.c_str() : "?", program);
            }
        }
        use = shadow ? b.dummyDepth : dim == 1 ? b.dummy3D : dim == 2 ? b.dummyCube : b.dummy2D;
        if (!use || !vk_texture_brief_info(use, texture) || !texture.image ||
            texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            return VK_NULL_HANDLE;
    }

    touch(c, use);
    // Вторичный буфер не может ни закрыть проход, ни поставить барьер. Материалы теней загружены и в раскладке для
    // чтения (vk_texture_seal), так что сюда не попадает ничего; если попадёт -- заглушка и запись в журнал.
    if (c.secondary && texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    {
        static std::atomic<u32> reported{};
        vk_texture full;
        if (reported.fetch_add(1) < 8)
            Msg("! Vulkan: во вторичном буфере текстура '%s' не для чтения (%s) -- заглушка",
                vk_texture_info(use, full) && full.name.c_str() ? full.name.c_str() : "?", program);
        use = shadow ? b.dummyDepth : dim == 1 ? b.dummy3D : dim == 2 ? b.dummyCube : b.dummy2D;
        if (!use || !vk_texture_brief_info(use, texture) || !texture.image ||
            texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            return VK_NULL_HANDLE;
        return texture.view;
    }
    if (texture.layout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
    {
        // Раскладку изображения внутри прохода менять нельзя.
        if (c.passOpen)
        {
            std::scoped_lock lock(b.readAfterLock);
            const u32 count = b.readAfterCount.load();
            bool known = false;
            for (u32 i = 0; i < count; ++i)
                known |= b.readAfter[i].load() == use;
            if (!known && count < vk_backend_data::READ_AFTER_MAX)
            {
                b.readAfter[count].store(use);
                b.readAfterCount.store(count + 1, std::memory_order_release);
            }
        }
        if (g_vk_profile && c.passOpen)
        {
            string256 why;
            vk_texture full;
            xr_sprintf(why, "чтение %s", vk_texture_info(use, full) && full.name.c_str() ? full.name.c_str() : "?");
            pass_end(c, why);
        }
        pass_end(c);
        vk_texture_barrier(c.cmd, use, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }
    return texture.view;
}

GLuint dummy_texture(GLenum target, VkFormat format, vk_texture_kind kind, pcstr name)
{
    const u32 layers = target == GL_TEXTURE_CUBE_MAP ? 6 : 1;
    const GLuint id = vk_texture_create(target, 1, 1, 1, 1, format, kind);
    if (!id)
        return 0;
    vk_texture_set_name(id, name);
    if (kind == vk_texture_sampled)
    {
        const u32 white = 0xFFFFFFFF;
        for (u32 layer = 0; layer < layers; ++layer)
            vk_texture_write(id, layer, 0, &white, sizeof(white));
        vk_texture_seal(id);
    }
    return id;
}
} // namespace

void vk_backend_vertex_source_destroyed(GLuint id)
{
    xr_vector<GLuint> drop;
    {
        std::scoped_lock lock(g_converted_lock);
        for (size_t i = 0; i < g_converted.size();)
        {
            if (g_converted[i].source == id)
            {
                drop.push_back(g_converted[i].id);
                g_converted[i] = g_converted.back();
                g_converted.pop_back();
            }
            else
                ++i;
        }
    }
    // Вне замка: удаление копии само зовёт эту функцию (копия -- тоже буфер вершин).
    for (const GLuint copy : drop)
        vk_buffer_destroy(copy);
}

std::atomic<u32> g_vk_programs_generation{ 0 };

vk_program_runtime* vk_backend_program(GLuint id)
{
    vk_backend_data& b = B();
    if (!id || !b.initialized)
        return nullptr;

    // Таблица программ общая на все контексты, поэтому под замком. На горячем
    // пути до неё доходит редко: у контекста есть память о последней программе.
    std::scoped_lock guard(b.tables);
    const auto it = b.programs.find(id);
    if (it != b.programs.end())
        return it->second;
    vk_program_runtime* runtime = program_build(id);
    b.programs.emplace(id, runtime);
    return runtime;
}

void vk_backend_inherit_globals(u32 context, GLuint from, GLuint to)
{
    if (!from || !to || from == to || context >= R__NUM_CONTEXTS)
        return;
    vk_program_runtime* source = vk_backend_program(from);
    vk_program_runtime* target = vk_backend_program(to);
    vk_program a;
    vk_program b;
    if (!source || !target || !vk_program_get(from, a) || !vk_program_get(to, b))
        return;
    const xr_vector<u8>& in = source->contexts[context].values;
    vk_program_runtime::context_globals& out = target->contexts[context];
    for (const vk_program_uniform& u : b.uniforms)
    {
        if (u.kind == vk_uniform_sampler || u.offset < 0)
            continue;
        for (const vk_program_uniform& v : a.uniforms)
        {
            if (v.offset < 0 || v.name != u.name || v.vectorSize != u.vectorSize || v.matrixCols != u.matrixCols ||
                v.arraySize != u.arraySize)
                continue;
            const u32 size = u.arraySize > 1 ? u32(u.arrayStride * u.arraySize)
                : u.matrixCols ? u32(16 * u.matrixCols) : u32(4 * u.vectorSize);
            if (size_t(v.offset) + size <= in.size() && size_t(u.offset) + size <= out.values.size())
            {
                std::memcpy(out.values.data() + u.offset, in.data() + v.offset, size);
                out.dirty = true;
            }
            break;
        }
    }
}

void vk_backend_forget_program(GLuint id)
{
    vk_backend_data& b = B();
    warm_wait();
    {
        std::scoped_lock guard(warm().lock);
        warm().requested.clear();
    }
    std::scoped_lock guard(b.tables);
    for (vk_context& context : b.contexts)
    {
        if (context.lastProgramId == id)
        {
            context.lastProgramId = 0;
            context.lastProgram = nullptr;
        }
        context.lastPipeline = VK_NULL_HANDLE;
    }

    const auto it = b.programs.find(id);
    if (it == b.programs.end())
        return;

    vk_program_runtime* runtime = it->second;
    b.programs.erase(it);
    g_vk_programs_generation.fetch_add(1);
    if (!runtime)
        return;

    // Конвейеры этой программы больше ни на что не годятся: их раскладка уходит
    // вместе с ней.
    for (auto pipeline = b.pipelines.begin(); pipeline != b.pipelines.end();)
    {
        if (pipeline->first.program != id)
        {
            ++pipeline;
            continue;
        }
        vk_retired dead;
        dead.pipeline = pipeline->second;
        retire(std::move(dead));
        pipeline = b.pipelines.erase(pipeline);
    }

    vk_retired item;
    item.layout = runtime->layout;
    item.setLayout = runtime->setLayout;
    item.vertex = runtime->vertex;
    item.fragment = runtime->fragment;
    retire(std::move(item));
    xr_delete(runtime);
}

void vk_backend_set_state(u32 context, const vkState* state)
{
    C(context).state = state;
}

void vk_backend_forget_state(const vkState* state)
{
    for (vk_context& context : B().contexts)
    {
        if (context.state == state)
            context.state = nullptr;
    }
}

void vk_backend_set_viewport(u32 context, s32 x, s32 y, s32 width, s32 height, float minDepth, float maxDepth)
{
    // Начало отсчёта то же, что у GL: строка 0 -- сторона NDC y = -1.
    VkViewport& viewport = C(context).viewport;
    viewport.x = float(x);
    viewport.y = float(y);
    viewport.width = float(width);
    viewport.height = float(height);
    viewport.minDepth = minDepth;
    viewport.maxDepth = maxDepth;
}

void vk_backend_set_scissor(u32 context, bool enabled, s32 x, s32 y, s32 width, s32 height)
{
    vk_context& c = C(context);
    c.scissorEnabled = enabled;
    c.scissor.offset = { x, y };
    c.scissor.extent = { u32(std::max(width, 0)), u32(std::max(height, 0)) };
}

void vk_backend_submit_context(u32 context)
{
    vk_backend_data& b = B();
    if (!b.initialized || context == CHW::IMM_CTX_ID || context >= R__NUM_CONTEXTS)
        return;

    vk_context& c = C(context);

    // Контекст дописан. В очередь кадра он встанет не здесь: место ему находит
    // поток кадра, когда сам дойдёт до следующей команды.
    pending_flush(c, "конец контекста");
    std::scoped_lock guard(b.orderLock);
    if (!c.recording)
        return;
    pass_end(c, "конец буфера");
    ts_write(c, c.tsOpen);
    vkEndCommandBuffer(c.cmd);
    c.recording = false;
    b.pending.push_back(c.cmd);
    b.pendingTouchedOverflow |= c.touchedOverflow;
    for (u32 i = 0; i < c.touchedCount; ++i)
    {
        bool known = false;
        for (u32 j = 0; j < b.pendingTouchedCount && !known; ++j)
            known = b.pendingTouched[j] == c.touched[i];
        if (known)
            continue;
        if (b.pendingTouchedCount < vk_backend_data::PENDING_TOUCHED_MAX)
            b.pendingTouched[b.pendingTouchedCount++] = c.touched[i];
        else
            b.pendingTouchedOverflow = true;
    }
}

bool vk_backend_secondary_prepare(const GLuint color[3], GLuint depth)
{
    vk_backend_data& b = B();
    vk_backend_data::secondary_pass& sp = b.secondaryPass;
    sp.ready = false;
    // Только запасной путь (классические проходы): на пути 1.3 (dynamic rendering) вторичные буферы теней источников давали
    // на экране прямоугольники с другим светом -- Mali-G720 (Poco X8 Pro), ТЧ (R4) и ЧН (R2), бета-тест 1-2.11; в патче 001
    // (1z38) режима ещё не было. Проверен он был только на запасном пути (Poco X4 GT, Vulkan 1.1).
    if (!g_vk_mt_lights || !b.initialized || !HW.device || !HW.legacyRendering)
        return false;

    sp = {};
    u32 width = UINT32_MAX, height = UINT32_MAX;
    bool any = false;
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
    {
        sp.color[i] = color[i];
        sp.colorFormat[i] = VK_FORMAT_UNDEFINED;
        vk_texture t;
        if (!color[i] || !vk_texture_info(color[i], t) || !t.image)
        {
            sp.color[i] = 0;
            continue;
        }
        sp.colorFormat[i] = t.format;
        sp.samples = std::max(sp.samples, t.samples);
        width = std::min(width, t.width);
        height = std::min(height, t.height);
        any = true;
        if (i == 0)
            sp.projector = t.name.c_str() && 0 == xr_strcmp(t.name.c_str(), "$user$projector");
    }
    if (depth)
    {
        vk_texture t;
        if (!vk_texture_info(depth, t) || !t.image)
            return false;
        sp.depth = depth;
        sp.depthFormat = t.format;
        sp.stencilFormat = vk_format_has_stencil(t.format) ? t.format : VK_FORMAT_UNDEFINED;
        sp.samples = std::max(sp.samples, t.samples);
        sp.smap = t.name.c_str() && 0 == xr_strcmp(t.name.c_str(), "$user$smap_depth");
        width = std::min(width, t.width);
        height = std::min(height, t.height);
        any = true;
    }
    if (!any || !width || !height)
        return false;
    if (HW.legacyRendering)
    {
        // Совместимость проходов -- по форматам и сэмплам; загрузка и выгрузка не в счёт (как у конвейеров).
        vk_legacy_pass_key passKey{};
        for (u32 i = 0; i < COLOR_SLOTS; ++i)
            passKey.compat.color[i] = sp.colorFormat[i];
        passKey.compat.depth = sp.depthFormat;
        passKey.compat.samples = sp.samples;
        sp.legacyPass = legacy_pass_get(passKey);
        if (!sp.legacyPass)
            return false;
    }
    sp.width = width;
    sp.height = height;
    sp.ready = true;
    return true;
}

bool vk_backend_secondary_begin(u32 context)
{
    vk_backend_data& b = B();
    if (!b.secondaryPass.ready || context == CHW::IMM_CTX_ID || context >= R__NUM_CONTEXTS)
        return false;
    vk_context& c = C(context);
    if (c.recording)
    {
        // Контекст пишется первичным буфером (не отправлен) -- вторичный в нём начинать нельзя.
        Msg("! Vulkan: контекст %u ещё пишется -- вторичный буфер не начат", context);
        return false;
    }
    c.secondary = true;
    c.secondaryCmd = VK_NULL_HANDLE;
    return true;
}

void vk_backend_secondary_end(u32 context)
{
    if (context == CHW::IMM_CTX_ID || context >= R__NUM_CONTEXTS)
        return;
    vk_context& c = C(context);
    if (!c.secondary)
        return;
    if (c.recording)
    {
        vkEndCommandBuffer(c.cmd);
        c.secondaryCmd = c.cmd;
    }
    c.recording = false;
    c.passOpen = false;
    c.secondary = false;
    // Запросы видимости идут в контекст, в котором пишет поток (t_context): поток снова свободен.
    t_context = CHW::IMM_CTX_ID;
}

void vk_backend_secondary_pass_begin()
{
    vk_backend_data& b = B();
    const vk_backend_data::secondary_pass& sp = b.secondaryPass;
    if (!sp.ready)
        return;
    vk_context& c = imm();
    imm_sync();
    // Проход открывается заново, даже если те же цели уже открыты своими отрисовками: в проход для вторичных
    // буферов ничего другого писать нельзя.
    pass_end(c, "проход для вторичных буферов");
    pass_apply(c, sp.color, sp.depth, {}, true);
}

void vk_backend_secondary_execute(u32 context)
{
    if (context == CHW::IMM_CTX_ID || context >= R__NUM_CONTEXTS)
        return;
    vk_context& source = C(context);
    const VkCommandBuffer cmd = source.secondaryCmd;
    source.secondaryCmd = VK_NULL_HANDLE;
    if (!cmd)
        return; // в контексте не было ни одной отрисовки
    vk_context& c = imm();
    if (!c.recording || !c.passOpen || !c.passSecondary)
    {
        static u32 reported = 0;
        if (reported++ < 8)
            Msg("! Vulkan: вторичный буфер контекста %u без прохода -- не исполнен", context);
        return;
    }
    vkCmdExecuteCommands(c.cmd, 1, &cmd);
}

void vk_backend_secondary_pass_end()
{
    vk_context& c = imm();
    if (c.passOpen && c.passSecondary)
        pass_end(c, "вторичные буферы исполнены");
}

void vk_backend_invalidate_sets()
{
    // Не рушим кэш посреди кадра: наборы читают уже записанные команды. Каждый
    // контекст сбросит свой в начале своего следующего кадра.
    ++B().setsGeneration;
    ++g_vk_hitch_invalidations;
}

void vk_backend_query_begin(GLuint id)
{
    vk_backend_data& b = B();
    vk_context& c = C(t_context);
    if (!b.initialized || !b.queryPool || !id)
        return;
    if (c.recording && c.owner.load() != this_thread())
        return; // чужой контекст -- запрос пропускаем, объект сочтётся видимым
    if (c.secondary)
        return; // во вторичном буфере запросов нет -- объект сочтётся видимым
    if (!context_begin(c))
        return;

    // Запрос, который не успели закрыть, закрывается здесь: вложенных не бывает.
    query_finish(c);

    vk_backend_data::query_record& record = b.queries[id];
    if (b.queryNext >= (HW.frameSlot % 2 + 1) * QUERY_SLOTS)
    {
        // Мест на кадр не хватило -- этот запрос останется без ответа, и движок
        // сочтёт объект видимым.
        record.slot = u32(-1);
        record.written = false;
        return;
    }
    ++b.queryIssued;
    record.slot = b.queryNext++;
    record.frame = b.frame;
    record.written = false;
    record.empty = true;
    b.queryPending = id;
}

void vk_backend_query_end(GLuint id)
{
    vk_backend_data& b = B();
    vk_context& c = C(t_context);
    if (!b.initialized || !b.queryPool || !id)
        return;

    const auto it = b.queries.find(id);
    if (it == b.queries.end() || it->second.slot == u32(-1))
        return;

    if (b.queryActive == s32(it->second.slot))
    {
        query_finish(c);
        it->second.written = true;
        b.queriesWritten.emplace_back(id, it->second.slot);
    }
    else if (it->second.empty)
    {
        // Между началом и концом не было ни одной отрисовки: закрытых точек
        // нет, как и ответил бы GL.
        it->second.written = false;
    }
    if (b.queryPending == id)
        b.queryPending = 0;
}

bool vk_backend_query_ready(GLuint id)
{
    vk_backend_data& b = B();
    if (!b.initialized || !b.queryPool || !id)
        return false;
    const auto it = b.queries.find(id);
    if (it == b.queries.end() || it->second.slot == u32(-1))
        return false;
    if (it->second.empty && !it->second.written)
        return true; // отрисовок не было -- ответ известен без видеочипа
    if (!it->second.written)
        return false;

    u64 value = 0;
    return VK_SUCCESS == vkGetQueryPoolResults(HW.device, b.queryPool, it->second.slot, 1, sizeof(value), &value,
        sizeof(value), VK_QUERY_RESULT_64_BIT);
}

u64 vk_backend_query_value(GLuint id)
{
    vk_backend_data& b = B();
    if (!b.initialized || !b.queryPool || !id)
        return 1;
    const auto it = b.queries.find(id);
    if (it == b.queries.end() || it->second.slot == u32(-1))
        return 1;
    if (it->second.empty && !it->second.written)
        return 0;

    u64 value = 0;
    if (VK_SUCCESS != vkGetQueryPoolResults(HW.device, b.queryPool, it->second.slot, 1, sizeof(value), &value,
            sizeof(value), VK_QUERY_RESULT_64_BIT))
        return 1; // ответа нет -- считаем видимым, как и GL-рендер
    ++b.queryAnswered;
    if (!value)
        ++b.queryHidden;
    return value;
}

void vk_backend_query_forget(GLuint id)
{
    vk_backend_data& b = B();
    if (b.queryPending == id)
        b.queryPending = 0;
    b.queries.erase(id);
}

// vk_profile: отрисовки и вершины (индексы) по программам -- чьи треугольники
// занимают кадр. Отчёт -- вместе с остальной строкой кадра, затем обнуление.
namespace
{
vk_spin_lock g_prog_lock;
xr_map<shared_str, std::pair<u64, u64>> g_prog_stats;
}

void vk_prof_prog_add(pcstr name, u32 count)
{
    std::scoped_lock guard(g_prog_lock);
    auto& s = g_prog_stats[name];
    ++s.first;
    s.second += count;
}

void vk_backend_prog_report(double frames)
{
    xr_vector<std::pair<shared_str, std::pair<u64, u64>>> v;
    {
        std::scoped_lock guard(g_prog_lock);
        v.assign(g_prog_stats.begin(), g_prog_stats.end());
        g_prog_stats.clear();
    }
    if (v.empty() || frames <= 0)
        return;
    std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.second.second > b.second.second; });
    Msg("* Vulkan: программы -- отрисовок и тыс. треугольников на кадр:");
    for (size_t i = 0; i < v.size() && i < 24; ++i)
        Msg("*   %7.1f %8.1f  %s", double(v[i].second.first) / frames, double(v[i].second.second) / 3000.0 / frames,
            v[i].first.c_str());
}

void vk_backend_stats(u32& draws, u32& passes, u32& pipelines, u32& skipped)
{
    vk_backend_data& b = B();
    draws = passes = skipped = 0;
    for (const vk_context& context : b.contexts)
    {
        draws += context.draws;
        passes += context.passes;
        skipped += context.skipped;
    }
    std::scoped_lock guard(b.tables);
    pipelines = u32(b.pipelines.size());
}

void vk_backend_query_stats(u32& issued, u32& answered, u32& hidden)
{
    issued = B().queryIssued;
    answered = B().queryAnswered;
    hidden = B().queryHidden;
}

u32 vk_backend_clears_on_load()
{
    u32 total = 0;
    for (const vk_context& context : B().contexts)
        total += context.clearsOnLoad;
    return total;
}

u32 vk_backend_sets_reused()
{
    u32 total = 0;
    for (const vk_context& context : B().contexts)
        total += context.setReused;
    return total;
}

u64 vk_backend_draw_ticks()
{
    return B().drawTicks;
}

void vk_backend_present_breakdown(u64& fence, u64& acquire, u64& submit, u64& present)
{
    fence = B().fenceTicks;
    acquire = B().acquireTicks;
    submit = B().submitTicks;
    present = B().presentTicks;
}

void vk_backend_draw_breakdown(u64& textures, u64& descriptors, u64& pipelines, u64& states)
{
    textures = B().textureTicks;
    descriptors = B().descriptorTicks;
    pipelines = B().pipelineTicks;
    states = B().stateTicks;
}

// Опыты по цене материалов (картинку не берегут): 1024 -- без отрисовок с
// альфа-тестом (листва, трава; шейдеры *aref*), 2048 -- без деревьев,
// 4096 -- без земли, 8192 -- без всего G-буфера, 16384 -- без теней,
// 256 -- без неба, 512 -- без сведения света (combine_1).
static bool exp_skip_draw(const vk_program_runtime* runtime)
{
    const bool bySkip = g_vk_skip[0] && 0 != xr_strcmp(g_vk_skip, "-");
    if (!(bySkip || (g_vk_exp & (256 | 512 | 1024 | 2048 | 4096 | 8192 | 16384))) || !runtime || !runtime->name.c_str())
        return false;
    pcstr name = runtime->name.c_str();
    if (bySkip && strstr(name, g_vk_skip))
        return true;
    if ((g_vk_exp & 256) && !strncmp(name, "sky", 3))
        return true;
    if ((g_vk_exp & 512) && !strncmp(name, "combine_1", 9))
        return true;
    if ((g_vk_exp & 4096) && strstr(name, "deffer_impl"))
        return true;
    if ((g_vk_exp & 8192) && !strncmp(name, "deffer", 6))
        return true;
    if ((g_vk_exp & 16384) && !strncmp(name, "shadow", 6))
        return true;
    if ((g_vk_exp & 1024) && strstr(name, "aref") && strstr(name, "deffer"))
        return true;
    if ((g_vk_exp & 2048) && strstr(name, "deffer_tree"))
        return true;
    return false;
}

namespace
{
// Буфер по имени: статическая геометрия рисуется подряд из одних и тех же буферов, и поиск в таблице под замком
// на каждую отрисовку (две-три штуки) стоил ~1,7% потока кадра. Версия читается до поиска: изменение таблицы
// между ними оставит в памятке старую версию, и следующая отрисовка найдёт заново.
inline bool buffer_by_name(vk_context::buffer_memo& memo, GLuint id, VkBuffer& out)
{
    const u64 version = vk_buffer_table_version();
    if (memo.id == id && memo.version == version && memo.buffer)
    {
        out = memo.buffer;
        return true;
    }
    void* mapped = nullptr;
    if (!vk_buffer_brief_info(id, out, mapped) || !out)
        return false;
    memo.id = id;
    memo.version = version;
    memo.buffer = out;
    return true;
}
} // namespace

namespace
{
// Проход открыт без глубины, а она понадобилась: закрыть и открыть заново с ней. Цвет нового прохода загружается
// из памяти -- нарисованное до этого места остаётся как было.
bool depth_elide_restart(vk_context& c, const GLuint color[COLOR_SLOTS], GLuint depth)
{
    const s32 slot = c.passElideSlot;
    if (slot >= 0)
    {
        c.elide[slot].quiet = 0;
        ++c.elide[slot].misses;
    }
    pass_end(c, "понадобилась глубина");
    c.forceSlot = slot;
    c.forceDepth = true;
    const bool ok = pass_apply(c, color, depth);
    c.forceDepth = false;
    c.forceSlot = -1;
    return ok;
}
} // namespace

namespace
{
// PowerVR (vendorID 0x1010): игроки 18-19.11 -- SIGSEGV внутри драйвера (vulkan.sp9863a.so, vulkan.mtk.so) на самой первой
// отрисовке интерфейса, при этом на путях 1.3 и запасном одинаково; по журналу не видно, какая команда. Пока на PowerVR --
// отметки в кольце событий перед каждой командой первых отрисовок (читаются при следующем запуске).
u32 g_pvr_marks = 0;
}
#if defined(XR_PLATFORM_ANDROID)
#define pvr_diag(...)     do     {         if (g_pvr_marks < 60 && HW.gpuProperties.vendorID == 0x1010)         {             ++g_pvr_marks;             xr_mark_event("PowerVR отрисовка: " __VA_ARGS__);         }     } while (false)
#else
#define pvr_diag(...) do {} while (false)
#endif

void vk_backend_draw(const vk_draw_desc& draw)
{
    vk_backend_data& b = B();
    if (!b.initialized || !draw.decl || !draw.count)
        return;

    vk_context& c = C(draw.context);
    if (c.id == CHW::IMM_CTX_ID)
        imm_sync();

    t_context = c.id;

    // Во сколько обходится процессору собственно отрисовка: кадр упирается в
    // него, и надо знать, чья это часть -- рендера или движка. Часы спрашиваются
    // только по просьбе (vk_profile): полторы тысячи отрисовок на кадр, и десяток
    // обращений к часам в каждой сами стоят полмиллисекунды.
    const u64 started = g_vk_profile ? CPU::QPC() : 0;
    struct draw_timer
    {
        vk_backend_data& backend;
        u64 started;
        ~draw_timer()
        {
            if (g_vk_profile)
                backend.drawTicks += CPU::QPC() - started;
        }
    } timer{ b, started };

    vk_program_runtime* runtime = (c.lastProgramId == draw.program && c.lastProgram)
        ? c.lastProgram : vk_backend_program(draw.program);
    c.lastProgramId = draw.program;
    c.lastProgram = runtime;
    if (runtime && runtime->vrs < 0)
    {
        // Шейдеры, которым можно закрашивать блоками: освещение и сведение
        // кадра, без discard (маска солнца отсекает пиксели -- ей нельзя).
        static const pcstr allowed[] = { "accum_sun_near", "accum_sun_far", "accum_sun_nomsaa", "accum_spot",
            "accum_omni", "combine_1_nomsaa", "combine_volumetric", "combine_2", "sky2" };
        pcstr ps = runtime->name.c_str() ? strchr(runtime->name.c_str(), '|') : nullptr;
        runtime->vrs = 0;
        if (ps)
        {
            ++ps;
            for (pcstr prefix : allowed)
                if (0 == strncmp(ps, prefix, xr_strlen(prefix)))
                    runtime->vrs = 1;
        }
    }
    if (runtime && runtime->liteRate < 0)
    {
        // Мир (земля, листва, свет поверх них); руки, оружие, модели, вода, интерфейс -- всегда 1x1.
        static const pcstr coarse[] = { "lmap", "vert", "tree_", "detail", "add_spot", "add_point", "sky2" };
        pcstr ps = runtime->name.c_str() ? strchr(runtime->name.c_str(), '|') : nullptr;
        runtime->liteRate = 0;
        if (ps)
        {
            ++ps;
            for (pcstr prefix : coarse)
                if (0 == strncmp(ps, prefix, xr_strlen(prefix)))
                    runtime->liteRate = 1;
        }
    }
    if (!runtime || !runtime->valid)
    {
        ++c.skipped;
        if (g_vk_trace)
            Msg("~ Vulkan: пропуск -- программа %u не собралась", draw.program);
        return;
    }

    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return;

    // Из чего сложится набор дескрипторов. Если то же самое, что у предыдущей
    // отрисовки, вся работа ниже уже сделана.
    vk_context::draw_inputs inputs;
    inputs.program = draw.program;
    inputs.state = c.state;
    inputs.count = u32(runtime->samplers.size());
    if (inputs.count > VK_MAX_TEXTURE_STAGES)
        inputs.count = VK_MAX_TEXTURE_STAGES;
    for (u32 i = 0; i < inputs.count; ++i)
    {
        const u16 stage = runtime->samplers[i].stage;
        inputs.textures[i] = stage < VK_MAX_TEXTURE_STAGES ? draw.textures[stage] : nullptr;
    }

    // Текстуры -- до открытия прохода: раскладку изображения внутри него менять
    // нельзя, а картам теней и целям она меняется как раз к моменту чтения.
    VkDescriptorImageInfo images[VK_MAX_TEXTURE_STAGES];
    u32 imageCount = 0;
    static const vk_sampler_desc defaultSampler;
    const bool sameInputs = c.setCached && inputs.program == c.lastInputs.program &&
        inputs.state == c.lastInputs.state && inputs.count == c.lastInputs.count &&
        0 == std::memcmp(inputs.textures, c.lastInputs.textures, sizeof(const CTexture*) * inputs.count);

    const u64 texturesStarted = g_vk_profile ? CPU::QPC() : 0;
    const auto fill_images = [&]()
    {
        imageCount = 0;
        for (const vk_program_runtime::sampler_slot& slot : runtime->samplers)
        {
            if (imageCount >= VK_MAX_TEXTURE_STAGES)
                break;
            const CTexture* texture = slot.stage < VK_MAX_TEXTURE_STAGES ? draw.textures[slot.stage] : nullptr;
            const GLuint surface = texture ? texture->surface_get() : 0;
            const vk_sampler_desc& sampler = (c.state && slot.stage < CTexture::mtMaxCombinedShaderTextures)
                ? c.state->samplers[slot.stage] : defaultSampler;

            VkDescriptorImageInfo& image = images[imageCount++];
            image = {};
            image.imageView =
                sampled_view(c, surface, draw, slot.dim, slot.shadow, runtime->name.c_str(), slot.stage);
            image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            vk_sampler_desc point;
            image.sampler = vk_sampler_get(sampler_for_texture(sampler, surface, point));
        }
    };
    if (!sameInputs)
        fill_images();

    if (g_vk_profile)
        b.textureTicks += CPU::QPC() - texturesStarted;

    if (g_vk_trace && !runtime->samplers.empty())
    {
        string512 line{};
        for (u32 i = 0; i < 6 && i < VK_MAX_TEXTURE_STAGES; ++i)
        {
            const CTexture* bound = draw.textures[i];
            string128 one;
            xr_sprintf(one, "%u:%s ", i, bound ? bound->cName.c_str() : "-");
            xr_strcat(line, one);
        }
        Msg("~ Vulkan: %s, текстуры прохода: %s", runtime->name.c_str(), line);
    }

    if (!pass_apply(c, draw.color, draw.depth))
    {
        ++c.skipped;
        if (g_vk_trace)
            Msg("~ Vulkan: пропуск %s -- нет прохода для целей %u/%u/%u, глубина %u", runtime->name.c_str(),
                draw.color[0], draw.color[1], draw.color[2], draw.depth);
        return;
    }

    // Трогает ли отрисовка глубину или трафарет. Проверка глубины, которая всегда проходит и ничего не пишет,
    // и трафарет без условия и без записи на картинку не влияют.
    if (!c.passDirect && !c.secondary)
    {
        const bool zWrites = c.state ? c.state->depthStencil.DepthWriteMask != FALSE : true;
        const bool needDepth = draw.zEnable && (draw.zFunc != D3DCMP_ALWAYS || zWrites);
        const bool needStencil = draw.stencilEnable && (draw.stencilFunc != D3DCMP_ALWAYS ||
            ((draw.stencilPass != D3DSTENCILOP_KEEP || draw.stencilFail != D3DSTENCILOP_KEEP ||
              draw.stencilZFail != D3DSTENCILOP_KEEP) && draw.stencilWriteMask));
        if (needDepth || needStencil)
        {
            if (c.passDepthElided && !depth_elide_restart(c, draw.color, draw.depth))
            {
                ++c.skipped;
                return;
            }
            c.passDepthUsed = true;
        }
    }

    const u64 pipelineStarted = g_vk_profile ? CPU::QPC() : 0;
    vk_pipeline_key key{};
    key.program = draw.program;
    key.declaration = draw.decl->dcl;
    // Чип не читает вершины SCALED: отрисовка берёт их копию во float, с другим шагом.
    const vk_vertex_fix* vertexFix = vertex_fix_of(draw.decl);
    key.vertexFix = vertexFix ? 1 : 0;
    key.stride = vertexFix ? vertexFix->stride[0] : draw.stride;
    key.stride2 = draw.vertexBuffer2 ? (vertexFix ? vertexFix->stride[1] : draw.stride2) : 0;
    key.topologyClass = topology_class_of(draw.primitive);
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        key.color[i] = c.passColorFormat[i];
    key.depth = c.passDepthFormat;
    for (u32 i = 0; i < COLOR_SLOTS; ++i)
        if (!draw.color[i] && c.passColor[i] && !c.passDirect)
            key.offSlots |= 1u << i;
    key.colorMask = draw.colorWriteMask & 0xF;
    key.shadingRate = c.passVrs ? 1 : 0;
    key.samples = c.passSamples;
    key.renderPass = c.passDirect ? u64(c.passScene ? b.direct.sceneLoad : b.direct.passLoad) : 0;

    u32 cullMode = draw.cullMode;
    if (c.passSmap && g_vk_smap_cull == 1 && cullMode != D3DCULL_NONE)
        cullMode = cullMode == D3DCULL_CW ? D3DCULL_CCW : D3DCULL_CW;
    else if (c.passSmap && g_vk_smap_cull == 2)
        cullMode = D3DCULL_NONE;
    if (c.passProjector && g_vk_proj_cull == 1 && cullMode != D3DCULL_NONE)
        cullMode = cullMode == D3DCULL_CW ? D3DCULL_CCW : D3DCULL_CW;
    else if (c.passProjector && g_vk_proj_cull == 2)
        cullMode = D3DCULL_NONE;
    const u32 depthWrite = (c.state ? c.state->depthStencil.DepthWriteMask != FALSE : true) ? 1u : 0u;
    if (HW.legacyRendering)
    {
        key.legacyState = legacy_state_pack(cullMode, c.passDirect, draw.primitive,
            c.passDepthFormat != VK_FORMAT_UNDEFINED, vk_format_has_stencil(c.passDepthFormat), draw.zEnable,
            depthWrite, draw.zFunc, draw.stencilEnable, draw.stencilFunc, draw.stencilFail, draw.stencilPass,
            draw.stencilZFail);
    }
    if (c.state)
    {
        const vk_blend_desc& blend = c.state->blend;
        key.blendEnable = blend.BlendEnable ? 1 : 0;
        key.alphaToCoverage = (blend.AlphaToCoverage && c.passSamples > 1) ? 1 : 0;
        key.srcBlend = blend.SrcBlend;
        key.destBlend = blend.DestBlend;
        key.blendOp = blend.BlendOp;
        key.srcBlendAlpha = blend.SrcBlendAlpha;
        key.destBlendAlpha = blend.DestBlendAlpha;
        key.blendOpAlpha = blend.BlendOpAlpha;
    }
    else
    {
        key.srcBlend = D3DBLEND_ONE;
        key.destBlend = D3DBLEND_ZERO;
        key.blendOp = D3DBLENDOP_ADD;
        key.srcBlendAlpha = D3DBLEND_ONE;
        key.destBlendAlpha = D3DBLEND_ZERO;
        key.blendOpAlpha = D3DBLENDOP_ADD;
    }

    // Смешивание, которое оставляет цвет цели как был (ZERO, ONE), -- это
    // запрет записи: тот же результат без чтения цели на каждый фрагмент.
    // Так рисуются маска солнца и часть теней.
    if (key.blendEnable && key.srcBlend == D3DBLEND_ZERO && key.destBlend == D3DBLEND_ONE &&
        key.blendOp == D3DBLENDOP_ADD && key.blendOpAlpha == D3DBLENDOP_ADD)
    {
        const bool alphaKept = key.srcBlendAlpha == D3DBLEND_ZERO && key.destBlendAlpha == D3DBLEND_ONE;
        const bool alphaReplaced = key.srcBlendAlpha == D3DBLEND_ONE && key.destBlendAlpha == D3DBLEND_ZERO;
        if (alphaKept || alphaReplaced)
        {
            key.colorMask &= alphaKept ? 0u : u32(D3DCOLORWRITEENABLE_ALPHA);
            key.blendEnable = 0;
            key.srcBlend = D3DBLEND_ONE;
            key.destBlend = D3DBLEND_ZERO;
            key.srcBlendAlpha = D3DBLEND_ONE;
            key.destBlendAlpha = D3DBLEND_ZERO;
        }
    }

    VkPipeline pipeline = VK_NULL_HANDLE;
    if (c.lastPipeline && vk_pipeline_equal{}(c.lastPipelineKey, key))
    {
        pipeline = c.lastPipeline;
    }
    else
    {
        std::scoped_lock guard(b.tables);
        const auto found = b.pipelines.find(key);
        if (found != b.pipelines.end())
            pipeline = found->second;
        else
        {
            pipeline = pipeline_build(key, *runtime, draw.decl);
            b.pipelines.emplace(key, pipeline);
            if (pipeline)
                warm_on_build(b, key, *runtime, draw.decl);
        }
        c.lastPipelineKey = key;
        c.lastPipeline = pipeline;
    }
    if (!pipeline)
    {
        ++c.skipped;
        if (g_vk_trace)
            Msg("~ Vulkan: пропуск %s -- конвейер не собрался", runtime->name.c_str());
        return;
    }

    if (g_vk_profile)
        b.pipelineTicks += CPU::QPC() - pipelineStarted;

    if (b.queryPending && b.queryActive < 0 && !c.secondary)
    {
        if (c.occOpen >= 0)
        {
            vkCmdEndQuery(cmd, b.occPool, HW.frameSlot * vk_backend_data::TS_MAX + u32(c.occOpen));
            c.occOpen = -1;
        }
        const auto it = b.queries.find(b.queryPending);
        if (it != b.queries.end() && it->second.slot != u32(-1))
        {
            vkCmdBeginQuery(cmd, b.queryPool, it->second.slot,
                b.queryPrecise ? VK_QUERY_CONTROL_PRECISE_BIT : 0);
            b.queryActive = s32(it->second.slot);
            it->second.empty = false;
        }
        b.queryPending = 0;
    }

    if (c.boundPipeline != pipeline)
    {
        pvr_diag("конвейер %s (%p)", runtime->name.c_str(), (void*)pipeline);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        c.boundPipeline = pipeline;
        c.boundLayout = runtime->layout;
    }

    const u64 stateStarted = g_vk_profile ? CPU::QPC() : 0;
    vk_context::dynamic_state& cache = c.state_cache;

    VkViewport viewport = c.viewport;
    if (viewport.width <= 0.f || viewport.height <= 0.f)
    {
        viewport = { 0.f, 0.f, float(c.passWidth), float(c.passHeight), 0.f, 1.f };
    }
    if (c.passDirect)
    {
        // Цели лежат как в GL (строка 0 -- низ картинки), экран -- наоборот:
        // переворот, который делал проход вывода, -- здесь.
        viewport.y = float(c.passHeight) - viewport.y;
        viewport.height = -viewport.height;
    }
    if (cache.fresh || 0 != std::memcmp(&cache.viewport, &viewport, sizeof(viewport)))
    {
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        cache.viewport = viewport;
    }

    VkRect2D scissor = c.scissorEnabled ? c.scissor : VkRect2D{ { 0, 0 }, { c.passWidth, c.passHeight } };
    if (c.passDirect && c.scissorEnabled)
        scissor.offset.y = std::max(0, s32(c.passHeight) - scissor.offset.y - s32(scissor.extent.height));
    if (g_vk_exp & 16)
        scissor = VkRect2D{ { 0, 0 }, { 1, 1 } };
    if (cache.fresh || 0 != std::memcmp(&cache.scissor, &scissor, sizeof(scissor)))
    {
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        cache.scissor = scissor;
    }

    if (!HW.legacyRendering && (cache.fresh || cache.cull != cullMode))
    {
        HW.cmdSetCullMode(cmd, cullMode == D3DCULL_NONE ? VK_CULL_MODE_NONE
            : cullMode == D3DCULL_CW ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_FRONT_BIT);
        cache.cull = cullMode;
    }

    // Лицевая сторона -- по часовой стрелке, хотя GL-рендер обходится против.
    //
    // Facing is decided by the sign of the triangle's area in framebuffer
    // coordinates, whose y axis points down in Vulkan and up in OpenGL. The
    // same geometry therefore comes out with the opposite orientation, and
    // taking GL's rule as it stands culled every triangle the menu draws.
    // В итоговом проходе прямо в экран картинка перевёрнута областью вывода,
    // а с ней и обход треугольников.
    const bool frontFaceCcw = c.passDirect;
    if (!HW.legacyRendering && (cache.fresh || !cache.frontFace || cache.frontFaceCcw != frontFaceCcw))
    {
        HW.cmdSetFrontFace(cmd, frontFaceCcw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE);
        cache.frontFace = true;
        cache.frontFaceCcw = frontFaceCcw;
    }
    if (!HW.legacyRendering && (cache.fresh || cache.topology != draw.primitive))
    {
        HW.cmdSetPrimitiveTopology(cmd, topology_of(draw.primitive));
        cache.topology = draw.primitive;
    }

    if (!HW.legacyRendering && (cache.fresh || cache.zEnable != draw.zEnable))
    {
        HW.cmdSetDepthTestEnable(cmd, draw.zEnable ? VK_TRUE : VK_FALSE);
        cache.zEnable = draw.zEnable;
    }
    if (!HW.legacyRendering && (cache.fresh || cache.depthWrite != depthWrite))
    {
        HW.cmdSetDepthWriteEnable(cmd, depthWrite ? VK_TRUE : VK_FALSE);
        cache.depthWrite = depthWrite;
    }
    if (!HW.legacyRendering && (cache.fresh || cache.zFunc != draw.zFunc))
    {
        HW.cmdSetDepthCompareOp(cmd, compare_of(draw.zFunc));
        cache.zFunc = draw.zFunc;
    }
    if (g_vk_trace)
    {
        // Трассировка кадра: состояние глубины каждой отрисовки.
        Msg("~ Vulkan: отрисовка %s: z тест %u функция %u запись %u, глубина вьюпорта %.5f..%.5f",
            runtime->name.c_str(), u32(draw.zEnable), u32(draw.zFunc), depthWrite, viewport.minDepth, viewport.maxDepth);
    }

    if (!HW.legacyRendering && (cache.fresh || cache.stencilEnable != draw.stencilEnable))
    {
        HW.cmdSetStencilTestEnable(cmd, draw.stencilEnable ? VK_TRUE : VK_FALSE);
        cache.stencilEnable = draw.stencilEnable;
    }
    if (!HW.legacyRendering && (cache.fresh || cache.stencilFunc != draw.stencilFunc ||
        cache.stencilFail != draw.stencilFail || cache.stencilPass != draw.stencilPass ||
        cache.stencilZFail != draw.stencilZFail))
    {
        HW.cmdSetStencilOp(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, stencil_of(draw.stencilFail),
            stencil_of(draw.stencilPass), stencil_of(draw.stencilZFail), compare_of(draw.stencilFunc));
        cache.stencilFunc = draw.stencilFunc;
        cache.stencilFail = draw.stencilFail;
        cache.stencilPass = draw.stencilPass;
        cache.stencilZFail = draw.stencilZFail;
    }
    if (cache.fresh || cache.stencilMask != draw.stencilMask)
    {
        vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, draw.stencilMask);
        cache.stencilMask = draw.stencilMask;
    }
    if (cache.fresh || cache.stencilWriteMask != draw.stencilWriteMask)
    {
        vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, draw.stencilWriteMask);
        cache.stencilWriteMask = draw.stencilWriteMask;
    }
    if (cache.fresh || cache.stencilRef != draw.stencilRef)
    {
        vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_AND_BACK, draw.stencilRef);
        cache.stencilRef = draw.stencilRef;
    }

    if (HW.hasShadingRate)
    {
        // Грубая закраска -- только шейдерам освещения и сведения кадра, и
        // только там, где её разрешила карта; остальным -- 1x1 всегда.
        u32 rate = (c.passVrs && runtime->vrs > 0) ? 1u : 0u;
        if (!rate && g_vk_lite_on && g_vk_lite_rate && runtime->liteRate > 0)
            rate = g_vk_lite_rate > 1 ? 3u : 2u;
        if (cache.fresh || cache.shadingRate != rate)
        {
            const VkExtent2D one{ rate == 3 ? 2u : rate == 2 ? 2u : 1u, rate == 3 ? 2u : 1u };
            const VkFragmentShadingRateCombinerOpKHR ops[2] = { VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
                rate ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR };
            HW.cmdSetFragmentShadingRate(cmd, &one, ops);
            cache.shadingRate = rate;
        }
    }

    cache.fresh = false;
    if (g_vk_profile)
    {
        c.stZ |= 1u << (u32(draw.zFunc) & 31);
        c.stBlend += key.blendEnable ? 1 : 0;
        c.stMask += key.colorMask != 0xF ? 1 : 0;
        c.stNoZW += depthWrite ? 0 : 1;
        c.stStencil += draw.stencilEnable ? 1 : 0;
    }

    if (g_vk_profile)
        b.stateTicks += CPU::QPC() - stateStarted;

    // Константы: копия блока программы уходит в кольцо кадра, когда изменилась
    // или когда кадр сменился -- кольцо у каждого кадра своё.
    u32 globalsOffset = 0;
    VkBuffer globalsBuffer = VK_NULL_HANDLE;
    vk_program_runtime::context_globals& globals = runtime->contexts[c.id];
    const bool hasGlobals = !globals.values.empty() && runtime->globalsBinding >= 0;
    if (hasGlobals)
    {
        if (globals.dirty || globals.uploadedFrame != b.frame || !globals.uploadedBuffer)
        {
            void* data = nullptr;
            if (!arena_suballocate(c, u32(globals.values.size()), globalsBuffer, globalsOffset, data))
            {
                ++c.skipped;
                return;
            }
            std::memcpy(data, globals.values.data(), globals.values.size());
            globals.dirty = false;
            globals.uploadedFrame = b.frame;
            globals.uploadedBuffer = globalsBuffer;
            globals.uploadedOffset = globalsOffset;
        }
        globalsBuffer = globals.uploadedBuffer;
        globalsOffset = globals.uploadedOffset;
    }

    // Набор дескрипторов. У предыдущей отрисовки он тот же, если совпали входы
    // и буфер констант; иначе ищется в кэше по программе, буферу констант,
    // представлениям и сэмплерам -- материалы повторяются из кадра в кадр.
    //
    // The place of the constants inside the buffer is not part of the set: it
    // is a dynamic offset handed over at bind time. Requiring it to match sent
    // every instance of a repeated material -- the same trees, the same reeds
    // -- down the rebuild path, and that path used to find the textures of the
    // skipped lookup empty: the set came out with its sampler never written,
    // the alpha test read nothing, and all instances but the first one or two
    // of every tree vanished from the frame.
    const u64 descriptorsStarted = g_vk_profile ? CPU::QPC() : 0;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (sameInputs && globalsBuffer == c.lastInputs.globalsBuffer)
    {
        set = c.setCached;
        ++c.setReused;
    }
    else
    {
        // Входы те же, а буфер констант новый: текстуры выше не собирались.
        if (sameInputs)
        {
            fill_images();
            if (!pass_apply(c, draw.color, draw.depth))
            {
                ++c.skipped;
                return;
            }
        }
        u8 setKey[VK_SET_KEY_MAX];
        u32 keySize = 0;
        {
            u8* at = setKey;
            std::memcpy(at, &draw.program, sizeof(GLuint));
            at += sizeof(GLuint);
            std::memcpy(at, &globalsBuffer, sizeof(VkBuffer));
            at += sizeof(VkBuffer);
            for (u32 i = 0; i < imageCount; ++i)
            {
                std::memcpy(at, &images[i].imageView, sizeof(VkImageView));
                at += sizeof(VkImageView);
                std::memcpy(at, &images[i].sampler, sizeof(VkSampler));
                at += sizeof(VkSampler);
            }
            keySize = u32(at - setKey);
        }

        u64 hash = 1469598103934665603ull;
        for (u32 i = 0; i < keySize; ++i)
        {
            hash ^= setKey[i];
            hash *= 1099511628211ull;
        }

        const auto found = c.setCache.find(hash);
        const bool hit = found != c.setCache.end() && found->second.size == keySize &&
            0 == std::memcmp(found->second.key, setKey, keySize);
        if (hit)
        {
            set = found->second.set;
        }
        else
        {
            set = descriptor_allocate_kept(c, runtime->setLayout);
            if (!set)
            {
                ++c.skipped;
                return;
            }

            VkWriteDescriptorSet writes[VK_MAX_TEXTURE_STAGES + 1];
            u32 writeCount = 0;
            VkDescriptorBufferInfo globals2{};
            if (hasGlobals)
            {
                globals2.buffer = globalsBuffer;
                globals2.offset = 0;
                globals2.range = runtime->globalsSize;
                VkWriteDescriptorSet& write = writes[writeCount++];
                write = VkWriteDescriptorSet{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                write.dstSet = set;
                write.dstBinding = u32(runtime->globalsBinding);
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
                write.pBufferInfo = &globals2;
            }
            for (u32 i = 0; i < imageCount; ++i)
            {
                if (!images[i].imageView || !images[i].sampler)
                    continue;
                VkWriteDescriptorSet& write = writes[writeCount++];
                write = VkWriteDescriptorSet{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
                write.dstSet = set;
                write.dstBinding = u32(runtime->samplers[i].binding);
                write.descriptorCount = 1;
                write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                write.pImageInfo = &images[i];
            }
            vkUpdateDescriptorSets(HW.device, writeCount, writes, 0, nullptr);

            // Столкновение свёрток -- набор просто не кладётся в кэш.
            if (found == c.setCache.end())
            {
                vk_context::set_entry entry;
                entry.size = keySize;
                std::memcpy(entry.key, setKey, keySize);
                entry.set = set;
                c.setCache.emplace(hash, entry);
            }
        }

        inputs.globalsBuffer = globalsBuffer;
        inputs.globalsOffset = globalsOffset;
        c.lastInputs = inputs;
        c.setCached = set;
    }

    // Тот же набор с тем же смещением уже привязан -- привязывать нечего.
    if (c.boundSet != set || c.boundOffset != globalsOffset)
    {
        pvr_diag("набор дескрипторов %p, смещение %u, глобалов %d", (void*)set, u32(globalsOffset), hasGlobals ? 1 : 0);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, runtime->layout, 0, 1, &set,
            hasGlobals ? 1 : 0, hasGlobals ? &globalsOffset : nullptr);
        c.boundSet = set;
        c.boundOffset = globalsOffset;
    }
    if (g_vk_profile)
        b.descriptorTicks += CPU::QPC() - descriptorsStarted;

    VkBuffer vertices = VK_NULL_HANDLE;
    if (!buffer_by_name(c.memoVertex, draw.vertexBuffer, vertices))
    {
        ++c.skipped;
        return;
    }
    if (vertexFix)
    {
        vertices = converted_vertices(draw.vertexBuffer, draw.stride, *vertexFix, 0);
        if (!vertices)
        {
            ++c.skipped;
            return;
        }
    }

    // Вторая привязка -- буфер нулей для входов шейдера, которых нет в формате
    // вершин; конвейеры без таких входов её просто не читают.
    //
    // Compared by the VkBuffer itself. The dynamic streams keep their name when
    // a discard hands them a fresh VkBuffer, and comparing names kept the old
    // buffer bound: the LOD impostors of distant trees are drawn from such a
    // stream, so after the first discard they read last frame's vertices and
    // the far vegetation vanished.
    VkBuffer vertices2 = VK_NULL_HANDLE;
    if (draw.vertexBuffer2)
    {
        if (!buffer_by_name(c.memoVertex2, draw.vertexBuffer2, vertices2))
        {
            ++c.skipped;
            return;
        }
        if (vertexFix)
        {
            vertices2 = converted_vertices(draw.vertexBuffer2, draw.stride2, *vertexFix, 1);
            if (!vertices2)
            {
                ++c.skipped;
                return;
            }
        }
    }
    if (c.boundVertexBuffer != vertices || c.boundVertexBuffer2 != vertices2)
    {
        // Привязки подряд от нулевой: 0 -- первый поток, 1 -- второй (или нули, чтобы список не рвался), 2 -- нули.
        const VkBuffer vertexBuffers[3] = { vertices, vertices2 ? vertices2 : b.zeroVertex, b.zeroVertex };
        const VkDeviceSize vertexOffsets[3] = { 0, 0, 0 };
        pvr_diag("вершинные буферы %p %p %p, привязок %d", (void*)vertexBuffers[0], (void*)vertexBuffers[1], (void*)vertexBuffers[2], b.zeroVertex ? 3 : (vertices2 ? 2 : 1));
        vkCmdBindVertexBuffers(cmd, 0, b.zeroVertex ? 3 : (vertices2 ? 2 : 1), vertexBuffers, vertexOffsets);
        c.boundVertexBuffer = vertices;
        c.boundVertexBuffer2 = vertices2;
    }

    if (draw.indexed)
    {
        VkBuffer indices = VK_NULL_HANDLE;
        if (!buffer_by_name(c.memoIndex, draw.indexBuffer, indices))
        {
            ++c.skipped;
            return;
        }
        if (c.boundIndexBuffer != indices)
        {
            pvr_diag("индексный буфер %p", (void*)indices);
            vkCmdBindIndexBuffer(cmd, indices, 0, VK_INDEX_TYPE_UINT16);
            c.boundIndexBuffer = indices;
        }
        pvr_diag("отрисовка индексов: %u с %u, база %d", u32(draw.count), u32(draw.first), s32(draw.baseVertex));
        if (!(g_vk_exp & 8) && !exp_skip_draw(runtime))
            vkCmdDrawIndexed(cmd, draw.count, 1, draw.first, draw.baseVertex, 0);
    }
    else if (!(g_vk_exp & 8) && !exp_skip_draw(runtime))
    {
        pvr_diag("отрисовка вершин: %u с %u", u32(draw.count), u32(draw.first));
        vkCmdDraw(cmd, draw.count, 1, draw.first, 0);
    }

    ++c.draws;
    if (g_vk_profile)
    {
        ++c.tsPassDraws;
        pcstr name = runtime->name.c_str() ? runtime->name.c_str() : "?";
        vk_prof_prog_add(name, draw.count);
        if (!strstr(c.tsPassProgs, name) && xr_strlen(c.tsPassProgs) + xr_strlen(name) < 400)
        {
            if (c.tsPassProgs[0])
                xr_strcat(c.tsPassProgs, " ");
            xr_strcat(c.tsPassProgs, name);
        }
    }
    if (g_vk_exp & 32)
        pass_end(c, "эксп");
}

namespace
{
void pending_flush(vk_context& c, pcstr why, bool detach)
{
    if (!c.clearPending)
        return;
    c.clearPending = false;
    // detach: следом пойдут другие цели, проход этой очистки останется пустым. Если она чистит только цвет,
    // глубина в проход не берётся (её пришлось бы загрузить и выгрузить ни за чем), и проход сразу закрывается.
    const bool colorOnly = detach && g_vk_clear_nodepth && c.clearHasColor && !c.clearHasDepth &&
        !c.clearHasStencil && c.clearColorTarget[0] && c.clearDepthTarget;
    if (g_vk_trace)
    {
        vk_texture t;
        Msg("~ Vulkan: очистка отдельным проходом (%s): %s", why,
            vk_texture_info(c.clearColorTarget[0] ? c.clearColorTarget[0] : c.clearDepthTarget, t) && t.name.c_str()
                ? t.name.c_str() : "?");
    }
    const Fcolor color = c.clearColorValue;
    const float depth = c.clearDepthValue;
    const u8 stencil = c.clearStencilValue;
    GLuint targets[COLOR_SLOTS];
    std::memcpy(targets, c.clearColorTarget, sizeof(targets));
    const vk_pass_clear onLoad{ c.clearHasColor ? &color : nullptr, c.clearHasDepth ? &depth : nullptr,
        c.clearHasStencil ? &stencil : nullptr };
    if (colorOnly)
    {
        if (pass_apply(c, targets, 0, onLoad))
            pass_end(c, "очистка цвета без глубины");
        return;
    }
    pass_apply(c, targets, c.clearDepthTarget, onLoad);
}
} // namespace

void vk_backend_clear(u32 context, const GLuint color[3], GLuint depth, const Fcolor* clearColor,
    const float* clearDepth, const u8* clearStencil, size_t rectCount, const Irect* rects)
{
    vk_backend_data& b = B();
    if (!b.initialized)
        return;

    vk_context& c = C(context);
    if (c.id == CHW::IMM_CTX_ID)
        imm_sync();

    // Очистка целиком и проход ещё не открыт (или цели сменились) -- тогда её
    // делает сам проход загрузкой, и плитки не читаются из памяти вовсе.
    const bool whole = !rects || !rectCount;
    const bool sameTargets = c.passOpen && !c.passSecondary && c.passDepth == depth &&
        0 == std::memcmp(c.passColor, color, sizeof(c.passColor));
    // Открытый проход делит с очисткой изображение: его следующие отрисовки
    // должны её увидеть. Проход закрывается, и тогда они придут через
    // pass_apply, где пересечение с отложенной очисткой исполнит её первой.
    const bool openShares = c.passOpen && !sameTargets &&
        [&]
        {
            const auto hit = [&](GLuint id)
            {
                return id && (id == c.passDepth || id == c.passColor[0] || id == c.passColor[1] || id == c.passColor[2]);
            };
            return hit(depth) || hit(color[0]) || hit(color[1]) || hit(color[2]);
        }();
    if (whole && !sameTargets && openShares)
        pass_end(c, "очистка");
    if (whole && !sameTargets)
    {
        const bool samePending = c.clearPending && c.clearDepthTarget == depth &&
            0 == std::memcmp(c.clearColorTarget, color, sizeof(c.clearColorTarget));
        // Прежняя отложенная очистка, которую новая перекрывает целиком (та
        // же глубина чистится снова, те же цвета -- тоже), ничего не оставит
        // после себя: между ними целей никто не касался.
        if (c.clearPending && !samePending)
        {
            const auto inNew = [&](GLuint id)
            { return !id || id == color[0] || id == color[1] || id == color[2]; };
            const bool colorCovered = !c.clearHasColor || (clearColor && inNew(c.clearColorTarget[0]) &&
                inNew(c.clearColorTarget[1]) && inNew(c.clearColorTarget[2]));
            const bool depthCovered = !c.clearHasDepth || (clearDepth && depth == c.clearDepthTarget);
            const bool stencilCovered = !c.clearHasStencil || (clearStencil && depth == c.clearDepthTarget);
            if (colorCovered && depthCovered && stencilCovered)
                c.clearPending = false;
        }
        if (!samePending)
        {
            pending_flush(c, "новая очистка", true);
            c.clearPending = true;
            std::memcpy(c.clearColorTarget, color, sizeof(c.clearColorTarget));
            c.clearDepthTarget = depth;
            c.clearHasColor = c.clearHasDepth = c.clearHasStencil = false;
        }
        if (clearColor)
        {
            c.clearHasColor = true;
            c.clearColorValue = *clearColor;
        }
        if (clearDepth)
        {
            c.clearHasDepth = true;
            c.clearDepthValue = *clearDepth;
        }
        if (clearStencil)
        {
            c.clearHasStencil = true;
            c.clearStencilValue = *clearStencil;
        }
        ++c.clearsOnLoad;
        return;
    }

    if (!pass_apply(c, color, depth))
        return;
    if (clearDepth || clearStencil)
    {
        if (c.passDepthElided && !depth_elide_restart(c, color, depth))
            return;
        c.passDepthUsed = true;
    }

    VkClearAttachment attachments[COLOR_SLOTS + 1];
    u32 attachmentCount = 0;
    if (clearColor)
    {
        for (u32 i = 0; i < COLOR_SLOTS; ++i)
        {
            if (c.passColorFormat[i] == VK_FORMAT_UNDEFINED)
                continue;
            VkClearAttachment& attachment = attachments[attachmentCount++];
            attachment = {};
            attachment.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            attachment.colorAttachment = i;
            attachment.clearValue.color = { { clearColor->r, clearColor->g, clearColor->b, clearColor->a } };
        }
    }
    if ((clearDepth || clearStencil) && c.passDepthFormat != VK_FORMAT_UNDEFINED)
    {
        VkClearAttachment& attachment = attachments[attachmentCount++];
        attachment = {};
        if (clearDepth)
            attachment.aspectMask |= VK_IMAGE_ASPECT_DEPTH_BIT;
        if (clearStencil && vk_format_has_stencil(c.passDepthFormat))
            attachment.aspectMask |= VK_IMAGE_ASPECT_STENCIL_BIT;
        attachment.clearValue.depthStencil.depth = clearDepth ? *clearDepth : 1.f;
        attachment.clearValue.depthStencil.stencil = clearStencil ? *clearStencil : 0;
    }
    if (!attachmentCount)
        return;

    VkClearRect area[8];
    u32 areaCount = 0;
    if (rects && rectCount)
    {
        for (size_t i = 0; i < rectCount && areaCount < std::size(area); ++i)
        {
            // Прямоугольники приходят в координатах D3D (отсчёт сверху) --
            // переводим в строки цели, отсчёт снизу. Высота -- самой цели:
            // атлас проектора R1 меньше экрана.
            const s32 bottom = s32(c.passHeight) - rects[i].bottom;
            area[areaCount++] = { { { rects[i].left, bottom },
                { u32(rects[i].width()), u32(rects[i].height()) } }, 0, 1 };
        }
    }
    else
        area[areaCount++] = { { { 0, 0 }, { c.passWidth, c.passHeight } }, 0, 1 };

    vkCmdClearAttachments(c.cmd, attachmentCount, attachments, areaCount, area);
}

void vk_backend_blit(GLuint source, GLuint destination, u32 sourceWidth, u32 sourceHeight, u32 destinationWidth,
    u32 destinationHeight)
{
    vk_backend_data& b = B();
    if (!b.initialized)
        return;

    vk_context& c = imm();
    imm_sync();
    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return;

    vk_texture from;
    vk_texture to;
    if (!vk_texture_info(source, from) || !vk_texture_info(destination, to) || !from.image || !to.image)
        return;
    if (!vk_format_supports(from.format, VK_FORMAT_FEATURE_BLIT_SRC_BIT) ||
        !vk_format_supports(to.format, VK_FORMAT_FEATURE_BLIT_DST_BIT))
    {
        Msg("! Vulkan: cannot blit %s to %s", from.name.c_str(), to.name.c_str());
        return;
    }

    pending_flush(c, "копирование");
    pass_end(c, "копирование");
    vk_texture_barrier(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vk_texture_barrier(cmd, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkImageBlit blit{};
    blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.srcOffsets[1] = { s32(sourceWidth), s32(sourceHeight), 1 };
    blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.dstOffsets[1] = { s32(destinationWidth), s32(destinationHeight), 1 };
    const VkFilter filter = (sourceWidth == destinationWidth && sourceHeight == destinationHeight)
        ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    vkCmdBlitImage(cmd, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, filter);
}

void vk_backend_copy_depth(GLuint source, GLuint destination, u32 destinationX, u32 destinationY)
{
    vk_backend_data& b = B();
    if (!b.initialized)
        return;

    vk_context& c = imm();
    imm_sync();
    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return;

    vk_texture from;
    vk_texture to;
    if (!vk_texture_info(source, from) || !vk_texture_info(destination, to) || !from.image || !to.image ||
        from.format != to.format)
        return;

    pending_flush(c, "копия глубины");
    pass_end(c, "копия глубины");
    vk_texture_barrier(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vk_texture_barrier(cmd, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkImageCopy region{};
    region.srcSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
    region.dstSubresource = { VK_IMAGE_ASPECT_DEPTH_BIT, 0, 0, 1 };
    region.dstOffset = { s32(destinationX), s32(destinationY), 0 };
    region.extent = { from.width, from.height, 1 };
    vkCmdCopyImage(cmd, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    // Копия идёт в атлас каскадов, а его только читают шейдеры. Перевести
    // раскладку сразу, вне прохода: иначе первое чтение (combine_1) закрывало
    // проход неба, и generic0/1 с глубиной выгружались из плиток и грузились
    // обратно. Атлас не вложение прохода, и перевод «по закрытии прохода» его
    // не касался.
    vk_texture_barrier(cmd, destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

// MSAA: сэмплы цели -- в обычную цель того же размера и формата.
void vk_backend_resolve(GLuint source, GLuint destination)
{
    vk_backend_data& b = B();
    if (!b.initialized || !source || !destination || source == destination)
        return;

    vk_context& c = imm();
    imm_sync();
    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return;

    vk_texture from;
    vk_texture to;
    if (!vk_texture_info(source, from) || !vk_texture_info(destination, to) || !from.image || !to.image ||
        from.samples < 2 || to.samples != 1 || from.format != to.format)
        return;

    pending_flush(c, "resolve");
    pass_end(c, "resolve");
    vk_texture_barrier(cmd, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    vk_texture_barrier(cmd, destination, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

    VkImageResolve region{};
    region.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.extent = { std::min(from.width, to.width), std::min(from.height, to.height), 1 };
    vkCmdResolveImage(cmd, from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    // Обе дальше читают шейдеры (bloom, combine_2) -- раскладку сразу.
    vk_texture_barrier(cmd, destination, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}

// Прочитать цель в память процессора -- под снимки экрана.
//
// Своим командным буфером и с ожиданием: снимок делают раз в жизни кадра, а
// вплетать чтение в кадр значило бы держать ради него лишнюю синхронизацию.
bool vk_backend_read_target(GLuint target, u32& width, u32& height, xr_vector<u8>& rgba, u32 bytesPerPixel)
{
    vk_backend_data& b = B();
    if (!b.initialized || !HW.device || !target)
        return false;

    vk_texture texture;
    if (!vk_texture_info(target, texture) || !texture.image)
        return false;

    width = texture.width;
    height = texture.height;
    const VkDeviceSize size = VkDeviceSize(width) * height * bytesPerPixel;

    VkBufferCreateInfo bufferInfo{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    bufferInfo.size = size;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VkBuffer staging = VK_NULL_HANDLE;
    if (!vk_ok(vkCreateBuffer(HW.device, &bufferInfo, nullptr, &staging), "vkCreateBuffer (снимок)"))
        return false;

    VkMemoryRequirements requirements{};
    vkGetBufferMemoryRequirements(HW.device, staging, &requirements);
    vk_allocation memory;
    if (!vk_memory_allocate(requirements, vk_memory_usage::host, memory) ||
        !vk_ok(vkBindBufferMemory(HW.device, staging, memory.memory, memory.offset), "привязка снимка"))
    {
        vkDestroyBuffer(HW.device, staging, nullptr);
        return false;
    }

    VkCommandBufferAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
    allocInfo.commandPool = HW.commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    vkAllocateCommandBuffers(HW.device, &allocInfo, &cmd);

    VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &beginInfo);

    const VkImageLayout was = texture.layout;
    image_layout(cmd, texture.image, was, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT,
        VK_ACCESS_TRANSFER_READ_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkBufferImageCopy region{};
    region.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    region.imageExtent = { width, height, 1 };
    vkCmdCopyImageToBuffer(cmd, texture.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, staging, 1, &region);

    image_layout(cmd, texture.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, was, VK_ACCESS_TRANSFER_READ_BIT,
        VK_ACCESS_MEMORY_READ_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    vkEndCommandBuffer(cmd);

    VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(HW.device, &fenceInfo, nullptr, &fence);

    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    vk_present_drain();
    VkResult snapResult;
    {
        std::scoped_lock queue(HW.queueLock);
        snapResult = vkQueueSubmit(HW.queue, 1, &submit, fence);
    }
    bool ok = vk_ok(snapResult, "vkQueueSubmit (снимок)");
    if (ok)
    {
        vk_wait_fence(fence, "снимок кадра");
        ok = true;
    }

    if (ok && memory.mapped)
    {
        rgba.resize(size_t(size));
        std::memcpy(rgba.data(), memory.mapped, size_t(size));
    }
    else
        ok = false;

    vkDestroyFence(HW.device, fence, nullptr);
    vkFreeCommandBuffers(HW.device, HW.commandPool, 1, &cmd);
    vkDestroyBuffer(HW.device, staging, nullptr);
    vk_memory_free(memory);

    // Формат целей -- RGBA8 или BGRA8; снимку нужен порядок RGB.
    if (ok && texture.format == VK_FORMAT_B8G8R8A8_UNORM)
    {
        for (size_t i = 0; i + 3 < rgba.size(); i += 4)
            std::swap(rgba[i], rgba[i + 2]);
    }
    return ok;
}

// Отладка (vk_probe): значения цели по имени -- минимум, максимум, среднее
// по каналам. «list <подстрока>» перечисляет цели с такими именами.
void vk_backend_probe(pcstr args)
{
    string256 what{}, name{};
    sscanf(args, "%255s %255s", what, name);
    const bool list = 0 == xr_strcmp(what, "list");
    GLuint found = 0;
    vk_texture texture;
    for (GLuint id = 1; id < 200000 && !found; ++id)
    {
        vk_texture t;
        if (!vk_texture_info(id, t) || !t.image || !t.name.c_str())
            continue;
        if (list)
        {
            if (strstr(t.name.c_str(), name))
                Msg("~ vk_probe: %u '%s' %ux%u формат %d", id, t.name.c_str(), t.width, t.height, int(t.format));
        }
        else if (0 == xr_strcmp(t.name.c_str(), what))
        {
            found = id;
            texture = t;
        }
    }
    if (list)
        return;
    if (!found)
    {
        Msg("! vk_probe: нет цели '%s'", what);
        return;
    }
    u32 channels = 0, bytes = 0;
    switch (texture.format)
    {
    case VK_FORMAT_R8G8B8A8_UNORM:
    case VK_FORMAT_B8G8R8A8_UNORM: channels = 4; bytes = 1; break;
    case VK_FORMAT_R32_SFLOAT: channels = 1; bytes = 4; break;
    case VK_FORMAT_R16_SFLOAT: channels = 1; bytes = 2; break;
    case VK_FORMAT_R16G16_SFLOAT: channels = 2; bytes = 2; break;
    case VK_FORMAT_R16G16B16A16_SFLOAT: channels = 4; bytes = 2; break;
    case VK_FORMAT_R32G32B32A32_SFLOAT: channels = 4; bytes = 4; break;
    default: Msg("! vk_probe: '%s' формат %d не разбираю", what, int(texture.format)); return;
    }
    u32 width = 0, height = 0;
    xr_vector<u8> data;
    if (!vk_backend_read_target(found, width, height, data, channels * bytes))
    {
        Msg("! vk_probe: не прочиталась '%s'", what);
        return;
    }
    const auto half_to_float = [](u16 h)
    {
        const u32 sign = u32(h >> 15) << 31, exp = (h >> 10) & 31, man = h & 1023;
        u32 bits;
        if (exp == 0)
            bits = sign | (man ? 0u : 0u); // денормалы -- в ноль, для статистики неважно
        else if (exp == 31)
            bits = sign | 0x7f800000u | (man << 13);
        else
            bits = sign | ((exp + 112) << 23) | (man << 13);
        float f;
        std::memcpy(&f, &bits, 4);
        return f;
    };
    double sum[4]{};
    float mn[4] = { FLT_MAX, FLT_MAX, FLT_MAX, FLT_MAX }, mx[4] = { -FLT_MAX, -FLT_MAX, -FLT_MAX, -FLT_MAX };
    u32 bad = 0;
    const size_t pixels = size_t(width) * height;
    for (size_t i = 0; i < pixels; ++i)
    {
        for (u32 c = 0; c < channels; ++c)
        {
            const u8* at = data.data() + (i * channels + c) * bytes;
            float v;
            if (bytes == 1)
                v = at[0] / 255.f;
            else if (bytes == 2)
            {
                u16 h;
                std::memcpy(&h, at, 2);
                v = half_to_float(h);
            }
            else
                std::memcpy(&v, at, 4);
            if (!std::isfinite(v))
            {
                ++bad;
                continue;
            }
            sum[c] += v;
            mn[c] = std::min(mn[c], v);
            mx[c] = std::max(mx[c], v);
        }
    }
    string512 line{};
    for (u32 c = 0; c < channels; ++c)
    {
        string128 part;
        xr_sprintf(part, " [%u] %.4f..%.4f среднее %.5f", c, mn[c], mx[c], pixels ? sum[c] / double(pixels) : 0.0);
        xr_strcat(line, part);
    }
    Msg("~ vk_probe: '%s' %ux%u%s, не числа %u", what, width, height, line, bad);
}

// --- Показ кадра в отдельном потоке (vk_present_thread) ------------------------------------------------------------
// vkQueueSubmit + vkQueuePresentKHR занимали ~4 % потока кадра (замер Poco X4 GT: QueuePresentKHR -> queueBuffer у драйвера
// и системы). Поток кадра отдаёт готовый список буферов команд и идёт дальше. Очередь одна, поэтому все обращения к ней
// идут под HW.queueLock, а всё, что ждёт устройство целиком, сперва дожидается этого потока (vk_device_wait_idle).
int g_vk_present_thread = 0;

namespace
{
struct present_job
{
    xr_vector<VkCommandBuffer> commands;
    VkSemaphore wait{};
    VkPipelineStageFlags waitStage{};
    VkSemaphore signal{};
    VkFence fence{};
    VkSwapchainKHR swapchain{};
    u32 imageIndex{};
};

class vk_presenter
{
public:
    // Отдать кадр потоку; если он ещё занят прошлым -- ждёт: в работе не больше одного кадра.
    void submit(present_job&& next)
    {
        std::unique_lock<std::mutex> guard(m);
        start_locked();
        idle.wait(guard, [&] { return !has_job && !busy; });
        job = std::move(next);
        has_job = true;
        work.notify_one();
    }

    void drain()
    {
        std::unique_lock<std::mutex> guard(m);
        if (!started)
            return;
        idle.wait(guard, [&] { return !has_job && !busy; });
    }

    void shutdown()
    {
        std::unique_lock<std::mutex> guard(m);
        if (!started)
            return;
        idle.wait(guard, [&] { return !has_job && !busy; });
        stop = true;
        work.notify_one();
        guard.unlock();
        if (worker.joinable())
            worker.join();
        guard.lock();
        started = false;
        stop = false;
    }

    // Итог последнего показа: ошибку потока увидит поток кадра на следующем кадре.
    VkResult take_result() { return VkResult(result.exchange(int(VK_SUCCESS))); }

private:
    void start_locked()
    {
        if (started)
            return;
        started = true;
        worker = std::thread([this] { run(); });
    }

    void run()
    {
        std::unique_lock<std::mutex> guard(m);
        for (;;)
        {
            work.wait(guard, [&] { return has_job || stop; });
            if (!has_job)
            {
                if (stop)
                    return;
                continue;
            }
            present_job current = std::move(job);
            has_job = false;
            busy = true;
            guard.unlock();
            execute(current);
            guard.lock();
            busy = false;
            idle.notify_all();
        }
    }

    void execute(present_job& current)
    {
        VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &current.wait;
        submit.pWaitDstStageMask = &current.waitStage;
        submit.commandBufferCount = u32(current.commands.size());
        submit.pCommandBuffers = current.commands.data();
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &current.signal;

        VkResult submitted;
        VkResult presented = VK_SUCCESS;
        {
            std::scoped_lock queue(HW.queueLock);
            submitted = vkQueueSubmit(HW.queue, 1, &submit, current.fence);
            if (submitted == VK_SUCCESS)
            {
                VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
                present.waitSemaphoreCount = 1;
                present.pWaitSemaphores = &current.signal;
                present.swapchainCount = 1;
                present.pSwapchains = &current.swapchain;
                present.pImageIndices = &current.imageIndex;
                presented = vkQueuePresentKHR(HW.queue, &present);
                vk_diag_present(presented);
            }
        }
        if (submitted != VK_SUCCESS)
            vk_fatal("vkQueueSubmit (поток показа)", int(submitted));
        result.store(int(presented));
    }

    std::mutex m;
    std::condition_variable work;
    std::condition_variable idle;
    std::thread worker;
    present_job job;
    bool started{};
    bool stop{};
    bool has_job{};
    bool busy{};
    std::atomic<int> result{ int(VK_SUCCESS) };
};

vk_presenter& presenter_instance()
{
    static vk_presenter* instance = new vk_presenter; // не удаляется: поток может ещё спать на выходе из процесса
    return *instance;
}
} // namespace

void vk_present_drain() { presenter_instance().drain(); }

void vk_device_wait_idle()
{
    if (!HW.device)
        return;
    vk_present_drain();
    std::scoped_lock queue(HW.queueLock);
    vkDeviceWaitIdle(HW.device);
}

static void vk_pipeline_cache_save(bool force);

void vk_backend_present(GLuint presentTarget)
{
    // Маркер «сборка конвейеров идёт» снимаем и по числу показанных кадров: в меню R1 строится меньше 64 конвейеров, и маркер
    // оставался навсегда -- дисковый кэш конвейеров отключался на каждом следующем запуске.
    {
        static u32 shown_frames = 0;
        if (++shown_frames == 200)
            vk_pipeline_mark_end();
    }
    vk_backend_data& b = B();
    vk_context& c = imm();
    if (++b.pipelineCacheSaveFrame % 1800 == 0)
        vk_pipeline_cache_save(false);
    u64 part = CPU::QPC();
    const auto mark = [&](u32 i)
    {
        const u64 now = CPU::QPC();
        b.presentPartTicks[i] += now - part;
        part = now;
    };
    imm_sync();
    const VkCommandBuffer cmd = context_begin(c);
    if (!cmd)
        return;
    mark(0);

    CHW::FrameContext& frame = HW.frames[HW.frameSlot];

    // Показывать некуда -- приложение в фоне. Кадр всё равно закрывается и
    // отправляется: иначе его команды копились бы в буфере, который никто не
    // отправит, а ограждение кадра осталось бы неподнятым.
    if (!HW.SwapchainUsable())
    {
        pending_flush(c, "вывод");
        pass_end(c, "вывод");
        std::scoped_lock guard(b.orderLock);
        context_finish_locked(c);
        VkSubmitInfo quiet{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
        quiet.commandBufferCount = u32(b.order.size());
        quiet.pCommandBuffers = b.order.data();
        // Картинка экрана уже получена итоговым проходом -- её семафор надо
        // дождаться, иначе он останется взведённым к следующему получению.
        const VkPipelineStageFlags quietWait = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        if (b.direct.active)
        {
            quiet.waitSemaphoreCount = 1;
            quiet.pWaitSemaphores = &frame.imageAcquired;
            quiet.pWaitDstStageMask = &quietWait;
        }
        b.direct.armed = b.direct.active = b.direct.started = false;
        b.direct.sceneArmed = b.direct.sceneActive = false;
        vk_present_drain();
        VkResult quietResult;
        {
            std::scoped_lock queue(HW.queueLock);
            quietResult = vkQueueSubmit(HW.queue, 1, &quiet, frame.fence);
        }
        if (!vk_ok(quietResult, "vkQueueSubmit (без вывода)"))
            vk_fatal("vkQueueSubmit (без вывода)", -1); // ограждение кадра так и осталось бы неподнятым

        HW.frameSlot = (HW.frameSlot + 1) % CHW::FRAMES_IN_FLIGHT;
        ++b.frame;
        collect(false);
        vk_resources_frame_end();
        return;
    }

    // Итоговый проход уже нарисован прямо в картинку экрана -- она получена.
    const bool direct = b.direct.active;
    b.direct.armed = b.direct.active = b.direct.started = false;
    b.direct.sceneArmed = b.direct.sceneActive = false;
    b.direct.target = presentTarget;

    u32 imageIndex = direct ? b.direct.imageIndex : 0;
    VkResult result = VK_SUCCESS;
    if (!direct)
    {
        const u64 acquireStarted = CPU::QPC();
        result = vkAcquireNextImageKHR(HW.device, HW.swapchain, UINT64_MAX, frame.imageAcquired, VK_NULL_HANDLE,
            &imageIndex);
        frame_wait(b.acquireTicks, acquireStarted);
        g_spike_acquire_ticks = CPU::QPC() - acquireStarted;
        vk_diag_acquire(result);
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR)
    {
        HW.SwapchainLost();
        return;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
    {
        vk_ok(result, "vkAcquireNextImageKHR");
        return;
    }

    pending_flush(c, "вывод");
    pass_end(c, "вывод");
    ts_write(c, c.tsOpen);
    xr_strcpy(c.tsOpen, "вывод");

    const VkImage screen = HW.swapchainImages[imageIndex];
    if (HW.allowPreRotation != (g_vk_prerotate != 0))
    {
        HW.allowPreRotation = g_vk_prerotate != 0;
        HW.SwapchainLost();
    }

    vk_texture target;
    const bool hasTarget = presentTarget && vk_texture_info(presentTarget, target) && target.image;
    const bool rotated = HW.swapchainTransform != VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    const bool sameSize = HW.swapchainExtent.width == Device.dwWidth && HW.swapchainExtent.height == Device.dwHeight;
    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (direct)
    {
        // Кадр уже на картинке экрана: остаётся отдать её на показ.
        image_layout(cmd, screen, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        b.vrs.ready = false;
    }
    // Гамму, контраст и яркость применяет только проход вывода (шейдер PRESENT_FRAGMENT): раньше при родном
    // размере без поворота кадр шёл копированием, и ползунки в настройках ничего не меняли (жалобы игроков 9.11).
    else if (hasTarget && (rotated || !sameSize || gamma_active()) && present_pass_prepare(HW.swapchainFormat) &&
        (!HW.legacyRendering || direct_prepare()))
    {
        // Проход вывода: поворот под панель и переворот по вертикали за один раз.
        vk_backend_data::present_pass& pass = b.presentPass;
        vk_texture_barrier(cmd, presentTarget, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        image_layout(cmd, screen, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, 0,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);

        const VkDescriptorSet set = pass.sets[HW.frameSlot];
        VkDescriptorImageInfo image{ pass.sampler, target.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet write{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET };
        write.dstSet = set;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.pImageInfo = &image;
        vkUpdateDescriptorSets(HW.device, 1, &write, 0, nullptr);

        if (HW.legacyRendering)
        {
            VkRenderPassBeginInfo begin{ VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO };
            begin.renderPass = b.direct.passPresent;
            begin.framebuffer = b.direct.framebuffers[imageIndex];
            begin.renderArea = { { 0, 0 }, HW.swapchainExtent };
            vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        }
        else
        {
            VkRenderingAttachmentInfo attachment{ VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO };
            attachment.imageView = HW.swapchainViews[imageIndex];
            attachment.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo rendering{ VK_STRUCTURE_TYPE_RENDERING_INFO };
            rendering.renderArea = { { 0, 0 }, HW.swapchainExtent };
            rendering.layerCount = 1;
            rendering.colorAttachmentCount = 1;
            rendering.pColorAttachments = &attachment;
            HW.cmdBeginRendering(cmd, &rendering);
        }

        const VkViewport viewport{ 0.f, 0.f, float(HW.swapchainExtent.width), float(HW.swapchainExtent.height), 0.f,
            1.f };
        const VkRect2D scissor{ { 0, 0 }, HW.swapchainExtent };
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.pipeline);
        vkCmdSetViewport(cmd, 0, 1, &viewport);
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pass.layout, 0, 1, &set, 0, nullptr);
        float rotation[8];
        present_transform(HW.swapchainTransform, rotation);
        float transform[16];
        std::memcpy(transform, rotation, sizeof(rotation));
        std::memcpy(transform + 8, g_vk_gamma, sizeof(g_vk_gamma));
        // Размер кадра в тексельных долях -- для резкости при растяжении (ноль -- без неё).
        transform[6] = (!sameSize && g_vk_present_sharpen) ? 1.f / float(Device.dwWidth) : 0.f;
        transform[7] = (!sameSize && g_vk_present_sharpen) ? 1.f / float(Device.dwHeight) : 0.f;
        vkCmdPushConstants(cmd, pass.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(transform), transform);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        if (HW.legacyRendering)
            vkCmdEndRenderPass(cmd);
        else
            HW.cmdEndRendering(cmd);

        image_layout(cmd, screen, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

        // Готовый кадр уже в раскладке для чтения: по нему -- карта частоты
        // закраски для следующего.
        if (g_vk_vrs && HW.hasShadingRateAttachment)
            shading_rate_build(cmd, target);
        else
            b.vrs.ready = false;
    }
    else
    {
        // Копированием кадр не повернуть: цепочку пересоздадим без поворота.
        if (rotated)
        {
            g_vk_prerotate = 0;
            HW.allowPreRotation = false;
            HW.SwapchainLost();
        }

        image_layout(cmd, screen, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
        if (hasTarget && vk_format_supports(target.format, VK_FORMAT_FEATURE_BLIT_SRC_BIT))
        {
            vk_texture_barrier(cmd, presentTarget, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

            // Единственный переворот по вертикали за кадр. Цели рендера построены
            // как в GL: строка 0 -- сторона NDC y = -1, то есть низ картинки; у
            // изображения на экране строка 0 -- верх.
            VkImageBlit blit{};
            blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            blit.srcOffsets[0] = { 0, s32(Device.dwHeight), 0 };
            blit.srcOffsets[1] = { s32(Device.dwWidth), 0, 1 };
            blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
            blit.dstOffsets[1] = { s32(HW.swapchainExtent.width), s32(HW.swapchainExtent.height), 1 };
            vkCmdBlitImage(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, screen,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, sameSize ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
        }
        else
        {
            const VkClearColorValue black{ { 0.f, 0.f, 0.f, 1.f } };
            const VkImageSubresourceRange range{ VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(cmd, screen, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        }

        image_layout(cmd, screen, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    }
    // Кадр -- это несколько буферов: куски записи потока кадра вперемешку с
    // тем, что записали параллельные контексты. Порядок в очереди и есть
    // порядок исполнения.
    ts_write(c, "вывод на экран");
    gpu_frame_end(c);
    mark(1);
    std::scoped_lock order(b.orderLock);
    context_finish_locked(c);
    mark(2);

    VkSubmitInfo submit{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &frame.imageAcquired;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = u32(b.order.size());
    submit.pCommandBuffers = b.order.data();
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &frame.renderFinished;

    if (g_vk_present_thread)
    {
        // Отправку и показ делает поток показа; итог прошлого показа разбирается здесь, на следующем кадре.
        present_job job;
        job.commands.assign(b.order.begin(), b.order.end());
        job.wait = frame.imageAcquired;
        job.waitStage = waitStage;
        job.signal = frame.renderFinished;
        job.fence = frame.fence;
        job.swapchain = HW.swapchain;
        job.imageIndex = imageIndex;
        const u64 presentStarted = CPU::QPC();
#if defined(XR_PLATFORM_ANDROID)
        xr_mark("vk: кадр отдан потоку показа (буферов команд %u)", u32(job.commands.size()));
#endif        
        presenter_instance().submit(std::move(job));
        frame_wait(b.presentTicks, presentStarted);
        g_spike_present_ticks = CPU::QPC() - presentStarted;
        mark(6);
        result = presenter_instance().take_result();
    }
    else
    {
        vk_present_drain();
        const u64 submitStarted = g_vk_profile ? CPU::QPC() : 0;
#if defined(XR_PLATFORM_ANDROID)        
        
       xr_mark("vk: отправка кадра (буферов команд %u)", u32(b.order.size()));
#endif       
        VkResult submitResult;
        {
            std::scoped_lock queue(HW.queueLock);
            submitResult = vkQueueSubmit(HW.queue, 1, &submit, frame.fence);
        }
        const bool submitted = vk_ok(submitResult, "vkQueueSubmit");
        if (!submitted)
            vk_fatal("vkQueueSubmit", -1); // ограждение кадра осталось бы неподнятым: следующий круг завис бы
        if (g_vk_profile)
            b.submitTicks += CPU::QPC() - submitStarted;
        if (!submitted)
            return;
        mark(6);

        VkPresentInfoKHR present{ VK_STRUCTURE_TYPE_PRESENT_INFO_KHR };
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &frame.renderFinished;
        present.swapchainCount = 1;
        present.pSwapchains = &HW.swapchain;
        present.pImageIndices = &imageIndex;
        const u64 presentStarted = CPU::QPC();
#if defined(XR_PLATFORM_ANDROID)
        xr_mark("vk: показ кадра");
#endif
        {
            std::scoped_lock queue(HW.queueLock);
            result = vkQueuePresentKHR(HW.queue, &present);
        }
        vk_diag_present(result);
        frame_wait(b.presentTicks, presentStarted);
        g_spike_present_ticks = CPU::QPC() - presentStarted;
        g_spike_submit_ticks = g_vk_profile ? 0 : 0;
    }
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_ERROR_SURFACE_LOST_KHR)
        HW.SwapchainLost();
    else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR)
        vk_ok(result, "vkQueuePresentKHR");

    if (g_vk_trace)
    {
        Msg("~ Vulkan: кадр разобран -- вызовов %u, проходов %u, пропущено %u, конвейеров %u, цель вывода %u",
            c.draws, c.passes, c.skipped, u32(b.pipelines.size()), presentTarget);
        g_vk_trace = 0;
    }

    HW.frameSlot = (HW.frameSlot + 1) % CHW::FRAMES_IN_FLIGHT;
    HW.CurrentBackBuffer = (HW.CurrentBackBuffer + 1) % std::max(HW.BackBufferCount, 1u);
    ++b.frame;
    mark(3);
    collect(false);
    mark(4);
    vk_resources_frame_end();
    mark(5);

    // Рывок (кадр в полтора раза длиннее обычного) -- что в нём было.
    {
        static u64 lastPresent = 0;
        static double usual = 0.0;
        const u64 now = CPU::QPC();
        if (lastPresent)
        {
            const double ms = double(now - lastPresent) * 1000.0 / double(CPU::qpc_freq);
            if (g_vk_profile && usual > 0.0 && ms > usual * 1.5 && ms > 20.0)
            {
                Msg("* Vulkan: рывок %.1f мс -- загрузок текстур %u (%.1f МБ, %.1f мс), наборов %u + постоянных %u, "
                    "сбросов кэша %u, удалений %u, конвейеров %u",
                    ms, g_vk_uploads.load(), double(g_vk_upload_bytes.load()) / 1048576.0,
                    double(g_vk_upload_ticks.load()) * 1000.0 / double(CPU::qpc_freq), g_vk_hitch_sets.load(),
                    g_vk_hitch_kept.load(), g_vk_hitch_drops.load(), g_vk_hitch_invalidations.load(),
                    g_vk_hitch_pipelines.load());
                const double tk = 1000.0 / double(CPU::qpc_freq);
                Msg("* Vulkan:   рывок по частям: показ %.1f мс, получение картинки %.1f мс", double(g_spike_present_ticks) * tk,
                    double(g_spike_acquire_ticks) * tk);
            }
            usual = usual > 0.0 ? usual * 0.95 + ms * 0.05 : ms;
        }
        lastPresent = now;
        g_vk_hitch_sets = 0;
        g_vk_hitch_kept = 0;
        g_vk_hitch_drops = 0;
        g_vk_hitch_invalidations = 0;
        g_vk_hitch_pipelines = 0;
        g_vk_uploads = 0;
        g_vk_upload_bytes = 0;
        g_vk_upload_ticks = 0;
    }

    // Куски вывода по стенным часам, раз в 30 кадров (vk_profile).
    static u32 frames = 0;
    if (g_vk_profile && ++frames >= 30)
    {
        const double ms = double(CPU::qpc_freq) / 1000.0 * double(frames);
        Msg("* Vulkan:   вывод по частям: начало %.2f, запись %.2f, закрытие %.2f, отправка+показ %.2f, "
            "мусор %.2f, ресурсы %.2f мс (из них отправка %.2f)", double(b.presentPartTicks[0]) / ms,
            double(b.presentPartTicks[1]) / ms, double(b.presentPartTicks[2]) / ms,
            double(b.presentPartTicks[3] + b.presentPartTicks[6]) / ms,
            double(b.presentPartTicks[4]) / ms, double(b.presentPartTicks[5]) / ms,
            double(b.presentPartTicks[6]) / ms);
        for (u64& t : b.presentPartTicks)
            t = 0;
        frames = 0;
    }
}

void vk_backend_final_pass() { B().direct.armed = true; }

bool vk_backend_direct_active() { return B().direct.active; }

void vk_backend_output_diag(char* out, size_t size)
{
    VkSurfaceCapabilitiesKHR caps{};
    VkResult cr = VK_ERROR_INITIALIZATION_FAILED;
    if (HW.gpu && HW.surface)
        cr = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(HW.gpu, HW.surface, &caps);
    snprintf(out, size,
        "цепочка %ux%u поворот 0x%x | поверхность %ux%u поворот 0x%x (запрос %d) | acquire %d, показ %d | SUBOPTIMAL %u/%u, "
        "потерь %u, показано %u | прямой вывод %d",
        HW.swapchainExtent.width, HW.swapchainExtent.height, u32(HW.swapchainTransform), caps.currentExtent.width,
        caps.currentExtent.height, u32(caps.currentTransform), int(cr), g_diag_acquire_last.load(),
        g_diag_present_last.load(), g_diag_acquire_sub.load(), g_diag_present_sub.load(), g_diag_lost.load(),
        g_diag_presented.load(), vk_backend_direct_active() ? 1 : 0);
}

void vk_backend_scene_direct(GLuint rt, GLuint zb)
{
    vk_backend_data::direct_screen& d = B().direct;
    // Запасной путь (Vulkan 1.1/1.2 без dynamic rendering) на этом проверен не был -- там мир идёт прежним путём.
    d.sceneArmed = g_vk_direct_scene && !HW.legacyRendering && rt && zb && rt == d.target;
    d.sceneRt = rt;
    d.sceneZb = zb;
    // Интерфейс после мира тоже идёт в картинку экрана: если он окажется отдельным проходом (без глубины), он
    // продолжит её итоговым проходом.
    if (d.sceneArmed)
        d.armed = true;
}

bool vk_backend_scene_direct_active() { return B().direct.sceneActive; }

// Путь движка -- с обратными косыми, а fopen их не понимает: без замены на Android файл получал литеральное имя с
// обратными косыми и лежал в рабочей папке, а не в _appdata_.
static void vk_pipeline_cache_path(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "vk_pipeline_cache.bin");
    for (char* c = path; *c; ++c)
        if (*c == 0x5c) // обратная косая
            *c = '/';
}


// Заголовок VkPipelineCacheHeaderVersionOne: размер, версия, vendorID, deviceID, UUID. Чужой или битый кэш драйверу
// не отдаём: часть драйверов не проверяет его сама и падает.
static bool vk_pipeline_cache_header_ok(const xr_vector<u8>& data)
{
    if (data.size() < 32)
        return false;
    u32 header[4];
    memcpy(header, data.data(), sizeof(header));
    if (header[0] < 32 || header[0] > data.size() || header[1] != 1 /*VK_PIPELINE_CACHE_HEADER_VERSION_ONE*/)
        return false;
    if (header[2] != HW.gpuProperties.vendorID || header[3] != HW.gpuProperties.deviceID)
        return false;
    return memcmp(data.data() + 16, HW.gpuProperties.pipelineCacheUUID, VK_UUID_SIZE) == 0;
}

static xr_vector<u8> vk_pipeline_cache_read()
{
    xr_vector<u8> data;
    string_path path;
    vk_pipeline_cache_path(path);
    if (FILE* f = fopen(path, "rb"))
    {
        fseek(f, 0, SEEK_END);
        const long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (n > 0 && n < (64 << 20))
        {
            data.resize(size_t(n));
            if (fread(data.data(), 1, data.size(), f) != data.size())
                data.clear();
        }
        fclose(f);
    }
    return data;
}

// force -- при выключении; иначе только если кэш заметно вырос.
static void vk_pipeline_cache_save(bool force)
{
    vk_backend_data& b = B();
    warm_save();
    if (!b.pipelineCache || !HW.device)
        return;
    size_t size = 0;
    if (vkGetPipelineCacheData(HW.device, b.pipelineCache, &size, nullptr) != VK_SUCCESS || !size)
        return;
    if (!force && size < b.pipelineCacheSavedSize + (64 << 10))
        return;
    xr_vector<u8> data(size);
    if (vkGetPipelineCacheData(HW.device, b.pipelineCache, &size, data.data()) != VK_SUCCESS)
        return;
    string_path path, tmp;
    vk_pipeline_cache_path(path);
    strconcat(sizeof(tmp), tmp, path, ".tmp");
    if (FILE* f = fopen(tmp, "wb"))
    {
        const bool ok = fwrite(data.data(), 1, size, f) == size;
        fclose(f);
        if (ok)
        {
            rename(tmp, path);
            b.pipelineCacheSavedSize = size;
            Msg("* Vulkan: кэш конвейеров сохранён, %u КБ", u32(size / 1024));
        }
        else
            remove(tmp);
    }
}

void vk_backend_init()
{
    vk_backend_data& b = B();
    if (b.initialized || !HW.device)
        return;
    b.initialized = true;

    VkPipelineCacheCreateInfo cacheInfo{ VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO };
    // Кэш конвейеров на диске (4.10): без него каждый запуск заново собирает все конвейеры, и при первом
    // заходе в место идут рывки. Драйвер сам отбрасывает чужой или устаревший кэш.
    xr_vector<u8> cacheData;
    {
        string_path markPath;
        vk_pipeline_mark_path(markPath);
        if (FILE* mf = fopen(markPath, "rb"))
        {
            char crashed[256]{};
            if (fgets(crashed, sizeof crashed, mf))
                crashed[strcspn(crashed, "\r\n")] = 0;
            fclose(mf);
            remove(markPath);
            vk_skip_programs_init(crashed);
            Msg("! Vulkan: прошлый запуск не дошёл до конца сборки первых конвейеров (маркер) -- дисковый кэш конвейеров не используется");
        }
        else
        {
            vk_skip_programs_init(nullptr);
            cacheData = vk_pipeline_cache_read();
            warm_load();
            if (!cacheData.empty() && !vk_pipeline_cache_header_ok(cacheData))
            {
                Msg("! Vulkan: заголовок кэша конвейеров не подходит этому устройству/драйверу (%u КБ) -- кэш отброшен",
                    u32(cacheData.size() / 1024));
                cacheData.clear();
            }
        }
    }
    if (!cacheData.empty())
    {
        cacheInfo.initialDataSize = cacheData.size();
        cacheInfo.pInitialData = cacheData.data();
        Msg("* Vulkan: кэш конвейеров прочитан, %u КБ", u32(cacheData.size() / 1024));
    }
    vkCreatePipelineCache(HW.device, &cacheInfo, nullptr, &b.pipelineCache);
    b.pipelineCacheSavedSize = cacheData.size();

    VkPhysicalDeviceFeatures features{};
    vkGetPhysicalDeviceFeatures(HW.gpu, &features);
    b.queryPrecise = features.occlusionQueryPrecise == VK_TRUE;

    VkQueryPoolCreateInfo queryInfo{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
    queryInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
    queryInfo.queryCount = QUERY_SLOTS * 2;
    if (!vk_ok(vkCreateQueryPool(HW.device, &queryInfo, nullptr, &b.queryPool), "vkCreateQueryPool"))
        b.queryPool = VK_NULL_HANDLE;

    {
        VkQueryPoolCreateInfo tsInfo{ VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO };
        tsInfo.queryType = VK_QUERY_TYPE_TIMESTAMP;
        tsInfo.queryCount = vk_backend_data::TS_MAX * CHW::FRAMES_IN_FLIGHT;
        if (!vk_ok(vkCreateQueryPool(HW.device, &tsInfo, nullptr, &b.tsPool), "vkCreateQueryPool (время)"))
            b.tsPool = VK_NULL_HANDLE;
        tsInfo.queryCount = 2 * CHW::FRAMES_IN_FLIGHT;
        if (!vk_ok(vkCreateQueryPool(HW.device, &tsInfo, nullptr, &b.gpuFramePool), "vkCreateQueryPool (кадр)"))
            b.gpuFramePool = VK_NULL_HANDLE;
        tsInfo.queryCount = vk_backend_data::TS_MAX * CHW::FRAMES_IN_FLIGHT;
        tsInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
        if (!vk_ok(vkCreateQueryPool(HW.device, &tsInfo, nullptr, &b.occPoolSamples), "vkCreateQueryPool (фрагменты)"))
            b.occPoolSamples = VK_NULL_HANDLE;
        if (HW.hasPipelineStatistics)
        {
            tsInfo.queryType = VK_QUERY_TYPE_PIPELINE_STATISTICS;
            tsInfo.pipelineStatistics = VK_QUERY_PIPELINE_STATISTIC_FRAGMENT_SHADER_INVOCATIONS_BIT;
            if (!vk_ok(vkCreateQueryPool(HW.device, &tsInfo, nullptr, &b.occPoolShaded), "vkCreateQueryPool (запуски)"))
                b.occPoolShaded = VK_NULL_HANDLE;
        }
        b.occPool = b.occPoolSamples;
    }

    b.dummy2D = dummy_texture(GL_TEXTURE_2D, VK_FORMAT_R8G8B8A8_UNORM, vk_texture_sampled, "$vk$dummy_2d");
    b.dummyCube = dummy_texture(GL_TEXTURE_CUBE_MAP, VK_FORMAT_R8G8B8A8_UNORM, vk_texture_sampled, "$vk$dummy_cube");
    b.dummy3D = dummy_texture(GL_TEXTURE_3D, VK_FORMAT_R8G8B8A8_UNORM, vk_texture_sampled, "$vk$dummy_3d");
    b.dummyDepth = dummy_texture(GL_TEXTURE_2D, VK_FORMAT_D32_SFLOAT, vk_texture_depth_target, "$vk$dummy_depth");

    const u8 zeros[64]{};
    b.zeroVertexId = vk_buffer_create(zeros, sizeof(zeros), false, false);
    vk_buffer zero;
    if (vk_buffer_info(b.zeroVertexId, zero))
        b.zeroVertex = zero.buffer;

    Msg("* Vulkan: backend ready, %u frames in flight", u32(CHW::FRAMES_IN_FLIGHT));
}

void vk_backend_shutdown()
{
    vk_backend_data& b = B();
    if (!b.initialized)
        return;
    warm_wait();
    b.initialized = false;
    presenter_instance().shutdown();
    if (HW.device)
        vk_device_wait_idle();

    for (auto& pipeline : b.pipelines)
        vkDestroyPipeline(HW.device, pipeline.second, nullptr);
    b.pipelines.clear();
    legacy_cache_destroy();

    for (auto& program : b.programs)
    {
        vk_program_runtime* runtime = program.second;
        if (!runtime)
            continue;
        if (runtime->vertex)
            vkDestroyShaderModule(HW.device, runtime->vertex, nullptr);
        if (runtime->fragment)
            vkDestroyShaderModule(HW.device, runtime->fragment, nullptr);
        if (runtime->layout)
            vkDestroyPipelineLayout(HW.device, runtime->layout, nullptr);
        if (runtime->setLayout)
            vkDestroyDescriptorSetLayout(HW.device, runtime->setLayout, nullptr);
        xr_delete(runtime);
    }
    b.programs.clear();
    g_vk_programs_generation.fetch_add(1);
    collect(true);

    for (vk_context& context : b.contexts)
    {
        for (vk_slot& slot : context.slots)
        {
            for (VkDescriptorPool pool : slot.pools)
                vkDestroyDescriptorPool(HW.device, pool, nullptr);
            slot.pools.clear();
            for (vk_arena& arena : slot.arenas)
            {
                vkDestroyBuffer(HW.device, arena.buffer, nullptr);
                vk_memory_free(arena.memory);
            }
            slot.arenas.clear();
            slot.pool = 0;
            slot.arena = 0;
        }

        for (VkDescriptorPool pool : context.keptPools)
            vkDestroyDescriptorPool(HW.device, pool, nullptr);
        context.keptPools.clear();
        context.keptPool = 0;
        context.setCache.clear();

        for (vk_context::frame_commands& commands : context.commands)
        {
            if (commands.pool)
                vkDestroyCommandPool(HW.device, commands.pool, nullptr);
            commands.pool = VK_NULL_HANDLE;
            commands.buffers.clear();
            commands.used = 0;
        }

        context.recording = false;
        context.passOpen = false;
        context.state = nullptr;
        context.frame = u64(-1);
    }

    vk_pipeline_cache_save(true);
    if (b.pipelineCache)
        vkDestroyPipelineCache(HW.device, b.pipelineCache, nullptr);
    b.pipelineCache = VK_NULL_HANDLE;

    if (b.queryPool)
        vkDestroyQueryPool(HW.device, b.queryPool, nullptr);
    b.queryPool = VK_NULL_HANDLE;
    if (b.gpuFramePool)
        vkDestroyQueryPool(HW.device, b.gpuFramePool, nullptr);
    b.gpuFramePool = VK_NULL_HANDLE;
    b.queries.clear();
    b.queriesWritten.clear();
    b.queryActive = -1;
    b.queryPending = 0;

    vk_buffer_destroy(b.zeroVertexId);
    b.zeroVertexId = 0;
    b.zeroVertex = VK_NULL_HANDLE;
    vk_texture_destroy(b.dummy2D);
    vk_texture_destroy(b.dummyCube);
    vk_texture_destroy(b.dummy3D);
    vk_texture_destroy(b.dummyDepth);
    b.dummy2D = b.dummyCube = b.dummy3D = b.dummyDepth = 0;

}
void vk_backend_crumbs_report()
{
    if (!crumbs::buffer || !crumbs::memory.mapped)
        return;
    const u32 v = *static_cast<volatile u32*>(crumbs::memory.mapped);
    const u32 frame = v >> 8, done = v & 0xFF;
    Msg("! Vulkan: видеочип закончил кадр %u до прохода %u (записано процессором: кадр %u, проходов %u)", frame, done,
        crumbs::frame, crumbs::index);
    for (u32 slot = 0; slot < 2; ++slot)
    {
        const u32 f = crumbs::labelFrame[slot];
        if (!f)
            continue;
        const u32 count = f == crumbs::frame ? crumbs::index : crumbs::PASSES;
        for (u32 i = 0; i < count && crumbs::labels[slot][i][0]; ++i)
        {
            const bool hung = f == frame && i == done;
            Msg("!   кадр %u, проход %u%s: %s", f, i + 1, hung ? " <- НЕ ЗАКОНЧЕН" : (f == frame && i < done ? " (готов)" : ""),
                crumbs::labels[slot][i]);
        }
    }
}
} // namespace xray::render::RENDER_NAMESPACE
