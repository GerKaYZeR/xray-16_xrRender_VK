#include "StdAfx.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/AndroidOverride.h"
#endif
#include "HUDManager.h"
#include "HUDTarget.h"
#include "Actor.h"
#include "xrEngine/IGame_Level.h"
#include "xrEngine/xr_input.h"
#include "GamePersistent.h"
#include "MainMenu.h"
#include "Grenade.h"
#include "Spectator.h"
#include "Car.h"
#include "UIGameCustom.h"
#include "xrUICore/Cursor/UICursor.h"
#include "game_cl_base.h"
#ifdef DEBUG
#include "PHDebug.h"
#endif

// Без уровня (главное меню, титры из меню) интерфейса игры нет: HUD() разыменовывал пустой уровень --
// вылет «Титры» в Тени Чернобыля (13.10). Вызывающие и так проверяют результат на nullptr.
extern CUIGameCustom* CurrentGameUI()
{
    if (!g_pGameLevel || !Level().pHUD)
        return nullptr;
    return HUD().GetGameUI();
}

//--------------------------------------------------------------------
CHUDManager::CHUDManager() : m_pHUDTarget(xr_new<CHUDTarget>()) {}
//--------------------------------------------------------------------
CHUDManager::~CHUDManager()
{
    OnDisconnected();

    if (pUIGame)
        pUIGame->UnLoad();

    xr_delete(pUIGame);
    xr_delete(m_pHUDTarget);
}

//--------------------------------------------------------------------
void CHUDManager::OnFrame()
{
    ZoneScoped;

    if (!psHUD_Flags.is(HUD_DRAW_RT2))
        return;

    if (!b_online)
        return;

    if (pUIGame)
        pUIGame->OnFrame();

    m_pHUDTarget->CursorOnFrame();
}
//--------------------------------------------------------------------

void CHUDManager::Render_First(u32 context_id)
{
    ZoneScoped;

    if (!psHUD_Flags.is(HUD_WEAPON | HUD_WEAPON_RT | HUD_WEAPON_RT2 | HUD_DRAW_RT2))
        return;
    if (0 == pUIGame)
        return;
    IGameObject* O = g_pGameLevel->CurrentViewEntity();
    if (0 == O)
        return;
    CActor* A = smart_cast<CActor*>(O);
    if (!A || !A->HUDview())
        return;

    // On R1 render only shadow
    // On R2+ render everything
    {
        const auto root = O->H_Root();
        ScopeLock lock{ &render_lock };
        root->renderable_Invisible(GEnv.Render->GenerationIsR1());
        O->renderable_Render(context_id, root);
        root->renderable_Invisible(false);
    }
}

bool need_render_hud()
{
    if (Device.IsAnselActive)
        return false;

    IGameObject* O = g_pGameLevel ? g_pGameLevel->CurrentViewEntity() : NULL;
    if (0 == O)
        return false;

    CActor* A = smart_cast<CActor*>(O);
    if (A && (!A->HUDview() || !A->g_Alive()))
        return false;

    if (smart_cast<CCar*>(O) || smart_cast<CSpectator*>(O))
        return false;

#if defined(XR_PLATFORM_ANDROID)
    // Сцена в одиночной игре (сценарий выключил ввод или спрятал индикаторы):
    // оружия в руках не видно, даже если мод его туда положил (решение
    // пользователя 28.09, «Повелитель Зоны»).
    {
        extern bool g_bDisableAllInput;
        CUIGameCustom* ui = CurrentGameUI();
        // Индикаторы прячут и окна (инвентарь, КПК, разговор) -- это не сцена.
        if (IsGameTypeSingle() &&
            (g_bDisableAllInput || (ui && !ui->GameIndicatorsShown() && !ui->TopInputReceiver())))
            return false;
    }
#endif

    return true;
}

void CHUDManager::Render_Last(u32 context_id)
{
    ZoneScoped;

    if (!psHUD_Flags.is(HUD_WEAPON | HUD_WEAPON_RT | HUD_WEAPON_RT2 | HUD_DRAW_RT2))
        return;
    if (0 == pUIGame)
        return;

    if (!need_render_hud())
        return;

    IGameObject* O = g_pGameLevel->CurrentViewEntity();
    // hud itself
    {
        const auto root = O->H_Root();
        ScopeLock lock{ &render_lock };
        root->renderable_HUD(true);
        O->OnHUDDraw(context_id, this, root);
        root->renderable_HUD(false);
    }
}

#include "player_hud.h"
bool CHUDManager::RenderActiveItemUIQuery()
{
    if (!psHUD_Flags.is(HUD_DRAW_RT2))
        return false;

    if (!psHUD_Flags.is(HUD_WEAPON | HUD_WEAPON_RT | HUD_WEAPON_RT2))
        return false;

    if (!need_render_hud())
        return false;

    return (g_player_hud && g_player_hud->render_item_ui_query());
}

void CHUDManager::RenderActiveItemUI()
{
    if (!psHUD_Flags.is(HUD_DRAW_RT2))
        return;

    g_player_hud->render_item_ui();
}

#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
#include "ui/UIInventoryUtilities.h"
#include "Inventory.h"
#include "xrUICore/XML/UITextureMaster.h"
#include "xrEngine/touch_ui_xform.h"
#include "ui/UIMainIngameWnd.h"
#include "ui/UIPadHud.h"
#include "ui/UIXmlInit.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/ScrollBar/UIScrollBar.h"

namespace
{
// Колесо выбора оружия: картинка и значки предметов.
//
// Drawn from here rather than from the touch layer, because a textured quad
// only comes out inside the interface pass -- the crosshair is drawn the same
// way, a few lines below. The touch layer keeps the geometry and the hit test;
// this only paints what it describes.
// Создаём при первом обращении, а не при загрузке библиотеки.
//
// The constructor of ui_shader asks the render factory for an object, and
// while a shared library's static constructors are running there is no factory
// yet: the process dies inside dlopen, before main() is reached, and the only
// sign of it is the launcher starting over and over. The touch layer learned
// this the same way.
ui_shader* g_touch_wheel_sh = nullptr;
// Знак «убрать оружие» для левого сектора. Отдельным файлом его в данных нет
// -- разметка колеса слоту -1 иконки не даёт вовсе, -- поэтому он вырезан из
// атласа снаряжения Enhanced Edition и положен рядом с игровыми данными.
ui_shader* g_touch_holster_sh = nullptr;
// Болт в Clear Sky сетки инвентаря не имеет вовсе -- его никогда не носят в
// рюкзаке, -- поэтому значок для него взят из атласа Enhanced Edition и
// положен отдельным файлом.
ui_shader* g_touch_bolt_sh = nullptr;
// Ручка стика и кольцо вокруг неё -- только пока стик держат.
ui_shader* g_touch_stick_sh = nullptr;
ui_shader* g_touch_joystick_ring_sh = nullptr;

// Три состояния круглой кнопки: обычная, под пальцем, горит постоянно.
// Одни и те же три текстуры -- под всеми кнопками разом, а не по одной на
// кнопку: разница между ними только в том, что на них сверху.
// Кнопка рисуется всегда одной подложкой; нажатие (жёлтое кольцо) и
// включённое состояние (зелёное) -- поверх неё, а не вместо.
ui_shader* g_touch_btn_normal_sh = nullptr;
ui_shader* g_touch_btn_pressed_sh = nullptr;
ui_shader* g_touch_btn_active_sh = nullptr;

// Значок поверх кнопки -- какой именно, знает TouchIconFor() ниже.
// Один на все патроны сразу: фактическая картинка выбирается по значению
// перечисления, а не по кнопке, -- патрон вообще не кнопка, это то, что
// сейчас ставит на "ОГОНЬ" сама игра.
enum class TouchIcon : u8
{
    None,
    Jump, CrouchHalf, CrouchLow, Inventory, LeanLeft, LeanRight, Aim, SwitchWeapon,
    Torch, NightVision, Launcher, Drop, Sprint,
    Ammo545, Ammo762x54, Ammo9x18, Ammo9x19, Ammo9x39, Ammo1270,
    Knife, Binoculars, Bolt,
    GrenadeF1, GrenadeRGD5, GrenadeOG7V, GrenadeVOG25, GrenadeVOG25R, GrenadeM203,
    Talk, Use, Key,
    GearUp, GearDown, Camera, FireMode, AmmoType,
    Pda, QuickSave, Chat, ChatTeam, Buy, Scores, Skin, Team, Vote, Radio,
    Attack,
    Radio2, VoteYes, VoteNo, Admin,
    Artefact,
    Pause, Exit, Console, Load, View1, View2, View3,
    AimThrow,
    Sleep,
    FireModeNext, FireModePrev,
    Medkit, Bandage, Antirad, Food, Reload, Tasks,
    Screenshot,
    ZoomIn, ZoomOut,
    Trackpad,
    Count
};

// Имя текстуры на каждый значок, в том же порядке, что и TouchIcon.
constexpr pcstr kTouchIconFile[size_t(TouchIcon::Count)] =
{
    nullptr,
    "ui_touch_ic_jump", "ui_touch_ic_crouch", "ui_touch_ic_crouch_low", "ui_touch_ic_inventory",
    "ui_touch_ic_lean_l", "ui_touch_ic_lean_r", "ui_touch_ic_aim", "ui_touch_ic_wheel",
    "ui_touch_ic_torch", "ui_touch_ic_nightvision", "ui_touch_ic_launcher", "ui_touch_ic_drop",
    "ui_touch_ic_sprint",
    "ui_touch_ammo_545", "ui_touch_ammo_762x54", "ui_touch_ammo_9x18", "ui_touch_ammo_9x19",
    "ui_touch_ammo_9x39", "ui_touch_ammo_12x70",
    "ui_touch_ic_knife", "ui_touch_ic_binoculars", "ui_touch_ic_bolt",
    "ui_touch_gr_f1", "ui_touch_gr_rgd5", "ui_touch_gr_og7v",
    "ui_touch_gr_vog25", "ui_touch_gr_vog25r", "ui_touch_gr_m203",
    "ui_touch_ic_talk", "ui_touch_ic_use", "ui_touch_ic_key",
    "ui_touch_ic_gear_up", "ui_touch_ic_gear_down", "ui_touch_ic_camera",
    "ui_touch_ic_firemode", "ui_touch_ic_ammo_type",
    "ui_touch_ic_pda", "ui_touch_ic_quicksave", "ui_touch_ic_chat", "ui_touch_ic_chat_team",
    "ui_touch_ic_buy", "ui_touch_ic_scores", "ui_touch_ic_skin", "ui_touch_ic_team",
    "ui_touch_ic_vote", "ui_touch_ic_radio",
    "ui_touch_ic_attack",
    "ui_touch_ic_radio2", "ui_touch_ic_vote_yes", "ui_touch_ic_vote_no", "ui_touch_ic_admin",
    "ui_touch_ic_artefact",
    "ui_touch_ic_pause", "ui_touch_ic_exit", "ui_touch_ic_console", "ui_touch_ic_load",
    "ui_touch_ic_view1", "ui_touch_ic_view2", "ui_touch_ic_view3",
    "ui_touch_ic_aim_throw",
    "ui_touch_ic_sleep",
    "ui_touch_ic_firemode_next", "ui_touch_ic_firemode_prev",
    "ui_touch_ic_medkit", "ui_touch_ic_bandage", "ui_touch_ic_antirad", "ui_touch_ic_food", "ui_touch_ic_reload",
    "ui_touch_ic_tasks",
    "ui_touch_ic_screenshot", "ui_touch_ic_zoom_in", "ui_touch_ic_zoom_out",
    "ui_touch_ic_trackpad",
};

ui_shader* g_touch_icon_sh[size_t(TouchIcon::Count)] = {};

// Создаём по требованию: до первого показа знак может вообще не
// понадобиться, а таскать все девятнадцать текстур заранее незачем.
ui_shader* GetTouchIcon(TouchIcon kind)
{
    if (kind == TouchIcon::None)
        return nullptr;

    ui_shader*& sh = g_touch_icon_sh[size_t(kind)];
    if (!sh)
    {
        sh = xr_new<ui_shader>();
        string64 tex;
        xr_sprintf(tex, "ui" DELIMITER "%s", kTouchIconFile[size_t(kind)]);
        (*sh)->create("hud" DELIMITER "default", tex);
    }
    return sh;
}

// Что в руках, значком: на кнопке «Огонь» и в центре кнопки «Прицеливание» при бросаемом.
TouchIcon TouchIconFromHands()
{
        switch (pInput->TouchGetFireIcon())
        {
        case CInput::TouchFireIcon::C545:
        case CInput::TouchFireIcon::C556:    return TouchIcon::Ammo545;
        case CInput::TouchFireIcon::C762x54: return TouchIcon::Ammo762x54;
        case CInput::TouchFireIcon::C9x18:   return TouchIcon::Ammo9x18;
        case CInput::TouchFireIcon::C9x19:   return TouchIcon::Ammo9x19;
        case CInput::TouchFireIcon::C9x39:   return TouchIcon::Ammo9x39;
        case CInput::TouchFireIcon::C1270:   return TouchIcon::Ammo1270;
        case CInput::TouchFireIcon::Knife:        return TouchIcon::Knife;
        case CInput::TouchFireIcon::Binoculars:   return TouchIcon::Binoculars;
        case CInput::TouchFireIcon::Bolt:         return TouchIcon::Bolt;
        case CInput::TouchFireIcon::GrenadeF1:    return TouchIcon::GrenadeF1;
        case CInput::TouchFireIcon::GrenadeRGD5:  return TouchIcon::GrenadeRGD5;
        case CInput::TouchFireIcon::GrenadeOG7V:  return TouchIcon::GrenadeOG7V;
        case CInput::TouchFireIcon::GrenadeVOG25:  return TouchIcon::GrenadeVOG25;
        case CInput::TouchFireIcon::GrenadeVOG25R: return TouchIcon::GrenadeVOG25R;
        case CInput::TouchFireIcon::GrenadeM203:   return TouchIcon::GrenadeM203;
        // Пустые руки (и редактор раскладки, открытый без оружия) -- патрон
        // 5.45: кнопка без картинки выглядит как пустая заготовка.
        default:                             return TouchIcon::Ammo545;
        }
}

// Какой значок лечь на кнопку. То, что сейчас в руках, -- отдельно: оно
// относится не к кнопке, а к предмету, и одна и та же кнопка "ОГОНЬ"
// показывает то патрон, то нож, то гранату, смотря что взято.
TouchIcon TouchIconFor(const CInput::TouchButton& b)
{
    if (b.action == kWPN_FIRE)
        return TouchIconFromHands();

    // Кнопка, открывающая колесо -- своя картинка независимо от действия,
    // которое за ней числится (оно всё равно не нажимается, см.
    // TouchFingerDown: opens_wheel коротким замыканием уходит в переключение
    // колеса раньше, чем до действия дойдёт очередь).
    if (b.opens_wheel)
        return TouchIcon::SwitchWeapon;

    // Передачи и камера машины -- в колесе, на тех же действиях, что и пешие
    // кнопки (kCROUCH -- приседание), поэтому отдельно. Ключ зажигания в
    // верхнем ряду колеса -- тоже машинный, без него здесь он был без значка.
    if (b.vehicle && (b.wheel_only || b.added))
    {
        switch (b.action)
        {
        case kENGINE: return TouchIcon::Key;
        case kACCEL:  return TouchIcon::GearUp;
        case kCROUCH: return TouchIcon::GearDown;
        case kCAM_1:  return TouchIcon::Camera;
        default:      return TouchIcon::None;
        }
    }

    switch (b.action)
    {
    // В редакторе раскладки говорить не с кем -- там рука.
    case kUSE:
    {
        const auto use = pInput->TouchGetUseIcon();
        return use == CInput::TouchUseIcon::Talk ? TouchIcon::Talk
            : use == CInput::TouchUseIcon::Sleep ? TouchIcon::Sleep : TouchIcon::Use;
    }
    case kENGINE:    return TouchIcon::Key;
    case kJUMP:      return TouchIcon::Jump;
    case kSPRINT_TOGGLE: return TouchIcon::Sprint;
    case kWPN_ZOOM_INC:  return b.command ? TouchIcon::ZoomIn : TouchIcon::None;
    case kWPN_ZOOM_DEC:  return b.command ? TouchIcon::ZoomOut : TouchIcon::None;
    case kCROUCH:    return (b.low_hold || pInput->TouchCrouchDepth() >= 2) ? TouchIcon::CrouchLow : TouchIcon::CrouchHalf;
    case kINVENTORY: return TouchIcon::Inventory;
    case kL_LOOKOUT: return TouchIcon::LeanLeft;
    case kR_LOOKOUT: return TouchIcon::LeanRight;
    // Бросаемое (граната, болт) берётся на замах -- своя картинка вместо прицела.
    case kWPN_ZOOM:  return pInput->TouchHandsKnife() ? TouchIcon::Knife :
                           pInput->TouchHandsThrowable() ? TouchIcon::AimThrow : TouchIcon::Aim;
    case kTORCH:        return TouchIcon::Torch;
    case kNIGHT_VISION: return TouchIcon::NightVision;
    case kWPN_FUNC:     return TouchIcon::Launcher;
    case kDROP:          return TouchIcon::Drop;
    // Подпись под кнопкой в игре не видна (кнопка рисуется поверх неё),
    // поэтому значок нужен каждой. Колесо (тоже kWPN_NEXT) отсечено выше.
    case kWPN_FIREMODE_NEXT: return b.added ? TouchIcon::FireModeNext : TouchIcon::FireMode; // встроенная в колесе -- общий значок
    case kWPN_NEXT:          return TouchIcon::AmmoType;
    case kWPN_RELOAD:        return TouchIcon::Reload;
    case kUSE_MEDKIT:        return TouchIcon::Medkit;
    case kUSE_BANDAGE:       return TouchIcon::Bandage;
    case kCUSTOM14:          return TouchIcon::Antirad;
    case kCUSTOM15:          return TouchIcon::Food;
    // Шаблоны «Добавить кнопки»: КПК, быстрое сохранение, сетевая игра.
    case kACTIVE_JOBS:    return TouchIcon::Pda;
    case kQUICK_SAVE:     return TouchIcon::QuickSave;
    case kCHAT:           return TouchIcon::Chat;
    case kCHAT_TEAM:      return TouchIcon::ChatTeam;
    case kBUY:            return TouchIcon::Buy;
    case kSCORES:         return b.caption && !xr_strcmp(b.caption, "ui_touch_btn_tasks") ? TouchIcon::Tasks : TouchIcon::Scores;
    case kSKIN:           return TouchIcon::Skin;
    case kTEAM:           return TouchIcon::Team;
    case kVOTE_BEGIN:     return TouchIcon::Vote;
    case kSPEECH_MENU_0:  return TouchIcon::Radio;
    case kALIFE_CMD:      return TouchIcon::Attack;
    case kSPEECH_MENU_1:  return TouchIcon::Radio2;
    case kVOTEYES:        return TouchIcon::VoteYes;
    case kVOTENO:         return TouchIcon::VoteNo;
    case kSHOW_ADMIN_MENU: return TouchIcon::Admin;
    case kARTEFACT:        return TouchIcon::Artefact;
    case kPAUSE:           return TouchIcon::Pause;
    case kQUIT:            return TouchIcon::Exit;
    case kCONSOLE:         return TouchIcon::Console;
    case kQUICK_LOAD:      return TouchIcon::Load;
    case kNEXT_SLOT:       return TouchIcon::SwitchWeapon;
    case kPREV_SLOT:       return TouchIcon::SwitchWeapon;
    case kWPN_FIREMODE_PREV: return b.added ? TouchIcon::FireModePrev : TouchIcon::FireMode;
    case kSCREENSHOT:      return TouchIcon::Screenshot;
    case kCAM_1:           return TouchIcon::View1;
    case kCAM_2:           return TouchIcon::View2;
    case kCAM_3:           return TouchIcon::View3;
    default: return TouchIcon::None;
    }
}

// Значки действий модов: по имени действия, создаются по требованию.
ui_shader* GetTouchModIcon(EGameActions action)
{
    static xr_map<u32, ui_shader*> cache;
    const auto it = cache.find(u32(action));
    if (it != cache.end())
        return it->second;
    ui_shader* sh = xr_new<ui_shader>();
    string64 tex;
    xr_sprintf(tex, "ui" DELIMITER "ui_touch_ic_mod_%s", IdToActionName(action));
    (*sh)->create("hud" DELIMITER "default", tex);
    cache[u32(action)] = sh;
    return sh;
}

// Перекраска кнопок: при включённом touch_button_color_on подложка, кольцо и ручка стика, а также колесо оружия берут серые
// текстуры *_gray и умножаются на цвет из оттенка/насыщенности/яркости (touch_button_hue/sat/val).
// Цвет игрока, наложенный на цвет вершины c (серая текстура * цвет). Колесо оружия красится им же целиком.
static u32 TouchTintColor(u32 c)
{
    if (!g_touch_button_color_on)
        return c;
    const float h = std::clamp(g_touch_button_hue, 0.f, 1.f) * 6.f;
    const float sat = std::clamp(g_touch_button_sat, 0.f, 1.f);
    const float val = std::clamp(g_touch_button_val, 0.f, 1.f);
    const float k = std::fabs(std::fmod(h, 2.f) - 1.f); // 1 - |h mod 2 - 1|
    const float x = 1.f - k;
    float r = 0.f, g = 0.f, b = 0.f;
    switch (int(h) % 6)
    {
    case 0: r = 1.f; g = x; break;
    case 1: r = x; g = 1.f; break;
    case 2: g = 1.f; b = x; break;
    case 3: g = x; b = 1.f; break;
    case 4: r = x; b = 1.f; break;
    default: r = 1.f; b = x; break;
    }
    r = (1.f - sat + sat * r) * val;
    g = (1.f - sat + sat * g) * val;
    b = (1.f - sat + sat * b) * val;
    return color_rgba(u32(r * float(color_get_R(c))), u32(g * float(color_get_G(c))), u32(b * float(color_get_B(c))),
        color_get_A(c));
}

static u32 TouchStyleTint(const ui_shader* sh, u32 c)
{
    if (sh != g_touch_btn_normal_sh && sh != g_touch_stick_sh && sh != g_touch_joystick_ring_sh)
        return c;
    return TouchTintColor(c);
}

// Один прямоугольник с текстурой, по центру и стороне.
void TouchQuad(ui_shader& sh, float cx, float cy, float w, float h, u32 c)
{
    c = TouchStyleTint(&sh, c);
    const float l = cx - w * 0.5f, r = cx + w * 0.5f;
    const float t = cy - h * 0.5f, b = cy + h * 0.5f;

    GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, UI().m_currentPointType);
    GEnv.UIRender->PushPoint(l, b, 0, c, 0.f, 1.f);
    GEnv.UIRender->PushPoint(l, t, 0, c, 0.f, 0.f);
    GEnv.UIRender->PushPoint(r, b, 0, c, 1.f, 1.f);
    GEnv.UIRender->PushPoint(r, b, 0, c, 1.f, 1.f);
    GEnv.UIRender->PushPoint(l, t, 0, c, 0.f, 0.f);
    GEnv.UIRender->PushPoint(r, t, 0, c, 1.f, 0.f);
    GEnv.UIRender->SetShader(*sh);
    GEnv.UIRender->FlushPrimitive();
}

// Стиль кнопок (touch_button_style): текстуры лежат в ui\touch_styles\<стиль>\. Смена стиля в настройках
// сбрасывает все шейдеры сенсорного интерфейса, и со следующего кадра он рисуется новыми текстурами.
// Пустой стиль -- прежние файлы ui_touch_btn_*.
static string64 g_touch_style_loaded = "";

// Остались стили: Стандартный, Минимализм, Ультраминимализм и камуфляжи. Прежние (группировки, учёные)
// убраны -- цвет игрок выбирает сам; сохранённый в user.ltx убранный стиль заменяется стандартным.
static bool TouchStyleKnown(pcstr s)
{
    static const pcstr ids[] = { "standard", "minimalism", "ultraminimalism", "duty_camo", "freedom_camo",
        "monolith_camo", "mercenary_camo", "military_camo", "clear_sky_camo" };
    for (pcstr id : ids)
        if (xr_strcmp(s, id) == 0)
            return true;
    return false;
}

static int g_touch_color_loaded = 0;
static int g_touch_nobg_loaded = 0;

static void TouchStyleSync()
{
    if (g_touch_button_style[0] && !TouchStyleKnown(g_touch_button_style))
        xr_strcpy(g_touch_button_style, "standard");
    if (xr_strcmp(g_touch_style_loaded, g_touch_button_style) == 0 && g_touch_color_loaded == g_touch_button_color_on &&
        g_touch_nobg_loaded == g_touch_button_nobg)
        return;
    xr_strcpy(g_touch_style_loaded, g_touch_button_style);
    g_touch_color_loaded = g_touch_button_color_on;
    g_touch_nobg_loaded = g_touch_button_nobg;
    xr_delete(g_touch_btn_normal_sh);
    xr_delete(g_touch_btn_pressed_sh);
    xr_delete(g_touch_btn_active_sh);
    xr_delete(g_touch_stick_sh);
    xr_delete(g_touch_joystick_ring_sh);
    xr_delete(g_touch_wheel_sh);
}

static void TouchStyleTexture(pstr out, size_t size, pcstr part, pcstr legacy)
{
    // Кнопки без фона: вместо обычной подложки -- кольцо мёртвой зоны стика (оно же красится, если цвет включён).
    if (g_touch_button_nobg && xr_strcmp(part, "btn_normal") == 0)
    {
        part = "stick_ring";
        legacy = "ui_touch_joystick_ring";
    }
    if (g_touch_button_style[0])
    {
        // Перекраска: серые версии подложки и кольца (btn_normal_gray, stick_ring_gray).
        const bool gray = g_touch_button_color_on && (xr_strcmp(part, "btn_normal") == 0 || xr_strcmp(part, "stick_ring") == 0 || xr_strcmp(part, "wheel") == 0);
        xr_sprintf(out, size, "ui" DELIMITER "touch_styles" DELIMITER "%s" DELIMITER "%s%s", g_touch_button_style, part,
            gray ? "_gray" : "");
    }
    else
        xr_sprintf(out, size, "ui" DELIMITER "%s", legacy);
}

void TouchEnsureButtonShaders()
{
    TouchStyleSync();
    const auto make = [](ui_shader*& sh, pcstr part, pcstr legacy)
    {
        if (sh)
            return;
        string256 texture;
        TouchStyleTexture(texture, sizeof(texture), part, legacy);
        sh = xr_new<ui_shader>();
        (*sh)->create("hud" DELIMITER "default", texture);
    };
    make(g_touch_btn_normal_sh, "btn_normal", "ui_touch_btn_normal");
    make(g_touch_btn_pressed_sh, "btn_pressed", "ui_touch_btn_pressed");
    make(g_touch_btn_active_sh, "btn_active", "ui_touch_btn_active");
}

// Круглые кнопки: подложка по состоянию плюс значок действия сверху.
// Пока палец на кнопке -- она оранжевая, что бы ни включала; зелёной
// становится только после того, как палец убран и включённое осталось.
void TouchDrawStickRing(const Fvector2& centre, const Fvector2& knob_at, float radius, float alpha, bool selected);

void TouchDrawButtons(bool editor = false, bool menu = false)
{
    if (!pInput || !GEnv.UIRender)
        return;
    // Редактор раскладки рисует кнопки из меню (TouchDrawEditor), поверх него;
    // из уровня под меню -- второй раз не нужно.
    if (pInput->TouchEditMode() != editor)
        return;
    // Из главного меню (menu) рисуются только «свои клавиши» с «Показывать в главном меню».
    if (menu)
    {
        if (!pInput->TouchIsPrimary() || !pInput->TouchMenuButtons())
            return;
    }
    else if (!editor && (!pInput->TouchIsPrimary() || !(pInput->TouchControlsVisible() || pInput->TouchTalkButtons())))
        return;

    TouchEnsureButtonShaders();

    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const u32 c = color_rgba(255, 255, 255, 255);
    const u32 now = Device.dwTimeContinual;
    // Отпускание кнопки для игры отложено (TOUCH_STREAM_GRACE), а картинка
    // идёт за пальцем сразу -- с запасом на палец, который поток касаний
    // роняет и тут же возвращает.
    constexpr u32 held_slack = 40;

    const auto& buttons = pInput->TouchButtons();
    for (size_t i = 0; i < buttons.size(); ++i)
    {
        const auto& b = buttons[i];
        if (!pInput->TouchButtonVisible(b))
            continue;

        const float cx = b.x * w;
        const float cy = b.y * h;
        const float d = b.radius * h * 2.f;

        const bool held = b.pressed && (!b.releasePending || now - b.releaseTime < held_slack);
        // В редакторе выбранная кнопка -- как нажатая.
        const bool selected = editor && int(i) == pInput->TouchEditSelected();
        const u32 tint = subst_alpha(c, u32(255.f * pInput->TouchButtonAlpha(b)));

        TouchQuad(*g_touch_btn_normal_sh, cx, cy, d, d, tint);
        if (b.latched)
            TouchQuad(*g_touch_btn_active_sh, cx, cy, d, d, tint);
        if (held || selected)
            TouchQuad(*g_touch_btn_pressed_sh, cx, cy, d, d, tint);

        // Значки нарисованы на том же холсте, что и подложка.
        if (ui_shader* icon = GetTouchIcon(TouchIconFor(b)))
            TouchQuad(*icon, cx, cy, d, d, tint);
        // Действие мода: значок ui_touch_ic_mod_<действие>.dds (нет -- подпись, её рисует TouchDrawModLabel).
        if (b.mod && !b.mod_text)
            if (ui_shader* icon = GetTouchModIcon(b.action))
                TouchQuad(*icon, cx, cy, d, d, tint);
        // Бросаемое в руках: в центре кнопки замаха -- сам предмет (граната, болт).
        if (b.action == kWPN_ZOOM && !b.opens_wheel && pInput->TouchHandsThrowable())
            if (ui_shader* item = GetTouchIcon(TouchIconFromHands()))
                TouchQuad(*item, cx, cy, d * 0.42f, d * 0.42f, tint);
    }
    // Подписи «своих клавиш» -- поверх кругов.
    if (!editor)
        pInput->TouchDrawCustomLabels();
}

// Стик виден, только пока его держат: кольцо, ручка и площадка бега над ним
// (оранжевая, когда палец до неё дошёл). Отпустили -- стика нет; бежим сами --
// на его месте зелёная кнопка бега.
void TouchDrawStick()
{
    if (!pInput || !GEnv.UIRender || !pInput->TouchIsPrimary())
        return;

    Fvector2 centre, position;
    float radius = 0.f;
    const bool held = pInput->TouchStick(centre, position, radius);
    // В рюкзаке прочий интерфейс скрыт, но стик под пальцем, площадка бега и
    // кнопка автобега остаются: на ходу рюкзак открывают, не останавливаясь.
    const bool inventory = pInput->TouchInventoryOpen();
    if (!held && !pInput->TouchControlsVisible() && !(inventory && pInput->TouchAutoRun()))
        return;

    TouchEnsureButtonShaders();
    // Площадка и кнопка бега -- той же прозрачности, что и стик.
    const u32 c = color_rgba(255, 255, 255, u32(iFloor(255.f * pInput->TouchStickAlpha() + 0.5f)));

    if (held)
        TouchDrawStickRing(centre, position, radius, pInput->TouchStickAlpha(), false);
    else if (pInput->TouchStickAlwaysVisible())
    {
        // Кольцо остаётся и при автобеге: стик виден всегда -- значит всегда.
        // «Показывать всегда»: стик стоит на своём месте и без пальца.
        Fvector2 rest;
        float rest_radius;
        pInput->TouchStickRest(rest, rest_radius);
        TouchDrawStickRing(rest, rest, rest_radius, pInput->TouchStickAlpha(), false);
    }

    if (!pInput->TouchControlsVisible() && !inventory)
        return;

    ui_shader* sprint_icon = GetTouchIcon(TouchIcon::Sprint);
    if (!sprint_icon)
        return;

    // 0.42 и 0.13 -- TOUCH_SPRINT_PAD и TOUCH_STICK_RADIUS из
    // xr_input_touch.cpp: там по ним считается, где включается бег.
    if (held)
    {
        const Fvector2 pad = pInput->TouchSprintPad();
        const float side = 2.f * 0.42f * radius;
        TouchQuad(*g_touch_btn_normal_sh, pad.x, pad.y, side, side, c);
        if (pInput->TouchSprintReached())
            TouchQuad(*g_touch_btn_pressed_sh, pad.x, pad.y, side, side, c);
        TouchQuad(*sprint_icon, pad.x, pad.y, side, side, c);
    }
    else if (pInput->TouchAutoRun())
    {
        // Стик виден -- кнопка бега в его середине; скрыт -- где отпустили палец.
        Fvector2 at = pInput->TouchStickLastPos();
        if (pInput->TouchStickAlwaysVisible())
        {
            float rest_radius;
            pInput->TouchStickRest(at, rest_radius);
        }
        const float side = 2.f * 0.42f * 0.13f * float(Device.dwHeight);
        TouchQuad(*g_touch_btn_normal_sh, at.x, at.y, side, side, c);
        TouchQuad(*g_touch_btn_active_sh, at.x, at.y, side, side, c);
        TouchQuad(*sprint_icon, at.x, at.y, side, side, c);
    }
}

// «Тачпад» в меню (menu, его рисует CMainMenu), в КПК и окнах инвентаря: зелёное кольцо -- курсор водят свайпами, без кольца -- касание.
void TouchDrawPadButton(bool menu)
{
    if (!pInput || !GEnv.UIRender || !pInput->TouchPadButtonVisible() || pInput->TouchPadButtonInMenu() != menu)
        return;
    TouchEnsureButtonShaders();
    float radius;
    const Fvector2 at = pInput->TouchPadButtonPos(radius);
    const float d = radius * 2.f;
    const u32 c = color_rgba(255, 255, 255, 255);
    TouchQuad(*g_touch_btn_normal_sh, at.x, at.y, d, d, c);
    if (g_touch_cursor_mode == 1)
        TouchQuad(*g_touch_btn_active_sh, at.x, at.y, d, d, c);
    if (pInput->TouchPadButtonPressed())
        TouchQuad(*g_touch_btn_pressed_sh, at.x, at.y, d, d, c);
    if (ui_shader* icon = GetTouchIcon(TouchIcon::Trackpad))
        TouchQuad(*icon, at.x, at.y, d, d, c);
}

// Количество в быстром слоте -- как у предмета в инвентаре (cell_item_text в
// actor_menu_item.xml): подложка ui_item_count_back 29x16 единиц интерфейса в
// левом верхнем углу иконки, шрифт letterica16, подпись «x5». Размер -- в
// единицах интерфейса (как в рюкзаке), а не долях иконки: у аптечки
// плашка раньше растягивалась вместе с картинкой (решение пользователя 30.09).
static void TouchDrawItemCount(float l, float t, u32 count, bool raised)
{
    static ui_shader* back = nullptr;
    static Frect back_rect{};
    static Fvector2 back_size{};
    if (!back)
    {
        back = xr_new<ui_shader>();
        TEX_INFO info;
        if (CUITextureMaster::FindItem("ui_item_count_back", info))
        {
            (*back)->create("hud" DELIMITER "default", info.file.c_str());
            back_rect = info.rect;
            (*back)->GetBaseTextureResolution(back_size);
        }
    }
    CGameFont* font = UI().Font().pFontLetterica16Russian;

    // Единица интерфейса в пикселях: окно 1024x768, по высоте.
    const float s = float(Device.dwHeight) / UI_BASE_HEIGHT;
    // У всех -- в углу иконки, как в рюкзаке. Выше и левее угла плашку ставили у аптечек Чистого неба
    // (там аптечка занимала две клетки, и плашка закрывала её целиком); в Зове Припяти аптечка --
    // одна клетка, и особого места ей не нужно (решение пользователя 7.10).
    (void)raised;
    const float x = l + 1.f * s;
    const float y = t + 1.f * s;
    const float w = 29.f * s, h = 16.f * s;
    if (back_size.x > 0.f && back_size.y > 0.f)
    {
        const u32 c = color_rgba(255, 255, 255, 200);
        const float u0 = back_rect.x1 / back_size.x, u1 = back_rect.x2 / back_size.x;
        const float v0 = back_rect.y1 / back_size.y, v1 = back_rect.y2 / back_size.y;
        GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, UI().m_currentPointType);
        GEnv.UIRender->PushPoint(x, y + h, 0, c, u0, v1);
        GEnv.UIRender->PushPoint(x, y, 0, c, u0, v0);
        GEnv.UIRender->PushPoint(x + w, y + h, 0, c, u1, v1);
        GEnv.UIRender->PushPoint(x + w, y + h, 0, c, u1, v1);
        GEnv.UIRender->PushPoint(x, y, 0, c, u0, v0);
        GEnv.UIRender->PushPoint(x + w, y, 0, c, u1, v0);
        GEnv.UIRender->SetShader(**back);
        GEnv.UIRender->FlushPrimitive();
    }

    font->SetColor(color_rgba(255, 255, 255, 255));
    font->SetAligment(CGameFont::alCenter);
    font->Out(x + w * 0.5f, y + (h - font->CurrentHeight_()) * 0.5f, "x%u", count);
    font->OnRender();
}

// Быстрые слоты вокруг колеса «Снаряжения»: подложка кнопки, иконка предмета
// из общей текстуры снаряжения, количество -- как в инвентаре. Нет предмета --
// иконка полупрозрачная и без числа.
void TouchDrawQuickSlots()
{
    if (!pInput || !GEnv.UIRender || !pInput->TouchIsPrimary() || !pInput->TouchQuickSlotsVisible())
        return;
    CActor* actor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!actor)
        return;

    TouchEnsureButtonShaders();
    ui_shader& icons = const_cast<ui_shader&>(InventoryUtilities::GetEquipmentIconsShader());
    Fvector2 ts;
    if (!icons->GetBaseTextureResolution(ts) || ts.x <= 0.f || ts.y <= 0.f)
        return;

    const u32 base_alpha = u32(iFloor(255.f * std::clamp(g_touch_alpha, 0.f, 1.f) + 0.5f));

    for (int q = 0; q < CInput::TOUCH_QUICK_SLOTS; ++q)
    {
        Fvector2 c;
        float r;
        pInput->TouchQuickSlot(q, c, r);
        TouchQuad(*g_touch_btn_normal_sh, c.x, c.y, r * 2.f, r * 2.f, color_rgba(255, 255, 255, base_alpha));

        pcstr section = ACTOR_DEFS::g_quick_use_slots[q];
        if (!section[0] || !pSettings->section_exist(section) || !pSettings->line_exist(section, "inv_grid_x"))
            continue;
        const u32 count = actor->inventory().dwfGetSameItemCount(section, true);

        Frect rect;
        rect.x1 = pSettings->r_float(section, "inv_grid_x") * INV_GRID_WIDTH;
        rect.y1 = pSettings->r_float(section, "inv_grid_y") * INV_GRID_HEIGHT;
        rect.x2 = rect.x1 + pSettings->r_float(section, "inv_grid_width") * INV_GRID_WIDTH;
        rect.y2 = rect.y1 + pSettings->r_float(section, "inv_grid_height") * INV_GRID_HEIGHT;

        // Иконка вписана в круг кнопки с запасом, пропорции -- как в инвентаре.
        // Раньше (1.25 радиуса) выходила крупнее значков остальных кнопок.
        const float box = r * 0.9f;
        const float k = _min(box / rect.width(), box / rect.height());
        const float w = rect.width() * k, h = rect.height() * k;
        const float l = c.x - w * 0.5f, rr = c.x + w * 0.5f, t = c.y - h * 0.5f, b = c.y + h * 0.5f;
        const u32 tint = count ? color_rgba(255, 255, 255, 255) : color_rgba(255, 255, 255, 90);
        const float u0 = rect.x1 / ts.x, u1 = rect.x2 / ts.x, v0 = rect.y1 / ts.y, v1 = rect.y2 / ts.y;

        GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, UI().m_currentPointType);
        GEnv.UIRender->PushPoint(l, b, 0, tint, u0, v1);
        GEnv.UIRender->PushPoint(l, t, 0, tint, u0, v0);
        GEnv.UIRender->PushPoint(rr, b, 0, tint, u1, v1);
        GEnv.UIRender->PushPoint(rr, b, 0, tint, u1, v1);
        GEnv.UIRender->PushPoint(l, t, 0, tint, u0, v0);
        GEnv.UIRender->PushPoint(rr, t, 0, tint, u1, v0);
        GEnv.UIRender->SetShader(*icons);
        GEnv.UIRender->FlushPrimitive();

        if (count)
            TouchDrawItemCount(l, t, count, strstr(section, "medkit") != nullptr);
    }
}

void TouchDrawWheel()
{
    // Взялись за клавиатуру -- колесо уходит вместе с остальными кнопками.
    if (!pInput || !pInput->TouchWheelOpen() || !(pInput->TouchIsPrimary() || pInput->PadWheelIsOpen()) ||
        !GEnv.UIRender)
        return;
    // При зажатом «Списке игроков» кольцо закрывало таблицу.
    if (pInput->TouchScoresHeld())
        return;

    TouchStyleSync();
    if (!g_touch_wheel_sh)
    {
        string256 tex;
        TouchStyleTexture(tex, sizeof(tex), "wheel", "ui_weapon_wheel");
        g_touch_wheel_sh = xr_new<ui_shader>();
        (*g_touch_wheel_sh)->create("hud" DELIMITER "default", tex);
    }

    const float h = float(Device.dwHeight);
    const float cx = float(Device.dwWidth) * 0.5f;
    const float cy = h * 0.5f;
    const float outer = pInput->TouchWheelOuter();
    const float inner = pInput->TouchWheelInner();

    // Атлас колеса (стили кнопок): четверти (0,0) обычная, (1,0) оранжевая -- под пальцем, (0,1) голубая -- в руках,
    // (1,1) обе. В каждой -- один клин, центр кольца лежит ниже картинки. Размеры сняты с самого атласа, в долях
    // стороны четверти: центр (0.5; 1.342), внешняя дуга на радиусе 1.158, внутренняя на 0.59, боковые стороны
    // клина расходятся на ±25.4° от вертикали. Это шире сектора в 45°, и клином-прямоугольником соседи
    // слипались -- пропасти между секторами пропадали. Поэтому сектор рисуется веером полос, повёрнутых так, чтобы
    // клин занял 45° минус зазор (0.035 рад, как в разметке Enhanced Edition, sector_gap_angle); дуги остаются дугами.
    constexpr float art_cx = 0.5f, art_cy = 1.342f;
    constexpr float art_r_edge = 1.158f;               // внешняя кромка клина
    constexpr float art_r0 = 0.585f, art_r1 = 1.162f;  // полоса, которую рисуем (с запасом на сглаживание краёв)
    constexpr float art_psi = 25.4f * PI / 180.f;      // половина угла клина в атласе
    constexpr float sector_angle = PI_MUL_2 / 8.f;
    constexpr float gap_angle = 0.035f;
    constexpr float psi_scale = (sector_angle - gap_angle) * 0.5f / art_psi;
    const float quad = outer / art_r_edge;
    constexpr int seg_a = 12, seg_r = 2;

    const int focused = pInput->TouchWheelSector();
    const u32 equipped = pInput->TouchWheelEquipped();

    GEnv.UIRender->StartPrimitive(6 * seg_a * seg_r * 8, IUIRender::ptTriList, UI().m_currentPointType);
    for (int k = 0; k < 8; ++k)
    {
        const float a = PI_MUL_2 * float(k) / 8.f;
        // Наружу и влево -- в экранных координатах, где y растёт вниз.
        const Fvector2 u{ _cos(a), -_sin(a) };
        const Fvector2 v{ -_sin(a), -_cos(a) };

        const bool f = (k == focused);
        const bool e = (equipped & (1u << k)) != 0;
        const float au0 = f ? 0.5f : 0.0f;
        const float av0 = e ? 0.5f : 0.0f;

        struct Vtx { float x, y, tu, tv; };
        const auto P = [&](int ia, int ir)
        {
            const float psi = art_psi * (2.f * float(ia) / float(seg_a) - 1.f);
            const float rho = art_r0 + (art_r1 - art_r0) * float(ir) / float(seg_r);
            const float tx = art_cx + rho * _sin(psi);
            const float ty = art_cy - rho * _cos(psi);
            const float rs = rho * quad;
            const float ps = psi * psi_scale;
            const float du = rs * _cos(ps), dv = -rs * _sin(ps);
            return Vtx{ cx + u.x * du + v.x * dv, cy + u.y * du + v.y * dv, au0 + 0.5f * tx, av0 + 0.5f * ty };
        };
        const u32 c = TouchTintColor(color_rgba(255, 255, 255, 235));
        const auto push = [&](const Vtx& p) { GEnv.UIRender->PushPoint(p.x, p.y, 0, c, p.tu, p.tv); };
        for (int ia = 0; ia < seg_a; ++ia)
            for (int ir = 0; ir < seg_r; ++ir)
            {
                const Vtx lt = P(ia, ir + 1), rt = P(ia + 1, ir + 1), rb = P(ia + 1, ir), lb = P(ia, ir);
                push(lt); push(rt); push(rb);
                push(lt); push(rb); push(lb);
            }
    }
    GEnv.UIRender->SetShader(**g_touch_wheel_sh);
    GEnv.UIRender->FlushPrimitive();

    // Значки предметов -- из общего атласа инвентаря, по одному на сектор.
    const ui_shader& icons = InventoryUtilities::GetEquipmentIconsShader();
    Fvector2 atlas{};
    if (!icons->GetBaseTextureResolution(atlas) || atlas.x <= 0.f || atlas.y <= 0.f)
        return;

    const float mid = (inner + outer) * 0.5f;
    // Значок обязан помещаться в свой сектор: по ширине -- в хорду на этом
    // радиусе, по высоте -- в кольцо. Длинный автомат иначе вылезал за края
    // и налезал на соседей.
    const float box_w = 2.f * mid * _sin(PI / 8.f) * 0.62f;
    const float box_h = (outer - inner) * 0.42f;

    GEnv.UIRender->StartPrimitive(6 * 8, IUIRender::ptTriList, UI().m_currentPointType);
    for (int k = 0; k < 8; ++k)
    {
        // Пятый сектор -- болт, у него своя текстура ниже. Атласный значок
        // там рисовать нельзя: он остаётся лежать позади неё.
        if (k == 5)
            continue;

        const auto& icon = pInput->TouchWheelIconAt(k);
        if (!icon.present || icon.px.width() <= 0.f || icon.px.height() <= 0.f)
            continue;

        const float a = PI_MUL_2 * float(k) / 8.f;
        const float ix = cx + _cos(a) * mid;
        const float iy = cy - _sin(a) * mid;

        // Вписываем по меньшему из двух отношений -- пропорции сохраняются.
        const float scale = _min(box_w / icon.px.width(), box_h / icon.px.height());
        const float iw = icon.px.width() * scale;
        const float ih = icon.px.height() * scale;

        const float u0 = icon.px.x1 / atlas.x, v0 = icon.px.y1 / atlas.y;
        const float u1 = icon.px.x2 / atlas.x, v1 = icon.px.y2 / atlas.y;
        const float l = ix - iw * 0.5f, r = ix + iw * 0.5f;
        const float t = iy - ih * 0.5f, b = iy + ih * 0.5f;
        const u32 c = color_rgba(255, 255, 255, 245);

        GEnv.UIRender->PushPoint(l, b, 0, c, u0, v1);
        GEnv.UIRender->PushPoint(l, t, 0, c, u0, v0);
        GEnv.UIRender->PushPoint(r, b, 0, c, u1, v1);
        GEnv.UIRender->PushPoint(r, b, 0, c, u1, v1);
        GEnv.UIRender->PushPoint(l, t, 0, c, u0, v0);
        GEnv.UIRender->PushPoint(r, t, 0, c, u1, v0);
    }
    GEnv.UIRender->SetShader(*icons);
    GEnv.UIRender->FlushPrimitive();

    // Болт -- всегда своей текстурой.
    //
    // Its section carries no inventory grid worth using, and whatever the
    // atlas holds at the coordinates it does carry is not a bolt. Drawing the
    // file we cut for it is the only way the sector shows the right thing.
    // В сетевой игре болта нет вовсе -- сектор пуст (решение пользователя 4.10).
    if (IsGameTypeSingle())
    {
        if (!g_touch_bolt_sh)
        {
            g_touch_bolt_sh = xr_new<ui_shader>();
            (*g_touch_bolt_sh)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_wheel_bolt");
        }

        const float a = PI_MUL_2 * 5.f / 8.f;
        const float side = _min(box_w, box_h) * 1.1f;
        TouchQuad(*g_touch_bolt_sh, cx + _cos(a) * mid, cy - _sin(a) * mid,
            side, side, color_rgba(255, 255, 255, 245));
    }

    // Знак «убрать оружие» в левом секторе -- своей текстурой.
    {
        if (!g_touch_holster_sh)
        {
            g_touch_holster_sh = xr_new<ui_shader>();
            (*g_touch_holster_sh)->create("hud" DELIMITER "default",
                "ui" DELIMITER "ui_wheel_holster");
        }

        const float side = _min(box_w, box_h) * 1.15f;
        const float hx = cx + _cos(PI) * mid;
        const float hy = cy - _sin(PI) * mid;
        const float l = hx - side * 0.5f, r = hx + side * 0.5f;
        const float t = hy - side * 0.5f, b = hy + side * 0.5f;
        const u32 c = color_rgba(235, 240, 245, 235);

        GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, UI().m_currentPointType);
        GEnv.UIRender->PushPoint(l, b, 0, c, 0.f, 1.f);
        GEnv.UIRender->PushPoint(l, t, 0, c, 0.f, 0.f);
        GEnv.UIRender->PushPoint(r, b, 0, c, 1.f, 1.f);
        GEnv.UIRender->PushPoint(r, b, 0, c, 1.f, 1.f);
        GEnv.UIRender->PushPoint(l, t, 0, c, 0.f, 0.f);
        GEnv.UIRender->PushPoint(r, t, 0, c, 1.f, 0.f);
        GEnv.UIRender->SetShader(**g_touch_holster_sh);
        GEnv.UIRender->FlushPrimitive();
    }
}
void TouchDrawStickRing(const Fvector2& centre, const Fvector2& knob_at, float radius, float alpha, bool selected)
{
    TouchStyleSync();
    // Кольцо стика -- «граница мёртвой зоны» стиля, ручка -- подложка кнопки того же стиля.
    if (!g_touch_joystick_ring_sh)
    {
        string256 tex;
        TouchStyleTexture(tex, sizeof(tex), "stick_ring", "ui_touch_joystick_ring");
        g_touch_joystick_ring_sh = xr_new<ui_shader>();
        (*g_touch_joystick_ring_sh)->create("hud" DELIMITER "default", tex);
    }
    if (!g_touch_stick_sh)
    {
        string256 tex;
        TouchStyleTexture(tex, sizeof(tex), "btn_normal", "ui_touch_stick");
        g_touch_stick_sh = xr_new<ui_shader>();
        (*g_touch_stick_sh)->create("hud" DELIMITER "default", tex);
    }
    const float ring = radius * 2.f;
    if (selected)
        TouchQuad(*g_touch_btn_pressed_sh, centre.x, centre.y, ring * 1.05f, ring * 1.05f,
            color_rgba(255, 255, 255, u32(160.f * alpha)));
    TouchQuad(*g_touch_joystick_ring_sh, centre.x, centre.y, ring, ring, color_rgba(255, 255, 255, u32(210.f * alpha)));
    const float knob = radius * 0.78f;
    TouchQuad(*g_touch_stick_sh, knob_at.x, knob_at.y, knob, knob, color_rgba(255, 255, 255, u32(225.f * alpha)));
}

} // namespace

// Миникарта и худ справа внизу в редакторе раскладки. При загруженной игре --
// настоящие; из главного меню игры нет, и вместо них заглушки из тех же xml
// (фон миникарты с компасом, подложка худа): размер и прозрачность видно и
// там. Рисуются с теми же размером и прозрачностью, что в игре.
static void TouchDrawEditorPanels()
{
    CUIGameCustom* ui = g_pGameLevel ? CurrentGameUI() : nullptr;
    if (ui && ui->UIMainIngameWnd)
    {
        ui->UIMainIngameWnd->DrawZoneMap();
        ui->UIMainIngameWnd->DrawHudStates();
        return;
    }

    static CUIStatic* map = nullptr;
    static CUIWindow* hud = nullptr;
    static CUIStatic* hud_back = nullptr;
    if (!map)
    {
        CUIXml zone;
        zone.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "zone_map.xml");
        map = xr_new<CUIStatic>("touch_map_preview");
        CUIXmlInit::InitStatic(zone, "minimap:background", 0, map);
        auto* compass = xr_new<CUIStatic>("touch_map_preview_compass");
        CUIXmlInit::InitStatic(zone, "minimap:compass", 0, compass);
        compass->SetAutoDelete(true);
        map->AttachChild(compass);
        // Call of Pripyat gives the minimap in shares of the screen height
        // (zone_map.xml: background 0.30, centred on level_frame at 0.15);
        // CUIZoneMap converts them, so the preview does the same.
        if (map->GetHeight() <= 1.f)
        {
            CUIStatic frame("touch_map_preview_frame");
            CUIXmlInit::InitStatic(zone, "minimap:level_frame", 0, &frame);
            const float kx = UI().get_current_kx();
            const float h = map->GetHeight() * UI_BASE_HEIGHT;
            map->SetWndSize(Fvector2().set(h * kx, h));
            map->SetWndPos(Fvector2().set(frame.GetWndPos().x, frame.GetWndPos().y).mul(UI_BASE_HEIGHT));
            compass->SetWndPos(Fvector2().set(compass->GetWndPos()).mul(map->GetWndSize()));
        }

        CUIXml game;
        game.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "maingame.xml");
        hud = xr_new<CUIWindow>("touch_hud_preview");
        CUIXmlInit::InitWindow(game, "hud_states", 0, hud);
        hud_back = xr_new<CUIStatic>("touch_hud_preview_back");
        CUIXmlInit::InitStatic(game, "hud_states:back", 0, hud_back);
        hud_back->SetAutoDelete(true);
        hud->AttachChild(hud_back);
    }
    if (g_touch_map_alpha > 0.f)
    {
        const TouchUiXformScope xform(0.f, 0.f, std::clamp(g_touch_map_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX), g_touch_map_alpha);
        TouchUiSqueezeMap();
        map->Draw();
    }
    if (g_touch_hud_alpha > 0.f)
    {
        float ax, ay, ty;
        const float up = TouchHudUpT();
        TouchHudPlace(up, ax, ay, ty);
        // Lifted by the top of the panel (as CUIHudStatesWnd::TouchLayout):
        // Clear Sky's window is the panel, Call of Pripyat's covers the screen.
        static const Fvector2 base = hud->GetWndPos();
        const float top = base.y + hud_back->GetWndPos().y;
        g_touch_hud_top_ui = top;
        TouchHudPlace(up, ax, ay, ty);
        hud->SetWndPos(Fvector2().set(base.x, base.y - top * up));
        const TouchUiXformScope xform(ax, ay, std::clamp(g_touch_hud_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX), g_touch_hud_alpha);
        TouchUiSqueezeHud();
        hud->Draw();
    }
}

// Серая сетка редактора: квадраты высота/TOUCH_GRID_ROWS; плавно появляется, пока кнопку или зону держат пальцем,
// и плавно гаснет после отпускания. Время -- Device.dwTimeContinual (идёт и в меню, и при паузе).
static void TouchDrawGrid()
{
    constexpr float fade_s = 0.18f;
    static float a = 0.f;
    static u32 last = 0;
    const u32 now = Device.dwTimeContinual;
    const float dt = last ? std::min(float(now - last) * 0.001f, 0.1f) : 0.f;
    last = now;
    const bool on = pInput && pInput->TouchEditGrabbed();
    a = std::clamp(a + (on ? dt : -dt) / fade_s, 0.f, 1.f);
    if (a <= 0.f || !GEnv.UIRender)
        return;

    static ui_shader* solid = nullptr;
    if (!solid)
    {
        solid = xr_new<ui_shader>();
        (*solid)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_bottom_background");
    }
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const float cell = h / float(TOUCH_GRID_ROWS);
    const float t = std::max(2.f, h / 270.f); // толщина линии в пикселях (вдвое толще прежней)
    const auto line = [&](float l, float tp, float r, float b, u32 alpha)
    {
        const u32 c = color_rgba(215, 215, 215, u32(float(alpha) * a)); // светло-серый
        GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, UI().m_currentPointType);
        GEnv.UIRender->PushPoint(l, b, 0, c, 0.5f, 0.f);
        GEnv.UIRender->PushPoint(l, tp, 0, c, 0.5f, 0.f);
        GEnv.UIRender->PushPoint(r, b, 0, c, 0.5f, 0.f);
        GEnv.UIRender->PushPoint(r, b, 0, c, 0.5f, 0.f);
        GEnv.UIRender->PushPoint(l, tp, 0, c, 0.5f, 0.f);
        GEnv.UIRender->PushPoint(r, tp, 0, c, 0.5f, 0.f);
        GEnv.UIRender->SetShader(**solid);
        GEnv.UIRender->FlushPrimitive();
    };
    int i = 0;
    for (float x = 0.f; x <= w + 0.5f; x += cell, ++i)
        line(x - t * 0.5f, 0.f, x + t * 0.5f, h, i % 5 ? 100 : 170);
    i = 0;
    for (float y = 0.f; y <= h + 0.5f; y += cell, ++i)
        line(0.f, y - t * 0.5f, w, y + t * 0.5f, i % 5 ? 100 : 170);
    // Рамка экрана -- границы, куда кнопку не пустят.
    line(0.f, 0.f, w, t * 2.f, 220);
    line(0.f, h - t * 2.f, w, h, 220);
    line(0.f, 0.f, t * 2.f, h, 220);
    line(w - t * 2.f, 0.f, w, h, 220);
}

// «Тачпад» в меню игры (CMainMenu).
void TouchDrawMenuPadButton()
{
    TouchDrawPadButton(true);
}

// Кнопки поверх меню, пока открыт редактор раскладки (MainMenu.cpp).
void TouchDrawEditor()
{
    TouchDrawGrid();
    TouchDrawButtons(true);
    TouchDrawButtons(false, true);
    if (!pInput || !GEnv.UIRender || !pInput->TouchEditMode())
        return;

    TouchEnsureButtonShaders();

    // Зона стика: касание в ней ставит стик, за неё зону и двигают.
    // Рамка зоны стика -- прежняя, от стиля не зависит (стиль меняет кольцо и ручку самого стика).
    static ui_shader* zone = nullptr;
    if (!zone)
    {
        zone = xr_new<ui_shader>();
        (*zone)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_touch_stick_zone");
    }
    const Frect z = pInput->TouchStickZone();
    TouchQuad(*zone, z.left + z.width() * 0.5f, z.top + z.height() * 0.5f, z.width(), z.height(),
        pInput->TouchStickSelected() ? color_rgba(255, 220, 120, 255) : color_rgba(255, 255, 255, 90));
    // Выбрана -- на углах и серединах сторон ручки: за них зону тянут.
    if (pInput->TouchStickSelected())
    {
        const float side = 0.045f * float(Device.dwHeight);
        const float xs[3] = { z.left, (z.left + z.right) * 0.5f, z.right };
        const float ys[3] = { z.top, (z.top + z.bottom) * 0.5f, z.bottom };
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j)
                if (i != 1 || j != 1)
                    TouchQuad(*g_touch_btn_active_sh, xs[i], ys[j], side, side, color_rgba(255, 255, 255, 255));
    }

    // Миникарта и худ: сами окна, рамка (выбраны -- жёлтая) и ручки на
    // свободных сторонах, за которые тянут размер.
    TouchDrawEditorPanels();
    for (const bool is_map : { true, false })
    {
        const bool sel = is_map ? pInput->TouchMapSelected() : pInput->TouchHudSelected();
        // Рамка -- по тому, что нарисовано и отвечает на касание (окно, суженное точками): сужают окно -- вместе с
        // картинкой сужается и жёлтая рамка, отдельной голубой зоны больше нет (решение пользователя 24.10).
        const Frect r = is_map ? pInput->TouchMapRect() : pInput->TouchHudRect();
        TouchQuad(*zone, r.left + r.width() * 0.5f, r.top + r.height() * 0.5f, r.width(), r.height(),
            sel ? color_rgba(255, 220, 120, 255) : color_rgba(255, 255, 255, 90));
        if (!sel)
            continue;
        // Все ручки одинаковые, на жёлтой рамке: точки сужения (на углах) и ручки размера (на сторонах и в углу).
        const float side = 0.045f * float(Device.dwHeight);
        const u32 c = color_rgba(255, 255, 255, 255);
        for (int which = 0; which < 2; ++which)
        {
            const Fvector2 p = pInput->TouchZonePoint(is_map, which);
            TouchQuad(*g_touch_btn_active_sh, p.x, p.y, side, side, c);
        }
        const float mx = (r.left + r.right) * 0.5f, my = (r.top + r.bottom) * 0.5f;
        const float ex = is_map ? r.right : r.left;
        const float ey = (is_map || TouchHudUpT() > 0.5f) ? r.bottom : r.top; // худ вверху -- ручка снизу
        TouchQuad(*g_touch_btn_active_sh, ex, my, side, side, c);
        TouchQuad(*g_touch_btn_active_sh, mx, ey, side, side, c);
        TouchQuad(*g_touch_btn_active_sh, ex, ey, side, side, c);
    }

    // Счётчик FPS (если включён): рамка, за которую его берут пальцем и ставят куда угодно.
    if (psDeviceFlags.test(rsShowFPS))
    {
        const Frect f = TouchFpsRect();
        TouchQuad(*zone, (f.left + f.right) * 0.5f, (f.top + f.bottom) * 0.5f, f.width(), f.height(),
            pInput->TouchFpsDragging() ? color_rgba(255, 220, 120, 255) : color_rgba(255, 255, 255, 120));
    }

    // Стик -- на месте покоя, посреди зоны: его можно выбрать и настроить.
    Fvector2 rest;
    float radius;
    pInput->TouchStickRest(rest, radius);
    // Прозрачный до нуля стик в редакторе всё же обозначен -- его надо найти.
    TouchDrawStickRing(rest, rest, radius, std::max(pInput->TouchStickAlpha(), 0.2f), pInput->TouchStickSelected());

    // Меню «Добавить кнопки».
    if (!pInput->TouchAddMenuOpen())
        return;
    static ui_shader* back = nullptr;
    if (!back)
    {
        back = xr_new<ui_shader>();
        (*back)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_bottom_background");
    }
    const Frect menu = pInput->TouchAddMenuRect();
    // Картинка меню растягивалась -- подложка теперь ровная тёмная, как у
    // панели редактора: цвет чёрный, от текстуры берётся только непрозрачность.
    // Нижний край картинки плавно уходит в прозрачность -- тянем подложку за
    // край экрана, чтобы подписи нижнего ряда лежали на плотной части.
    const float back_bottom = menu.bottom + 0.22f * float(Device.dwHeight);
    TouchQuad(*back, menu.left + menu.width() * 0.5f, (menu.top + back_bottom) * 0.5f, menu.width(),
        back_bottom - menu.top, color_rgba(0, 0, 0, 235));
    // Кнопки при листании заходят под край (ножницы по области списка), а не пропадают.
    const float sx = UI_BASE_WIDTH / float(Device.dwWidth), sy = UI_BASE_HEIGHT / float(Device.dwHeight);
    const float area_top_px = menu.top + 0.14f * menu.height();
    const float area_bottom_px = menu.bottom + 0.05f * float(Device.dwHeight);
    Frect scissor;
    scissor.set(menu.left * sx, area_top_px * sy, menu.right * sx, area_bottom_px * sy);
    UI().PushScissor(scissor);
    for (size_t k = 0; k < pInput->TouchTemplateCount(); ++k)
    {
        Fvector2 c;
        float r;
        pInput->TouchAddMenuCell(k, c, r);
        if (c.y + r < area_top_px - 2.f || c.y - r > area_bottom_px)
            continue;
        const auto& t = pInput->TouchTemplate(k);
        const u32 tint = color_rgba(255, 255, 255, 255);
        TouchQuad(*g_touch_btn_normal_sh, c.x, c.y, r * 2.f, r * 2.f, tint);
        if (ui_shader* icon = GetTouchIcon(TouchIconFor(t)))
            TouchQuad(*icon, c.x, c.y, r * 2.f, r * 2.f, tint);
    }
    UI().PopScissor();

    // Полоса прокрутки -- настоящая из игры (CUIScrollBar, scroll_bar.xml); шаблонов больше, чем влезает.
    float view = 1.f;
    const float share = pInput->TouchAddMenuScrollShare(view);
    if (share >= 0.f)
    {
        static CUIScrollBar* bar = nullptr;
        static float bar_len = 0.f;
        const float track_h = (menu.bottom - area_top_px) * sy;
        if (!bar || fabsf(bar_len - track_h) > 0.5f)
        {
            xr_delete(bar);
            bar = xr_new<CUIScrollBar>();
            bar->InitScrollBar(Fvector2().set(0.f, 0.f), track_h, false);
            bar_len = track_h;
        }
        const Frect bar_px = pInput->TouchAddMenuBarRect();
        bar->SetWndPos(Fvector2().set(bar_px.left * sx, area_top_px * sy));
        const int total = 1000;
        bar->SetRange(0, total);
        bar->SetPageSize(int(float(total) * view));
        bar->SetScrollPos(int(share * float(total) * (1.f - view)));
        bar->Update();
        bar->Draw();
    }
}
#endif

extern ENGINE_API bool bShowPauseString;
//отрисовка элементов интерфейса
void CHUDManager::RenderUI()
{
    ZoneScoped;

    if (!psHUD_Flags.is(HUD_DRAW_RT2))
        return;

    if (!b_online)
        return;

    if (true /*|| psHUD_Flags.is(HUD_DRAW | HUD_DRAW_RT)*/)
    {
        HitMarker.Render();
        if (pUIGame)
            pUIGame->Render();

        UI().RenderFont();
    }

    m_pHUDTarget->Render();

#if defined(XR_PLATFORM_ANDROID)
    TouchDrawButtons();
    TouchDrawStick();
    TouchDrawWheel();
    TouchDrawQuickSlots();
    TouchDrawPadButton(false);
    PadHudDraw();
#endif

#if defined(XR_PLATFORM_ANDROID)
    // Под редактором кнопок кадр игры -- только фон, «Пауза» на нём лишняя.
    if (Device.Paused() && bShowPauseString && !g_touch_edit)
#else
    if (Device.Paused() && bShowPauseString)
#endif
    {
        CGameFont* pFont = UI().Font().pFontGraffiti50Russian;
        pFont->SetColor(0x80FF0000);
        LPCSTR _str = StringTable().translate("st_game_paused").c_str();

        Fvector2 _pos;
        _pos.set(UI_BASE_WIDTH / 2.0f, UI_BASE_HEIGHT / 2.0f);
        UI().ClientToScreenScaled(_pos);
        pFont->SetAligment(CGameFont::alCenter);
        pFont->Out(_pos.x, _pos.y, _str);
        pFont->OnRender();
    }
}

void CHUDManager::OnEvent(EVENT E, u64 P1, u64 P2) {}
collide::rq_result& CHUDManager::GetCurrentRayQuery() { return m_pHUDTarget->GetRQ(); }
void CHUDManager::SetCrosshairDisp(float dispf, float disps)
{
    m_pHUDTarget->GetHUDCrosshair().SetDispersion(psHUD_Flags.test(HUD_CROSSHAIR_DYNAMIC) ? dispf : disps);
}

#ifdef DEBUG
void CHUDManager::SetFirstBulletCrosshairDisp(float fbdispf)
{
    m_pHUDTarget->GetHUDCrosshair().SetFirstBulletDispertion(fbdispf);
}
#endif

void CHUDManager::ShowCrosshair(bool show) { m_pHUDTarget->ShowCrosshair(show); }
void CHUDManager::HitMarked(const Fvector& dir)
{
    HitMarker.Hit(dir);
}

bool CHUDManager::AddGrenade_ForMark(CGrenade* grn) { return HitMarker.AddGrenade_ForMark(grn); }
void CHUDManager::Update_GrenadeView(Fvector& pos_actor) { HitMarker.Update_GrenadeView(pos_actor); }
void CHUDManager::SetHitmarkType(LPCSTR tex_name) { HitMarker.InitShader(tex_name); }
void CHUDManager::SetGrenadeMarkType(LPCSTR tex_name) { HitMarker.InitShader_Grenade(tex_name); }
// ------------------------------------------------------------------------------------

void CHUDManager::Load()
{
    ZoneScoped;

    if (!pUIGame)
    {
        pUIGame = Game().createGameUI();
    }
    else
    {
        pUIGame->SetClGame(&Game());
    }
}

void CHUDManager::OnUIReset()
{
    ZoneScoped;

    // сброс устройства до создания игрового интерфейса (пробуждение экрана при загрузке) -- пока нечего перезагружать
    if (!pUIGame)
        return;

    pUIGame->HideShownDialogs();

    pUIGame->UnLoad();
    pUIGame->Load();

    pUIGame->OnConnected();
}

void CHUDManager::OnDisconnected()
{
    ZoneScoped;

    b_online = false;
    if (pUIGame)
        Device.seqFrame.Remove(pUIGame);
}

void CHUDManager::OnConnected()
{
    if (b_online)
        return;

    ZoneScoped;

    b_online = true;
    if (pUIGame)
        Device.seqFrame.Add(pUIGame, REG_PRIORITY_LOW - 1000);
}

void CHUDManager::net_Relcase(IGameObject* obj)
{
    ZoneScoped;

    HitMarker.net_Relcase(obj);

    VERIFY(m_pHUDTarget);
    m_pHUDTarget->net_Relcase(obj);
#ifdef DEBUG
    DBG_PH_NetRelcase(obj);
#endif
}

CDialogHolder* CurrentDialogHolder()
{
    if (MainMenu()->IsActive())
        return MainMenu();
    else
        return HUD().GetGameUI();
}


#if defined(XR_PLATFORM_ANDROID)
// Значок действия для советов экрана загрузки в сенсорном режиме: вместо названия клавиши -- та же круглая
// кнопка, что и на экране. Совет, где «замах» бросается удержанием, получает картинку замаха, а «использовать»
// в совете про сон -- кровать (решение пользователя 19.10). 0 -- значка нет, остаётся название клавиши.
int HUD_TouchTipIcon(EGameActions action, int tip_number)
{
    TouchIcon icon = TouchIcon::None;
    switch (action)
    {
    case kWPN_ZOOM: icon = tip_number == 46 ? TouchIcon::AimThrow : TouchIcon::Aim; break;
    case kUSE: icon = tip_number == 64 ? TouchIcon::Sleep : TouchIcon::Use; break;
    case kSCREENSHOT: icon = TouchIcon::Screenshot; break;
    case kJUMP: icon = TouchIcon::Jump; break;
    case kCROUCH: icon = TouchIcon::CrouchHalf; break;
    case kINVENTORY: icon = TouchIcon::Inventory; break;
    case kL_LOOKOUT: icon = TouchIcon::LeanLeft; break;
    case kR_LOOKOUT: icon = TouchIcon::LeanRight; break;
    case kTORCH: icon = TouchIcon::Torch; break;
    case kNIGHT_VISION: icon = TouchIcon::NightVision; break;
    case kWPN_FUNC: icon = TouchIcon::Launcher; break;
    case kDROP: icon = TouchIcon::Drop; break;
    case kWPN_FIREMODE_NEXT:
    case kWPN_FIREMODE_PREV: icon = TouchIcon::FireMode; break;
    case kWPN_NEXT: icon = TouchIcon::AmmoType; break;
    case kACTIVE_JOBS: icon = TouchIcon::Pda; break;
    case kQUICK_SAVE: icon = TouchIcon::QuickSave; break;
    case kQUICK_LOAD: icon = TouchIcon::Load; break;
    case kPAUSE: icon = TouchIcon::Pause; break;
    case kSPRINT_TOGGLE: icon = TouchIcon::Sprint; break;
    case kSCORES: icon = TouchIcon::Scores; break;
    case kWPN_1:
    case kWPN_2:
    case kWPN_3:
    case kWPN_4: icon = TouchIcon::SwitchWeapon; break;
    case kWPN_5: icon = TouchIcon::Binoculars; break;
    case kWPN_6: icon = TouchIcon::Bolt; break;
    default: break;
    }
    return int(icon);
}

void HUD_DrawTouchTipIcon(int icon, float cx, float cy, float side)
{
    if (!GEnv.UIRender || icon <= 0)
        return;
    TouchEnsureButtonShaders();
    const u32 c = color_rgba(255, 255, 255, 255);
    TouchQuad(*g_touch_btn_normal_sh, cx, cy, side, side, c);
    if (ui_shader* sh = GetTouchIcon(TouchIcon(icon)))
        TouchQuad(*sh, cx, cy, side, side, c);
}
#endif
