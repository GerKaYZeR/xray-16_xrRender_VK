#pragma once

enum
{
    AF_GODMODE = (1 << 0),
    AF_NO_CLIP = (1 << 1),
    AF_UNLIMITEDAMMO = (1 << 3),
    AF_RUN_BACKWARD = (1 << 4),
    AF_AUTOPICKUP = (1 << 5),
    AF_PSP = (1 << 6),
    AF_DYNAMIC_MUSIC = (1 << 7),
    AF_GODMODE_RT = (1 << 8),
    AF_IMPORTANT_SAVE = (1 << 9),
    AF_CROUCH_TOGGLE = (1 << 10),
    AF_MULTI_ITEM_PICKUP = (1 << 11),
    AF_LOADING_STAGES = (1 << 12),
    AF_ALWAYS_USE_ATTITUDE_SENSORS = (1 << 13), // or only when zooming if false
    AF_USE_TRACERS = (1 << 14),
    AF_INFINITY_RUN = (1 << 15),       // g_infinityrun: выносливость не тратится (моды «Повелитель Зоны»)
    AF_UNLIMITED_CARRY = (1 << 16),    // g_unlimitedcarryweight: вес не ограничен
    AF_INFINITY_MONEY = (1 << 17),     // g_infinitymoney: деньги игрока не уменьшаются
    AF_NO_SATIETY = (1 << 18),         // g_nosatiety: голода нет
    AF_NO_WEAPON_WEAR = (1 << 19),     // g_noweaponcondition: оружие игрока не изнашивается
    AF_NO_OUTFIT_WEAR = (1 << 20)      // g_nooutfitcondition: костюм и шлем игрока не изнашиваются
};

extern Flags32 psActorFlags;
extern BOOL GodMode();

extern float psLookIntensityMin;
extern float psLookIntensityMax;
extern float psLookIntensityStep;

extern float g_pad_cursor_speed; // единиц интерфейса в секунду при полном наклоне стика
extern float psCursorIntensityMin;
extern float psCursorIntensityMax;
extern float psCursorIntensityStep;

extern int psActorSleepTime;
