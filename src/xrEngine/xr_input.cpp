#include "stdafx.h"
#pragma hdrstop

#include "xr_input.h"
#include "xr_pad_binds.h"
#include "IInputReceiver.h"
#include "GameFont.h"
#include "XR_IOConsole.h"
#include "xrCore/Text/StringConversion.hpp"

#include <locale>

CInput* pInput = nullptr;
bool g_ui_takes_input = false;
#if defined(XR_PLATFORM_ANDROID)
extern ENGINE_API int g_touch_log;
#endif
ENGINE_API bool g_player_hud_hidden = false;

// Жив ли тот, кем играют.
//
// The touch layer needs it and the engine layer cannot ask: the actor lives in
// the game module. So the game sets it, here it is only read. A dead actor has
// no use for a movement stick or a fire button, and leaving them on the screen
// invites the player to fight the corpse instead of reading what happened.
ENGINE_API bool g_actor_alive = true;

class DummyReceiver : public IInputReceiver
{
public:
    void IR_OnKeyboardPress(int dik) override
    {
        switch (GetBindedAction(dik))
        {
        case kQUIT:
            if (Console)
                Console->Execute("main_menu");
            return;

        case kCONSOLE:
            if (Console)
                Console->Show();
            return;

        case kEDITOR:
            if (Device.b_is_Ready)
                Device.editor().SwitchToNextState();
            return;
        }
    }
} dummyController;

ENGINE_API float psMouseSens = 1.f;
ENGINE_API float psMouseSensScale = 1.f;
ENGINE_API Flags32 psMouseInvert = {};

ENGINE_API float psControllerStickSensX = 0.12f;
ENGINE_API float psControllerStickSensY = 0.7f;
ENGINE_API float psControllerStickSensScale = 1.f;
ENGINE_API float psControllerStickInnerDeadZone = 0.15f;
ENGINE_API float psControllerStickOuterDeadZone = 0.96f;
ENGINE_API float psControllerStickAngularDeadZone = 0.95f;
ENGINE_API float psControllerSensorSens = 0.5f;
ENGINE_API float psControllerSensorDeadZone = 0.005f;
ENGINE_API Flags32 psControllerFlags = { ControllerEnableSensors };

ENGINE_API float psControllerCursorAutohideTime = 1.5f;

static bool AltF4Pressed = false;

// Max events per frame
constexpr size_t MAX_KEYBOARD_EVENTS = 64;
constexpr size_t MAX_MOUSE_EVENTS = 256;
constexpr size_t MAX_CONTROLLER_EVENTS = 256;

CInput::CInput(const bool exclusive)
{
    ZoneScoped;

#if defined(XR_PLATFORM_ANDROID)
    UNUSED(exclusive);
    exclusiveInput = false;
#else
    exclusiveInput = exclusive;
#endif

    Log("Starting INPUT device...");

    mouseState.reset();
    keyboardState.reset();

    //===================== Dummy pack
    iCapture(&dummyController);

    SDL_SetHint(SDL_HINT_WINDOWS_NO_CLOSE_ON_ALT_F4, "1"); // We need to handle it manually

    Device.seqAppActivate.Add(this);
    Device.seqAppDeactivate.Add(this, REG_PRIORITY_HIGH);
    Device.seqFrame.Add(this, REG_PRIORITY_HIGH);

    mouseCursors[SDL_SYSTEM_CURSOR_ARROW]     = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_ARROW);
    mouseCursors[SDL_SYSTEM_CURSOR_IBEAM]     = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_IBEAM);
    mouseCursors[SDL_SYSTEM_CURSOR_WAIT]      = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAIT);
    mouseCursors[SDL_SYSTEM_CURSOR_CROSSHAIR] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
    mouseCursors[SDL_SYSTEM_CURSOR_WAITARROW] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_WAITARROW);
    mouseCursors[SDL_SYSTEM_CURSOR_SIZENWSE]  = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENWSE);
    mouseCursors[SDL_SYSTEM_CURSOR_SIZENESW]  = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENESW);
    mouseCursors[SDL_SYSTEM_CURSOR_SIZEWE]    = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEWE);
    mouseCursors[SDL_SYSTEM_CURSOR_SIZENS]    = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZENS);
    mouseCursors[SDL_SYSTEM_CURSOR_SIZEALL]   = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
    mouseCursors[SDL_SYSTEM_CURSOR_NO]        = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NO);
    mouseCursors[SDL_SYSTEM_CURSOR_HAND]      = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_HAND);

    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        OpenController(i);

#if defined(XR_PLATFORM_ANDROID)
    TouchInit();
#endif
}

CInput::~CInput()
{
    ZoneScoped;

    GrabInput(false);

    for (auto& controller : controllers)
        SDL_GameControllerClose(controller);

    for (auto& cursor : mouseCursors)
    {
        SDL_FreeCursor(cursor);
        cursor = nullptr;
    }
    lastCursor = nullptr;

    Device.seqFrame.Remove(this);
    Device.seqAppDeactivate.Remove(this);
    Device.seqAppActivate.Remove(this);
}

void CInput::OpenController(int idx)
{
    if (!SDL_IsGameController(idx))
        return;

    const auto controller = SDL_GameControllerOpen(idx);
    if (!controller)
        return;
#if defined(XR_PLATFORM_ANDROID)
    // Android отдаёт клавиатуры, пульты и кнопки корпуса тоже как «геймпады» (у клавиатуры Esc приходил
    // кнопкой B и сажал игрока). Геймпад -- только устройство со стиками.
    {
        SDL_Joystick* joystick = SDL_GameControllerGetJoystick(controller);
        const int axes = joystick ? SDL_JoystickNumAxes(joystick) : 0;
        if (axes < 4)
        {
            Msg("* Геймпад: [%s] -- не геймпад (осей %d), не слушаем", SDL_GameControllerName(controller), axes);
            SDL_GameControllerClose(controller);
            return;
        }
        Msg("* Геймпад: [%s] подключён", SDL_GameControllerName(controller));
    }
#endif

    if (psControllerFlags.test(ControllerEnableSensors))
        SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_GYRO, SDL_TRUE);

    controllers.emplace_back(controller);
}

//-----------------------------------------------------------------------

void CInput::DumpStatistics(IGameFont& font, IPerformanceAlert* alert)
{
    font.OutNext("*** INPUT:    %2.2fms", GetStats().FrameTime.result);
}

void CInput::SetCurrentInputType(InputType type)
{
    currentInputType = type;

    switch (type)
    {
    case KeyboardMouse:
        controllerState.id = -1;
        if (psControllerFlags.test(ControllerEnableSensors))
        {
            for (auto controller : controllers)
                SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_GYRO, SDL_FALSE);
        }
        break;

    case Controller:
        if (psControllerFlags.test(ControllerEnableSensors))
        {
            for (auto controller : controllers)
                SDL_GameControllerSetSensorEnabled(controller, SDL_SENSOR_GYRO, SDL_TRUE);
        }
        break;
    }
    // Always flush it. On the first controller invocation,
    // prefer to receive sensor updates "from scratch",
    // on the next frame.
    SDL_FlushEvent(SDL_CONTROLLERSENSORUPDATE);
}

void CInput::MouseUpdate()
{
    ZoneScoped;

    // Mouse2 is a middle button in SDL,
    // but in X-Ray this is a right button
    constexpr int RemapIdx[] = { 0, 2, 1, 3, 4 };
    constexpr int IdxToKey[] = { MOUSE_1, MOUSE_2, MOUSE_3, MOUSE_4, MOUSE_5 };
    static_assert(std::size(RemapIdx) == COUNT_MOUSE_BUTTONS);
    static_assert(std::size(IdxToKey) == COUNT_MOUSE_BUTTONS);

    bool mouseMoved = false;
    int offs[2]{};
    float scroll[2]{};
    const auto mousePrev = mouseState;
    mouseAxisState[2] = 0;
    mouseAxisState[3] = 0;

    SDL_Event events[MAX_MOUSE_EVENTS];
    SDL_PumpEvents();
    const auto count = SDL_PeepEvents(events, MAX_MOUSE_EVENTS,
        SDL_GETEVENT, SDL_MOUSEMOTION, SDL_MOUSEWHEEL);

    for (int i = 0; i < count; ++i)
    {
        const SDL_Event& event = events[i];

#if defined(XR_PLATFORM_ANDROID)
        // Мыши тут нет: эти события SDL подделывает из касаний.
        //
        // Every finger on the screen also arrives as a mouse, and the engine
        // has no way of telling that it is the same finger twice. The camera
        // was turned once by the touch layer and once more by the mouse it was
        // pretending to be; the interface got a click from each; and a drag,
        // being a long fast movement, was read as a hand on a mouse -- which
        // switched the input away from touch and took the on-screen controls
        // with it in the middle of play. A real mouse still works: its events
        // carry a device of their own.
        {
            const u32 which =
                event.type == SDL_MOUSEMOTION ? event.motion.which :
                event.type == SDL_MOUSEWHEEL  ? event.wheel.which  : event.button.which;
            if (which == SDL_TOUCH_MOUSEID)
            {
                // Один раз сказать в журнал, что подделка вообще приходит.
                static int told = 0;
                if (told < 3)
                {
                    Msg("* Ввод: событие мыши %u подделано из касания -- пропущено", event.type);
                    ++told;
                }
                continue;
            }
        }
#endif

#if defined(XR_PLATFORM_ANDROID)
        // Мышь подключили посреди игры: относительный режим (захват указателя) Android включил ещё без мыши, и он
        // не действует -- указатель упирался в край экрана, а движения шли экранными пикселями, слишком крупно
        // (бетатестер, Huawei, 22.10). На первое событие настоящей мыши захват просим заново.
        {
            static bool real_mouse_seen = false;
            if (!real_mouse_seen)
            {
                real_mouse_seen = true;
                if (inputGrabbed)
                {
                    Msg("* Ввод: появилась мышь -- захват указателя заново");
                    SDL_SetRelativeMouseMode(SDL_FALSE);
                    SDL_SetRelativeMouseMode(SDL_TRUE);
                }
            }
        }
        if (touchEditMode && TouchMouseEdit(event))
            continue;
#endif
        switch (event.type)
        {
        case SDL_MOUSEMOTION:
            // Мышь двигают -- значит играют ею, а не пальцем. Кнопок мыши для
            // этого ждать не стоит: камеру водят движением.
            //
            // Но не от любого шевеления: лежащая мышь и относительный режим
            // дают одиночные отсчёты сами по себе, и от них экранные кнопки
            // пропадали посреди игры пальцем.
            // Мышь должна быть в руке, а не просто стоять на столе.
            //
            // One stray count is not a hand on the mouse, and taking it for
            // one made the screen controls come and go while the game was
            // being played by finger. A hand moves it a long way and keeps
            // moving it, so both are required: a good push, and three of them
            // inside a third of a second.
            if (_abs(event.motion.xrel) + _abs(event.motion.yrel) > 6)
            {
                static u32 lastMove = 0;
                static int moveRun = 0;

                const u32 now = Device.dwTimeContinual;
                moveRun = (now - lastMove < 300) ? moveRun + 1 : 1;
                lastMove = now;
                
#if defined(XR_PLATFORM_ANDROID)

                if (moveRun >= 3)
                {
                    TouchNotePhysicalInput();
                    SetCurrentInputType(KeyboardMouse);
                }
#endif
            }
            mouseMoved = true;
            offs[0] += event.motion.xrel;
            offs[1] += event.motion.yrel;
            mouseAxisState[0] = event.motion.x;
            mouseAxisState[1] = event.motion.y;
#if defined(XR_PLATFORM_ANDROID)
            // Мышь отдаёт точку в пикселях окна, а интерфейс считает в пикселях кадра: при разрешении ниже родного
            // указатель «терялся» справа и снизу, работая так, будто разрешение не менялось (бетатестер, ЗП, 25.10).
            if (Device.m_sdlWnd && Device.dwWidth && Device.dwHeight)
            {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(Device.m_sdlWnd, &ww, &wh);
                if (ww > 0 && wh > 0 && (u32(ww) != Device.dwWidth || u32(wh) != Device.dwHeight))
                {
                    mouseAxisState[0] = int(float(event.motion.x) * float(Device.dwWidth) / float(ww));
                    mouseAxisState[1] = int(float(event.motion.y) * float(Device.dwHeight) / float(wh));
                }
            }
#endif
            break;

        case SDL_MOUSEBUTTONDOWN:
        {
            // Кнопки сверх пяти (боковые у игровых мышей) -- мимо: индекс вышел бы за таблицу, и запись в mouseState
            // портила память -- вылет при подключении мыши (бетатестер, Huawei, 22.10).
            if (event.button.button < 1 || event.button.button > COUNT_MOUSE_BUTTONS)
                break;
            // Взялись за мышь -- значит подписи клавиш снова нужны.
#if defined(XR_PLATFORM_ANDROID)

            TouchNotePhysicalInput();
            
#endif            
            
            SetCurrentInputType(KeyboardMouse);
#if defined(XR_PLATFORM_ANDROID)
            // Нажатие мыши несёт свою точку: без неё клик шёл в место последнего движения, а при разрешении ниже
            // родного (там точка пересчитывается) -- мимо кнопки; «кликает через раз» (бетатестер, ТЧ, 26.10).
            if (Device.m_sdlWnd && Device.dwWidth && Device.dwHeight)
            {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(Device.m_sdlWnd, &ww, &wh);
                if (ww > 0 && wh > 0)
                {
                    mouseAxisState[0] = int(float(event.button.x) * float(Device.dwWidth) / float(ww));
                    mouseAxisState[1] = int(float(event.button.y) * float(Device.dwHeight) / float(wh));
                    mouseMoved = true;
                }
            }
#endif
            const auto idx = RemapIdx[event.button.button - 1];
            mouseState[idx] = true;
            cbStack.back()->IR_OnMousePress(IdxToKey[idx]);
            break;
        }
        case SDL_MOUSEBUTTONUP:
        {
            if (event.button.button < 1 || event.button.button > COUNT_MOUSE_BUTTONS)
                break;
#if defined(XR_PLATFORM_ANDROID)
            // Нажатие мыши несёт свою точку: без неё клик шёл в место последнего движения, а при разрешении ниже
            // родного (там точка пересчитывается) -- мимо кнопки; «кликает через раз» (бетатестер, ТЧ, 26.10).
            if (Device.m_sdlWnd && Device.dwWidth && Device.dwHeight)
            {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(Device.m_sdlWnd, &ww, &wh);
                if (ww > 0 && wh > 0)
                {
                    mouseAxisState[0] = int(float(event.button.x) * float(Device.dwWidth) / float(ww));
                    mouseAxisState[1] = int(float(event.button.y) * float(Device.dwHeight) / float(wh));
                    mouseMoved = true;
                }
            }
#endif
            const auto idx = RemapIdx[event.button.button - 1];
            mouseState[idx] = false;
            cbStack.back()->IR_OnMouseRelease(IdxToKey[idx]);
            break;
        }
        case SDL_MOUSEWHEEL:
            mouseMoved = true;
            scroll[0] += event.wheel.preciseX;
            scroll[1] += event.wheel.preciseY;
            mouseAxisState[2] += event.wheel.x;
            mouseAxisState[3] += event.wheel.y;
            break;
        }
    }

    for (int i = 0; i < MOUSE_COUNT; ++i)
    {
        if (mouseState[i] && mousePrev[i])
            cbStack.back()->IR_OnMouseHold(IdxToKey[i]);
    }

    if (mouseMoved)
    {
        if (offs[0] || offs[1])
            cbStack.back()->IR_OnMouseMove(offs[0], offs[1]);

        if (!fis_zero(scroll[0]) || !fis_zero(scroll[1]))
            cbStack.back()->IR_OnMouseWheel(scroll[0], scroll[1]);
    }
}

void CInput::KeyUpdate()
{
    ZoneScoped;

    SDL_Event events[MAX_KEYBOARD_EVENTS];
    const auto count = SDL_PeepEvents(events, MAX_KEYBOARD_EVENTS,
        SDL_GETEVENT, SDL_KEYDOWN, SDL_KEYMAPCHANGED);

#if defined(XR_PLATFORM_ANDROID)
    // Экранная клавиатура шлёт пробел, Backspace, Shift и Enter клавишами, как
    // настоящая. Пока идёт ввод текста -- и ещё пол секунды после (Enter
    // закрывает поле раньше, чем приходит его отпускание) -- такие нажатия не
    // значат, что игрок взялся за клавиатуру: тип ввода не меняется, курсор
    // мыши не появляется (решение пользователя 30.09).
    static u32 softKeysUntil = 0;
    // Пальцем SDL-ввод выключен (своё поле над клавиатурой, ImeOverlay): тогда признак -- поле ввода
    // движка открыто (счётчик), иначе Enter с экранной клавиатуры показывал курсор мыши.
    if (SDL_IsTextInputActive() || (touchWasLast && textInputCounter > 0))
        softKeysUntil = Device.dwTimeContinual + 500;
    const bool softKeys = Device.dwTimeContinual < softKeysUntil;
#endif

    // Let iGetAsyncKeyState work correctly during this frame immediately
    int keyboardEvents = 0;
    for (int i = 0; i < count; ++i)
    {
        SDL_Event event = events[i];
        bool systemBack = false;

#if defined(XR_PLATFORM_ANDROID)
        // Android's back -- the button or the edge swipe -- arrives as
        // AC_BACK. The engine already has a key that means "close what is
        // open, and if nothing is, bring up the menu": Escape. Handing back
        // over to it gives the behaviour the platform expects, and every
        // dialog in the game gets it without knowing Android exists.
        //
        // Но это жест, а не клавиатура: экранное управление от него не
        // прячется и тип ввода не меняется. Иначе после выхода из меню кнопок
        // на экране не было, будто игрок взялся за клавиатуру.
        if (event.key.keysym.scancode == SDL_SCANCODE_AC_BACK)
        {
            event.key.keysym.scancode = SDL_SCANCODE_ESCAPE;
            event.key.keysym.sym = SDLK_ESCAPE;
            systemBack = true;
        }
#endif
#if defined(XR_PLATFORM_ANDROID)
        if (softKeys)
            systemBack = true;
#endif
        if (!systemBack)
            ++keyboardEvents;

        switch (event.type)
        {
        case SDL_KEYDOWN:
            if (event.key.repeat)
                continue;
#if defined(XR_PLATFORM_ANDROID)
            // То же с клавиатурой: раз по ней стучат, подписи к делу.
            if (!systemBack)
            {
                TouchNotePhysicalInput();
                SetCurrentInputType(KeyboardMouse);
            }

            if (g_touch_log)
                Msg("* Клавиша: код %d (%s), действие %d", int(event.key.keysym.scancode),
                    SDL_GetScancodeName(event.key.keysym.scancode),
                    int(GetBindedAction(event.key.keysym.scancode)));
#endif
            keyboardState[event.key.keysym.scancode] = true;
            break;

        case SDL_KEYUP:
            keyboardState[event.key.keysym.scancode] = false;
            break;
        }
    }

    if (keyboardState[SDL_SCANCODE_F4] && (keyboardState[SDL_SCANCODE_LALT] || keyboardState[SDL_SCANCODE_RALT]))
    {
        AltF4Pressed = true;
        Engine.Event.Defer("KERNEL:disconnect");
        Engine.Event.Defer("KERNEL:quit");
        return;
    }

    if (keyboardEvents)
        SetCurrentInputType(KeyboardMouse);

    // If textInputCounter has changed,
    // we assume that text input target changed.
    // Theoretically, this is not always true, though.
    // But we always can change the solution.
    // If we find out something not work as expected.
    const auto cnt = textInputCounter;

    for (int i = 0; i < count; ++i)
    {
        SDL_Event event = events[i];

#if defined(XR_PLATFORM_ANDROID)
        // Android's back -- the button or the edge swipe -- arrives as
        // AC_BACK. The engine already has a key that means "close what is
        // open, and if nothing is, bring up the menu": Escape. Handing back
        // over to it gives the behaviour the platform expects, and every
        // dialog in the game gets it without knowing Android exists.
        if (event.key.keysym.scancode == SDL_SCANCODE_AC_BACK)
        {
            event.key.keysym.scancode = SDL_SCANCODE_ESCAPE;
            event.key.keysym.sym = SDLK_ESCAPE;
        }
#endif

        switch (event.type)
        {
        case SDL_KEYDOWN:
            if (event.key.repeat)
                continue;
            cbStack.back()->IR_OnKeyboardPress(event.key.keysym.scancode);
            break;

        case SDL_KEYUP:
            cbStack.back()->IR_OnKeyboardRelease(event.key.keysym.scancode);
            break;

        case SDL_TEXTINPUT:
            if (cnt != textInputCounter)
                continue; // if input target changed, skip this frame
            cbStack.back()->IR_OnTextInput(event.text.text);
            break;

        case SDL_KEYMAPCHANGED:
            seqKeyMapChanged.Process();
            break;
        }
    }

    for (u32 i = 0; i < COUNT_KB_BUTTONS; ++i)
        if (keyboardState[i]
#if defined(XR_PLATFORM_ANDROID)
            && !TouchSuppressHold(int(i))
#endif
        )
#if defined(XR_PLATFORM_ANDROID)
            TouchReceiver(int(i))->IR_OnKeyboardHold(i); // движение при открытом рюкзаке -- уровню
#else
            cbStack.back()->IR_OnKeyboardHold(i);
#endif
}

bool ControllerState::attitude_changed() const
{
    // XXX: maybe check if magnitude is 0 instead?
    return gyroscope.similar(Fvector{ 0.f, 0.f, 0.f }, psControllerSensorDeadZone);
}

void CInput::ControllerUpdate()
{
    ZoneScoped;

    constexpr int ControllerButtonToKey[] =
    {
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
        XR_CONTROLLER_BUTTON_MISC1,
        XR_CONTROLLER_BUTTON_PADDLE1,
        XR_CONTROLLER_BUTTON_PADDLE2,
        XR_CONTROLLER_BUTTON_PADDLE3,
        XR_CONTROLLER_BUTTON_PADDLE4,
        XR_CONTROLLER_BUTTON_TOUCHPAD,
    };

    SDL_Event events[MAX_CONTROLLER_EVENTS];
    auto count = SDL_PeepEvents(events, MAX_CONTROLLER_EVENTS,
        SDL_GETEVENT, SDL_CONTROLLERDEVICEADDED, SDL_CONTROLLERDEVICEREMAPPED);

    for (int i = 0; i < count; ++i)
    {
        const SDL_Event& event = events[i];
        switch (event.type)
        {
        case SDL_CONTROLLERDEVICEADDED:
            OpenController(event.cdevice.which);
            break;

        case SDL_CONTROLLERDEVICEREMOVED:
        {
            const auto controller = SDL_GameControllerFromInstanceID(event.cdevice.which);
            const auto it = std::find(controllers.begin(), controllers.end(), controller);
            if (it != controllers.end())
            {
                SDL_GameControllerClose(*it); // иначе дескриптор устройства жил бы до выхода
                controllers.erase(it);
            }
            break;
        }

        case SDL_CONTROLLERDEVICEREMAPPED:
            // We are skipping it,
            // but it's in the SDL_PeepEvents call
            // to make sure it's removed from event queue
            break;
        } // switch (event.type)
    }

    if (!IsControllerAvailable())
        return;

#if defined(XR_PLATFORM_ANDROID)
    // Режим геймпада включает только настоящее действие: кнопка, тачпад или ось дальше мёртвой зоны. Дрожание стиков
    // и курков шлёт события осей непрерывно -- раньше они сразу возвращали режим геймпада после касания экрана, и
    // его подсказки не прятались (24.10).
    {
        SDL_Event peeked[64];
        const int n = SDL_PeepEvents(peeked, 64, SDL_PEEKEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERTOUCHPADUP);
        count = 0;
        for (int i = 0; i < n; ++i)
        {
            if (peeked[i].type != SDL_CONTROLLERAXISMOTION || std::abs(int(peeked[i].caxis.value)) > 12000)
            {
                count = 1;
                break;
            }
        }
        if (!count && n > 0 && currentInputType != Controller)
        {
            // Шум осей вне режима геймпада -- из очереди долой, чтобы не копился.
            SDL_PeepEvents(peeked, 64, SDL_GETEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERAXISMOTION);
        }
    }
#else
    count = SDL_PeepEvents(nullptr, 0,
        SDL_PEEKEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERTOUCHPADUP);
#endif

    if (count)
    {
        SetCurrentInputType(Controller);
#if defined(XR_PLATFORM_ANDROID)
        // Взяли геймпад -- экранные кнопки прячутся, как при игре с клавиатуры.
        TouchNotePhysicalInput();
#endif
    }
    else if (currentInputType != Controller)
        return;

    SDL_PumpEvents();
    count = SDL_PeepEvents(events, MAX_CONTROLLER_EVENTS,
        SDL_GETEVENT, SDL_CONTROLLERAXISMOTION, SDL_CONTROLLERSENSORUPDATE);

    constexpr ControllerAxisState pressedAxis{ 1.0f };
    constexpr ControllerAxisState releasedAxis{};

    static_assert(SDL_CONTROLLER_AXIS_MAX == 6, "Align the depending code with the changes in SDL_GameControllerAxis.");
    static float axes[SDL_CONTROLLER_AXIS_MAX]{};
    bool axisMoved[SDL_CONTROLLER_AXIS_MAX]{};
    const auto controllerPrev = controllerState;

    for (int i = 0; i < count; ++i)
    {
        const SDL_Event& event = events[i];

        switch (event.type)
        {
        case SDL_CONTROLLERAXISMOTION:
        {
            if (controllerState.id != event.caxis.which) // don't write if don't really need to
                controllerState.id = event.caxis.which;

            axisMoved[event.caxis.axis] = true;
            axes[event.caxis.axis] = event.caxis.value;
            break;
        }

        case SDL_CONTROLLERBUTTONDOWN:
            if (controllerState.id != event.cbutton.which) // don't write if don't really need to
                controllerState.id = event.cbutton.which;

            controllerState.buttons[event.cbutton.button] = true;
#if defined(XR_PLATFORM_ANDROID)
            // Назначения EE: модификатор запоминается при нажатии; во время назначения кнопки -- мимо игры.
            if (event.cbutton.button < std::size(ControllerButtonToKey) &&
                pad::OnPress(ControllerButtonToKey[event.cbutton.button]))
                break;
#endif
            cbStack.back()->IR_OnControllerPress(ControllerButtonToKey[event.cbutton.button], pressedAxis);
            break;

        case SDL_CONTROLLERBUTTONUP:
            if (controllerState.id != event.cbutton.which) // don't write if don't really need to
                controllerState.id = event.cbutton.which;

            controllerState.buttons[event.cbutton.button] = false;
#if defined(XR_PLATFORM_ANDROID)
            if (event.cbutton.button < std::size(ControllerButtonToKey))
            {
                const int key = ControllerButtonToKey[event.cbutton.button];
                if (!pad::ReleaseBegin(key))
                    cbStack.back()->IR_OnControllerRelease(key, releasedAxis);
                pad::ReleaseEnd(key);
                break;
            }
#endif
            cbStack.back()->IR_OnControllerRelease(ControllerButtonToKey[event.cbutton.button], releasedAxis);
            break;

        case SDL_CONTROLLERSENSORUPDATE:
        {
            if (controllerState.id != event.csensor.which)
                break; // only use data from the recently used controller
            if (event.csensor.sensor != SDL_SENSOR_GYRO)
                break;

            controllerState.gyroscope = Fvector{ -event.csensor.data[1], -event.csensor.data[0], -event.csensor.data[2] };
            if (controllerState.attitude_changed())
                cbStack.back()->IR_OnControllerAttitudeChange(controllerState.gyroscope);
            break;
        }
        } // switch (event.type)
    }

    for (int i = 0; i < XR_CONTROLLER_BUTTON_COUNT; ++i)
    {
        if (controllerState.buttons[i] && controllerPrev.buttons[i])
        {
#if defined(XR_PLATFORM_ANDROID)
            if (i < int(std::size(ControllerButtonToKey)) && pad::IsSwallowed(ControllerButtonToKey[i]))
                continue;
#endif
            cbStack.back()->IR_OnControllerHold(ControllerButtonToKey[i], pressedAxis);
        }
    }

    const float innerDeadZone = psControllerStickInnerDeadZone * SDL_JOYSTICK_AXIS_MAX;
    const float outerDeadZone = psControllerStickOuterDeadZone * SDL_JOYSTICK_AXIS_MAX;

    const auto applyStickDeadZone = [&](Fvector2 axis) -> ControllerAxisState
    {
        float magnitude = axis.magnitude();

        if (magnitude <= innerDeadZone || psControllerStickInnerDeadZone >= 1.0f)
            return {};

        axis.div(magnitude);

        if (magnitude > outerDeadZone)
            magnitude = outerDeadZone;

        const float normalizedMagnitude = (magnitude - innerDeadZone) / (outerDeadZone - innerDeadZone);
        axis.mul(normalizedMagnitude);
        return { axis, normalizedMagnitude };
    };

    const auto applyTriggerDeadZone = [](float value) -> ControllerAxisState
    {
#if defined(XR_PLATFORM_ANDROID)
        // Курок -- кнопка (огонь, прицеливание): без мёртвой зоны дрожание оси у отпущенного курка давало
        // нажатия. Нажат -- дальше трети хода.
        const float v = value / SDL_JOYSTICK_AXIS_MAX;
        return v > 0.3f ? v : 0.f;
#else
        return value / SDL_JOYSTICK_AXIS_MAX;
#endif
    };

    if (axisMoved[0] || axisMoved[1])
        controllerState.axis.left = applyStickDeadZone({ axes[0], axes[1] });
    if (axisMoved[2] || axisMoved[3])
        controllerState.axis.right = applyStickDeadZone({ axes[2], axes[3] });
    if (axisMoved[4])
        controllerState.axis.trigger_left = applyTriggerDeadZone(axes[4]);
    if (axisMoved[5])
        controllerState.axis.trigger_right = applyTriggerDeadZone(axes[5]);

    const auto checkAxis = [this](int axis, const ControllerAxisState& state, const ControllerAxisState& prevState)
    {
        const bool isActive = !fis_zero(state.magnitude);
        const bool isPrevActive = !fis_zero(prevState.magnitude);

#if defined(XR_PLATFORM_ANDROID)
        // Курки -- кнопки в назначениях EE (модификатор «прицеливание» -- LT).
        if (isActive && isPrevActive)
        {
            if (!pad::IsSwallowed(axis))
                cbStack.back()->IR_OnControllerHold(axis, state);
        }
        else if (isActive)
        {
            if (!pad::OnPress(axis))
                cbStack.back()->IR_OnControllerPress(axis, state);
        }
        else if (isPrevActive)
        {
            if (!pad::ReleaseBegin(axis))
                cbStack.back()->IR_OnControllerRelease(axis, state);
            pad::ReleaseEnd(axis);
        }
        return;
#endif
        if (isActive && isPrevActive)
            cbStack.back()->IR_OnControllerHold(axis, state);
        else if (isActive)
            cbStack.back()->IR_OnControllerPress(axis, state);
        else if (isPrevActive)
            cbStack.back()->IR_OnControllerRelease(axis, state);
    };

    checkAxis(XR_CONTROLLER_AXIS_LEFT,          controllerState.axis.left,          controllerPrev.axis.left);
    checkAxis(XR_CONTROLLER_AXIS_RIGHT,         controllerState.axis.right,         controllerPrev.axis.right);
    checkAxis(XR_CONTROLLER_AXIS_TRIGGER_LEFT,  controllerState.axis.trigger_left,  controllerPrev.axis.trigger_left);
    checkAxis(XR_CONTROLLER_AXIS_TRIGGER_RIGHT, controllerState.axis.trigger_right, controllerPrev.axis.trigger_right);
}

bool KbdKeyToButtonName(const int dik, xr_string& result)
{
    static std::locale locale("");

    if (dik >= 0)
    {
        cpcstr name = SDL_GetKeyName(SDL_GetKeyFromScancode((SDL_Scancode)dik));
        if (name && name[0])
        {
            result = StringFromUTF8(name, locale);
            return true;
        }
    }

    return false;
}

bool OtherDevicesKeyToButtonName(const int btn, xr_string& /*result*/)
{
    if (btn > CInput::COUNT_KB_BUTTONS)
    {
        // XXX: Not implemented
        return false;
    }

    return false;
}

bool CInput::GetKeyName(const int dik, pstr dest_str, int dest_sz)
{
    xr_string keyname;
    bool result;

    if (dik < COUNT_KB_BUTTONS)
        result = KbdKeyToButtonName(dik, keyname);
    else
        result = OtherDevicesKeyToButtonName(dik, keyname);

    if (keyname.empty())
        return false;

    xr_strcpy(dest_str, dest_sz, keyname.c_str());
    return result;
}

bool CInput::iGetAsyncKeyState(const int key)
{
    if (key < COUNT_KB_BUTTONS)
        return keyboardState[key];

    if (key > MOUSE_INVALID && key < MOUSE_MAX)
    {
        const int idx = key - (MOUSE_INVALID + 1);
        return mouseState[idx];
    }

    if (key > XR_CONTROLLER_BUTTON_INVALID && key < XR_CONTROLLER_BUTTON_MAX)
    {
        const int idx = key - (XR_CONTROLLER_BUTTON_INVALID + 1);
        return controllerState.buttons[idx];
    }

    if (key > XR_CONTROLLER_AXIS_INVALID && key < XR_CONTROLLER_AXIS_MAX)
    {
        return !fis_zero(controllerState.get_axis(key).magnitude);
    }

    // unknown key ???
    return false;
}

void CInput::iGetAsyncScrollPos(Ivector2& p) const
{
    p = { mouseAxisState[2], mouseAxisState[3] };
}

bool CInput::iGetAsyncMousePos(Ivector2& p, bool global /*= false*/) const
{
    if (global)
    {
#if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE
        SDL_GetGlobalMouseState(&p.x, &p.y);
        return true;
#endif
        // if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE unavailable
        // fallback to SDL_GetMouseState
        // but report false
    }
#if defined(XR_PLATFORM_ANDROID)
    // SDL has no mouse to report here. The UI cursor asks for an absolute
    // position when it is not in relative mode, and on a touchscreen the only
    // sensible answer is where the finger last was.
    //
    // Взялись за настоящую мышь -- курсор ведёт она (последнее её положение
    // из SDL_MOUSEMOTION; движения, подделанные из касаний, сюда не
    // доходят). Иначе в меню и инвентаре мышью было не сдвинуть курсор.
    if (!touchWasLast)
    {
        p = { mouseAxisState[0], mouseAxisState[1] };
        return !global;
    }
    if (touchCursor.x == TOUCH_CURSOR_UNSET)
        p = { int(Device.dwWidth / 2), int(Device.dwHeight / 2) };
    else
        p = touchCursor;
    return !global;
#else
    SDL_GetMouseState(&p.x, &p.y);
    return !global;
#endif
}

bool CInput::iSetMousePos(const Ivector2& p, bool global /*= false*/) const
{
    if (global)
    {
#if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE
        SDL_WarpMouseGlobal(p.x, p.y);
        return true;
#endif
        // if SDL_HAS_CAPTURE_AND_GLOBAL_MOUSE unavailable
        // fallback to SDL_WarpMouseInWindow
        // but report false
    }

    SDL_WarpMouseInWindow(Device.m_sdlWnd, p.x, p.y);
    return !global;
}

void CInput::GrabInput(const bool grab)
{
    // Self descriptive
    ShowCursor(!grab);

    // Clip cursor to the current window
    // If SDL_HINT_GRAB_KEYBOARD is set then the keyboard will be grabbed too
    SDL_SetWindowGrab(Device.m_sdlWnd, grab ? SDL_TRUE : SDL_FALSE);

    // Grab the mouse
#if defined(XR_PLATFORM_ANDROID)
    // Мышь на планшете держим относительной всегда, когда ввод захвачен.
    //
    // Without it the pointer keeps its place on the screen while the camera
    // turns, walks into the edge and sets off the system's back gesture. In
    // relative mode there is no place for it to walk to.
    SDL_SetRelativeMouseMode(grab ? SDL_TRUE : SDL_FALSE);
#else
    if (exclusiveInput)
        SDL_SetRelativeMouseMode(grab ? SDL_TRUE : SDL_FALSE);
#endif

    // We're done here.
    inputGrabbed = grab;
}

bool CInput::InputIsGrabbed() const
{
    return inputGrabbed;
}

void CInput::ShowCursor(const bool show)
{
    SDL_ShowCursor(show ? SDL_TRUE : SDL_FALSE);
}

void CInput::SetCursor(const SDL_SystemCursor cursor)
{
    SDL_Cursor* expected_cursor = mouseCursors[cursor] ? mouseCursors[cursor] : mouseCursors[ImGuiMouseCursor_Arrow];
    if (lastCursor != expected_cursor) // SDL function doesn't have an early out
    {
        SDL_SetCursor(expected_cursor);
        lastCursor = expected_cursor;
    }
}

void CInput::EnableTextInput()
{
    ++textInputCounter;

#if defined(XR_PLATFORM_ANDROID)
    // Экранная клавиатура: показать при каждом захвате поля -- счётчик мог
    // остаться ненулевым, а клавиатуру игрок уже убрал. Но только пальцем: за
    // мышью и клавиатурой вводят с клавиатуры (решение пользователя 30.09).
    // Пальцем -- своё поле над клавиатурой (line_edit_control.cpp, ImeOverlay.kt), невидимое поле SDL не нужно:
    // оно перехватывало бы клавиатуру. С физической клавиатурой -- обычный ввод SDL без экранной клавиатуры.
    if (TouchIsPrimary())
        SDL_StopTextInput();
    else
    {
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
        SDL_StartTextInput();
    }
#else
    if (textInputCounter == 1)
        SDL_StartTextInput();
#endif

    SDL_PumpEvents();
    SDL_FlushEvents(SDL_TEXTEDITING, SDL_TEXTINPUT);
}

void CInput::DisableTextInput()
{
    --textInputCounter;
    if (textInputCounter < 0)
        textInputCounter = 0;

    if (textInputCounter == 0)
        SDL_StopTextInput();

    SDL_PumpEvents();
    SDL_FlushEvents(SDL_TEXTEDITING, SDL_TEXTINPUT);
}

void CInput::ShowScreenKeyboard()
{
#if defined(XR_PLATFORM_ANDROID)
    // Поле уже в фокусе, а клавиатуру убрали жестом «Назад»: касание поля
    // должно вызвать её снова. SDL на Android показывает её при каждом вызове.
    // Пальцем клавиатуру показывает поле над ней (line_edit_control::show_keyboard).
    if (textInputCounter > 0 && !TouchIsPrimary())
    {
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
        SDL_StartTextInput();
    }
#endif
}

bool CInput::IsTextInputEnabled() const
{
    return textInputCounter > 0;
}

void CInput::RegisterKeyMapChangeWatcher(pureKeyMapChanged* watcher, int priority /*= REG_PRIORITY_NORMAL*/)
{
    seqKeyMapChanged.Add(watcher, priority);
}

void CInput::RemoveKeyMapChangeWatcher(pureKeyMapChanged* watcher)
{
    seqKeyMapChanged.Remove(watcher);
}

void CInput::iCapture(IInputReceiver* p)
{
    VERIFY(p);

    // change focus
    if (!cbStack.empty())
        cbStack.back()->IR_OnDeactivate();
    cbStack.push_back(p);
    cbStack.back()->IR_OnActivate();

    // prepare for _new_ controller
    controllerState = {};
}

void CInput::iRelease(IInputReceiver* p)
{
    if (p == cbStack.back())
    {
        cbStack.back()->IR_OnDeactivate();
        cbStack.pop_back();
        cbStack.back()->IR_OnActivate();
    }
    else
    {
        // we are not topmost receiver, so remove the nearest one
        for (size_t cnt = cbStack.size(); cnt > 0; --cnt)
            if (cbStack[cnt - 1] == p)
            {
                xr_vector<IInputReceiver*>::iterator it = cbStack.begin();
                std::advance(it, cnt - 1);
                cbStack.erase(it);
                break;
            }
    }
}

void CInput::OnAppActivate(void)
{
    if (CurrentIR())
        CurrentIR()->IR_OnActivate();

    mouseState.reset();
    keyboardState.reset();
    controllerState = {};
}

void CInput::OnAppDeactivate(void)
{
    if (CurrentIR())
        CurrentIR()->IR_OnDeactivate();
#if defined(XR_PLATFORM_ANDROID)
    // Пальцы, державшие стик и кнопки, в фоне не отпустятся: отпускание придёт, только если система
    // пришлёт отмену. Отпускаем сами.
    TouchReleaseAll();
#endif

    mouseState.reset();
    keyboardState.reset();
    controllerState = {};
}

#if defined(XR_PLATFORM_ANDROID)
ENGINE_API void line_edit_ime_watchdog();
#endif

void CInput::OnFrame(void)
{
    ZoneScoped;

    if (AltF4Pressed)
        return;

    stats.FrameStart();
    stats.FrameTime.Begin();
#if defined(XR_PLATFORM_ANDROID)
    line_edit_ime_watchdog(); // line_edit_control.cpp: полоса над клавиатурой без живого владельца
#endif

    if (Device.dwPrecacheFrame == 0 && !Device.IsAnselActive)
    {
        ControllerUpdate();
        KeyUpdate();
        MouseUpdate();
#if defined(XR_PLATFORM_ANDROID)
        TouchUpdate();
#endif
    }

#if defined(XR_PLATFORM_ANDROID)
    // События, которые никто не забирает из очереди SDL, копятся в ней до предела (65535), и каждый выбор
    // своих типов (SDL_PeepEvents выше) просматривает всю очередь: ввод дорожал за сессию с 0.7 до 4 мс на кадр,
    // FPS падал со 100 до 30 и возвращался после перезапуска (19.10, журнал бетатестера, Mali-G57). Главный
    // источник -- жесты: SDL шлёт SDL_MULTIGESTURE на каждое движение, пока на экране два пальца (стик и
    // обзор). Жесты выключены, джойстик (акселерометр Android) и датчики -- сбрасываются каждый кадр.
    {
        static bool gestures_off = false;
        if (!gestures_off)
        {
            gestures_off = true;
            SDL_EventState(SDL_DOLLARGESTURE, SDL_IGNORE);
            SDL_EventState(SDL_DOLLARRECORD, SDL_IGNORE);
            SDL_EventState(SDL_MULTIGESTURE, SDL_IGNORE);
        }
        SDL_FlushEvents(SDL_DOLLARGESTURE, SDL_MULTIGESTURE);
        SDL_FlushEvents(SDL_JOYAXISMOTION, SDL_JOYDEVICEREMOVED);
        SDL_FlushEvent(SDL_SENSORUPDATE);
    }
#endif

    stats.FrameTime.End();
    stats.FrameEnd();
}

IInputReceiver* CInput::CurrentIR()
{
    if (cbStack.size())
        return cbStack.back();

    return nullptr;
}

void CInput::ExclusiveMode(const bool exclusive)
{
    GrabInput(false);

    exclusiveInput = exclusive;

    GrabInput(true);
}

bool CInput::IsExclusiveMode() const
{
    return exclusiveInput;
}

#if defined(XR_PLATFORM_ANDROID)

void CInput::PadInject(bool axis, int index, int value)
{
    padInjected = true;
    SDL_Event e{};
    if (axis)
    {
        e.type = SDL_CONTROLLERAXISMOTION;
        e.caxis.which = 9999;
        e.caxis.axis = Uint8(index);
        e.caxis.value = Sint16(value);
    }
    else
    {
        e.type = value ? SDL_CONTROLLERBUTTONDOWN : SDL_CONTROLLERBUTTONUP;
        e.cbutton.which = 9999;
        e.cbutton.button = Uint8(index);
        e.cbutton.state = value ? SDL_PRESSED : SDL_RELEASED;
    }
    SDL_PushEvent(&e);
}

#endif

void CInput::Feedback(FeedbackType type, float s1, float s2, float duration)
{
    const u16 s1_rumble = iFloor(u16(-1) * clampr(s1, 0.0f, 1.0f));
    const u16 s2_rumble = iFloor(u16(-1) * clampr(s2, 0.0f, 1.0f));
    const u32 duration_ms = duration < 0.f ? 0 : iFloor(duration * 1000.f);

    switch (type)
    {
    case FeedbackController:
    {
        if (controllerState.id != -1)
        {
            const auto controller = SDL_GameControllerFromInstanceID(controllerState.id);
            SDL_GameControllerRumble(controller, s1_rumble, s2_rumble, duration_ms);
        }
        break;
    }

    case FeedbackTriggers:
    {
        if (controllerState.id != -1)
        {
            const auto controller = SDL_GameControllerFromInstanceID(controllerState.id);
            SDL_GameControllerRumbleTriggers(controller, s1_rumble, s2_rumble, duration_ms);
        }
        break;
    }

    default: NODEFAULT;
    }
}
