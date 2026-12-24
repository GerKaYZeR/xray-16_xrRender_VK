#include "pch.hpp"
#include "FontManager.h"
#include "xrEngine/GameFont.h"

CFontManager::CFontManager()
{
    m_all_fonts.push_back(&pFontMedium); // used cpp
    m_all_fonts.push_back(&pFontDI); // used cpp
    m_all_fonts.push_back(&pFontArial14); // used xml
    m_all_fonts.push_back(&pFontGraffiti19Russian);
    m_all_fonts.push_back(&pFontGraffiti22Russian);
    m_all_fonts.push_back(&pFontLetterica16Russian);
    m_all_fonts.push_back(&pFontLetterica18Russian);
    m_all_fonts.push_back(&pFontGraffiti32Russian);
    m_all_fonts.push_back(&pFontGraffiti50Russian);
    m_all_fonts.push_back(&pFontLetterica25);
    m_all_fonts.push_back(&pFontLetterica25Huge);
    m_all_fonts.push_back(&pFontStat);

    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
        (**it) = NULL;

    InitializeFonts();
    extern ENGINE_API void (*g_ui_fonts_reload)();
    g_ui_fonts_reload = []() { UI().Font().InitializeFonts(); };
}

void CFontManager::InitializeFonts()
{
    InitializeFont(pFontMedium, "hud_font_medium");
    InitializeFont(pFontDI, "hud_font_di", CGameFont::fsGradient | CGameFont::fsDeviceIndependent);
    InitializeFont(pFontArial14, "ui_font_arial_14");
    // «Увеличенный размер текста» (ui_text_big): каждому шрифту -- его
    // старший собрат, а не растянутая копия: буквы остаются чёткими. Действует
    // со следующего запуска.
    extern ENGINE_API int g_ui_text_big;
    const bool big = g_ui_text_big != 0;
    InitializeFont(pFontGraffiti19Russian, big ? "ui_font_graffiti22_russian" : "ui_font_graffiti19_russian");
    InitializeFont(pFontGraffiti22Russian, big ? "ui_font_graff_32" : "ui_font_graffiti22_russian");
    InitializeFont(pFontLetterica16Russian, big ? "ui_font_letterica18_russian" : "ui_font_letterica16_russian");
    InitializeFont(pFontLetterica18Russian, big ? "ui_font_letter_25" : "ui_font_letterica18_russian");
    InitializeFont(pFontGraffiti32Russian, "ui_font_graff_32");
    InitializeFont(pFontGraffiti50Russian, "ui_font_graff_50");
    InitializeFont(pFontLetterica25, "ui_font_letter_25");
    InitializeFont(pFontLetterica25Huge, "ui_font_letter_25");
    pFontLetterica25Huge->SetTextScale(1.3f);
    InitializeFont(pFontStat, "stat_font", CGameFont::fsDeviceIndependent);
}

LPCSTR CFontManager::GetFontTexName(LPCSTR section)
{
    constexpr pcstr tex_names[] = { "texture800", "texture", "texture1600" };
    int def_idx = 1; // default 1024x768
    int idx = def_idx;

    u32 h = Device.dwHeight;

    if (h <= 600)
        idx = 0;
    else if (h <= 1024)
        idx = 1;
    else
        idx = 2;

    while (idx >= 0)
    {
        if (pSettings->line_exist(section, tex_names[idx]))
            return pSettings->r_string(section, tex_names[idx]);
        --idx;
    }
    if (pSettings->line_exist(section, tex_names[def_idx]))
        return pSettings->r_string(section, tex_names[def_idx]);

    // Секция шрифта мода без привычных переменных: берём первую «texture*» или текстуру обычного шрифта.
    if (pSettings->section_exist(section))
    {
        for (const auto& item : pSettings->r_section(section).Data)
            if (item.first.size() >= 7 && !strncmp(item.first.c_str(), "texture", 7) && item.second.size())
            {
                Msg("! font '%s': using variable '%s'", section, item.first.c_str());
                return item.second.c_str();
            }
    }
    Msg("! font '%s': no texture variable, using the letterica16 texture", section);
    if (xr_strcmp(section, "ui_font_letterica16_russian") != 0 && pSettings->section_exist("ui_font_letterica16_russian"))
        return GetFontTexName("ui_font_letterica16_russian");
    return pSettings->r_string(section, tex_names[def_idx]);
}

void CFontManager::InitializeFont(CGameFont*& F, LPCSTR section, u32 flags)
{
    LPCSTR font_tex_name = GetFontTexName(section);
    R_ASSERT(font_tex_name);

    LPCSTR sh_name = pSettings->r_string(section, "shader");
    if (!F)
        F = xr_new<CGameFont>(sh_name, font_tex_name, flags);
    else
        F->Initialize(sh_name, font_tex_name);

#ifdef DEBUG
    F->m_font_name = section;
#endif

    if (pSettings->line_exist(section, "size"))
    {
        const float sz = pSettings->r_float(section, "size");
        if (flags & CGameFont::fsDeviceIndependent)
            F->SetHeightI(sz);
        else
            F->SetHeight(sz);
    }
    if (pSettings->line_exist(section, "interval"))
        F->SetInterval(pSettings->r_fvector2(section, "interval"));
}

CFontManager::~CFontManager()
{
    extern ENGINE_API void (*g_ui_fonts_reload)();
    g_ui_fonts_reload = nullptr;
    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
        xr_delete(**it);
}

void CFontManager::Render()
{
    FONTS_VEC_IT it = m_all_fonts.begin();
    FONTS_VEC_IT it_e = m_all_fonts.end();
    for (; it != it_e; ++it)
        (**it)->OnRender();
}

void CFontManager::OnUIReset()
{
    InitializeFonts();
}
