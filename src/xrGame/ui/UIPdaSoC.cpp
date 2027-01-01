#include "StdAfx.h"
#include "UIPdaSoC.h"

#include "UIXmlInit.h"
#include "UIHelper.h"
#include "UIMapWnd.h"
#include "UINewsItemWnd.h"
#include "UICharacterInfo.h"
#include "UIInventoryUtilities.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrUICore/Static/UIAnimatedStatic.h"
#include "xrUICore/Buttons/UI3tButton.h"
#include "xrUICore/TabControl/UITabControl.h"
#include "xrUICore/ScrollView/UIScrollView.h"
#include "xrUICore/Windows/UIFrameWindow.h"
#include "xrUICore/Windows/UIFrameLineWnd.h"

#include "Level.h"
#include "Actor.h"
#include "PDA.h"
#include "GametaskManager.h"
#include "GameTask.h"
#include "map_location.h"
#include "game_news.h"
#include "encyclopedia_article.h"
#include "alife_registry_wrappers.h"
#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "character_info.h"
#include "xrServerEntities/xrServer_Objects_ALife_Monsters.h"

CSE_ALifeTraderAbstract* ch_info_get_from_id(u16 id);

namespace
{
constexpr pcstr PDA_EVENTS_XML = "pda_events.xml";
constexpr pcstr JOB_ITEM_XML = "job_item.xml";
constexpr pcstr DIARY_XML = "events_new.xml";
constexpr pcstr NEWS_XML = "news.xml";
constexpr pcstr CONTACTS_XML = "pda_contacts_new.xml";
constexpr pcstr CONTACT_CHARACTER_XML = "pda_character.xml";
constexpr pcstr RANKING_XML = "stalkers_ranking.xml";
constexpr pcstr RANKING_CHARACTER_XML = "stalkers_ranking_character.xml";
constexpr pcstr ENCYCLOPEDIA_XML = "encyclopedia.xml";
constexpr pcstr ARTICLE_XML = "encyclopedia_item.xml";

constexpr u32 UNREAD_COLOR = 0xff00ff00;
constexpr u32 READ_COLOR = 0xffffffff;
constexpr u32 NEWS_TO_SHOW = 50;
constexpr float CONTACT_HEIGHT = 85.f;

bool LoadXml(CUIXml& xml, pcstr name) { return xml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, name, false); }

xr_string Translate(const shared_str& id)
{
    return id.size() ? xr_string(StringTable().translate(id).c_str()) : xr_string();
}

// Касание, которым листали список, строку не выбирает.
bool Swiped([[maybe_unused]] CUIScrollView* list)
{
#if defined(XR_PLATFORM_ANDROID)
    return list && list->SwipeMoved();
#else
    return false;
#endif
}

void AttachAnimation(CUIXml& xml, pcstr path, CUIWindow* parent)
{
    if (!parent || !xml.NavigateToNode(path, 0))
        return;
    auto* anim = xr_new<CUIAnimatedStatic>();
    anim->SetAutoDelete(true);
    parent->AttachChild(anim);
    CUIXmlInit::InitAnimatedStatic(xml, path, 0, anim);
}

void AttachStatics(CUIXml& xml, pcstr path, CUIWindow* parent)
{
    const int count = (int)xml.GetNodesNum(xml.GetRoot(), path);
    for (int i = 0; i < count; ++i)
        UIHelper::CreateStatic(xml, path, i, parent);
}

ARTICLE_VECTOR& Articles() { return Actor()->encyclopedia_registry->registry().objects(); }

// Строка дерева статей.
class CUISocTreeRow final : public CUIButton
{
public:
    CUISocArticleTree* m_tree{};
    CUIScrollView* m_view{};
    xr_string m_group;
    int m_item{ -1 };

    void OnClick() override
    {
        if (Swiped(m_view))
            return;
        if (m_item < 0)
            m_tree->Toggle(m_group);
        else
            m_tree->Select(m_item);
    }
    pcstr GetDebugType() override { return "CUISocTreeRow"; }
};

// Строка списка заданий: само задание (objective 0) или его этап.
class CUISocTaskRow final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUISocTasksWnd* m_wnd;
    CUIScrollView* m_view;
    CGameTask* m_task;
    u16 m_idx;
    [[maybe_unused]] u32 m_last_tap{};

    CUIStatic* m_rem_time{};
    CUI3tButton* m_mode_btn{};
    CUIStatic* m_state{};
    CUIStatic* m_text{};
    CUIStatic* m_active{};
    CUI3tButton* m_map_btn{};
    bool m_shown_mode{};
    bool m_pressed{};
    u32 m_colors[3]{}; // провален, идёт, выполнен
    int m_shown_state{ -1 };

public:
    CUISocTaskRow(CUISocTasksWnd* wnd, CUIScrollView* view, CGameTask* task, u16 idx)
        : CUIWindow("CUISocTaskRow"), m_wnd(wnd), m_view(view), m_task(task), m_idx(idx)
    {
        idx == ROOT_TASK_OBJECTIVE ? InitRoot() : InitObjective();
    }

    void InitRoot()
    {
        CUIXml& xml = m_wnd->ItemXml();
        CUIXmlInit::InitWindow(xml, "task_root_item", 0, this);
        CUIStatic* image = UIHelper::CreateStatic(xml, "task_root_item:image", this);
        CUIStatic* caption = UIHelper::CreateStatic(xml, "task_root_item:caption", this);
        CUIStatic* time = UIHelper::CreateStatic(xml, "task_root_item:caption_time", this);
        m_rem_time = UIHelper::CreateStatic(xml, "task_root_item:rem_time", this, false);
        m_mode_btn = UIHelper::Create3tButton(xml, "task_root_item:switch_description_btn", this, false);
        if (m_mode_btn)
            m_mode_btn->SetMessageTarget(this);

        const SGameTaskObjective& obj = m_task->Objective(ROOT_TASK_OBJECTIVE);
        if (obj.m_icon_texture_name.size())
        {
            const bool known = image->InitTexture(obj.m_icon_texture_name.c_str(), false);
            const Frect& r = obj.m_icon_rect; // x, y, ширина, высота
            if (!known && r.x2 > 0.f && r.y2 > 0.f)
                image->SetTextureRect(Frect().set(r.x1, r.y1, r.x1 + r.x2, r.y1 + r.y2));
            image->SetStretchTexture(true);
        }

        caption->SetTextST(m_task->m_Title.c_str());
        caption->AdjustHeightToText();

        string256 buf;
        xr_sprintf(buf, "%s %s",
            InventoryUtilities::GetDateAsString(m_task->m_ReceiveTime, InventoryUtilities::edpDateToDay).c_str(),
            InventoryUtilities::GetTimeAsString(m_task->m_ReceiveTime, InventoryUtilities::etpTimeToMinutes).c_str());
        time->SetText(buf);
        time->SetWndPos(Fvector2().set(time->GetWndPos().x, caption->GetWndPos().y + caption->GetHeight() + 3.f));

        float bottom = _max(image->GetWndPos().y + image->GetHeight(), time->GetWndPos().y + time->GetHeight());
        if (m_mode_btn)
            bottom = _max(bottom, m_mode_btn->GetWndPos().y + m_mode_btn->GetHeight());

        if (m_rem_time)
        {
            const bool timed = obj.GetTaskState() == eTaskStateInProgress && m_task->m_ReceiveTime != m_task->m_TimeToComplete;
            m_rem_time->Show(timed);
            if (timed)
            {
                m_rem_time->SetWndPos(
                    Fvector2().set(m_rem_time->GetWndPos().x, time->GetWndPos().y + time->GetHeight()));
                bottom = _max(bottom, m_rem_time->GetWndPos().y + m_rem_time->GetHeight());
            }
        }
        SetHeight(bottom);
        m_shown_mode = !m_wnd->MapMode(); // картинка кнопки ставится при первом обновлении
    }

    void InitObjective()
    {
        CUIXml& xml = m_wnd->ItemXml();
        CUIXmlInit::InitWindow(xml, "task_sub_item", 0, this);
        m_state = UIHelper::CreateStatic(xml, "task_sub_item:state_image", this);
        m_text = UIHelper::CreateStatic(xml, "task_sub_item:description", this);
        m_active = UIHelper::CreateStatic(xml, "task_sub_item:active_objecttive_image", this, false);
        m_map_btn = UIHelper::Create3tButton(xml, "task_sub_item:show_descr_btn", this, false);
        if (m_map_btn)
            m_map_btn->SetMessageTarget(this);

        m_colors[eTaskStateFail] = CUIXmlInit::GetColor(xml, "task_sub_item:description:text_colors:failed", 0, READ_COLOR);
        m_colors[eTaskStateInProgress] = CUIXmlInit::GetColor(xml, "task_sub_item:description:text_colors:active", 0, READ_COLOR);
        m_colors[eTaskStateCompleted] = CUIXmlInit::GetColor(xml, "task_sub_item:description:text_colors:accomplished", 0, READ_COLOR);

        m_text->SetTextST(m_task->Objective(m_idx).m_Description.c_str());
        m_text->AdjustHeightToText();
        float bottom = m_text->GetWndPos().y + m_text->GetHeight();
        if (m_active)
            bottom = _max(bottom, m_active->GetWndPos().y + m_active->GetHeight());
        SetHeight(bottom);
    }

    bool IsActive() const
    {
        return Level().GameTaskManager().ActiveTask(m_task->GetTaskType()) == m_task && m_task->ActiveObjectiveIdx() == m_idx;
    }

    void Update() override
    {
        inherited::Update();
        if (m_idx == ROOT_TASK_OBJECTIVE)
        {
            if (m_mode_btn && m_shown_mode != m_wnd->MapMode())
            {
                m_shown_mode = m_wnd->MapMode();
                m_mode_btn->InitTexture(m_shown_mode ? "ui_icons_newPDA_showtext" : "ui_icons_newPDA_showmap", false);
            }
            if (m_rem_time && m_rem_time->IsShown())
            {
                string256 left;
                InventoryUtilities::GetTimePeriodAsString(left, sizeof(left), Level().GetGameTime(), m_task->m_TimeToComplete);
                string512 buf;
                xr_sprintf(buf, "%s %s", StringTable().translate("ui_st_time_remains").c_str(), left);
                m_rem_time->SetText(buf);
            }
            return;
        }

        SGameTaskObjective& obj = m_task->Objective(m_idx);
        const ETaskState state = obj.GetTaskState();
        if (m_shown_state != int(state) && state <= eTaskStateCompleted)
        {
            constexpr pcstr textures[] = { "ui_icons_PDA_subtask_failed", "ui_icons_PDA_subtask_active", "ui_icons_PDA_subtask_accomplished" };
            m_shown_state = int(state);
            m_state->InitTexture(textures[state], false);
            m_text->SetTextColor(m_colors[state]);
        }
        if (m_active)
            m_active->Show(IsActive());
        if (m_map_btn)
        {
            CMapLocation* ml = obj.LinkedMapLocation();
            m_map_btn->Show(m_wnd->MapMode() && ml && ml->SpotEnabled());
        }
    }

    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData) override
    {
        if (msg == BUTTON_CLICKED && pWnd && !Swiped(m_view))
        {
            if (pWnd == m_mode_btn)
            {
                m_wnd->SetMapMode(!m_wnd->MapMode());
                m_wnd->ShowDescription(m_task, m_idx);
                return;
            }
            if (pWnd == m_map_btn)
            {
                m_wnd->ShowDescription(m_task, m_idx);
                return;
            }
        }
        inherited::SendMessage(pWnd, msg, pData);
    }

    bool OnMouseAction(float x, float y, EUIMessages mouse_action) override
    {
        if (inherited::OnMouseAction(x, y, mouse_action))
            return true;

        bool twice = mouse_action == WINDOW_LBUTTON_DB_CLICK;
#if defined(XR_PLATFORM_ANDROID)
        // При касании пальцем окна двойного щелчка не получают (см. DoubleClickTime) -- считаем сами.
        if (mouse_action == WINDOW_LBUTTON_DOWN)
        {
            twice = m_last_tap && Device.dwTimeContinual - m_last_tap < 600;
            m_last_tap = twice ? 0 : Device.dwTimeContinual;
        }
#endif
        if (twice)
        {
            // Двойное касание этапа выбирает его текущей целью, как в оригинале.
            if (m_idx != ROOT_TASK_OBJECTIVE && m_task->Objective(m_idx).GetTaskState() == eTaskStateInProgress)
                Level().GameTaskManager().SetActiveTask(m_task, m_idx);
            return true;
        }
        if (mouse_action == WINDOW_LBUTTON_DOWN)
            m_pressed = true;
        else if (mouse_action == WINDOW_LBUTTON_UP && m_pressed)
        {
            m_pressed = false;
            if (!Swiped(m_view))
                m_wnd->ShowDescription(m_task, m_idx);
        }
        return false;
    }

    pcstr GetDebugType() override { return "CUISocTaskRow"; }
};

class CUISocContactRow final : public CUIWindow, public CUISelectable
{
    typedef CUIWindow inherited;
    CUISocContactsWnd* m_wnd;
    CUIScrollView* m_view;
    bool m_pressed{};

public:
    u16 m_id;

    CUISocContactRow(CUISocContactsWnd* wnd, CUIScrollView* view, CUIXml& xml, u16 id)
        : CUIWindow("CUISocContactRow"), m_wnd(wnd), m_view(view), m_id(id)
    {
        SetWndSize(Fvector2().set(view->GetDesiredChildWidth(), CONTACT_HEIGHT));
        auto* info = xr_new<CUICharacterInfo>();
        info->SetAutoDelete(true);
        AttachChild(info);
        info->InitCharacterInfo(Fvector2().set(0.f, 0.f), GetWndSize(), &xml);
        info->InitCharacter(id);
        CUIXmlInit::InitAutoStaticGroup(xml, "pda_char_auto_statics", 0, this);
    }

    bool OnMouseAction(float x, float y, EUIMessages mouse_action) override
    {
        if (inherited::OnMouseAction(x, y, mouse_action))
            return true;
        if (mouse_action == WINDOW_LBUTTON_DOWN)
            m_pressed = true;
        else if (mouse_action == WINDOW_LBUTTON_UP && m_pressed)
        {
            m_pressed = false;
            if (!Swiped(m_view))
            {
                m_view->SetSelected(this);
                m_wnd->Select(m_id);
            }
        }
        return false;
    }

    pcstr GetDebugType() override { return "CUISocContactRow"; }
};

class CUISocRankingRow final : public CUIWindow, public CUISelectable
{
    typedef CUIWindow inherited;
    CUISocRankingWnd* m_wnd;
    CUIScrollView* m_view;
    bool m_pressed{};
    u32 m_alpha{ 255 };

public:
    CUIStatic* m_text[3]{};
    u16 m_id;

    CUISocRankingRow(CUISocRankingWnd* wnd, CUIScrollView* view, CUIXml& xml, pcstr path, u16 id)
        : CUIWindow("CUISocRankingRow"), m_wnd(wnd), m_view(view), m_id(id)
    {
        CUIXmlInit::InitWindow(xml, path, 0, this);
        const XML_NODE stored = xml.GetLocalRoot();
        xml.SetLocalRoot(xml.NavigateToNode(path, 0));
        constexpr pcstr names[] = { "text_1", "text_2", "text_3" };
        for (int i = 0; i < 3; ++i)
            m_text[i] = UIHelper::CreateStatic(xml, names[i], this, false);
        CUIXmlInit::InitAutoStaticGroup(xml, "auto", 0, this);
        xml.SetLocalRoot(stored);
        if (m_text[1])
            m_alpha = color_get_A(m_text[1]->GetTextColor());
    }

    void SetSelected(bool b) override
    {
        CUISelectable::SetSelected(b);
        for (CUIStatic* text : m_text)
        {
            if (text)
                text->SetTextColor(subst_alpha(text->GetTextColor(), b ? 255 : m_alpha));
        }
    }

    bool OnMouseAction(float x, float y, EUIMessages mouse_action) override
    {
        if (inherited::OnMouseAction(x, y, mouse_action))
            return true;
        if (mouse_action == WINDOW_LBUTTON_DOWN)
            m_pressed = true;
        else if (mouse_action == WINDOW_LBUTTON_UP && m_pressed)
        {
            m_pressed = false;
            if (!Swiped(m_view) && m_id != u16(-1))
            {
                m_view->SetSelected(this);
                m_wnd->Select(m_id);
            }
        }
        return false;
    }

    pcstr GetDebugType() override { return "CUISocRankingRow"; }
};
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Статья

void CUISocArticle::Init(CUIXml& xml, pcstr path, const shared_str& article_id)
{
    CUIXmlInit::InitWindow(xml, path, 0, this);
    string256 buf;
    CUIStatic* image = UIHelper::CreateStatic(xml, strconcat(buf, path, ":image"), this);
    CUIStatic* text = UIHelper::CreateStatic(xml, strconcat(buf, path, ":text_cont"), this);

    CEncyclopediaArticle article;
    article.Load(article_id);
    SArticleData* data = article.data();

    if (data->image.GetShader() && data->image.GetShader()->inited())
    {
        image->SetShader(data->image.GetShader());
        image->SetTextureRect(data->image.GetUIStaticItem().GetTextureRect());
        image->SetStretchTexture(true);
        image->SetWndSize(Fvector2().set(data->image.GetWidth() * UI().get_current_kx(), data->image.GetHeight()));
        image->SetWndPos(Fvector2().set(_max(0.f, (GetWidth() - image->GetWidth()) * 0.5f), image->GetWndPos().y));
    }

    text->SetTextST(data->text.c_str());
    text->AdjustHeightToText();
    const float top = image->GetWndPos().y + image->GetHeight() + 5.f;
    text->SetWndPos(Fvector2().set(text->GetWndPos().x, top));
    SetHeight(top + text->GetHeight());
}

// ---------------------------------------------------------------------------------------------------------------------
// Дерево статей

void CUISocArticleTree::Init(CUIXml& xml, pcstr list_path, pcstr root_font, pcstr item_font, CUIWindow* parent, CUIWindow* owner)
{
    m_owner = owner;
    m_list = UIHelper::CreateScrollView(xml, list_path, parent);
    m_item_height = xml.ReadAttribFlt(list_path, 0, "item_height", 20.f);
    u32 unused;
    CUIXmlInit::InitFont(xml, root_font, 0, m_root_color, m_root_font);
    CUIXmlInit::InitFont(xml, item_font, 0, unused, m_item_font);
}

void CUISocArticleTree::Show(bool status) { m_list->Show(status); }

void CUISocArticleTree::Fill(ARTICLE_DATA::EArticleType type)
{
    m_items.clear();
    for (const ARTICLE_DATA& it : Articles())
    {
        if (it.article_type != type)
            continue;
        CEncyclopediaArticle article;
        article.Load(it.article_id);

        // Каждая ступень группы переводится отдельно.
        xr_string group;
        string512 part;
        const int parts = _GetItemCount(article.data()->group.c_str(), '/');
        for (int i = 0; i < parts; ++i)
        {
            _GetItem(article.data()->group.c_str(), i, part, '/');
            if (!part[0])
                continue;
            if (!group.empty())
                group += '/';
            group += Translate(part);
        }
        m_items.push_back({ it.article_id, group, Translate(article.data()->name), it.readed });
    }
    m_rebuild = true;
}

void CUISocArticleTree::AddRow(const xr_string& text, int level, int item, const xr_string& group, bool unread)
{
    auto* row = xr_new<CUISocTreeRow>();
    row->m_tree = this;
    row->m_view = m_list;
    row->m_item = item;
    row->m_group = group;
    row->SetWndSize(Fvector2().set(m_list->GetDesiredChildWidth(), m_item_height));
    row->SetFont(item < 0 ? m_root_font : m_item_font);
    row->SetTextComplexMode(false);
    row->SetEllipsis(true);
    row->SetTextAlignment(CGameFont::alLeft);
    row->SetVTextAlignment(valCenter);
    row->SetTextOffset(level * 12.f, 0.f);
    const bool selected = item >= 0 && m_items[item].id == m_selected;
    row->SetTextColor(unread ? UNREAD_COLOR : selected ? color_rgba(231, 168, 12, 255) : item < 0 ? m_root_color : READ_COLOR);
    row->SetText(item < 0 ? (xr_string(m_opened.count(group) ? "- " : "+ ") + text).c_str() : text.c_str());
    m_list->AddWindow(row, true);
}

void CUISocArticleTree::Rebuild()
{
    const int pos = m_list->GetCurrentScrollPos();
    m_list->Clear();

    // Группы идут в порядке появления первой статьи; внутри группы сначала подгруппы, затем статьи.
    const auto build = [this](const auto& self, const xr_string& group, int level) -> void
    {
        const xr_string prefix = group.empty() ? group : group + "/";
        xr_vector<xr_string> children;
        for (const Item& it : m_items)
        {
            if (it.group.size() <= prefix.size() || it.group.compare(0, prefix.size(), prefix) != 0)
                continue;
            const auto end = it.group.find('/', prefix.size());
            const xr_string child = it.group.substr(0, end);
            if (std::find(children.begin(), children.end(), child) == children.end())
                children.push_back(child);
        }
        for (const xr_string& child : children)
        {
            const xr_string inner = child + "/";
            const bool unread = std::any_of(m_items.begin(), m_items.end(), [&](const Item& it)
                { return !it.read && (it.group == child || it.group.compare(0, inner.size(), inner) == 0); });
            AddRow(child.substr(prefix.size()), level, -1, child, unread);
            if (m_opened.count(child))
                self(self, child, level + 1);
        }
        for (size_t i = 0; i < m_items.size(); ++i)
        {
            if (m_items[i].group == group)
                AddRow(m_items[i].name, level, int(i), group, !m_items[i].read);
        }
    };
    build(build, xr_string(), 0);

    m_list->ForceUpdate();
    m_list->SetScrollPos(pos);
}

void CUISocArticleTree::Toggle(const xr_string& group)
{
    if (!m_opened.erase(group))
        m_opened.insert(group);
    m_rebuild = true;
}

void CUISocArticleTree::Select(int item)
{
    if (item < 0 || item >= int(m_items.size()))
        return;
    m_selected = m_items[item].id;
    m_items[item].read = true;
    for (ARTICLE_DATA& it : Articles())
    {
        if (it.article_id == m_selected)
            it.readed = true;
    }
    m_changed = true;
    m_rebuild = true;
}

// Список пересобирается здесь, а не в обработчике касания: там строка удалила бы сама себя.
void CUISocArticleTree::Update()
{
    if (!m_rebuild)
        return;
    m_rebuild = false;
    Rebuild();
}

// ---------------------------------------------------------------------------------------------------------------------
// Задания

CUISocTasksWnd::~CUISocTasksWnd()
{
    if (m_right)
    {
        // Карта и описание висят по очереди: какое сейчас снято, то никто больше не удалит.
        if (m_map && m_right->IsChild(m_map))
            m_right->DetachChild(m_map);
        if (m_descr && m_right->IsChild(m_descr))
            m_right->DetachChild(m_descr);
    }
    xr_delete(m_map);
    xr_delete(m_descr);
}

bool CUISocTasksWnd::Init(UIHint* hint)
{
    CUIXml xml;
    if (!LoadXml(xml, PDA_EVENTS_XML) || !LoadXml(m_item_xml, JOB_ITEM_XML) || !LoadXml(m_article_xml, ARTICLE_XML))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);
    CUIFrameWindow* left = UIHelper::CreateFrameWindow(xml, "main_wnd:left_frame", this);
    CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "main_wnd:left_frame:left_frame_header", left);
    AttachAnimation(xml, "main_wnd:left_frame:left_frame_header:anim_static", header);

    m_list = UIHelper::CreateScrollView(xml, "main_wnd:left_frame:list", left);

    m_filter = xr_new<CUITabControl>();
    m_filter->SetAutoDelete(true);
    left->AttachChild(m_filter);
    CUIXmlInit::InitTabControl(xml, "main_wnd:left_frame:filter_tab", 0, m_filter, true, true);
    m_filter->SetActiveTabByIndex(0);
    m_filter->SetMessageTarget(this);

    m_right = UIHelper::CreateNormalWindow(xml, "main_wnd:right_frame", this);

    m_map = xr_new<CUIMapWnd>(hint);
    m_map->SetAutoDelete(false);
    if (!m_map->Init(PDA_EVENTS_XML, "main_wnd:right_frame:map_wnd", false))
        return false;

    m_descr = xr_new<CUIWindow>("Task description");
    m_descr->SetAutoDelete(false);
    CUIXmlInit::InitWindow(xml, "main_wnd:right_frame:task_descr_view", 0, m_descr);
    CUIFrameWindow* frame = UIHelper::CreateFrameWindow(xml, "main_wnd:right_frame:task_descr_view:main_frame", m_descr);
    UIHelper::CreateFrameLine(xml, "main_wnd:right_frame:task_descr_view:main_frame:header_frame_line", frame, false);
    m_descr_list = UIHelper::CreateScrollView(xml, "main_wnd:right_frame:task_descr_view:main_frame:scroll_view", frame);

    m_right->AttachChild(m_map);
    return true;
}

bool CUISocTasksWnd::Filter(CGameTask* task) const
{
    constexpr ETaskState states[] = { eTaskStateInProgress, eTaskStateCompleted, eTaskStateFail };
    const int tab = m_filter->GetActiveIndex();
    return task->Objective(ROOT_TASK_OBJECTIVE).GetTaskState() == states[tab >= 0 && tab < 3 ? tab : 0];
}

void CUISocTasksWnd::ReloadList()
{
    m_list->Clear();
    if (!Actor())
        return;
    for (const SGameTaskKey& key : Level().GameTaskManager().GetGameTasks())
    {
        CGameTask* task = key.game_task;
        if (!task || !Filter(task))
            continue;
        const u16 count = task->GetObjectivesCount();
        for (u16 i = 0; i < count; ++i)
            m_list->AddWindow(xr_new<CUISocTaskRow>(this, m_list, task, i), true);
    }
}

void CUISocTasksWnd::Show(bool status)
{
    if (status)
        SetMapMode(true);
    inherited::Show(status);
    m_map->Show(status);
    m_descr->Show(status);
    // Закрытый список держал бы указатели на задания, которые могут удалить.
    m_need_reload = false;
    if (status)
    {
        m_list->ScrollToBegin();
        ReloadList();
    }
    else
        m_list->Clear();
}

void CUISocTasksWnd::Update()
{
    if (m_need_reload && IsShown())
    {
        m_need_reload = false;
        ReloadList();
    }
    inherited::Update();
}

void CUISocTasksWnd::Reset()
{
    inherited::Reset();
    m_list->Clear();
    m_map->Reset();
    m_need_reload = true;
}

void CUISocTasksWnd::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (pWnd && pWnd == m_filter && msg == TAB_CHANGED)
    {
        SetMapMode(true);
        m_list->ScrollToBegin();
        m_need_reload = true;
        return;
    }
    inherited::SendMessage(pWnd, msg, pData);
}

void CUISocTasksWnd::SetMapMode(bool map)
{
    if (m_map_mode == map)
        return;
    m_map_mode = map;
    m_right->DetachChild(map ? m_descr : static_cast<CUIWindow*>(m_map));
    m_right->AttachChild(map ? static_cast<CUIWindow*>(m_map) : m_descr);
}

void CUISocTasksWnd::ShowDescription(CGameTask* task, u16 objective)
{
    if (m_map_mode)
    {
        CMapLocation* ml = task->Objective(objective).LinkedMapLocation();
        if (ml && ml->SpotEnabled())
        {
            ml->CalcPosition();
            m_map->SetTargetMap(ml->GetLevelName(), ml->GetPosition(), true);
        }
        return;
    }

    // Статьи заданий порциями не выдаются: показываем статью самого задания, пройденных этапов и текущего,
    // затем полученные статьи с группой по имени задания.
    m_descr_list->Clear();
    xr_vector<shared_str> shown;
    const auto add = [&](const shared_str& id)
    {
        if (!id.size() || std::find(shown.begin(), shown.end(), id) != shown.end() ||
            CEncyclopediaArticle::IdToIndex(id, -1, true) < 0)
            return;
        shown.push_back(id);
        auto* wnd = xr_new<CUISocArticle>();
        wnd->Init(m_article_xml, "events_wnd:objective_item", id);
        m_descr_list->AddWindow(wnd, true);
    };
    add(task->Objective(ROOT_TASK_OBJECTIVE).m_article_id);
    for (u16 i = 1; i < task->GetObjectivesCount(); ++i)
    {
        const SGameTaskObjective& obj = task->Objective(i);
        add(obj.m_article_id);
        if (obj.GetTaskState() == eTaskStateInProgress)
            break; // дальше -- этапы, до которых игрок ещё не дошёл
    }
    const size_t len = task->m_ID.size();
    for (const ARTICLE_DATA& it : Articles())
    {
        if (it.article_type != ARTICLE_DATA::eTaskArticle)
            continue;
        CEncyclopediaArticle article;
        article.Load(it.article_id);
        pcstr group = article.data()->group.c_str();
        if (group && 0 == strncmp(group, task->m_ID.c_str(), len) && (group[len] == 0 || group[len] == '/'))
            add(it.article_id);
    }
    m_descr_list->ScrollToBegin();
}

void CUISocTasksWnd::DrawHint()
{
    if (m_map_mode)
        m_map->DrawHint();
}

// ---------------------------------------------------------------------------------------------------------------------
// Дневник: записи и новости

bool CUISocDiaryWnd::Init()
{
    CUIXml xml;
    if (!LoadXml(xml, DIARY_XML) || !LoadXml(m_news_xml, NEWS_XML) || !LoadXml(m_article_xml, ARTICLE_XML))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);
    CUIFrameWindow* left = UIHelper::CreateFrameWindow(xml, "main_wnd:left_frame", this);
    CUIFrameLineWnd* left_header = UIHelper::CreateFrameLine(xml, "main_wnd:left_frame:left_frame_header", left);
    CUIFrameWindow* right = UIHelper::CreateFrameWindow(xml, "main_wnd:right_frame", this);
    UIHelper::CreateFrameLine(xml, "main_wnd:right_frame:right_frame_header", right);

    m_filter = xr_new<CUITabControl>();
    m_filter->SetAutoDelete(true);
    left_header->AttachChild(m_filter);
    CUIXmlInit::InitTabControl(xml, "main_wnd:left_frame:left_frame_header:filter_tab", 0, m_filter, true, true);
    m_filter->SetActiveTabByIndex(0);
    m_filter->SetMessageTarget(this);
    AttachAnimation(xml, "main_wnd:left_frame:left_frame_header:anim_static", left_header);

    CUIWindow* left_area = UIHelper::CreateNormalWindow(xml, "main_wnd:left_frame:work_area", left);
    m_tree.Init(xml, "main_wnd:left_frame:work_area:src_list", "main_wnd:left_frame:work_area:src_list:tree_root_font",
        "main_wnd:left_frame:work_area:src_list:tree_item_font", left_area, this);

    CUIWindow* right_area = UIHelper::CreateNormalWindow(xml, "main_wnd:right_frame:work_area", right);
    m_article = UIHelper::CreateScrollView(xml, "main_wnd:right_frame:work_area:scroll_view", right_area);
    m_news = UIHelper::CreateScrollView(m_news_xml, "list", right_area);
    return true;
}

void CUISocDiaryWnd::LoadNews()
{
    m_news->Clear();
    const GAME_NEWS_VECTOR& news = Actor()->game_news_registry->registry().objects();
    u32 left = NEWS_TO_SHOW;
    for (auto it = news.rbegin(); it != news.rend() && left; ++it, --left)
    {
        auto* wnd = xr_new<CUINewsItemWnd>();
        wnd->Init(m_news_xml, it->m_type == GAME_NEWS_DATA::eTalk ? "talk_item" : "news_item");
        wnd->Setup(const_cast<GAME_NEWS_DATA&>(*it));
        m_news->AddWindow(wnd, true);
    }
}

void CUISocDiaryWnd::Reload()
{
    const bool news = m_filter->GetActiveIndex() == 1;
    m_tree.Show(!news);
    m_article->Show(!news);
    m_news->Show(news);
    if (news)
        LoadNews();
    else
        m_tree.Fill(ARTICLE_DATA::eJournalArticle);
}

void CUISocDiaryWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
    {
        m_news->ScrollToBegin();
        Reload();
    }
    else
        InventoryUtilities::SendInfoToActor("ui_pda_news_hide"); // ждут скрипты и обучение
}

void CUISocDiaryWnd::Update()
{
    if (m_need_reload && IsShown())
    {
        m_need_reload = false;
        Reload();
    }
    m_tree.Update();
    if (m_tree.m_changed)
    {
        m_tree.m_changed = false;
        m_article->Clear();
        auto* wnd = xr_new<CUISocArticle>();
        wnd->Init(m_article_xml, "encyclopedia_wnd:objective_item", m_tree.m_selected);
        m_article->AddWindow(wnd, true);
        m_article->ScrollToBegin();
    }
    inherited::Update();
}

void CUISocDiaryWnd::SendMessage(CUIWindow* pWnd, s16 msg, void* pData)
{
    if (pWnd && pWnd == m_filter && msg == TAB_CHANGED)
    {
        m_need_reload = true;
        return;
    }
    inherited::SendMessage(pWnd, msg, pData);
}

// ---------------------------------------------------------------------------------------------------------------------
// Контакты

bool CUISocContactsWnd::Init()
{
    CUIXml xml;
    if (!LoadXml(xml, CONTACTS_XML) || !LoadXml(m_char_xml, CONTACT_CHARACTER_XML))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);
    CUIFrameWindow* left = UIHelper::CreateFrameWindow(xml, "left_frame_window", this);
    CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "left_frame_line", left);
    CUIFrameWindow* right = UIHelper::CreateFrameWindow(xml, "right_frame_window", this);
    UIHelper::CreateFrameLine(xml, "right_frame_line", right);
    AttachAnimation(xml, "a_static", header);
    AttachStatics(xml, "left_auto_static", left);
    AttachStatics(xml, "right_auto_static", right);
    m_list = UIHelper::CreateScrollView(xml, "list", left);
    m_details = UIHelper::CreateScrollView(xml, "detail_list", right);
    return true;
}

void CUISocContactsWnd::Collect(xr_vector<u16>& ids) const
{
    ids.clear();
    CPda* pda = Actor() ? Actor()->GetPDA() : nullptr;
    if (!pda)
        return;
    xr_vector<CPda*> contacts;
    pda->ActivePDAContacts(contacts);
    for (CPda* contact : contacts)
    {
        const u16 id = contact->GetOriginalOwnerID();
        if (id != Actor()->ID() && ch_info_get_from_id(id) && std::find(ids.begin(), ids.end(), id) == ids.end())
            ids.push_back(id);
    }
}

void CUISocContactsWnd::Fill(const xr_vector<u16>& ids)
{
    m_shown = ids;
    m_list->Clear();
    m_details->Clear();
    CUISocContactRow* selected{};
    for (const u16 id : ids)
    {
        auto* row = xr_new<CUISocContactRow>(this, m_list, m_char_xml, id);
        m_list->AddWindow(row, true);
        if (id == m_selected || !selected)
            selected = row;
    }
    if (!selected)
        return;
    m_list->SetSelected(selected);
    Select(selected->m_id);
}

void CUISocContactsWnd::Show(bool status)
{
    inherited::Show(status);
    if (!status)
        return;
    xr_vector<u16> ids;
    Collect(ids);
    Fill(ids);
}

// Люди подходят и уходят, пока окно открыто: список сверяется раз в секунду.
void CUISocContactsWnd::Update()
{
    if (IsShown() && Device.dwTimeContinual >= m_next_check)
    {
        m_next_check = Device.dwTimeContinual + 1000;
        xr_vector<u16> ids;
        Collect(ids);
        if (ids != m_shown)
            Fill(ids);
    }
    inherited::Update();
}

void CUISocContactsWnd::Select(u16 id)
{
    m_selected = id;
    m_details->Clear();
    CSE_ALifeTraderAbstract* trader = ch_info_get_from_id(id);
    if (!trader)
        return;
    CCharacterInfo info;
    info.Init(trader);
    if (!info.Bio().size())
        return;
    ADD_TEXT_TO_VIEW2(Translate(info.Bio()).c_str(), m_details);
}

// ---------------------------------------------------------------------------------------------------------------------
// Рейтинг

bool CUISocRankingWnd::Init()
{
    if (!LoadXml(m_xml, RANKING_XML))
        return false;

    CUIXmlInit::InitWindow(m_xml, "main_wnd", 0, this);
    CUIFrameWindow* icon_frame = UIHelper::CreateFrameWindow(m_xml, "chicon_frame_window", this);
    UIHelper::CreateFrameLine(m_xml, "chicon_frame_line", icon_frame);
    CUIFrameWindow* info_frame = UIHelper::CreateFrameWindow(m_xml, "info_frame_window", this);
    CUIFrameLineWnd* header = UIHelper::CreateFrameLine(m_xml, "info_frame_line", info_frame);
    AttachAnimation(m_xml, "a_static", header);
    m_list = UIHelper::CreateScrollView(m_xml, "list", info_frame);
    m_count = m_xml.ReadAttribInt("list", 0, "item_count", 20);

    CUIWindow* character = UIHelper::CreateNormalWindow(m_xml, "character_info", icon_frame);
    m_info = xr_new<CUICharacterInfo>();
    m_info->SetAutoDelete(true);
    character->AttachChild(m_info);
    m_info->InitCharacterInfo(Fvector2().set(0.f, 0.f), character->GetWndSize(), RANKING_CHARACTER_XML);
    // Подписи стоят вплотную к портрету, и он срезает им первую букву -- отодвигаем.
    const float half = m_info->UIIcon().GetWidth() * 0.5f;
    for (CUIWindow* wnd : m_info->GetChildWndList())
        if (wnd->GetWndPos().x > half)
            wnd->SetWndPos(Fvector2().set(wnd->GetWndPos().x + 6.f, wnd->GetWndPos().y));

    CUIXmlInit::InitAutoStaticGroup(m_xml, "left_auto", 0, info_frame);
    CUIXmlInit::InitAutoStaticGroup(m_xml, "right_auto", 0, icon_frame);
    return true;
}

void CUISocRankingWnd::AddRow(pcstr path, int place, pcstr name, int rank, u16 id)
{
    auto* row = xr_new<CUISocRankingRow>(this, m_list, m_xml, path, id);
    if (name)
    {
        string64 buf;
        xr_sprintf(buf, "%d.", place);
        row->m_text[0]->SetText(buf);
        row->m_text[1]->SetText(name);
        xr_sprintf(buf, "%d", rank);
        row->m_text[2]->SetText(buf);
    }
    m_list->AddWindow(row, true);
}

void CUISocRankingWnd::Fill()
{
    m_list->Clear();
    if (!ai().get_alife() || !Actor())
        return;

    // Живые сталкеры всей Зоны; зомби, монолитовцы и бойцы арены в рейтинг не входят, как в скриптах игры.
    xr_vector<CSE_ALifeTraderAbstract*> people;
    const u16 actor_id = Actor()->ID();
    for (const auto& [id, object] : ai().alife().objects().objects())
    {
        auto* trader = smart_cast<CSE_ALifeTraderAbstract*>(object);
        if (!trader)
            continue;
        if (id != actor_id)
        {
            auto* stalker = smart_cast<CSE_ALifeHumanStalker*>(object);
            if (!stalker || !stalker->g_Alive())
                continue;
            pcstr community = trader->CommunityName();
            if (!xr_strcmp(community, "zombied") || !xr_strcmp(community, "monolith") || !xr_strcmp(community, "arena_enemy"))
                continue;
        }
        people.push_back(trader);
    }
    std::stable_sort(people.begin(), people.end(),
        [](const CSE_ALifeTraderAbstract* a, const CSE_ALifeTraderAbstract* b) { return a->m_rank > b->m_rank; });

    const XML_NODE stored = m_xml.GetLocalRoot();
    m_xml.SetLocalRoot(m_xml.NavigateToNode("stalkers_list", 0));
    for (int i = 0; i < int(people.size()); ++i)
    {
        CSE_ALifeTraderAbstract* trader = people[i];
        const u16 id = trader->object_id();
        if (id == actor_id)
        {
            if (i >= m_count)
                AddRow("item_ellipsis", 0, nullptr, 0, u16(-1));
            AddRow("item_actor", i + 1, trader->m_character_name.c_str(), trader->m_rank, id);
        }
        else if (i < m_count)
            AddRow("item_human", i + 1, trader->m_character_name.c_str(), trader->m_rank, id);
    }
    m_xml.SetLocalRoot(stored);

    if (!people.empty())
    {
        m_list->SetSelected(m_list->GetItem(0));
        Select(people.front()->object_id());
    }
}

void CUISocRankingWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
    {
        m_list->ScrollToBegin();
        Fill();
    }
}

void CUISocRankingWnd::Select(u16 id)
{
    if (ch_info_get_from_id(id))
        m_info->InitCharacter(id);
}

// ---------------------------------------------------------------------------------------------------------------------
// Энциклопедия

bool CUISocEncyclopediaWnd::Init()
{
    CUIXml xml;
    if (!LoadXml(xml, ENCYCLOPEDIA_XML) || !LoadXml(m_article_xml, ARTICLE_XML))
        return false;

    CUIXmlInit::InitWindow(xml, "main_wnd", 0, this);
    CUIFrameWindow* index = UIHelper::CreateFrameWindow(xml, "right_frame_window", this);
    CUIFrameLineWnd* header = UIHelper::CreateFrameLine(xml, "right_frame_line", index);
    AttachAnimation(xml, "a_static", header);
    CUIFrameWindow* info = UIHelper::CreateFrameWindow(xml, "left_frame_window", this);
    m_path = UIHelper::CreateFrameLine(xml, "left_frame_line", info);
    m_title = UIHelper::CreateStatic(xml, "article_header_static", info);
    m_tree.Init(xml, "idx_list", "tree_root_font", "tree_item_font", index, this);
    m_article = UIHelper::CreateScrollView(xml, "info_list", info);
    AttachStatics(xml, "left_auto_static", info);
    AttachStatics(xml, "right_auto_static", index);
    return true;
}

void CUISocEncyclopediaWnd::Show(bool status)
{
    inherited::Show(status);
    if (status)
        m_tree.Fill(ARTICLE_DATA::eEncyclopediaArticle);
}

void CUISocEncyclopediaWnd::Update()
{
    if (m_need_reload && IsShown())
    {
        m_need_reload = false;
        m_tree.Fill(ARTICLE_DATA::eEncyclopediaArticle);
    }
    m_tree.Update();
    if (m_tree.m_changed)
    {
        m_tree.m_changed = false;
        CEncyclopediaArticle article;
        article.Load(m_tree.m_selected);
        const xr_string name = Translate(article.data()->name);
        m_title->SetText(name.c_str());
        if (m_path->GetTitleText())
            m_path->GetTitleText()->SetText(("# /" + Translate(article.data()->group) + "/" + name).c_str());

        m_article->Clear();
        auto* wnd = xr_new<CUISocArticle>();
        wnd->Init(m_article_xml, "encyclopedia_wnd:objective_item", m_tree.m_selected);
        m_article->AddWindow(wnd, true);
        m_article->ScrollToBegin();
    }
    inherited::Update();
}
