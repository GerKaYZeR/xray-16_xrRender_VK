#pragma once

// Рендер умеет второй вид оптики (пока только r1): без него прицел остаётся прежним -- оверлей и приближение кадра.
inline bool g_scope_view_supported = false;
// Рендер R1 умеет тени от фонаря игрока (renderer_vk_r1p): фонарь тогда смещён от глаз, как в R2.
inline bool g_torch_shadow_supported = false;
// Рендер R1 освещает мир теми же источниками, что R2 (renderer_vk_r1p): лампы «только для R2» и свет костров.
inline bool g_r1_world_lights = false;

// Хранилище внешних шейдерных параметров, которые читаются в Blender_Recorder_StandartBinding.cpp
class ShadersExternalData //--#SM+#--
{
public:
    Fmatrix m_script_params; // Матрица, значения которой доступны из Lua
    Fvector4 hud_params;     // [zoom_rotate_factor, secondVP_zoom_factor, NULL, NULL] - Параметры худа оружия
    Fvector4 m_blender_mode; // x\y = [0 - default, 1 - night vision, 2 - thermo vision, ... см. common.h] - Режимы рендеринга
                             // x - основной вьюпорт, y - второй вьюпорт, z = ?, w = [0 - идёт рендер обычного объекта, 1 - идёт рендер детальных объектов (трава, мусор)]

    // Второй вид оптики (Gunslinger, линза с увеличенным миром): значения ставит оружие каждый кадр
    // (GsUpdateScopeView), мир во второй цель рисует рендер (BeforeWorldRender), линза читает цель $user$scope.
    bool scope_active = false;     // нужно ли рисовать вид в этом кадре
    float scope_fov = 10.f;        // вертикальный угол обзора вида, градусы
    float scope_brightness = 1.f;  // яркость сетки/ночного прицела
    Fvector4 lense_params{ 1.f, 1.f, 0.003f, 1.f };   // x -- поправка пропорций, y -- макс. прозрачность, z -- аберрация, w -- прозрачность
    Fvector4 zoom_deviation{ 0.f, 0.f, 1.f, 0.f };    // x, y -- смещение картинки, z -- яркость сетки (0..1)

    ShadersExternalData()
    {
        m_script_params = Fmatrix();
        hud_params.set(0.f, 0.f, 0.f, 0.f);
        m_blender_mode.set(0.f, 0.f, 0.f, 0.f);
    }
};
