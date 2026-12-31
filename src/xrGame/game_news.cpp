///////////////////////////////////////////////////////////////
// game_news.cpp
// реестр новостей: новости симуляции + сюжетные
///////////////////////////////////////////////////////////////

#include "StdAfx.h"
#include "game_news.h"
#include "Common/object_broker.h"

#include "ai_space.h"
#include "alife_simulator.h"
#include "alife_object_registry.h"
#include "xrAICore/Navigation/game_graph.h"

#include "date_time.h"
#include "xrUICore/Static/UIStatic.h"
#include "xrServer_Objects_ALife_Monsters.h"

#include "specific_character.h"

void GAME_NEWS_DATA::save(IWriter& stream)
{
    save_data(m_type, stream);
    save_data(news_caption, stream);
    save_data(news_text, stream);
    save_data(receive_time, stream);
    save_data(texture_name, stream);
    //	save_data(tex_rect,		stream);
}

void GAME_NEWS_DATA::load(IReader& stream)
{
    load_data(m_type, stream);
    load_data(news_caption, stream);
    load_data(news_text, stream);
    load_data(receive_time, stream);
    load_data(texture_name, stream);
    //	load_data(tex_rect,		stream);
}

void GAME_NEWS_DATA::set_texture(pcstr name, const Frect& rect)
{
    texture_name = name;
    if (rect.x2 <= 0.f || rect.y2 <= 0.f)
        return;
    string_path full;
    xr_sprintf(full, "%s|%d,%d,%d,%d", name, iFloor(rect.x1), iFloor(rect.y1), iFloor(rect.x2), iFloor(rect.y2));
    texture_name = full;
}

void GAME_NEWS_DATA::init_icon(CUIStatic& icon) const
{
    string_path name;
    xr_strcpy(name, texture_name.c_str());
    pstr tail = strchr(name, '|');
    int x, y, w, h;
    const bool part = tail && sscanf(tail + 1, "%d,%d,%d,%d", &x, &y, &w, &h) == 4;
    if (tail)
        *tail = 0;
    icon.InitTexture(name);
    if (part)
        icon.SetTextureRect(Frect().set(float(x), float(y), float(x + w), float(y + h)));
}

/*
LPCSTR GAME_NEWS_DATA::SingleLineText()
{
    if( xr_strlen(full_news_text.c_str()) )
        return full_news_text.c_str();
    string128	time = "";

    // Calc current time
    u32 years, months, days, hours, minutes, seconds, milliseconds;
    split_time		(receive_time, years, months, days, hours, minutes, seconds, milliseconds);
//#pragma todo("Satan->Satan : insert carry-over")
    //xr_sprintf(time, "%02i:%02i \\n", hours, minutes);
    xr_sprintf		(time, "%02i:%02i, ", hours, minutes);
//	strconcat	(result, locationName, time, newsPhrase);

    full_news_text			= time;
//	full_news_text			+= "%c[255,189,189,224] ";
    full_news_text			+= news_caption.c_str();
    full_news_text			+= " ";
//	full_news_text			+= " %c[default]";
    full_news_text			+= news_text.c_str();

    return full_news_text.c_str();
}
*/
