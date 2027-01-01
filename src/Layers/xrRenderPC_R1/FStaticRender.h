#pragma once
#include "Layers/xrRender/D3DXRenderBase.h"
#include "Layers/xrRender/PSLibrary.h"
#include "Layers/xrRender/HOM.h"
#include "Layers/xrRender/DetailManager.h"
#include "GlowManager.h"
#include "Layers/xrRender/WallmarksEngine.h"
#include "FStaticRender_Types.h"
#include "FStaticRender_RenderTarget.h"
#include "Layers/xrRender/ModelPool.h"
#include "LightShadows.h"
#include "LightProjector.h"
#include "LightPPA.h"
#include "R1_GrassLight.h"
#include "R1P_LampCut.h"
#include "Layers/xrRender/Light_DB.h"
#include "xrCore/FMesh.hpp"

namespace xray::render::RENDER_NAMESPACE
{

class dxRender_Visual;

class cl_r1p_shadow_matrix final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_shadow_near final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_shadow_params final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_lshadow_matrix final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_lshadow_params final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_lshadow_depth final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_parallax final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_ao final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_wet final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_water_grid final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_water_level final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
// Готовый вектор CRender: считается раз за кадр, до отрисовки.
class cl_r1p_value final : public R_constant_setup
{
    const Fvector4& value;
    void setup(CBackend& cmd_list, R_constant* C) override { cmd_list.set_c(C, value); }

public:
    explicit cl_r1p_value(const Fvector4& v) : value(v) {}
};
class cl_r1p_wet_sky final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_refl final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_refl_prev final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_refl_pos final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_water final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_ssr_matrix final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_mirror_matrix final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_refl_dyn final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
ShaderElement* light_element(const Shader& shader, u32 id); // проход лампы; nullptr -- предмет лампы не освещают (частицы)
class cl_r1p_lamp_ids final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override { cmd_list.hemi.c_r1p_lamps = C; }
};
class cl_r1p_lamp_data final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_lamp_spots final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};
class cl_r1p_lshadow_pos final : public R_constant_setup
{
    void setup(CBackend& cmd_list, R_constant* C) override;
};

class CRender : public D3DXRenderBase
{
public:
    enum
    {
        PHASE_NORMAL,
        PHASE_SMAP,
        PHASE_POINT = PHASE_SMAP,
        PHASE_SPOT,
        PHASE_SUN_SMAP // R1P: солнце, проход глубины
    };

    struct _options
    {
        u32 vis_intersect : 1; // config
        u32 distortion : 1; // run-time modified
        u32 color_mapping : 1; // true if SM 1.4 and higher
        u32 disasm : 1; // config
        u32 forceskinw : 1; // config
        u32 no_detail_textures : 1; // config
        u32 ffp : 1; // don't use shaders, only fixed-function pipeline or software processing
        u32 new_shader_support : 1; // always disabled for r1
    } o;

public:
    // Sector detection and visibility
    IRender_Sector::sector_id_t last_sector_id{IRender_Sector::INVALID_SECTOR_ID};
    Fvector vLastCameraPos;
    u32 uLastLTRACK;
    xrXRC Sectors_xrc;
    CDB::MODEL* rmPortals;
    Task* ProcessHOMTask{};
    CHOM HOM;

    // Global containers
    xr_vector<FSlideWindowItem> SWIs;
    xr_vector<ref_shader> Shaders;
    typedef svector<VertexElement, MAXD3DDECLLENGTH + 1> VertexDeclarator;
    xr_vector<VertexDeclarator> nDC, xDC;
    xr_vector<VertexStagingBuffer> nVB, xVB;
    xr_vector<VertexStagingBuffer> nVB2; // вторые потоки разделённой геометрии (Vulkan)
    xr_vector<IndexStagingBuffer> nIB, xIB;
    r1p_lamp_cut r1p_cut; // R1P: отбор треугольников для неподвижных ламп
    xr_vector<dxRender_Visual*> Visuals;
    CPSLibrary PSLibrary;
    CLight_DB Lights;
    CLightR_Manager* L_Dynamic;
    CLightShadows* L_Shadows;
    CLightProjector* L_Projector;
    CGlowManager* L_Glows;
    CWallmarksEngine* Wallmarks;
    CDetailManager* Details;
    CModelPool* Models;
    CRenderTarget* Target; // Render-target

    // R1-specific global constants
    Fmatrix r1_dlight_tcgen;
    light* r1_dlight_light;
    float r1_dlight_scale;
    // Фонарик игрока, который рисуется вместе с миром (r1_spot_merge): выбирается до обхода сцены.
    struct
    {
        light* L{};
        CFrustum frustum;
        Fmatrix tcgen;
        float scale{};
        bool on{};
        bool sector{}; // обходится сектор фонарика: в соседние его свет идёт прежним путём, через порталы
        bool dynamic{}; // сейчас собирается объект, на который фонарик светит (или руки с оружием)
        bool hud{}; // свет достаёт до рук
        u32 count{};
        u32 models{};
    } r1_spot;
    void r1_spot_pick();
    r1_grass_light r1_grass;
    cl_r1_grass_lamps r1_grass_binder;

    // R1P: что освещает каждая лампа, собирается один раз до отрисовки мира (CLightR_Manager::collect_r1p). Лампы из
    // первых LAMPS сплошной предмет получает сразу, остальное -- отдельный проход по тем же спискам.
    struct r1p_lit_lists
    {
        enum : u32 { LAMPS = 8, SPOTS = 4, PER_DRAW = 6 }; // размеры массивов и разрядов -- common.h, r1p_lamp
        struct item
        {
            dxRender_Visual* visual;
            int xform; // -1 -- геометрия уровня
        };
        xr_vector<item> items;
        xr_vector<Fmatrix> xforms;
        Fvector4 data[LAMPS * 5], spots[SPOTS * 7];
        u32 id{}, count{}, spot_count{};
        u32 spot_mask{}; // какие из ламп -- прожекторы
        u8 bit{}; // собираемая лампа; 0 -- вместе с предметом её не положить
        float range{};
        bool collecting{}, drawing{};
        u32 picked{}; // что взято в текущую отрисовку
    } r1p_lit;
    void add_r1p_lit(dxRender_Visual* visual, const Fmatrix* xform);
    void begin_r1p_lit(CBackend& cmd_list, const dxRender_Visual& visual);
    void end_r1p_lit(dxRender_Visual& visual);
    cl_r1p_lamp_ids r1p_lamp_ids_binder;
    cl_r1p_lamp_data r1p_lamp_data_binder;
    cl_r1p_lamp_spots r1p_lamp_spots_binder;
    cl_light_PR r1_dlight_binder_PR;
    cl_light_C r1_dlight_binder_color;
    cl_light_XFORM r1_dlight_binder_xform;

    // R1P: карта теней солнца (R1P_SunShadow.cpp)
    Fmatrix r1p_shadow_matrix{ Fidentity }; // мир -> координаты карты
    Fvector4 r1p_shadow_params{ 0.f, 0.f, 0.f, 0.f }; // x -- карта годна для чтения, остальное -- в common.h
    cl_r1p_shadow_matrix r1p_shadow_binder_matrix;
    cl_r1p_shadow_params r1p_shadow_binder_params;
    Fvector4 r1p_shadow_near{ 0.f, 0.f, 0.f, 0.f }; // ближняя карта внутри дальней: xy*x + yz; x = 0 -- её нет
    cl_r1p_shadow_near r1p_shadow_binder_near;
    Fvector r1p_sun_dir{ 0.f, 0.f, 0.f }; // направление, с которым построена карта
    u32 r1p_shadow_frame{};
    // Неподвижное снято отдельно ($user$r1p_smap_static) и живёт несколько кадров, движущиеся ложатся поверх каждый кадр.
    struct r1p_sun_item
    {
        const IRenderable* object;
        u32 pose;
        bool baked; // стоял на месте и попал в неподвижную часть
    };
    struct r1p_sun_layer
    {
        Fvector center{ 0.f, 0.f, 0.f }; // в осях солнца (вправо, вверх, вглубь)
        float half{}; // половина стороны, м
        Fvector eye{ 0.f, 0.f, 0.f }, look{ 0.f, 0.f, 0.f }; // камера, под которую снята неподвижная часть
        u32 frame{}; // когда снята
        Fmatrix view{ Fidentity }, project{ Fidentity };
        xr_vector<r1p_sun_item> items; // по возрастанию object
        u32 top{}; // какие подвижные и в какой позе нарисованы поверх; 0 -- никаких
    };
    r1p_sun_layer r1p_sun_far, r1p_sun_close; // глубина у обеих общая: ближняя отсчитывается от центра дальней
    bool r1p_sun_live{};

    // Подвижные предметы вокруг камеры, способные бросить тень: собираются раз в кадр.
    struct r1p_caster
    {
        IRenderable* object;
        Fvector pos;
        float radius;
        u32 pose; // номер позы, от которой предмет заметно не сдвинулся; 0 -- ещё не смотрели
        bool viewer; // герой при виде от первого лица: рисуется ради одной тени
    };
    xr_vector<r1p_caster> r1p_casters;
    u32 r1p_casters_frame{};
    // Поза, с которой предмет попал в тени: сталкер у костра дышит всё время, а тень от этого не меняется.
    struct r1p_pose_ref
    {
        const IRenderVisual* visual{};
        u64 bones_visible{};
        u32 pose{}, frame{};
        xr_vector<Fvector> points; // по три на кость
    };
    xr_unordered_map<const IRenderable*, r1p_pose_ref> r1p_poses;
    u32 r1p_last_pose{};

    // R1P: тени фонаря и ближайших ламп (R1P_LightShadow.cpp)
    static constexpr u32 R1P_LIGHT_SLOTS = 11; // 0 -- фонарь, остальные -- лампы
    struct r1p_light_slot
    {
        const light* source{}; // только для сравнения: источник мог быть уже удалён
        Fmatrix matrix{ Fidentity }; // прожектор: мир -> координаты атласа
        Fvector pos{}, dir{}; // положение и направление, с которыми построена карта
        float cone{}, tn{}, z_near{}, z_far{}, range{};
        IRender_Sector::sector_id_t sector{ IRender_Sector::INVALID_SECTOR_ID };
        Fvector4 params{}, depth{}; // см. r1p_light_shadow в common.h
        u32 frame{}, moved_frame{}; // последняя перерисовка и последнее движение самого источника
        u32 pose[6]{}; // какие подвижные и в какой позе лежат в грани; 0 -- никаких, ~0 -- грань ещё не заполнена
        bool point{}, ready{};
        bool layered{}; // неподвижное вокруг лампы снято отдельно
        bool listed{}; // лампа в этом кадре даёт тень; место ушедшей хранится, пока не понадобится другой
    };
    r1p_light_slot r1p_light_slots[R1P_LIGHT_SLOTS];
    IRenderable* r1p_skip_caster{}; // не отбрасывает тень от рисуемого источника
    cl_r1p_lshadow_matrix r1p_lshadow_binder_matrix;
    cl_r1p_lshadow_params r1p_lshadow_binder_params;
    cl_r1p_lshadow_depth r1p_lshadow_binder_depth;
    cl_r1p_lshadow_pos r1p_lshadow_binder_pos;

    float r1p_wetness{ -1.f }; // влажность открытых поверхностей 0..1; -1 -- уровень только загружен
    Fvector4 r1p_wet_now{}; // см. common.h
    // Путь солнца (update_r1p_sun_path).
    Fvector4 r1p_sun_path{ 0.f, 1.f, 0.f, 0.f }; // x: насколько солнце ушло оттуда, где стояло при расчёте карт света
    Fvector4 r1p_sky_rot{ 0.f, 1.f, 0.f, 1.f }; // синус и косинус поворота двух картин неба
    float r1p_sky_glow[2]{ -1.f, -1.f }; // на каком азимуте у них солнце, градусы; меньше нуля -- нигде
    float r1p_wet_time{}; // игровое время прошлого кадра, с
    bool r1p_drips_found{}; // есть ли в ресурсах игры карта потёков
    cl_r1p_wet r1p_wet_binder;
    cl_r1p_value r1p_wet_now_binder{ r1p_wet_now };
    cl_r1p_value r1p_sun_path_binder{ r1p_sun_path };
    cl_r1p_value r1p_sky_rot_binder{ r1p_sky_rot };

    // Уровень воды: под водой луж нет. Крупная сетка на весь уровень и окно 8x8 вокруг камеры для шейдеров.
    static constexpr u32 R1P_WATER_WINDOW = 8;
    struct
    {
        xr_vector<float> level; // высота воды в клетке; -flt_max -- воды нет
        float x{}, z{}; // угол сетки
        u32 w{}, h{};
        bool built{};
    } r1p_water_map;
    // Глубина воды вокруг камеры по столкновениям уровня: мягкому берегу не нужен прошлый кадр с глубиной (R1P_Shore.cpp).
    struct r1p_shore_map
    {
        static constexpr int SIZE = 256; // клеток в стороне; адрес клетки мира -- по модулю
        static constexpr float CELL = 0.5f; // м
        struct cell
        {
            int x, z;
        };
        xr_vector<cell> owner; // чья клетка мира сейчас в точке
        xr_vector<u8> depth;
        xr_vector<cell> job; // считает рабочий поток
        xr_vector<u8> result;
        std::atomic<u32> state{}; // 0 -- свободен, 1 -- считает, 2 -- готово
        int x{ 0x7fffffff }, z{}; // клетка камеры, для которой всё заполнено
        bool ready{};
    } r1p_shore;
    xr_vector<Fbox> r1p_water_boxes; // водные поверхности уровня: мелкой воды болот в карте столкновений нет
    Fvector4 r1p_water_grid{}; // xy -- угол окна, z -- 1 / клетка, w -- есть ли в окне вода
    float r1p_water_level[R1P_WATER_WINDOW * R1P_WATER_WINDOW]{};
    cl_r1p_water_grid r1p_water_grid_binder;
    cl_r1p_water_level r1p_water_level_binder;
    cl_r1p_parallax r1p_parallax_binder;
    cl_r1p_wet_sky r1p_wet_sky_binder;

    // Отражения -- R1P_Reflection.cpp
    Fvector r1p_refl_pos{}, r1p_refl_next_pos{}; // точка съёмки готовой карты мира и снимаемой
    float r1p_refl_time{}; // когда снята готовая карта, с
    Fvector r1p_refl_prev_pos{}; // откуда снята прошлая карта: новая сменяет её плавно
    float r1p_refl_prev_part() const; // её доля сейчас, 0..1
    bool r1p_refl_blend{};
    Fmatrix r1p_ssr_matrix{ Fidentity }; // мир -> координаты прошлого кадра
    u32 r1p_refl_faces{}; // снято граней
    u32 r1p_refl_front{}; // половина атласа с готовой картой; в другой идёт съёмка
    u32 r1p_water_frame{}; // кадр, когда в списки попала вода
    bool r1p_refl_ready{}, r1p_ssr_ready{};
    bool r1p_refl_pass{}; // идёт съёмка карты мира
    Fvector4 r1p_refl_dyn[R1P_REFL_DYNAMIC]{}; // шары подвижных предметов в кадре: только их ищут отражения с экрана
    u32 r1p_refl_dyn_count{};
    bool r1p_ssr_on{}; // решение на кадр: мир рисуется в свою цель, её копия нужна следующему
    bool r1p_ao_on{}, r1p_ao_ready{}; // затенение углов: то же решение; есть ли от прошлого кадра
    cl_r1p_ao r1p_ao_binder;
    cl_r1p_refl r1p_refl_binder;
    cl_r1p_refl_pos r1p_refl_pos_binder;
    cl_r1p_refl_prev r1p_refl_prev_binder;
    cl_r1p_ssr_matrix r1p_ssr_matrix_binder;
    cl_r1p_refl_dyn r1p_refl_dyn_binder;
    // Зеркало: мир, снятый камерой, отражённой в плоскости воды
    bool r1p_mirror_on{}, r1p_mirror_pass{};
    u32 r1p_mirror_frame{}; // когда и откуда снят последний кадр
    Fvector r1p_mirror_eye{}, r1p_mirror_dir{};
    bool r1p_mirror_water{};
    float r1p_ground[R1P_GROUND_POINTS]{}; // высоты земли вокруг игрока
    u32 r1p_ground_next{};
    Fvector r1p_ground_pos{ flt_max, 0.f, 0.f };
    float r1p_mirror_level{ -flt_max }; // высота плоскости
    float r1p_mirror_dist{ 1.f }; // дальность, м
    float r1p_mirror_u{}, r1p_mirror_v{}; // доля атласа, занятая кадром зеркала
    Fmatrix r1p_mirror_matrix{ Fidentity }; // мир -> координаты в этом кадре
    cl_r1p_mirror_matrix r1p_mirror_matrix_binder;
    cl_r1p_water r1p_water_binder;

    // Лучи солнца -- R1P_SunShafts.cpp: камера, оси взгляда (вправо, вверх, вперёд), цвет
    bool r1p_shafts_on{};
    Fvector4 r1p_shafts[5]{};
    cl_r1p_value r1p_shafts_binder[5]{ cl_r1p_value(r1p_shafts[0]), cl_r1p_value(r1p_shafts[1]), cl_r1p_value(r1p_shafts[2]),
        cl_r1p_value(r1p_shafts[3]), cl_r1p_value(r1p_shafts[4]) };

    IRender_Sector::sector_id_t largest_sector_id{ IRender_Sector::INVALID_SECTOR_ID }; // «улица»: с неё идёт обход солнца
    bool r1_in_scope_view{}; // Calculate вызван для второго вида оптики

    bool m_fast_geom_loaded{};
    [[nodiscard]] bool IsFastGeomSupported() const { return m_fast_geom_loaded; }

    bool m_bMakeAsyncSS;
    bool m_bFirstFrameAfterReset; // Determines weather the frame is the first after resetting device.

private:
    // Loading / Unloading
    void LoadBuffers(CStreamReader* fs, bool alternative = false);
    void LoadVisuals(IReader* fs);
    void LoadLights(IReader* fs);
    void LoadSectors(IReader* fs);
    void LoadSWIs(CStreamReader* fs);

public:
    ShaderElement* rimp_select_sh_static(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    ShaderElement* rimp_select_sh_dynamic(dxRender_Visual* pVisual, float cdist_sq, u32 phase);
    VertexElement* getVB_Format(int id, bool alternative = false);
    VertexStagingBuffer* getVB(int id, bool alternative = false);
    IndexStagingBuffer* getIB(int id, bool alternative = false);
    FSlideWindowItem* getSWI(int id);
    IRenderVisual* model_CreatePE(LPCSTR name);
    void ApplyBlur2(FVF::TL2uv* dest, u32 size) const;
    void ApplyBlur4(FVF::TL4uv* dest, u32 w, u32 h, float k) const;
    void apply_object(CBackend& cmd_list, IRenderable* O);
    void render_r1p_sun_shadow();
    void render_r1p_light_shadows();
    void update_r1p_sun_path();
    void update_r1p_wetness();
    void update_r1p_hints() const;
    void build_r1p_water_map();
    void update_r1p_shore();
    void invalidate_r1p_shore();
    void update_r1p_water_window();
    void render_r1p_reflection_map();
    void collect_r1p_refl_dynamic();
    float find_r1p_mirror_level(bool& water, float& bottom);
    void render_r1p_mirror();
    void render_r1p_refl_world(const Fmatrix& view, Fmatrix project, Fmatrix cull, const Fvector& pos, float w, float h, bool moving,
        const ref_rt& target, const float* water);
    void copy_r1p_ssr();
    void update_r1p_sun_shafts();
    void render_r1p_sun_shafts();
    void invalidate_r1p_reflections();
    bool r1p_reflections_wanted() const;
    void r1p_refl_copy(ref_shader& shader, const ref_rt& target, float x, float y, float w, float h, const Fvector4& depth,
        const Fvector4& region);
    void gather_r1p_casters();
    u32 r1p_pose(r1p_caster& caster);
    void add_r1p_caster(const r1p_caster& caster);
    void bake_r1p_sun_items(r1p_sun_layer& layer, const Fvector& right, const Fvector& up, const Fvector& dir);
    u32 r1p_sun_moving(const r1p_sun_layer& layer, const Fvector& right, const Fvector& up, const Fvector& dir,
        const r1p_sun_layer* inner, bool add);
    void setup_r1p_light_slot(u32 index, const light& L, bool layered);
    void draw_r1p_light_faces(u32 index, u32 faces, bool fixed, bool moving, ref_rt& target, bool fresh);
    void render_r1p_light_slot(u32 index, const light& L);
    void update_r1p_light_moving(const xr_vector<std::pair<float, light*>>& lamps);
    const r1p_light_slot* r1p_current_light_slot() const;
    void invalidate_r1p_light_shadows();
    void invalidate_r1p_sun_shadow()
    {
        r1p_shadow_params.set(0.f, 0.f, 0.f, 0.f);
        for (r1p_sun_layer* layer : { &r1p_sun_far, &r1p_sun_close })
        {
            layer->items.clear();
            layer->top = 0;
        }
    }

public:
    // feature level
    virtual GenerationLevel GetGeneration() const override { return IRender::GENERATION_R1; }
    // Слой Vulkan работает по соглашениям GL (USE_OGL), как и у ступеней r2a...r4.
    virtual BackendAPI GetBackendAPI() const override { return IRender::BackendAPI::OpenGL; }
    virtual u32 get_dx_level() override { return 0x00090000; }
    virtual bool is_sun_static() override; // у «Улучшенного R1» солнце ходит (r1p_sun_path)
    // Loading / Unloading
    virtual void OnDeviceCreate(pcstr shName) override;
    virtual void create() override;
    virtual void destroy() override;
    virtual void reset_begin() override;
    virtual void reset_end() override;
    virtual void level_Load(IReader* fs) override;
    virtual void level_Unload() override;

    GLuint texture_load(pcstr fname, u32& msize, GLenum& ret_desc); // xrRenderVK/vkTexture.cpp
    virtual HRESULT shader_compile(pcstr name, IReader* fs, pcstr pFunctionName, pcstr pTarget, u32 Flags,
        void*& result) override;

    // Information
    virtual void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert) override;
    virtual LPCSTR getShaderPath() override { return "gl_r1" DELIMITER ""; }
    virtual ref_shader getShader(int id);
    virtual IRenderVisual* getVisual(int id) override;

    // Main
    void set_Object(IRenderable* O, u32 phase);
    void add_Visual(u32 context_id, IRenderable* root, IRenderVisual* V, Fmatrix& m) override; // add visual leaf (no culling performed at all)

    // wallmarks
    virtual void add_StaticWallmark(ref_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V);
    virtual void add_StaticWallmark(
        IWallMarkArray* pArray, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    virtual void add_StaticWallmark(const wm_shader& S, const Fvector& P, float s, CDB::TRI* T, Fvector* V) override;
    virtual void clear_static_wallmarks() override;
    virtual void add_SkeletonWallmark(intrusive_ptr<CSkeletonWallmark> wm);
    virtual void add_SkeletonWallmark(
        const Fmatrix* xf, CKinematics* obj, ref_shader& sh, const Fvector& start, const Fvector& dir, float size);
    virtual void add_SkeletonWallmark(const Fmatrix* xf, IKinematics* obj, IWallMarkArray* pArray, const Fvector& start,
        const Fvector& dir, float size) override;

    //
    virtual IBlender* blender_create(CLASS_ID cls);
    virtual void blender_destroy(IBlender*&);

    //
    virtual IRender_ObjectSpecific* ros_create(IRenderable* parent) override;
    virtual void ros_destroy(IRender_ObjectSpecific*&) override;

    // Particle library
    virtual CPSLibrary* ps_library() { return &PSLibrary; }
    // Lighting
    virtual IRender_Light* light_create() override;
    virtual IRender_Glow* glow_create() override;

    // Models
    virtual IRenderVisual* model_CreateParticles(LPCSTR name) override;
    virtual IRender_DetailModel* model_CreateDM(IReader* F);
    virtual IRenderVisual* model_Create(LPCSTR name, IReader* data = nullptr) override;
    virtual IRenderVisual* model_CreateChild(LPCSTR name, IReader* data) override;
    virtual IRenderVisual* model_Duplicate(IRenderVisual* V) override;
    virtual void model_Delete(IRenderVisual*& V, bool bDiscard) override;
    virtual void model_Delete(IRender_DetailModel*& F);
    virtual void model_Logging(bool bEnable) override { Models->Logging(bEnable); }
    virtual void models_Prefetch() override;
    virtual void models_Clear(bool b_complete) override;

    // Occlusion culling
    virtual bool occ_visible(vis_data& V) override;
    virtual bool occ_visible(Fbox& B) override;
    virtual bool occ_visible(sPoly& P) override;

    // Main
    void OnCameraUpdated() override;

    void Calculate() override;
    void Render() override;
    void RenderMenu() override;

    virtual void Screenshot(ScreenshotMode mode = SM_NORMAL, pcstr name = nullptr) override;
    virtual void OnFrame() override;

    void BeforeWorldRender() override; //--#SM+#-- +SecondVP+ Вызывается перед началом рендера мира и пост-эффектов
    void AfterWorldRender() override;  //--#SM+#-- +SecondVP+ Вызывается после рендера мира и перед UI
    void RenderScopeView();            // второй вид оптики (Gunslinger) в $user$scope

    void SetPostProcessParams(const SPPInfo& ppi) override;

    // Render mode
    void rmNear(CBackend& cmd_list);
    void rmFar(CBackend& cmd_list);
    void rmNormal(CBackend& cmd_list);

    // Constructor/destructor/loader
    CRender();
    virtual ~CRender();
};

extern CRender RImplementation;
} // namespace xray::render::RENDER_NAMESPACE
