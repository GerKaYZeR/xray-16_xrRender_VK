#include "stdafx.h"
#include <typeinfo>
#pragma hdrstop

#include "xr_input.h"
#include "XR_IOConsole.h"
#include "touch_ui_xform.h"

#if defined(XR_PLATFORM_ANDROID)

#include "IInputReceiver.h"
#include "IGame_Level.h"
#include "IGame_Persistent.h"
#include "Render.h"
#include "Include/xrRender/UIRender.h"
#include "Include/xrRender/UIShader.h"
#include "GameFont.h"
#include "StringTable/StringTable.h"
#if defined(XR_PLATFORM_ANDROID)
#include <sys/stat.h>
#include <unistd.h>
#include <jni.h>
#include "xr_level_controller.h"

// Счётчик FPS берут пальцем в редакторе раскладки (TouchFpsRect).
static bool s_touch_fps_drag = false;
static SDL_FingerID s_touch_fps_finger = 0;
static Fvector2 s_touch_fps_offset{};
// Второй палец, пока счётчик держат первым, -- щипок: размер счётчика (и надписи) следует за пальцами.
static bool s_touch_fps_pinch = false;
static SDL_FingerID s_touch_fps_pinch_finger = 0;
static Fvector2 s_touch_fps_pos0{}, s_touch_fps_pos1{};
static float s_touch_fps_pinch_dist = 1.f, s_touch_fps_pinch_scale = 1.f;
#endif

// Touch input.
//
// Nothing above this file knows that a touchscreen exists. Fingers are turned
// into the events the engine already has -- relative mouse movement, mouse
// buttons and bound key presses -- so aiming, the menus, the key bindings and
// every script that reads them keep working unchanged.
//
// The split between "aiming" and "moving the menu cursor" is not made here.
// CDialogHolder::IR_UIOnMouseMove already routes mouse movement to the UI
// cursor while it is visible and to the actor otherwise; feeding it the same
// events gives the same behaviour for free. What this file does decide is
// whether the on-screen controls are live, since a virtual stick has no
// business steering the actor while the main menu is up.

// Затемнение начала новой игры (TouchNewGameFade ниже); ставит alife_update_manager.
ENGINE_API int g_new_game_fade = 0;
ENGINE_API int g_dbg_hide_npc = 0; // опыт (npc_hide): не рисовать живых существ кроме героя
ENGINE_API bool g_touch_intro_done = false; // ролик новой игры закончен/пропущен
ENGINE_API bool g_touch_intro_playing = false; // идёт ролик/заставка (пишет GamePersistent)

namespace
{
// Отпускание -- на следующем кадре, без отсрочки.
//
// Касание, начатое и законченное внутри одного кадра, игра бы не увидела: она
// читает ввод раз в кадр. Поэтому отпускание обрабатывается в TouchAdvanceClick,
// кадром позже нажатия, и больше ничего не ждёт.
//
// Раньше здесь ждали 200-260 мс и «склеивали» палец, вернувшийся в ту же точку:
// сенсор планшета под неподвижным пальцем сам рвал касание на пары
// «убрал -- поставил». 23.09 замер прямо с драйвера (getevent) показал, что это
// помехи от зарядки: с ней палец виден около 12% времени, обрывками по
// 7-380 мс; без неё -- одно сплошное касание в 9,5 с. Игра таких поломок не
// лечит: с исправным питанием отсрочка не нужна.
constexpr u32 TOUCH_STREAM_GRACE = 0;

// Тачпад: удержание пальца на месте дольше этого -- зажатие кнопки (перетаскивание), короче -- тап.
constexpr u32 TOUCH_PAD_HOLD_MS = 450;

// Зона стика -- как в Standoff 2: стик появляется под пальцем, но только
// внутри неё; касание мимо зоны ведёт камеру. Место и размер -- в редакторе
// раскладки (доли экрана). По умолчанию зона лежит там же, где раньше была
// вся левая нижняя часть экрана: верх слева занят миникартой, а палец,
// легший чуть выше середины, должен вести камеру, а не персонажа.
constexpr float TOUCH_ZONE_W = 0.40f;
constexpr float TOUCH_ZONE_H = 0.56f;
// Что палец делает с зоной в редакторе: тянет края (можно два сразу --
// угол), двигает зону целиком или двигает стик внутри неё.
constexpr u8 TOUCH_ZONE_LEFT = 1, TOUCH_ZONE_RIGHT = 2, TOUCH_ZONE_TOP = 4, TOUCH_ZONE_BOTTOM = 8;
constexpr u8 TOUCH_ZONE_MOVE = 16, TOUCH_ZONE_STICK = 32;
// Насколько близко к краю зоны надо коснуться, чтобы взять край (доля высоты).
constexpr float TOUCH_ZONE_GRIP = 0.035f;
// Активную зону миникарты и худа можно сузить не больше чем до этой доли.
constexpr float TOUCH_ZONE_SHARE_MIN = 0.25f;

// Отклонение стика, за которым шаг перестаёт быть крадущимся.
//
// Below this the actor walks slowly, which on a keyboard is the accel key held
// down. Above it he walks normally. The threshold is a share of the stick's
// radius, so it does not depend on where the stick appeared.
constexpr float TOUCH_STICK_WALK = 0.62f;

// Насколько выше центра стика надо увести палец, чтобы включился бег, и
// насколько велика сама площадка. В радиусах стика.
//
// Twice what it was, less a pad's width. At 1.75 radii the pad's lower edge
// stood a third of a radius above the stick's own travel, and a thumb pushed
// all the way forward covers more than that -- so walking forward set off a
// run almost every time. At 3.5 the reach was deliberate but too long a
// stretch for a thumb; 2.7 keeps it deliberate and within reach.
constexpr float TOUCH_SPRINT_UP = 2.7f;
constexpr float TOUCH_SPRINT_PAD = 0.42f;

// Счётчик патронов в правом нижнем углу игрового интерфейса. Тап по нему --
// перезарядка, два подряд -- смена типа патрона: на клавиатуре это две разные
// клавиши, а на планшете естественнее ткнуть в сами патроны. Доли экрана
// сняты с разметки интерфейса и не задевают ни одной экранной кнопки.
// Зона -- вся плашка худа: слева заходит чуть за значок кровотечения, сверху
// доходит до края дозиметра, справа и снизу -- до края экрана; до значков
// радиации и прочих влияний зону не растягиваем (решение пользователя 30.09).
constexpr float TOUCH_AMMO_LEFT = 0.775f;
constexpr float TOUCH_AMMO_RIGHT = 1.00f;
constexpr float TOUCH_AMMO_TOP = 0.85f;
constexpr float TOUCH_AMMO_BOTTOM = 1.00f;
// Сколько ждать второго нажатия, чтобы счесть его двойным.
constexpr u32 TOUCH_AMMO_DOUBLE = 400;

// Миникарта в левом верхнем углу. Тап по ней открывает КПК -- на клавиатуре
// это отдельная клавиша, а на планшете естественнее ткнуть в саму карту.
constexpr float TOUCH_MAP_RIGHT = 0.17f;
// По ширине зона легла на рисунок, а снизу не доставала до края рамки
// сорока пикселями: нижняя полоса самой миникарты не отвечала на касание.
constexpr float TOUCH_MAP_BOTTOM = 0.29f - 16.f / 1600.f; // на 6, затем ещё на 10 пикселей (из 1600) выше
// Угол, в котором стик живёт при открытом рюкзаке. Меньше обычной зоны:
// остальное там занято самим рюкзаком, и отнимать у него площадь нельзя.
constexpr float TOUCH_INV_STICK_RIGHT = 0.22f;
constexpr float TOUCH_INV_STICK_TOP = 0.70f;
constexpr float TOUCH_STICK_RADIUS = 0.13f; // от высоты экрана
// Где стоит стик, когда его не держат (редактор, режим «показывать всегда"):
// середина его обычного места под большим пальцем. Доли экрана.
constexpr float TOUCH_STICK_REST_X = 0.20f;
constexpr float TOUCH_STICK_REST_Y = 0.72f;
// Стик в редакторе выбирается как кнопка с этим номером.
constexpr int TOUCH_STICK_SEL = 1000;
// Миникарта и худ справа внизу в редакторе раскладки -- тоже не кнопки.
constexpr int TOUCH_MAP_SEL = 1001;
constexpr int TOUCH_HUD_SEL = 1002;
// Размер кнопок по умолчанию -- один на все (доля высоты экрана).
constexpr float TOUCH_BUTTON_RADIUS = 0.060f;
constexpr float TOUCH_STICK_DEAD = 0.28f; // от радиуса
constexpr u32 TOUCH_TAP_TIME = 250; // мс: дольше -- уже не тап
constexpr u32 TOUCH_CORPSE_HOLD = 450; // мс: удержание у трупа -- тащить, а не обыскивать
constexpr float TOUCH_TAP_SLACK = 0.02f; // от высоты экрана
// Насколько близко к прежнему месту должен лечь палец, чтобы считаться тем же
// самым. Доля высоты экрана.
constexpr float TOUCH_RETURN_NEAR = 0.12f;
// Во сколько раз должно измениться расстояние между пальцами, чтобы масштаб
// сдвинулся на шаг. Шаг самой карты -- 1.2 раза, так что щипок и картинка
// меняются примерно с одной скоростью.
constexpr float TOUCH_PINCH_STEP = 1.12f;

constexpr size_t MAX_TOUCH_EVENTS = 128;

// Секторов в колесе выбора оружия.
constexpr int TOUCH_WHEEL_SECTORS = 8;

// The controls are drawn from the render sequence rather than from the input
// update: the engine only has a backend to draw with while it is rendering.
// Начало новой игры (решение пользователя 3.10): после вступительного ролика на
// секунду виден интерфейс, пока сцена «Болота» его не спрячет. Экран чёрный с конца ролика
// (сам ролик не закрываем) до момента, когда сцена спрятала интерфейс, и ещё 0,3 с;
// затем плавное появление за 0,6 с. Страховка: больше 12 с не держим. Включает игра
// при «новой игре» (alife_update_manager), на других уровнях снимается сразу.
static void TouchNewGameFade()
{
    static u32 t_start = 0, t_hidden = 0;
    if (!g_new_game_fade)
    {
        t_start = t_hidden = 0;
        return;
    }
    if (!g_pGameLevel || !g_pGameLevel->bReady || !GEnv.UIRender)
        return;
    if (!g_touch_intro_done)
    {
        t_start = t_hidden = 0; // загрузка и ролик -- не закрываем, отсчёт с конца ролика
        return;
    }

    const u32 now = Device.dwTimeContinual;
    if (!t_start)
    {
        t_start = now;
        if (xr_strcmp(g_pGameLevel->name().c_str(), "marsh") != 0)
        {
            g_new_game_fade = 0;
            return;
        }
    }
    if (!t_hidden && ((g_player_hud_hidden && now - t_start > 1500) || now - t_start > 12000))
    {
        t_hidden = now;
        Msg("* Новая игра: чёрный экран, начало снятия (интерфейс спрятан=%d)", int(g_player_hud_hidden));
    }

    float alpha = 1.f;
    if (t_hidden)
    {
        const u32 dt = now - t_hidden;
        if (dt >= 900)
        {
            g_new_game_fade = 0;
            Msg("* Новая игра: чёрный экран снят");
            return;
        }
        if (dt >= 300)
            alpha = 1.f - float(dt - 300) / 600.f;
    }

    static FactoryPtr<IUIShader>* back = nullptr;
    if (!back)
    {
        back = xr_new<FactoryPtr<IUIShader>>();
        (*back)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_bottom_background");
    }
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const u32 c = color_rgba(0, 0, 0, u32(alpha * 255.f)) /* текстура -- одна точка верхней строки: сплошной цвет */;
    GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, IUIRender::pttTL);
    GEnv.UIRender->PushPoint(0, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(0, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(0, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->SetShader(**back);
    GEnv.UIRender->FlushPrimitive();
}

class TouchOverlay final : public pureRender
{
public:
    void OnRender() override
    {
        if (pInput)
            pInput->TouchDraw();
        TouchNewGameFade();
        if (Console)
            Console->DrawOverlay();
    }
};
TouchOverlay g_touch_overlay;

// Подписи под кнопками.
//
// Круги, кольцо и значки самих кнопок теперь текстуры -- их рисует
// HUDManager.cpp (TouchDrawButtons/TouchDrawStick/TouchDrawWheel), в
// проходе интерфейса игры, откуда только и выходит текстурный треугольник.
// Слово остаётся на месте того, у чего своей картинки ещё нет (смена
// режима огня, смена патрона, перезарядка), и подписью под тем, что
// картинку уже получило.
CGameFont* g_touch_font = nullptr;
// Крупный -- буква «X» на «своей клавише» без выбранной клавиши и в меню
// «Добавить кнопки» (тот же шрифт, что у заголовка «Сенсорное управление»).
CGameFont* g_touch_font_big = nullptr;
// Названия клавиш на «своей клавише»: тот же гарнитурой, но помельче.
CGameFont* g_touch_font_key = nullptr;

constexpr u32 TOUCH_COLOR_IDLE    = color_rgba(210, 210, 210, 90);
constexpr u32 TOUCH_COLOR_PRESSED = color_rgba(255, 220, 120, 190);
} // namespace

// Сплошной чёрный экран (меню между «start» и началом загрузки). Рисовать
// «ничего» нельзя: на экране остаётся прошлый кадр.
ENGINE_API void TouchDrawBlackScreen()
{
    if (!GEnv.UIRender)
        return;
    static FactoryPtr<IUIShader>* back = nullptr;
    if (!back)
    {
        back = xr_new<FactoryPtr<IUIShader>>();
        (*back)->create("hud" DELIMITER "default", "ui" DELIMITER "ui_bottom_background");
    }
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const u32 c = color_rgba(0, 0, 0, 255);
    GEnv.UIRender->StartPrimitive(6, IUIRender::ptTriList, IUIRender::pttTL);
    GEnv.UIRender->PushPoint(0, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(0, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, h, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(0, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->PushPoint(w, 0, 0, c, 0.5f, 0.f);
    GEnv.UIRender->SetShader(**back);
    GEnv.UIRender->FlushPrimitive();
}



// Движение в игре идёт не по нажатию, а по удержанию: KeyUpdate рассылает
// IR_OnKeyboardHold для каждой клавиши, отмеченной в состоянии клавиатуры.
// Синтетическое нажатие туда не попадало, поэтому кнопки-действия -- прыжок,
// приседание, использование -- работали, а стик не двигал персонажа вообще.
// Кому отдавать клавишу. Обычно -- тому, у кого ввод; но клавиши движения при
// открытом рюкзаке должны дойти до уровня, иначе их съест сам рюкзак и стик в
// нём окажется пустой картинкой.
// Клавиша, которую держит экранное управление, идёт персонажу, даже пока открыт рюкзак или КПК (решение
// пользователя 14.10): движение стиком и автобег -- в рюкзаке и (автобег) в КПК; наклоны и приседание -- в обоих.
// Иначе окно съедало удержание, и персонаж вставал, выпрямлялся и останавливался.
bool CInput::TouchRoutesToLevel(int dik) const
{
    if (!g_pGameLevel || dik < 0)
        return false;
    // Любое окно игры поверх уровня (рюкзак, КПК, торговля, разговор), но не главное меню.
    const bool window = !touchInGameplay && !touchMenuActive;
    if (!window)
        return false;
    const bool moving = touchInventoryOpen ? (touchStickHeld || touchAutoRun) : touchAutoRun;
    if (moving)
    {
        static constexpr EGameActions moves[4] = { kFWD, kBACK, kL_STRAFE, kR_STRAFE };
        for (const auto action : moves)
            if (GetActionDik(action) == dik)
                return true;
    }
    static constexpr EGameActions stances[4] = { kL_LOOKOUT, kR_LOOKOUT, kCROUCH, kACCEL };
    for (const auto action : stances)
        if (GetActionDik(action) == dik)
            return true;
    return false;
}

IInputReceiver* CInput::TouchReceiver(int dik) const
{
    if (TouchRoutesToLevel(dik))
        return g_pGameLevel;
    return cbStack.back();
}

void CInput::TouchSetHintShown(bool shown)
{
    if (shown)
        touchHintFrame = Device.dwFrame;
}

extern ENGINE_API int g_touch_log;

int CInput::TouchButtonDik(const TouchButton& b) { return b.custom ? b.custom_key : GetActionDik(b.action); }

void CInput::TouchKeyPress(int dik)
{
    if (dik == -1)
        return;
    // Нажатия клавиш -- по touch_log: на каждый тап по строке на нажатие и отпускание раздували журнал.
    if (g_touch_log)
        Msg("* Касание: нажата клавиша %d, действие %d, кадр %u", dik, int(GetBindedAction(dik)), Device.dwFrame);

    if (dik >= 0 && dik < int(COUNT_KB_BUTTONS))
        keyboardState[dik] = true;
    touchHeldKeys.insert(dik);

    IInputReceiver* receiver = TouchReceiver(dik);
    if (g_touch_log > 1)
        Msg("* Касание: клавишу получает %s (получателей %u)", typeid(*receiver).name(), u32(cbStack.size()));
    receiver->IR_OnKeyboardPress(dik);
}

bool CInput::TouchSuppressHold(int dik) const
{
    // Главное меню или любое окно игры (рюкзак, КПК, торговля): повторять в него
    // «удержание» автобега нельзя -- меню на каждый кадр отзывалось звуком.
    if (touchHeldKeys.count(dik) == 0)
        return false;
    // Стик при открытом рюкзаке: клавиши движения должны дойти до уровня.
    if (TouchRoutesToLevel(dik))
        return false;
    if (g_pGamePersistent && g_pGamePersistent->m_pMainMenu && g_pGamePersistent->m_pMainMenu->IsActive())
        return true;
    return g_pGameLevel && g_ui_takes_input;
}

void CInput::TouchKeyRelease(int dik)
{
    if (dik == -1)
        return;

    if (g_touch_log)
        Msg("* Касание: отпущена клавиша %d, кадр %u", dik, Device.dwFrame);
    if (dik >= 0 && dik < int(COUNT_KB_BUTTONS))
        keyboardState[dik] = false;
    touchHeldKeys.erase(dik);

    TouchReceiver(dik)->IR_OnKeyboardRelease(dik);
}

bool CInput::TouchCorpseHint() const
{
    for (const auto& hint : touchHints)
        if (hint.accel_on_hold)
            return true;
    return false;
}

// Тащить труп: Shift + «Использовать», как на ПК. Отпускание -- кадром позже (TouchAdvanceClick).
void CInput::TouchCorpseDrag()
{
    const int accel = GetActionDik(kACCEL);
    const int use = GetActionDik(kUSE);
    if (accel != -1)
        TouchKeyPress(accel);
    if (use != -1)
    {
        TouchKeyPress(use);
        touchPendingKeyRelease = use;
    }
    if (accel != -1)
        touchPendingAccelRelease = accel;
    touchCorpseDragDone = true;
}

extern ENGINE_API float g_touch_zone_x;
extern ENGINE_API float g_touch_zone_y;
extern ENGINE_API float g_touch_zone_w;
extern ENGINE_API float g_touch_zone_h;
extern ENGINE_API float g_touch_rest_x;
extern ENGINE_API float g_touch_rest_y;

void CInput::TouchInit()
{
    // Fingers are handled here, so SDL's own touch-to-mouse synthesis would
    // only duplicate them -- and it reports a tap as a jump of the mouse
    // position, which is the opposite of what aiming needs.
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");

    // И обратное превращение тоже не нужно: щелчок мыши, приходящий ещё и
    // касанием, поднимал экранные кнопки посреди игры мышью.
    SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "0");

    // Клавиша «назад» должна приходить в игру, а не съедаться системой.
    //
    // Without this SDL keeps the back button to itself and the engine never
    // sees it -- which on a device with no keyboard means there is no way to
    // open the pause menu at all, and so no way to save, to change settings
    // mid-game, or to leave to the main menu. With the hint set it arrives as
    // AC_BACK, and KeyUpdate already turns that into Escape, which is exactly
    // what the platform's back gesture is expected to do: close what is open,
    // and bring up the menu when nothing is.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");

    // Касаний ещё не было: курсор -- в центре экрана (iGetAsyncMousePos), а не в левом верхнем углу (22.10,
    // «Показывать компьютерный курсор» и режим тачпада).
    touchCursor.set(TOUCH_CURSOR_UNSET, TOUCH_CURSOR_UNSET);

    // -4: последовательность отрисовки идёт от большего приоритета к
    // меньшему, а курсор интерфейса стоит на -3. Кнопки должны лежать поверх
    // всего, включая его.
    Device.seqRender.Add(&g_touch_overlay, -4);

    // Right hand: the controls sit where the thumb reaches. Positions are
    // fractions of the screen so they follow whatever resolution the device
    // reports, and the radius is measured against height alone to keep the
    // buttons round on any aspect ratio.
    // Кнопки бега тут нет: бег живёт на стике, как в мобильных шутерах, --
    // увести палец вверх до площадки. Отдельная кнопка эмулировала клавишу
    // ускорения, а она по умолчанию делает ровно обратное -- замедляет шаг.
    touchButtons =
    {
        { kWPN_FIRE,   "ui_touch_btn_fire",  0.900f, 0.74f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, false, true },
        { kJUMP,       "ui_touch_btn_jump", 0.900f, 0.46f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, false, true },
        { kCROUCH,     "ui_touch_btn_crouch",  0.775f, 0.82f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, true,  false, false, false, false, true },
        { kINVENTORY,  "ui_touch_btn_inventory", 0.660f, 0.62f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, false, true },
        // Наклоны -- по краям, на одной высоте: слева между миникартой и
        // стиком, справа напротив. Раньше они стояли внизу посередине, где
        // палец оказывается сам собой, и наклон включался незаметно.
        { kL_LOOKOUT,  "ui_touch_btn_lean_left",  0.100f, 0.33f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, true, false, false, false, true },
        { kR_LOOKOUT,  "ui_touch_btn_lean_right", 0.900f, 0.33f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, true, false, false, false, true },
        // Прицеливание -- тоже с фиксацией: держать палец на кнопке, целясь
        // и стреляя другой рукой, нечем.
        { kWPN_ZOOM,   "ui_touch_btn_aim", 0.775f, 0.68f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, true, false, false, false, true },
        // Колесо: кнопка видна и в игре, и внутри самого колеса -- ею же его
        // и закрывают.
        { kWPN_NEXT,   "ui_touch_btn_gear", 0.775f, 0.55f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, true, false, true },
        // Вспомогательные -- только внутри колеса, ряд поверху. Размер -- как
        // у обычной кнопки (решение пользователя), в редакторе не меняется.
        { kTORCH,          "ui_touch_btn_torch", 0.340f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
        { kNIGHT_VISION,   "ui_touch_btn_night_vision",   0.420f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
        { kWPN_NEXT,       "ui_touch_btn_ammo_type", 0.500f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
        { kWPN_FIREMODE_NEXT, "ui_touch_btn_fire_mode", 0.580f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
        { kWPN_FUNC,       "ui_touch_btn_launcher", 0.660f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
        { kDROP,           "ui_touch_btn_drop", 0.740f, 0.12f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false, true, true },
    };

    // Шаблоны для «Добавить кнопки» -- тот же набор. Добавленная кнопка живёт
    // среди обычных, не в колесе, и размера она обычного. Снимаются до
    // кнопок ниже: те видны только по случаю, и лишняя копия такой кнопки
    // ничего не даёт.
    touchTemplates = touchButtons;

    // Добавлены позже остальных и потому -- в конец: раскладка хранит кнопки
    // по номеру, и вставка в середину сдвинула бы у игрока всё, что он
    // успел расставить.
    const auto extra = [this](EGameActions action, pcstr caption, float x, float y, float radius, bool wheel)
    {
        TouchButton b{ action, caption, x, y, radius, false, 0, 0, false, 0, false, false, false, false, wheel, true };
        touchButtons.push_back(b);
        return touchButtons.size() - 1;
    };
    // «Использовать» (F): видна, когда есть с чем, -- см. TouchSetUseIcon.
    extra(kUSE, "ui_touch_btn_use", 0.660f, 0.42f, TOUCH_BUTTON_RADIUS, false);
    // Машина. Ключ -- на основном экране (завести и заглушить); передачи и
    // камера -- поверху колеса «Снаряжение», на месте оружейных кнопок,
    // которых за рулём нет. Тормоз -- кнопка прыжка, фары -- фонарика: так
    // их понимает сама машина (CCar::OnKeyboardPress).
    for (const size_t i : {
        extra(kENGINE, "ui_touch_btn_engine", 0.660f, 0.82f, TOUCH_BUTTON_RADIUS, false),
        extra(kACCEL, "ui_touch_btn_gear_up", 0.500f, 0.12f, TOUCH_BUTTON_RADIUS, true),
        extra(kCROUCH, "ui_touch_btn_gear_down", 0.580f, 0.12f, TOUCH_BUTTON_RADIUS, true),
        extra(kCAM_1, "ui_touch_btn_camera", 0.660f, 0.12f, TOUCH_BUTTON_RADIUS, true) })
    {
        touchButtons[i].vehicle = true;
        touchButtons[i].command = true;
    }

    // Сетевая игра -- нижний ряд колеса «Снаряжение» (решение пользователя).
    // Видна кнопка, только пока её действие сейчас доступно (TouchSetMpAbilities)
    // и у действия есть клавиша; в одиночной игре ряда нет.
    for (const auto& [action, caption] : std::initializer_list<std::pair<EGameActions, pcstr>>{
             { kCHAT, "ui_touch_btn_chat" }, { kCHAT_TEAM, "ui_touch_btn_chat_team" },
             { kSCORES, "ui_touch_btn_scores" }, { kBUY, "ui_touch_btn_buy" }, { kSKIN, "ui_touch_btn_skin" },
             { kTEAM, "ui_touch_btn_team" }, { kSPEECH_MENU_0, "ui_touch_btn_radio" },
             { kSPEECH_MENU_1, "ui_touch_btn_radio2" }, { kVOTE_BEGIN, "ui_touch_btn_vote" },
             { kVOTEYES, "ui_touch_btn_vote_yes" }, { kVOTENO, "ui_touch_btn_vote_no" },
             { kSHOW_ADMIN_MENU, "ui_touch_btn_admin" } })
    {
        const size_t i = extra(action, caption, 0.5f, 0.88f, TOUCH_BUTTON_RADIUS, true);
        touchButtons[i].mp_only = true;
        touchButtons[i].mp_row = true;
        touchButtons[i].available = false;
    }
    // Ключ зажигания и приказ «Атаковать» -- и в верхнем ряду «Снаряжения»,
    // пока доступны (решение пользователя).
    {
        const size_t i = extra(kENGINE, "ui_touch_btn_engine", 0.5f, 0.12f, TOUCH_BUTTON_RADIUS, true);
        touchButtons[i].vehicle = true;
        touchButtons[i].command = true;
        const size_t k = extra(kALIFE_CMD, "ui_touch_btn_attack", 0.5f, 0.12f, TOUCH_BUTTON_RADIUS, true);
        touchButtons[k].available = false;
    }
    // «Артефакт» (клавиша 7) -- нижний ряд колеса, пока артефакт у игрока.
    // Последней: раскладка хранит встроенные кнопки по номеру, и вставка в
    // середину сдвинула бы у игрока всё, что он успел расставить.
    {
        const size_t i = extra(kARTEFACT, "ui_touch_btn_artefact", 0.5f, 0.88f, TOUCH_BUTTON_RADIUS, true);
        touchButtons[i].mp_only = true;
        touchButtons[i].mp_row = true;
        touchButtons[i].available = false;
    }

    touchDefaults.clear();
    for (const auto& b : touchButtons)
        touchDefaults.push_back({ b.x, b.y, b.radius });
    touchBaseCount = touchButtons.size();

    for (auto& t : touchTemplates)
    {
        t.wheel_only = false;
        t.available = true;
        t.radius = TOUCH_BUTTON_RADIUS;
        t.added = true;
    }
    // Шаблоны сверх обычного набора: КПК и быстрое сохранение, и кнопки сетевой
    // игры, которых в раскладке нет. В конец -- добавленные кнопки хранятся по
    // номеру шаблона.
    const auto templ = [this](EGameActions action, pcstr caption, bool mp)
    {
        TouchButton t{ action, caption, 0.5f, 0.5f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false,
            false, false, true };
        t.added = true;
        t.mp_only = mp;
        touchTemplates.push_back(t);
    };
    templ(kACTIVE_JOBS, "ui_touch_btn_pda", false);
    templ(kQUICK_SAVE, "ui_touch_btn_quick_save", false);
    templ(kCHAT, "ui_touch_btn_chat", true);
    templ(kCHAT_TEAM, "ui_touch_btn_chat_team", true);
    templ(kBUY, "ui_touch_btn_buy", true);
    templ(kSCORES, "ui_touch_btn_scores", true);
    templ(kSKIN, "ui_touch_btn_skin", true);
    templ(kTEAM, "ui_touch_btn_team", true);
    templ(kVOTE_BEGIN, "ui_touch_btn_vote", true);
    templ(kSPEECH_MENU_0, "ui_touch_btn_radio", true);
    // Приказ «Атаковать» (клавиша K) -- видна, только когда есть кому.
    templ(kALIFE_CMD, "ui_touch_btn_attack", false);
    // «Своя клавиша»: последняя, чтобы номера прочих в сохранённых раскладках
    // не сдвинулись.
    templ(kNOTBINDED, "ui_touch_btn_custom", false);
    touchTemplates.back().custom = true;
    touchTemplates.back().show_ui = false; // «Показывать в интерфейсе» у своей клавиши -- по выбору игрока, сначала нет
    // Служебные кнопки (решение пользователя 30.09): тоже в конец, по тем же
    // причинам.
    templ(kPAUSE, "ui_touch_btn_pause", false);
    templ(kQUIT, "ui_touch_btn_exit", false);
    templ(kCONSOLE, "ui_touch_btn_console", false);
    templ(kQUICK_LOAD, "ui_touch_btn_load", false);
    templ(kCAM_1, "ui_touch_btn_view1", false);
    templ(kCAM_2, "ui_touch_btn_view2", false);
    templ(kCAM_3, "ui_touch_btn_view3", false);
    // Виды -- команды игре (TouchTakeCommand), а не клавиши: у большинства
    // игроков клавиши видов не назначены.
    for (size_t i = touchTemplates.size() - 3; i < touchTemplates.size(); ++i)
        touchTemplates[i].command = true;

    // Остальные действия игры, которых не хватало в меню (решение пользователя 18.10) -- тоже в конец.
    const auto templ_ex = [this, &templ](EGameActions action, pcstr caption, bool vehicle, bool command)
    {
        templ(action, caption, false);
        touchTemplates.back().vehicle = vehicle;
        touchTemplates.back().command = command;
    };
    templ_ex(kUSE, "ui_touch_btn_use", false, false);
    templ_ex(kSCORES, "ui_touch_btn_tasks", false, false);
    templ_ex(kNEXT_SLOT, "ui_touch_btn_next_slot", false, false);
    templ_ex(kPREV_SLOT, "ui_touch_btn_prev_slot", false, false);
    templ_ex(kWPN_FIREMODE_NEXT, "ui_touch_btn_fire_mode_next", false, false);
    templ_ex(kWPN_FIREMODE_PREV, "ui_touch_btn_fire_mode_prev", false, false);
    templ_ex(kSCREENSHOT, "ui_touch_btn_screenshot", false, false);
    templ_ex(kENGINE, "ui_touch_btn_engine", true, true);
    templ_ex(kACCEL, "ui_touch_btn_gear_up", true, true);
    templ_ex(kCROUCH, "ui_touch_btn_gear_down", true, true);
    templ_ex(kARTEFACT, "ui_touch_btn_artefact", false, false);
    // Перезарядка (решение пользователя 21.10) -- в конец, номера прочих шаблонов прежние.
    templ_ex(kWPN_RELOAD, "ui_touch_btn_reload", false, false);
    // Быстрое использование (решение пользователя 24.10) -- команды игре (UIMainIngameWnd): аптечка, бинт, антирад
    // (нет -- водка), еда по силе голода. У антирада и еды своих действий в игре нет -- им отданы свободные kCUSTOM14/15.
    templ_ex(kUSE_MEDKIT, "ui_touch_btn_medkit", false, true);
    templ_ex(kUSE_BANDAGE, "ui_touch_btn_bandage", false, true);
    templ_ex(kCUSTOM14, "ui_touch_btn_antirad", false, true);
    templ_ex(kCUSTOM15, "ui_touch_btn_food", false, true);
    // «Всегда присев» (решение пользователя 25.10): удержание -- очень низкое приседание, отпускание -- встать.
    templ_ex(kCROUCH, "ui_touch_btn_low_crouch", false, false);
    touchTemplates.back().low_hold = true;
    // «Быстрый бег» (патч 1, 26.10): кнопка включает и выключает бег, как площадка бега у стика. В конец -- номера прочих
    // шаблонов в сохранённых раскладках прежние.
    templ_ex(kSPRINT_TOGGLE, "ui_touch_btn_sprint", false, false);
    // «Приблизить» / «Отдалить» (28.10, просьба пользователя): команда игре -- небольшой прокрут колеса мыши (прицел, бинокль). В конец --
    // номера прочих шаблонов в сохранённых раскладках прежние.
    templ_ex(kWPN_ZOOM_INC, "ui_touch_btn_zoom_in", false, true);
    templ_ex(kWPN_ZOOM_DEC, "ui_touch_btn_zoom_out", false, true);
    touchMenuKinds.clear();
    for (size_t k = 0; k < touchTemplates.size(); ++k)
    {
        touchTemplates[k].kind = u8(k);
        // Рации в сетевой игре убраны (решение пользователя); шаблон остаётся,
        // чтобы номера остальных в сохранённых раскладках не сдвинулись.
        // Приказ «Атаковать» есть только в Чистом небе (решение пользователя 19.10).
        if (touchTemplates[k].action == kALIFE_CMD && !ClearSkyMode)
            continue;
        if (touchTemplates[k].action != kSPEECH_MENU_0 && touchTemplates[k].action != kSPEECH_MENU_1)
            touchMenuKinds.push_back(u8(k));
    }
    // «Своя клавиша» -- в меню последней (номер шаблона прежний: по нему
    // хранятся добавленные кнопки).
    for (size_t i = 0; i < touchMenuKinds.size(); ++i)
        if (touchTemplates[touchMenuKinds[i]].custom)
        {
            const u8 custom_kind = touchMenuKinds[i];
            touchMenuKinds.erase(touchMenuKinds.begin() + i);
            touchMenuKinds.push_back(custom_kind);
            break;
        }
    // Порядок в меню (решение пользователя 21.10): за КПК -- «Перезарядка» и «Описание задания» (Tab),
    // «Загрузить игру» -- сразу справа от «Быстрого сохранения», чтобы её было легко найти.
    {
        const auto find_kind = [this](EGameActions action, pcstr caption) -> int
        {
            for (size_t i = 0; i < touchMenuKinds.size(); ++i)
            {
                const TouchButton& t = touchTemplates[touchMenuKinds[i]];
                if (t.action == action && (!caption || 0 == xr_strcmp(t.caption, caption)))
                    return int(i);
            }
            return -1;
        };
        const auto move_after = [this, &find_kind](EGameActions what, pcstr what_caption, EGameActions after)
        {
            const int from = find_kind(what, what_caption);
            if (from < 0)
                return;
            const u8 kind = touchMenuKinds[from];
            touchMenuKinds.erase(touchMenuKinds.begin() + from);
            const int to = find_kind(after, nullptr);
            touchMenuKinds.insert(to < 0 ? touchMenuKinds.end() : touchMenuKinds.begin() + to + 1, kind);
        };
        move_after(kQUICK_LOAD, nullptr, kQUICK_SAVE);
        move_after(kWPN_RELOAD, nullptr, kACTIVE_JOBS);
        move_after(kSCORES, "ui_touch_btn_tasks", kWPN_RELOAD);
    }
    // Раскладку читаем позже, в первом кадре (TouchEditUpdate): ввод создаётся
    // раньше, чем файловая система узнаёт путь $app_data_root$.
}

float CInput::TouchButtonAlpha(const TouchButton& b) const
{
    return std::clamp(b.alpha * g_touch_alpha, 0.f, 1.f);
}

// Раскладка -- рядом с сохранениями, отдельным файлом: user.ltx переписывается
// целиком при каждом сохранении настроек, и десятки строк про кнопки в нём
// только мешали бы.
static void TouchLayoutPath(string_path& path)
{
    FS.update_path(path, "$app_data_root$", "touch_layout.ltx");
    // update_path отдаёт путь с обратными косыми, а открыть такой файл
    // система не может (FS.exist его находит, чтение -- падает).
    for (char* c = path; *c; ++c)
        if (*c == '\\')
            *c = '/';
}

#if defined(XR_PLATFORM_ANDROID)
// Кнопки действий модов из раскладки, которая поставляется с игрой (configs\touch_layout_default.ltx). Сохранённая раскладка
// игрока о появившихся позже не знает -- так у многих не было «Отладки». Недостающие добавляются к его раскладке;
// pack_seen в файле -- те, что он уже видел: убранная и сохранённая кнопка не возвращается.
struct TouchPackButton
{
    xr_string action;
    float x, y, size, alpha;
};
static xr_string g_touch_pack_seen; // «dbg_menu,…,»

static void touch_pack_buttons(xr_vector<TouchPackButton>& out)
{
    string_path src;
    if (!FS.exist(src, "$game_config$", "touch_layout_default.ltx"))
        return;
    IReader* r = FS.r_open(src);
    if (!r)
        return;
    {
        CInifile ini(r);
        const u32 count = std::min<u32>(
            ini.section_exist("touch") && ini.line_exist("touch", "added") ? ini.r_u32("touch", "added") : 0, 128u);
        for (u32 j = 0; j < count; ++j)
        {
            string32 sect;
            xr_sprintf(sect, "added_%u", j);
            if (!ini.section_exist(sect) || !ini.line_exist(sect, "template"))
                continue;
            pcstr action = strrchr(ini.r_string(sect, "template"), ':');
            if (!action || !action[1])
                continue;
            const auto value = [&](pcstr key, float def) { return ini.line_exist(sect, key) ? ini.r_float(sect, key) : def; };
            out.push_back({ action + 1, value("x", 0.5f), value("y", 0.5f), value("size", 1.f), value("alpha", 1.f) });
        }
    }
    FS.r_close(r);
}
#endif

void CInput::TouchLayoutLoad(pcstr from)
{
    string_path path;
    TouchLayoutPath(path);
    if (from)
        xr_strcpy(path, from);
#if defined(XR_PLATFORM_ANDROID)
    // Раскладка, сохранённая до исправления в FS_internal.h, лежит с правами
    // 000 и не читается -- и не видна FS.exist. Файл наш: возвращаем ему
    // права до проверки.
    if (access(path, F_OK) == 0 && access(path, R_OK) != 0)
        chmod(path, 0660);
    // FS.exist путь с прямыми косыми не находит, а с обратными файл не
    // открыть -- раскладка игрока не читалась вовсе, и после перезапуска
    // стояла раскладка по умолчанию. Файл наш: спрашиваем систему.
    if (access(path, R_OK) != 0)
#else
    if (!FS.exist(path))
#endif
    {
        Msg("* Касание: раскладки нет (%s)", path);
        return;
    }
    CInifile ini(path, true, true, false);
    if (ini.section_exist("touch") && ini.line_exist("touch", "alpha"))
        g_touch_alpha = std::clamp(ini.r_float("touch", "alpha"), 0.f, 1.f);
    if (ini.section_exist("touch"))
    {
        if (ini.line_exist("touch", "stick_size"))
            g_touch_stick_size = std::clamp(ini.r_float("touch", "stick_size"), TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        if (ini.line_exist("touch", "stick_alpha"))
            g_touch_stick_alpha = std::clamp(ini.r_float("touch", "stick_alpha"), 0.f, 1.f);
        if (ini.line_exist("touch", "map_size"))
            g_touch_map_size = std::clamp(ini.r_float("touch", "map_size"), TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
        if (ini.line_exist("touch", "map_alpha"))
            g_touch_map_alpha = std::clamp(ini.r_float("touch", "map_alpha"), 0.f, 1.f);
        if (ini.line_exist("touch", "hud_size"))
            g_touch_hud_size = std::clamp(ini.r_float("touch", "hud_size"), TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
        for (const auto& [key, var] : { std::pair<pcstr, float*>{ "map_zone_w", &g_touch_map_zone_w },
                 { "map_zone_h", &g_touch_map_zone_h }, { "hud_zone_w", &g_touch_hud_zone_w },
                 { "hud_zone_h", &g_touch_hud_zone_h } })
            if (ini.line_exist("touch", key))
                *var = std::clamp(ini.r_float("touch", key), TOUCH_ZONE_SHARE_MIN, 1.f);
        if (ini.line_exist("touch", "hud_alpha"))
            g_touch_hud_alpha = std::clamp(ini.r_float("touch", "hud_alpha"), 0.f, 1.f);
        if (ini.line_exist("touch", "fps_x") && ini.line_exist("touch", "fps_y"))
        {
            g_touch_fps_x = ini.r_float("touch", "fps_x");
            g_touch_fps_y = ini.r_float("touch", "fps_y");
            if (g_touch_fps_x < 0.f || g_touch_fps_y < 0.f)
                g_touch_fps_x = g_touch_fps_y = -1.f;
            else
            {
                g_touch_fps_x = std::clamp(g_touch_fps_x, 0.f, 1.f);
                g_touch_fps_y = std::clamp(g_touch_fps_y, 0.f, 1.f);
            }
        }
        if (ini.line_exist("touch", "fps_scale"))
            g_touch_fps_scale = std::clamp(ini.r_float("touch", "fps_scale"), TOUCH_FPS_SCALE_MIN, TOUCH_FPS_SCALE_MAX);
        if (ini.line_exist("touch", "stick_on_touch"))
            g_touch_stick_on_touch = ini.r_s32("touch", "stick_on_touch") ? 1 : 0;
        if (ini.line_exist("touch", "aim_latch"))
            g_touch_aim_latch = ini.r_s32("touch", "aim_latch") ? 1 : 0;
        if (ini.line_exist("touch", "throw_latch"))
            g_touch_throw_latch = ini.r_s32("touch", "throw_latch") ? 1 : 0;
        if (ini.line_exist("touch", "fire_auto"))
            g_touch_fire_auto = ini.r_s32("touch", "fire_auto") ? 1 : 0;
        if (ini.line_exist("touch", "stick_autorun"))
            g_touch_stick_autorun = ini.r_s32("touch", "stick_autorun") ? 1 : 0;
        if (ini.line_exist("touch", "use_always"))
            g_touch_use_always = ini.r_s32("touch", "use_always") ? 1 : 0;
        if (ini.line_exist("touch", "lean_latch"))
            g_touch_lean_latch = ini.r_s32("touch", "lean_latch") ? 1 : 0;
        if (ini.line_exist("touch", "crouch_hold"))
            g_touch_crouch_hold = ini.r_s32("touch", "crouch_hold") ? 1 : 0;
        if (ini.line_exist("touch", "low_latch"))
            g_touch_low_latch = ini.r_s32("touch", "low_latch") ? 1 : 0;
        if (ini.line_exist("touch", "fire_nolook"))
            g_touch_fire_nolook = ini.r_s32("touch", "fire_nolook") ? 1 : 0;
        if (ini.line_exist("touch", "aim_nolook"))
            g_touch_aim_nolook = ini.r_s32("touch", "aim_nolook") ? 1 : 0;
        if (ini.line_exist("touch", "zone_x") && ini.line_exist("touch", "zone_y"))
        {
            g_touch_zone_x = ini.r_float("touch", "zone_x");
            g_touch_zone_y = ini.r_float("touch", "zone_y");
            // Раскладка, где у зоны не было размера и своего места стика:
            // размер прежний, стик посреди зоны.
            g_touch_rest_x = g_touch_zone_x;
            g_touch_rest_y = g_touch_zone_y;
        }
        if (ini.line_exist("touch", "zone_w") && ini.line_exist("touch", "zone_h"))
        {
            g_touch_zone_w = ini.r_float("touch", "zone_w");
            g_touch_zone_h = ini.r_float("touch", "zone_h");
        }
        if (ini.line_exist("touch", "stick_x") && ini.line_exist("touch", "stick_y"))
        {
            g_touch_rest_x = ini.r_float("touch", "stick_x");
            g_touch_rest_y = ini.r_float("touch", "stick_y");
        }
        TouchClampZone();
    }
    // Добавленные игроком -- заново из файла.
    touchButtons.resize(touchBaseCount);
    touchDefaults.resize(touchBaseCount);
    // Число добавленных кнопок берётся из файла: испорченное значение (миллиарды) гоняло бы цикл минутами.
    const u32 added = std::min<u32>(
        ini.section_exist("touch") && ini.line_exist("touch", "added") ? ini.r_u32("touch", "added") : 0, 128u);
    for (u32 j = 0; j < added; ++j)
    {
        string32 section;
        xr_sprintf(section, "added_%u", j);
        if (!ini.section_exist(section) || !ini.line_exist(section, "kind"))
            continue;
        const u32 kind = ini.r_u32(section, "kind");
        if (kind >= touchTemplates.size())
            continue;
        TouchAddButton(kind, ini.line_exist(section, "x") ? ini.r_float(section, "x") : 0.5f,
            ini.line_exist(section, "y") ? ini.r_float(section, "y") : 0.5f);
        auto& b = touchButtons.back();
        if (b.custom && ini.line_exist(section, "key"))
            b.custom_key = ini.r_s32(section, "key");
        if (b.custom && ini.line_exist(section, "show_menu"))
            b.show_menu = ini.r_bool(section, "show_menu");
        // «Показывать в интерфейсе» у добавленных «Паузы», «Выхода» и «своих клавиш» (раньше писалось, но не читалось).
        if (ini.line_exist(section, "show_ui"))
            b.show_ui = ini.r_bool(section, "show_ui");
        if (ini.line_exist(section, "size"))
            b.radius = TOUCH_BUTTON_RADIUS * std::clamp(ini.r_float(section, "size"), TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        if (ini.line_exist(section, "alpha"))
            b.alpha = std::clamp(ini.r_float(section, "alpha"), 0.f, 1.f);
    }
    for (size_t i = 0; i < touchBaseCount; ++i)
    {
        string32 section;
        xr_sprintf(section, "button_%u", u32(i));
        if (!ini.section_exist(section))
            continue;
        auto& b = touchButtons[i];
        const auto& d = touchDefaults[i];
        if (ini.line_exist(section, "x"))
            b.x = std::clamp(ini.r_float(section, "x"), 0.f, 1.f);
        if (ini.line_exist(section, "y"))
            b.y = std::clamp(ini.r_float(section, "y"), 0.f, 1.f);
        // Кнопки ряда над колесом -- всегда обычного размера.
        if (ini.line_exist(section, "size") && !b.wheel_only)
            b.radius = d.radius * std::clamp(ini.r_float(section, "size"), TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        if (ini.line_exist(section, "alpha"))
            b.alpha = std::clamp(ini.r_float(section, "alpha"), 0.f, 1.f);
        b.removed = ini.line_exist(section, "removed") && ini.r_bool(section, "removed");
        if (ini.line_exist(section, "show_ui"))
            b.show_ui = ini.r_bool(section, "show_ui");
    }
#if defined(XR_PLATFORM_ANDROID)
    if (!from)
    {
        g_touch_pack_seen = ini.section_exist("touch") && ini.line_exist("touch", "pack_seen") ? ini.r_string("touch", "pack_seen") : "";
        xr_vector<TouchPackButton> pack;
        touch_pack_buttons(pack);
        for (const auto& n : pack)
        {
            size_t kind = 0;
            while (kind < touchTemplates.size() &&
                (!touchTemplates[kind].mod || 0 != xr_strcmp(IdToActionName(touchTemplates[kind].action), n.action.c_str())))
                ++kind;
            if (kind == touchTemplates.size() || g_touch_pack_seen.find(n.action + ",") != xr_string::npos)
                continue;
            bool have = false;
            for (size_t i = touchBaseCount; i < touchButtons.size(); ++i)
                have |= touchButtons[i].action == touchTemplates[kind].action;
            if (have)
                continue;
            TouchAddButton(kind, n.x, n.y);
            touchButtons.back().radius = TOUCH_BUTTON_RADIUS * std::clamp(n.size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
            touchButtons.back().alpha = std::clamp(n.alpha, 0.f, 1.f);
            Msg("* Касание: в раскладку добавлена новая кнопка %s", n.action.c_str());
        }
    }
#endif
    TouchFitButtons(-1);
    Msg("* Касание: раскладка кнопок прочитана из %s, добавленных кнопок %u", path, u32(touchButtons.size() - touchBaseCount));
}

// Подгонка экранных кнопок: центр -- так, чтобы кнопка целиком была на экране, и наложившиеся друг на друга
// раздвигаются (6.11: кнопки слипались и заходили за край). pinned -- кнопка, которую только что поставил игрок: она
// остаётся на месте, двигаются остальные. Кнопки колеса и убранные не трогаем; кнопки машины и сетевой игры
// видны не вместе с обычными -- с ними не сравниваем.
void CInput::TouchFitButtons(int pinned)
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    if (w < 1.f || h < 1.f)
        return;
    const auto fit = [&](TouchButton& b)
    {
        // Центр -- в пределах экрана, а сама кнопка может уходить за край наполовину (жалоба 15.11: после сетки 6.11 так нельзя было).
        b.x = std::clamp(b.x, 0.f, 1.f);
        b.y = std::clamp(b.y, 0.f, 1.f);
    };
    const auto active = [](const TouchButton& b) { return !b.removed && !b.wheel_only && !b.mp_row; };
    for (auto& b : touchButtons)
        if (active(b))
            fit(b);
    for (int iter = 0; iter < 16; ++iter)
    {
        bool moved = false;
        for (size_t i = 0; i < touchButtons.size(); ++i)
        {
            auto& a = touchButtons[i];
            if (!active(a))
                continue;
            for (size_t j = i + 1; j < touchButtons.size(); ++j)
            {
                auto& c = touchButtons[j];
                if (!active(c) || a.vehicle != c.vehicle || a.mp_only != c.mp_only)
                    continue;
                float dx = (c.x - a.x) * w;
                float dy = (c.y - a.y) * h;
                float d = std::sqrt(dx * dx + dy * dy);
                const float sum = (a.radius + c.radius) * h;
                if (d >= sum * 0.98f)
                    continue;
                if (d < 1.f)
                {
                    dx = 1.f;
                    dy = 0.f;
                    d = 1.f;
                }
                const float push = sum * 1.05f - d;
                const float ux = dx / d, uy = dy / d;
                const bool keepA = pinned == int(i), keepC = pinned == int(j);
                const float shareC = keepC ? 0.f : (keepA ? 1.f : 0.5f);
                const float shareA = keepA ? 0.f : (keepC ? 1.f : 0.5f);
                c.x += ux * push * shareC / w;
                c.y += uy * push * shareC / h;
                a.x -= ux * push * shareA / w;
                a.y -= uy * push * shareA / h;
                fit(a);
                fit(c);
                moved = true;
            }
        }
        if (!moved)
            break;
    }
}

void CInput::TouchLayoutSave(pcstr to, bool remember)
{
    if (!FS.path_exist("$app_data_root$"))
        return;
    string_path path;
    TouchLayoutPath(path);
    if (to)
        xr_strcpy(path, to);
    // Файл пишется заново целиком: удалённые кнопки не должны в нём остаться.
    if (FS.exist(path))
        FS.file_delete(path);
    {
    CInifile ini(path, false, false, true);
    ini.w_float("touch", "alpha", g_touch_alpha);
    ini.w_float("touch", "stick_size", g_touch_stick_size);
    ini.w_float("touch", "stick_alpha", g_touch_stick_alpha);
    ini.w_float("touch", "map_size", g_touch_map_size);
    ini.w_float("touch", "map_alpha", g_touch_map_alpha);
    ini.w_float("touch", "hud_size", g_touch_hud_size);
    ini.w_float("touch", "map_zone_w", g_touch_map_zone_w);
    ini.w_float("touch", "map_zone_h", g_touch_map_zone_h);
    ini.w_float("touch", "hud_zone_w", g_touch_hud_zone_w);
    ini.w_float("touch", "hud_zone_h", g_touch_hud_zone_h);
    ini.w_float("touch", "hud_alpha", g_touch_hud_alpha);
    ini.w_float("touch", "fps_x", g_touch_fps_x);
    ini.w_float("touch", "fps_y", g_touch_fps_y);
    ini.w_float("touch", "fps_scale", g_touch_fps_scale);
    ini.w_s32("touch", "stick_on_touch", g_touch_stick_on_touch);
    ini.w_s32("touch", "aim_latch", g_touch_aim_latch);
    ini.w_s32("touch", "throw_latch", g_touch_throw_latch);
    ini.w_s32("touch", "fire_auto", g_touch_fire_auto);
    ini.w_s32("touch", "stick_autorun", g_touch_stick_autorun);
    ini.w_s32("touch", "use_always", g_touch_use_always);
    ini.w_s32("touch", "lean_latch", g_touch_lean_latch);
    ini.w_s32("touch", "crouch_hold", g_touch_crouch_hold);
    ini.w_s32("touch", "low_latch", g_touch_low_latch);
    ini.w_s32("touch", "fire_nolook", g_touch_fire_nolook);
    ini.w_s32("touch", "aim_nolook", g_touch_aim_nolook);
    ini.w_float("touch", "zone_x", g_touch_zone_x);
    ini.w_float("touch", "zone_y", g_touch_zone_y);
    ini.w_float("touch", "zone_w", g_touch_zone_w);
    ini.w_float("touch", "zone_h", g_touch_zone_h);
    ini.w_float("touch", "stick_x", g_touch_rest_x);
    ini.w_float("touch", "stick_y", g_touch_rest_y);
    ini.w_u32("touch", "added", u32(touchButtons.size() - touchBaseCount));
#if defined(XR_PLATFORM_ANDROID)
    {
        xr_vector<TouchPackButton> pack;
        touch_pack_buttons(pack);
        for (const auto& n : pack)
            for (const auto& t : touchTemplates)
                if (t.mod && 0 == xr_strcmp(IdToActionName(t.action), n.action.c_str()) &&
                    g_touch_pack_seen.find(n.action + ",") == xr_string::npos)
                    g_touch_pack_seen += n.action + ",";
        if (!g_touch_pack_seen.empty())
            ini.w_string("touch", "pack_seen", g_touch_pack_seen.c_str());
    }
#endif
    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        const auto& b = touchButtons[i];
        const auto& d = touchDefaults[i];
        string32 section;
        if (i < touchBaseCount)
            xr_sprintf(section, "button_%u", u32(i));
        else
        {
            xr_sprintf(section, "added_%u", u32(i - touchBaseCount));
            ini.w_u32(section, "kind", b.kind);
            if (b.custom)
            {
                ini.w_s32(section, "key", b.custom_key);
                ini.w_bool(section, "show_menu", b.show_menu);
            }
        }
        if (b.action == kPAUSE || b.action == kQUIT || b.custom)
            ini.w_bool(section, "show_ui", b.show_ui);
        ini.w_float(section, "x", b.x);
        ini.w_float(section, "y", b.y);
        ini.w_float(section, "size", d.radius > 0.f ? b.radius / d.radius : 1.f);
        ini.w_float(section, "alpha", b.alpha);
        if (b.removed)
            ini.w_bool(section, "removed", true);
    }
    }
    if (remember)
        TouchLayoutRemember();
    Msg("* Касание: раскладка кнопок сохранена в %s", path);
}

void CInput::TouchLayoutRemember()
{
    touchSaved.resize(touchButtons.size());
    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        const auto& b = touchButtons[i];
        touchSaved[i] = { b.x, b.y, b.radius, b.alpha, b.added, b.kind, b.removed, b.custom_key, b.show_menu, b.show_ui };
    }
    touchSavedAlpha = g_touch_alpha;
    touchSavedStick[0] = g_touch_stick_size;
    touchSavedStick[1] = g_touch_stick_alpha;
    touchSavedStick[2] = float(g_touch_stick_on_touch);
    touchSavedStick[3] = g_touch_zone_x;
    touchSavedStick[4] = g_touch_zone_y;
    touchSavedStick[5] = g_touch_zone_w;
    touchSavedStick[6] = g_touch_zone_h;
    touchSavedStick[7] = g_touch_rest_x;
    touchSavedStick[8] = g_touch_rest_y;
    touchSavedStick[9] = float(g_touch_aim_latch);
    touchSavedStick[10] = float(g_touch_throw_latch);
    touchSavedStick[11] = float(g_touch_fire_auto);
    touchSavedStick[12] = float(g_touch_stick_autorun);
    touchSavedStick[13] = float(g_touch_use_always);
    touchSavedStick[14] = float(g_touch_lean_latch);
    touchSavedStick[15] = float(g_touch_crouch_hold);
    touchSavedStick[18] = float(g_touch_low_latch);
    touchSavedStick[16] = float(g_touch_fire_nolook);
    touchSavedStick[17] = float(g_touch_aim_nolook);
    touchSavedPanels[0] = g_touch_map_size;
    touchSavedPanels[1] = g_touch_map_alpha;
    touchSavedPanels[2] = g_touch_hud_size;
    touchSavedPanels[3] = g_touch_hud_alpha;
    touchSavedPanels[4] = g_touch_map_zone_w;
    touchSavedPanels[5] = g_touch_map_zone_h;
    touchSavedPanels[6] = g_touch_hud_zone_w;
    touchSavedPanels[7] = g_touch_hud_zone_h;
    touchSavedPanels[8] = g_touch_fps_x;
    touchSavedPanels[9] = g_touch_fps_y;
    touchSavedPanels[10] = g_touch_fps_scale;
}

void CInput::TouchLayoutRevert()
{
    touchButtons.resize(touchBaseCount);
    touchDefaults.resize(touchBaseCount);
    for (size_t i = 0; i < touchSaved.size(); ++i)
    {
        const auto& s = touchSaved[i];
        if (i >= touchBaseCount)
            TouchAddButton(s.kind, s.x, s.y);
        if (i >= touchButtons.size())
            break;
        auto& b = touchButtons[i];
        b.x = s.x;
        b.y = s.y;
        b.radius = s.radius;
        b.alpha = s.alpha;
        b.removed = s.removed;
        b.custom_key = s.key;
        b.show_menu = s.show_menu;
        b.show_ui = s.show_ui;
    }
    g_touch_alpha = touchSavedAlpha;
    g_touch_stick_size = touchSavedStick[0];
    g_touch_stick_alpha = touchSavedStick[1];
    g_touch_stick_on_touch = touchSavedStick[2] != 0.f ? 1 : 0;
    g_touch_zone_x = touchSavedStick[3];
    g_touch_zone_y = touchSavedStick[4];
    g_touch_zone_w = touchSavedStick[5];
    g_touch_zone_h = touchSavedStick[6];
    g_touch_rest_x = touchSavedStick[7];
    g_touch_rest_y = touchSavedStick[8];
    g_touch_aim_latch = touchSavedStick[9] != 0.f ? 1 : 0;
    g_touch_throw_latch = touchSavedStick[10] != 0.f ? 1 : 0;
    g_touch_fire_auto = touchSavedStick[11] != 0.f ? 1 : 0;
    g_touch_stick_autorun = touchSavedStick[12] != 0.f ? 1 : 0;
    g_touch_use_always = touchSavedStick[13] != 0.f ? 1 : 0;
    g_touch_lean_latch = touchSavedStick[14] != 0.f ? 1 : 0;
    g_touch_crouch_hold = touchSavedStick[15] != 0.f ? 1 : 0;
    g_touch_low_latch = touchSavedStick[18] != 0.f ? 1 : 0;
    g_touch_fire_nolook = touchSavedStick[16] != 0.f ? 1 : 0;
    g_touch_aim_nolook = touchSavedStick[17] != 0.f ? 1 : 0;
    g_touch_map_size = touchSavedPanels[0];
    g_touch_map_alpha = touchSavedPanels[1];
    g_touch_hud_size = touchSavedPanels[2];
    g_touch_hud_alpha = touchSavedPanels[3];
    g_touch_map_zone_w = touchSavedPanels[4];
    g_touch_map_zone_h = touchSavedPanels[5];
    g_touch_hud_zone_w = touchSavedPanels[6];
    g_touch_hud_zone_h = touchSavedPanels[7];
    g_touch_fps_x = touchSavedPanels[8];
    g_touch_fps_y = touchSavedPanels[9];
    g_touch_fps_scale = touchSavedPanels[10];
    s_touch_fps_drag = s_touch_fps_pinch = false;
    TouchEditSelect(touchEditSel >= TOUCH_STICK_SEL || touchEditSel < int(touchButtons.size()) ? touchEditSel : -1);
}

bool CInput::TouchLayoutDirty() const
{
    if (touchSaved.size() != touchButtons.size() || !fsimilar(touchSavedAlpha, g_touch_alpha))
        return true;
    if (!fsimilar(touchSavedStick[0], g_touch_stick_size) || !fsimilar(touchSavedStick[1], g_touch_stick_alpha) ||
        (touchSavedStick[2] != 0.f) != (g_touch_stick_on_touch != 0) ||
        !fsimilar(touchSavedStick[3], g_touch_zone_x) || !fsimilar(touchSavedStick[4], g_touch_zone_y) ||
        !fsimilar(touchSavedStick[5], g_touch_zone_w) || !fsimilar(touchSavedStick[6], g_touch_zone_h) ||
        !fsimilar(touchSavedStick[7], g_touch_rest_x) || !fsimilar(touchSavedStick[8], g_touch_rest_y) ||
        (touchSavedStick[9] != 0.f) != (g_touch_aim_latch != 0) ||
        (touchSavedStick[10] != 0.f) != (g_touch_throw_latch != 0) ||
        (touchSavedStick[11] != 0.f) != (g_touch_fire_auto != 0) ||
        (touchSavedStick[12] != 0.f) != (g_touch_stick_autorun != 0) ||
        (touchSavedStick[13] != 0.f) != (g_touch_use_always != 0) ||
        (touchSavedStick[14] != 0.f) != (g_touch_lean_latch != 0) ||
        (touchSavedStick[15] != 0.f) != (g_touch_crouch_hold != 0) ||
        (touchSavedStick[18] != 0.f) != (g_touch_low_latch != 0) ||
        (touchSavedStick[16] != 0.f) != (g_touch_fire_nolook != 0) ||
        (touchSavedStick[17] != 0.f) != (g_touch_aim_nolook != 0) ||
        !fsimilar(touchSavedPanels[0], g_touch_map_size) || !fsimilar(touchSavedPanels[1], g_touch_map_alpha) ||
        !fsimilar(touchSavedPanels[2], g_touch_hud_size) || !fsimilar(touchSavedPanels[3], g_touch_hud_alpha) ||
        !fsimilar(touchSavedPanels[4], g_touch_map_zone_w) || !fsimilar(touchSavedPanels[5], g_touch_map_zone_h) ||
        !fsimilar(touchSavedPanels[6], g_touch_hud_zone_w) || !fsimilar(touchSavedPanels[7], g_touch_hud_zone_h) ||
        !fsimilar(touchSavedPanels[8], g_touch_fps_x) || !fsimilar(touchSavedPanels[9], g_touch_fps_y) ||
        !fsimilar(touchSavedPanels[10], g_touch_fps_scale))
        return true;
    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        const auto& b = touchButtons[i];
        const auto& s = touchSaved[i];
        // Ряд «Снаряжения» раскладывается сам (TouchLayoutWheelRow) и в
        // редакторе не виден -- его место изменением не считаем.
        const bool moved = !b.wheel_only && (!fsimilar(b.x, s.x) || !fsimilar(b.y, s.y));
        if (moved || !fsimilar(b.radius, s.radius) || !fsimilar(b.alpha, s.alpha) || b.added != s.added ||
            b.kind != s.kind || b.removed != s.removed || b.custom_key != s.key || b.show_menu != s.show_menu ||
            b.show_ui != s.show_ui)
            return true;
    }
    return false;
}

void CInput::TouchAddButton(size_t kind, float x, float y)
{
    if (kind >= touchTemplates.size())
        return;
    TouchButton b = touchTemplates[kind];
    b.x = std::clamp(x, 0.f, 1.f);
    b.y = std::clamp(y, 0.f, 1.f);
    b.pressed = false;
    b.latched = false;
    b.releasePending = false;
    b.alpha = 1.f;
    touchButtons.push_back(b);
    touchDefaults.push_back({ b.x, b.y, TOUCH_BUTTON_RADIUS });
}

void CInput::TouchDeleteSelected()
{
    if (touchEditSel < 0 || touchEditSel >= int(touchButtons.size()))
        return;
    auto& b = touchButtons[touchEditSel];
    if (b.latching && b.latched)
        TouchKeyRelease(TouchButtonDik(b));
    b.latched = false;
    // Встроенные кнопки раскладка хранит по номеру -- их не вынимают из
    // списка, а помечают убранными (решение пользователя: удалять можно любую).
    if (touchEditSel < int(touchBaseCount))
        b.removed = true;
    else
    {
        touchButtons.erase(touchButtons.begin() + touchEditSel);
        touchDefaults.erase(touchDefaults.begin() + touchEditSel);
    }
    touchEditDrag = false;
    TouchEditSelect(-1);
}

float CInput::TouchStickRadiusPx() const
{
    return TOUCH_STICK_RADIUS * float(Device.dwHeight) * std::clamp(g_touch_stick_size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
}

void CInput::TouchStickRest(Fvector2& centre, float& radius) const
{
    // Стик в покое -- на своём месте внутри зоны (его двигают в редакторе).
    centre.set(g_touch_rest_x * float(Device.dwWidth), g_touch_rest_y * float(Device.dwHeight));
    radius = TouchStickRadiusPx();
}

Frect CInput::TouchStickZone() const
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    Frect r;
    r.set((g_touch_zone_x - g_touch_zone_w * 0.5f) * w, (g_touch_zone_y - g_touch_zone_h * 0.5f) * h,
        (g_touch_zone_x + g_touch_zone_w * 0.5f) * w, (g_touch_zone_y + g_touch_zone_h * 0.5f) * h);
    return r;
}

void CInput::TouchClampZone()
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    if (w < 1.f || h < 1.f)
        return;
    // Зона не меньше самого стика (с запасом) и не больше экрана.
    const float r = TouchStickRadiusPx();
    g_touch_zone_w = std::clamp(g_touch_zone_w, _min(2.2f * r / w, 1.f), 1.f);
    g_touch_zone_h = std::clamp(g_touch_zone_h, _min(2.2f * r / h, 1.f), 1.f);
    g_touch_zone_x = std::clamp(g_touch_zone_x, g_touch_zone_w * 0.5f, 1.f - g_touch_zone_w * 0.5f);
    g_touch_zone_y = std::clamp(g_touch_zone_y, g_touch_zone_h * 0.5f, 1.f - g_touch_zone_h * 0.5f);
    // Стик в покое -- целиком внутри зоны.
    const float rx = _min(r / w, g_touch_zone_w * 0.5f);
    const float ry = _min(r / h, g_touch_zone_h * 0.5f);
    g_touch_rest_x = std::clamp(g_touch_rest_x, g_touch_zone_x - g_touch_zone_w * 0.5f + rx,
        g_touch_zone_x + g_touch_zone_w * 0.5f - rx);
    g_touch_rest_y = std::clamp(g_touch_rest_y, g_touch_zone_y - g_touch_zone_h * 0.5f + ry,
        g_touch_zone_y + g_touch_zone_h * 0.5f - ry);
}

bool CInput::TouchInStickZone(const Fvector2& pos) const
{
    const Frect r = TouchStickZone();
    return pos.x >= r.left && pos.x <= r.right && pos.y >= r.top && pos.y <= r.bottom;
}

float CInput::TouchStickAlpha() const { return std::clamp(g_touch_stick_alpha * g_touch_alpha, 0.f, 1.f); }
bool CInput::TouchStickAlwaysVisible() const { return g_touch_stick_on_touch == 0; }
bool CInput::TouchStickSelected() const { return touchEditMode && touchEditSel == TOUCH_STICK_SEL; }
bool CInput::TouchMapSelected() const { return touchEditMode && touchEditSel == TOUCH_MAP_SEL; }
bool CInput::TouchHudSelected() const { return touchEditMode && touchEditSel == TOUCH_HUD_SEL; }

Frect CInput::TouchMapRect() const
{
    // Активная зона -- от левого верхнего угла, сужена точками (g_touch_map_zone_w/h).
    Frect r = TouchMapFullRect();
    r.right = r.left + r.width() * std::clamp(g_touch_map_zone_w, TOUCH_ZONE_SHARE_MIN, 1.f);
    r.bottom = r.top + r.height() * std::clamp(g_touch_map_zone_h, TOUCH_ZONE_SHARE_MIN, 1.f);
    return r;
}

Frect CInput::TouchMapFullRect() const
{
    const float k = std::clamp(g_touch_map_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    // Call of Pripyat sizes its minimap by the screen height (zone_map.xml:
    // a square of 0.30 of the height, its centre 0.15 of 768 UI units from the
    // left and from the top), plus the counter box at its right edge. Clear
    // Sky's minimap is a fixed share of the width.
    const float right = ClearSkyMode ? TOUCH_MAP_RIGHT * w : 0.13f * w + 0.135f * h;
    const float bottom = ClearSkyMode ? TOUCH_MAP_BOTTOM * h : 0.285f * h;
    Frect r;
    r.set(0.f, 0.f, right * k, bottom * k);
    return r;
}

// Счётчик патронов -- часть худа: его зона сжимается вместе с худом.
static Frect TouchAmmoFullRect();

// Активная зона худа: от правого края, по высоте -- от опоры худа (низ экрана или, с touch_hud_up, верх).
static Frect TouchHudZoneShrink(Frect r)
{
    r.left = r.right - r.width() * std::clamp(g_touch_hud_zone_w, TOUCH_ZONE_SHARE_MIN, 1.f);
    const float hk = std::clamp(g_touch_hud_zone_h, TOUCH_ZONE_SHARE_MIN, 1.f);
    if (TouchHudUpT() > 0.5f)
        r.bottom = r.top + r.height() * hk;
    else
        r.top = r.bottom - r.height() * hk;
    return r;
}

static Frect TouchAmmoRect() { return TouchHudZoneShrink(TouchAmmoFullRect()); }

static Frect TouchAmmoFullRect()
{
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const float k = std::clamp(g_touch_hud_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
    // Call of Pripyat: the panel is hud_states:back (maingame_16.xml, x 841..1019
    // and y 635..756 of 1024x768), with a small margin left and above; right and
    // bottom go to the screen edge, as in Clear Sky.
    const float left = ClearSkyMode ? TOUCH_AMMO_LEFT : 0.815f;
    const float top = ClearSkyMode ? TOUCH_AMMO_TOP : 0.82f;
    // Худ может стоять вверху: опора и сдвиг те же, что у рисунка.
    float ax, ay, ty;
    TouchHudPlace(TouchHudUpT(), ax, ay, ty);
    Frect r;
    r.set(w - (w - left * w) * k, ay + (top * h + ty - ay) * k,
        w - (w - TOUCH_AMMO_RIGHT * w) * k, ay + (TOUCH_AMMO_BOTTOM * h + ty - ay) * k);
    return r;
}

// В редакторе худ выделяется по той части, что отвечает на касание, -- по
// счётчику патронов (решение пользователя 29.09), а не по всей картинке.
Frect CInput::TouchHudRect() const { return TouchHudZoneShrink(TouchHudFullRect()); }
Frect CInput::TouchHudFullRect() const { return TouchAmmoFullRect(); }

Fvector2 CInput::TouchZonePoint(bool map, int which) const
{
    // Миникарта: по горизонтали -- правый верхний угол зоны, по вертикали -- левый нижний (просьба тестера).
    // Худ -- зеркально: опора справа, а по высоте -- внизу или вверху экрана (touch_hud_up).
    const Frect z = map ? TouchMapRect() : TouchHudRect();
    if (map)
        return which == 0 ? Fvector2().set(z.right, z.top) : Fvector2().set(z.left, z.bottom);
    const bool up = TouchHudUpT() > 0.5f;
    if (which == 0)
        return Fvector2().set(z.left, up ? z.top : z.bottom);
    return Fvector2().set(z.right, up ? z.bottom : z.top);
}
bool CInput::TouchAddMenuOpen() const { return touchEditMode && g_touch_add_menu != 0; }

// Рамка счётчика FPS: по ней его берут пальцем в редакторе; Stats.cpp выводит надпись в её середину.
ENGINE_API Frect TouchFpsRect()
{
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    // Ровно по надписи «000 FPS» (24.10: прежняя рамка была втрое шире текста -- в угол счётчик не вставал).
    const float bh = 0.025f * h * g_touch_fps_scale, bw = bh * g_touch_fps_aspect;
    float cx = w - 0.012f * w - 0.5f * bw, cy = 0.01f * h + 0.5f * bh;
    if (g_touch_fps_x >= 0.f && g_touch_fps_y >= 0.f)
    {
        cx = g_touch_fps_x * w;
        cy = g_touch_fps_y * h;
    }
    Frect r;
    r.set(cx - 0.5f * bw, cy - 0.5f * bh, cx + 0.5f * bw, cy + 0.5f * bh);
    return r;
}

bool CInput::TouchFpsDragging() const { return s_touch_fps_drag; }

bool CInput::TouchButtonHasIcon(const TouchButton&)
{
    // Значки теперь у всех кнопок (HUDManager.cpp, TouchIconFor): подпись на
    // самой кнопке в игре не видна -- текстура кнопки ложится поверх неё.
    return true;
}

// Меню «Добавить кнопки»: полоса посередине экрана, шаблоны -- сеткой в
// семь столбцов, подпись под каждым.
Frect CInput::TouchAddMenuRect() const
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    Frect r;
    // Шаблонов много -- меню всегда высокое и листается пальцем (touchAddScroll).
    r.set(0.18f * w, 0.24f * h, 0.82f * w, 0.99f * h);
    return r;
}

// Строки меню: высота ряда и размер прокручиваемой области.
static void TouchAddMenuLayout(const Frect& r, size_t kinds, float& area_top, float& area_h, float& row_h, float& content_h)
{
    constexpr size_t columns = 7;
    const size_t rows = _max((kinds + columns - 1) / columns, size_t(1));
    area_top = r.top + 0.14f * r.height(); // сверху -- заголовок
    area_h = r.bottom - area_top;
    row_h = std::clamp(area_h / float(rows), 0.145f * float(Device.dwHeight), 0.20f * float(Device.dwHeight));
    content_h = row_h * float(rows);
}

void CInput::TouchAddMenuCell(size_t k, Fvector2& centre, float& radius) const
{
    const Frect r = TouchAddMenuRect();
    constexpr size_t columns = 7;
    float area_top, area_h, rh, content_h;
    TouchAddMenuLayout(r, touchMenuKinds.size(), area_top, area_h, rh, content_h);
    touchAddScroll = std::clamp(touchAddScroll, 0.f, _max(content_h - area_h, 0.f));
    const float cw = (r.width() - TouchAddMenuBarRect().width()) / float(columns);
    const size_t col = k % columns;
    const size_t row = k / columns;
    radius = _min(cw * 0.30f, rh * 0.30f);
    centre.set(r.left + cw * (float(col) + 0.5f), area_top + rh * float(row) + rh * 0.40f - touchAddScroll);
}

Frect CInput::TouchAddMenuBarRect() const
{
    const Frect m = TouchAddMenuRect();
    float area_top, area_h, rh, content_h;
    TouchAddMenuLayout(m, touchMenuKinds.size(), area_top, area_h, rh, content_h);
    Frect b;
    if (content_h <= area_h + 1.f)
        b.set(m.right, area_top, m.right, m.bottom);
    else
        b.set(m.right - 0.016f * float(Device.dwWidth), area_top, m.right, m.bottom);
    return b;
}

bool CInput::TouchAddMenuCellVisible(size_t k) const
{
    Fvector2 c;
    float r;
    TouchAddMenuCell(k, c, r);
    const Frect m = TouchAddMenuRect();
    float area_top, area_h, rh, content_h;
    TouchAddMenuLayout(m, touchMenuKinds.size(), area_top, area_h, rh, content_h);
    return c.y - r >= area_top - 1.f && c.y + r * 1.7f <= m.bottom + 1.f;
}

// Полоса прокрутки: положение (0..1) и доля видимой части; -1 -- прокрутка не нужна.
float CInput::TouchAddMenuScrollShare(float& view_share) const
{
    const Frect m = TouchAddMenuRect();
    float area_top, area_h, rh, content_h;
    TouchAddMenuLayout(m, touchMenuKinds.size(), area_top, area_h, rh, content_h);
    if (content_h <= area_h + 1.f)
        return -1.f;
    view_share = area_h / content_h;
    return touchAddScroll / (content_h - area_h);
}

void CInput::TouchLayoutReset()
{
    touchButtons.resize(touchBaseCount);
    touchDefaults.resize(touchBaseCount);
    g_touch_stick_size = 1.f;
    g_touch_stick_alpha = 1.f;
    g_touch_stick_on_touch = 1;
    g_touch_aim_latch = 1;
    g_touch_throw_latch = 0;
    g_touch_fire_auto = 1;
    g_touch_stick_autorun = 1;
    g_touch_use_always = 0;
    g_touch_lean_latch = 1;
    g_touch_crouch_hold = 0;
    g_touch_low_latch = 1;
    g_touch_fire_nolook = 0;
    g_touch_aim_nolook = 0;
    g_touch_zone_x = TOUCH_STICK_REST_X;
    g_touch_zone_y = TOUCH_STICK_REST_Y;
    g_touch_zone_w = TOUCH_ZONE_W;
    g_touch_zone_h = TOUCH_ZONE_H;
    g_touch_rest_x = TOUCH_STICK_REST_X;
    g_touch_rest_y = TOUCH_STICK_REST_Y;
    g_touch_map_size = g_touch_map_alpha = 1.f;
    g_touch_hud_size = g_touch_hud_alpha = 1.f;
    g_touch_map_zone_w = g_touch_map_zone_h = g_touch_hud_zone_w = g_touch_hud_zone_h = 1.f;
    g_touch_fps_x = g_touch_fps_y = -1.f;
    g_touch_fps_scale = 1.f;
    TouchLayoutResetButtons();
#if defined(XR_PLATFORM_ANDROID)
    // «Сбросить» -- к раскладке по умолчанию, которая поставляется с игрой (с кнопками «Выход» и «Быстрое сохранение»,
    // добавленными поверх встроенных): иначе они пропадали, а вернуть их можно было только вручную (28.10).
    TouchLayoutLoadDefault();
#endif
}
static_assert(true);

void CInput::TouchLayoutResetButtons()
{
    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        auto& b = touchButtons[i];
        const auto& d = touchDefaults[i];
        b.x = d.x;
        b.y = d.y;
        b.radius = d.radius;
        b.alpha = 1.f;
    }
    g_touch_alpha = 1.f;
    if (touchEditSel >= 0)
        TouchEditSelect(touchEditSel);
}

void CInput::TouchEditSelect(int index)
{
    touchEditSel = index;
    g_touch_sel_index = index;
    // «Удалить» доступна для любой кнопки (стик -- не кнопка).
    g_touch_sel_added = index >= 0 && index < int(touchButtons.size()) ? 1 : 0;
    {
        const int act = index >= 0 && index < int(touchButtons.size()) ? int(touchButtons[index].action) : -1;
        // 1 -- «Прицеливание», 2 -- «Огонь», 3 -- «Использовать», 4 -- наклон.
        g_touch_sel_kind = act == int(kWPN_ZOOM) ? 1 : act == int(kWPN_FIRE) ? 2 : act == int(kUSE) ? 3 :
            (act == int(kL_LOOKOUT) || act == int(kR_LOOKOUT)) ? 4 :
            (act == int(kCROUCH) && touchButtons[index].toggle) ? 5 :
            (act == int(kCROUCH) && touchButtons[index].low_hold) ? 6 : 0;
    }
    g_touch_sel_custom = g_touch_sel_added && touchButtons[index].custom ? 1 : 0;
    g_touch_sel_key = g_touch_sel_custom ? touchButtons[index].custom_key : -1;
    g_touch_sel_menu = g_touch_sel_custom && touchButtons[index].show_menu ? 1 : 0;
    {
        const bool ui_btn = g_touch_sel_added &&
            (touchButtons[index].action == kPAUSE || touchButtons[index].action == kQUIT || touchButtons[index].custom);
        g_touch_sel_ui_btn = ui_btn ? 1 : 0;
        g_touch_sel_ui = ui_btn ? (touchButtons[index].show_ui ? 1 : 0) : 1;
    }
    if (index == TOUCH_STICK_SEL)
    {
        touchEditSize = g_touch_sel_size = g_touch_stick_size;
        touchEditAlpha = g_touch_sel_alpha = g_touch_stick_alpha;
        return;
    }
    if (index == TOUCH_MAP_SEL || index == TOUCH_HUD_SEL)
    {
        const bool map = index == TOUCH_MAP_SEL;
        touchEditSize = g_touch_sel_size = map ? g_touch_map_size : g_touch_hud_size;
        touchEditAlpha = g_touch_sel_alpha = map ? g_touch_map_alpha : g_touch_hud_alpha;
        return;
    }
    if (index < 0 || index >= int(touchButtons.size()))
        return;
    const auto& b = touchButtons[index];
    const auto& d = touchDefaults[index];
    touchEditSize = g_touch_sel_size = d.radius > 0.f ? b.radius / d.radius : 1.f;
    touchEditAlpha = g_touch_sel_alpha = b.alpha;
}

// Раз в кадр: открыт ли редактор, не двинули ли ползунки меню.

#if defined(XR_PLATFORM_ANDROID)
// Файл раскладки (23.10): «Сохранить файл раскладки» / «Загрузить файл раскладки» в редакторе. Номера встроенных
// кнопок и шаблонов у частей разные (у ЧН есть «Приказ атаковать»), поэтому в переносимом файле кнопка названа
// подписью и действием. Встроенная кнопка, которой в файле нет, при загрузке убирается -- как у игрока, который
// сохранил раскладку в части без неё (решение пользователя).
ENGINE_API int g_touch_export = 0;
ENGINE_API int g_touch_import = 0;

static void touch_activity_call(pcstr method, pcstr arg)
{
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = env ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    if (!activity)
        return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, method, "(Ljava/lang/String;)V"))
    {
        jstring s = env->NewStringUTF(arg);
        env->CallVoidMethod(activity, id, s);
        env->DeleteLocalRef(s);
    }
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

static void touch_portable_path(string_path& path, pcstr name)
{
    FS.update_path(path, "$app_data_root$", name);
    for (char* c = path; *c; ++c)
        if (*c == '\\')
            *c = '/';
}

// Имя кнопки в переносимом файле: подпись и действие; повтор -- с номером.
static xr_string touch_button_key(const CInput::TouchButton& b, xr_map<xr_string, int>& seen)
{
    xr_string key = b.caption ? b.caption : "-";
    key += ":";
    pcstr action = IdToActionName(b.action);
    key += action ? action : "-";
    if (b.custom)
        key += ":custom";
    const int n = seen[key]++;
    if (n)
    {
        string16 tail;
        xr_sprintf(tail, "#%d", n);
        key += tail;
    }
    return key;
}

static void touch_copy_section(CInifile& from, pcstr from_sect, CInifile& to, pcstr to_sect, pcstr skip = nullptr)
{
    for (const auto& item : from.r_section(from_sect).Data)
        if (!skip || xr_strcmp(item.first, skip))
            to.w_string(to_sect, item.first.c_str(), item.second.c_str());
}

void CInput::TouchLayoutExport()
{
    string_path normal, portable;
    touch_portable_path(normal, "touch_layout_export_tmp.ltx");
    touch_portable_path(portable, "touch_layout_export.ltx");
    TouchLayoutSave(normal, false);
    {
        remove(portable);
        CInifile src(normal, true, true, false);
        CInifile dst(portable, false, false, true);
        dst.w_string("touch_file", "format", "portable 1");
        touch_copy_section(src, "touch", dst, "touch", "added");
        xr_map<xr_string, int> seen;
        for (size_t i = 0; i < touchBaseCount; ++i)
        {
            string32 sect;
            xr_sprintf(sect, "button_%u", u32(i));
            const xr_string key = "base:" + touch_button_key(touchButtons[i], seen);
            if (src.section_exist(sect))
                touch_copy_section(src, sect, dst, key.c_str());
        }
        xr_map<xr_string, int> seen_tpl;
        u32 added = 0;
        for (size_t i = touchBaseCount; i < touchButtons.size(); ++i)
        {
            string32 sect, out;
            xr_sprintf(sect, "added_%u", u32(i - touchBaseCount));
            xr_sprintf(out, "added_%u", added++);
            if (!src.section_exist(sect))
                continue;
            touch_copy_section(src, sect, dst, out, "kind");
            xr_map<xr_string, int> once;
            dst.w_string(out, "template", touch_button_key(touchTemplates[touchButtons[i].kind], once).c_str());
        }
        dst.w_u32("touch", "added", added);
    }
    remove(normal);
    Msg("* Касание: раскладка для файла -- %s", portable);
    touch_activity_call("touchLayoutExport", portable);
}

// Переносимый файл -> раскладка этой части (обычный формат) -> TouchLayoutLoad. removeMissing: встроенные кнопки, которых
// нет в файле, убираются (импорт игрока) или остаются как есть (раскладка по умолчанию из другой части игры).
bool CInput::TouchLayoutImportFile(pcstr portable, bool removeMissing)
{
    string_path normal;
    touch_portable_path(normal, "touch_layout_import_tmp.ltx");
    remove(normal);
    bool ok = false;
    {
        CInifile src(portable, true, true, false);
        if (src.section_exist("touch"))
        {
            ok = true;
            CInifile dst(normal, false, false, true);
            touch_copy_section(src, "touch", dst, "touch", "added");
            xr_map<xr_string, int> seen;
            u32 missing = 0;
            for (size_t i = 0; i < touchBaseCount; ++i)
            {
                string32 sect;
                xr_sprintf(sect, "button_%u", u32(i));
                const xr_string key = "base:" + touch_button_key(touchButtons[i], seen);
                if (src.section_exist(key.c_str()))
                    touch_copy_section(src, key.c_str(), dst, sect);
                else if (removeMissing)
                {
                    dst.w_bool(sect, "removed", true);
                    ++missing;
                }
            }
            xr_map<xr_string, u32> kinds;
            for (size_t k = 0; k < touchTemplates.size(); ++k)
            {
                xr_map<xr_string, int> once;
                kinds.emplace(touch_button_key(touchTemplates[k], once), u32(k));
            }
            const u32 count = std::min<u32>(src.line_exist("touch", "added") ? src.r_u32("touch", "added") : 0, 128u);
            u32 added = 0, skipped = 0;
            for (u32 j = 0; j < count; ++j)
            {
                string32 sect, out;
                xr_sprintf(sect, "added_%u", j);
                if (!src.section_exist(sect) || !src.line_exist(sect, "template"))
                    continue;
                const auto it = kinds.find(src.r_string(sect, "template"));
                if (it == kinds.end())
                {
                    ++skipped;
                    continue;
                }
                xr_sprintf(out, "added_%u", added++);
                touch_copy_section(src, sect, dst, out, "template");
                dst.w_u32(out, "kind", it->second);
            }
            dst.w_u32("touch", "added", added);
            Msg("* Касание: файл раскладки -- встроенных кнопок нет в файле %u (убраны), добавленных не из этой части %u",
                missing, skipped);
        }
    }
    if (ok)
    {
        TouchLayoutLoad(normal);
        TouchEditSelect(-1);
    }
    else
        Msg("! Касание: файл -- не раскладка (%s)", portable);
    remove(normal);
    return ok;
}

void CInput::TouchLayoutImportPoll()
{
    string_path portable;
    touch_portable_path(portable, "touch_layout_import.ltx");
    if (access(portable, R_OK) != 0)
        return;
    const bool ok = TouchLayoutImportFile(portable, true);
    remove(portable);
    if (!ok)
        Msg("! Касание: выбранный файл -- не раскладка");
}

// Раскладка по умолчанию (25.10): у игрока своей ещё нет -- берём ту, что поставляется с игрой (configs\touch_layout_default.ltx).
// Уже сохранённую раскладку не трогаем.
bool CInput::TouchLayoutLoadDefault()
{
    string_path src;
    if (!FS.exist(src, "$game_config$", "touch_layout_default.ltx"))
    {
        Msg("* Касание: раскладки по умолчанию в игре нет");
        return false;
    }
    IReader* r = FS.r_open(src);
    if (!r)
        return false;
    string_path copy;
    touch_portable_path(copy, "touch_layout_default_tmp.ltx");
    remove(copy);
    {
        FILE* f = fopen(copy, "wb");
        if (!f)
        {
            FS.r_close(r);
            return false;
        }
        fwrite(r->pointer(), 1, size_t(r->length()), f);
        fclose(f);
    }
    FS.r_close(r);
    const bool ok = TouchLayoutImportFile(copy, false);
    remove(copy);
    Msg("* Касание: раскладка по умолчанию %s", ok ? "применена" : "не применилась");
    return ok;
}
#endif

// Действия модов (ui_keybinding.xml): каждое -- кнопка в нижнем ряду колеса «Снаряжение» и шаблон «Добавить кнопки».
// Без мода их нет, и кнопок тоже. Зовётся раз, когда файловая система уже готова, до чтения раскладки: кнопки
// встают после встроенных, раскладка хранит их по номеру.
void CInput::TouchAddModActions()
{
    xr_vector<std::pair<EGameActions, pcstr>> modActions;
    xr_vector<std::pair<xr_string, xr_string>> found;
    ModActionsScan(found);
    int fkey = SDL_SCANCODE_F13;
    for (const auto& [cid, exe] : found)
    {
        if (!ActionNameToPtr(exe.c_str(), true))
            continue;
        const EGameActions id = ActionNameToId(exe.c_str(), true);
        if (!IsModAction(id))
            continue;
        bool dup = false;
        for (const auto& m : modActions)
            dup |= m.first == id;
        if (dup)
            continue;
        if (fkey <= SDL_SCANCODE_F24)
            ModActionEnsureBinding(id, fkey++);
        modActions.emplace_back(id, xr_strdup(cid.c_str()));
    }
    if (modActions.empty())
        return;

    for (const auto& [id, cap] : modActions)
    {
        string_path ic;
        xr_sprintf(ic, "ui\\ui_touch_ic_mod_%s.dds", IdToActionName(id));
        const bool text = !FS.exist("$game_textures$", ic);

        TouchButton b{ id, cap, 0.5f, 0.88f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false,
            true, true };
        b.mp_row = true;
        b.mod = true;
        b.mod_text = text;
        touchButtons.push_back(b);
        touchDefaults.push_back({ b.x, b.y, b.radius });

        TouchButton t{ id, cap, 0.5f, 0.5f, TOUCH_BUTTON_RADIUS, false, 0, 0, false, 0, false, false, false, false,
            false, true };
        t.added = true;
        t.mod = true;
        t.mod_text = text;
        t.kind = u8(touchTemplates.size());
        touchTemplates.push_back(t);
        touchMenuKinds.push_back(t.kind);
    }
    touchBaseCount = touchButtons.size();
    Msg("* Касание: кнопок действий мода: %zu", modActions.size());
}

void CInput::TouchEditUpdate()
{
    if (!touchLayoutLoaded && FS.path_exist("$app_data_root$"))
    {
        TouchAddModActions();

        touchLayoutLoaded = true;
#if defined(XR_PLATFORM_ANDROID)
        {
            string_path own;
            TouchLayoutPath(own);
            if (access(own, F_OK) != 0)
                TouchLayoutLoadDefault();
            else
                TouchLayoutLoad();
        }
#else
        TouchLayoutLoad();
#endif
        TouchLayoutRemember();
    }

    // Сброс -- только на экране: в файл раскладка попадает по «Сохранить».
    if (g_touch_reset)
    {
        g_touch_reset = 0;
        TouchLayoutReset();
    }
    if (g_touch_save)
    {
        g_touch_save = 0;
        TouchLayoutSave();
    }
#if defined(XR_PLATFORM_ANDROID)
    if (g_touch_export)
    {
        g_touch_export = 0;
        TouchLayoutExport();
    }
    if (g_touch_import)
    {
        g_touch_import = 0;
        string_path target;
        touch_portable_path(target, "touch_layout_import.ltx");
        remove(target);
        touch_activity_call("touchLayoutImport", target);
    }
    {
        // Файл кладёт MainActivity (копия выбранного игроком); проверка -- раз в полсекунды.
        // Часы системы: время движка стоит, пока открыто окно выбора файла.
        static u32 next_check = 0;
        const u32 now = SDL_GetTicks();
        if (now >= next_check)
        {
            next_check = now + 500;
            TouchLayoutImportPoll();
        }
    }
#endif
    if (g_touch_revert)
    {
        g_touch_revert = 0;
        TouchLayoutRevert();
    }
    if (g_touch_delete)
    {
        g_touch_delete = 0;
        TouchDeleteSelected();
    }
    if (!touchEditMode)
        g_touch_add_menu = 0;
    g_touch_dirty = touchLayoutLoaded && TouchLayoutDirty() ? 1 : 0;

    const bool edit = g_touch_edit != 0;
    if (edit != touchEditMode)
    {
        touchEditMode = edit;
        touchEditDrag = false;
        TouchEditSelect(-1);
        if (edit)
            TouchReleaseAll();
        Msg("* Касание: редактор раскладки %s", edit ? "открыт" : "закрыт");
    }

    if (!touchEditMode || touchEditSel < 0)
        return;

    if (touchEditSel == TOUCH_STICK_SEL)
    {
        if (!fsimilar(g_touch_sel_size, touchEditSize))
        {
            g_touch_stick_size = touchEditSize = std::clamp(g_touch_sel_size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
            TouchClampZone(); // стик вырос -- зона и его место вслед
        }
        if (!fsimilar(g_touch_sel_alpha, touchEditAlpha))
            g_touch_stick_alpha = touchEditAlpha = std::clamp(g_touch_sel_alpha, 0.f, 1.f);
        return;
    }
    if (touchEditSel == TOUCH_MAP_SEL || touchEditSel == TOUCH_HUD_SEL)
    {
        const bool map = touchEditSel == TOUCH_MAP_SEL;
        if (!fsimilar(g_touch_sel_size, touchEditSize))
            {
                // Миникарта и худ -- до TOUCH_PANEL_SIZE_MAX; ползунок встаёт на то, что применено.
                (map ? g_touch_map_size : g_touch_hud_size) = touchEditSize = std::clamp(g_touch_sel_size, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
                g_touch_sel_size = touchEditSize;
            }
        if (!fsimilar(g_touch_sel_alpha, touchEditAlpha))
            (map ? g_touch_map_alpha : g_touch_hud_alpha) = touchEditAlpha = std::clamp(g_touch_sel_alpha, 0.f, 1.f);
        return;
    }
    if (touchEditSel >= int(touchButtons.size()))
        return;

    auto& b = touchButtons[touchEditSel];
    const auto& d = touchDefaults[touchEditSel];
    if (b.custom && g_touch_sel_key != b.custom_key)
        b.custom_key = g_touch_sel_key;
    if (b.custom && (g_touch_sel_menu != 0) != b.show_menu)
        b.show_menu = g_touch_sel_menu != 0;
    if ((b.action == kPAUSE || b.action == kQUIT || b.custom) && (g_touch_sel_ui != 0) != b.show_ui)
        b.show_ui = g_touch_sel_ui != 0;
    if (!fsimilar(g_touch_sel_size, touchEditSize))
    {
        touchEditSize = std::clamp(g_touch_sel_size, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        b.radius = d.radius * touchEditSize;
    }
    if (!fsimilar(g_touch_sel_alpha, touchEditAlpha))
    {
        touchEditAlpha = std::clamp(g_touch_sel_alpha, 0.f, 1.f);
        b.alpha = touchEditAlpha;
    }
}

bool CInput::TouchControlsVisible() const
{
    // Взялись за клавиатуру -- экранные кнопки уходят и перестают вмешиваться.
    //
    // They do more than take up room: TouchApplyModes rewrites the crouch,
    // walk and sprint keys every frame from the state of the screen controls,
    // and that overwrote what the keyboard had just said. Holding Ctrl
    // crouched the player for a moment and stood him back up, which is exactly
    // what it looks like when two things write the same key.
    return touchEditMode || (touchInGameplay && touchWasLast);
}

bool CInput::TouchStick(Fvector2& centre, Fvector2& position, float& radius) const
{
    if (!touchStickHeld)
        return false;
    centre = touchStickCentre;
    position = touchStickPos;
    radius = touchStickRadius;
    return true;
}

// Видна ли кнопка сейчас. Внутри колеса от обычных кнопок остаётся только
// оно само: стик, угол миникарты и счётчик патронов -- не кнопки, они живут
// своими зонами и работают по-прежнему.
void CInput::TouchSetAttackOrderReady(bool ready)
{
    touchAttackOrderReady = ready;
    // Копия кнопки приказа -- в верхнем ряду «Снаряжения».
    bool changed = false;
    for (auto& b : touchButtons)
        if (b.wheel_only && b.action == kALIFE_CMD && b.available != ready)
        {
            b.available = ready;
            changed = true;
        }
    if (changed)
        TouchLayoutWheelRow();
}

bool CInput::TouchScoresHeld() const
{
    for (const auto& b : touchButtons)
        if (b.action == kSCORES && b.pressed && !b.releasePending)
            return true;
    return false;
}

bool CInput::TouchButtonVisible(const TouchButton& b) const
{
    if (b.removed)
        return false;
    // Рации в сетевой игре убраны (решение пользователя) -- и добавленные
    // раньше игроком тоже.
    if (b.action == kSPEECH_MENU_0 || b.action == kSPEECH_MENU_1)
        return false;
    if (touchEditMode)
        return !b.wheel_only;
    if (TouchTalkButtons())
        return ((b.action == kPAUSE || b.action == kQUIT) && b.show_ui) || (b.custom && b.show_ui && b.custom_key >= 0);
    // Главное меню: только «свои клавиши», которым это разрешено.
    if (TouchMenuButtons())
        return b.custom && b.show_menu && b.custom_key >= 0;

    if (b.mp_only && (!g_pGamePersistent || !g_pGameLevel ||
        !xr_strcmp(g_pGamePersistent->m_game_params.m_game_type, "single")))
        return false;
    // «Список игроков» зажат -- на экране только он (решение пользователя).
    if (TouchScoresHeld() && b.action != kSCORES)
        return false;
    if (touchSpectator)
    {
        if (b.opens_wheel)
            return true;
        if (b.wheel_only)
            return touchWheelOpen && b.mp_row && TouchWheelRowVisible(b);
        if (b.mp_only)
            return !touchWheelOpen;
        if (b.action == kWPN_FIRE)
            return true;
        if (b.action == kJUMP || b.action == kWPN_ZOOM)
            return !touchWheelOpen;
        return false;
    }
    if (b.vehicle && !touchInVehicle)
        return false;
    if (b.action == kUSE && !b.added)
        return (touchUseIcon != TouchUseIcon::None || g_touch_use_always) && !touchWheelOpen;
    if (b.action == kALIFE_CMD && !b.wheel_only)
        return touchAttackOrderReady && !touchWheelOpen;
    // За рулём из колеса остаются только фонарик (он же фары) и ночное
    // зрение: оружия в руках нет, и прочее принадлежит ему.
    if (b.wheel_only)
        return touchWheelOpen && TouchWheelRowVisible(b);

    // Стрелять и целиться нечем -- незачем и кнопки показывать. Огонь
    // остаётся и в колесе, прицел -- нет: целиться сквозь него некуда.
    if (b.action == kWPN_FIRE)
        return touchCanFire;
    if (b.action == kWPN_ZOOM)
        return touchCanAim && !touchWheelOpen;

    if (b.opens_wheel)
        return true;
    if (touchWheelOpen)
        return TouchStaysWithWheel(b);
    return true;
}

bool CInput::TouchStaysWithWheel(const TouchButton& b) const
{
    if (b.wheel_only || b.vehicle)
        return false;
    if (b.action != kCROUCH && b.action != kJUMP && b.action != kL_LOOKOUT && b.action != kR_LOOKOUT)
        return false;

    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const Fvector2 c{ b.x * w, b.y * h };
    const float r = b.radius * h;
    const auto overlaps = [&](const Fvector2& centre, float radius)
    {
        return c.distance_to(centre) < r + radius;
    };

    // Кольцо -- круг до внешнего радиуса (середина тоже его: касание там закрывает колесо).
    if (overlaps(Fvector2{ w * 0.5f, h * 0.5f }, TouchWheelOuter()))
        return false;
    if (TouchQuickSlotsVisible())
    {
        for (int q = 0; q < TOUCH_QUICK_SLOTS; ++q)
        {
            Fvector2 qc;
            float qr;
            TouchQuickSlot(q, qc, qr);
            if (overlaps(qc, qr))
                return false;
        }
    }
    for (const auto& row : touchButtons)
    {
        if (row.wheel_only && !row.removed && TouchWheelRowVisible(row) &&
            overlaps(Fvector2{ row.x * w, row.y * h }, row.radius * h))
            return false;
    }
    return true;
}

bool CInput::TouchWheelRowVisible(const TouchButton& b) const
{
    if (!b.wheel_only || !b.available)
        return false;
    if (b.mp_row)
        return !touchInVehicle && TouchButtonDik(b) != -1;
    if (b.vehicle)
        return touchInVehicle;
    return !touchInVehicle || b.action == kTORCH || b.action == kNIGHT_VISION;
}

// Ряд поверху «Снаряжения» раскладывается по числу видимых кнопок: состав
// меняется от того, что в руках, и от машины. Машинные кнопки считались и
// пешком (их место оставалось пустым) -- ряд съезжал вбок.
void CInput::TouchLayoutWheelRow()
{
    // Два ряда: поверху -- предметы и машина, понизу -- сетевая игра. Каждый
    // по центру, по числу видимых кнопок. Шаг -- по высоте экрана (кнопки
    // круглые, радиус тоже от высоты), но не шире экрана.
    const float aspect = float(Device.dwHeight) / float(std::max(Device.dwWidth, 1u));
    for (const bool bottom : { false, true })
    {
        int visible = 0;
        for (const auto& b : touchButtons)
            if (b.mp_row == bottom && TouchWheelRowVisible(b))
                ++visible;
        if (!visible)
            continue;

        float span = 0.085f;
        if (bottom)
        {
            span = (2.f * TOUCH_BUTTON_RADIUS + 0.03f) * aspect;
            span = std::min(span, 0.92f / float(visible));
        }
        float x = 0.5f - span * float(visible - 1) * 0.5f;
        // По высоте -- ровно посередине между краем экрана и краем кольца
        // (решение пользователя): кольцо -- от центра экрана на TouchWheelOuter.
        const float gap = 0.5f - TouchWheelOuter() / float(std::max(Device.dwHeight, 1u));
        const float y = bottom ? 1.f - gap * 0.5f : gap * 0.5f;
        for (auto& b : touchButtons)
        {
            if (b.mp_row != bottom || !TouchWheelRowVisible(b))
                continue;
            b.x = x;
            b.y = y;
            x += span;
        }
    }
}

pcstr CInput::TouchActionCaption(EGameActions action) const
{
    for (const auto* list : { &touchButtons, &touchTemplates })
        for (const auto& b : *list)
            if (b.action == action && !b.custom && b.caption && b.caption[0])
                return b.caption;
    return nullptr;
}

void CInput::TouchSetMpAbilities(u32 mask)
{
    static const EGameActions order[] = { kCHAT, kCHAT_TEAM, kSCORES, kBUY, kSKIN, kTEAM, kSPEECH_MENU_0,
        kSPEECH_MENU_1, kVOTE_BEGIN, kVOTEYES, kVOTENO, kSHOW_ADMIN_MENU, kARTEFACT };
    bool changed = false;
    for (auto& b : touchButtons)
    {
        if (!b.mp_row)
            continue;
        for (u32 k = 0; k < std::size(order); ++k)
            if (order[k] == b.action)
            {
                const bool on = ((mask >> k) & 1) && order[k] != kSPEECH_MENU_0 && order[k] != kSPEECH_MENU_1;
                changed |= b.available != on;
                b.available = on;
            }
    }
    if (changed)
        TouchLayoutWheelRow();
}

void CInput::TouchQuickSlot(int index, Fvector2& centre, float& radius) const
{
    const float h = float(Device.dwHeight);
    radius = TOUCH_BUTTON_RADIUS * h; // как у обычной кнопки
    // Сразу за кольцом, по диагонали: правее-выше, правее-ниже, левее-выше,
    // левее-ниже. Угол 35 градусов от горизонтали.
    const float d = TouchWheelOuter() + radius + 0.02f * h;
    const float dx = d * 0.8192f;
    const float dy = d * 0.5736f;
    const float sx = index < 2 ? 1.f : -1.f;
    const float sy = (index % 2 == 0) ? -1.f : 1.f;
    centre.set(float(Device.dwWidth) * 0.5f + sx * dx, h * 0.5f + sy * dy);
}

int CInput::TouchTakeQuickUse()
{
    if (touchQuickUse.empty())
        return -1;
    const int slot = touchQuickUse.front();
    touchQuickUse.erase(touchQuickUse.begin());
    return slot;
}

bool CInput::TouchMouseEdit(const SDL_Event& event)
{
    constexpr SDL_FingerID MOUSE_FINGER = 0x4D4F5553; // не пересекается с настоящими пальцами
    const auto at = [](int x, int y) { return Fvector2().set(float(x), float(y)); };
    switch (event.type)
    {
    case SDL_MOUSEBUTTONDOWN:
    {
        if (event.button.button != SDL_BUTTON_LEFT)
            return false;
        const Fvector2 pos = at(event.button.x, event.button.y);
        // Панель сверху -- интерфейс, как обычно; меню «Добавить кнопку» --
        // наше (его рисует и обслуживает сам движок), мышь работает в нём так
        // же, как палец: выбор кнопки и закрытие касанием мимо.
        if (TouchInEditPanel(pos) && !TouchAddMenuOpen())
            return false;
        TouchNotePhysicalInput();
        SetCurrentInputType(KeyboardMouse);
        touchMouseEditing = true;
        TouchFingerDown(MOUSE_FINGER, pos, false);
        return true;
    }
    case SDL_MOUSEMOTION:
        if (!touchMouseEditing)
            return false;
        TouchFingerMove(MOUSE_FINGER, at(event.motion.x, event.motion.y), false);
        return true;
    case SDL_MOUSEBUTTONUP:
        if (event.button.button != SDL_BUTTON_LEFT || !touchMouseEditing)
            return false;
        touchMouseEditing = false;
        TouchFingerUp(MOUSE_FINGER, at(event.button.x, event.button.y), false);
        return true;
    case SDL_MOUSEWHEEL:
    {
        int mx, my;
        SDL_GetMouseState(&mx, &my);
        if (touchEditSel < 0 || TouchInEditPanel(at(mx, my)))
            return false;
        // Колесо -- размер выбранного: кнопки, стика, миникарты, худа.
        const float k = 1.f + 0.06f * event.wheel.preciseY;
        g_touch_sel_size = std::clamp(g_touch_sel_size * k, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        return true;
    }
    default: return false;
    }
}

bool CInput::TouchInEditPanel(const Fvector2& pos) const
{
    const float fx = pos.x / float(Device.dwWidth);
    const float fy = pos.y / float(Device.dwHeight);
    const Frect& p = g_touch_edit_panel;
    return fx >= p.left && fx <= p.right && fy >= p.top && fy <= p.bottom;
}

float CInput::TouchWheelOuter() const { return 0.32f * float(Device.dwHeight); }
// Доля внутреннего радиуса взята из разметки Enhanced Edition
// (wheel_menu_16.xml, inner_radius_ratio): кольцо там заметно уже, чем было у
// нас, и значок в секторе от этого встаёт на своё место.
float CInput::TouchWheelInner() const { return 0.57f * TouchWheelOuter(); }

void CInput::TouchSetVehicle(bool in_vehicle)
{
    if (touchInVehicle == in_vehicle)
        return;
    touchInVehicle = in_vehicle;
    // Команды, поданные в прошлой машине, новой не нужны.
    touchCommands.clear();
    // Пешие режимы в машине держат не те клавиши (см. TouchApplyModes) --
    // отпускаем сразу, не дожидаясь следующего движения стика.
    TouchApplyModes();
    // В машине и пешком в ряду «Снаряжения» разные кнопки.
    TouchLayoutWheelRow();
}

void CInput::TouchSetWheelAbilities(bool torch, bool drop, bool night, bool ammo, bool firemode,
    bool launcher)
{
    for (auto& b : touchButtons)
    {
        if (!b.wheel_only)
            continue;
        switch (b.action)
        {
        case kTORCH:             b.available = torch; break;
        case kDROP:              b.available = drop; break;
        case kNIGHT_VISION:      b.available = night; break;
        case kWPN_NEXT:          b.available = ammo; break;
        case kWPN_FIREMODE_NEXT: b.available = firemode; break;
        case kWPN_FUNC:          b.available = launcher; break;
        default: break;
        }
    }

    TouchLayoutWheelRow();
}

void CInput::TouchSetDeviceStates(bool torch_on, bool night_on)
{
    for (auto& b : touchButtons)
    {
        if (b.action == kTORCH)
            b.latched = torch_on;
        else if (b.action == kNIGHT_VISION)
            b.latched = night_on;
    }
}

// Фиксация прицела и замаха -- переключатели в настройках управления
// (решение пользователя 28.09): включена -- нажатие зажимает клавишу, второе
// отпускает; выключена -- клавиша держится, пока лежит палец.
//
// Замах -- это кнопка прицела, пока в руках болт или граната: в ЧН огонь
// бросает сразу в полную силу, а прицел (CMissile::Action, kWPN_ZOOM)
// держит замах, и бросок -- по отпусканию. Огонь не фиксируется никогда.
void CInput::TouchSyncLatching()
{
    for (auto& b : touchButtons)
    {
        const bool lean = b.action == kL_LOOKOUT || b.action == kR_LOOKOUT;
        if (b.action != kWPN_ZOOM && !lean)
            continue;
        const bool want = lean ? g_touch_lean_latch != 0 :
                                 touchKnife ? false :
                                 (touchThrowable ? g_touch_throw_latch : g_touch_aim_latch) != 0;
        if (want == b.latching)
            continue;
        // Смена на ходу: что зажато по старым правилам, отпускаем -- по новым
        // оно уже не отпустилось бы.
        if (b.latched || b.pressed)
            TouchKeyRelease(TouchButtonDik(b));
        b.latched = false;
        b.pressed = false;
        b.releasePending = false;
        b.latching = want;
    }
}

void CInput::TouchSetActiveItem(u16 id)
{
    if (id == touchActiveItem)
        return;
    touchActiveItem = id;

    // Прицел с фиксацией держит клавишу, а новое оружие по заранее зажатой
    // клавише не прицеливается: кнопка горела, прицела не было, и первое
    // нажатие только гасило кнопку.
    // Зафиксированный замах -- так же: в руках уже другое.
    for (auto& b : touchButtons)
    {
        if ((b.action == kWPN_ZOOM || b.action == kWPN_FIRE) && b.latched)
        {
            b.latched = false;
            TouchKeyRelease(TouchButtonDik(b));
        }
    }
}

// В какой сектор колеса пришлось касание. -1 -- мимо, -2 -- в середину.
// Взять то, что лежит в секторе.
void CInput::PadWheelOpen()
{
    padWheelOpen = true;
    touchWheelOpen = true;
    touchWheelSector = -1;
}

void CInput::PadWheelAim(float x, float y)
{
    if (!padWheelOpen)
        return;
    // Стик почти отпущен -- выбор прежний.
    if (x * x + y * y < 0.5f * 0.5f)
        return;
    // Угол -- против часовой от «вправо», как у секторов (TouchWheelSectorAt); вниз у стика -- плюс.
    float ang = atan2f(-y, x);
    if (ang < 0.f)
        ang += PI_MUL_2;
    const float sector = PI_MUL_2 / float(TOUCH_WHEEL_SECTORS);
    int idx = int((ang + sector * 0.5f) / sector);
    if (idx >= TOUCH_WHEEL_SECTORS)
        idx -= TOUCH_WHEEL_SECTORS;
    touchWheelSector = idx;
}

void CInput::PadWheelClose()
{
    if (!padWheelOpen)
        return;
    padWheelOpen = false;
    const int sector = touchWheelSector;
    touchWheelOpen = false;
    touchWheelSector = -1;
    if (sector >= 0)
        TouchWheelChoose(sector);
}

void CInput::TouchWheelChoose(int sector)
{
    // Расстановка взята из разметки Enhanced Edition (wheel_menu_16.xml):
    // порядок слотов там задан списком, а сектора идут по часовой стрелке --
    // отсюда и этот ряд. kQUIT здесь означает «убрать оружие»: клавиши для
    // этого нет, слот переключает игра по отдельной просьбе.
    static constexpr EGameActions slots[TOUCH_WHEEL_SECTORS] =
    {
        kWPN_4,     // справа        -- граната
        kWPN_1,     // выше справа   -- нож
        kWPN_3,     // сверху        -- основное оружие
        kWPN_2,     // выше слева    -- пистолет
        kQUIT,      // слева         -- убрать оружие
        kWPN_6,     // ниже слева    -- болт
        kDETECTOR,  // снизу         -- детектор
        kWPN_5,     // ниже справа   -- бинокль
    };

    if (sector < 0 || sector >= TOUCH_WHEEL_SECTORS)
        return;
    // Болта в сетевой игре нет: сектор пуст и ничего не выбирает.
    if (slots[sector] == kWPN_6 && g_pGamePersistent && xr_strcmp(g_pGamePersistent->m_game_params.m_game_type, "single"))
        return;

    if (slots[sector] == kQUIT)
    {
        touchHolsterRequest = true;
    }
    else
    {
        const int dik = GetActionDik(slots[sector]);
        if (dik != -1)
        {
            TouchKeyPress(dik);
            touchPendingKeyRelease = dik;
        }
    }
}

int CInput::TouchWheelSectorAt(const Fvector2& pos) const
{
    const float cx = float(Device.dwWidth) * 0.5f;
    const float cy = float(Device.dwHeight) * 0.5f;
    const float dx = pos.x - cx;
    const float dy = pos.y - cy;
    const float dist = _sqrt(dx * dx + dy * dy);

    if (dist < TouchWheelInner())
        return -2;
    if (dist > TouchWheelOuter())
        return -1;

    // Отсчёт от правого сектора против часовой стрелки, как на экране: y у
    // касания растёт вниз, поэтому знак у него обратный.
    float ang = atan2f(-dy, dx);
    if (ang < 0.f)
        ang += PI_MUL_2;

    const float sector = PI_MUL_2 / float(TOUCH_WHEEL_SECTORS);
    int idx = int((ang + sector * 0.5f) / sector);
    if (idx >= TOUCH_WHEEL_SECTORS)
        idx -= TOUCH_WHEEL_SECTORS;
    return idx;
}

int CInput::TouchButtonAt(const Fvector2& pos) const
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);

    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        const auto& b = touchButtons[i];
        if (!TouchButtonVisible(b))
            continue;
        const float dx = pos.x - b.x * w;
        const float dy = pos.y - b.y * h;
        const float r = b.radius * h;
        if (dx * dx + dy * dy <= r * r)
            return int(i);
    }
    return -1;
}

// Куда пришлось касание. Включается «touch_log 1» в android.ltx: строка на
// каждое касание -- это запись в файл посреди кадра, и в бою таких строк
// набирается достаточно, чтобы их стало видно.
ENGINE_API int g_touch_log = 0;

ENGINE_API int g_touch_edit = 0;
ENGINE_API bool g_touch_inventory_minimap = false;
ENGINE_API int g_touch_sel_index = -1;
ENGINE_API float g_touch_sel_size = 1.f;
ENGINE_API float g_touch_sel_alpha = 1.f;
ENGINE_API float g_touch_alpha = 1.f;
ENGINE_API int g_touch_aim_latch = 1;
ENGINE_API int g_touch_throw_latch = 0;
ENGINE_API int g_touch_msg_at_map = 1;
ENGINE_API int g_touch_cursor_mode = 0;
ENGINE_API char g_touch_button_style[64] = "standard";
ENGINE_API int g_touch_button_color_on = 0;
ENGINE_API int g_touch_button_nobg = 0;
ENGINE_API float g_touch_button_hue = 0.55f;
ENGINE_API float g_touch_button_sat = 0.65f;
ENGINE_API float g_touch_button_val = 1.0f;
ENGINE_API int g_touch_show_cursor = 0; // рисовать курсор мыши и при касании (по умолчанию -- только с мышью)
ENGINE_API int g_touch_gyro = 0;
ENGINE_API float g_touch_gyro_sens = 1.f;
ENGINE_API int g_touch_gyro_inv_x = 0; // «Инвертировать по оси X»: по умолчанию выключено (25.10)
ENGINE_API int g_touch_gyro_inv_y = 0;
ENGINE_API int g_touch_grid_snap = 0; // привязка кнопки к сетке редактора (шаг -- TOUCH_GRID_ROWS), по умолчанию выключена
ENGINE_API int g_touch_hide_cutout = 0; // «Скрыть вырез фронтальной камеры»: читает MainActivity при запуске
ENGINE_API float g_touch_sens = 0.26f; // как mouse_sens, подобранный пользователем под касание
ENGINE_API int g_touch_reset = 0;
ENGINE_API int g_touch_save = 0;
ENGINE_API int g_touch_revert = 0;
ENGINE_API int g_touch_dirty = 0;
ENGINE_API float g_touch_stick_size = 1.f;
ENGINE_API float g_touch_stick_alpha = 1.f;
ENGINE_API int g_touch_stick_on_touch = 1;
ENGINE_API float g_touch_map_zone_w = 1.f, g_touch_map_zone_h = 1.f, g_touch_hud_zone_w = 1.f, g_touch_hud_zone_h = 1.f;
ENGINE_API float g_touch_map_size = 1.f;
// Счётчик FPS (rs_fps): середина надписи в долях экрана; < 0 -- на своём месте справа сверху (Stats.cpp).
// Двигается пальцем в редакторе раскладки (решение пользователя 22.10).
ENGINE_API float g_touch_fps_x = -1.f, g_touch_fps_y = -1.f;
// Размер счётчика (щипок двумя пальцами в редакторе, 24.10) и ширина «000 FPS» в высотах букв (меряет Stats.cpp).
ENGINE_API float g_touch_fps_scale = 1.f, g_touch_fps_aspect = 3.6f;
ENGINE_API float g_touch_map_alpha = 1.f;
ENGINE_API float g_touch_hud_size = 1.f;
ENGINE_API float g_touch_hud_alpha = 1.f;
ENGINE_API TouchUiXform g_touch_ui_xform;
ENGINE_API int g_touch_hud_up = 1;
// «Скрыть панель быстрого доступа в левом нижнем углу» (touch_hide_quickbar), по умолчанию выключено.
ENGINE_API int g_touch_hide_quickbar = 0;

// Положение худа справа: 0 -- внизу, 1 -- вверху; меняется плавно, пока
// переключатель включён; при игре с клавиатуры и мыши худ остаётся на том же месте
// (решение пользователя 3.10). Считается один раз за кадр.
ENGINE_API float TouchHudUpT()
{
    static float t = -1.f;
    static u32 frame = u32(-1);
    const float target = g_touch_hud_up ? 1.f : 0.f;
    if (t < 0.f)
        t = target;
    if (frame != Device.dwFrame)
    {
        frame = Device.dwFrame;
        const float step = std::min(Device.fTimeDeltaReal, 0.1f) / 0.4f;
        t = t < target ? std::min(target, t + step) : std::max(target, t - step);
    }
    return t * t * (3.f - 2.f * t);
}

// Top of the HUD panel, UI units of 768. CUIHudStatesWnd sets it from the
// markup: Clear Sky -- the window is the panel (hud_states y 647); Call of
// Pripyat -- a full-screen window, the panel (hud_states:back) at y 635.
ENGINE_API float g_touch_hud_top_ui = 647.f;

ENGINE_API void TouchUiSqueezeMap()
{
    if (!pInput)
        return;
    const Frect f = pInput->TouchMapFullRect();
    g_touch_ui_xform.px = f.left;
    g_touch_ui_xform.py = f.top;
    g_touch_ui_xform.sx = std::clamp(g_touch_map_zone_w, TOUCH_ZONE_SHARE_MIN, 1.f);
    g_touch_ui_xform.sy = std::clamp(g_touch_map_zone_h, TOUCH_ZONE_SHARE_MIN, 1.f);
}

ENGINE_API void TouchUiSqueezeHud()
{
    if (!pInput)
        return;
    const Frect f = pInput->TouchHudFullRect();
    g_touch_ui_xform.px = f.right;
    g_touch_ui_xform.py = TouchHudUpT() > 0.5f ? f.top : f.bottom;
    g_touch_ui_xform.sx = std::clamp(g_touch_hud_zone_w, TOUCH_ZONE_SHARE_MIN, 1.f);
    g_touch_ui_xform.sy = std::clamp(g_touch_hud_zone_h, TOUCH_ZONE_SHARE_MIN, 1.f);
}

ENGINE_API void TouchHudPlace(float s, float& ax, float& ay, float& ty)
{
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const float y0 = h * (g_touch_hud_top_ui / 768.f); // верх худа
    // Окно худа само переезжает вверх (иначе рисунок за пределами 1024x768 отсекается
    // раньше сжатия), сжатие идёт к опоре; ty -- на сколько окно поднято, пиксели.
    ax = w;
    ay = h * (1.f - s);
    ty = -y0 * s;
}
ENGINE_API bool (*g_touch_msg_hit)(float x, float y) = nullptr;
ENGINE_API bool g_touch_talk_open = false;
ENGINE_API bool g_touch_sleep_tutorial = false;
ENGINE_API void (*g_touch_msg_scroll)(float dy) = nullptr;
ENGINE_API bool (*g_touch_msg_bar_hit)(float x, float y) = nullptr;
ENGINE_API void (*g_touch_msg_bar_drag)(float y) = nullptr;
ENGINE_API float g_touch_zone_x = TOUCH_STICK_REST_X;
ENGINE_API float g_touch_zone_y = TOUCH_STICK_REST_Y;
ENGINE_API float g_touch_zone_w = TOUCH_ZONE_W;
ENGINE_API float g_touch_zone_h = TOUCH_ZONE_H;
ENGINE_API float g_touch_rest_x = TOUCH_STICK_REST_X;
ENGINE_API float g_touch_rest_y = TOUCH_STICK_REST_Y;
ENGINE_API int g_touch_add_menu = 0;
ENGINE_API int g_touch_delete = 0;
// Хочет ли персонаж бежать (mstate_wishful & mcSprint), -1 -- не знаем:
// пишет CActor::UpdateCL, читает TouchApplyModes.
ENGINE_API int g_touch_game_sprint = -1;
ENGINE_API int g_touch_sel_custom = 0;
ENGINE_API int g_touch_sel_kind = 0;    // выбранная кнопка: 1 -- «Прицеливание», 2 -- «Огонь»
ENGINE_API int g_touch_fire_auto = 1;
// Настройки кнопок (решение пользователя 14.10): автобег со стика, «Использовать» всегда на экране, фиксация наклона.
ENGINE_API int g_touch_stick_autorun = 1;
ENGINE_API int g_touch_use_always = 0;
ENGINE_API int g_touch_crouch_hold = 0;
ENGINE_API int g_touch_low_latch = 1; // «Всегда присев»: по умолчанию нажатие фиксирует, повторное -- отпускает
static bool touchLowLatched = false;  // «Всегда присев» зафиксирована (только при g_touch_low_latch)
ENGINE_API int g_touch_fire_nolook = 0;
ENGINE_API int g_touch_aim_nolook = 0;
ENGINE_API int g_touch_lean_latch = 1;
ENGINE_API int g_autosave_minutes = 5; // через сколько минут автосохранение (поле во вкладке «Игра»)
ENGINE_API int g_autosave_timer = 1;    // автосохранение раз в 5 минут (вкладка «Игра»)   // автоогонь у оружия без автоматического режима
ENGINE_API int g_touch_sel_key = -1;
ENGINE_API int g_touch_sel_added = 0;
ENGINE_API int g_touch_sel_ui_btn = 0;
ENGINE_API int g_touch_sel_ui = 1;
ENGINE_API int g_touch_sel_menu = 0;
// Пока скрипт не сообщил -- как в разметке (ui_mm_opt_touch.xml, touch_editor:panel).
ENGINE_API Frect g_touch_edit_panel = { 252.f / 1024.f, 4.f / 768.f, 772.f / 1024.f, 300.f / 768.f };

static void TouchLog(pcstr what, const Fvector2& pos)
{
    // Начала жестов пишутся всегда: по ним видно, что делал игрок перед вылетом.
    Msg("* Касание [%s] в (%.0f, %.0f) из %ux%u, время %u",
        what, pos.x, pos.y, Device.dwWidth, Device.dwHeight, Device.dwTimeContinual);
}

// Пока палец ведёт по интерфейсу, левая кнопка должна считаться нажатой.
//
// Both the PDA map and every scrolling list already follow the cursor while
// the left button is down: their WINDOW_MOUSE_MOVE handlers ask
// pInput->iGetAsyncKeyState(MOUSE_1) and move their content by the cursor
// delta. The press is handed to the input receiver directly here, bypassing
// the SDL event queue, so that state stayed empty and neither the map nor a
// list would drag. Filling it in is all they needed.
void CInput::TouchHoldMouse(bool down)
{
    mouseState[MOUSE_1 - (MOUSE_INVALID + 1)] = down;
}

// Палец, легший на кнопку, заодно ведёт камеру -- если камеру сейчас не ведёт
// другой палец.
void CInput::TouchLookBegin(SDL_FingerID finger, const Fvector2& pos)
{
    if (touchLookHeld && !touchLookReleasePending)
        return;
    touchLookReleasePending = false;
    touchLookHeld = true;
    touchLookFinger = finger;
    touchLookPrev = pos;
    touchLookCarry.set(0.f, 0.f);
    TouchLookTrailReset();
    touchLookStart = pos;
    touchLookTime = Device.dwTimeContinual;
    touchLookMoved = false;
    if (!touchCorpseUseHeld)
        touchCorpseDragDone = false;
}

void CInput::TouchFingerDown(SDL_FingerID finger, const Fvector2& pos, bool gameplay)
{
    touchCursor.set(iFloor(pos.x), iFloor(pos.y));
    touchWasLast = true;

    // Сцена (катсцена): экранных кнопок нет, окна тоже нет, ввод -- у уровня.
    // Касание стало бы щелчком мыши, а уровень отдал бы его актёру --
    // выстрелом, если у мода в сцене оружие в руках (решение пользователя
    // 28.09). Такое касание не значит ничего. Ролики и экраны-подсказки
    // забирают ввод себе и сюда не попадают; редактор раскладки -- тоже.
    if (!touchEditMode && g_pGameLevel && g_player_hud_hidden && !g_ui_takes_input && !cbStack.empty() &&
        cbStack.back() == static_cast<IInputReceiver*>(g_pGameLevel))
    {
        // Лента сообщений в сцене остаётся на экране: если в ней есть что
        // листать, её (и полосу) можно листать и здесь (решение пользователя 2.10).
        if (!touchMsgHeld && g_touch_msg_hit && g_touch_msg_hit(pos.x, pos.y))
        {
            TouchLog("сцена: лента сообщений", pos);
            touchMsgBar = g_touch_msg_bar_hit && g_touch_msg_bar_hit(pos.x, pos.y);
            touchMsgHeld = true;
            touchMsgFinger = finger;
            touchMsgPrevY = pos.y;
            if (touchMsgBar && g_touch_msg_bar_drag)
                g_touch_msg_bar_drag(pos.y);
            return;
        }
        TouchLog("сцена: касание пропущено", pos);
        return;
    }

    // «Тачпад» -- раньше всего остального: кнопка лежит поверх окна и нажимается пальцем прямо, в любом режиме.
    if (!gameplay && TouchPadButtonVisible())
    {
        float radius;
        const Fvector2 centre = TouchPadButtonPos(radius);
        if (pos.distance_to(centre) <= radius * 1.15f)
        {
            TouchLog("тачпад", pos);
            TouchPadToggle();
            return;
        }
    }

    // Редактор раскладки: палец на кнопке выбирает её и берёт за собой, мимо
    // кнопок -- обычное касание меню (ползунки, «Готово»).
    if (touchEditMode)
    {
        // Счётчик FPS держат пальцем -- второй палец меняет его размер щипком.
        if (s_touch_fps_drag && !s_touch_fps_pinch && finger != s_touch_fps_finger)
        {
            s_touch_fps_pinch = true;
            s_touch_fps_pinch_finger = finger;
            s_touch_fps_pos1 = pos;
            s_touch_fps_pinch_dist = _max(s_touch_fps_pos0.distance_to(pos), 1.f);
            s_touch_fps_pinch_scale = g_touch_fps_scale;
            return;
        }
        // Открыто меню «Добавить кнопки»: касание шаблона добавляет кнопку,
        // касание мимо меню его закрывает. Под меню ничего не проходит.
        if (g_touch_add_menu)
        {
            const Frect menu = TouchAddMenuRect();
            if (pos.x < menu.left || pos.x > menu.right || pos.y < menu.top || pos.y > menu.bottom)
            {
                g_touch_add_menu = 0;
                touchAddDown = false;
                touchAddScroll = 0.f;
            }
            else if (const Frect bar = TouchAddMenuBarRect(); bar.width() > 1.f && pos.x >= bar.left && pos.y >= bar.top)
            {
                // Полоса прокрутки: стрелки сверху и снизу листают на полряда, остальное -- ползунок по пальцу.
                touchAddBarDrag = true;
                touchAddBarFinger = finger;
                float area_top, area_h, rh, content_h;
                TouchAddMenuLayout(menu, touchMenuKinds.size(), area_top, area_h, rh, content_h);
                const float arrow = 0.035f * float(Device.dwHeight);
                if (pos.y < bar.top + arrow)
                    touchAddScroll -= rh * 0.5f;
                else if (pos.y > bar.bottom - arrow)
                    touchAddScroll += rh * 0.5f;
                else
                {
                    const float t = std::clamp((pos.y - bar.top - arrow) / _max(bar.height() - 2.f * arrow, 1.f), 0.f, 1.f);
                    touchAddScroll = t * _max(content_h - area_h, 0.f);
                }
                touchAddScroll = std::clamp(touchAddScroll, 0.f, _max(content_h - area_h, 0.f));
            }
            else
            {
                // Тап выбирает шаблон, когда палец отпущен (TouchFingerUp); сдвиг пальца -- листает меню.
                touchAddDown = true;
                touchAddFinger = finger;
                touchAddStart = pos;
                touchAddLastY = pos.y;
                touchAddMoved = false;
            }
            return;
        }

        // Любой второй палец -- значит первое касание пустого места было не
        // просто касанием: выделение по нему не снимаем.
        if (touchEditAnchor && finger != touchEditAnchorFinger)
            touchEditAnchorUsed = true;

        // Второй палец при выбранной кнопке -- щипок, где бы ни лежали пальцы:
        // первый держит кнопку или просто лежит на пустом месте.
        if (!touchEditPinch && touchEditSel >= 0 && touchEditAnchor && !touchEditHeld &&
            finger != touchEditAnchorFinger)
        {
            touchEditHeld = true;
            touchEditFinger = touchEditAnchorFinger;
            touchEditFingerPos = touchEditAnchorPos;
        }
        if (touchEditHeld && !touchEditPinch && finger != touchEditFinger && touchEditSel >= 0)
        {
            touchEditAnchorUsed = true;
            touchEditPinch = true;
            touchEditDrag = false;
            touchEditPinchFinger = finger;
            touchEditPinchPos = pos;
            touchEditPinchDist = _max(pos.distance_to(touchEditFingerPos), 1.f);
            touchEditPinchSize = touchEditSize;
            return;
        }

        // Счётчик FPS (если включён) берут пальцем и ставят куда угодно.
        if (psDeviceFlags.test(rsShowFPS) && !touchEditPinch && !TouchInEditPanel(pos))
        {
            const Frect fr = TouchFpsRect();
            const float grip = 0.02f * float(Device.dwHeight);
            if (pos.x >= fr.left - grip && pos.x <= fr.right + grip && pos.y >= fr.top - grip && pos.y <= fr.bottom + grip)
            {
                s_touch_fps_drag = true;
                s_touch_fps_finger = finger;
                s_touch_fps_pos0 = pos;
                s_touch_fps_offset.set(pos.x - (fr.left + fr.right) * 0.5f, pos.y - (fr.top + fr.bottom) * 0.5f);
                return;
            }
        }

        const int button = TouchButtonAt(pos);
        if (button >= 0)
        {
            auto& b = touchButtons[button];
            TouchEditSelect(button);
            touchEditDrag = true;
            touchEditFinger = finger;
            touchEditHeld = true;
            touchEditFingerPos = pos;
            touchEditOffset.set(pos.x - b.x * float(Device.dwWidth), pos.y - b.y * float(Device.dwHeight));
            return;
        }

        // Миникарта и худ справа внизу: касание выбирает, ручки на свободных
        // сторонах (у миникарты -- правая и нижняя, у худа -- левая и
        // верхняя) тянут размер. Двигать их нельзя: место у них своё.
        {
            const float grip = TOUCH_ZONE_GRIP * float(Device.dwHeight);
            // Точки активной зоны (видны у выбранной миникарты или худа).
            for (int p = 0; p < 4; ++p)
            {
                const bool map = p < 2;
                if (touchEditSel != (map ? TOUCH_MAP_SEL : TOUCH_HUD_SEL))
                    continue;
                if (pos.distance_to(TouchZonePoint(map, p & 1)) > grip * 1.4f)
                    continue;
                touchZonePointDrag = p;
                touchEditDrag = true;
                touchPanelResize = false;
                touchEditFinger = finger;
                touchEditHeld = true;
                touchEditFingerPos = pos;
                return;
            }
            touchZonePointDrag = -1;
            for (const int sel : { TOUCH_MAP_SEL, TOUCH_HUD_SEL })
            {
                const bool map = sel == TOUCH_MAP_SEL;
                // Рамка -- суженное окно (как нарисовано), ручки -- на ней.
                const Frect r = map ? TouchMapRect() : TouchHudRect();
                if (pos.x < r.left - grip || pos.x > r.right + grip || pos.y < r.top - grip || pos.y > r.bottom + grip)
                    continue;
                // Худ вверху (touch_hud_up): опора -- правый верхний угол, ручки --
                // левая и нижняя стороны; внизу -- наоборот.
                const bool hud_top = !map && TouchHudUpT() > 0.5f;
                Fvector2 anchor;
                anchor.set(map ? 0.f : float(Device.dwWidth), (map || hud_top) ? 0.f : float(Device.dwHeight));
                const bool handle = map ? (_abs(pos.x - r.right) <= grip || _abs(pos.y - r.bottom) <= grip) :
                                          (_abs(pos.x - r.left) <= grip ||
                                              _abs(pos.y - (hud_top ? r.bottom : r.top)) <= grip);
                TouchEditSelect(sel);
                touchEditDrag = handle;
                touchPanelResize = handle;
                touchEditFinger = finger;
                touchEditHeld = true;
                touchEditFingerPos = pos;
                touchPanelStartK = map ? g_touch_map_size : g_touch_hud_size;
                touchPanelStartDist = _max(pos.distance_to(anchor), 1.f);
                return;
            }
        }

        // Стик и его зона. Стик берут за кольцо -- он едет внутри зоны; край
        // или угол зоны -- меняет её размер; остальное внутри -- двигает зону
        // вместе со стиком. Размер и прозрачность самого стика -- ползунками
        // и щипком, как у кнопок.
        {
            const Frect z = TouchStickZone();
            const float grip = TOUCH_ZONE_GRIP * float(Device.dwHeight);
            Fvector2 rest;
            float restRadius;
            TouchStickRest(rest, restRadius);
            const bool onStick = pos.distance_to(rest) <= restRadius;
            const bool nearZone = pos.x >= z.left - grip && pos.x <= z.right + grip &&
                pos.y >= z.top - grip && pos.y <= z.bottom + grip;
            if (onStick || nearZone)
            {
                u8 mode = TOUCH_ZONE_STICK;
                if (!onStick)
                {
                    mode = 0;
                    if (_abs(pos.x - z.left) <= grip)
                        mode |= TOUCH_ZONE_LEFT;
                    else if (_abs(pos.x - z.right) <= grip)
                        mode |= TOUCH_ZONE_RIGHT;
                    if (_abs(pos.y - z.top) <= grip)
                        mode |= TOUCH_ZONE_TOP;
                    else if (_abs(pos.y - z.bottom) <= grip)
                        mode |= TOUCH_ZONE_BOTTOM;
                    if (!mode)
                        mode = TOUCH_ZONE_MOVE;
                }
                TouchEditSelect(TOUCH_STICK_SEL);
                touchEditDrag = true;
                touchEditFinger = finger;
                touchEditHeld = true;
                touchEditFingerPos = pos;
                touchZoneEdit = mode;
                touchZoneStart = z;
                touchZoneFinger = pos;
                touchZoneRest = rest;
                return;
            }
        }

        // Пустое место (не панель меню): выделение снимется, когда палец
        // уйдёт, если не был щипком и не ездил.
        if (!TouchInEditPanel(pos))
        {
            touchEditAnchor = true;
            touchEditAnchorFinger = finger;
            touchEditAnchorPos = pos;
            touchEditAnchorStart = pos;
            touchEditAnchorUsed = false;
            return;
        }
    }

    // Палец вернулся туда же, откуда «пропал» -- значит он и не пропадал.
    //
    // Место проверяется обязательно. Без этого отпустить стик и тут же нажать
    // кнопку было нельзя: возвращение засчитывалось первому, у кого висело
    // отложенное отпускание, и настоящее нажатие пропадало.
    {
        const int returning = TouchButtonAt(pos);
        if (returning >= 0)
        {
            auto& b = touchButtons[returning];
            if (b.pressed && b.releasePending && (b.toggle || b.latching || b.opens_wheel || b.command))
            {
                // Палец вернулся на переключатель -- значит он и не уходил.
                b.releasePending = false;
                b.finger = finger;
                if (gameplay && !b.opens_wheel)
                    TouchLookBegin(finger, pos);
                return;
            }

            if (b.pressed && b.releasePending)
            {
                // Палец вернулся на ту же кнопку, пока прошлое нажатие ещё
                // не отпущено. Раньше это считалось продолжением прежнего
                // нажатия -- и второй выстрел просто не происходил, потому
                // что для игры клавишу никто не отпускал. Теперь отпускаем и
                // жмём заново: из пяти быстрых касаний выходит пять выстрелов.
                b.releasePending = false;
                TouchKeyRelease(TouchButtonDik(b));
                b.finger = finger;
                b.pressedFrame = Device.dwFrame;
                TouchKeyPress(TouchButtonDik(b));
                if (gameplay)
                    TouchLookBegin(finger, pos);
                return;
            }
        }
        else if (gameplay && touchStickReleasePending && TouchInStickZone(pos))
        {
            touchStickReleasePending = false;
            touchStickFinger = finger;
            touchStickPos = pos;
            return;
        }
        else if (touchLookReleasePending
            && pos.distance_to(touchLookPrev) < TOUCH_RETURN_NEAR * float(Device.dwHeight))
        {
            // Место проверяется и здесь.
            //
            // Without it any finger landing anywhere at all was taken for the
            // camera finger coming back, including one put down on the stick:
            // the thumb asked the actor to walk and the screen turned instead.
            // A finger that really did blink out comes back where it was.
            touchLookReleasePending = false;
            touchLookFinger = finger;
            touchLookPrev = pos;
            touchLookCarry.set(0.f, 0.f);
            return;
        }
    }

    // Разговор: из экранных кнопок живы «Пауза» и «Выход» -- как клавиши, поверх окна.
    if (!gameplay && !touchEditMode && (TouchTalkButtons() || TouchMenuButtons()))
    {
        const int button = TouchButtonAt(pos);
        if (button >= 0)
        {
            auto& b = touchButtons[button];
            TouchLog(b.caption, pos);
            if (b.pressed && !b.releasePending)
                return;
            b.pressed = true;
            b.finger = finger;
            b.pressedFrame = Device.dwFrame;
            b.releasePending = false;
            TouchKeyPress(TouchButtonDik(b));
            return;
        }
    }

    // Угол с миникартой открывает КПК только в игре, когда миникарта видна.
    // Поверх торговли, обыска, инвентаря и разговора в этом углу -- чужие
    // окна, и касание по ним открывало КПК (решение пользователя: не надо).
    // Исключение -- инвентарь: миникарта над ним видна, и тап по ней ведёт в
    // КПК (решение пользователя). Торговля и обыск по-прежнему нет.
    // Зона миникарты не работает, только пока смотрят в бинокль (бинокль приближен,
    // пока огонь зажат); с биноклем в руках без прицеливания она работает
    // (решение пользователя 3.10).
    bool lookingThroughBinoculars = false;
    if (touchBinoculars)
        for (const auto& fb : touchButtons)
            if (fb.action == kWPN_FIRE && (fb.pressed || fb.latched) && !fb.releasePending)
                lookingThroughBinoculars = true;
    if ((gameplay || (touchInGameDialog && g_touch_inventory_minimap)) && !lookingThroughBinoculars
        && pos.x < TouchMapRect().right
        && pos.y < TouchMapRect().bottom)
    {
        TouchLog("миникарта", pos);
        const int dik = GetActionDik(kACTIVE_JOBS);
        if (dik != -1)
        {
            TouchKeyPress(dik);
            touchPendingKeyRelease = dik;
        }
        return;
    }

    if (gameplay && !g_actor_alive && !touchSpectator)
    {
        // Три секунды -- чтобы понять, что произошло.
        if (Device.dwTimeContinual - touchDeathTime < 3000)
            return;

        // Кнопка «Быстрая загрузка» после смерти работает (28.10, жалоба тестера: тап по ней открывал меню вместо загрузки).
        const int dead_button = TouchButtonAt(pos);
        if (dead_button >= 0 && touchButtons[dead_button].action == kQUICK_LOAD)
        {
            const int load_dik = TouchButtonDik(touchButtons[dead_button]);
            if (load_dik != -1)
            {
                TouchLog("быстрая загрузка после смерти", pos);
                TouchKeyPress(load_dik);
                touchPendingKeyRelease = load_dik;
                return;
            }
        }

        // Мёртвому стик ни к чему. Любое касание поднимает меню -- это всё,
        // что игроку сейчас нужно: загрузиться или выйти.
        TouchLog("смерть", pos);
        const int dik = GetActionDik(kQUIT);
        if (dik != -1)
        {
            TouchKeyPress(dik);
            touchPendingKeyRelease = dik;
        }
        return;
    }

    if (gameplay)
    {
        // Полсекунды после входа в игру кнопки молчат -- см. touchGameplaySince.
        const bool settled = Device.dwTimeContinual - touchGameplaySince > 500;
        const int button = settled ? TouchButtonAt(pos) : -1;
        if (button >= 0)
        {
            auto& b = touchButtons[button];
            TouchLog(b.caption, pos);

            if (b.command)
            {
                if (b.pressed)
                    return; // держат -- второй раз не срабатывает
                b.pressed = true;
                b.finger = finger;
                b.pressedFrame = Device.dwFrame;
                b.releasePending = false;
                // «Приблизить» / «Отдалить» -- шагом зума, как второй палец (CActor::UpdateCL). Через команды худа
                // не выходило: приближенный бинокль гасит худ, и очередь команд не разбиралась.
                if (b.action == kWPN_ZOOM_INC || b.action == kWPN_ZOOM_DEC)
                {
                    touchZoomSteps += b.action == kWPN_ZOOM_INC ? 1 : -1;
                    return;
                }
                touchCommands.push_back(b.action);
                return;
            }

            if (b.opens_wheel)
            {
                // Пока палец не отпустили, второго срабатывания нет.
                //
                // The touch stream delivers a held finger as a run of presses,
                // not one, so a thumb resting on the button opened and closed
                // the wheel over and over. A toggle needs the finger lifted
                // before it counts again.
                if (b.pressed)
                    return;

                touchWheelOpen = !touchWheelOpen;
                touchWheelSector = -1;
                b.pressed = true;
                b.finger = finger;
                b.latched = touchWheelOpen;
                b.pressedFrame = Device.dwFrame;
                b.releasePending = false;
                TouchLog(touchWheelOpen ? "колесо открыто" : "колесо закрыто", pos);
                return;
            }

            if (b.latching)
            {
                if (b.pressed)
                    return; // то же и для наклонов с прицелом
                // Фиксация: щелчок зажимает клавишу, следующий отпускает.
                // Наклоны взаимно исключают друг друга -- выглянуть сразу в
                // обе стороны нельзя, а зажать обе клавиши можно, и тогда
                // персонаж застревает в наклоне, из которого не выйти.
                // Гасим только противоположный наклон. В игре нажатые
                // одновременно обе клавиши наклона просто отменяют друг
                // друга, и игрок остаётся стоять прямо, недоумевая. Прицел
                // сюда не относится -- целиться, выглядывая, надо уметь.
                const bool lean = b.action == kL_LOOKOUT || b.action == kR_LOOKOUT;
                if (lean)
                {
                    // Клавишу противоположного наклона снимаем безусловно, не
                    // спрашивая, считаем ли мы её нажатой. Признак и состояние
                    // клавиатуры расходятся легче, чем кажется, а цена
                    // расхождения тут велика: обе клавиши разом -- это стойка
                    // прямо, из которой наклон уже не включить.
                    for (auto& other : touchButtons)
                    {
                        const bool other_lean =
                            other.action == kL_LOOKOUT || other.action == kR_LOOKOUT;
                        if (&other != &b && other_lean)
                        {
                            other.latched = false;
                            TouchKeyRelease(GetActionDik(other.action));
                        }
                    }
                }

                b.latched = !b.latched;
                b.pressed = true;   // отмечает, чей это палец
                b.finger = finger;
                b.pressedFrame = Device.dwFrame;
                b.releasePending = false;
                const int dik = TouchButtonDik(b);
                if (!b.latched)
                {
                    TouchKeyRelease(dik);
                    touchPendingLeanPress = -1;
                }
                else if (lean)
                {
                    // Новый наклон включаем не сейчас, а следующим кадром.
                    //
                    // Releasing one lean key and pressing the other inside a
                    // single event leaves the game a frame in which it has seen
                    // both, and both at once means standing up straight -- and
                    // it stays that way. A frame with neither pressed lets the
                    // old lean finish before the new one starts.
                    touchPendingLeanPress = dik;
                }
                else
                {
                    TouchKeyPress(dik);
                }
                TouchLookBegin(finger, pos);
                return;
            }

            if (b.low_hold)
            {
                // Держим -- сидим низко; клавиши не шлём, приседание берёт на себя TouchApplyModes.
                if (!b.pressed)
                {
                    b.pressed = true;
                    // С фиксацией: нажатие включает «сидим низко», повторное выключает (палец только нажимает).
                    if (g_touch_low_latch)
                        touchLowLatched = !touchLowLatched;
                    b.finger = finger;
                    b.pressedFrame = Device.dwFrame;
                    b.releasePending = false;
                    TouchLookBegin(finger, pos);
                }
                return;
            }

            if (b.toggle)
            {
                if (b.pressed)
                    return; // и для приседания

                // Приседание щёлкает по кругу: вполовину, полностью, встать.
                // Держать палец не надо -- удержание клавиш берёт на себя
                // TouchApplyModes.
                if (b.action == kCROUCH && g_touch_crouch_hold)
                {
                    // Тап -- вполовину (или встать, если уже сидим), удержание дольше 350 мс -- полностью.
                    touchCrouch = touchCrouch != 0 ? 0 : 1;
                    touchCrouchWatch = touchCrouch == 1 ? int(&b - touchButtons.data()) : -1;
                    touchCrouchWatchT = Device.dwTimeContinual;
                }
                else
                    touchCrouch = (touchCrouch + 1) % 3;
                b.latched = touchCrouch != 0;
                b.pressed = true;   // отмечает, чей это палец
                b.finger = finger;
                b.pressedFrame = Device.dwFrame;
                b.releasePending = false;
                TouchLookBegin(finger, pos);
                return;
            }

            if (touchChatOpen && (b.action == kCHAT || b.action == kCHAT_TEAM))
            {
                if (!b.pressed)
                {
                    b.pressed = true;
                    b.finger = finger;
                    b.pressedFrame = Device.dwFrame;
                    b.releasePending = false;
                    const int esc = GetActionDik(kQUIT);
                    TouchLog("чат закрыт кнопкой", pos);
                    TouchKeyPress(esc);
                    touchPendingKeyRelease = esc;
                }
                return;
            }

            if (!b.pressed)
            {
                b.pressed = true;
                b.finger = finger;
                b.pressedFrame = Device.dwFrame;
                b.releasePending = false;
                const int pressDik = TouchButtonDik(b);
                if ((b.custom || b.action == kSPRINT_TOGGLE) && pressDik != -1 && pressDik == GetActionDik(kSPRINT_TOGGLE) && !touchInVehicle)
                {
                    // Своя клавиша на клавишу бега: бег держится кадрами из
                    // TouchApplyModes, и «чужое» переключение он тут же гасил
                    // обратно. Нажатие запоминаем как желание бежать.
                    extern ENGINE_API int g_touch_game_sprint;
                    const bool gameSprint = g_touch_game_sprint >= 0 ? g_touch_game_sprint != 0 : touchSprintOn;
                    touchSprintManual = !(gameSprint || touchSprintManual);
                    touchSprintManualTime = Device.dwTimeContinual;
                }
                else if (b.action == kUSE && !b.custom && TouchCorpseHint())
                {
                    // У трупа клавишу не шлём сразу: обыск это или «тащить» -- решит,
                    // сколько палец продержится на кнопке.
                    touchCorpseUseHeld = true;
                    touchCorpseUseFinger = finger;
                    touchCorpseUseTime = Device.dwTimeContinual;
                    touchCorpseDragDone = false;
                    TouchLog("использовать у трупа: ждём касание или удержание", pos);
                }
                else
                    TouchKeyPress(pressDik);
                if (b.action == kWPN_FIRE)
                {
                    touchFireComboAlt = false; // первый удар -- одна ЛКМ, комбо -- с удержания
                    touchFireRepeatTime = Device.dwFrame; // кадр нажатия
                    touchFireRepeatFrame = Device.dwFrame;
                    touchFireLastPressMs = Device.dwTimeContinual;
                }
            }

            // Палец на кнопке заодно ведёт камеру.
            //
            // Firing and turning are one motion: the thumb comes down on the
            // fire button and slides to follow the target. Taking the finger
            // for the button alone meant letting go to look around, which in a
            // fight is the same as not looking.
            // «Не двигать камеру при нажатии» (патч 1): палец на «Огне» только стреляет.
            // То же для «Прицеливания» (g_touch_aim_nolook, 5.11).
            if (!(b.action == kWPN_FIRE && g_touch_fire_nolook) && !(b.action == kWPN_ZOOM && g_touch_aim_nolook))
                TouchLookBegin(finger, pos);
            return;
        }

        // Быстрые слоты вокруг колеса: касание тратит предмет, колесо
        // остаётся открытым (закрывает его та же кнопка «Снаряжение»).
        if (TouchQuickSlotsVisible())
        {
            for (int q = 0; q < TOUCH_QUICK_SLOTS; ++q)
            {
                Fvector2 c;
                float r;
                TouchQuickSlot(q, c, r);
                if (pos.distance_to(c) <= r * 1.1f)
                {
                    TouchLog("быстрый слот", pos);
                    touchQuickUse.push_back(q);
                    return;
                }
            }
        }

        // Колесо открыто -- касание в его кольце выбирает оружие, в середине
        // закрывает. Всё остальное на экране работает как обычно, поэтому
        // стик из-под колеса никуда не девается.
        if (touchWheelOpen)
        {
            const int sector = TouchWheelSectorAt(pos);
            if (sector != -1)
            {
                // Палец, легший в середину, тоже ведёт выбор.
                //
                // Closing on a touch in the middle sounded reasonable and is
                // wrong in the hand: the thumb starts at the centre and travels
                // out to what it wants, which is the natural way to use a
                // wheel. Nothing is chosen until the finger is lifted, and
                // lifting it in the middle is what closes the wheel.
                touchWheelSector = (sector >= 0) ? sector : -1;
                // Держим -- подсвечиваем, отпускаем -- берём. Так видно, что
                // будет выбрано, прежде чем оно окажется в руках.
                touchWheelSector = sector;
                touchWheelHeld = true;
                touchWheelFinger = finger;
                return;
            }

        }

        // Бинокль приближен (огонь зажат), второй палец -- увеличение: вверх
        // уменьшает, вниз увеличивает (решение пользователя 28.09). Раньше стика:
        // второй палец обычно ложится левой рукой -- в его зону.
        if (gameplay && touchBinoculars && !touchZoomHeld && touchLookHeld && finger != touchLookFinger)
        {
            for (const auto& b : touchButtons)
            {
                if (b.action == kWPN_FIRE && (b.pressed || b.latched) && !b.releasePending)
                {
                    TouchLog("увеличение бинокля", pos);
                    touchZoomHeld = true;
                    touchZoomFinger = finger;
                    touchZoomPrevY = pos.y;
                    touchZoomAcc = 0.f;
                    return;
                }
            }
        }

        if (!touchStickHeld && TouchInStickZone(pos))
        {
            // A floating stick: it appears under the thumb instead of asking
            // the thumb to find it.
            TouchLog("стик", pos);
            touchAutoRun = false; // взялись за стик -- автобег кончился
            touchStickHeld = true;
            touchStickFinger = finger;
            touchStickCentre = pos;
            touchStickPos = pos;
            touchStickRaw = pos;
            touchStickRadius = TouchStickRadiusPx();
            return;
        }
    }

    if (!gameplay && touchLookHeld && !touchPinch && finger != touchLookFinger)
    {
        // Второй палец в интерфейсе -- щипок, масштаб карты.
        TouchLog("щипок", pos);
        touchPinch = true;
        touchPinchFinger = finger;
        touchPinchPos = pos;
        touchPinchDist = touchLookPrev.distance_to(pos);

        // Нажатие, начатое первым пальцем, доводим до конца сразу: щипок --
        // не выбор пункта, а держать кнопку зажатой на весь жест значит
        // тянуть карту одновременно с изменением масштаба.
        if (touchClick != TouchClick::None)
        {
            cbStack.back()->IR_OnMouseRelease(MOUSE_1);
            touchClick = TouchClick::None;
        }
        TouchHoldMouse(false);
        return;
    }

    // Отложенное отпускание не должно глотать следующее касание.
    //
    // Lifting the look finger holds the gesture for a fifth of a second in
    // case the touch stream dropped it. A finger put down inside that window,
    // somewhere else entirely, was neither the old one coming back nor allowed
    // to start a new gesture -- it was simply ignored, and the camera did not
    // move. Turning by repeated flicks is exactly that pattern, so every
    // second flick did nothing.
    if (touchLookReleasePending)
    {
        touchLookReleasePending = false;
        touchLookHeld = false;
    }

    // Рюкзак открыт -- в левом нижнем углу всё ещё стик.
    if (!gameplay && touchInventoryOpen && !touchStickHeld
        && pos.x < TOUCH_INV_STICK_RIGHT * float(Device.dwWidth)
        && pos.y > TOUCH_INV_STICK_TOP * float(Device.dwHeight))
    {
        TouchLog("стик в рюкзаке", pos);
        touchAutoRun = false; // взялись за стик -- автобег кончился, как и в игре
        touchStickHeld = true;
        touchStickFinger = finger;
        touchStickCentre = pos;
        touchStickPos = pos;
        touchStickRaw = pos;
        touchStickRadius = TouchStickRadiusPx();
        return;
    }

    // Лента сообщений у миникарты: если в ней есть что листать, палец на
    // ней листает её, а не поворачивает камеру (решение пользователя 28.09).
    // В диалоге с персонажем лента тоже на экране -- листается и там.
    if ((gameplay || touchInGameDialog) && !touchMsgHeld && g_touch_msg_hit && g_touch_msg_hit(pos.x, pos.y))
    {
        TouchLog("лента сообщений", pos);
        touchMsgBar = g_touch_msg_bar_hit && g_touch_msg_bar_hit(pos.x, pos.y);
        touchMsgHeld = true;
        touchMsgFinger = finger;
        touchMsgPrevY = pos.y;
        if (touchMsgBar && g_touch_msg_bar_drag)
            g_touch_msg_bar_drag(pos.y);
        return;
    }

    if (touchLookHeld)
        return;

    TouchLog(gameplay ? "обзор" : "интерфейс", pos);
    touchLookHeld = true;
    touchLookFinger = finger;
    touchLookPrev = pos;
    touchLookCarry.set(0.f, 0.f);
    TouchLookTrailReset();
    touchLookStart = pos;
    touchLookTime = Device.dwTimeContinual;
    touchLookMoved = false;

    if (!gameplay)
    {
        // Сначала закрываем предыдущее нажатие, если оно ещё не отпущено.
        //
        // The release waits a frame, and a finger that comes down inside that
        // frame used to overwrite it: the press was delivered, the pending
        // release was forgotten, and the interface kept the button held. What
        // that looks like is a control that will not let go -- drag a slider,
        // let go, grab the map, and the map does not move while the slider
        // still does, because the slider is still holding the mouse capture.
        if (touchClick != TouchClick::None)
        {
            cbStack.back()->IR_OnMouseRelease(MOUSE_1);
            TouchHoldMouse(false);
            touchClick = TouchClick::None;
        }

        // Move first, so the dialog hit-tests the place that was touched, and
        // press straight after. The release is what has to wait: delivered in
        // the same frame it reads as no click at all, because the interface
        // works out what is under the cursor once per frame, while it updates.
        //
        // Нажатие -- в следующем кадре, когда интерфейс уже знает, что под
        // пальцем. В том же кадре оно доставалось тому, над чем курсор был до
        // касания: первое касание только наводило, а ползунок не хватался и
        // за пальцем не шёл.
        if (TouchPadMode(gameplay))
        {
            // Тачпад: курсор остаётся где был, нажатия нет -- его даст тап или долгое удержание.
            if (touchPadCursor.x < 0.f)
                touchPadCursor.set(float(Device.dwWidth) * 0.5f, float(Device.dwHeight) * 0.5f);
            touchPadDown = true;
            touchPadMoved = false;
            touchPadDrag = false;
            touchPadFinger = finger;
            touchPadTime = Device.dwTimeContinual;
            touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
            cbStack.back()->IR_OnMouseMove(0, 0);
            return;
        }
        cbStack.back()->IR_OnMouseMove(0, 0);
        touchClick = TouchClick::Pressed;
    }
}

// Доли экрана: пустая полоса справа и от КПК, и от окон инвентаря, под большим пальцем.
constexpr float TOUCH_PAD_BUTTON_X = 0.95f;
constexpr float TOUCH_PAD_BUTTON_MENU_X = 0.97f; // меню: правее окна настроек (у ТЧ оно до 0.94)
constexpr float TOUCH_PAD_BUTTON_Y = 0.5f;
constexpr float TOUCH_PAD_BUTTON_SOC_X = 0.945f; // инвентарь и КПК ТЧ и ЧН: правый верхний угол, там окна не доходят
constexpr float TOUCH_PAD_BUTTON_SOC_Y = 0.2f;
constexpr float TOUCH_PAD_BUTTON_RADIUS = 0.05f; // от высоты
constexpr u32 TOUCH_PAD_BUTTON_FLASH = 150;

// Меню игры, КПК и окна инвентаря -- во всех трёх частях; место в окнах у ТЧ и ЧН своё (TouchPadButtonPos).
bool CInput::TouchPadButtonVisible() const
{
    if (touchEditMode || !touchWasLast)
        return false;
    if (touchMenuActive)
        return true;
    return (touchPdaOpen || touchActorMenuOpen) && touchInGameDialog;
}

Fvector2 CInput::TouchPadButtonPos(float& radius) const
{
    // Не шире полосы: на экранах ближе к квадрату она уже.
    radius = std::min(TOUCH_PAD_BUTTON_RADIUS * float(Device.dwHeight), 0.045f * float(Device.dwWidth));
    const float width = float(Device.dwWidth);
    if (!touchMenuActive && (ClearSkyMode || ShadowOfChernobylMode))
        return Fvector2().set(TOUCH_PAD_BUTTON_SOC_X * width, TOUCH_PAD_BUTTON_SOC_Y * float(Device.dwHeight));
    const float x = touchMenuActive ? std::min(TOUCH_PAD_BUTTON_MENU_X * width, width - radius * 1.1f) : TOUCH_PAD_BUTTON_X * width;
    return Fvector2().set(x, TOUCH_PAD_BUTTON_Y * float(Device.dwHeight));
}

bool CInput::TouchPadButtonPressed() const
{
    return touchPadButtonTime && Device.dwTimeContinual - touchPadButtonTime < TOUCH_PAD_BUTTON_FLASH;
}

void CInput::TouchPadToggle()
{
    // Другой палец мог держать щелчок или вести курсор: в новом режиме его отпускание поймут иначе, и кнопка
    // мыши осталась бы зажатой.
    if (touchClick != TouchClick::None)
    {
        if (!cbStack.empty())
            cbStack.back()->IR_OnMouseRelease(MOUSE_1);
        TouchHoldMouse(false);
        touchClick = TouchClick::None;
    }
    touchPadDown = false;
    touchPadMoved = false;
    touchPadDrag = false;
    touchLookHeld = false;
    touchLookReleasePending = false;

    g_touch_cursor_mode = g_touch_cursor_mode == 1 ? 0 : 1;
    touchPadButtonTime = Device.dwTimeContinual;

    // Курсор стрелкой -- в середину экрана, а не под палец: оттуда его видно и удобно вести.
    if (g_touch_cursor_mode == 1)
    {
        touchPadCursor.set(float(Device.dwWidth) * 0.5f, float(Device.dwHeight) * 0.5f);
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        if (!cbStack.empty())
            cbStack.back()->IR_OnMouseMove(0, 0);
    }
}

bool CInput::TouchPadMode(bool gameplay) const
{
    return g_touch_cursor_mode == 1 && !gameplay && !touchEditMode;
}

// Режим тачпада в редакторе раскладки: сам редактор понимает только пальцы (выбор кнопки касанием, перетаскивание),
// поэтому палец переводится в «палец в точке курсора». Второй палец (щипок для размера) идёт как есть.
bool CInput::TouchEditPadEvent(u32 type, SDL_FingerID finger, const Fvector2& pos, bool gameplay)
{
    if (!touchEditMode || g_touch_cursor_mode != 1)
    {
        touchEdPadDown = false;
        touchEdPadDrag = false;
        return false;
    }
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    if (touchPadCursor.x < 0.f)
        touchPadCursor.set(w * 0.5f, h * 0.5f);
    switch (type)
    {
    case SDL_FINGERDOWN:
        if (touchEdPadDown)
            return false;
        touchEdPadDown = true;
        touchEdPadMoved = false;
        touchEdPadDrag = false;
        touchEdPadFinger = finger;
        touchEdPadStart = pos;
        touchEdPadPrev = pos;
        touchEdPadTime = Device.dwTimeContinual;
        touchEdPadGameplay = gameplay;
        touchWasLast = true;
        if (currentInputType == Controller)
            SetCurrentInputType(KeyboardMouse);
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        return true;
    case SDL_FINGERMOTION:
        if (!touchEdPadDown || finger != touchEdPadFinger)
            return false;
        touchPadCursor.x = std::clamp(touchPadCursor.x + (pos.x - touchEdPadPrev.x) * 1.3f, 0.f, w - 1.f);
        touchPadCursor.y = std::clamp(touchPadCursor.y + (pos.y - touchEdPadPrev.y) * 1.3f, 0.f, h - 1.f);
        touchEdPadPrev = pos;
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        if (_abs(pos.x - touchEdPadStart.x) + _abs(pos.y - touchEdPadStart.y) > TOUCH_TAP_SLACK * h)
            touchEdPadMoved = true;
        if (touchEdPadDrag)
            TouchFingerMove(finger, touchPadCursor, gameplay);
        else if (!cbStack.empty())
            cbStack.back()->IR_OnMouseMove(0, 0);
        return true;
    case SDL_FINGERUP:
        if (!touchEdPadDown || finger != touchEdPadFinger)
            return false;
        touchEdPadDown = false;
        if (touchEdPadDrag)
        {
            touchEdPadDrag = false;
            TouchFingerUp(finger, touchPadCursor, gameplay);
        }
        else if (!touchEdPadMoved && Device.dwTimeContinual - touchEdPadTime < TOUCH_PAD_HOLD_MS)
        {
            TouchFingerDown(finger, touchPadCursor, gameplay);
            TouchFingerUp(finger, touchPadCursor, gameplay);
        }
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        return true;
    default: return false;
    }
}

void CInput::TouchFingerMove(SDL_FingerID finger, const Fvector2& pos, bool gameplay)
{
    if (s_touch_fps_pinch && (finger == s_touch_fps_finger || finger == s_touch_fps_pinch_finger))
    {
        (finger == s_touch_fps_finger ? s_touch_fps_pos0 : s_touch_fps_pos1) = pos;
        g_touch_fps_scale = std::clamp(s_touch_fps_pinch_scale * s_touch_fps_pos0.distance_to(s_touch_fps_pos1) /
            s_touch_fps_pinch_dist, TOUCH_FPS_SCALE_MIN, TOUCH_FPS_SCALE_MAX);
        // Счётчик не уезжает за край, когда растёт.
        const Frect r = TouchFpsRect();
        const float w = float(Device.dwWidth), h = float(Device.dwHeight);
        if (g_touch_fps_x >= 0.f)
        {
            g_touch_fps_x = std::clamp(g_touch_fps_x * w, 0.5f * r.width(), w - 0.5f * r.width()) / w;
            g_touch_fps_y = std::clamp(g_touch_fps_y * h, 0.5f * r.height(), h - 0.5f * r.height()) / h;
        }
        return;
    }
    if (s_touch_fps_drag && finger == s_touch_fps_finger)
    {
        const float w = float(Device.dwWidth), h = float(Device.dwHeight);
        s_touch_fps_pos0 = pos;
        const Frect fr = TouchFpsRect();
        const float bw = fr.width(), bh = fr.height();
        g_touch_fps_x = std::clamp(pos.x - s_touch_fps_offset.x, 0.5f * bw, w - 0.5f * bw) / w;
        g_touch_fps_y = std::clamp(pos.y - s_touch_fps_offset.y, 0.5f * bh, h - 0.5f * bh) / h;
        return;
    }
    if (touchEditMode && g_touch_add_menu && touchAddBarDrag && finger == touchAddBarFinger)
    {
        const Frect bar = TouchAddMenuBarRect();
        const Frect menu = TouchAddMenuRect();
        float area_top, area_h, rh, content_h;
        TouchAddMenuLayout(menu, touchMenuKinds.size(), area_top, area_h, rh, content_h);
        const float arrow = 0.035f * float(Device.dwHeight);
        const float t = std::clamp((pos.y - bar.top - arrow) / _max(bar.height() - 2.f * arrow, 1.f), 0.f, 1.f);
        touchAddScroll = t * _max(content_h - area_h, 0.f);
        return;
    }
    if (touchEditMode && g_touch_add_menu && touchAddDown && finger == touchAddFinger)
    {
        if (!touchAddMoved && _abs(pos.y - touchAddStart.y) > 0.02f * float(Device.dwHeight))
            touchAddMoved = true;
        if (touchAddMoved)
        {
            touchAddScroll -= pos.y - touchAddLastY;
            touchAddLastY = pos.y;
            Fvector2 c;
            float r;
            if (!touchMenuKinds.empty())
                TouchAddMenuCell(0, c, r); // пределы прокрутки
        }
        return;
    }
    if (touchMsgHeld && finger == touchMsgFinger)
    {
        if (touchMsgBar)
        {
            if (g_touch_msg_bar_drag)
                g_touch_msg_bar_drag(pos.y);
        }
        else if (g_touch_msg_scroll)
            g_touch_msg_scroll(pos.y - touchMsgPrevY);
        touchMsgPrevY = pos.y;
        return;
    }
    if (touchZoomHeld && finger == touchZoomFinger)
    {
        // Шаг -- 4 % высоты экрана: ровное движение пальца даёт ровные шаги.
        const float step = 0.04f * float(Device.dwHeight);
        touchZoomAcc += pos.y - touchZoomPrevY;
        touchZoomPrevY = pos.y;
        while (touchZoomAcc >= step)
        {
            ++touchZoomSteps;
            touchZoomAcc -= step;
        }
        while (touchZoomAcc <= -step)
        {
            --touchZoomSteps;
            touchZoomAcc += step;
        }
        return;
    }
    if (touchEditMode && touchEditPinch && (finger == touchEditFinger || finger == touchEditPinchFinger))
    {
        (finger == touchEditFinger ? touchEditFingerPos : touchEditPinchPos) = pos;
        const float scale = touchEditFingerPos.distance_to(touchEditPinchPos) / touchEditPinchDist;
        // Размер применяет TouchEditUpdate, как и от ползунка.
        g_touch_sel_size = std::clamp(touchEditPinchSize * scale, TOUCH_SIZE_MIN, TOUCH_SIZE_MAX);
        return;
    }
    if (touchEditMode && touchEditHeld && finger == touchEditFinger)
        touchEditFingerPos = pos;
    if (touchEditMode && touchEditAnchor && finger == touchEditAnchorFinger)
    {
        touchEditAnchorPos = pos;
        if (pos.distance_to(touchEditAnchorStart) > 0.03f * float(Device.dwHeight))
            touchEditAnchorUsed = true;
    }

    if (touchEditMode && touchEditDrag && finger == touchEditFinger && touchEditSel >= 0 &&
        touchEditSel < int(touchButtons.size()))
    {
        auto& b = touchButtons[touchEditSel];
        const float w = float(Device.dwWidth);
        const float h = float(Device.dwHeight);
        const float rx = b.radius * h / w;
        b.x = std::clamp((pos.x - touchEditOffset.x) / w, 0.f, 1.f);
        b.y = std::clamp((pos.y - touchEditOffset.y) / h, 0.f, 1.f);
        if (g_touch_grid_snap)
        {
            // К узлу сетки (той же, что рисует TouchDrawGrid); границы экрана остаются.
            const float cell = h / float(TOUCH_GRID_ROWS);
            b.x = std::clamp(std::round(b.x * w / cell) * cell / w, 0.f, 1.f);
            b.y = std::clamp(std::round(b.y * h / cell) * cell / h, 0.f, 1.f);
        }
        return;
    }
    if (touchEditMode && touchEditDrag && touchZonePointDrag >= 0 && finger == touchEditFinger)
    {
        const bool map = touchZonePointDrag < 2;
        const bool horz = (touchZonePointDrag & 1) == 0;
        const Frect f = map ? TouchMapFullRect() : TouchHudFullRect();
        const bool up = TouchHudUpT() > 0.5f;
        float share;
        if (map)
            share = horz ? (pos.x - f.left) / std::max(f.width(), 1.f) : (pos.y - f.top) / std::max(f.height(), 1.f);
        else if (horz)
            share = (f.right - pos.x) / std::max(f.width(), 1.f);
        else
            share = (up ? pos.y - f.top : f.bottom - pos.y) / std::max(f.height(), 1.f);
        share = std::clamp(share, TOUCH_ZONE_SHARE_MIN, 1.f);
        (map ? (horz ? g_touch_map_zone_w : g_touch_map_zone_h) : (horz ? g_touch_hud_zone_w : g_touch_hud_zone_h)) = share;
        return;
    }
    if (touchEditMode && touchEditDrag && touchPanelResize && finger == touchEditFinger &&
        (touchEditSel == TOUCH_MAP_SEL || touchEditSel == TOUCH_HUD_SEL))
    {
        // Размер -- по тому, во сколько раз палец ушёл от опоры (левый верхний
        // угол у миникарты, правый нижний у худа); применяет TouchEditUpdate.
        const bool map = touchEditSel == TOUCH_MAP_SEL;
        Fvector2 anchor;
        anchor.set(map ? 0.f : float(Device.dwWidth), (map || TouchHudUpT() > 0.5f) ? 0.f : float(Device.dwHeight));
        g_touch_sel_size = std::clamp(touchPanelStartK * pos.distance_to(anchor) / touchPanelStartDist, TOUCH_SIZE_MIN, TOUCH_PANEL_SIZE_MAX);
        return;
    }
    if (touchEditMode && touchEditDrag && finger == touchEditFinger && touchEditSel == TOUCH_STICK_SEL)
    {
        const float w = float(Device.dwWidth);
        const float h = float(Device.dwHeight);
        const float dx = pos.x - touchZoneFinger.x;
        const float dy = pos.y - touchZoneFinger.y;
        const Frect& s = touchZoneStart;
        if (touchZoneEdit == TOUCH_ZONE_STICK)
        {
            g_touch_rest_x = (touchZoneRest.x + dx) / w;
            g_touch_rest_y = (touchZoneRest.y + dy) / h;
        }
        else if (touchZoneEdit == TOUCH_ZONE_MOVE)
        {
            // Стик едет вместе с зоной, на том же месте внутри неё.
            const float offX = touchZoneRest.x - (s.left + s.right) * 0.5f;
            const float offY = touchZoneRest.y - (s.top + s.bottom) * 0.5f;
            g_touch_zone_x = ((s.left + s.right) * 0.5f + dx) / w;
            g_touch_zone_y = ((s.top + s.bottom) * 0.5f + dy) / h;
            TouchClampZone();
            g_touch_rest_x = g_touch_zone_x + offX / w;
            g_touch_rest_y = g_touch_zone_y + offY / h;
        }
        else
        {
            // Край тянется, противоположный стоит на месте. Меньше стика
            // зону не сжать -- край упирается.
            const float minSide = 2.2f * TouchStickRadiusPx();
            Frect r = s;
            if (touchZoneEdit & TOUCH_ZONE_LEFT)
                r.left = std::clamp(s.left + dx, 0.f, s.right - minSide);
            if (touchZoneEdit & TOUCH_ZONE_RIGHT)
                r.right = std::clamp(s.right + dx, s.left + minSide, w);
            if (touchZoneEdit & TOUCH_ZONE_TOP)
                r.top = std::clamp(s.top + dy, 0.f, s.bottom - minSide);
            if (touchZoneEdit & TOUCH_ZONE_BOTTOM)
                r.bottom = std::clamp(s.bottom + dy, s.top + minSide, h);
            g_touch_zone_x = (r.left + r.right) * 0.5f / w;
            g_touch_zone_y = (r.top + r.bottom) * 0.5f / h;
            g_touch_zone_w = r.width() / w;
            g_touch_zone_h = r.height() / h;
            g_touch_rest_x = touchZoneRest.x / w;
            g_touch_rest_y = touchZoneRest.y / h;
        }
        TouchClampZone();
        return;
    }

    // Палец ведут по колесу -- подсветка идёт следом.
    if (touchWheelOpen && touchWheelHeld && finger == touchWheelFinger)
    {
        const int sector = TouchWheelSectorAt(pos);
        if (sector >= 0)
            touchWheelSector = sector;
        return;
    }

    if (touchPinch)
    {
        if (finger == touchPinchFinger)
            touchPinchPos = pos;
        else if (finger == touchLookFinger)
            touchLookPrev = pos;
        else
            return;

        const float d = touchLookPrev.distance_to(touchPinchPos);
        if (touchPinchDist > EPS && d > EPS)
        {
            // Колесо мыши -- то же самое действие, каким масштаб меняется на
            // настольной сборке: вниз приближает, вверх отдаляет.
            if (d > touchPinchDist * TOUCH_PINCH_STEP)
            {
                cbStack.back()->IR_OnMouseWheel(0.f, -1.f);
                touchPinchDist = d;
            }
            else if (d * TOUCH_PINCH_STEP < touchPinchDist)
            {
                cbStack.back()->IR_OnMouseWheel(0.f, 1.f);
                touchPinchDist = d;
            }
        }
        return;
    }

    if (gameplay || touchInventoryOpen)
    {
        if (touchStickHeld && finger == touchStickFinger)
        {
            // The knob stays inside its ring. Past the edge the direction is
            // all that matters, and a knob wandering off across the screen
            // just looks broken.
            touchStickRaw = pos;

            Fvector2 offset;
            offset.sub(pos, touchStickCentre);
            const float len = offset.magnitude();
            if (len > touchStickRadius && len > EPS)
                offset.mul(touchStickRadius / len);

            touchStickPos.add(touchStickCentre, offset);
            return;
        }
    }

    if (!touchLookHeld || finger != touchLookFinger)
        return;

    if (TouchPadMode(gameplay) && touchPadDown && finger == touchPadFinger)
    {
        // Курсор идёт на смещение пальца (чуть быстрее пальца -- экран целиком без перехвата).
        touchPadCursor.x = std::clamp(touchPadCursor.x + (pos.x - touchLookPrev.x) * 1.3f, 0.f, float(Device.dwWidth - 1));
        touchPadCursor.y = std::clamp(touchPadCursor.y + (pos.y - touchLookPrev.y) * 1.3f, 0.f, float(Device.dwHeight - 1));
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        if (_abs(pos.x - touchLookStart.x) + _abs(pos.y - touchLookStart.y) > TOUCH_TAP_SLACK * float(Device.dwHeight))
            touchPadMoved = true;
    }
    else
        touchCursor.set(iFloor(pos.x), iFloor(pos.y));

    const float dx = pos.x - touchLookPrev.x;
    const float dy = pos.y - touchLookPrev.y;
    touchLookPrev = pos;

    if (_abs(pos.x - touchLookStart.x) + _abs(pos.y - touchLookStart.y) >
        TOUCH_TAP_SLACK * float(Device.dwHeight))
        touchLookMoved = true;

    // Дробную часть смещения переносим на следующее событие.
    //
    // The engine turns the view by whole counts, and the fraction of each one
    // used to be thrown away. Events come in faster than the finger crosses a
    // pixel, so a slow drag was a run of zeroes with the occasional one -- the
    // camera moved in steps instead of following the finger. Rounding was not
    // even even-handed: half a pixel left counted as one, half a pixel right as
    // none, so a slow look drifted.
    // Камере -- не сейчас, а раз в кадр (TouchApplyLook): события приходят
    // пачками по 2-4 на кадр, и поворот, отданный по событиям, скакал от
    // кадра к кадру вдвое при ровном движении пальца.
    touchLookTotal.x += dx;
    touchLookTotal.y += dy;
    touchLookTrail.push_back({ touchEventTicks, touchLookTotal });

    if (g_touch_log)
        ++touchLogLookEvents;
}

void CInput::TouchLookTrailReset()
{
    touchLookTotal.set(0.f, 0.f);
    touchLookApplied.set(0.f, 0.f);
    touchLookTrail.clear();
    touchLookTrail.push_back({ touchEventTicks ? touchEventTicks : SDL_GetTicks(), touchLookTotal });
}

// Поворот камеры за кадр -- по положению пальца на момент кадра.
//
// The path of the finger is sampled at a fixed small delay behind the present
// and interpolated between touch events, so every frame turns the view by the
// distance the finger covered in that frame's time -- not by however many
// events happened to land in it. The delay is a little over one event
// interval (the panel reports at ~120 Hz): enough to always have a sample on
// both sides, too little to feel.
void CInput::TouchApplyLook(bool flush)
{
    if (!touchLookHeld || touchLookTrail.empty())
        return;

    constexpr u32 TOUCH_LOOK_DELAY_MS = 12;
    Fvector2 target = touchLookTotal;
    if (!flush)
    {
        const u32 now = SDL_GetTicks();
        const u32 at = now > TOUCH_LOOK_DELAY_MS ? now - TOUCH_LOOK_DELAY_MS : 0;
        const auto& first = touchLookTrail.front();
        const auto& last = touchLookTrail.back();
        if (at <= first.first)
            target = first.second;
        else if (at < last.first)
        {
            for (size_t i = 1; i < touchLookTrail.size(); ++i)
            {
                const auto& b = touchLookTrail[i];
                if (b.first < at)
                    continue;
                const auto& a = touchLookTrail[i - 1];
                const float span = float(b.first - a.first);
                const float k = span > 0.f ? float(at - a.first) / span : 1.f;
                target.set(a.second.x + (b.second.x - a.second.x) * k, a.second.y + (b.second.y - a.second.y) * k);
                break;
            }
        }
        // Старое, что уже позади момента выборки, не нужно -- кроме одной
        // точки слева от него.
        size_t keep = 0;
        while (keep + 1 < touchLookTrail.size() && touchLookTrail[keep + 1].first <= at)
            ++keep;
        if (keep)
            touchLookTrail.erase(touchLookTrail.begin(), touchLookTrail.begin() + keep);
    }

    // Чувствительность пальцем -- своя, не «Чувствительность мыши»: игра
    // умножает смещение на mouse_sens, здесь оно переводится так, чтобы в
    // игре действовала touch_sens. В меню курсор идёт за пальцем как есть.
    float sens_k = 1.f;
    if (touchInGameplay && psMouseSens > 0.f)
        sens_k = g_touch_sens / psMouseSens;
    const float dx = (target.x - touchLookApplied.x) * sens_k;
    const float dy = (target.y - touchLookApplied.y) * sens_k;
    touchLookApplied = target;
    if (g_touch_log)
        touchLogLookSum.add(Fvector2().set(dx, dy));

    touchLookCarry.x += dx;
    touchLookCarry.y += dy;
    const int mx = int(touchLookCarry.x);
    const int my = int(touchLookCarry.y);
    touchLookCarry.x -= float(mx);
    touchLookCarry.y -= float(my);
    if (mx || my)
        cbStack.back()->IR_OnMouseMove(mx, my);
}

// Поворот экрана от системы: 0..3 (Surface.ROTATION_*), -1 -- не удалось. Опрос через JNI -- раз в 250 мс.
static int touch_display_rotation()
{
    static int cached = -1;
    static u32 last_ticks = 0;
    const u32 now = SDL_GetTicks();
    if (last_ticks && now - last_ticks < 250)
        return cached;
    last_ticks = now ? now : 1;
    cached = -1;
    auto* env = static_cast<JNIEnv*>(SDL_AndroidGetJNIEnv());
    jobject activity = env ? static_cast<jobject>(SDL_AndroidGetActivity()) : nullptr;
    if (!activity)
        return cached;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID id = env->GetMethodID(cls, "displayRotation", "()I"))
    {
        const int r = env->CallIntMethod(activity, id);
        if (r >= 0 && r <= 3)
            cached = r;
    }
    if (env->ExceptionCheck())
        env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return cached;
}

// «Гироскоп» (24.10): поворот телефона поворачивает камеру -- вместе с обзором пальцем, только в игре (не в меню
// и не в окнах). Датчик открывается при включении и закрывается при выключении: выключенный не тратит батарею.
// Данные датчика -- в осях устройства (рад/с); оси экрана берутся по текущему повороту дисплея.
void CInput::TouchApplyGyro(bool gameplay)
{
    static SDL_Sensor* sensor = nullptr;
    static bool tried = false;
    static u32 last_ticks = 0;
    if (!g_touch_gyro)
    {
        if (sensor)
        {
            SDL_SensorClose(sensor);
            sensor = nullptr;
        }
        tried = false;
        return;
    }
    if (!sensor)
    {
        if (tried)
            return;
        tried = true;
        if (!SDL_WasInit(SDL_INIT_SENSOR))
            SDL_InitSubSystem(SDL_INIT_SENSOR);
        for (int i = 0; i < SDL_NumSensors(); ++i)
        {
            if (SDL_SensorGetDeviceType(i) == SDL_SENSOR_GYRO)
            {
                sensor = SDL_SensorOpen(i);
                break;
            }
        }
        Msg(sensor ? "* Гироскоп: датчик открыт" : "! Гироскоп: датчика нет");
        last_ticks = SDL_GetTicks();
        return;
    }
    SDL_SensorUpdate();
    float data[3]{};
    if (SDL_SensorGetData(sensor, data, 3) != 0)
        return;
    const u32 now = SDL_GetTicks();
    const float dt = std::min(float(now - last_ticks) * 0.001f, 0.1f);
    last_ticks = now;
    if (!gameplay || cbStack.empty() || psMouseSens <= 0.f)
        return;

    // Оси экрана в осях устройства (x -- вправо, y -- вверх в естественном положении, z -- из экрана).
    float right_x = 1.f, right_y = 0.f, up_x = 0.f, up_y = 1.f;
    // Поворот экрана берётся у системы (Display.getRotation через MainActivity), а не из SDL: при запуске в
    // перевёрнутой альбомной ориентации SDL_GetDisplayOrientation отдавал устаревшее значение до первого события
    // поворота, обе оси получали обратный знак (журнал cop_b Б1). Оси датчика привязаны к естественному положению
    // устройства; поворот N -- экран повёрнут на 90*N градусов против часовой (у планшета с естественной
    // альбомной ориентацией тоже верно, в отличие от SDL_ORIENTATION_*).
    int rotation = touch_display_rotation();
    if (rotation < 0)
    {
        switch (SDL_GetDisplayOrientation(0))
        {
        case SDL_ORIENTATION_LANDSCAPE: rotation = 1; break;
        case SDL_ORIENTATION_PORTRAIT_FLIPPED: rotation = 2; break;
        case SDL_ORIENTATION_LANDSCAPE_FLIPPED: rotation = 3; break;
        default: rotation = 0; break;
        }
    }
    switch (rotation)
    {
    case 1: right_x = 0.f; right_y = 1.f; up_x = -1.f; up_y = 0.f; break;
    case 2: right_x = -1.f; right_y = 0.f; up_x = 0.f; up_y = -1.f; break;
    case 3: right_x = 0.f; right_y = -1.f; up_x = 1.f; up_y = 0.f; break;
    default: break;
    }
    const float w_up = data[0] * up_x + data[1] * up_y;          // вращение вокруг вертикали экрана -- поворот
    const float w_right = data[0] * right_x + data[1] * right_y; // вокруг горизонтали экрана -- наклон
    // Мышь: угол = пиксели * mouse_sens / 50 (CActor::IR_OnMouseMove) -- отсюда пиксели для того же угла.
    const float px_per_rad = 50.f / psMouseSens * g_touch_gyro_sens;
    touchGyroCarry.x += -w_up * dt * px_per_rad * (g_touch_gyro_inv_x ? 1.f : -1.f);
    touchGyroCarry.y += -w_right * dt * px_per_rad * (g_touch_gyro_inv_y ? 1.f : -1.f);
    const int mx = int(touchGyroCarry.x);
    const int my = int(touchGyroCarry.y);
    touchGyroCarry.x -= float(mx);
    touchGyroCarry.y -= float(my);
    if (mx || my)
        cbStack.back()->IR_OnMouseMove(mx, my);
}

void CInput::TouchFingerUp(SDL_FingerID finger, const Fvector2& pos, bool gameplay)
{
    if (s_touch_fps_pinch && (finger == s_touch_fps_finger || finger == s_touch_fps_pinch_finger))
    {
        // Щипок кончился: оставшийся палец снова двигает счётчик.
        s_touch_fps_pinch = false;
        if (finger == s_touch_fps_finger)
        {
            s_touch_fps_finger = s_touch_fps_pinch_finger;
            s_touch_fps_pos0 = s_touch_fps_pos1;
        }
        const Frect fr = TouchFpsRect();
        s_touch_fps_offset.set(s_touch_fps_pos0.x - (fr.left + fr.right) * 0.5f, s_touch_fps_pos0.y - (fr.top + fr.bottom) * 0.5f);
        return;
    }
    if (s_touch_fps_drag && finger == s_touch_fps_finger)
    {
        s_touch_fps_drag = false;
        return;
    }
    if (touchAddBarDrag && finger == touchAddBarFinger)
    {
        touchAddBarDrag = false;
        return;
    }
    if (touchAddDown && finger == touchAddFinger)
    {
        touchAddDown = false;
        if (touchEditMode && g_touch_add_menu && !touchAddMoved)
        {
            for (size_t k = 0; k < touchMenuKinds.size(); ++k)
            {
                if (!TouchAddMenuCellVisible(k))
                    continue;
                Fvector2 c;
                float r;
                TouchAddMenuCell(k, c, r);
                if ((touchAddStart.x - c.x) * (touchAddStart.x - c.x) + (touchAddStart.y - c.y) * (touchAddStart.y - c.y) <=
                    r * r * 1.4f)
                {
                    TouchAddButton(touchMenuKinds[k], 0.5f, 0.55f);
                    TouchEditSelect(int(touchButtons.size()) - 1);
                    g_touch_add_menu = 0;
                    touchAddScroll = 0.f;
                    break;
                }
            }
        }
        return;
    }
    if (touchMsgHeld && finger == touchMsgFinger)
    {
        touchMsgHeld = false;
        return;
    }
    if (touchZoomHeld && finger == touchZoomFinger)
    {
        touchZoomHeld = false;
        return;
    }
    // Палец обзора ушёл -- остаток его пути камере отдаём сразу.
    if (touchLookHeld && finger == touchLookFinger)
        TouchApplyLook(true);
    if (touchEditMode && touchEditAnchor && finger == touchEditAnchorFinger)
    {
        // Коснулись пустого места и отпустили, без второго пальца и не
        // сдвинув, -- выделение снимается.
        touchEditAnchor = false;
        if (!touchEditAnchorUsed && !touchEditPinch)
        {
            TouchEditSelect(-1);
            return;
        }
    }
    if (touchEditMode && touchEditPinch && (finger == touchEditFinger || finger == touchEditPinchFinger))
    {
        // Щипок кончился с любым из пальцев; оставшийся кнопку не тащит.
        touchEditPinch = false;
        touchEditHeld = false;
        touchEditDrag = false;
        if (touchEditSel >= 0 && touchEditSel < int(touchButtons.size()))
            TouchFitButtons(touchEditSel);
        return;
    }
    if (touchEditMode && finger == touchEditFinger)
        touchEditHeld = false;

    if (touchEditMode && touchEditDrag && finger == touchEditFinger)
    {
        touchEditDrag = false;
        if (touchEditSel >= 0 && touchEditSel < int(touchButtons.size()))
            TouchFitButtons(touchEditSel);
        return;
    }

    if (touchPinch && (finger == touchPinchFinger || finger == touchLookFinger))
    {
        // Щипок кончился, как только ушёл любой из двух пальцев. Оставшийся
        // палец обратно в перетаскивание не превращаем: карта прыгнула бы.
        touchPinch = false;
        touchLookHeld = false;
        touchLookMoved = false;
        touchCursor.set(iFloor(pos.x), iFloor(pos.y));
        return;
    }

    if (touchWheelOpen && touchWheelHeld && finger == touchWheelFinger)
    {
        touchWheelHeld = false;
        const int sector = TouchWheelSectorAt(pos);
        if (sector < 0)
        {
            // Отпустили в середине или мимо -- колесо остаётся открытым.
            // Закрывают его той же кнопкой, которой открыли.
            touchWheelSector = -1;
            return;
        }

        TouchWheelChoose(sector);
        TouchLog("колесо: выбор", pos);
        touchWheelOpen = false;
        touchWheelSector = -1;
        for (auto& wb : touchButtons)
            if (wb.opens_wheel)
                wb.latched = false;
        return;
    }

    if (touchStickHeld && finger == touchStickFinger)
    {
        // Палец ушёл в зоне бега -- значит бежим дальше сами.
        //
        // Lifting the thumb up at the sprint pad and having the actor keep
        // running is how every mobile shooter does it, and it is what makes
        // long walks bearable when the other hand is busy aiming. The run ends
        // when the stick is touched again.
        if (touchSprintReached && g_touch_stick_autorun)
        {
            touchAutoRun = true;
            TouchLog("автобег", pos);
        }

        // Отпускаем сразу.
        //
        // The delay was insurance against the touch stream dropping a finger
        // and handing it back a moment later. It costs more than it saves: the
        // stick floats, so a finger that comes back simply raises a new stick
        // under itself, while the delay left the actor walking on after the
        // thumb was lifted -- which is what it looked like from the outside,
        // and it is not a small thing when a step too many is a step into
        // an anomaly.
        touchStickReleasePending = false;
        touchStickHeld = false;
        touchStickPos = touchStickCentre;
        touchStickRaw = touchStickCentre;
        TouchApplyStick(); // отпускает клавиши движения
        return;
    }

    for (auto& b : touchButtons)
    {
        // Проверять только палец нельзя: у ненажатой кнопки он нулевой, а
        // ноль -- вполне обычный номер пальца. Из-за этого переключатель
        // съедал отпускания чужих касаний, и в меню пункт только подсвечивался.
        if ((b.toggle || b.latching || b.opens_wheel || b.command || b.low_hold) && b.pressed && b.finger == finger)
        {
            // Отпускание -- как у обычных кнопок, на следующем кадре
            // (TouchAdvanceClick).
            b.releasePending = true;
            b.releaseTime = Device.dwTimeContinual;
            // Этот же палец мог вести камеру -- отпускаем и её, иначе жест
            // останется висеть и следующий палец не возьмёт обзор.
            if (touchLookHeld && finger == touchLookFinger)
            {
                touchLookHeld = false;
                touchLookReleasePending = false;
            }
            return; // переключатель уже сработал на нажатии
        }

        if (b.pressed && b.finger == finger)
        {
            // «Использовать» у трупа отпущена до срока удержания -- обыск.
            if (b.action == kUSE && touchCorpseUseHeld && touchCorpseUseFinger == finger)
            {
                touchCorpseUseHeld = false;
                if (!touchCorpseDragDone)
                {
                    TouchLog("использовать у трупа: обыск", pos);
                    const int use = GetActionDik(kUSE);
                    if (use != -1)
                    {
                        TouchKeyPress(use);
                        touchPendingKeyRelease = use;
                    }
                }
            }
            // A key pressed and released inside one frame is a key that was
            // never pressed as far as the game is concerned: the actor reads
            // its input once per frame, so jump, crouch, use and reload -- all
            // of them momentary -- did nothing on a quick tap, while holding
            // the button worked. Hold the release back to the next frame.
            b.releasePending = true;
            b.releaseTime = Device.dwTimeContinual;
            if (touchLookHeld && finger == touchLookFinger)
            {
                touchLookHeld = false;
                touchLookReleasePending = false;
            }
            return;
        }
    }

    if (!touchLookHeld || finger != touchLookFinger)
        return;

    touchCursor.set(iFloor(pos.x), iFloor(pos.y));

    if (gameplay && touchLookMoved)
    {
        // Поворот камеры -- то же самое: обрыв потока не должен обрывать жест.
        // Быстрый тап отсрочки не получает, иначе выстрел ощутимо запоздает.
        touchLookReleasePending = true;
        touchLookReleaseTime = Device.dwTimeContinual;
        return;
    }

    touchLookHeld = false;

    if (TouchPadMode(gameplay) && touchPadDown && finger == touchPadFinger)
    {
        touchPadDown = false;
        touchCursor.set(iFloor(touchPadCursor.x), iFloor(touchPadCursor.y));
        if (touchPadDrag)
        {
            // Конец перетаскивания: кнопка отпускается там, где курсор.
            touchPadDrag = false;
            if (touchClick == TouchClick::Held)
                touchClick = TouchClick::Release;
            else if (touchClick == TouchClick::Pressed)
                touchClick = TouchClick::PressedReleased;
        }
        else if (!touchPadMoved && Device.dwTimeContinual - touchPadTime < TOUCH_PAD_HOLD_MS)
            touchClick = TouchClick::PressedReleased; // тап -- щелчок под курсором
        return;
    }

    if (!gameplay)
    {
        if (touchClick == TouchClick::Held)
            touchClick = TouchClick::Release;
        else if (touchClick == TouchClick::Pressed)
            touchClick = TouchClick::PressedReleased;
        return;
    }

    // Зоны, назначенные игрой: значок предмета, «Поговорить», «Тащить труп».
    //
    // Checked on release and only when the finger stayed put, for the same
    // reason as the ammo counter: these sit in the middle of the screen, where
    // the thumb aims, and a zone that took the finger on touch would take the
    // aim with it.
    if (!touchLookMoved && Device.dwTimeContinual - touchLookTime < TOUCH_TAP_TIME)
    {
        for (const auto& hint : touchHints)
        {
            if (!hint.rect.in(touchLookStart))
                continue;

            touchHintTapTime = Device.dwTimeContinual;

            // У трупа короткое касание -- обыск; «тащить» -- удержанием (TouchUpdate).
            // Удержание уже отдано «тащить» -- отпускание ничего не добавляет.
            if (hint.accel_on_hold && touchCorpseDragDone)
                return;
            const bool accel_now = hint.with_accel;
            TouchLog(accel_now ? "подсказка: тащить" : "подсказка", pos);
            const int accel = accel_now ? GetActionDik(kACCEL) : -1;
            const int dik = GetActionDik(hint.action);
            if (accel != -1)
                TouchKeyPress(accel);
            if (dik != -1)
            {
                TouchKeyPress(dik);
                touchPendingKeyRelease = dik;
            }
            if (accel != -1)
                touchPendingAccelRelease = accel;
            return;
        }
    }

    // Тап по счётчику патронов -- перезарядка, второй подряд -- смена типа.
    //
    // Decided on release rather than on touch, and only when the finger did
    // not travel. The counter sits in the corner where the aiming thumb rests,
    // and a zone that claimed the finger the moment it landed took the turn of
    // the camera with it. The second tap sends the ammo-type key, which in
    // this engine picks the next type and reloads with it; where the weapon
    // has one type it does nothing, and nothing needs to -- the first tap has
    // already started the reload.
    if (!touchLookMoved
        && touchLookStart.x > TouchAmmoRect().left
        && touchLookStart.x < TouchAmmoRect().right
        && touchLookStart.y > TouchAmmoRect().top
        && touchLookStart.y < TouchAmmoRect().bottom
        && Device.dwTimeContinual - touchLookTime < TOUCH_TAP_TIME)
    {
        const bool second = Device.dwTimeContinual - touchAmmoTapTime < TOUCH_AMMO_DOUBLE;
        touchAmmoTapTime = Device.dwTimeContinual;

        TouchLog(second ? "патроны: смена" : "патроны: перезарядка", pos);
        const int dik = GetActionDik(second ? kWPN_NEXT : kWPN_RELOAD);
        if (dik != -1)
        {
            TouchKeyPress(dik);
            touchPendingKeyRelease = dik;
        }
        return;
    }

    // Быстрый тап по пустому месту ничего не стреляет.
    //
    // Aiming and firing with the same thumb is how touch shooters are played,
    // but here it meant that every stray tap outside the controls -- and there
    // is a great deal of screen outside them -- fired whatever was in the
    // player's hands. Firing has its own button; the bare screen only aims.
}

void CInput::TouchAdvanceClick()
{
    // Тачпад в редакторе: удержание на месте опускает «палец» в точке курсора.
    if (touchEdPadDown && !touchEdPadMoved && !touchEdPadDrag && touchEditMode &&
        Device.dwTimeContinual - touchEdPadTime >= TOUCH_PAD_HOLD_MS)
    {
        touchEdPadDrag = true;
        TouchFingerDown(touchEdPadFinger, touchPadCursor, touchEdPadGameplay);
    }
    if (touchPadDown && !touchPadMoved && !touchPadDrag && Device.dwTimeContinual - touchPadTime >= TOUCH_PAD_HOLD_MS)
    {
        touchPadDrag = true;
        if (touchClick == TouchClick::None)
            touchClick = TouchClick::Pressed;
    }
    // Отсрочка на стик и на камеру.
    if (touchStickReleasePending
        && Device.dwTimeContinual - touchStickReleaseTime >= TOUCH_STREAM_GRACE)
    {
        touchStickReleasePending = false;
        touchStickHeld = false;
        touchStickPos = touchStickCentre;
        TouchApplyStick(); // отпускает клавиши движения
    }

    if (touchLookReleasePending
        && Device.dwTimeContinual - touchLookReleaseTime >= TOUCH_STREAM_GRACE)
    {
        touchLookReleasePending = false;
        touchLookHeld = false;
    }

    for (auto& b : touchButtons)
    {
        if (!b.releasePending || Device.dwFrame == b.pressedFrame)
            continue;

        if (Device.dwTimeContinual - b.releaseTime < TOUCH_STREAM_GRACE)
            continue;

        b.releasePending = false;
        b.pressed = false;
        // У переключателей клавиша живёт своей жизнью: нажатие уже сделало
        // всё, что нужно, и отпускать тут нечего.
        if (!(b.toggle || b.latching || b.opens_wheel || b.command || b.low_hold))
            TouchKeyRelease(TouchButtonDik(b));
    }

    if (touchPendingKeyRelease != -1)
    {
        TouchKeyRelease(touchPendingKeyRelease);
        touchPendingKeyRelease = -1;
    }

    if (touchPendingAccelRelease != -1)
    {
        TouchKeyRelease(touchPendingAccelRelease);
        touchPendingAccelRelease = -1;
    }

    if (touchPendingLeanPress != -1)
    {
        TouchKeyPress(touchPendingLeanPress);
        touchPendingLeanPress = -1;
    }

    switch (touchClick)
    {
    case TouchClick::Pressed:
        cbStack.back()->IR_OnMousePress(MOUSE_1);
        TouchHoldMouse(true);
        touchClick = TouchClick::Held;
        break;

    case TouchClick::PressedReleased:
        // Отпускание -- кадром позже: в одном кадре нажатие и отпускание
        // интерфейс за щелчок не считает.
        cbStack.back()->IR_OnMousePress(MOUSE_1);
        TouchHoldMouse(true);
        touchClick = TouchClick::Release;
        break;

    case TouchClick::Release:
        cbStack.back()->IR_OnMouseRelease(MOUSE_1);
        TouchHoldMouse(false);
        touchClick = TouchClick::None;
        // Уводим курсор с экрана -- но не тогда, когда под ним что-то
        // показывают.
        //
        // There is no hover on a touch screen, but the interface has one: the
        // cursor stays where the finger last was, and whatever is under it
        // goes on glowing as though a pointer were resting on it. Parking it
        // outside leaves nothing highlighted -- and takes with it every
        // description that is shown for as long as the pointer stays put: the
        // faction of a man on the map, the name of a thing in the inventory.
        // So the game says when something is being shown, and then the cursor
        // stays where the finger left it.
        // Видимый курсор (touch_show_cursor) не уводим: его прижимало к краю, и
        // после каждого касания он улетал в левый верхний угол (19.10). С ним
        // подсветка под курсором -- как на ПК, этого игрок и просил.
        if (Device.dwFrame - touchHintFrame > 2 && !g_touch_show_cursor && !g_touch_cursor_mode)
        {
            touchCursor.set(-10000, -10000);
            cbStack.back()->IR_OnMouseMove(0, 0);
        }
        break;

    default:
        break;
    }
}

Fvector2 CInput::TouchSprintPad() const
{
    // Площадка бега стоит над центром стика -- туда, куда большой палец
    // уводят, чтобы побежать.
    // Выше края экрана площадку не уводим: стик встаёт туда, куда лёг палец,
    // и если он лёг высоко, места над ним просто нет -- бег стал бы
    // недостижим.
    const float radius = TOUCH_SPRINT_PAD * touchStickRadius;
    Fvector2 pad;
    pad.set(touchStickCentre.x,
        _max(radius, touchStickCentre.y - TOUCH_SPRINT_UP * touchStickRadius));
    return pad;
}

void CInput::TouchApplyModes()
{
    // Скорость шага, приседание и бег держатся кадрами, а не приходят
    // нажатием, поэтому пересчитываются здесь целиком, каждый кадр.
    //
    // Медленный шаг и полное приседание на клавиатуре -- это одна и та же
    // клавиша ускорения. Отсюда правило: пока сидим вполовину, замедлять шаг
    // нельзя, иначе полуприсед молча превратится в полный.
    const float dx = touchStickPos.x - touchStickCentre.x;
    const float dy = touchStickPos.y - touchStickCentre.y;
    const float len = touchStickHeld ? _sqrt(dx * dx + dy * dy) : 0.f;
    const float dead = TOUCH_STICK_DEAD * touchStickRadius;

    const bool creeping = touchStickHeld && len > dead
        && len < TOUCH_STICK_WALK * touchStickRadius;

    // Зона бега: палец уведён вверх дальше площадки. Стороны не важны --
    // важно, что вверх, то есть вперёд.
    // Порог считается от того места, где площадка нарисована, а не от
    // константы: у края экрана она смещается, и рисунок с зоной обязаны
    // совпадать.
    const float padY = TouchSprintPad().y;
    const float reach = (touchStickCentre.y - padY) * 0.8f;
    const float rawDy = touchStickRaw.y - touchStickCentre.y;
    // За рулём клавиши бега, замедления и приседания значат другое:
    // замедление -- передачу вверх, приседание -- вниз (CCar::OnKeyboardPress).
    // Стик в машине -- только руль и газ.
    touchSprintReached = touchStickHeld && (touchInGameplay || touchInventoryOpen) && !touchInVehicle
        && rawDy < -reach
        && _abs(touchStickRaw.x - touchStickCentre.x) < touchStickRadius * 1.2f;

    extern ENGINE_API int g_touch_game_sprint;
    // Бег, включённый своей клавишей, кончается, когда игра сама его погасила.
    if (touchSprintManual && g_touch_game_sprint == 0 && Device.dwTimeContinual - touchSprintManualTime > 500)
        touchSprintManual = false;
    const bool wantSprint = !touchInVehicle && (touchSprintReached || touchAutoRun || touchSprintManual);
    // Бег в игре -- переключатель, отдельной клавиши «держать бег» нет. Что
    // он сейчас включён, говорит сама игра (g_touch_game_sprint): игра гасит
    // бег сама -- усталость, прыжок, выстрел, -- и счёт «на своей стороне»
    // расходился с ней, после чего площадка бега бег выключала.
    const bool gameSprint = g_touch_game_sprint >= 0 ? g_touch_game_sprint != 0 : touchSprintOn;
    // Только пока идёт сама игра: в меню и в окнах мир не обновляется (или клавиша
    // уходит окну), состояние бега не меняется, и переключатель нажимался бы каждые
    // 250 мс -- меню отвечало звуком (решение пользователя 3.10: «звук при автобеге в меню»).
    if (wantSprint != gameSprint && touchInGameplay && Device.dwTimeContinual - touchSprintToggleTime > 250)
    {
        const int dik = GetActionDik(kSPRINT_TOGGLE);
        if (dik != -1)
        {
            TouchKeyPress(dik);
            touchPendingKeyRelease = dik;
        }
        touchSprintToggleTime = Device.dwTimeContinual;
    }
    touchSprintOn = wantSprint;

    // «Присесть» с удержанием: палец держат на кнопке -- вполовину переходит в полное приседание.
    if (touchCrouchWatch >= 0)
    {
        const bool alive = touchCrouchWatch < int(touchButtons.size()) && touchButtons[touchCrouchWatch].pressed &&
            !touchButtons[touchCrouchWatch].releasePending && touchCrouch == 1;
        if (!alive)
            touchCrouchWatch = -1;
        else if (Device.dwTimeContinual - touchCrouchWatchT >= 350)
        {
            touchCrouch = 2;
            touchCrouchWatch = -1;
        }
    }

    bool lowHold = false;
    bool haveLow = false;
    for (const auto& b : touchButtons)
    {
        if (!b.low_hold)
            continue;
        haveLow = true;
        if (b.pressed)
            lowHold = true;
    }
    // Фиксация живёт, пока есть сама кнопка и включена настройка; иначе приседание зависло бы без кнопки.
    if (!g_touch_low_latch || !haveLow)
        touchLowLatched = false;
    lowHold = g_touch_low_latch ? touchLowLatched : lowHold;

    const bool wantAccel = !touchInVehicle
        && ((touchCrouch == 2) || lowHold || (touchCrouch == 0 && creeping && !wantSprint));
    if (wantAccel != touchAccelHeld)
    {
        const int dik = GetActionDik(kACCEL);
        if (dik != -1)
        {
            if (wantAccel)
                TouchKeyPress(dik);
            else
                TouchKeyRelease(dik);
        }
        touchAccelHeld = wantAccel;
    }

    const int crouchDik = GetActionDik(kCROUCH);
    if (crouchDik != -1)
    {
        const bool wantCrouch = (touchCrouch != 0 || lowHold) && !touchInVehicle;
        const bool held = crouchDik < int(COUNT_KB_BUTTONS) && keyboardState[crouchDik];
        if (wantCrouch != held)
        {
            if (wantCrouch)
                TouchKeyPress(crouchDik);
            else
                TouchKeyRelease(crouchDik);
        }
    }
}

void CInput::TouchApplyStick()
{
    // Deliberately expressed as the four movement actions rather than as an
    // analogue axis: that is what the keyboard produces, so every consumer --
    // the actor, the animation state machine, the scripts -- sees exactly what
    // it sees on desktop.
    static constexpr EGameActions keys[4] = { kFWD, kBACK, kL_STRAFE, kR_STRAFE };

    std::bitset<4> wanted;
    if (touchAutoRun)
        wanted.set(0); // бежим вперёд, пока не тронут стик
    else if (touchStickHeld)
    {
        const float dx = touchStickPos.x - touchStickCentre.x;
        const float dy = touchStickPos.y - touchStickCentre.y;
        const float dead = TOUCH_STICK_DEAD * touchStickRadius;

        if (dy < -dead)
            wanted.set(0);
        if (dy > dead)
            wanted.set(1);
        if (dx < -dead)
            wanted.set(2);
        if (dx > dead)
            wanted.set(3);
    }

    for (int i = 0; i < 4; ++i)
    {
        if (wanted[i] == touchMoveKeys[i])
            continue;

        const int dik = GetActionDik(keys[i]);
        if (dik == -1)
            continue;

        if (wanted[i])
            TouchKeyPress(dik);
        else
            TouchKeyRelease(dik);
    }
    touchMoveKeys = wanted;
}

void CInput::TouchDebugAutoRun(bool on)
{
    touchAutoRun = on;
    TouchApplyStick();
}

void CInput::TouchNotePhysicalInput()
{
    const bool was = touchWasLast;
    touchWasLast = false;
    if (!padWheelOpen)
        touchWheelOpen = false; // колесо -- часть экранного управления (но не открытое геймпадом)
    if (was && !touchEditMode)
        TouchReleaseAll(false, false);
}

void CInput::TouchReleaseAll(bool keepToggles, bool keepStick)
{
    touchZoomHeld = false;
    touchMsgHeld = false;
    if (!keepStick)
        touchAutoRun = false;
    touchSprintReached = false;
    if (!keepToggles)
    {
        touchCrouch = 0;
        touchLowLatched = false;
        // Наклон, отложенный до следующего кадра, тоже отменяется: иначе он включился бы уже без кнопки.
        touchPendingLeanPress = -1;
    }
    for (auto& b : touchButtons)
    {
        if (keepToggles && !b.opens_wheel)
            continue;
        // У кнопки с фиксацией зажата настоящая клавиша -- её надо отпустить
        // руками: b.pressed для такой кнопки снимается сразу на нажатии, и
        // общий обход ниже до неё не дойдёт.
        if (b.latching && b.latched)
            TouchKeyRelease(TouchButtonDik(b));
        b.latched = false;
    }
    TouchApplyModes(); // отпускает приседание, замедление и бег
    if (!keepStick)
    {
        touchStickReleasePending = false;
        touchStickHeld = false;
    }
    touchLookReleasePending = false;
    touchLookHeld = false;
    if ((touchClick == TouchClick::Held || touchClick == TouchClick::Release) && !cbStack.empty())
        cbStack.back()->IR_OnMouseRelease(MOUSE_1);
    TouchHoldMouse(false);
    touchClick = TouchClick::None;
    touchPinch = false;
    TouchApplyStick();

    for (auto& b : touchButtons)
    {
        if (!b.pressed)
            continue;
        b.pressed = false;
        b.releasePending = false;
        if (!b.command && !b.low_hold)
            TouchKeyRelease(TouchButtonDik(b));
    }
}

void CInput::TouchUpdate()
{
    ZoneScoped;

    TouchEditUpdate();
    TouchSyncLatching();


    TouchAdvanceClick();

    // The on-screen controls belong to the game, not to the menus. The main
    // menu doubles as the in-game pause menu, so this covers both.
    // Пока ввод у интерфейса -- КПК, диалог, ролик -- экранных кнопок нет:
    // ни нарисованных, ни ловящих касания. Иначе тап по интерфейсу уходил
    // выстрелом, а зона миникарты продолжала открывать и закрывать КПК там,
    // где самой миникарты уже нет.
    const bool gameplay = g_pGameLevel && !g_ui_takes_input && !g_player_hud_hidden
        && !(g_pGamePersistent && g_pGamePersistent->m_pMainMenu
            && g_pGamePersistent->m_pMainMenu->IsActive());

    touchMenuActive = g_pGamePersistent && g_pGamePersistent->m_pMainMenu && g_pGamePersistent->m_pMainMenu->IsActive();
    touchInGameDialog = !gameplay && g_pGameLevel
        && !(g_pGamePersistent && g_pGamePersistent->m_pMainMenu
            && g_pGamePersistent->m_pMainMenu->IsActive());

    if (g_actor_alive != touchWasAlive)
    {
        touchWasAlive = g_actor_alive;
        if (!g_actor_alive)
            touchDeathTime = Device.dwTimeContinual;
    }

    if (gameplay != touchInGameplay)
    {
        Msg("* Касание [режим сменился на %s, всё отпущено], время %u",
            gameplay ? "игру" : "интерфейс", Device.dwTimeContinual);
        // Не оставляем зажатых пальцем клавиш при смене режима; приседание и
        // фиксации остаются (инвентарь открыли сидя -- сидим и дальше).
        // Стик под пальцем переживает открытие и закрытие рюкзака: игрок идёт
        // и на ходу открыл инвентарь -- идёт дальше (решение пользователя).
        // Автобег (палец отпущен на площадке бега) -- так же: рюкзак его не
        // гасит.
        // КПК (и возврат из него) автобег тоже не гасит (решение пользователя 13.10): пока КПК открыт,
        // удержание клавиш до персонажа не доходит (TouchSuppressHold), после закрытия бег продолжается.
        const bool keepStick = (((touchStickHeld && !touchStickReleasePending) || touchAutoRun) &&
            (gameplay || touchInventoryOpen)) || (touchAutoRun && touchPdaOpen);
        TouchReleaseAll(true, keepStick);
        touchWheelOpen = false; // КПК, разговор -- колесу там не место
        touchWheelHeld = false;
        touchWheelSector = -1;
        for (auto& b : touchButtons)
            if (b.opens_wheel)
                b.latched = false;
        touchInGameplay = gameplay;
        if (gameplay)
        {
            touchGameplaySince = Device.dwTimeContinual;
            // Приседание и наклоны персонаж держит по удержанию клавиши
            // (IR_OnKeyboardHold): раз они не отпускались, стойка вернётся сама.
            // Повторное нажатие здесь не нужно -- в режиме «приседание
            // переключателем» оно подняло бы персонажа.
        }
    }

    // Удержание у трупа (кнопка «Использовать» или палец на строке/силуэте) -- тащить.
    if (!gameplay)
        touchCorpseUseHeld = false;
    else if (!touchCorpseDragDone)
    {
        if (touchCorpseUseHeld)
        {
            if (!TouchCorpseHint())
                touchCorpseUseHeld = false; // отвернулись от трупа -- обыскивать нечего
            else if (Device.dwTimeContinual - touchCorpseUseTime >= TOUCH_CORPSE_HOLD)
            {
                Msg("* Касание: удержание «Использовать» у трупа -- тащить, кадр %u", Device.dwFrame);
                TouchCorpseDrag();
            }
        }
        else if (touchLookHeld && !touchLookReleasePending && !touchLookMoved &&
            Device.dwTimeContinual - touchLookTime >= TOUCH_CORPSE_HOLD)
        {
            for (const auto& hint : touchHints)
            {
                if (hint.accel_on_hold && hint.rect.in(touchLookStart))
                {
                    Msg("* Касание: удержание подсказки у трупа -- тащить, кадр %u", Device.dwFrame);
                    TouchCorpseDrag();
                    break;
                }
            }
        }
    }

    if (touchWasLast)
        TouchApplyModes();

    // Удержание огня у оружия без переключения режимов -- повторные нажатия:
    // нажатие на один кадр, следующее -- не раньше, чем через интервал (время
    // между выстрелами оружия, на две пятых больше: решение пользователя
    // 30.09). Быстрое касание даёт ровно один выстрел: раньше нажатие
    // повторялось каждые два кадра, и обрез успевал выстрелить дважды, а то и
    // выпустить весь магазин. Характеристики оружия не трогаются. У оружия с
    // режимами (автомат) удержание остаётся удержанием: иначе каждая «очередь»
    // начиналась бы заново и сбрасывала отдачу.
    if (gameplay && (touchFireRepeat || touchFireSingle))
    {
        for (const auto& b : touchButtons)
        {
            if (b.action != kWPN_FIRE || !b.pressed || b.releasePending || !TouchButtonVisible(b))
                continue;
            const int fireDik = GetActionDik(kWPN_FIRE);
            const int altDik = touchFireCombo ? GetActionDik(kWPN_ZOOM) : -1;
            const bool fireHeld = TouchKeyHeld(fireDik);
            const bool altHeld = altDik != -1 && TouchKeyHeld(altDik);
            if (fireHeld || altHeld)
            {
                if (Device.dwFrame != touchFireRepeatTime)
                {
                    if (fireHeld)
                        TouchKeyRelease(fireDik);
                    if (altHeld)
                        TouchKeyRelease(altDik);
                    touchFireRepeatFrame = Device.dwFrame;
                }
            }
            else if (!touchFireSingle && touchFireReady && Device.dwFrame != touchFireRepeatFrame &&
                Device.dwTimeContinual - touchFireLastPressMs >= u32(std::max(touchFireInterval, 0.06f) * 1000.f))
            {
                // Нож: касание -- обычный удар (ЛКМ); удержание -- удар как по ПКМ
                // (комбо ЛКМ+ПКМ в «Чистом небе» нет; решение пользователя 2.10).
                if (touchFireCombo && altDik != -1)
                {
                    TouchKeyPress(altDik);
                    touchFireComboAlt = true;
                }
                else
                    TouchKeyPress(fireDik);
                touchFireRepeatTime = Device.dwFrame;
                touchFireLastPressMs = Device.dwTimeContinual;
            }
            break;
        }

        // Нож, кнопка прицела (сильный удар): при удержании удар повторяется, как у обычной атаки (5.11).
        if (touchKnife && g_touch_fire_auto)
        {
            for (const auto& b : touchButtons)
            {
                if (b.action != kWPN_ZOOM || !b.pressed || b.releasePending || !TouchButtonVisible(b))
                    continue;
                const int zoomDik = GetActionDik(kWPN_ZOOM);
                if (TouchKeyHeld(zoomDik))
                {
                    if (Device.dwFrame != touchFireRepeatTime)
                    {
                        TouchKeyRelease(zoomDik);
                        touchFireRepeatFrame = Device.dwFrame;
                    }
                }
                else if (Device.dwFrame != touchFireRepeatFrame && Device.dwTimeContinual - touchFireLastPressMs >= 60)
                {
                    TouchKeyPress(zoomDik);
                    touchFireRepeatTime = Device.dwFrame;
                    touchFireLastPressMs = Device.dwTimeContinual;
                }
                break;
            }
        }

        // Палец ушёл с кнопки ножа -- отпускаем и правую кнопку, если она
        // осталась зажатой (левую отпускает сама кнопка).
        if (touchFireCombo)
        {
            bool down = false;
            for (const auto& b : touchButtons)
                down |= b.action == kWPN_FIRE && b.pressed && !b.releasePending;
            const int altDik = GetActionDik(kWPN_ZOOM);
            if (!down && altDik != -1 && TouchKeyHeld(altDik))
                TouchKeyRelease(altDik);
        }
    }


    // Пока стик держат -- раз в полсекунды пишем, куда он отклонён и какие
    // клавиши движения из-за этого нажаты.
    if (g_touch_log && touchStickHeld)
    {
        static u32 lastReport = 0;
        if (Device.dwTimeContinual - lastReport > 500)
        {
            lastReport = Device.dwTimeContinual;
            Fvector2 off;
            off.sub(touchStickPos, touchStickCentre);
            Msg("* Касание [стик держат] смещение (%.0f, %.0f) из радиуса %.0f, время %u",
                off.x, off.y, touchStickRadius, Device.dwTimeContinual);
        }
    }

    TouchApplyGyro(gameplay);

    SDL_Event events[MAX_TOUCH_EVENTS];
    SDL_PumpEvents();
    const int count = SDL_PeepEvents(events, MAX_TOUCH_EVENTS,
        SDL_GETEVENT, SDL_FINGERDOWN, SDL_FINGERMOTION);

    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);

    // Касания, пролежавшие в очереди, пока игра грузилась (или стояла по
    // другой причине), -- старые: палец по экрану загрузки доходил до уровня
    // уже после неё, и тап в левом верхнем углу открывал КПК, а тап по кнопке
    // огня стрелял бы. Нажатие старше этого срока выбрасываем вместе с его
    // ведением и отпусканием.
    constexpr u32 TOUCH_STALE_MS = 300;
    const u32 now = SDL_GetTicks();
    // На слабом устройстве (или в тяжёлом меню) кадр сам длиннее 300 мс, и
    // «старым» оказывалось почти каждое нажатие -- меню не нажималось. Поэтому
    // срок не короче двух обычных кадров. Обычный кадр -- медиана пяти
    // последних: одна долгая загрузка её не сдвигает.
    static u32 pollGaps[5]{};
    static u32 pollGapPos = 0, lastPoll = 0;
    if (lastPoll)
        pollGaps[pollGapPos++ % 5] = now - lastPoll;
    lastPoll = now;
    u32 sortedGaps[5];
    std::copy(std::begin(pollGaps), std::end(pollGaps), std::begin(sortedGaps));
    std::sort(std::begin(sortedGaps), std::end(sortedGaps));
    const u32 staleMs = std::min<u32>(std::max<u32>(sortedGaps[2] * 2, TOUCH_STALE_MS), 2000);

    for (int i = 0; i < count; ++i)
    {
        const SDL_TouchFingerEvent& e = events[i].tfinger;
        const Fvector2 pos{ e.x * w, e.y * h };

        if (events[i].type == SDL_FINGERDOWN)
        {
            // знаковая разность: метка события чуть позже нашего чтения часов -- не «очень старое»
            if (s32(now - e.timestamp) > s32(staleMs))
            {
                touchStaleFingers.insert(e.fingerId);
                Msg("* Касание: старое нажатие (%.0f, %.0f), %u мс в очереди -- пропущено", pos.x, pos.y,
                    now - e.timestamp);
                continue;
            }
            // Свежее нажатие -- это новый палец, даже если номер прежний
            // (Android раздаёт номера заново). Если отпускание старого до нас
            // не дошло, пометка «старый» висела бы на номере, и у нового
            // пальца пропадали бы ведение и отпускание: камера шла рывками, а
            // кнопка залипала и нажималась заново.
            touchStaleFingers.erase(e.fingerId);
        }
        else if (touchStaleFingers.count(e.fingerId))
        {
            if (events[i].type == SDL_FINGERUP)
                touchStaleFingers.erase(e.fingerId);
            continue;
        }

        // Сырое событие, как его отдал SDL. Нужно, чтобы понять, кто рвёт
        // удержание: система присылает пары «убрал/поставил» или путается в
        // номерах пальцев и устройств. Ведение пальца сюда не пишем: оно
        // приходит каждый кадр на каждый палец, и запись в журнал сама по
        // себе заметно съедала кадры.
        if (g_touch_log && events[i].type != SDL_FINGERMOTION)
            Msg("* Палец: %s устройство %lld палец %lld (%.0f, %.0f) давление %.2f кадр %u",
                events[i].type == SDL_FINGERDOWN ? "вниз " : "вверх",
                (long long)e.touchId, (long long)e.fingerId, pos.x, pos.y, e.pressure,
                Device.dwFrame);

        touchEventTicks = e.timestamp;
        if (TouchEditPadEvent(events[i].type, e.fingerId, pos, gameplay))
            continue;
        switch (events[i].type)
        {
        case SDL_FINGERDOWN:
            // Открытая консоль: касание снова открывает экранную клавиатуру, если её закрыли (24.10).
            if (Console && Console->bVisible)
                Console->OnTouchTap();
            // Взялись за экран после геймпада -- подсказки и крестовина геймпада прячутся (24.10).
            if (currentInputType == Controller)
                SetCurrentInputType(KeyboardMouse);
            TouchFingerDown(e.fingerId, pos, gameplay);
            break;
        case SDL_FINGERMOTION:
            TouchFingerMove(e.fingerId, pos, gameplay);
            break;
        case SDL_FINGERUP:
            TouchFingerUp(e.fingerId, pos, gameplay);
            break;
        }
    }

    TouchApplyLook(false);
    TouchApplyStick();

    // Сводка обзора за кадр (touch_log): рывки камеры видны как кадры без
    // событий между кадрами с большими скачками.
    if (g_touch_log && touchLookHeld)
    {
        Msg("* Обзор: кадр %u, событий %u, сдвиг (%.1f, %.1f), палец %lld", Device.dwFrame, touchLogLookEvents,
            touchLogLookSum.x, touchLogLookSum.y, (long long)touchLookFinger);
    }
    touchLogLookEvents = 0;
    touchLogLookSum.set(0.f, 0.f);
}

// Шрифты подписей (создаются при первой необходимости).
static void TouchEnsureFonts()
{
    // Подписи идут своим заходом: шрифт рисует сам.
    if (!g_touch_font)
    {
        // hud_font_di (ui_font_hud_01) -- только кириллица, и языкового
        // суффикса движок ему не даёт. Латинским языкам (шрифты _west) --
        // шрифт интерфейса: он суффикс получает, и «É», «Ü» в нём есть.
        // Подписи кнопок -- шрифтом со строчными буквами (hud_font_di рисует
        // только заглавные: «ОГОНЬ» вместо «Огонь»; решение пользователя
        // 30.09). Сокращения (КПК, ПНВ) заглавными записаны в самих строках.
        g_touch_font = xr_new<CGameFont>("ui_font_letterica18_russian", CGameFont::fsDeviceIndependent);
    }

    // Гарнитура -- как у заголовка «Сенсорное управление» (graffiti), кегли
    // подобраны так, чтобы строку почти не масштабировать: растянутая мелкая
    // растровая гарнитура выходит тонкой и размытой.
    if (!g_touch_font_big)
        g_touch_font_big = xr_new<CGameFont>("ui_font_graff_50", CGameFont::fsDeviceIndependent);
    if (!g_touch_font_key)
        g_touch_font_key = xr_new<CGameFont>("ui_font_graff_32", CGameFont::fsDeviceIndependent);
}

// Строка по центру круга (cx, cy), вписанная в него: шрифт растягивается
// или сжимается целиком (ширина глифа у шрифта фиксирована, растёт только
// вместе с масштабом строки, touch_ui_xform.h).
static void TouchCentredText(CGameFont* font, float base_height, cpcstr text, float cx, float cy, float diameter,
    float fill, u32 colour, bool shadow)
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    font->SetHeightI(base_height);
    font->SetAligment(IGameFont::alCenter);
    const float glyph_h = base_height * h;
    const float width = std::max(font->SizeOf_(text), 1.f);
    // Сама буква -- примерно 0.7 высоты строки шрифта.
    const float k = std::clamp(std::min(fill * diameter / width, fill * diameter / (0.7f * glyph_h)), 0.4f, 1.8f);
    TouchUiXformScope scope(cx, cy, k, 1.f);
    // Строка шрифта ниже самой буквы на подпись под строкой: чтобы буква стояла
    // по центру круга, строку поднимаем на ту же долю (проверено снимком).
    const float top = cy - 0.5f * glyph_h + 0.073f * glyph_h;
    if (shadow)
    {
        font->SetColor(color_rgba(0, 0, 0, u32(color_get_A(colour) * 0.9f)));
        font->OutI(2.f * (cx + 2.f) / w - 1.f, 2.f * (top + 2.f) / h - 1.f, "%s", text);
    }
    font->SetColor(colour);
    font->OutI(2.f * cx / w - 1.f, 2.f * top / h - 1.f, "%s", text);
}

// Подпись «своей клавиши»: название клавиши, а пока клавиши нет -- «X».
void CInput::TouchDrawCustomLabel(const TouchButton& b, bool lit)
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const float alpha = touchEditMode ? std::max(TouchButtonAlpha(b), 0.35f) : TouchButtonAlpha(b);
    // Белая всегда: не серая в покое и не жёлтая под пальцем или в редакторе
    // (решение пользователя 30.09). lit -- для прочих подписей.
    (void)lit;
    const u32 colour = color_rgba(255, 255, 255, u32(255.f * alpha));
    string128 name;
    const bool named = b.custom_key >= 0 && GetKeyName(b.custom_key, name, sizeof(name));
    if (named)
        TouchCentredText(g_touch_font_key, 0.042f, name, b.x * w, b.y * h, b.radius * h * 2.f, 0.6f, colour, touchEditMode);
    else
        TouchCentredText(g_touch_font_big, 0.065f, "...", b.x * w, b.y * h, b.radius * h * 2.f, 0.5f, colour, false);
}

// В игре подписи «своих клавиш» рисуются после картинок кнопок (HUDManager.cpp):
// раньше они оказывались под кругом кнопки.
void CInput::TouchDrawCustomLabels()
{
    if (touchEditMode || !GEnv.UIRender)
        return;
    bool any = false;
    for (const auto& b : touchButtons)
        any |= (b.custom || b.mod_text) && TouchButtonVisible(b);
    if (!any)
        return;
    TouchEnsureFonts();
    for (size_t i = 0; i < touchButtons.size(); ++i)
    {
        const auto& b = touchButtons[i];
        if (b.custom && TouchButtonVisible(b))
            TouchDrawCustomLabel(b, b.pressed || b.latched);
        else if (b.mod_text && TouchButtonVisible(b))
            TouchDrawModLabel(b);
    }
    g_touch_font_key->OnRender();
    g_touch_font_big->OnRender();
}

// Подпись действия мода без значка: его название по центру круга.
void CInput::TouchDrawModLabel(const TouchButton& b)
{
    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);
    const u32 colour = color_rgba(255, 255, 255, u32(255.f * TouchButtonAlpha(b)));
    const xr_string name = StringTable().translate(b.caption).c_str();
    TouchCentredText(g_touch_font_key, 0.030f, name.c_str(), b.x * w, b.y * h, b.radius * h * 2.f, 0.78f, colour, false);
}

void CInput::TouchDraw()
{
    // Рисуем один раз за кадр, кто бы ни попросил.
    //
    // The game draws its own interface at the end of the level render, and the
    // controls have to go under it: a conversation puts its lines in the
    // bottom-left corner, exactly where the stick lives, and text drawn under
    // a button is not something a player should have to read through. So the
    // level asks for them just before its interface, and the render sequence
    // still asks at the end -- for the frames where the level did not draw at
    // all.
    if (!g_touch_add_menu)
    {
        touchAddScroll = 0.f;
        touchAddDown = false;
    }
    if (touchDrawnFrame == Device.dwFrame)
        return;
    touchDrawnFrame = Device.dwFrame;

    if (!GEnv.UIRender)
        return;
    if (!touchEditMode && (!touchWasLast || !touchInGameplay || (!g_actor_alive && !touchSpectator)))
        return;

    const float w = float(Device.dwWidth);
    const float h = float(Device.dwHeight);

    // Круги кнопок, кольцо и ручка стика, колесо выбора оружия -- всё это
    // теперь текстуры, а текстурный треугольник отсюда не выходит (см.
    // HUDManager.cpp, TouchDrawButtons/TouchDrawStick/TouchDrawWheel): этот
    // проход идёт раньше, чем игра открывает свой интерфейс, в состоянии,
    // оставшемся от рендера мира. Здесь остаётся то, что рисуется линиями,
    // -- то есть, после перевода всего на текстуры, только подписи ниже.

    TouchEnsureFonts();
    // Журнал для бетатестеров (20.10, Infinix Hot 40 Pro: в редакторе нет подписей) -- раз на открытие редактора:
    // есть ли шрифты и доходит ли кадр до вывода подписей.
    {
        static bool logged = false;
        if (!touchEditMode)
            logged = false;
        else if (!logged)
        {
            logged = true;
            Msg("* Касание: подписи редактора -- шрифты %d/%d/%d, кнопок %u, меню «Добавить» %d, экран %ux%u",
                int(g_touch_font != nullptr), int(g_touch_font_big != nullptr), int(g_touch_font_key != nullptr),
                u32(touchButtons.size()), g_touch_add_menu, Device.dwWidth, Device.dwHeight);
        }
    }
    const auto centred = [](CGameFont* font, float base_height, cpcstr text, float cx, float cy, float diameter,
                             float fill, u32 colour, bool shadow)
    { TouchCentredText(font, base_height, text, cx, cy, diameter, fill, colour, shadow); };

    if (g_touch_font && g_touch_font_big && g_touch_font_key)
    {
        // Меню «Добавить кнопки»: заголовок и подпись под каждым шаблоном.
        if (touchEditMode && g_touch_add_menu)
        {
            const Frect menu = TouchAddMenuRect();
            // Подписи -- идентификаторы строк: переводятся, как весь интерфейс.
            cpcstr title = StringTable().translate("ui_touch_add_title").c_str();
            // Меню «Добавить кнопку» -- белым (решение пользователя 28.09):
            // серые подписи на тёмном фоне читались плохо.
            g_touch_font->SetColor(color_rgba(255, 255, 255, 255));
            g_touch_font->SetHeightI(0.022f);
            g_touch_font->SetAligment(IGameFont::alCenter);
            const float ty = menu.top + 0.05f * menu.height();
            g_touch_font->OutI(2.f * (menu.left + menu.width() * 0.5f) / w - 1.f, 2.f * ty / h - 1.f, "%s", title);
            // Заголовок -- сразу: он выше списка, и под ножницами списка (их ставили до вывода) его срезало.
            g_touch_font->OnRender();
            // Текст -- без ножниц: на пути Vulkan 1.1 с поворотом экрана (Mali-G57, Infinix Hot 40 Pro) текст под
            // ножницами не выводился вовсе -- значки были, подписей не было (20.10). Подпись рисуется, пока видна
            // хоть часть её; круги кнопок по-прежнему уходят под край (HUDManager.cpp).
            const float area_top_px = menu.top + 0.14f * menu.height();
            const float area_bottom_px = menu.bottom + 0.05f * h;
            const float caption_half = 0.012f * h;
            for (size_t k = 0; k < touchMenuKinds.size(); ++k)
            {
                Fvector2 c;
                float r;
                TouchAddMenuCell(k, c, r);
                // Подпись и «...» на круге пропадают, только когда целиком ушли за край списка (сверху -- за его
                // верх, снизу -- за экран), а не при первом касании края (бетатестер, 22.10).
                if (touchTemplates[touchMenuKinds[k]].custom && c.y + 0.25f * r >= area_top_px && c.y - 0.25f * r < h)
                    centred(g_touch_font_big, 0.065f, "...", c.x, c.y, 2.f * r, 0.5f, color_rgba(255, 255, 255, 255), false);
                const float caption_y = c.y + r * 1.25f;
                if (caption_y + caption_half < area_top_px || caption_y - caption_half > h)
                    continue;
                cpcstr caption = StringTable().translate(touchTemplates[touchMenuKinds[k]].caption).c_str();
                g_touch_font->SetColor(color_rgba(255, 255, 255, 255));
                g_touch_font->SetHeightI(0.018f);
                g_touch_font->SetAligment(IGameFont::alCenter);
                g_touch_font->OutI(2.f * c.x / w - 1.f, 2.f * (c.y + r * 1.25f) / h - 1.f, "%s", caption);
            }
            g_touch_font->OnRender();
            g_touch_font_big->OnRender();
            g_touch_font_key->OnRender();
            return;
        }

        for (size_t i = 0; i < touchButtons.size(); ++i)
        {
            const auto& b = touchButtons[i];
            if (!TouchButtonVisible(b) || !b.caption)
                continue;
            // «Своя клавиша»: на круге -- название выбранной клавиши, пока
            // клавиши нет -- «X». В игре её рисует TouchDrawCustomLabels
            // (после картинок кнопок), здесь -- только в редакторе.
            if (b.custom)
            {
                if (touchEditMode)
                {
                    TouchDrawCustomLabel(b, b.pressed || b.latched || int(i) == touchEditSel);
                    // Под кнопкой -- как у остальных: что она такое и какую клавишу нажимает.
                    string128 key_name;
                    string256 under;
                    const bool named = b.custom_key >= 0 && GetKeyName(b.custom_key, key_name, sizeof(key_name));
                    if (named)
                        xr_sprintf(under, "%s: %s", StringTable().translate(b.caption).c_str(), key_name);
                    else
                        xr_strcpy(under, StringTable().translate(b.caption).c_str());
                    const bool sel = int(i) == touchEditSel;
                    const float calpha = std::max(TouchButtonAlpha(b), 0.35f);
                    u32 ccol = sel ? TOUCH_COLOR_PRESSED : TOUCH_COLOR_IDLE;
                    if (!sel)
                        ccol = subst_alpha(ccol, 235);
                    ccol = subst_alpha(ccol, u32(float(color_get_A(ccol)) * calpha));
                    const float ccx = b.x * w, ccy = (b.y + b.radius * 1.3f) * h;
                    g_touch_font->SetHeightI(0.018f);
                    g_touch_font->SetAligment(IGameFont::alCenter);
                    g_touch_font->SetColor(color_rgba(0, 0, 0, u32(220.f * calpha)));
                    g_touch_font->OutI(2.f * (ccx + 2.f) / w - 1.f, 2.f * (ccy + 2.f) / h - 1.f, "%s", under);
                    g_touch_font->SetColor(ccol);
                    g_touch_font->OutI(2.f * ccx / w - 1.f, 2.f * ccy / h - 1.f, "%s", under);
                }
                continue;
            }
            // В игре подписей под кнопками нет -- только в редакторе. Кнопка
            // без своего значка подписана прямо на себе.
            const bool on_button = !touchEditMode && !TouchButtonHasIcon(b);
            if (!touchEditMode && !on_button)
                continue;

            const float cx = b.x * w;
            // Ниже самой кнопки: сверху там теперь её собственная картинка
            // (HUDManager.cpp), и слово, наложенное на неё, читать нельзя.
            const float cy = on_button ? b.y * h - 0.009f * h : (b.y + b.radius * 1.3f) * h;
            const bool lit = b.pressed || b.latched || (touchEditMode && int(i) == touchEditSel);
            u32 colour = lit ? TOUCH_COLOR_PRESSED : TOUCH_COLOR_IDLE;
            // В редакторе подпись -- единственное, что говорит, чья это кнопка,
            // а фон под ней бывает светлым (стена в меню): там она ярче и с
            // тенью. В игре -- бледная, как была, чтобы не мешать.
            if (touchEditMode && !lit)
                colour = subst_alpha(colour, 235);
            // Прозрачность 0 -- кнопки в игре не видно совсем; в редакторе
            // подпись остаётся, иначе такую кнопку не найти и не выбрать.
            const float alpha = touchEditMode ? std::max(TouchButtonAlpha(b), 0.35f) : TouchButtonAlpha(b);
            colour = subst_alpha(colour, u32(float(color_get_A(colour)) * alpha));
            g_touch_font->SetHeightI(0.018f);
            g_touch_font->SetAligment(IGameFont::alCenter);
            cpcstr caption = StringTable().translate(b.caption).c_str();
            if (touchEditMode)
            {
                g_touch_font->SetColor(color_rgba(0, 0, 0, u32(220.f * alpha)));
                g_touch_font->OutI(2.f * (cx + 2.f) / w - 1.f, 2.f * (cy + 2.f) / h - 1.f, "%s", caption);
            }
            g_touch_font->SetColor(colour);
            g_touch_font->OutI(2.f * cx / w - 1.f, 2.f * cy / h - 1.f, "%s", caption);
        }
        g_touch_font->OnRender();
        g_touch_font_big->OnRender();
        g_touch_font_key->OnRender();
    }
}

#endif // XR_PLATFORM_ANDROID
