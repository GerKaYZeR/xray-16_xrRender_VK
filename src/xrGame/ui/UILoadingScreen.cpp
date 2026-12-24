////////////////////////////////////////////////////////////////////////////
//  Created     : 19.06.2018
//  Authors     : Xottab_DUTY (OpenXRay project)
//                FozeSt
//                Unfainthful
//
//  Copyright (C) GSC Game World - 2018
////////////////////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "UILoadingScreen.h"
#include "UILoadingScreenHardcoded.h"

#include "UIHelper.h"
#include "xrUICore/XML/UITextureMaster.h"
#if defined(XR_PLATFORM_ANDROID)
#include "xrEngine/xr_input.h"
#include "xrEngine/xr_level_controller.h"
#include "xrEngine/GameFont.h"

int HUD_TouchTipIcon(EGameActions action, int tip_number);
void HUD_DrawTouchTipIcon(int icon, float cx, float cy, float side);
#endif

UILoadingScreen::UILoadingScreen()
    : CUIWindow("UILoadingScreen"),
      loadingProgress(nullptr), loadingProgressPercent(nullptr),
      loadingLogo(nullptr),     loadingStage(nullptr),
      loadingHeader(nullptr),   loadingTipNumber(nullptr), loadingTip(nullptr)
{
    alwaysShowStage = false;
    UILoadingScreen::Initialize();
}

void UILoadingScreen::Initialize()
{
    CUIXml uiXml;
    const bool loaded = uiXml.Load(CONFIG_PATH, UI_PATH, UI_PATH_DEFAULT, "ui_mm_loading_screen.xml", false);

    // It was hardcoded even harder anyway. (search in history for deleted dxApplicationRender class)
    // Hardcoded XML is more flexible, so:
    if (!loaded) // then just use preset we have
    {
        // First, process textures description for loading screen (just in case)
        uiXml.Set(GetLoadingScreenTexturesDescr());
        CUITextureMaster::ParseShTexInfo(uiXml, false);
        uiXml.ClearInternal(); // cleanup

        // And then, set loading screen itself
        uiXml.Set(GetLoadingScreenXML());
    }

    pcstr xmlNode = "background";

    string64 temp;
    strconcat(temp, "background_", StringTable().GetCurrentLanguage().c_str());
    if (uiXml.NavigateToNode(temp))
        xmlNode = temp;

    if (uiXml.ReadAttribInt("loading_progress", 0, "under_background", 1))
    {
        loadingProgress = UIHelper::CreateProgressBar(uiXml, "loading_progress", this);
        CUIXmlInit::InitWindow(uiXml, xmlNode, 0, this);
    }
    else
    {
        CUIXmlInit::InitWindow(uiXml, xmlNode, 0, this);
        loadingProgress = UIHelper::CreateProgressBar(uiXml, "loading_progress", this);
    }

    alwaysShowStage = uiXml.ReadAttribInt("loading_stage", 0, "always_show");

    xmlNode = "loading_logo";
    strconcat(temp, "loading_logo_", StringTable().GetCurrentLanguage().c_str());
    if (uiXml.NavigateToNode(temp))
        xmlNode = temp;

    loadingLogo = UIHelper::CreateStatic(uiXml, xmlNode, this);

    loadingProgressPercent = UIHelper::CreateStatic(uiXml, "loading_progress_percent", this, false);
    loadingStage = UIHelper::CreateStatic(uiXml, "loading_stage", this, false);
    loadingHeader = UIHelper::CreateStatic(uiXml, "loading_header", this, false);
    loadingTipNumber = UIHelper::CreateStatic(uiXml, "loading_tip_number", this, false);
    loadingTip = UIHelper::CreateStatic(uiXml, "loading_tip", this, false);
}

void UILoadingScreen::Update(const int stagesCompleted, const int stagesTotal)
{
    ScopeLock scope(&loadingLock);

    // xrMPE: в XML мода шкала загрузки лежит внутри loadscreen_frame -- без неё не падаем.
    if (loadingProgress)
    {
        const float progress = float(stagesCompleted) / stagesTotal * loadingProgress->GetRange_max();
        loadingProgress->ForceSetProgressPos(progress); // XXX: use SetProgressPos() when CApplication rendering will be integrated into the normal rendering cycle
    }

    if (loadingProgress && loadingProgressPercent)
    {
        string16 buf;
        xr_sprintf(buf, "%.0f%%", loadingProgress->GetProgressPos());
        loadingProgressPercent->SetText(buf);
    }

    CUIWindow::Update();
}

void UILoadingScreen::Draw()
{
    ScopeLock scope(&loadingLock);
    CUIWindow::Draw();
#if defined(XR_PLATFORM_ANDROID)
    if (touchTipActive && loadingTip && loadingTip->IsShown())
        DrawTouchTip();
#endif
}

#if defined(XR_PLATFORM_ANDROID)
namespace
{
struct TipPiece
{
    xr_string text; // текст (для значка пусто)
    int icon{};     // значок кнопки, 0 -- текст
    float width{};
};
using TipWord = xr_vector<TipPiece>;
} // namespace

void UILoadingScreen::DrawTouchTip()
{
    CGameFont* font = loadingTip->GetFont();
    if (!font)
        return;

    Frect rect;
    loadingTip->GetAbsoluteRect(rect);
    Fvector2 tl{ rect.left, rect.top }, br{ rect.right, rect.bottom };
    UI().ClientToScreenScaled(tl);
    UI().ClientToScreenScaled(br);
    const float max_w = br.x - tl.x;
    const float line_h = font->CurrentHeight_();
    const float icon_side = line_h * 1.7f;
    const float space_w = font->SizeOf_(' ');

    // Разбор на слова: пробел -- граница, значок действия -- отдельный кусок.
    xr_vector<TipWord> words;
    {
        TipWord word;
        xr_string chunk;
        const auto flush_chunk = [&]
        {
            if (chunk.empty())
                return;
            TipPiece pc;
            pc.text = chunk;
            pc.width = font->SizeOf_(chunk.c_str());
            word.push_back(pc);
            chunk.clear();
        };
        const char* c = touchTip.c_str();
        while (*c)
        {
            if (*c == ' ')
            {
                flush_chunk();
                if (!word.empty())
                    words.push_back(word);
                word.clear();
                ++c;
            }
            else if (*c == GAME_ACTION_MARK && c[1])
            {
                flush_chunk();
                const EGameActions action = static_cast<EGameActions>(static_cast<u8>(c[1]));
                TipPiece pc;
                pc.icon = HUD_TouchTipIcon(action, touchTipNumber);
                if (pc.icon)
                    pc.width = icon_side;
                else
                {
                    pc.text = GetActionBinding(action);
                    pc.width = font->SizeOf_(pc.text.c_str());
                }
                word.push_back(pc);
                c += 2;
            }
            else
            {
                chunk += *c;
                ++c;
            }
        }
        flush_chunk();
        if (!word.empty())
            words.push_back(word);
    }

    // Перенос по ширине окна.
    xr_vector<xr_vector<const TipWord*>> lines(1);
    float cur_w = 0.f;
    for (const auto& word : words)
    {
        float ww = 0.f;
        for (const auto& pc : word)
            ww += pc.width;
        const float add = lines.back().empty() ? ww : space_w + ww;
        if (!lines.back().empty() && cur_w + add > max_w)
        {
            lines.emplace_back();
            cur_w = ww;
        }
        else
            cur_w += add;
        lines.back().push_back(&word);
    }

    // Рисуем: по центру окна, значки запоминаем и кладём после текста.
    struct IconAt { int icon; float x, y; };
    xr_vector<IconAt> icons;
    float y = tl.y;
    const float centre = (tl.x + br.x) * 0.5f;
    font->SetColor(loadingTip->GetTextColor());
    font->SetAligment(CGameFont::alLeft);
    for (const auto& line : lines)
    {
        // Строка со значком выше обычной: значок крупнее букв.
        bool has_icon = false;
        for (const TipWord* word : line)
            for (const auto& pc : *word)
                has_icon = has_icon || pc.icon != 0;
        const float pitch = has_icon ? icon_side * 1.05f : line_h * 1.15f;
        float total = 0.f;
        bool first = true;
        for (const TipWord* word : line)
        {
            if (!first)
                total += space_w;
            first = false;
            for (const auto& pc : *word)
                total += pc.width;
        }
        float x = centre - total * 0.5f;
        first = true;
        for (const TipWord* word : line)
        {
            if (!first)
                x += space_w;
            first = false;
            for (const auto& pc : *word)
            {
                if (pc.icon)
                    icons.push_back({ pc.icon, x + pc.width * 0.5f, y + pitch * 0.5f });
                else
                    font->Out(x, y + (pitch - line_h) * 0.5f, "%s", pc.text.c_str());
                x += pc.width;
            }
        }
        y += pitch;
    }
    font->OnRender();
    for (const auto& i : icons)
        HUD_DrawTouchTipIcon(i.icon, i.x, i.y, icon_side);
}
#endif

void UILoadingScreen::SetLevelLogo(const char* name)
{
    ScopeLock scope(&loadingLock);

    loadingLogo->InitTexture(name);
}

void UILoadingScreen::SetStageTitle(const char* title)
{
    // Only if enabled by user or forced to be displayed by XML
    // And if exist at all
    if ((psActorFlags.test(AF_LOADING_STAGES) || alwaysShowStage) && loadingStage)
    {
        ScopeLock scope(&loadingLock);

        loadingStage->SetText(title);
    }
}

void UILoadingScreen::SetStageTip(const char* header, const char* tipNumber, const char* tip)
{
    ScopeLock scope(&loadingLock);

    if (loadingHeader)
        loadingHeader->SetText(header);
    if (loadingTipNumber)
        loadingTipNumber->SetText(tipNumber);
    if (loadingTip)
        loadingTip->SetText(tip);
#if defined(XR_PLATFORM_ANDROID)
    // Сенсорный режим: в совете вместо названий клавиш рисуем кнопки (см. DrawTouchTip).
    touchTipActive = false;
    if (tip && loadingTip && pInput && pInput->TouchIsPrimary() && strchr(tip, GAME_ACTION_MARK))
    {
        touchTip = tip;
        const char* digits = tipNumber ? strpbrk(tipNumber, "0123456789") : nullptr;
        touchTipNumber = digits ? atoi(digits) : 0;
        touchTipActive = true;
        loadingTip->SetText("");
    }
#endif
}

void UILoadingScreen::Show(bool show)
{
    CUIWindow::Show(show);
    if (!show)
    {
        loadingLogo->GetStaticItem()->GetShader()->destroy();
        if (loadingStage)
            loadingStage->SetText(nullptr);
        SetStageTip(nullptr, nullptr, nullptr);
    }
}

bool UILoadingScreen::IsShown() const
{
    return CUIWindow::IsShown();
}
