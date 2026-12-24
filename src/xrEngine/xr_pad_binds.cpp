#include "stdafx.h"
#include <thread>
#include <chrono>

#include "xr_pad_binds.h"

#if defined(XR_PLATFORM_ANDROID)
#include "xr_input.h"
#include "xrEngine/XR_IOConsole.h"
#include "xrEngine/xr_ioc_cmd.h"
#include "StringTable/StringTable.h"

#include <bitset>

bool IsGroupMatching(EKeyGroup g1, EKeyGroup g2); // xr_level_controller.cpp
bool IsContextMatching(EKeyContext c1, EKeyContext c2);

namespace pad
{
namespace
{
struct button_desc
{
    pcstr name;
    int key;
};

// Порядок -- как в enum Button. Имена -- как в default_controls_xbox1.ltx у EE.
constexpr button_desc buttons[PB_COUNT] =
{
    { "cA",        XR_CONTROLLER_BUTTON_A },
    { "cB",        XR_CONTROLLER_BUTTON_B },
    { "cX",        XR_CONTROLLER_BUTTON_X },
    { "cY",        XR_CONTROLLER_BUTTON_Y },
    { "cLBUMPER",  XR_CONTROLLER_BUTTON_LEFTSHOULDER },
    { "cRBUMPER",  XR_CONTROLLER_BUTTON_RIGHTSHOULDER },
    { "cLTRIGGER", XR_CONTROLLER_AXIS_TRIGGER_LEFT },
    { "cRTRIGGER", XR_CONTROLLER_AXIS_TRIGGER_RIGHT },
    { "cLSTICK",   XR_CONTROLLER_BUTTON_LEFTSTICK },
    { "cRSTICK",   XR_CONTROLLER_BUTTON_RIGHTSTICK },
    { "cDPADU",    XR_CONTROLLER_BUTTON_DPAD_UP },
    { "cDPADD",    XR_CONTROLLER_BUTTON_DPAD_DOWN },
    { "cDPADL",    XR_CONTROLLER_BUTTON_DPAD_LEFT },
    { "cDPADR",    XR_CONTROLLER_BUTTON_DPAD_RIGHT },
    { "cLMENU",    XR_CONTROLLER_BUTTON_BACK },
    { "cRMENU",    XR_CONTROLLER_BUTTON_START },
    { "cTOUCHPAD", XR_CONTROLLER_BUTTON_TOUCHPAD },
};

// keyname_synonyms.ltx у EE: имена кнопок PlayStation и Switch.
constexpr std::pair<pcstr, pcstr> synonyms[] =
{
    { "cCROSS", "cA" }, { "cCIRCLE", "cB" }, { "cSQUARE", "cX" }, { "cTRIANGLE", "cY" },
    { "cL2", "cLTRIGGER" }, { "cR2", "cRTRIGGER" }, { "cL1", "cLBUMPER" }, { "cR1", "cRBUMPER" },
    { "cZL", "cLTRIGGER" }, { "cZR", "cRTRIGGER" }, { "cL", "cLBUMPER" }, { "cR", "cRBUMPER" },
    { "cMINUS", "cLMENU" }, { "cPLUS", "cRMENU" },
};

struct bind
{
    u8 button{ PB_NONE };
    s8 modifier{ -1 };
};

struct modifier
{
    xr_string name;
    u8 button{ PB_NONE };
    std::bitset<PB_COUNT> passthrough; // при зажатом модификаторе работают как обычно
};

bind binds[kLASTACTION][2];
xr_vector<modifier> modifiers;
// Модификатор, с которым кнопку нажали (-1 -- без него); -2 -- кнопка не нажата.
s8 latched[PB_COUNT];
bool capturing = false;
xr_string captured;
// Кнопки, нажатые во время назначения: ни нажатие, ни отпускание в игру и меню не идут.
std::bitset<PB_COUNT> swallowed;

// Стики не назначаются: оси -- как у OpenXRay.
struct axis_bind
{
    EGameActions action;
    int key;
};
constexpr axis_bind axis_binds[] =
{
    { kLOOK_AROUND,       XR_CONTROLLER_AXIS_RIGHT },
    { kMOVE_AROUND,       XR_CONTROLLER_AXIS_LEFT },
    { kUI_MOVE,           XR_CONTROLLER_AXIS_RIGHT },
    { kUI_MOVE_SECONDARY, XR_CONTROLLER_AXIS_LEFT },
    { kPDA_MAP_MOVE,      XR_CONTROLLER_AXIS_RIGHT },
    { kTALK_LOG_SCROLL,   XR_CONTROLLER_AXIS_LEFT },
};

bool ActionMatches(EGameActions action, EKeyContext context)
{
    const game_action* a = g_key_bindings[action].m_action;
    return a && IsGroupMatching(a->key_group, g_current_keygroup) && IsContextMatching(a->key_context, context);
}

bool IsHeld(u8 b)
{
    if (b >= PB_COUNT || !pInput)
        return false;
    const auto& state = pInput->iGetAsyncControllerState();
    if (b == PB_LTRIGGER)
        return !fis_zero(state.axis.trigger_left.magnitude);
    if (b == PB_RTRIGGER)
        return !fis_zero(state.axis.trigger_right.magnitude);
    const int idx = buttons[b].key - XR_CONTROLLER_BUTTON_A;
    return idx >= 0 && idx < int(state.buttons.size()) && state.buttons[idx];
}

s8 HeldModifier(u8 pressed)
{
    for (size_t i = 0; i < modifiers.size(); ++i)
        if (modifiers[i].button != pressed && IsHeld(modifiers[i].button))
            return s8(i);
    return -1;
}

s8 ModifierByName(pcstr name)
{
    for (size_t i = 0; i < modifiers.size(); ++i)
        if (!xr_stricmp(modifiers[i].name.c_str(), name))
            return s8(i);
    return -1;
}

void SetModifier(pcstr name, Button b, std::bitset<PB_COUNT> passthrough)
{
    s8 idx = ModifierByName(name);
    if (idx < 0)
    {
        modifiers.emplace_back();
        idx = s8(modifiers.size() - 1);
        modifiers[idx].name = name;
    }
    modifiers[idx].button = b;
    modifiers[idx].passthrough = passthrough;
}

std::bitset<PB_COUNT> ParseList(pcstr list)
{
    std::bitset<PB_COUNT> result;
    string256 one;
    const int n = _GetItemCount(list);
    for (int i = 0; i < n; ++i)
    {
        _GetItem(list, i, one);
        const Button b = NameToButton(_Trim(one));
        if (b != PB_NONE)
            result.set(b);
    }
    return result;
}

void DefaultModifiers()
{
    // default_controls_xbox1.ltx у EE: LB -- колесо, LT -- прицеливание.
    SetModifier("wheel_menu", PB_LBUMPER, ParseList("cLMENU,cRMENU,cDPADL,cDPADR,cDPADU,cDPADD,cRTRIGGER,cLSTICK"));
    SetModifier("aiming", PB_LTRIGGER,
        ParseList("cLMENU,cRMENU,cX,cA,cB,cDPADL,cDPADR,cDPADU,cDPADD,cRTRIGGER,cRSTICK,cLSTICK"));
}

struct init_t
{
    init_t()
    {
        for (auto& l : latched)
            l = -2;
    }
} init;
} // namespace

// Значки кнопок: 0 -- по подключённому геймпаду, 1 -- Xbox, 2 -- PS4, 3 -- PS5, 4 -- Switch.
u32 g_pad_icons = 0;
const xr_token pad_icons_token[] =
{
    { "st_pad_icons_auto", 0 },
    { "st_pad_icons_xbox", 1 },
    { "st_pad_icons_ps4", 2 },
    { "st_pad_icons_ps5", 3 },
    { "st_pad_icons_switch", 4 },
    { nullptr, 0 }
};

// Раскладка: 0 -- классическая, 1 -- «как в CoD» (pad_layout_classic.ltx, pad_layout_codlike.ltx).
u32 g_pad_preset = 0;
const xr_token pad_preset_token[] =
{
    { "st_pad_preset_classic", 0 },
    { "st_pad_preset_codlike", 1 },
    { nullptr, 0 }
};
constexpr pcstr preset_files[] = { "classic", "codlike" };

namespace
{
// Окончания идентификаторов текстур EE (ui\textures_descr\*_controller.xml), порядок -- enum Button.
constexpr pcstr texture_suffix[PB_COUNT] = { "a", "b", "x", "y", "lb", "rb", "lt", "rt", "lsclick", "rsclick",
    "dpadu", "dpadd", "dpadl", "dpadr", "lmenu", "rmenu", "tpad" };
constexpr pcstr icon_prefix[] = { "", "xbox1_controller", "ps4_controller", "ps5_controller", "switch_controller" };
} // namespace

int EffectiveIcons()
{
    if (g_pad_icons >= 1 && g_pad_icons <= 4)
        return int(g_pad_icons);
    if (pInput)
    {
        const s32 id = pInput->iGetAsyncControllerState().id;
        SDL_GameController* controller = id >= 0 ? SDL_GameControllerFromInstanceID(id) : nullptr;
        switch (controller ? SDL_GameControllerGetType(controller) : SDL_CONTROLLER_TYPE_UNKNOWN)
        {
        case SDL_CONTROLLER_TYPE_PS3:
        case SDL_CONTROLLER_TYPE_PS4: return 2;
        case SDL_CONTROLLER_TYPE_PS5: return 3;
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_LEFT:
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_RIGHT:
        case SDL_CONTROLLER_TYPE_NINTENDO_SWITCH_JOYCON_PAIR: return 4;
        default: break;
        }
    }
    return 1;
}

void TextureId(Button b, string64& out)
{
    out[0] = 0;
    if (b >= PB_COUNT)
        return;
    const int icons = EffectiveIcons();
    // У Xbox нет сенсорной панели -- её значок как у кнопки «Просмотр».
    const pcstr suffix = icons == 1 && b == PB_TOUCHPAD ? "lmenu" : texture_suffix[b];
    xr_sprintf(out, "%s_%s", icon_prefix[icons], suffix);
}

void DisplayName(Button b, string64& out)
{
    out[0] = 0;
    if (b >= PB_COUNT)
        return;
    string64 id;
    xr_sprintf(id, "st_pad_%s_%s", icon_prefix[EffectiveIcons()], texture_suffix[b]);
    xr_strcpy(out, StringTable().translate(id).c_str());
}

void BindDisplay(EGameActions action, int slot, string128& out)
{
    out[0] = 0;
    if (action >= kLASTACTION || slot < 0 || slot > 1)
        return;
    const bind& bnd = binds[action][slot];
    if (bnd.button == PB_NONE)
        return;
    string64 button;
    DisplayName(Button(bnd.button), button);
    if (bnd.modifier >= 0 && bnd.modifier < s8(modifiers.size()))
    {
        string64 mod;
        DisplayName(Button(modifiers[bnd.modifier].button), mod);
        xr_sprintf(out, "%s + %s", mod, button);
    }
    else
        xr_strcpy(out, button);
}

bool IsPadKey(int key)
{
    return key > XR_CONTROLLER_BUTTON_INVALID && key < XR_CONTROLLER_AXIS_MAX;
}

Button KeyToButton(int key)
{
    for (u8 i = 0; i < PB_COUNT; ++i)
        if (buttons[i].key == key)
            return Button(i);
    return PB_NONE;
}

int ButtonToKey(Button b) { return b < PB_COUNT ? buttons[b].key : 0; }

pcstr ButtonName(Button b) { return b < PB_COUNT ? buttons[b].name : ""; }

Button NameToButton(pcstr name)
{
    if (!name || !*name)
        return PB_NONE;
    for (const auto& [from, to] : synonyms)
        if (!xr_stricmp(name, from))
            name = to;
    for (u8 i = 0; i < PB_COUNT; ++i)
        if (!xr_stricmp(name, buttons[i].name))
            return Button(i);
    return PB_NONE;
}

EGameActions Lookup(int key, EKeyContext context)
{
    const Button b = KeyToButton(key);
    if (b == PB_NONE)
    {
        for (const auto& a : axis_binds)
            if (a.key == key && ActionMatches(a.action, context))
                return a.action;
        return kNOTBINDED;
    }
    s8 mod = latched[b] >= -1 ? latched[b] : HeldModifier(b);
    if (mod >= 0 && modifiers[mod].passthrough.test(b))
        mod = -1;
    for (int action = 0; action < kLASTACTION; ++action)
        for (const auto& bnd : binds[action])
            if (bnd.button == b && bnd.modifier == mod && ActionMatches(EGameActions(action), context))
                return EGameActions(action);
    return kNOTBINDED;
}

int ActionKey(EGameActions action)
{
    if (action >= kLASTACTION)
        return 0;
    for (const auto& a : axis_binds)
        if (a.action == action)
            return a.key;
    for (const auto& bnd : binds[action])
        if (bnd.button != PB_NONE)
            return buttons[bnd.button].key;
    return 0;
}

void BindString(EGameActions action, int slot, string64& out)
{
    out[0] = 0;
    if (action >= kLASTACTION || slot < 0 || slot > 1)
        return;
    const bind& bnd = binds[action][slot];
    if (bnd.button == PB_NONE)
        return;
    if (bnd.modifier >= 0 && bnd.modifier < s8(modifiers.size()))
        xr_sprintf(out, "%s:%s", modifiers[bnd.modifier].name.c_str(), buttons[bnd.button].name);
    else
        xr_strcpy(out, buttons[bnd.button].name);
}

bool SetBind(EGameActions action, int slot, pcstr text)
{
    if (action >= kLASTACTION || slot < 0 || slot > 1)
        return false;
    bind bnd;
    if (text && *text)
    {
        string64 mod_name{};
        pcstr button = text;
        if (pcstr colon = strchr(text, ':'))
        {
            const size_t len = std::min<size_t>(colon - text, sizeof(mod_name) - 1);
            std::memcpy(mod_name, text, len);
            mod_name[len] = 0;
            button = colon + 1;
            bnd.modifier = ModifierByName(mod_name);
            if (bnd.modifier < 0)
            {
                Msg("! геймпад: нет модификатора [%s]", mod_name);
                return false;
            }
        }
        bnd.button = NameToButton(button);
        if (bnd.button == PB_NONE)
        {
            Msg("! геймпад: нет кнопки [%s]", button);
            return false;
        }
        // Та же кнопка (с тем же модификатором) у другого действия того же назначения (игра, меню,
        // КПК) -- снимается: одна кнопка -- одно действие.
        const game_action* mine = g_key_bindings[action].m_action;
        for (int other = 0; other < kLASTACTION; ++other)
        {
            if (other == int(action))
                continue;
            const game_action* a = g_key_bindings[other].m_action;
            if (!a || !mine || IsGroupNotConflicted(a->key_group, mine->key_group) ||
                IsContextNotConflicted(a->key_context, mine->key_context))
                continue;
            for (auto& o : binds[other])
                if (o.button == bnd.button && o.modifier == bnd.modifier)
                    o = {};
        }
    }
    binds[action][slot] = bnd;
    return true;
}

void ClearAll()
{
    for (auto& a : binds)
        for (auto& b : a)
            b = {};
}

bool LoadLayout(pcstr layout)
{
    string_path name, path;
    xr_sprintf(name, "pad_layout_%s.ltx", layout);
    if (!FS.exist(path, "$game_config$", name))
    {
        Msg("! геймпад: нет раскладки %s", name);
        return false;
    }
    ClearAll();
    modifiers.clear();
    DefaultModifiers();
    string_path cmd;
    xr_sprintf(cmd, "cfg_load %s", path);
    Console->Execute(cmd);
    return true;
}

// Назначения, сохранённые в user.ltx до появления колеса снаряжения (LB), его не содержат: кнопка LB молчала, колесо не
// открывалось (ЧН, 14.11). Один раз за запуск, если у «wheel_menu» нет кнопки, берём выбранную раскладку, а назначения
// игрока (что у него было) возвращаем поверх -- недостающее (колесо и его сочетания) подтягивается из раскладки.
void EnsureWheelBinds()
{
    if (binds[kWHEEL_MENU][0].button != PB_NONE || binds[kWHEEL_MENU][1].button != PB_NONE)
        return;
    if (g_pad_preset >= std::size(preset_files))
        return;
    bind saved[kLASTACTION][2];
    for (int a = 0; a < kLASTACTION; ++a)
        for (int s = 0; s < 2; ++s)
            saved[a][s] = binds[a][s];
    if (!LoadLayout(preset_files[g_pad_preset]))
        return;
    for (int a = 0; a < kLASTACTION; ++a)
    {
        if (saved[a][0].button == PB_NONE && saved[a][1].button == PB_NONE)
            continue;
        for (int s = 0; s < 2; ++s)
            binds[a][s] = saved[a][s];
    }
    Msg("* геймпад: в сохранённых назначениях не было колеса снаряжения -- добавлено из раскладки");
}

bool OnPress(int key)
{
    const Button b = KeyToButton(key);
    if (b == PB_NONE)
        return false;
    static bool s_checked = false;
    if (!s_checked)
    {
        s_checked = true;
        EnsureWheelBinds();
    }
    const s8 mod = HeldModifier(b);
    latched[b] = mod;
    if (capturing)
    {
        swallowed.set(b);
        // Кнопка-модификатор сама по себе ждёт: вдруг к ней добавят вторую. Назначится при отпускании.
        bool is_modifier = false;
        for (const auto& m : modifiers)
            is_modifier |= m.button == b;
        if (!is_modifier || mod >= 0)
        {
            captured = mod >= 0 && !modifiers[mod].passthrough.test(b) ?
                modifiers[mod].name + ":" + buttons[b].name : xr_string(buttons[b].name);
            capturing = false;
        }
        return true;
    }
    return false;
}

bool ReleaseBegin(int key)
{
    const Button b = KeyToButton(key);
    if (b == PB_NONE)
        return false;
    if (capturing && swallowed.test(b))
    {
        captured = buttons[b].name; // модификатор отпустили один -- назначается он сам
        capturing = false;
    }
    return swallowed.test(b);
}

void ReleaseEnd(int key)
{
    const Button b = KeyToButton(key);
    if (b == PB_NONE)
        return;
    latched[b] = -2;
    swallowed.reset(b);
}

bool IsSwallowed(int key)
{
    const Button b = KeyToButton(key);
    return b != PB_NONE && swallowed.test(b);
}

void CaptureCancel()
{
    capturing = false;
    captured.clear();
}

bool IsCapturing() { return capturing; }

void CaptureStart()
{
    capturing = true;
    captured.clear();
}

bool CaptureResult(string64& out)
{
    if (capturing || captured.empty())
        return false;
    xr_strcpy(out, captured.c_str());
    captured.clear();
    return true;
}

namespace
{
class CCC_PadBind : public IConsole_Command
{
    int m_slot;

public:
    CCC_PadBind(pcstr name, int slot) : IConsole_Command(name), m_slot(slot) {}

    void Execute(pcstr args) override
    {
        string256 action{}, button{};
        sscanf(args, "%255s %255s", action, button);
        const EGameActions id = ActionNameToId(action, true);
        if (id == kNOTBINDED)
            return;
        SetBind(id, m_slot, button);
    }

    void Save(IWriter* f) override
    {
        // Сохранённые назначения -- целиком вместо раскладки по умолчанию (pad_layout). Выбранная раскладка --
        // без загрузки: назначения игрока могли её изменить.
        if (m_slot == 0)
            f->w_printf("pad_preset_set %u\r\nunbind_all_c\r\n", g_pad_preset);
        for (int action = 0; action < kLASTACTION; ++action)
        {
            string64 text;
            BindString(EGameActions(action), m_slot, text);
            if (text[0] && g_key_bindings[action].m_action)
                f->w_printf("%s %s %s\r\n", cName, g_key_bindings[action].m_action->action_name, text);
        }
    }
};

class CCC_PadUnbind : public IConsole_Command
{
public:
    CCC_PadUnbind(pcstr name) : IConsole_Command(name) {}
    void Execute(pcstr args) override
    {
        const EGameActions id = ActionNameToId(args, true);
        if (id != kNOTBINDED)
        {
            binds[id][0] = {};
            binds[id][1] = {};
        }
    }
};

class CCC_PadUnbindAll : public IConsole_Command
{
public:
    CCC_PadUnbindAll(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override { ClearAll(); }
};

class CCC_PadModifier : public IConsole_Command
{
public:
    CCC_PadModifier(pcstr name) : IConsole_Command(name) {}
    void Execute(pcstr args) override
    {
        string64 name{}, button{};
        string512 list{};
        sscanf(args, "%63s %63s %511s", name, button, list);
        const Button b = NameToButton(button);
        if (!name[0] || b == PB_NONE)
            return;
        SetModifier(name, b, ParseList(list));
    }
};

class CCC_PadLayout : public IConsole_Command
{
public:
    CCC_PadLayout(pcstr name) : IConsole_Command(name) {}
    void Execute(pcstr args) override { LoadLayout(args); }
};

// Выбор раскладки в настройках: другая раскладка загружается сразу. Сохраняется вместе с назначениями
// (bind_c, pad_preset_set), а не сама: иначе при запуске она загружалась бы поверх назначений игрока.
class CCC_PadPreset : public CCC_Token
{
public:
    CCC_PadPreset(pcstr name) : CCC_Token(name, &g_pad_preset, pad_preset_token) {}
    void Execute(pcstr args) override
    {
        const u32 was = g_pad_preset;
        CCC_Token::Execute(args);
        if (g_pad_preset != was && g_pad_preset < std::size(preset_files))
            LoadLayout(preset_files[g_pad_preset]);
    }
    void Save(IWriter*) override {}
};

class CCC_PadPresetSet : public IConsole_Command
{
public:
    CCC_PadPresetSet(pcstr name) : IConsole_Command(name) {}
    void Execute(pcstr args) override
    {
        const u32 v = u32(atoi(args));
        if (v < std::size(preset_files))
            g_pad_preset = v;
    }
};

// «По умолчанию» в назначениях: выбранная раскладка заново.
class CCC_PadLayoutReset : public IConsole_Command
{
public:
    CCC_PadLayoutReset(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override
    {
        if (g_pad_preset < std::size(preset_files))
            LoadLayout(preset_files[g_pad_preset]);
    }
};

// Отладка без геймпада: игра считает, что играют с геймпада, пока не тронут экран или клавиатуру.
class CCC_PadPretend : public IConsole_Command
{
public:
    CCC_PadPretend(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override
    {
        if (pInput)
            pInput->PadPretendCurrent();
    }
    void Save(IWriter*) override {}
};

// Отладка: pad_ev b <кнопка SDL 0..20> <1|0> или pad_ev a <ось 0..5> <значение -32768..32767>.
class CCC_PadEvent : public IConsole_Command
{
public:
    CCC_PadEvent(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = false; }
    void Execute(pcstr args) override
    {
        char kind = 0;
        int a = 0, b = 0, hold_ms = 0;
        const int n = sscanf(args, " %c %d %d %d", &kind, &a, &b, &hold_ms);
        if (pInput && n >= 3)
        {
            pInput->PadInject(kind == 'a', a, b);
            // pad_ev b <кнопка> 1 <мс>: нажатие с отпусканием через заданное время (проверка нажатий без железа)
            if (n == 4 && hold_ms > 0 && b != 0)
            {
                const bool axis = kind == 'a';
                std::thread([axis, a, hold_ms]
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
                    if (pInput)
                        pInput->PadInject(axis, a, 0);
                }).detach();
            }
        }
    }
    void Save(IWriter*) override {}
};

// Назначения геймпада OpenXRay (bind_gpad, unbind_gpad) в старых user.ltx: молча принимаются и не сохраняются --
// их место заняли назначения EE (bind_c).
class CCC_PadLegacyIgnore : public IConsole_Command
{
public:
    CCC_PadLegacyIgnore(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override {}
    void Save(IWriter*) override {}
};

class CCC_PadBindList : public IConsole_Command
{
public:
    CCC_PadBindList(pcstr name) : IConsole_Command(name) { bEmptyArgsHandled = true; }
    void Execute(pcstr) override
    {
        for (int action = 0; action < kLASTACTION; ++action)
        {
            string64 a, b;
            BindString(EGameActions(action), 0, a);
            BindString(EGameActions(action), 1, b);
            if ((a[0] || b[0]) && g_key_bindings[action].m_action)
                Msg("- %s: %s %s", g_key_bindings[action].m_action->action_name, a, b);
        }
    }
};
} // namespace

void RegisterCommands()
{
    DefaultModifiers();
    CMD2(CCC_PadBind, "bind_c", 0);
    CMD2(CCC_PadBind, "bind_sec_c", 1);
    CMD1(CCC_PadUnbind, "unbind_c");
    CMD1(CCC_PadUnbindAll, "unbind_all_c");
    CMD1(CCC_PadModifier, "controller_key_modifier_set");
    CMD1(CCC_PadLayout, "pad_layout");
    CMD1(CCC_PadBindList, "bind_list_c");
    CMD1(CCC_PadPretend, "pad_pretend");
    CMD1(CCC_PadEvent, "pad_ev");
    CMD1(CCC_PadLegacyIgnore, "bind_gpad");
    CMD1(CCC_PadLegacyIgnore, "unbind_gpad");
    CMD3(CCC_Token, "pad_icons", &g_pad_icons, pad_icons_token);
    CMD1(CCC_PadPreset, "pad_preset");
    CMD1(CCC_PadPresetSet, "pad_preset_set");
    CMD1(CCC_PadLayoutReset, "pad_layout_reset");
}
} // namespace pad
#endif
