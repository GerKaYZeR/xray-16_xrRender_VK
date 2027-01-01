#pragma once

#include "xrUICore/Windows/UIWindow.h"
#include "xrUICore/Callbacks/UIWndCallback.h"
#include "xrUICore/XML/xrUIXmlParser.h"
#include "encyclopedia_article_defs.h"

// Вкладки КПК «Тени Чернобыля»: задания, дневник, контакты, рейтинг, энциклопедия.
// В ЧН и ЗП этих окон нет (там свои задания, журнал и рейтинг), поэтому всё собрано здесь. Разметка берётся из файлов
// самой игры (pda_events, job_item, events_new, news, pda_contacts_new, stalkers_ranking, encyclopedia); файла нет --
// Init возвращает false, и вкладка не создаётся.

class CUIScrollView;
class CUITabControl;
class CUIStatic;
class CUI3tButton;
class CUIFrameLineWnd;
class CUIFrameWindow;
class CUIMapWnd;
class CUICharacterInfo;
class CGameTask;
class CGameFont;
class UIHint;
struct SGameTaskObjective;

// Статья с картинкой: для описаний заданий, дневника и энциклопедии.
class CUISocArticle final : public CUIWindow
{
public:
    CUISocArticle() : CUIWindow("CUISocArticle") {}
    void Init(CUIXml& xml, pcstr path, const shared_str& article_id);
    pcstr GetDebugType() override { return "CUISocArticle"; }
};

// Дерево статей: группы открываются и закрываются касанием.
class CUISocArticleTree final
{
    struct Item
    {
        shared_str id;
        xr_string group; // «Зона/Аномалии», уже переведённая
        xr_string name;
        bool read;
    };

    CUIScrollView* m_list{};
    CUIWindow* m_owner{};
    CGameFont* m_root_font{};
    CGameFont* m_item_font{};
    u32 m_root_color{};
    float m_item_height{ 20.f };
    xr_vector<Item> m_items;
    xr_set<xr_string> m_opened;
    bool m_rebuild{};

    void AddRow(const xr_string& text, int level, int item, const xr_string& group, bool unread);
    void Rebuild();

public:
    shared_str m_selected;
    bool m_changed{};

    void Init(CUIXml& xml, pcstr list_path, pcstr root_font, pcstr item_font, CUIWindow* parent, CUIWindow* owner);
    void Fill(ARTICLE_DATA::EArticleType type);
    void Show(bool status);
    void Toggle(const xr_string& group);
    void Select(int item);
    void Update();
    CUIScrollView* List() const { return m_list; }
};

class CUISocTasksWnd final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUIScrollView* m_list{};
    CUITabControl* m_filter{};
    CUIMapWnd* m_map{};
    CUIWindow* m_right{};
    CUIWindow* m_descr{};
    CUIScrollView* m_descr_list{};
    CUIXml m_item_xml;
    CUIXml m_article_xml;
    bool m_map_mode{ true };
    bool m_need_reload{};

    bool Filter(CGameTask* task) const;
    void ReloadList();

public:
    CUISocTasksWnd() : CUIWindow("CUISocTasksWnd") {}
    ~CUISocTasksWnd() override;

    bool Init(UIHint* hint);
    void Show(bool status) override;
    void Update() override;
    void Reset() override;
    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData = nullptr) override;

    void Reload() { m_need_reload = true; }
    void ShowDescription(CGameTask* task, u16 objective);
    void SetMapMode(bool map);
    bool MapMode() const { return m_map_mode; }
    CUIXml& ItemXml() { return m_item_xml; }
    void DrawHint();

    pcstr GetDebugType() override { return "CUISocTasksWnd"; }
};

class CUISocDiaryWnd final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUITabControl* m_filter{};
    CUISocArticleTree m_tree;
    CUIScrollView* m_article{};
    CUIScrollView* m_news{};
    CUIXml m_news_xml;
    CUIXml m_article_xml;
    bool m_need_reload{};

    void Reload();
    void LoadNews();

public:
    CUISocDiaryWnd() : CUIWindow("CUISocDiaryWnd") {}

    bool Init();
    void Show(bool status) override;
    void Update() override;
    void SendMessage(CUIWindow* pWnd, s16 msg, void* pData = nullptr) override;
    void Refresh() { m_need_reload = true; }

    pcstr GetDebugType() override { return "CUISocDiaryWnd"; }
};

class CUISocContactsWnd final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUIScrollView* m_list{};
    CUIScrollView* m_details{};
    CUIXml m_char_xml;
    u32 m_next_check{};
    xr_vector<u16> m_shown;
    u16 m_selected{ u16(-1) };

    void Collect(xr_vector<u16>& ids) const;
    void Fill(const xr_vector<u16>& ids);

public:
    CUISocContactsWnd() : CUIWindow("CUISocContactsWnd") {}

    bool Init();
    void Show(bool status) override;
    void Update() override;
    void Select(u16 id);

    pcstr GetDebugType() override { return "CUISocContactsWnd"; }
};

class CUISocRankingWnd final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUIScrollView* m_list{};
    CUICharacterInfo* m_info{};
    CUIXml m_xml;
    int m_count{ 20 };

    void Fill();
    void AddRow(pcstr path, int place, pcstr name, int rank, u16 id);

public:
    CUISocRankingWnd() : CUIWindow("CUISocRankingWnd") {}

    bool Init();
    void Show(bool status) override;
    void Select(u16 id);

    pcstr GetDebugType() override { return "CUISocRankingWnd"; }
};

class CUISocEncyclopediaWnd final : public CUIWindow
{
    typedef CUIWindow inherited;

    CUISocArticleTree m_tree;
    CUIScrollView* m_article{};
    CUIFrameLineWnd* m_path{};
    CUIStatic* m_title{};
    CUIXml m_article_xml;
    bool m_need_reload{};

public:
    CUISocEncyclopediaWnd() : CUIWindow("CUISocEncyclopediaWnd") {}

    bool Init();
    void Show(bool status) override;
    void Update() override;
    void Refresh() { m_need_reload = true; }

    pcstr GetDebugType() override { return "CUISocEncyclopediaWnd"; }
};
