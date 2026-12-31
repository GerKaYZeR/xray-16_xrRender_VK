#include "StdAfx.h"
#include "UICellItem.h"
#include "xrUICore/Cursor/UICursor.h"
#include "inventory_item.h"
#include "UIDragDropListEx.h"
#include "UIGameCustom.h"
#include "UIActorMenu.h"
#include "eatable_item.h"
#include "xrEngine/xr_level_controller.h"
#include "xrEngine/xr_input.h"
#include "Level.h"
#include "Common/object_broker.h"
#include "UIXmlInit.h"
#include "xrUICore/ProgressBar/UIProgressBar.h"
#include "Weapon.h"
#include "CustomOutfit.h"
#include "ActorHelmet.h"
#include "UIHelper.h"

CUICellItem* CUICellItem::m_mouse_selected_item = NULL;

CUICellItem::CUICellItem()
    : CUIStatic("Cell Item")
{
    m_pParentList = NULL;
    m_pData = NULL;
    m_custom_draw = NULL;
    m_text = NULL;
    //-	m_mark				= NULL;
    m_upgrade = NULL;
    m_pConditionState = NULL;
    m_drawn_frame = 0;
    SetAccelerator(0);
    m_b_destroy_childs = true;
    m_selected = false;
    m_select_armament = false;
    m_cur_mark = false;
    m_has_upgrade = false;

    init();

    UI().Focus().RegisterFocusable(this);
}

#if defined(XR_PLATFORM_ANDROID)
// Сколько палец должен пролежать на предмете, прежде чем тот пойдёт за ним.
//
// Below this a tap is a tap: the finger always shifts a pixel or two on the
// way up, and without the wait every tap tore the item out of its cell. Above
// it the hold stops feeling like a continuation of the press.
constexpr u32 TOUCH_ITEM_HOLD = 350;
// Второе касание того же предмета не позже, чем через столько после первого
// -- двойное: предмет уходит в подходящий слот.
constexpr u32 TOUCH_TAP_PAIR = 400;
// Меню предмета -- через столько после отпускания: за это время можно
// коснуться ещё раз.
constexpr u32 TOUCH_MENU_DELAY = 350;

static CUICellItem* s_touch_menu_item = nullptr; // меню ждёт
static u32 s_touch_menu_time = 0;
static CUICellItem* s_touch_menu_shown = nullptr; // меню открыто у этого предмета
static CUICellItem* s_last_tap_item = nullptr;
static u32 s_last_tap_time = 0;
// Серия переносов: после двойного касания каждое следующее быстрое касание того же места того же списка
// сразу переносит ещё один предмет. Ячейка стопки после переноса создаётся заново, и касание новой ячейки
// считалось первым из новой пары -- гранаты с трупа забирались лишь каждым вторым-третьим касанием (21.10).
static CUIDragDropListEx* s_chain_list = nullptr;
static Fvector2 s_chain_pos{};
static u32 s_chain_time = 0;
static shared_str s_chain_sect; // и того же вида: на место ушедшей стопки мог встать соседний предмет
static shared_str touch_cell_sect(const CUICellItem* cell)
{
    const auto item = static_cast<const CInventoryItem*>(cell->m_pData);
    return item ? item->object().cNameSect() : shared_str();
}
constexpr u32 TOUCH_CHAIN_GAP = 600;
#endif

CUICellItem::~CUICellItem()
{
#if defined(XR_PLATFORM_ANDROID)
    if (s_touch_menu_item == this)
        s_touch_menu_item = nullptr;
    if (s_touch_menu_shown == this)
        s_touch_menu_shown = nullptr;
    if (s_last_tap_item == this)
        s_last_tap_item = nullptr;
#endif
    if (m_mouse_selected_item == this)
    {
        m_mouse_selected_item = NULL;
    }

    if (m_b_destroy_childs)
        delete_data(m_childs);

    delete_data(m_custom_draw);

    UI().Focus().UnregisterFocusable(this);
}

void CUICellItem::init()
{
    CUIXml uiXml;
    if (!uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "actor_menu_item.xml", false))
        return;

    m_text = xr_new<CUIStatic>("Text");
    m_text->SetAutoDelete(true);
    AttachChild(m_text);
    CUIXmlInit::InitStatic(uiXml, "cell_item_text", 0, m_text);
    m_text->Show(false);

    /*	m_mark					= new CUIStatic("Mark");
        m_mark->SetAutoDelete	( true );
        AttachChild				( m_mark );
        CUIXmlInit::InitStatic	( uiXml, "cell_item_mark", 0, m_mark );
        m_mark->Show			( false );*/

    m_upgrade = xr_new<CUIStatic>("Upgrade");
    m_upgrade->SetAutoDelete(true);
    AttachChild(m_upgrade);
    CUIXmlInit::InitStatic(uiXml, "cell_item_upgrade", 0, m_upgrade);
    m_upgrade_pos = m_upgrade->GetWndPos();
    m_upgrade->Show(false);

    // Try progress first and then progess
    m_pConditionState = UIHelper::CreateProgressBar(uiXml, "condition_progress_bar", this, false);

    if (!m_pConditionState)
        m_pConditionState = UIHelper::CreateProgressBar(uiXml, "condition_progess_bar", this, false);

    if (m_pConditionState)
        m_pConditionState->Show(true);
}

void CUICellItem::Draw()
{
    m_drawn_frame = Device.dwFrame;

    inherited::Draw();
    if (m_custom_draw)
        m_custom_draw->OnDraw(this);
};

void CUICellItem::Update()
{
    EnableHeading(m_pParentList->GetVerticalPlacement());
    if (Heading())
    {
        SetHeading(90.0f * (PI / 180.0f));
        SetHeadingPivot(Fvector2().set(0.0f, 0.0f), Fvector2().set(0.0f, GetWndSize().y), true);
    }
    else
        ResetHeadingPivot();

    inherited::Update();

#if defined(XR_PLATFORM_ANDROID)
    if (s_touch_menu_item == this && Device.dwTimeContinual >= s_touch_menu_time)
    {
        s_touch_menu_item = nullptr;
        s_touch_menu_shown = this;
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_RBUTTON_CLICK, NULL);
    }
    if (s_touch_menu_shown == this)
    {
        CUIActorMenu& menu = CurrentGameUI()->GetActorMenu();
        if (!menu.TouchPropertiesShown())
            s_touch_menu_shown = nullptr;
    }
#endif

    if (CursorOverWindow())
    {
        Frect clientArea;
        m_pParentList->GetClientArea(clientArea);
        Fvector2 cp = GetUICursor().GetCursorPosition();
        if (clientArea.in(cp))
            GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_FOCUSED_UPDATE, NULL);
    }

#if defined(XR_PLATFORM_ANDROID)
    // Пальцем предмет выделяется (зелёный фон) по-своему: когда его держат
    // (дальше -- перенос), после нажатия, пока ждёт меню, и пока меню открыто
    // -- чтобы было видно, к какому предмету оно относится. Пока палец
    // листает список, выделения нет (решение пользователя 30.09).
    if (pInput && pInput->TouchIsPrimary())
    {
        const bool held = m_mouse_selected_item == this && !CUIDragDropListEx::TouchSwipeActive() &&
            pInput->iGetAsyncKeyState(MOUSE_1) && Device.dwTimeContinual - m_touch_press_time >= TOUCH_ITEM_HOLD;
        m_selected = held || s_touch_menu_item == this || s_touch_menu_shown == this;
    }
#endif

    PIItem item = (PIItem)m_pData;
    m_has_upgrade = item ? item->has_any_upgrades() : false;
    if (m_upgrade)
    {
        if (item)
        {
            //		Fvector2 size      = GetWndSize();
            //		Fvector2 up_size = m_upgrade->GetWndSize();
            //		pos.x = size.x - up_size.x - 4.0f;
            Fvector2 pos;
            pos.set(m_upgrade_pos);
            if (ChildsCount())
            {
                const float textSize = m_text ? m_text->GetWndSize().x : 0.f;
                pos.x += textSize + 2.0f;
            }
            m_upgrade->SetWndPos(pos);
        }
        m_upgrade->Show(m_has_upgrade);
    }
}

#if defined(XR_PLATFORM_ANDROID)
// Касание пальцем. Мышь и клавиатура работают как в Clear Sky (ниже).
bool CUICellItem::TouchMouseAction(float /*x*/, float /*y*/, EUIMessages mouse_action)
{
    const u32 now = Device.dwTimeContinual;
    switch (mouse_action)
    {
    case WINDOW_LBUTTON_DOWN:
    case WINDOW_LBUTTON_DB_CLICK:
        // Второе касание того же предмета вскоре после первого (первое --
        // настоящее касание, не свайп) -- двойное.
        {
            const Fvector2 cp = GetUICursor().GetCursorPosition();
            const float slack = std::max(GetWndSize().x, GetWndSize().y) * 0.5f;
            if (s_chain_list && s_chain_list == m_pParentList && now - s_chain_time < TOUCH_CHAIN_GAP &&
                touch_cell_sect(this) == s_chain_sect &&
                _abs(cp.x - s_chain_pos.x) < slack && _abs(cp.y - s_chain_pos.y) < slack)
            {
                s_touch_menu_item = nullptr;
                s_last_tap_item = nullptr;
                m_mouse_selected_item = NULL;
                s_chain_time = now;
                GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DB_CLICK, NULL);
                return true;
            }
        }
        if (s_last_tap_item == this && now - s_last_tap_time < TOUCH_TAP_PAIR)
        {
            s_chain_list = m_pParentList;
            s_chain_pos = GetUICursor().GetCursorPosition();
            s_chain_sect = touch_cell_sect(this);
            s_chain_time = now;
            s_touch_menu_item = nullptr;
            s_last_tap_item = nullptr;
            m_mouse_selected_item = NULL;
            GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DB_CLICK, NULL);
            return true;
        }
        s_last_tap_item = nullptr;
        // Касание другого предмета отменяет меню, которое ждало.
        if (s_touch_menu_item != this)
            s_touch_menu_item = nullptr;
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_LBUTTON_CLICK, NULL);
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_SELECTED, NULL);
        m_mouse_selected_item = this;
        m_touch_press_time = now;
        m_touch_dragged = false;
        m_touch_press_pos = GetUICursor().GetCursorPosition();
        return false;

    case WINDOW_MOUSE_MOVE:
        if (pInput->iGetAsyncKeyState(MOUSE_1) && m_mouse_selected_item == this)
        {
            // Листает список, а не тащит предмет (решает список:
            // CUIDragDropListEx::TouchSwipeTrack).
            if (CUIDragDropListEx::TouchSwipeActive())
                return true;
            // Ещё не удержание -- пусть список решит, свайп ли это.
            if (!m_touch_dragged && now - m_touch_press_time < TOUCH_ITEM_HOLD)
                return false;
            m_touch_dragged = true;
            s_last_tap_item = nullptr; // перенос -- не касание
            GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DRAG, NULL);
            return true;
        }
        return false;

    case WINDOW_LBUTTON_UP:
        if (m_mouse_selected_item == this)
        {
            m_mouse_selected_item = NULL;
            if (CUIDragDropListEx::TouchSwipeActive())
                return true; // свайп, не касание
            if (m_touch_dragged)
                return false; // перенос кончает сам переносимый предмет
            // Касание: меню -- не сразу, вдруг это первое касание из двух.
            s_last_tap_item = this;
            s_last_tap_time = now;
            s_touch_menu_item = this;
            s_touch_menu_time = now + TOUCH_MENU_DELAY;
            return true;
        }
        return false;

    case WINDOW_RBUTTON_DOWN:
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_RBUTTON_CLICK, NULL);
        return true;

    default: return false;
    }
}
#endif

bool CUICellItem::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
#if defined(XR_PLATFORM_ANDROID)
    if (pInput && pInput->TouchIsPrimary())
        return TouchMouseAction(x, y, mouse_action);
#endif
    if (mouse_action == WINDOW_LBUTTON_DOWN)
    {
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_LBUTTON_CLICK, NULL);
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_SELECTED, NULL);
        m_mouse_selected_item = this;
        return false;
    }
    else if (mouse_action == WINDOW_MOUSE_MOVE)
    {
        if (pInput->iGetAsyncKeyState(MOUSE_1) && m_mouse_selected_item && m_mouse_selected_item == this)
        {
            GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DRAG, NULL);
            return true;
        }
    }
    else if (mouse_action == WINDOW_LBUTTON_DB_CLICK)
    {
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DB_CLICK, NULL);
        return true;
    }
    else if (mouse_action == WINDOW_RBUTTON_DOWN)
    {
        GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_RBUTTON_CLICK, NULL);
        return true;
    }

    m_mouse_selected_item = NULL;
    return false;
};

bool CUICellItem::OnKeyboardAction(int dik, EUIMessages keyboard_action)
{
    if (WINDOW_KEY_PRESSED == keyboard_action)
    {
        if (GetAccelerator() == dik)
        {
            GetMessageTarget()->SendMessage(this, DRAG_DROP_ITEM_DB_CLICK, NULL);
            return true;
        }
        if (CursorOverWindow())
        {
            const auto [x, y] = UI().GetUICursor().GetCursorPosition();
            switch (GetBindedAction(dik, EKeyContext::UI))
            {
            case kUI_ACCEPT:
                return OnMouseAction(x, y, WINDOW_LBUTTON_DB_CLICK);
            case kUI_ACTION_1:
                return OnMouseAction(x, y, WINDOW_RBUTTON_DOWN);
            } // switch (GetBindedAction(dik, EKeyContext::UI))
        }
    }
    return inherited::OnKeyboardAction(dik, keyboard_action);
}

CUIDragItem* CUICellItem::CreateDragItem()
{
    CUIDragItem* tmp;
    tmp = xr_new<CUIDragItem>(this);
    Frect r;
    GetAbsoluteRect(r);

    if (m_UIStaticItem.GetFixedLTWhileHeading())
    {
        float t1, t2;
        t1 = r.width();
        t2 = r.height() * UI().get_current_kx();

        Fvector2 cp = GetUICursor().GetCursorPosition();

        r.x1 = (cp.x - t2 / 2.0f);
        r.y1 = (cp.y - t1 / 2.0f);
        r.x2 = r.x1 + t2;
        r.y2 = r.y1 + t1;
    }
    tmp->Init(GetShader(), r, GetUIStaticItem().GetTextureRect());
    return tmp;
}

void CUICellItem::SetOwnerList(CUIDragDropListEx* p)
{
    m_pParentList = p;
    //UpdateConditionProgressBar();
}

void CUICellItem::UpdateConditionProgressBar()
{
    if (!m_pConditionState)
        return;

    if (m_pParentList && m_pParentList->GetConditionProgBarVisibility())
    {
        PIItem itm = static_cast<PIItem>(m_pData);

        if (itm && itm->IsUsingCondition())
        {
            float cond = itm->GetCondition();

            CEatableItem* eitm = smart_cast<CEatableItem*>(itm);
            if (eitm)
            {
                const u8 max_uses = eitm->GetMaxUses();
                if (max_uses > 0)
                {
                    const u8 remaining_uses = eitm->GetRemainingUses();

                    if (max_uses < 8)
                        m_pConditionState->ShowBackground(false);

                    if (remaining_uses < 1)
                        cond = 0.f;
                    else if (max_uses > 8)
                        cond = (float)remaining_uses / (float)max_uses;
                    else
                        cond = (float)remaining_uses * 0.125f - 0.0625f;

                    m_pConditionState->UseGradient(false);
                }
            }

            Ivector2 itm_grid_size = GetGridSize();
            if (m_pParentList->GetVerticalPlacement())
                std::swap(itm_grid_size.x, itm_grid_size.y);

            Ivector2 cell_size = m_pParentList->CellSize();
            Ivector2 cell_space = m_pParentList->CellsSpacing();
            float x = 1.f;
            float y = itm_grid_size.y * (cell_size.y + cell_space.y) - m_pConditionState->GetHeight() - 2.f;

            m_pConditionState->SetWndPos(Fvector2().set(x, y));
            m_pConditionState->SetProgressPos(iCeil(cond * 13.0f) / 13.0f);
            m_pConditionState->Show(true);
            return;
        }
    }
    m_pConditionState->Show(false);
}

bool CUICellItem::EqualTo(CUICellItem* itm)
{
    return (m_grid_size.x == itm->GetGridSize().x) && (m_grid_size.y == itm->GetGridSize().y);
}

u32 CUICellItem::ChildsCount() { return m_childs.size(); }
void CUICellItem::PushChild(CUICellItem* c)
{
    R_ASSERT(c->ChildsCount() == 0);
    VERIFY(this != c);
    m_childs.push_back(c);
    UpdateItemText();
}

CUICellItem* CUICellItem::PopChild(CUICellItem* needed)
{
    CUICellItem* itm = m_childs.back();
    m_childs.pop_back();

    if (needed)
    {
        if (itm != needed)
            std::swap(itm->m_pData, needed->m_pData);
    }
    else
    {
        std::swap(itm->m_pData, m_pData);
    }
    UpdateItemText();
    R_ASSERT(itm->ChildsCount() == 0);
    itm->SetOwnerList(NULL);
    return itm;
}

bool CUICellItem::HasChild(CUICellItem* item)
{
    return (m_childs.end() != std::find(m_childs.begin(), m_childs.end(), item));
}

void CUICellItem::UpdateItemText()
{
    string32 tempStr;
    pcstr finalText = nullptr;
    if (ChildsCount())
    {
        xr_sprintf(tempStr, "x%d", ChildsCount() + 1);
        finalText = tempStr;
    }

    if (m_text)
    {
        m_text->Show(nullptr != finalText);
        m_text->SetText(finalText);
    }
    else
    {
        this->SetText(finalText);
    }
}

void CUICellItem::Mark(bool status) { m_cur_mark = status; }
void CUICellItem::SetCustomDraw(ICustomDrawCellItem* c)
{
    if (m_custom_draw)
        xr_delete(m_custom_draw);
    m_custom_draw = c;
}

// -------------------------------------------------------------------------------------------------

CUIDragItem::CUIDragItem(CUICellItem* parent)
    : CUIWindow(CUIDragItem::GetDebugType()), m_static("Static")
{
    m_pParent = parent;
    AttachChild(&m_static);
    Device.seqRender.Add(this, REG_PRIORITY_LOW - 5000);
    Device.seqFrame.Add(this, REG_PRIORITY_LOW - 5000);
    VERIFY(m_pParent->GetMessageTarget());
}

CUIDragItem::~CUIDragItem()
{
    Device.seqRender.Remove(this);
    Device.seqFrame.Remove(this);
    delete_data(m_custom_draw);
}

void CUIDragItem::SetCustomDraw(ICustomDrawDragItem* c)
{
    if (m_custom_draw)
        xr_delete(m_custom_draw);
    m_custom_draw = c;
}

void CUIDragItem::Init(const ui_shader& sh, const Frect& rect, const Frect& text_rect)
{
    SetWndRect(rect);
    m_static.SetShader(sh);
    m_static.SetTextureRect(text_rect);
    m_static.SetWndPos(Fvector2().set(0.0f, 0.0f));
    m_static.SetWndSize(GetWndSize());
    m_static.TextureOn();
    m_static.SetTextureColor(color_rgba(255, 255, 255, 170));
    m_static.SetStretchTexture(true);
    m_pos_offset.sub(rect.lt, GetUICursor().GetCursorPosition());
}

bool CUIDragItem::OnMouseAction(float x, float y, EUIMessages mouse_action)
{
    if (mouse_action == WINDOW_LBUTTON_UP)
    {
        m_pParent->GetMessageTarget()->SendMessage(m_pParent, DRAG_DROP_ITEM_DROP, NULL);
        return true;
    }
    return false;
}

void CUIDragItem::OnRender() { Draw(); }
void CUIDragItem::OnFrame() { Update(); }
void CUIDragItem::Draw()
{
    Fvector2 tmp;
    tmp.sub(GetWndPos(), GetUICursor().GetCursorPosition());
    tmp.sub(m_pos_offset);
    tmp.mul(-1.0f);
    MoveWndDelta(tmp);
    inherited::Draw();
    if (m_custom_draw)
        m_custom_draw->OnDraw(this);
}

void CUIDragItem::SetBackList(CUIDragDropListEx* l)
{
    if (m_back_list)
        m_back_list->OnDragEvent(this, false);

    m_back_list = l;

    if (m_back_list)
        l->OnDragEvent(this, true);
}

Fvector2 CUIDragItem::GetPosition() { return Fvector2().add(m_pos_offset, GetUICursor().GetCursorPosition()); }
