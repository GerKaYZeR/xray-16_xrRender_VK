#pragma once

// Отрисовка Vulkan-рендера: кадр, проходы, конвейеры, дескрипторы.
//
// Общий код рендера говорит в терминах GL-рендера: набор целей, программа,
// состояние, вызов отрисовки. CBackend (vkR_Backend_Runtime.h) собирает из этого
// описание вызова, а здесь оно становится командами Vulkan:
//  - кадр -- один командный буфер на слот, открывается при первой команде;
//  - проход (dynamic_rendering) открывается лениво, при первой отрисовке или
//    очистке после смены целей: смены целей без работы проходов не порождают;
//  - конвейер -- по программе, формату вершин, классу топологии, форматам целей
//    и смешиванию; остальное (отсечение граней, глубина, трафарет, топология,
//    область вывода) -- динамические состояния Vulkan 1.3;
//  - константы -- копия блока xr_globals программы, в кольцевой буфер кадра при
//    изменении, с динамическим смещением;
//  - текстуры -- набор дескрипторов на отрисовку.

namespace xray::render::RENDER_NAMESPACE
{
class vkState;
class CTexture;
struct SDeclaration;

// Подсказки пиксельным шейдерам R1P, константа 204 (common.h, r1p_known_*).
enum : u32
{
    R1P_HINT_DRY = 16,
    R1P_HINT_NO_SUN = 32,
    R1P_HINT_PARALLAX = 64 | 128,
    R1P_HINT_NO_SSR = 1024,
    R1P_HINT_NO_WORLD = 2048,
    R1P_HINTS = R1P_HINT_DRY | R1P_HINT_NO_SUN | R1P_HINT_PARALLAX | R1P_HINT_NO_SSR | R1P_HINT_NO_WORLD,
    // Не подсказка, а просьба отрисовки: вместе с предметом ложатся его лампы (256 -- точечные, 512 -- прожекторы).
    R1P_LAMPS = 256 | 512,
    R1P_MIRROR_DEPTH = 4096, // зеркало луж и воды: в альфу -- расстояние в долях дальности
};

struct vk_program_runtime
{
    GLuint id{};
    shared_str name;
    s16 nameFlags{ -1 }; // разбор имени один раз: 1 -- листва и трава, 2 -- плоский шейдер листвы, 4 -- combine_1, 8 -- лампы, 16 -- небо, 32 -- облака, 64 -- рельеф с прозрачностью, 128 -- лампы с тенью, 256 -- дальние деревья, 512 -- прозрачность
    bool mipDither{}; // в шейдере есть константа 205
    u32 hintMask{}; // R1P: какие подсказки константы 204 меняют этот шейдер
    s8 liteRate{ -1 }; // «Для слабых»: можно ли закрашивать реже (-1 -- ещё не решено)
    s8 vrs{ -1 }; // можно ли закрашивать блоками (-1 -- ещё не решено)

    // Значения констант программы -- как состояние программы в GL: живут между
    // кадрами, на видеочип уходят, когда изменились. У каждого контекста записи
    // свои: контексты пишут константы одной и той же программы в разных потоках
    // и с разными матрицами -- каскад тени смотрит на мир не оттуда, откуда
    // основной проход.
    struct context_globals
    {
        xr_vector<u8> values;
        bool dirty{ true };
        u64 uploadedFrame{ u64(-1) };
        VkBuffer uploadedBuffer{};
        u32 uploadedOffset{};
        // Массив, который пишут подряд (кости, трава): начало, занято сейчас, занято когда-либо, сколько на видеочипе.
        u32 arrayStart{ u32(-1) };
        u32 arrayUsed{}, arrayMax{}, arrayUploaded{};
    };
    context_globals contexts[R__NUM_CONTEXTS];
    u32 globalsSize{};
    int globalsBinding{ -1 };

    struct sampler_slot
    {
        int binding{};
        u16 stage{};
        int dim{};      // 0 -- 2D, 1 -- 3D, 2 -- куб
        bool shadow{};
    };
    xr_vector<sampler_slot> samplers;
    xr_vector<vk_program_input> inputs;

    VkShaderModule vertex{};
    VkShaderModule fragment{};
    VkShaderModule fragmentSolid{}; // R1: тот же шейдер без discard -- для проходов без проверки прозрачности
    VkDescriptorSetLayout setLayout{};
    VkPipelineLayout layout{};
    bool valid{};
};

// CTexture::mtMaxPixelShaderTextures + mtMaxVertexShaderTextures
constexpr u32 VK_MAX_TEXTURE_STAGES = 20;

struct vk_draw_desc
{
    u32 context{};      // номер контекста записи (CBackend::context_id)
    GLuint program{};
    GLuint color[3]{};
    GLuint depth{};
    SDeclaration* decl{};
    GLuint vertexBuffer{};
    u32 stride{};
    GLuint vertexBuffer2{}; // второй поток вершин, 0 -- нет
    u32 stride2{};
    GLuint indexBuffer{};
    u32 primitive{};       // D3DPRIMITIVETYPE
    bool indexed{};
    u32 count{};
    u32 first{};
    s32 baseVertex{};
    u32 cullMode{};        // D3DCULL
    u32 zEnable{};
    u32 zFunc{};           // D3DCMPFUNC
    u32 stencilEnable{};
    u32 stencilFunc{};
    u32 stencilRef{};
    u32 stencilMask{};
    u32 stencilWriteMask{};
    u32 stencilFail{};
    u32 stencilPass{};
    u32 stencilZFail{};
    u32 colorWriteMask{};
    CTexture* textures[VK_MAX_TEXTURE_STAGES]{};
};

// Разбор одного кадра в журнал: проходы, их цели и вызовы, пропущенные
// отрисовки с причиной. Ставится в 1 из консоли (vk_trace), гаснет сам.
extern int g_vk_trace;
// Замеры внутри отрисовок: сами по себе не бесплатны, поэтому по просьбе.
extern int g_vk_profile, g_vk_profile_req;
extern int g_vk_exp;
extern int g_vk_sky_far; // динамика: небо и облака -- только там, где до них доходит туман
// Отрисовки основного контекста -- на одной глубине window_z с проверкой «не ближе»; меньше нуля -- как обычно.
void vk_backend_flat_depth(float window_z);
// Лампы в кадр: 512 -- combine_1 без буфера света; 2048 (и 4096 -- с пылью) -- лампы прибавляются к кадру; 0 -- как обычно.
void vk_backend_lamp_frame(u32 bits);
extern int g_vk_merge;
extern int g_vk_clear_nodepth;
extern int g_vk_depth_elide;
extern int g_vk_store_none;
extern int g_vk_barrier_exact;
extern int g_vk_pso_warm;
// Опыт: отрисовки шейдеров, в имени которых есть эта подстрока, пропускаются ("-" -- никакие).
extern string64 g_vk_skip;
extern int g_vk_tex_soft; // текстуры мира мягче: шаг 1/4 ступени у цвета, 1/2 у рельефа и узора
extern int g_vk_mip_smart; // один уровень текстуры вместо двух, граница размыта
extern int g_vk_aniso_smart;
extern int g_vk_shader_save; // 1 -- лампы, 2 -- тонмаппинг, 4 -- небо и облака, 8 -- нормаль листвы, 16 -- прозрачность раньше рельефа, 32 -- земля в 6 регистрах
extern bool g_vk_lum_one; // тонмаппинг выключен, множитель яркости всегда 1
extern bool g_vk_sky_one, g_vk_clouds_one; // у обеих погод одна картинка
extern int g_vk_foliage_soft; // динамика: листва и трава без анизотропии
extern int g_vk_foliage_aniso; // 16.5: анизотропия деревьев и травы не выше (0 -- как у мира)
extern int g_vk_env_blend; // 16.2: смешивать кубмапы окружения заранее (1)
extern bool g_vk_env_single; // в этом кадре окружение -- один кубмап (env_s0)
// 16.2: один кубмап вместо двух с весом w; 0 -- не вышло (работают оба)
GLuint vk_env_blend(const shared_str& a, const shared_str& b, float w);
void vk_env_blend_reset();
extern int g_vk_r1_fog;
extern int g_vk_r1_solid; // R1: сплошное -- шейдером без discard (ранняя проверка глубины)
extern u32 g_vk_r1p_hints;
extern int g_vk_r1p_hints_on; // R1P: шейдеры под погоду и настройки кадра, собираются в фоне
extern u32 g_vk_r1p_lamps; // биты R1P_LAMPS на ближайшую отрисовку; она стирает их, если не смогла
extern int g_vk_r1_lite; // R1P: мир в зеркале луж и воды -- упрощённой закраской
extern int g_vk_smap_cull;
extern int g_vk_proj_cull;
extern int g_vk_prerotate;
// Итоговый проход -- прямо в картинку экрана, без прохода вывода (1 -- да).
extern int g_vk_direct;
// Отправка и показ кадра в отдельном потоке (vkBackend.cpp, vk_present_thread).
extern int g_vk_present_thread;
extern int g_vk_material_cache;
extern int g_vk_bc_decode;
extern int g_vk_astc;
extern int g_vk_output_diag;
extern int g_vk_lazy_textures;
extern int g_vk_evict_mb;
extern int g_vk_tex_budget_mb;
extern int g_vk_tex_load_ms;
extern int g_vk_tex_defer;
extern int g_vk_tex_preview;
extern int g_vk_tex_lite;
extern int g_vk_precache_far;
extern int g_vk_depth_clip;
extern int g_vk_rotate_manual; // PLAN 4.11: итоговый проход в экран с поворотом в вершинном шейдере (1), отдельный проход поворота (0)
extern int g_vk_vertex_snorm; // PLAN 16.1: SHORT2/4 как SNORM вместо перевода во float (1), прежний перевод (0)
extern int g_vk_vertex_convert; // вершины SCALED во float: 0 -- если чип не читает, 1 -- всегда, 2 -- никогда
// Кадр нужен снимку (скриншот, миниатюра сохранения): он читается из цели
// вывода, и рисовать мимо неё в этом кадре нельзя.
extern bool g_vk_capture_pending;
extern int g_vk_vrs;
extern int g_vk_lite_rate;
extern int g_vk_present_sharpen;
extern int g_vk_lite_on;
extern float g_vk_vrs_threshold;

vk_program_runtime* vk_backend_program(GLuint id);
// Растёт, когда программа удалена: кто помнит указатель на runtime, должен его забыть.
extern std::atomic<u32> g_vk_programs_generation;
// Одноимённые константы программы from -- в программу to (тот же контекст).
// MSAA: движок задаёт константы, потом меняет шейдер на вариант «по сэмплам»
// и рисует. В DX11 значения переживают смену в общих cbuffer'ах одной
// раскладки, у Vulkan-бэкенда константы свои у каждой программы.
void vk_backend_inherit_globals(u32 context, GLuint from, GLuint to);
void vk_backend_forget_program(GLuint id);

// Запросы перекрытия. Начало откладывается до первой отрисовки: в Vulkan
// запрос живёт внутри прохода, а проход открывается под отрисовку.
void vk_backend_query_begin(GLuint id);
void vk_backend_query_end(GLuint id);
bool vk_backend_query_ready(GLuint id);
u64 vk_backend_query_value(GLuint id);
void vk_backend_query_forget(GLuint id);

// Что-то, на что ссылаются наборы дескрипторов, исчезает: кэш сбросить.
void vk_backend_invalidate_sets();

void vk_backend_init();
void vk_backend_shutdown();

void vk_backend_set_state(u32 context, const vkState* state);
void vk_backend_forget_state(const vkState* state);
void vk_backend_set_viewport(u32 context, s32 x, s32 y, s32 width, s32 height, float minDepth, float maxDepth);
void vk_backend_set_scissor(u32 context, bool enabled, s32 x, s32 y, s32 width, s32 height);

void vk_backend_draw(const vk_draw_desc& draw);
// Очистка текущих целей; rects -- прямоугольники D3D (0 -- вся цель).
void vk_backend_clear(u32 context, const GLuint color[3], GLuint depth, const Fcolor* clearColor,
    const float* clearDepth, const u8* clearStencil, size_t rectCount, const Irect* rects);
void vk_backend_blit(GLuint source, GLuint destination, u32 sourceWidth, u32 sourceHeight, u32 destinationWidth,
    u32 destinationHeight);
// Глубина цели целиком -- в участок другой цели того же формата (атлас каскадов).
void vk_backend_copy_depth(GLuint source, GLuint destination, u32 destinationX, u32 destinationY);
void vk_backend_set_depth_area(u32 context, GLuint depth, u32 x, u32 y, u32 width, u32 height);
// Тени R1P: участки одной карты рисуются подряд одним контекстом -- проход и очистка прежнего участка закрываются.
void vk_backend_next_depth_area(GLuint depth, u32 x, u32 y, u32 width, u32 height); // depth = 0 -- снять
// Участки (x1, y1, x2, y2 в строках цели) -- из одной цели глубины в другую того же размера, на те же места.
void vk_backend_copy_depth_areas(GLuint source, GLuint destination, const Irect* areas, u32 count);
void vk_backend_set_color_area(GLuint color, u32 x, u32 y, u32 width, u32 height); // 0 -- снять
void vk_backend_target_ready(GLuint target);

// Прочитать цель в память процессора (RGBA8, строка 0 -- сторона NDC y = -1).
// Чтение цели без ожидания: start -- поток кадра, wait -- любой поток, free -- поток кадра.
struct vk_readback
{
    VkCommandBuffer cmd{};
    VkFence fence{};
    VkBuffer staging{};
    vk_allocation memory{};
    size_t size{};
    bool swapRB{};
};
bool vk_backend_readback_start(GLuint target, u32& width, u32& height, vk_readback& job, u32 bytesPerPixel = 4);
bool vk_backend_readback_wait(vk_readback& job, xr_vector<u8>& rgba);
void vk_backend_readback_free(vk_readback& job);
bool vk_backend_read_target(GLuint target, u32& width, u32& height, xr_vector<u8>& rgba, u32 bytesPerPixel = 4);
// Отладка: статистика значений цели по имени (консоль vk_probe).
void vk_backend_probe(pcstr args);
// Диагностика вывода на экран (чёрный экран в меню на Android 16, 6.11): строка с состоянием поверхности и результатами
// показа кадров. Пишется в журнал автоматически (vkr_screenshot.cpp, vk_output_diag), консоль игрока не нужна.
void vk_backend_output_diag(char* out, size_t size);

// Конец кадра: цель presentTarget -- на экран, команды кадра -- на видеочип.
void vk_backend_present(GLuint presentTarget);
// Движок: следующий проход в цель вывода -- итоговый (сведение кадра и
// интерфейс), глубина в нём не нужна. Бэкенд может нарисовать его прямо в
// картинку экрана и обойтись без прохода вывода.
void vk_backend_final_pass();
// Рисовался ли итоговый проход этого кадра прямо в картинку экрана: тогда в
// цели вывода кадра нет.
bool vk_backend_direct_active();
// Движок (R1, кадр без пост-обработки): мир рисуется прямо в картинку экрана вместе с глубиной -- ни цель вывода,
// ни проход вывода (поворот копированием) не нужны. rt и zb -- цель и глубина, в которые мир иначе ложился бы.
// Бэкенд может отказаться (снимок, VRS, разрешение): тогда всё идёт прежним путём.
// keepDepth -- глубина мира понадобится после прохода (искажения участком).
// post -- после мира движок позовёт vk_backend_post.
void vk_backend_scene_direct(GLuint rt, GLuint zb, bool keepDepth = false, bool post = false);
// Пост-обработка без выборок соседей (шум, серость, цвет) -- отрисовкой в проходе мира, которая читает свой же пиксель.
// Формула -- gl_r1/postprocess.ps. noise -- текстура шума.
struct vk_post_params
{
    float noise0[2], noise1[2]; // координаты шума в углах цели: (0, 0) и (ширина, высота)
    float base[4];              // множитель цвета, w -- доля кадра без шума
    float gray[4];              // веса серости, w -- доля цвета
    float add[4];               // прибавка яркости
};
bool vk_backend_post_possible(GLuint rt, GLuint noise);
bool vk_backend_post(const vk_post_params& params, GLuint noise);
extern int g_vk_direct_fetch;
// Искажения участком (R1, PLAN 4.18): возможно ли; карта участка (x, y, w, h -- пиксели цели, отсчёт снизу; отрисовки в
// цели color и depth идут в неё); копия участка картинки и сведение, после него открыт итоговый проход.
bool vk_backend_heat_possible(GLuint rt);
bool vk_backend_heat_begin(GLuint color, GLuint depth, s32 x, s32 y, s32 w, s32 h);
void vk_backend_heat_compose();
// Мир этого кадра действительно рисуется в экран.
bool vk_backend_scene_direct_active();
extern int g_vk_direct_scene;
extern int g_vk_scene_depth_store;
// Запись контекста закончена: её буфер встаёт в очередь кадра (CBackend::submit).
void vk_backend_submit_context(u32 context);
// Вторичные буферы внутри одного прохода потока кадра (r2_mt_lights): тени пакета источников пишутся в атлас
// на рабочих потоках, каждый источник -- своим контекстом, а исполняет их поток кадра, по порядку, в одном
// проходе -- атлас грузится и выгружается один раз, как и при записи подряд.
//   prepare      -- поток кадра, до раздачи работы: цели прохода (из них -- форматы для наследования);
//   begin / end  -- рабочий поток, вокруг записи своего контекста;
//   pass_begin   -- поток кадра: открывает проход (отложенная очистка тех же целей -- его загрузкой);
//   execute      -- поток кадра: вторичный буфер контекста -- в проход;
//   pass_end     -- поток кадра.
// Без динамического рендеринга (запасной путь) prepare отказывается, и всё идёт прежним путём.
extern int g_vk_mt_lights;
// set -- номер набора целей: 0 -- лампы, 1 -- солнце (пишутся одновременно).
bool vk_backend_secondary_prepare(const GLuint color[3], GLuint depth, u32 set = 0);
bool vk_backend_secondary_begin(u32 context, u32 set = 0);
void vk_backend_secondary_end(u32 context);
VkCommandBuffer vk_backend_secondary_take(u32 context); // дописанный буфер контекста (может быть пустым)
// Проход глубины по участку цели с очисткой: в нём исполняется один вторичный буфер.
void vk_backend_secondary_depth_area(GLuint depth, u32 x, u32 y, u32 width, u32 height, VkCommandBuffer commands, u32 set);
void vk_backend_frame_open(); // начать запись кадра: после этого рабочие потоки могут писать свои буферы
void vk_backend_secondary_pass_begin();
void vk_backend_secondary_execute(u32 context);
void vk_backend_secondary_pass_end();
void vk_backend_stats(u32& draws, u32& passes, u32& pipelines, u32& skipped);
void vk_prof_prog_add(pcstr name, u32 count);
void vk_backend_prog_report(double frames);
void vk_backend_query_stats(u32& issued, u32& answered, u32& hidden);
// Сколько очисток за кадр сделал сам проход загрузкой.
u32 vk_backend_clears_on_load();
// Сколько отрисовок за кадр обошлись набором дескрипторов предыдущей.
u32 vk_backend_sets_reused();
// Время процессора внутри отрисовок за кадр, в тактах CPU::QPC.
u64 vk_backend_draw_ticks();
// Из чего складывается это время: текстуры и сэмплеры, наборы, конвейеры.
void vk_backend_draw_breakdown(u64& textures, u64& descriptors, u64& pipelines, u64& states);
// Где стоит поток в конце кадра: ограждение, картинка, отправка, вывод.
void vk_backend_present_breakdown(u64& fence, u64& acquire, u64& submit, u64& present);
} // namespace xray::render::RENDER_NAMESPACE
