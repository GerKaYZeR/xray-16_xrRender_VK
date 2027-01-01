#pragma once

#include <bitset>

#include <SDL.h>

#include "xrCore/_vector2.h"

#if !defined(__EMSCRIPTEN__) && !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IOS) && !defined(__amigaos4__)
#   define SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE 1
#else
#   define SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE 0
#endif

// xr_level_controller.h includes this header, so it cannot be included back.
// The enum has a fixed underlying type, which is enough to name it here.
enum EGameActions : u32;

DECLARE_MESSAGE(KeyMapChanged);

enum EMouseButton
{
    MOUSE_INVALID = SDL_NUM_SCANCODES,
    MOUSE_1, // Left
    MOUSE_2, // Right
    MOUSE_3, // Middle
    MOUSE_4, // X1
    MOUSE_5, // X2
    MOUSE_MAX,
    MOUSE_COUNT = MOUSE_MAX - MOUSE_INVALID - 1
};

enum EControllerButton
{
    XR_CONTROLLER_BUTTON_INVALID = MOUSE_MAX,
    XR_CONTROLLER_BUTTON_A,
    XR_CONTROLLER_BUTTON_B,
    XR_CONTROLLER_BUTTON_X,
    XR_CONTROLLER_BUTTON_Y,
    XR_CONTROLLER_BUTTON_BACK,
    XR_CONTROLLER_BUTTON_GUIDE,
    XR_CONTROLLER_BUTTON_START,
    XR_CONTROLLER_BUTTON_LEFTSTICK,
    XR_CONTROLLER_BUTTON_RIGHTSTICK,
    XR_CONTROLLER_BUTTON_LEFTSHOULDER,
    XR_CONTROLLER_BUTTON_RIGHTSHOULDER,
    XR_CONTROLLER_BUTTON_DPAD_UP,
    XR_CONTROLLER_BUTTON_DPAD_DOWN,
    XR_CONTROLLER_BUTTON_DPAD_LEFT,
    XR_CONTROLLER_BUTTON_DPAD_RIGHT,
    XR_CONTROLLER_BUTTON_MISC1,    /* Xbox Series X share button, PS5 microphone button, Nintendo Switch Pro capture button */
    XR_CONTROLLER_BUTTON_PADDLE1,  /* Xbox Elite paddle P1 */
    XR_CONTROLLER_BUTTON_PADDLE2,  /* Xbox Elite paddle P3 */
    XR_CONTROLLER_BUTTON_PADDLE3,  /* Xbox Elite paddle P2 */
    XR_CONTROLLER_BUTTON_PADDLE4,  /* Xbox Elite paddle P4 */
    XR_CONTROLLER_BUTTON_TOUCHPAD, /* PS4/PS5 touchpad button */
    XR_CONTROLLER_BUTTON_MAX,
    XR_CONTROLLER_BUTTON_COUNT = XR_CONTROLLER_BUTTON_MAX - XR_CONTROLLER_BUTTON_INVALID - 1
};

// SDL has separate axes for X and Y, we don't. Except trigger. Trigger should be separated.
enum EControllerAxis
{
    XR_CONTROLLER_AXIS_INVALID = XR_CONTROLLER_BUTTON_MAX,
    XR_CONTROLLER_AXIS_LEFT,
    XR_CONTROLLER_AXIS_RIGHT,
    XR_CONTROLLER_AXIS_TRIGGER_LEFT,
    XR_CONTROLLER_AXIS_TRIGGER_RIGHT,
    XR_CONTROLLER_AXIS_MAX,
    XR_CONTROLLER_AXIS_COUNT = XR_CONTROLLER_AXIS_MAX - XR_CONTROLLER_AXIS_INVALID - 1
};

static_assert(SDL_CONTROLLER_AXIS_MAX == 6,
    "EControllerAxis needs to be updated to match changes in SDL_GameControllerAxis.");

struct ControllerAxisState
{
    union
    {
        Fvector2 xy;
        struct
        {
            float x, y;
        };
    };
    float magnitude;

    ControllerAxisState() = default;

    constexpr ControllerAxisState(const float v)
        : xy{ v, v }, magnitude{ v } {}

    constexpr ControllerAxisState(const float x, const float y, const float mag)
        : xy{ x, y }, magnitude{ mag } {}

    constexpr ControllerAxisState(const Fvector2& vec, const float mag)
        : xy{ vec }, magnitude{ mag } {}

    constexpr ControllerAxisState(Fvector2&& vec, const float mag)
        : xy{ std::move(vec) }, magnitude{ mag } {}

    ControllerAxisState(const float x, const float y)
        : ControllerAxisState(Fvector2{ x, y }) {}

    ControllerAxisState(const Fvector2& vec)
        : xy{ vec }, magnitude{ vec.magnitude() } {}
};

// Make sure it fits the C++ standard requirements on unions and we can use default constructor
static_assert(std::is_trivial_v<ControllerAxisState>);

struct ENGINE_API ControllerState
{
    union
    {
        ControllerAxisState axes[XR_CONTROLLER_AXIS_COUNT]{};
        struct
        {
            ControllerAxisState left;
            ControllerAxisState right;
            ControllerAxisState trigger_left;
            ControllerAxisState trigger_right;
        } axis;
    };
    static_assert(sizeof(axes) == sizeof(axis),
        "New axis added in EControllerAxis. "
        "Please, add new corresponding *named* axis.");

    std::bitset<XR_CONTROLLER_BUTTON_COUNT> buttons;

    Fvector gyroscope{};

    s32 id{ -1 }; // The current active controller ID

    const ControllerAxisState& get_axis(const int key) const noexcept
    {
        if (key > XR_CONTROLLER_AXIS_INVALID && key < XR_CONTROLLER_AXIS_MAX)
        {
            const int idx = key - (XR_CONTROLLER_AXIS_INVALID + 1);
            return axes[idx];
        }
        static ControllerAxisState dummy{};
        return dummy;
    }

    bool attitude_changed() const;
};

class ENGINE_API IInputReceiver;

// Окно разговора открыто: в нём остаются только кнопки «Пауза» и «Выход» (решение пользователя 4.10).
extern ENGINE_API bool g_touch_talk_open;
// Идёт подсказка tutorial_sleep (игрок у места сна): появляется кнопка «Спать».
extern ENGINE_API bool g_touch_sleep_tutorial;
extern ENGINE_API int g_touch_hide_quickbar;

class ENGINE_API CInput
    : public pureFrame,
      public pureAppActivate,
      public pureAppDeactivate
{
public:
// Игра сообщает, что открыла или закрыла КПК.
#if defined(XR_PLATFORM_ANDROID)
    void TouchSetPdaOpen(bool open) { touchPdaOpen = open; }
    void TouchSetInventoryOpen(bool open) { touchInventoryOpen = open; }
    void TouchSetActorMenuOpen(bool open) { touchActorMenuOpen = open; }
#else
    void TouchSetPdaOpen(bool) {}
    void TouchSetInventoryOpen(bool) {}
    void TouchSetActorMenuOpen(bool) {}
#endif
    [[nodiscard]] IInputReceiver* TouchReceiver(int dik) const;
    [[nodiscard]] bool TouchRoutesToLevel(int dik) const;

    enum FeedbackType
    {
        FeedbackController, // Entire gamepad
        FeedbackTriggers,
    };

    enum InputType : u8
    {
        KeyboardMouse,
        Controller,
    };

    enum
    {
        COUNT_MOUSE_BUTTONS = MOUSE_COUNT,
        COUNT_MOUSE_AXIS = 4,
        COUNT_KB_BUTTONS = SDL_NUM_SCANCODES,
    };

    struct InputStatistics
    {
        CStatTimer FrameTime;

        void FrameStart() { FrameTime.FrameStart(); }
        void FrameEnd() { FrameTime.FrameEnd(); }
    };

private:
    InputStatistics stats;

    std::bitset<COUNT_KB_BUTTONS> keyboardState;
    std::bitset<COUNT_MOUSE_BUTTONS> mouseState;
    int mouseAxisState[COUNT_MOUSE_AXIS];
    bool padInjected{};
    ControllerState controllerState;

    xr_vector<IInputReceiver*> cbStack;

    xr_vector<SDL_GameController*> controllers;

    void SetCurrentInputType(InputType type);

    void MouseUpdate();
    void KeyUpdate();
    void ControllerUpdate();

#if defined(XR_PLATFORM_ANDROID)
    // Touch input. Everything here turns finger events into the mouse and key
    // events the engine already understands, so nothing above the platform
    // layer has to know a touchscreen exists. See xr_input_touch.cpp.
public:
    // One on-screen control. The layout is a plain table so that drawing and
    // hit-testing read from the same source.
    struct TouchButton
    {
        EGameActions action;
        pcstr caption; // id строки (ui_touch_btn_*), переводится при выводе
        float x, y;    // centre, fractions of the screen
        float radius;  // fraction of screen height
        bool pressed;
        SDL_FingerID finger;
        u32 pressedFrame;    // чтобы нажатие прожило хотя бы кадр
        bool releasePending;
        u32 releaseTime;     // когда палец «убрали» -- см. отсрочку ниже
        // Кнопка-переключатель: не удерживается, а щёлкает состояние. Горит,
        // пока состояние не нулевое.
        bool toggle;
        // Кнопка с фиксацией: тап зажимает клавишу, следующий отпускает.
        // Наклон в игре -- удержание клавиши, а держать палец на экране,
        // выглядывая из-за угла, нечем: обе руки заняты стиком и огнём.
        bool latching;
        bool latched;
        // Кнопка открывает колесо выбора оружия -- видна всегда.
        bool opens_wheel;
        // Кнопка живёт только внутри колеса.
        bool wheel_only;
        // Рисовать ли её сейчас: у кнопок колеса зависит от того, что в руках.
        bool available;
        // Непрозрачность кнопки, своя (настраивается в редакторе раскладки).
        float alpha = 1.f;
        // Кнопка добавлена игроком («Добавить кнопки»); kind -- её шаблон.
        bool added = false;
        // Встроенная кнопка, убранная игроком в редакторе: не видна и не
        // нажимается. Вернуть -- через «Добавить кнопки».
        bool removed = false;
        u8 kind = 0;
        // Кнопка машины: видна, только пока игрок за рулём.
        bool vehicle = false;
        // Нажатие -- не клавиша, а команда, которую забирает игра
        // (TouchTakeCommand). Передачи, камера и ключ зажигания в игре висят
        // на клавишах пешего хода (kACCEL -- замедление, kCROUCH --
        // приседание) или вовсе ни на что не назначены (kENGINE, kCAM_*).
        bool command = false;
        // Кнопка сетевой игры (чат, покупка, таблица...): в одиночной не видна.
        bool mp_only = false;
        // Нижний ряд колеса «Снаряжение» -- кнопки сетевой игры.
        bool mp_row = false;
        // «Своя клавиша»: нажимает клавишу, которую игрок выбрал в редакторе
        // (custom_key, скан-код; -1 -- ещё не выбрана), а не действие игры.
        bool custom = false;
        int custom_key = -1;
        // «Своя клавиша» видна и в главном меню (решение пользователя 4.10).
        bool show_menu = false;
        // «Пауза» и «Выход» видны поверх окон (разговор и пр.); можно выключить в редакторе.
        bool show_ui = true;
        // «Всегда присев» (25.10): пока палец на кнопке -- игрок сидит очень низко, отпустили -- встаёт. Клавиш не шлёт,
        // а просит приседание у TouchApplyModes (как тройной щелчок кнопки приседания, но удержанием).
        bool low_hold = false;
        // Действие, которое принёс мод (Gunslinger и др.): кнопка есть, только пока мод установлен. mod_text -- у действия
        // нет значка (ui_touch_ic_mod_<имя>.dds), и на кнопке пишется его название.
        bool mod = false;
        bool mod_text = false;
    };
    // Клавиша кнопки: у «своей клавиши» -- выбранная, у прочих -- назначенная
    // действию.
    [[nodiscard]] static int TouchButtonDik(const TouchButton& b);
    // Подписи «своих клавиш» в игре: зовёт HUDManager после картинок кнопок.
    void TouchDrawCustomLabels();
    void TouchDrawCustomLabel(const TouchButton& b, bool lit);
    void TouchDrawModLabel(const TouchButton& b);
    void TouchAddModActions();

    // Какие кнопки сетевой игры сейчас нужны (нижний ряд колеса): биты -- по
    // порядку TouchMpButton. Выставляет игра (UIMainIngameWnd).
    enum TouchMpButton : u32
    {
        TouchMpChat = 1 << 0,
        TouchMpChatTeam = 1 << 1,
        TouchMpScores = 1 << 2,
        TouchMpBuy = 1 << 3,
        TouchMpSkin = 1 << 4,
        TouchMpTeam = 1 << 5,
        TouchMpRadio = 1 << 6,
        TouchMpRadio2 = 1 << 7,
        TouchMpVote = 1 << 8,
        TouchMpVoteYes = 1 << 9,
        TouchMpVoteNo = 1 << 10,
        TouchMpAdmin = 1 << 11,
        TouchMpArtefact = 1 << 12,
    };

    // Зоны, которые игра назначает на лету: значок поднимаемого предмета,
    // строка «Поговорить», строка «Тащить труп». Размер и место у каждой свои
    // и известны только в момент отрисовки, поэтому список пересобирается
    // каждый кадр -- игра очищает его и заново кладёт то, что видно сейчас.
    struct TouchHint
    {
        Frect rect;          // в пикселях экрана
        EGameActions action;
        bool with_accel;     // «Shift + F»: тащить труп, а не обыскивать
        // У трупа два действия: обыскать и тащить. Касание -- обыск, удержание
        // (здесь или на кнопке «Использовать») -- тащить (решение пользователя 20.10).
        bool accel_on_hold;
    };

    void TouchClearHints() { touchHints.clear(); }
    void TouchAddHint(const Frect& rect, EGameActions action, bool with_accel = false,
        bool accel_on_hold = false)
    {
        touchHints.push_back({ rect, action, with_accel, accel_on_hold });
    }

    // Управляет ли игрок пальцем. Пока да -- подписи вроде «(F)» в игре не
    // нужны: нажимать нечего. Стоит тронуть клавиатуру или мышь -- вернутся.
    [[nodiscard]] bool TouchIsPrimary() const { return touchWasLast; }
    // Приседание, зажатое сенсорной кнопкой, пока открыт интерфейс (разговор, рюкзак): удержание клавиши там не
    // доходит до персонажа, и без этого он вставал бы (решение пользователя 4.10).
    // Окно разговора: экранные кнопки скрыты, кроме «Паузы» и «Выхода».
    [[nodiscard]] bool TouchMenuButtons() const { return touchMenuActive && !touchInGameplay && touchWasLast; }
    [[nodiscard]] bool TouchTalkButtons() const { return (g_touch_talk_open || touchInGameDialog) && !touchInGameplay && touchWasLast; }
    [[nodiscard]] bool TouchCrouchKeptInUi() const { return touchWasLast && !touchInGameplay && touchCrouch != 0; }

    // Стик в покое -- где он стоит, когда его не держат: рисуется там в
    // редакторе и в режиме «показывать всегда».
    void TouchStickRest(Fvector2& centre, float& radius) const;
    // Зона стика, в пикселях: касание в ней ставит стик под палец, мимо неё --
    // нет. Размер постоянный, место игрок выбирает в редакторе раскладки.
    [[nodiscard]] Frect TouchStickZone() const;
    [[nodiscard]] bool TouchInStickZone(const Fvector2& pos) const;
    [[nodiscard]] float TouchStickAlpha() const;
    [[nodiscard]] bool TouchStickAlwaysVisible() const;
    [[nodiscard]] bool TouchStickSelected() const;
    // Миникарта (левый верхний угол) и худ справа внизу: размер и
    // прозрачность им задают в редакторе раскладки, как стику. Рамки -- в
    // пикселях: по ним и касание, и рамка выделения в редакторе.
    [[nodiscard]] Frect TouchMapRect() const;
    [[nodiscard]] Frect TouchHudRect() const;
    // Миникарта и худ целиком (рамка в редакторе); TouchMapRect / TouchHudRect -- их активные зоны, суженные
    // точками на углах (g_touch_*_zone_w/h).
    [[nodiscard]] Frect TouchMapFullRect() const;
    [[nodiscard]] Frect TouchHudFullRect() const;
    // Точки активной зоны в редакторе: 0 -- по горизонтали, 1 -- по вертикали.
    [[nodiscard]] Fvector2 TouchZonePoint(bool map, int which) const;
    [[nodiscard]] bool TouchMapSelected() const;
    [[nodiscard]] bool TouchHudSelected() const;
    // Меню «Добавить кнопки» редактора раскладки: шаблоны кнопок и где каждый
    // нарисован. Меню рисует игра (HUDManager), касания ловит сенсорный слой.
    [[nodiscard]] bool TouchAddMenuOpen() const;
    [[nodiscard]] bool TouchFpsDragging() const;
    // Меню показывает не все шаблоны (рации убраны), номер шаблона в
    // раскладке при этом прежний: k -- место в меню.
    [[nodiscard]] size_t TouchTemplateCount() const { return touchMenuKinds.size(); }
    [[nodiscard]] const TouchButton& TouchTemplate(size_t k) const { return touchTemplates[touchMenuKinds[k]]; }
    void TouchAddMenuCell(size_t k, Fvector2& centre, float& radius) const;
    // Шаблон целиком в окне меню (при прокрутке часть рядов скрыта) и доля прокрутки 0..1 (-1 -- не нужна).
    [[nodiscard]] bool TouchAddMenuCellVisible(size_t k) const;
    [[nodiscard]] float TouchAddMenuScrollShare(float& view_share) const;
    // Колонка полосы прокрутки справа от списка (пиксели) -- её рисует игра, касаниями управляет сенсорный слой.
    [[nodiscard]] Frect TouchAddMenuBarRect() const;
    [[nodiscard]] Frect TouchAddMenuRect() const;
    // Есть ли у кнопки свой значок: у кого нет, подпись пишется на ней самой.
    [[nodiscard]] static bool TouchButtonHasIcon(const TouchButton& b);
    // Зажата ли клавиша экранной кнопкой. Огонь и прицел привязаны к кнопкам
    // мыши, а их состояние движок сверяет с настоящей мышью, так что
    // iGetAsyncKeyState о зажатой пальцем кнопке не знает.
    [[nodiscard]] bool TouchKeyHeld(int dik) const { return touchHeldKeys.count(dik) != 0; }
    // Клавиша зажата экранным управлением (автобег), а открыто меню игры: меню её
    // «удержание» слать не должно -- оно щёлкало звуком каждый кадр.
    [[nodiscard]] bool TouchSuppressHold(int dik) const;
    void TouchSetHintShown(bool shown);
    // Взялись за клавиатуру или мышь: всё, что было нажато и зафиксировано
    // экранным управлением (наклон, приседание, автобег), отменяется
    // (решение пользователя 3.10) -- иначе с клавиатуры его не выключить.
    void TouchNotePhysicalInput();
    // Опыт: включить/выключить автобег консолью (touch_autorun 1/0).
    void TouchDebugAutoRun(bool on);
    // Загрузка уровня: отпустить всё экранное управление, включая фиксации (IGame_Persistent::LoadBegin).
    void TouchResetForLoad() { TouchReleaseAll(false, false); }

    // Колесо выбора оружия: восемь секторов вокруг центра экрана.
    // Что лежит в секторе колеса: кусок общего атласа значков инвентаря.
    // Игра знает и слот, и клетку в атласе; движку остаётся нарисовать.
    struct TouchWheelIcon
    {
        bool present;
        Frect px;    // в пикселях атласа ui_icon_equipment
    };
    void TouchSetWheelIcon(int sector, bool present, const Frect& px)
    {
        if (sector >= 0 && sector < 8)
            touchWheelIcons[sector] = { present, px };
    }

    [[nodiscard]] const TouchWheelIcon& TouchWheelIconAt(int sector) const
    {
        return touchWheelIcons[sector & 7];
    }
    [[nodiscard]] bool TouchWheelOpen() const { return touchWheelOpen; }
    // Колесо с геймпада: открыто, пока зажата кнопка (kWHEEL_MENU); сектор -- правым стиком, выбор -- при
    // отпускании. Рисуется то же кольцо, что у пальца.
    void PadWheelOpen();
    void PadPretendCurrent() { SetCurrentInputType(Controller); TouchNotePhysicalInput(); }
    // Курсор интерфейса сдвинут стиком: положение мыши подгоняем под него без SDL_WarpMouseInWindow (каждая
    // перестановка порождала событие движения мыши, а три подряд переключали игру на «клавиатуру и мышь»).
    void PadSyncMouse(const Ivector2& p)
    {
        mouseAxisState[0] = p.x;
        mouseAxisState[1] = p.y;
        touchCursor = p;
    }
    // Отладка без геймпада: кнопка/ось геймпада событием SDL (консоль pad_ev).
    void PadInject(bool axis, int index, int value);
    void PadWheelAim(float x, float y);
    void PadWheelClose();
    // Кольцо могли закрыть и без геймпада (КПК, разговор) -- тогда и стик снова крутит камеру.
    [[nodiscard]] bool PadWheelIsOpen() const { return padWheelOpen && touchWheelOpen; }
    [[nodiscard]] bool TouchTakeHolsterRequest()
    {
        const bool r = touchHolsterRequest;
        touchHolsterRequest = false;
        return r;
    }
    [[nodiscard]] int TouchWheelSector() const { return touchWheelSector; }
    // Какой сектор занят тем, что сейчас в руках. Ставит игра.
    // Занятых секторов может быть больше одного: детектор держат вместе с
    // оружием, и гореть должны оба.
    void TouchSetWheelEquipped(u32 mask) { touchWheelEquipped = mask; }
    [[nodiscard]] u32 TouchWheelEquipped() const { return touchWheelEquipped; }
    [[nodiscard]] bool TouchButtonVisible(const TouchButton& b) const;
    // Кнопка верхнего ряда «Снаряжения», которая сейчас на экране: по ней и
    // раскладывается ряд, и рисуется (машинные -- только за рулём).
    [[nodiscard]] bool TouchWheelRowVisible(const TouchButton& b) const;
    // Присед, прыжок и наклоны остаются на экране при открытом «Снаряжении»
    // (решение пользователя 13.10), если не накрывают кольцо, быстрые слоты
    // или ряд колеса -- касание там принадлежит колесу.
    [[nodiscard]] bool TouchStaysWithWheel(const TouchButton& b) const;
    void TouchLayoutWheelRow();
    // Панель редактора (ползунки, кнопки меню) -- касание по ней не снимает выделение.
    [[nodiscard]] bool TouchInEditPanel(const Fvector2& pos) const;
    // Редактор раскладки мышью (решение пользователя 30.09): щелчок выбирает
    // кнопку, зажатие переносит, колесо меняет размер -- как пальцем.
    // Возвращает true, если событие съедено редактором.
    bool TouchMouseEdit(const SDL_Event& event);

    // Быстрые слоты (как в «Зове Припяти») -- вокруг колеса «Снаряжения»:
    // 0 справа сверху, 1 справа снизу, 2 слева сверху, 3 слева снизу. Касание
    // ставит просьбу; игра забирает её TouchTakeQuickUse и тратит предмет.
    static constexpr int TOUCH_QUICK_SLOTS = 4;
    [[nodiscard]] bool TouchQuickSlotsVisible() const
    {
        return touchWheelOpen && !touchInVehicle && !touchSpectator && !TouchScoresHeld();
    }
    void TouchQuickSlot(int index, Fvector2& centre, float& radius) const;
    int TouchTakeQuickUse();
    [[nodiscard]] int TouchWheelSectorAt(const Fvector2& pos) const;
    void TouchWheelChoose(int sector);
    [[nodiscard]] float TouchWheelOuter() const;
    [[nodiscard]] float TouchWheelInner() const;

    // Что из вспомогательного сейчас доступно. Игра пересчитывает это каждый
    // кадр: фонарь есть не у всякого, ночного зрения не бывает без шлема,
    // а тип патрона и режим огня зависят от того, что в руках.
    // Чем можно и чем нельзя воспользоваться тем, что в руках.
    //
    // They do not go together. A bolt is thrown and aimed, binoculars are
    // aimed and never fired, a knife strikes and has nothing to aim with, and
    // a detector does neither. A button with nothing behind it is worse than
    // no button: it invites a press and answers with silence.
    void TouchSetHandsAbilities(bool can_fire, bool can_aim)
    {
        touchCanFire = can_fire;
        touchCanAim = can_aim;
    }

    void TouchSetWheelAbilities(bool torch, bool drop, bool night, bool ammo, bool firemode,
        bool launcher);
    void TouchSetMpAbilities(u32 mask);
    // Подпись экранной кнопки этого действия (идентификатор строки) или nullptr, если кнопки нет.
    [[nodiscard]] pcstr TouchActionCaption(EGameActions action) const;

    // Есть ли отряды, ждущие приказа «Атаковать» (sim_combat.wait_for_combat):
    // кнопка приказа видна только тогда.
    void TouchSetAttackOrderReady(bool ready);
    // Сетевая игра без живого персонажа (наблюдатель, погиб): видны только
    // «Снаряжение» с сетевым рядом, огонь, прыжок и прицел -- ими наблюдатель
    // переключает камеру и возрождается. Ставит игра.
    void TouchSetSpectator(bool spectator) { touchSpectator = spectator; }
    [[nodiscard]] bool TouchSpectator() const { return touchSpectator; }
    // Открыт чат: кнопка чата его закрывает (решение пользователя).
    void TouchSetChatOpen(bool open) { touchChatOpen = open; }
    // В руках оружие без переключения режимов огня (пистолет, дробовик,
    // винтовка): удержание огня -- повторные нажатия, не чаще раза в interval
    // секунд; короткое касание -- один выстрел (решение пользователя 30.09).
    // combo -- нож: повторные удары чередуют левую и правую кнопки мыши
    // (быстрый -- сильный), как комбинация ЛКМ+ПКМ (решение пользователя 2.10).
    void TouchSetFireSingle(bool single) { touchFireSingle = single; }
    // Медленное оружие (гаусс): повторное нажатие только когда оно готово.
    void TouchSetFireReady(bool ready) { touchFireReady = ready; }
    void TouchSetFireRepeat(bool repeat, float interval = 0.f, bool combo = false)
    {
        touchFireRepeat = repeat;
        touchFireInterval = interval;
        touchFireCombo = repeat && combo;
    }
    // Что в руках, для фиксаций и жестов: бросаемое (болт, граната) и бинокль.
    void TouchSetHandsKind(bool throwable, bool binoculars, bool knife = false)
    {
        touchThrowable = throwable;
        touchBinoculars = binoculars;
        touchKnife = knife;
    }
    bool TouchHandsThrowable() const { return touchThrowable; }
    // Нож в руках: кнопка прицела бьёт им сильно (kWPN_ZOOM у ножа -- второй удар), без фиксации.
    bool TouchHandsKnife() const { return touchKnife; }
    // Шаги увеличения бинокля, набранные вторым пальцем: плюс -- ближе.
    // Забирает игра и отдаёт биноклю (kWPN_ZOOM_INC/DEC).
    [[nodiscard]] int TouchTakeZoomSteps()
    {
        const int steps = touchZoomSteps;
        touchZoomSteps = 0;
        return steps;
    }
    // Зажат «Список игроков»: прочие кнопки скрыты, чтобы видеть таблицу.
    [[nodiscard]] bool TouchScoresHeld() const;

    [[nodiscard]] bool TouchControlsVisible() const;
    [[nodiscard]] const xr_vector<TouchButton>& TouchButtons() const { return touchButtons; }

    // Редактор раскладки (Опции > Управление > Сенсорное управление): кнопки
    // видны поверх меню, касание выбирает кнопку, перетаскивание двигает.
    [[nodiscard]] bool TouchEditMode() const { return touchEditMode; }
    // Кнопка/зона зажата пальцем в редакторе: тогда рисуется серая сетка (HUDManager.cpp, TouchDrawGrid).
    [[nodiscard]] bool TouchEditGrabbed() const { return touchEditMode && touchEditHeld; }
    [[nodiscard]] int TouchEditSelected() const { return touchEditSel; }
    // Непрозрачность кнопки на экране: своя, умноженная на общую.
    [[nodiscard]] float TouchButtonAlpha(const TouchButton& b) const;
    // Centre and current position of the movement stick, in pixels.
    // Returns false while no finger is holding it.
    [[nodiscard]] bool TouchStick(Fvector2& centre, Fvector2& position, float& radius) const;
    // Куда встанет площадка спринта при текущем положении стика.
    [[nodiscard]] Fvector2 TouchSprintPad() const;
    // Бежим ли сами, без пальца на стике, и стоит ли стик в зоне спринта --
    // рисующему нужно и то, и другое, чтобы понять, что показывать.
    [[nodiscard]] bool TouchAutoRun() const { return touchAutoRun; }
    [[nodiscard]] bool TouchInventoryOpen() const { return touchInventoryOpen; }
    // Кнопка «Тачпад» в меню игры, в КПК и в окнах инвентаря: переключает режим курсора (touch_cursor_mode).
    [[nodiscard]] bool TouchPadButtonVisible() const;
    [[nodiscard]] bool TouchPadButtonInMenu() const { return touchMenuActive; }
    [[nodiscard]] Fvector2 TouchPadButtonPos(float& radius) const;
    [[nodiscard]] bool TouchPadButtonPressed() const;
    [[nodiscard]] bool TouchSprintReached() const { return touchSprintReached; }
    // Где стоял стик в последний раз: во время автобега там кнопка бега.
    [[nodiscard]] Fvector2 TouchStickLastCentre() const { return touchStickCentre; }
    // Где палец стика был в последний раз -- там его и отпустили.
    [[nodiscard]] Fvector2 TouchStickLastPos() const { return touchStickPos; }
    // Фонарь и ночное зрение включает игра, кнопка только горит по факту.
    void TouchSetDeviceStates(bool torch_on, bool night_on);
    // Сменилось то, что в руках: зафиксированный прицел отпускается.
    void TouchSetActiveItem(u16 id);
    // Глубина приседания: 0 стоя, 1 вполовину, 2 полностью. Разным глубинам
    // отвечают разные значки.
    [[nodiscard]] int TouchCrouchDepth() const { return touchCrouch; }

    // Что сейчас лежит на кнопке огня вместо одной картинки на все случаи --
    // патрон в стволе, нож, бинокль, граната в руке или в подствольнике.
    // Движок только хранит то, что сказала игра: разбор того, что в руках,
    // и какой у этого патрон -- дело xrGame.
    enum class TouchFireIcon : u8
    {
        None,
        C545, C556, C762x54, C9x18, C9x19, C9x39, C1270,
        Knife, Binoculars, Bolt,
        GrenadeF1, GrenadeRGD5, GrenadeOG7V,
        GrenadeVOG25, GrenadeVOG25R, GrenadeM203,
    };
    void TouchSetFireIcon(TouchFireIcon k) { touchFireIcon = k; }
    [[nodiscard]] TouchFireIcon TouchGetFireIcon() const { return touchFireIcon; }

    // Кнопка «использовать» (F): что на ней нарисовать и видна ли она вообще.
    // Облачко -- поговорить, рука -- всё прочее (поднять, обыскать, открыть,
    // выйти из машины). None -- делать нечего, кнопки нет.
    enum class TouchUseIcon : u8 { None, Talk, Hand, Sleep };
    void TouchSetUseIcon(TouchUseIcon k) { touchUseIcon = k; }
    [[nodiscard]] TouchUseIcon TouchGetUseIcon() const { return touchUseIcon; }

    // Игрок за рулём машины. Ставит игра каждый кадр.
    void TouchSetVehicle(bool in_vehicle);
    [[nodiscard]] bool TouchInVehicle() const { return touchInVehicle; }
    // Команды кнопок с command: игра забирает их по одной.
    [[nodiscard]] bool TouchTakeCommand(EGameActions& action)
    {
        if (touchCommands.empty())
            return false;
        action = touchCommands.front();
        touchCommands.erase(touchCommands.begin());
        return true;
    }

    // Вызывается из последовательности отрисовки движка, см. xr_input_touch.cpp.
    void TouchDraw();

private:
    void TouchUpdate();
    void TouchInit();
    void TouchFingerDown(SDL_FingerID finger, const Fvector2& pos, bool gameplay);
    void TouchFingerMove(SDL_FingerID finger, const Fvector2& pos, bool gameplay);
    void TouchFingerUp(SDL_FingerID finger, const Fvector2& pos, bool gameplay);
    void TouchApplyStick();
    // Приседание, скорость шага и спринт -- то, что держится кадрами, а не
    // приходит нажатием.
    void TouchApplyModes();
    // Нажать и отпустить клавишу так, как это делает настоящая клавиатура.
    void TouchKeyPress(int dik);
    void TouchKeyRelease(int dik);
    void TouchAdvanceClick();
    // Раскладка кнопок: файл touch_layout.ltx рядом с сохранениями.
    void TouchLayoutLoad(pcstr from = nullptr);
    void TouchLayoutSave(pcstr to = nullptr, bool remember = true);
    // Файл раскладки (Android): переносимый между частями формат, выбор места -- системой.
    void TouchLayoutExport();
    void TouchLayoutImportPoll();
    bool TouchLayoutImportFile(pcstr portable, bool removeMissing);
    bool TouchLayoutLoadDefault();
    void TouchLayoutReset();
    void TouchLayoutResetButtons();
    void TouchFitButtons(int pinned);
    void TouchEditUpdate();
    void TouchEditSelect(int index);
    // keepToggles: приседание и кнопки с фиксацией (наклоны и т.п.) остаются
    // включёнными -- для смены «игра / интерфейс»: открыть инвентарь не значит
    // встать и выпрямиться.
    void TouchReleaseAll(bool keepToggles = false, bool keepStick = false);
    // Держать/отпустить левую кнопку так, как её видит остальной движок.
    void TouchHoldMouse(bool down);
    void TouchLookBegin(SDL_FingerID finger, const Fvector2& pos);
    [[nodiscard]] int TouchButtonAt(const Fvector2& pos) const;

    xr_vector<TouchButton> touchButtons;

    Ivector2 touchCursor{};        // where the UI cursor should sit
    static constexpr int TOUCH_CURSOR_UNSET = -20000; // касаний ещё не было -- курсор в центре
    // Режим тачпада (touch_cursor_mode 1): курсор водят свайпами, тап -- щелчок, долгое удержание на месте --
    // зажатая кнопка (перетаскивание), пока палец не поднят.
    Fvector2 touchPadCursor{ -1.f, -1.f };
    SDL_FingerID touchPadFinger{};
    u32 touchPadTime{};
    bool touchPadDown{};
    bool touchPadMoved{};
    bool touchPadDrag{};
    [[nodiscard]] bool TouchPadMode(bool gameplay) const;
    void TouchPadToggle();
    // Тачпад в редакторе раскладки (22.10): свайп водит курсор, тап -- касание в точке курсора, удержание на
    // месте -- палец «опущен» в точке курсора и тянет то, что под ним, пока не поднят.
    SDL_FingerID touchEdPadFinger{};
    Fvector2 touchEdPadStart{};
    Fvector2 touchEdPadPrev{};
    u32 touchEdPadTime{};
    bool touchEdPadDown{};
    bool touchEdPadMoved{};
    bool touchEdPadDrag{};
    bool touchEdPadGameplay{};
    bool TouchEditPadEvent(u32 type, SDL_FingerID finger, const Fvector2& pos, bool gameplay);
    Fvector2 touchStickCentre{};
    Fvector2 touchStickPos{};
    // Палец без ограничения кольцом: ручка стика в кольце и остаётся, а зона
    // бега лежит выше него, и по обрезанной позиции до неё не дотянуться.
    Fvector2 touchStickRaw{};
    float touchStickRadius{};
    SDL_FingerID touchStickFinger{};
    SDL_FingerID touchLookFinger{};
    Fvector2 touchLookPrev{};
    // Остаток от округления поворота: копится, а не выбрасывается.
    Fvector2 touchLookCarry{};
    Fvector2 touchGyroCarry{};
    // Обзор по времени, а не по событиям: путь пальца с отметками времени
    // (мс SDL), пройдено всего и уже отдано камере (TouchApplyLook).
    xr_vector<std::pair<u32, Fvector2>> touchLookTrail;
    Fvector2 touchLookTotal{};
    Fvector2 touchLookApplied{};
    u32 touchEventTicks{};
    void TouchLookTrailReset();
    void TouchApplyLook(bool flush);
    void TouchApplyGyro(bool gameplay);
    Fvector2 touchLookStart{};
    u32 touchLookTime{};
    bool touchStickHeld{};
    bool touchLookHeld{};
    bool touchLookMoved{};
    // Отпускание не мгновенное: планшет присылает «палец убран» и тут же
    // «палец поставлен» для пальца, который никуда не девался -- по журналу,
    // раз в сто-двести миллисекунд и в тех же самых координатах. Пока идёт
    // отсрочка, вернувшийся палец считается тем же самым.
    bool touchStickReleasePending{};
    bool touchLookReleasePending{};
    u32 touchStickReleaseTime{};
    u32 touchLookReleaseTime{};
    // Приседание: 0 стоя, 1 вполовину, 2 полностью. Второе -- это кнопка
    // приседания вместе с клавишей медленного шага, как на клавиатуре.
    int touchCrouch{};
    // «Присесть» с удержанием: кнопка, чьё удержание ждём (-1 -- никакой), и время нажатия.
    int touchCrouchWatch{ -1 };
    u32 touchCrouchWatchT{};
    TouchFireIcon touchFireIcon{ TouchFireIcon::None };
    TouchUseIcon touchUseIcon{ TouchUseIcon::None };
    bool touchInVehicle{};
    bool touchSpectator{};
    bool touchChatOpen{};
    bool touchMouseEditing{}; // мышь ведёт кнопку в редакторе
    bool touchFireRepeat{};
    bool touchFireSingle{};     // «автоогонь» выключен: удержание -- один выстрел
    bool touchFireCombo{};      // повторы чередуют огонь и прицел (нож)
    bool touchFireComboAlt{};   // следующий повтор -- правая кнопка
    bool touchThrowable{};
    bool touchKnife{};
    bool touchBinoculars{};
    // Второй палец при зажатом огне с биноклем: ведут вверх-вниз -- увеличение.
    bool touchZoomHeld{};
    SDL_FingerID touchZoomFinger{};
    float touchZoomPrevY{};
    float touchZoomAcc{};
    int touchZoomSteps{};
    void TouchSyncLatching();
    u32 touchFireRepeatTime{};
    u32 touchFireRepeatFrame{};
    float touchFireInterval{};
    bool touchFireReady{ true };
    u32 touchFireLastPressMs{};
    // Шаблоны, которые показывает меню «Добавить кнопки» (номера в touchTemplates).
    xr_vector<u8> touchMenuKinds;
    // Прокрутка меню «Добавить кнопки» (пиксели) и палец, который его листает.
    mutable float touchAddScroll{};
    bool touchAddDown{};
    SDL_FingerID touchAddFinger{};
    Fvector2 touchAddStart{};
    float touchAddLastY{};
    bool touchAddMoved{};
    bool touchAddBarDrag{};
    SDL_FingerID touchAddBarFinger{};
    xr_vector<EGameActions> touchCommands;
    u16 touchActiveItem{ u16(-1) };
    bool touchAccelHeld{};   // держим ли сейчас клавишу медленного шага
    bool touchSprintOn{};    // считаем ли, что бег включён
    bool touchSprintManual{}; // бег включён своей клавишей на клавишу бега
    u32 touchSprintManualTime{};
    u32 touchSprintToggleTime{}; // когда последний раз жали переключатель бега
    bool touchAutoRun{};     // палец убрали в зоне спринта -- бежим сами
    bool touchSprintReached{}; // стик сейчас в зоне спринта
    bool touchInGameplay{};
    // Уровень идёт, меню закрыто -- значит поверх игры открыт её собственный
    // диалог: инвентарь, КПК, разговор. См. TouchFingerDown().
    bool touchInGameDialog{};
    // Открыто главное меню (в том числе поверх игры): кнопки «своя клавиша» с флагом show_menu живы.
    bool touchMenuActive{};
    // Открыт ли сейчас сам КПК. Ставится из игры: движок про её диалоги
    // ничего не знает, а знать надо -- см. TouchMouseButtonDown.
    bool touchPdaOpen{};
    // Открыт ли рюкзак: там стик остаётся, чтобы можно было отойти, не
    // закрывая его. Ставится из игры -- движок про диалоги не знает.
    bool touchInventoryOpen{};
    // Открыто любое окно с рюкзаком: инвентарь, обыск, торговля, улучшение.
    bool touchActorMenuOpen{};
    u32 touchPadButtonTime{}; // когда нажали кнопку «Тачпад» -- для подсветки
    // В каком кадре кнопки уже нарисованы: рисовать их просят из двух мест.
    u32 touchDrawnFrame{};
    // Когда по счётчику патронов нажимали в прошлый раз -- для двойного тапа.
    u32 touchAmmoTapTime{};
    u32 touchHintTapTime{};
    // Удержание у трупа: палец на строке/силуэте (взгляд) или на кнопке «Использовать».
    // Отпущен раньше срока -- обыск, дождался -- тащить (Shift + «Использовать»).
    bool touchCorpseUseHeld{}; // кнопка «Использовать» нажата у трупа, клавиша ещё не отправлена
    SDL_FingerID touchCorpseUseFinger{};
    u32 touchCorpseUseTime{};
    bool touchCorpseDragDone{}; // это удержание уже отдано «тащить»
    bool TouchCorpseHint() const;
    void TouchCorpseDrag();
    xr_vector<TouchHint> touchHints;
    TouchWheelIcon touchWheelIcons[8]{};
    bool touchCanFire{ true };
    bool touchCanAim{ true };
    bool touchAttackOrderReady{};
    bool touchWheelOpen{};
    bool padWheelOpen{};
    // Когда началась игра. Первые полсекунды кнопки не слушают: касание,
    // которым закрыли меню загрузки, приходит уже в игру и защёлкивало
    // наклон -- игрок начинал бой, выглядывая из-за угла.
    u32 touchGameplaySince{};
    // Когда игрока убили. Первые секунды касание никуда не ведёт: смерть
    // стоит увидеть, а не обнаружить себя в меню.
    u32 touchDeathTime{};
    bool touchWasAlive{ true };
    // Колесо попросило убрать оружие в руки. Клавиши для этого нет, слот
    // переключает сама игра -- она этот флаг и снимает.
    bool touchHolsterRequest{};
    int touchWheelSector{ -1 };
    u32 touchWheelEquipped{};
    SDL_FingerID touchWheelFinger{};
    bool touchWheelHeld{};
    // На планшете по умолчанию считаем, что играют пальцем: до первого
    // касания подписи клавиш иначе показывались бы там, где клавиш нет.
    bool touchWasLast{ true };

    // Редактор раскладки.
    bool touchEditMode{};
    bool touchLayoutLoaded{};
    int touchEditSel{ -1 };
    // Палец на пустом месте редактора. Отпустили, не сдвинув и без второго
    // пальца, -- выделение снимается; второй палец рядом с ним -- это щипок
    // выбранной кнопки, где бы ни лежали пальцы.
    bool touchEditAnchor{};
    SDL_FingerID touchEditAnchorFinger{};
    Fvector2 touchEditAnchorPos{};
    Fvector2 touchEditAnchorStart{};
    bool touchEditAnchorUsed{};
    xr_vector<int> touchQuickUse; // быстрые слоты, нажатые за кадр
    bool touchEditDrag{};
    SDL_FingerID touchEditFinger{};
    Fvector2 touchEditOffset{};
    // Редактор: что делает палец с зоной стика (TOUCH_ZONE_* в
    // xr_input_touch.cpp), где были зона и стик и где лёг палец.
    u8 touchZoneEdit{};
    Frect touchZoneStart{};
    Fvector2 touchZoneFinger{};
    Fvector2 touchZoneRest{};
    // Щипок двумя пальцами в редакторе меняет размер выбранной кнопки или
    // джойстика: первый палец выбрал её, второй лёг где угодно.
    // Пальцы, чьё нажатие пришло устаревшим (см. TouchUpdate): их ведение и
    // отпускание тоже пропускаются.
    xr_set<SDL_FingerID> touchStaleFingers;
    bool touchEditHeld{};
    Fvector2 touchEditFingerPos{};
    bool touchEditPinch{};
    SDL_FingerID touchEditPinchFinger{};
    Fvector2 touchEditPinchPos{};
    float touchEditPinchDist{};
    float touchEditPinchSize{};
    float touchEditSize{ 1.f };  // то, что сейчас стоит в touch_sel_size
    float touchEditAlpha{ 1.f }; // то, что сейчас стоит в touch_sel_alpha
    struct TouchDefault
    {
        float x, y, radius;
    };
    xr_vector<TouchDefault> touchDefaults; // раскладка по умолчанию -- для сброса
    xr_set<int> touchHeldKeys; // клавиши, зажатые экранными кнопками
    // Раскладка, как она сохранена в файле: с ней сравнивается текущая
    // (есть ли несохранённые изменения) и к ней возвращается «выйти без
    // сохранения».
    struct TouchSaved
    {
        float x, y, radius, alpha;
        bool added;
        u8 kind;
        bool removed;
        int key = -1;
        bool show_menu = false;
        bool show_ui = true;
    };
    xr_vector<TouchSaved> touchSaved;
    float touchSavedAlpha{ 1.f };
    // Размер, прозрачность, «только при нажатии», зона (x, y, ширина,
    // высота), стик в покое (x, y).
    // [9..11] -- фиксация прицела, фиксация замаха, автоогонь: «Сохранить» видит и их
    float touchSavedStick[19]{ 1.f, 1.f, 1.f, 0.20f, 0.72f, 0.40f, 0.56f, 0.20f, 0.72f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f };
    // Размер и прозрачность миникарты и худа, как сохранены (для «Отменить»).
    float touchSavedPanels[11]{ 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, 1.f, -1.f, -1.f, 1.f };
    int touchZonePointDrag{ -1 }; // тянут точку активной зоны: 0/1 -- миникарта, 2/3 -- худ
    // Ручка миникарты или худа в редакторе: палец тянет -- меняется размер.
    bool touchPanelResize{};
    // Палец листает ленту сообщений.
    bool touchMsgHeld{};
    bool touchMsgBar{};      // палец держит полосу прокрутки, а не саму ленту
    SDL_FingerID touchMsgFinger{};
    float touchMsgPrevY{};
    float touchPanelStartK{ 1.f };
    float touchPanelStartDist{ 1.f };
    // Сколько кнопок стандартных: всё, что дальше, добавлено игроком.
    size_t touchBaseCount{};
    // Шаблоны для «Добавить кнопки» -- стандартный набор, как в TouchInit.
    xr_vector<TouchButton> touchTemplates;
    void TouchAddButton(size_t kind, float x, float y);
    void TouchDeleteSelected();
    float TouchStickRadiusPx() const;
    // Зона -- на экране и не меньше стика, стик в покое -- внутри зоны.
    void TouchClampZone();
    void TouchLayoutRemember();
    void TouchLayoutRevert();
    bool TouchLayoutDirty() const;
    // В каком кадре подсказка рисовалась последний раз. Отмечает её сама
    // подсказка; порядок вызовов внутри кадра тут разный, поэтому признак --
    // номер кадра, а не «да/нет», который успел бы сброситься.
    u32 touchHintFrame{};
    int touchPendingAccelRelease{ -1 };
    // Наклон, который включим следующим кадром. Между двумя наклонами нужен
    // кадр, в котором не нажата ни одна из клавиш -- см. TouchAdvanceClick.
    int touchPendingLeanPress{ -1 };
    // Клик в интерфейсе разносится по кадрам: сначала наведение, потом
    // нажатие, потом отпускание. См. TouchAdvanceClick().
    // Pressed -- курсор уже на месте, нажатие придёт в следующем кадре;
    // PressedReleased -- то же, но палец успели убрать: нажать и отпустить.
    enum class TouchClick { None, Pressed, PressedReleased, Held, Release };
    TouchClick touchClick{ TouchClick::None };
    // Второй палец в интерфейсе -- это масштаб, а не второе нажатие. Пока
    // идёт щипок, ведение курсора приостановлено: иначе карта одновременно
    // тянулась бы за пальцем и меняла масштаб.
    bool touchPinch{};
    SDL_FingerID touchPinchFinger{};
    Fvector2 touchPinchPos{};
    float touchPinchDist{};
    int touchPendingKeyRelease{ -1 };
    u32 touchLogLookEvents{};
    Fvector2 touchLogLookSum{};
    std::bitset<4> touchMoveKeys;  // kFWD, kBACK, kL_STRAFE, kR_STRAFE
#endif

    void OpenController(int idx);

    MessageRegistry<pureKeyMapChanged> seqKeyMapChanged;

    int textInputCounter{};

    InputType currentInputType{ KeyboardMouse };

    bool exclusiveInput;
    bool inputGrabbed;

    SDL_Cursor* mouseCursors[SDL_NUM_SYSTEM_CURSORS]{};
    SDL_Cursor* lastCursor{};

public:
    const InputStatistics& GetStats() const { return stats; }
    void DumpStatistics(class IGameFont& font, class IPerformanceAlert* alert);

    void iCapture(IInputReceiver* pc);
    void iRelease(IInputReceiver* pc);

    bool iGetAsyncKeyState(const int key);
    const auto& iGetAsyncControllerState() const { return controllerState; }
    bool iAnyMouseButtonDown() const { return mouseState.any(); }
    bool iAnyKeyButtonDown() const { return keyboardState.any(); }
    bool iAnyControllerButtonDown() const { return controllerState.buttons.any(); }

    void iGetAsyncScrollPos(Ivector2& p) const;
    bool iGetAsyncMousePos(Ivector2& p, bool global = false) const;
    bool iSetMousePos(const Ivector2& p, bool global = false) const;

    void GrabInput(const bool grab);
    bool InputIsGrabbed() const;

    void ShowCursor(const bool show);
    void SetCursor(const SDL_SystemCursor cursor);

    void EnableTextInput();
    void DisableTextInput();
    void ShowScreenKeyboard(); // Android: снова показать клавиатуру у поля в фокусе
    bool IsTextInputEnabled() const;

    void RegisterKeyMapChangeWatcher(pureKeyMapChanged* watcher, int priority = REG_PRIORITY_NORMAL);
    void RemoveKeyMapChangeWatcher(pureKeyMapChanged* watcher);

    CInput(const bool exclusive = true);
    ~CInput();

    virtual void OnFrame();
    virtual void OnAppActivate();
    virtual void OnAppDeactivate();

    IInputReceiver* CurrentIR();

    bool IsControllerAvailable() const { return !controllers.empty() || padInjected; }

    auto GetCurrentInputType() const { return currentInputType; }
    auto IsCurrentInputTypeController() const { return GetCurrentInputType() == InputType::Controller; }
    auto IsCurrentInputTypeKeyboardMouse() const { return GetCurrentInputType() == InputType::KeyboardMouse; }

public:
    void ExclusiveMode(const bool exclusive);
    bool IsExclusiveMode() const;
    bool GetKeyName(const int dik, pstr dest, int dest_sz);

    /**
    *  Start a gamepad vibration effect
    *  Each call to this function cancels any previous vibration effect, and calling it with 0 intensity stops any vibration.
    *
    *  @param type Feedback source
    *  @param s1 The intensity of the low frequency (left) motor or left trigger motor, from 0 to 1
    *  @param s2 The intensity of the high frequency (right) motor or right trigger motor, from 0 to 1
    *  @param duration The duration of the rumble effect, in seconds
    */
    void Feedback(FeedbackType type, float s1, float s2, float duration);
};

extern ENGINE_API CInput* pInput;

// Держит ли интерфейс ввод на себе: открыт КПК, идёт диалог, играет ролик.
// Ставится игровым слоем -- движку неоткуда узнать это самому, а сенсорному
// слою нужно, чтобы не рисовать поверх интерфейса свои кнопки и не слать
// вместо нажатий по нему выстрелы.
extern ENGINE_API bool g_ui_takes_input;
// Интерфейс игрока скрыт сценой (катсцена, заблокированный ввод): экранного
// управления тогда тоже нет. Выставляет игра каждый кадр.
extern ENGINE_API bool g_player_hud_hidden;
// Открыт инвентарь (не торговля, не обыск) и миникарта над ним видна: касание
// её угла открывает КПК. Выставляет игра каждый кадр.
extern ENGINE_API bool g_touch_inventory_minimap;
// Связь редактора раскладки (скрипт меню) с экранным управлением: консольные
// переменные, в user.ltx не пишутся -- раскладка живёт в touch_layout.ltx.
extern ENGINE_API int g_touch_edit;         // редактор открыт
extern ENGINE_API int g_touch_sel_index;    // выбранная кнопка, -1 -- никакая
extern ENGINE_API float g_touch_sel_size;   // её размер относительно исходного
// Пределы размера в редакторе: кнопки и стик -- до 5 (решение пользователя 14.10: было 2, потом 3, 10, затем 5),
// миникарта и худ -- до 3: крупнее они уходят за экран.
constexpr float TOUCH_SIZE_MIN = 0.5f;
constexpr float TOUCH_SIZE_MAX = 5.f;
constexpr float TOUCH_PANEL_SIZE_MAX = 3.f;
extern ENGINE_API float g_touch_sel_alpha;  // её непрозрачность
extern ENGINE_API float g_touch_alpha;      // непрозрачность всех кнопок
extern ENGINE_API int g_touch_aim_latch;    // прицел: 1 -- нажатие фиксирует, 0 -- держать
extern ENGINE_API int g_touch_throw_latch;  // замах броска: так же
extern ENGINE_API int g_touch_gyro;        // «Гироскоп» в мобильном управлении (по умолчанию выключен, 24.10)
extern ENGINE_API int g_touch_gyro_inv_x;  // гироскоп: инвертировать ось X (поворот влево-вправо)
// Сетка редактора сенсорных кнопок: клеток по высоте экрана (клетка квадратная), общая для сетки и привязки.
constexpr int TOUCH_GRID_ROWS = 18;
extern ENGINE_API int g_touch_grid_snap;   // привязка перетаскиваемой кнопки к узлам сетки (по умолчанию выключена)
extern ENGINE_API int g_touch_gyro_inv_y;  // гироскоп: инвертировать ось Y (наклон вверх-вниз)
extern ENGINE_API int g_touch_hide_cutout; // скрыть вырез фронтальной камеры (после перезапуска)
extern ENGINE_API float g_touch_gyro_sens; // множитель поворота телефона: 1 -- камера повторяет поворот
extern ENGINE_API float g_touch_sens;       // чувствительность обзора пальцем, как mouse_sens
extern ENGINE_API int g_touch_msg_at_map;   // всплывающие сообщения -- у миникарты (1) или как на ПК (0)
extern ENGINE_API int g_touch_cursor_mode; // 0 -- курсор под пальцем, 1 -- режим тачпада (свайпы двигают курсор)
// Стиль сенсорных кнопок: имя папки в ui\touch_styles (touch_button_style), по умолчанию standard.
extern ENGINE_API char g_touch_button_style[64];
// Цвет кнопок (touch_button_color_on): оттенок/насыщенность/яркость 0..1; выключен -- родные цвета стиля.
extern ENGINE_API int g_touch_button_color_on;
// Кнопки без фона (touch_button_nobg): вместо подложки рисуется кольцо мёртвой зоны стика.
extern ENGINE_API int g_touch_button_nobg;
extern ENGINE_API float g_touch_button_hue;
extern ENGINE_API float g_touch_button_sat;
extern ENGINE_API float g_touch_button_val;
extern ENGINE_API int g_touch_show_cursor;  // курсор мыши виден и при касании (1) или только с мышью (0)
extern ENGINE_API int g_touch_reset;        // просьба вернуть раскладку по умолчанию
extern ENGINE_API int g_touch_save;         // просьба сохранить раскладку
extern ENGINE_API int g_touch_revert;       // просьба вернуть сохранённую раскладку
extern ENGINE_API int g_touch_dirty;        // есть несохранённые изменения (читает скрипт)
extern ENGINE_API float g_touch_stick_size;  // размер стика относительно исходного
extern ENGINE_API float g_touch_stick_alpha; // непрозрачность стика
extern ENGINE_API int g_touch_stick_on_touch; // 1 -- стик виден только под пальцем
// Активные зоны: доля ширины и высоты миникарты и худа, которая отвечает на касание (0.25..1).
extern ENGINE_API float g_touch_map_zone_w, g_touch_map_zone_h, g_touch_hud_zone_w, g_touch_hud_zone_h;
extern ENGINE_API float g_touch_map_size;    // размер миникарты относительно исходного
extern ENGINE_API float g_touch_map_alpha;   // её непрозрачность
extern ENGINE_API float g_touch_hud_size;    // размер худа справа внизу
extern ENGINE_API float g_touch_hud_alpha;   // его непрозрачность
// Лента сообщений (xrGame, CUIMessagesWindow): попадает ли в неё точка
// (пиксели) и есть ли что листать; прокрутка на dy пикселей. Ставит игра.
extern ENGINE_API bool (*g_touch_msg_hit)(float x, float y);
extern ENGINE_API void (*g_touch_msg_scroll)(float dy);
// Полоса прокрутки ленты: попал ли палец в неё и куда её тянут (по y экрана).
extern ENGINE_API bool (*g_touch_msg_bar_hit)(float x, float y);
extern ENGINE_API void (*g_touch_msg_bar_drag)(float y);
extern ENGINE_API int g_touch_add_menu;      // открыто меню «Добавить кнопки»
extern ENGINE_API int g_touch_delete;        // просьба удалить выбранную добавленную кнопку
extern ENGINE_API int g_touch_sel_kind;      // выбранная кнопка: 1 -- «Прицеливание», 2 -- «Огонь» (читает скрипт)
extern ENGINE_API int g_touch_fire_auto;     // автоогонь у оружия без автоматического режима
extern ENGINE_API int g_touch_stick_autorun; // автобег при отпускании стика на площадке бега
extern ENGINE_API int g_touch_use_always;    // кнопка «Использовать» на экране всегда
extern ENGINE_API int g_touch_aim_nolook;   // «Прицеливание»: палец на кнопке не ведёт камеру (5.11)
extern ENGINE_API int g_touch_fire_nolook;   // «Огонь»: палец на кнопке не ведёт камеру (патч 1)
extern ENGINE_API int g_touch_low_latch;    // «Всегда присев»: нажатие фиксирует (1) или держится пальцем (0)
extern ENGINE_API int g_touch_crouch_hold; // «Присесть»: тап -- вполовину, удержание -- полностью (1) или по кругу (0)
extern ENGINE_API int g_touch_lean_latch;    // наклон фиксируется нажатием (1) или держится пальцем (0)
extern ENGINE_API int g_touch_sel_custom;    // выбранная кнопка -- «своя клавиша» (читает скрипт)
extern ENGINE_API int g_touch_sel_key;       // её клавиша, скан-код, -1 -- нет (скрипт пишет)
extern ENGINE_API int g_touch_sel_added;
extern ENGINE_API int g_touch_sel_ui_btn; // выбранная кнопка -- «Пауза» или «Выход» (читает скрипт)
extern ENGINE_API int g_touch_sel_ui;     // её «Показывать в интерфейсе»
extern ENGINE_API int g_touch_sel_menu;   // «своя клавиша»: «Показывать в главном меню»     // выбранная кнопка добавлена игроком (читает скрипт)
extern ENGINE_API Frect g_touch_edit_panel;  // панель редактора, доли экрана (ставит скрипт)
// Жив ли актёр. Ставится игровым модулем, читается сенсорным слоем.
extern ENGINE_API bool g_actor_alive;
