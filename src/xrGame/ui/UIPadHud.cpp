#include "StdAfx.h"
#include "UIPadHud.h"

#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
#include "xrEngine/xr_pad_binds.h"
#include "xrUICore/Static/UIStatic.h"
#include "ui/UIActorMenu.h"
#include "ui/UIPdaWnd.h"
#include "ui/UITalkWnd.h"
#include "ui/UIMessageBoxEx.h"
#include "ui/UIInventoryUtilities.h"
#include "UIDialogHolder.h"
#include "UIGameCustom.h"
#include "Actor.h"
#include "Inventory.h"
#include "Level.h"
#include "actor_defs.h"

namespace
{
bool pad_active() { return pInput && pInput->IsCurrentInputTypeController(); }

// --------------------------------------------------------------------------------------------------------------
// Строка подсказок
// --------------------------------------------------------------------------------------------------------------
struct legend_item
{
    EGameActions first;
    EGameActions second; // kNOTBINDED -- одна кнопка; иначе две (LB/RB «Вкладки»)
    pcstr fixed_icon;    // значок без действия («ls» -- левый стик), nullptr -- по назначению действия
    pcstr text;
};

constexpr size_t MAX_ITEMS = 6;

struct legend_slot
{
    CUIStatic* icon1 = xr_new<CUIStatic>("pad_legend_icon");
    CUIStatic* icon2 = xr_new<CUIStatic>("pad_legend_icon");
    CUIStatic* text = xr_new<CUIStatic>("pad_legend_text");
};

legend_slot* g_slots = nullptr;

void icon_for(EGameActions action, pcstr fixed, string64& out)
{
    out[0] = 0;
    if (fixed)
    {
        string64 cA;
        pad::TextureId(pad::PB_A, cA); // «<значки>_a» -> «<значки>_<fixed>»
        const size_t len = xr_strlen(cA);
        if (len > 2)
        {
            cA[len - 1] = 0;
            xr_sprintf(out, "%s%s", cA, fixed);
        }
        return;
    }
    const int key = pad::ActionKey(action);
    if (key)
        pad::TextureId(pad::KeyToButton(key), out);
}

size_t legend_for(CUIDialogWnd* top, legend_item* items)
{
    size_t n = 0;
    const auto add = [&](EGameActions a, EGameActions b, pcstr fixed, pcstr text) {
        if (n < MAX_ITEMS)
            items[n++] = { a, b, fixed, text };
    };
    if (auto menu = smart_cast<CUIActorMenu*>(top))
    {
        add(kUI_ACCEPT, kNOTBINDED, nullptr, "st_pad_leg_use");
        add(kUI_ACTION_1, kNOTBINDED, nullptr, "st_pad_leg_actions");
        if (menu->GetMenuMode() == mmDeadBodySearch)
            add(kSPRINT_TOGGLE, kNOTBINDED, nullptr, "st_pad_leg_take_all");
        add(kNOTBINDED, kNOTBINDED, "ls", "st_pad_leg_cursor");
        add(kUI_BACK, kNOTBINDED, nullptr, "st_pad_leg_back");
    }
    else if (smart_cast<CUIPdaWnd*>(top))
    {
        add(kUI_TAB_PREV, kUI_TAB_NEXT, nullptr, "st_pad_leg_tabs");
        add(kUI_ACCEPT, kNOTBINDED, nullptr, "st_pad_leg_select");
        add(kPDA_MAP_ZOOM_OUT, kPDA_MAP_ZOOM_IN, nullptr, "st_pad_leg_zoom");
        add(kUI_BACK, kNOTBINDED, nullptr, "st_pad_leg_back");
    }
    else if (smart_cast<CUITalkWnd*>(top))
    {
        add(kUI_ACCEPT, kNOTBINDED, nullptr, "st_pad_leg_answer");
        add(kTALK_SWITCH_TO_TRADE, kNOTBINDED, nullptr, "st_pad_leg_trade");
        add(kUI_BACK, kNOTBINDED, nullptr, "st_pad_leg_exit");
    }
    else if (smart_cast<CUIMessageBoxEx*>(top))
    {
        add(kUI_ACCEPT, kNOTBINDED, nullptr, "st_pad_leg_ok");
        add(kUI_BACK, kNOTBINDED, nullptr, "st_pad_leg_cancel");
    }
    else
    {
        add(kUI_MOVE_UP, kNOTBINDED, "dpad", "st_pad_leg_move");
        add(kUI_ACCEPT, kNOTBINDED, nullptr, "st_pad_leg_select");
        add(kUI_BACK, kNOTBINDED, nullptr, "st_pad_leg_back");
    }
    return n;
}
} // namespace

void PadLegendDraw(CUIDialogWnd* top)
{
    if (!top || !pad_active() || !GEnv.UIRender)
        return;
    if (!g_slots)
    {
        g_slots = new legend_slot[MAX_ITEMS];
        for (size_t i = 0; i < MAX_ITEMS; ++i)
        {
            for (CUIStatic* s : { g_slots[i].icon1, g_slots[i].icon2 })
                s->SetStretchTexture(true);
            g_slots[i].text->SetFont(UI().Font().pFontGraffiti22Russian);
            g_slots[i].text->SetTextColor(color_rgba(225, 225, 250, 255));
            g_slots[i].text->SetVTextAlignment(valCenter);
        }
    }

    legend_item items[MAX_ITEMS];
    const size_t n = legend_for(top, items);
    if (!n)
        return;

    // Значки квадратные на экране: по высоте 26, по ширине -- с поправкой на растяжение интерфейса.
    constexpr float H = 26.f, Y = 738.f, GAP = 5.f, SPACE = 20.f;
    const float icon_w = H * UI().get_current_kx();
    CGameFont* font = UI().Font().pFontGraffiti22Russian;
    const float text_k = float(UI_BASE_WIDTH) / float(Device.dwWidth);

    float widths[MAX_ITEMS]{};
    float total = 0.f;
    string64 tex1[MAX_ITEMS], tex2[MAX_ITEMS];
    for (size_t i = 0; i < n; ++i)
    {
        icon_for(items[i].first, items[i].fixed_icon, tex1[i]);
        tex2[i][0] = 0;
        if (items[i].second != kNOTBINDED)
            icon_for(items[i].second, nullptr, tex2[i]);
        const pcstr text = StringTable().translate(items[i].text).c_str();
        g_slots[i].text->SetText(text);
        widths[i] = font->SizeOf_(text) * text_k;
        total += (tex1[i][0] ? icon_w + GAP : 0.f) + (tex2[i][0] ? icon_w + GAP : 0.f) + widths[i];
    }
    total += SPACE * float(n - 1);

    float x = (UI_BASE_WIDTH - total) * 0.5f;
    for (size_t i = 0; i < n; ++i)
    {
        legend_slot& s = g_slots[i];
        for (auto [icon, tex] : { std::pair{ s.icon1, tex1[i] }, std::pair{ s.icon2, tex2[i] } })
        {
            if (!tex[0])
                continue;
            icon->InitTexture(tex, false);
            icon->SetWndRect(Frect().set(x, Y, x + icon_w, Y + H));
            icon->Draw();
            x += icon_w + GAP;
        }
        s.text->SetWndRect(Frect().set(x, Y, x + widths[i] + 4.f, Y + H));
        s.text->Draw();
        x += widths[i] + SPACE;
    }
}

// --------------------------------------------------------------------------------------------------------------
// Крестовина быстрого доступа (maingame_c_16.xml у EE: крестовина 33x33, слоты 33x41 сверху, слева, справа,
// снизу на 48 и 40 от неё)
// --------------------------------------------------------------------------------------------------------------
namespace
{
struct hud_t
{
    CUIStatic* dpad = xr_new<CUIStatic>("pad_hud_dpad");
    CUIStatic* items[4]{ xr_new<CUIStatic>("pad_hud_item"), xr_new<CUIStatic>("pad_hud_item"),
        xr_new<CUIStatic>("pad_hud_item"), xr_new<CUIStatic>("pad_hud_item") };
    CUIStatic* counts[4]{ xr_new<CUIStatic>("pad_hud_count"), xr_new<CUIStatic>("pad_hud_count"),
        xr_new<CUIStatic>("pad_hud_count"), xr_new<CUIStatic>("pad_hud_count") };
};
hud_t* g_hud = nullptr;

// Быстрые слоты 1..4 -- на крестовине вверх, влево, вправо, вниз (pad_layout_*.ltx).
// В EE крестовина -- в левом нижнем углу (в разметке у неё x 811 от правого края: здесь -- зеркально, центр 196.5).
constexpr float LIFT = 24.f;
constexpr float CX = 196.5f;
constexpr Fvector2 slot_pos[4] = { { CX - 16.5f, 620.f - LIFT }, { CX - 56.5f, 668.f - LIFT },
    { CX + 23.5f, 668.f - LIFT }, { CX - 16.5f, 716.f - LIFT } };
constexpr pcstr dpad_dir[4] = { "dpadu", "dpadl", "dpadr", "dpadd" };
} // namespace

void PadHudDraw()
{
    if (!pad_active() || !GEnv.UIRender || !g_pGameLevel)
        return;
    CActor* actor = smart_cast<CActor*>(Level().CurrentViewEntity());
    if (!actor || !actor->g_Alive())
        return;
    if (CurrentGameUI() && CurrentGameUI()->TopInputReceiver())
        return; // открыто окно -- там своя строка подсказок
    if (!g_hud)
    {
        g_hud = new hud_t;
        g_hud->dpad->SetStretchTexture(true);
        for (int i = 0; i < 4; ++i)
        {
            g_hud->items[i]->SetStretchTexture(true);
            g_hud->items[i]->SetShader(InventoryUtilities::GetEquipmentIconsShader());
            g_hud->counts[i]->SetFont(UI().Font().pFontLetterica16Russian);
            g_hud->counts[i]->SetTextColor(color_rgba(255, 255, 255, 230));
            g_hud->counts[i]->SetTextAlignment(CGameFont::alCenter);
        }
    }

    // Нажатое направление -- своим значком, как у EE (quick_center_up_xbox и т.д.).
    string64 base;
    pad::TextureId(pad::PB_A, base);
    const size_t len = xr_strlen(base);
    if (len < 2)
        return;
    base[len - 1] = 0; // «xbox1_controller_»
    pcstr dir = "dpad";
    const auto& state = pInput->iGetAsyncControllerState();
    const int dpad_keys[4] = { XR_CONTROLLER_BUTTON_DPAD_UP, XR_CONTROLLER_BUTTON_DPAD_LEFT,
        XR_CONTROLLER_BUTTON_DPAD_RIGHT, XR_CONTROLLER_BUTTON_DPAD_DOWN };
    for (int i = 0; i < 4; ++i)
        if (state.buttons[dpad_keys[i] - XR_CONTROLLER_BUTTON_A])
            dir = dpad_dir[i];
    string64 tex;
    xr_sprintf(tex, "%s%s", base, dir);
    const float kx = UI().get_current_kx();
    g_hud->dpad->InitTexture(tex, false);
    g_hud->dpad->SetTextureColor(color_rgba(255, 255, 255, 200));
    g_hud->dpad->SetWndRect(
        Frect().set(CX - 16.5f * kx, 672.f - LIFT, CX + 16.5f * kx, 705.f - LIFT));
    g_hud->dpad->Draw();

    for (int q = 0; q < 4; ++q)
    {
        pcstr section = ACTOR_DEFS::g_quick_use_slots[q];
        if (!section[0] || !pSettings->section_exist(section) || !pSettings->line_exist(section, "inv_grid_x"))
            continue;
        const u32 count = actor->inventory().dwfGetSameItemCount(section, true);
        Frect rect;
        rect.x1 = pSettings->r_float(section, "inv_grid_x") * INV_GRID_WIDTH;
        rect.y1 = pSettings->r_float(section, "inv_grid_y") * INV_GRID_HEIGHT;
        rect.x2 = rect.x1 + pSettings->r_float(section, "inv_grid_width") * INV_GRID_WIDTH;
        rect.y2 = rect.y1 + pSettings->r_float(section, "inv_grid_height") * INV_GRID_HEIGHT;

        // Иконка вписана в ячейку 33x41 с сохранением пропорций (ширина -- с поправкой на растяжение).
        const Fvector2 c = { slot_pos[q].x + 16.5f, slot_pos[q].y + 20.5f };
        const float k = std::min(33.f / rect.width(), 41.f / rect.height());
        const float w = rect.width() * k * kx, h = rect.height() * k;
        CUIStatic& icon = *g_hud->items[q];
        icon.SetTextureRect(rect);
        icon.SetTextureColor(count ? color_rgba(255, 255, 255, 255) : color_rgba(255, 255, 255, 90));
        icon.SetWndRect(Frect().set(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f));
        icon.Draw();
        if (count)
        {
            string16 buf;
            xr_sprintf(buf, "%u", count);
            CUIStatic& txt = *g_hud->counts[q];
            txt.SetText(buf);
            txt.SetWndRect(Frect().set(c.x + 4.f, c.y + 6.f, c.x + 26.f, c.y + 22.f));
            txt.Draw();
        }
    }
}
#endif
