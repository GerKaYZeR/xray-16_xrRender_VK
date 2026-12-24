#pragma once
// Назначения геймпада по образцу S.T.A.L.K.E.R. Enhanced Edition (Android).
//
// В EE у геймпада своя таблица: каждому действию -- до двух кнопок (bind_c, bind_sec_c), и кнопка может
// идти в паре с модификатором -- кнопкой, которую держат (controller_key_modifier_set): «aiming:cLBUMPER» --
// LB при зажатом LT. У модификатора есть список кнопок, которые при нём работают как обычно (огонь,
// перезарядка). Раскладки EE (default_controls_*.ltx) -- в gamedata порта (pad_layout_*.ltx), имена
// действий там наши.
//
// Стики не назначаются: левый -- ходьба и меню, правый -- обзор и прокрутка, как у OpenXRay.

#include "xr_level_controller.h"

#if defined(XR_PLATFORM_ANDROID)
namespace pad
{
enum Button : u8
{
    PB_A, PB_B, PB_X, PB_Y,
    PB_LBUMPER, PB_RBUMPER, PB_LTRIGGER, PB_RTRIGGER,
    PB_LSTICK, PB_RSTICK,
    PB_DPADU, PB_DPADD, PB_DPADL, PB_DPADR,
    PB_LMENU, PB_RMENU, PB_TOUCHPAD,
    PB_COUNT,
    PB_NONE = 0xff
};

ENGINE_API bool IsPadKey(int key);
ENGINE_API Button KeyToButton(int key);
ENGINE_API int ButtonToKey(Button b);
ENGINE_API pcstr ButtonName(Button b); // «cA», «cLBUMPER»
ENGINE_API Button NameToButton(pcstr name); // и синонимы PlayStation/Switch (cCROSS, cR2, cZL...)

ENGINE_API int EffectiveIcons(); // 1 Xbox, 2 PS4, 3 PS5, 4 Switch
ENGINE_API void TextureId(Button b, string64& out); // «xbox1_controller_a» (ui\textures_descr)
ENGINE_API void DisplayName(Button b, string64& out); // для подсказок: «PB_A», «Крестик», «LB»
ENGINE_API void BindDisplay(EGameActions action, int slot, string128& out); // «LT + LB»

ENGINE_API EGameActions Lookup(int key, EKeyContext context);
ENGINE_API int ActionKey(EGameActions action); // кнопка основного назначения (для подсказок), иначе 0
// Назначение действия: «cA», «aiming:cLBUMPER» или «» (нет).
ENGINE_API void BindString(EGameActions action, int slot, string64& out);
ENGINE_API bool SetBind(EGameActions action, int slot, pcstr bind);
ENGINE_API void ClearAll();
ENGINE_API bool LoadLayout(pcstr layout); // pad_layout_<layout>.ltx из конфигов игры

// Нажатия и отпускания -- до разбора действия (xr_input.cpp): модификатор запоминается при нажатии, и
// отпускание даёт то же действие, что нажатие, даже если модификатор отпущен раньше.
// true -- событие поглощено (идёт назначение кнопки).
ENGINE_API bool OnPress(int key);
ENGINE_API bool ReleaseBegin(int key); // до разбора отпускания
ENGINE_API void ReleaseEnd(int key); // после
ENGINE_API bool IsSwallowed(int key);

// Последняя нажатая кнопка с модификатором -- для экрана назначения («нажмите кнопку»).
ENGINE_API void CaptureStart();
ENGINE_API bool CaptureResult(string64& out);
ENGINE_API void CaptureCancel();
ENGINE_API bool IsCapturing();

void RegisterCommands();
} // namespace pad
#endif
