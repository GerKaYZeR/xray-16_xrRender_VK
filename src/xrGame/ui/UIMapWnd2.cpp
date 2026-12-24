#include "StdAfx.h"
#include "UIMapWnd.h"
#include "UIMap.h"
#include "UIXmlInit.h"
#include "xrUICore/Buttons/UI3tButton.h"
#include "UIHelper.h"
#include "UITaskWnd.h"

void CUIMapWnd::init_xml_nav(CUIXml& xml, pcstr start_from, bool critical)
{
    m_btn_nav_parent = UIHelper::CreateStatic(xml, "btn_nav_parent", this, critical);

    if (m_btn_nav_parent)
    {
        VERIFY(hint_wnd);
        for (u8 i = 0; i < max_btn_nav; ++i)
        {
            string64 buf;
            xr_sprintf(buf, "btn_nav_parent:btn_nav_%d", i);

            m_btn_nav[i] = UIHelper::Create3tButton(xml, buf, m_btn_nav_parent);
            Register(m_btn_nav[i]);
            //.		m_btn_nav[i]->set_hint_wnd( hint_wnd );
        }
    }
    else // Shadow of Chernobyl
    {
        string512 pth;
        strconcat(pth, start_from, ":main_wnd:map_header_frame_line:tool_bar");

        string512 temp;
        m_btn_nav[btn_zoom_reset] = UIHelper::Create3tButton(xml, strconcat(temp, pth, ":global_map_btn"), m_UIMainMapHeader, false);
        m_btn_nav[btn_actor]      = UIHelper::Create3tButton(xml, strconcat(temp, pth, ":actor_btn"     ), m_UIMainMapHeader, false);
        m_btn_nav[btn_zoom_more]  = UIHelper::Create3tButton(xml, strconcat(temp, pth, ":zoom_in_btn"   ), m_UIMainMapHeader, false);
        m_btn_nav[btn_zoom_less]  = UIHelper::Create3tButton(xml, strconcat(temp, pth, ":zoom_out_btn"  ), m_UIMainMapHeader, false);
    }

#if defined(XR_PLATFORM_ANDROID)
    // Панель управления картой -- вдвое крупнее.
    //
    // Nine buttons in the corner of the map, each the size of a mouse
    // pointer's idea of a button. Scaling the panel and everything in it keeps
    // their arrangement exactly as drawn, and the panel is re-anchored by its
    // lower-right corner so it stays in the corner it was placed in.
    if (m_btn_nav_parent)
    {
        constexpr float k = 1.2f;
        const Fvector2 sz = m_btn_nav_parent->GetWndSize();
        const Fvector2 pos = m_btn_nav_parent->GetWndPos();

        m_btn_nav_parent->SetWndSize(Fvector2().set(sz.x * k, sz.y * k));
        m_btn_nav_parent->SetWndPos(
            Fvector2().set(pos.x - sz.x * (k - 1.f), pos.y - sz.y * (k - 1.f)));

        for (u8 i = 0; i < max_btn_nav; ++i)
        {
            if (!m_btn_nav[i])
                continue;
            const Fvector2 p = m_btn_nav[i]->GetWndPos();
            const Fvector2 s2 = m_btn_nav[i]->GetWndSize();
            m_btn_nav[i]->SetWndPos(Fvector2().set(p.x * k, p.y * k));
            // Через SetWidth и SetHeight, а не SetWndSize.
            //
            // A three-texture button keeps its background in a child window,
            // and only these two carry the new size through to it. SetWndSize
            // resizes the button alone -- which is why the zone grew and the
            // picture stayed as it was.
            m_btn_nav[i]->SetWidth(s2.x * k);
            m_btn_nav[i]->SetHeight(s2.y * k);
            m_btn_nav[i]->SetStretchTexture(true);
        }
    }
#endif

    AddCallback(m_btn_nav[btn_legend], BUTTON_DOWN, CUIWndCallback::void_function(this, &CUIMapWnd::OnBtnLegend_Push));
    //	AddCallback( m_btn_nav[btn_up]->WindowName(),			BUTTON_DOWN, CUIWndCallback::void_function( this,
    //&CUIMapWnd::OnBtnUp_Push		) );
    AddCallback(
        m_btn_nav[btn_zoom_more], BUTTON_DOWN, CUIWndCallback::void_function(this, &CUIMapWnd::OnBtnZoomMore_Push));

    //	AddCallback( m_btn_nav[btn_left]->WindowName(),			BUTTON_DOWN, CUIWndCallback::void_function( this,
    //&CUIMapWnd::OnBtnLeft_Push	) );
    AddCallback(m_btn_nav[btn_actor], BUTTON_DOWN, CUIWndCallback::void_function(this, &CUIMapWnd::OnBtnActor_Push));
    //	AddCallback( m_btn_nav[btn_right]->WindowName(),		BUTTON_DOWN, CUIWndCallback::void_function( this,
    //&CUIMapWnd::OnBtnRight_Push	) );

    AddCallback(
        m_btn_nav[btn_zoom_less], BUTTON_DOWN, CUIWndCallback::void_function(this, &CUIMapWnd::OnBtnZoomLess_Push));
    //	AddCallback( m_btn_nav[btn_down]->WindowName(),			BUTTON_DOWN, CUIWndCallback::void_function( this,
    //&CUIMapWnd::OnBtnDown_Push	) );
    AddCallback(
        m_btn_nav[btn_zoom_reset], BUTTON_DOWN, CUIWndCallback::void_function(this, &CUIMapWnd::OnBtnZoomReset_Push));
}

void CUIMapWnd::UpdateNav()
{
    if (Device.dwTimeGlobal - m_nav_timing < 10)
    {
        return;
    }
    m_nav_timing = Device.dwTimeGlobal;

    if (m_btn_nav[btn_up] && m_btn_nav[btn_up]->CursorOverWindow() &&
        m_btn_nav[btn_up]->GetButtonState() == CUIButton::BUTTON_PUSHED)
    {
        MoveMap(Fvector2().set(0.0f, m_map_move_step));
    }
    else if (m_btn_nav[btn_left] && m_btn_nav[btn_left]->CursorOverWindow() &&
        m_btn_nav[btn_left]->GetButtonState() == CUIButton::BUTTON_PUSHED)
    {
        MoveMap(Fvector2().set(m_map_move_step, 0.0f));
    }
    else if (m_btn_nav[btn_right] && m_btn_nav[btn_right]->CursorOverWindow() &&
        m_btn_nav[btn_right]->GetButtonState() == CUIButton::BUTTON_PUSHED)
    {
        MoveMap(Fvector2().set(-m_map_move_step, 0.0f));
    }
    else if (m_btn_nav[btn_down] && m_btn_nav[btn_down]->CursorOverWindow() &&
        m_btn_nav[btn_down]->GetButtonState() == CUIButton::BUTTON_PUSHED)
    {
        MoveMap(Fvector2().set(0.0f, -m_map_move_step));
    }
}

void CUIMapWnd::OnBtnLegend_Push(CUIWindow*, void*)
{
    CUITaskWnd* parent_wnd = smart_cast<CUITaskWnd*>(m_pParentWnd);
    if (parent_wnd)
    {
        parent_wnd->Switch_ShowMapLegend();
    }
}
// void CUIMapWnd::OnBtnUp_Push(   CUIWindow*, void*) { MoveMap( Fvector2().set( 0.0f, m_map_move_step ) ); }
// void CUIMapWnd::OnBtnLeft_Push( CUIWindow*, void*) { MoveMap( Fvector2().set( m_map_move_step, 0.0f ) ); }
// void CUIMapWnd::OnBtnRight_Push(CUIWindow*, void*) { MoveMap( Fvector2().set( -m_map_move_step, 0.0f ) ); }
// void CUIMapWnd::OnBtnDown_Push( CUIWindow*, void*) { MoveMap( Fvector2().set( 0.0f, -m_map_move_step ) ); }

void CUIMapWnd::OnBtnZoomMore_Push(CUIWindow*, void*) { ViewZoomIn(); }
void CUIMapWnd::OnBtnActor_Push(CUIWindow*, void*) { ViewActor(); }
void CUIMapWnd::OnBtnZoomLess_Push(CUIWindow*, void*) { ViewZoomOut(); }
void CUIMapWnd::OnBtnZoomReset_Push(CUIWindow*, void*) { ViewGlobalMap(); }
