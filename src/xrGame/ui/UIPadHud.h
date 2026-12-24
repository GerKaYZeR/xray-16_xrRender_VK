#pragma once
// Интерфейс игры с геймпада по образцу S.T.A.L.K.E.R. Enhanced Edition (Android):
//  - строка подсказок внизу меню («A Выбрать  B Назад»), своя у инвентаря, КПК, разговора, окон сообщений;
//  - на HUD -- крестовина быстрого доступа с предметами четырёх быстрых слотов (maingame_c_16.xml у EE).
// Рисуется, только пока играют с геймпада.

#if defined(XR_PLATFORM_ANDROID)
class CUIDialogWnd;

void PadLegendDraw(CUIDialogWnd* top);
void PadHudDraw();
#endif
