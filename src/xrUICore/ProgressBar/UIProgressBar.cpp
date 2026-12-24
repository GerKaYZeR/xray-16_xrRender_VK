#include "pch.hpp"
#include "UIProgressBar.h"

#include "xrEngine/editor_helper.h"

CUIProgressBar::CUIProgressBar()
    : CUIWindow("CUIProgressBar"), m_UIProgressItem("Progress"), m_UIBackgroundItem("Background")
{
    Enable(false);

    AttachChild(&m_UIBackgroundItem);
    AttachChild(&m_UIProgressItem);
}

void CUIProgressBar::InitProgressBar(Fvector2 pos, Fvector2 size, EOrientMode mode)
{
    m_orient_mode = mode;
    SetWndPos(pos);
    SetWndSize(size);
    UpdateProgressBar();
}

void CUIProgressBar::UpdateProgressBar()
{
    if (fsimilar(m_MaxPos, m_MinPos))
        m_MaxPos += EPS;

    float progressbar_unit = 1 / (m_MaxPos - m_MinPos);

    float fCurrentLength = m_ProgressPos.x * progressbar_unit;

    switch (m_orient_mode)
    {
    case om_horz:
    case om_back:
    case om_fromcenter:
    case om_tocenter:
        m_CurrentLength = GetWidth() * fCurrentLength;
        break;
    case om_vert:
    case om_down:
    case om_vfromcenter:
        m_CurrentLength = GetHeight() * fCurrentLength;
        break;
    default:
        m_CurrentLength = 0.0f;
    }

    if (m_bUseColor)
    {
        if (m_bUseGradient)
        {
            Fcolor curr;
            if (m_bUseMiddleColor)
                curr.lerp(m_minColor, m_middleColor, m_maxColor, fCurrentLength);
            else
                curr.lerp(m_minColor, m_maxColor, fCurrentLength);
            m_UIProgressItem.SetTextureColor(curr.get());
        }
        else
            m_UIProgressItem.SetTextureColor(m_maxColor.get());
    }
}

void CUIProgressBar::SetProgressPos(float pos)
{
    m_ProgressPos.y = pos;
    clamp(m_ProgressPos.y, m_MinPos, m_MaxPos);
    UpdateProgressBar();
}

void CUIProgressBar::ForceSetProgressPos(float pos)
{
    clamp(pos, m_MinPos, m_MaxPos);
    m_ProgressPos = { pos, pos };
    UpdateProgressBar();
}

float _sign(const float& v) { return (v > 0.0f) ? +1.0f : -1.0f; }
void CUIProgressBar::Update()
{
    inherited::Update();
    if (!fsimilar(m_ProgressPos.x, m_ProgressPos.y))
    {
        if (fsimilar(m_MaxPos, m_MinPos))
            m_MaxPos += EPS; // hack ^(
        float _diff = m_ProgressPos.y - m_ProgressPos.x;

        float _length = (m_MaxPos - m_MinPos);
        float _val = _length * (1.0f - m_inertion) * Device.fTimeDelta / Device.time_factor();

        _val = _min(_abs(_val), _abs(_diff));
        _val *= _sign(_diff);
        m_ProgressPos.x += _val;
        UpdateProgressBar();
    }
}

void CUIProgressBar::Draw()
{
    Frect rect;
    GetAbsoluteRect(rect);

    if (IsShownBackground())
    {
        UI().PushScissor(rect);
        m_UIBackgroundItem.Draw();
        UI().PopScissor();
    }

    Frect progress_rect;

    switch (m_orient_mode)
    {
    case om_horz: progress_rect.set(0, 0, m_CurrentLength, GetHeight()); break;
    case om_vert: progress_rect.set(0, GetHeight() - m_CurrentLength, GetWidth(), GetHeight()); break;
    case om_back: progress_rect.set(GetWidth() - m_CurrentLength * 1.01f, 0, GetWidth(), GetHeight()); break;
    case om_down: progress_rect.set(0, 0, GetWidth(), m_CurrentLength); break;
    case om_fromcenter:
    {
        const float center = GetWidth() / 2.f;
        progress_rect.set(center - m_CurrentLength, 0, center + m_CurrentLength, GetHeight());
        break;
    }
    case om_vfromcenter:
    {
        const float center = GetHeight() / 2.f;
        progress_rect.set(0, center - m_CurrentLength, GetWidth(), center + m_CurrentLength);
        break;
    }
    case om_tocenter:
    {
        // Полоса загрузки Clear Sky. В оригинале она не выезжает резким краем,
        // а проявляется: чем дальше загрузка, тем плотнее картинка, и край
        // размыт полосой убывающей прозрачности. Левая половина растёт от
        // левого края, правая -- от правого; сходятся в середине.
        const float width = GetWidth();
        const float frac = width > 0.f ? m_CurrentLength / width : 0.f;
        const float base_alpha = std::clamp(0.10f + 0.90f * frac, 0.f, 1.f);
        const float half = m_CurrentLength / 2.f;
        const Fvector2 pos = m_UIProgressItem.GetWndPos();
        const auto slice = [&](float x0, float x1, float alpha)
        {
            if (x1 <= x0 || alpha <= 0.f)
                return;
            Frect r;
            r.set(x0, 0, x1, GetHeight());
            r.add(rect.left + pos.x, rect.top + pos.y);
            m_UIProgressItem.SetTextureColor(color_rgba(255, 255, 255, u32(255.f * alpha)));
            UI().PushScissor(r);
            m_UIProgressItem.Draw();
            UI().PopScissor();
        };
        if (half > 0.f)
        {
            slice(0.f, half, base_alpha);
            slice(width - half, width, base_alpha);
            // Мягкий край: несколько полос, прозрачность к фронту убывает.
            constexpr int steps = 8;
            const float feather = width * 0.06f;
            for (int i = 0; i < steps; ++i)
            {
                const float x0 = half + feather * float(i) / steps;
                const float x1 = std::min(half + feather * float(i + 1) / steps, width * 0.5f);
                const float alpha = base_alpha * (1.f - (float(i) + 0.5f) / steps);
                slice(x0, x1, alpha);
                slice(width - x1, width - x0, alpha);
            }
        }
        m_UIProgressItem.SetTextureColor(color_rgba(255, 255, 255, 255));
        return;
    }
    default: NODEFAULT; break;
    }

    if (m_CurrentLength > 0)
    {
        Fvector2 pos = m_UIProgressItem.GetWndPos();
        progress_rect.add(rect.left + pos.x, rect.top + pos.y);

        UI().PushScissor(progress_rect);
        m_UIProgressItem.Draw();
        UI().PopScissor();
    }
}

void CUIProgressBar::FillDebugInfo()
{
#ifndef MASTER_GOLD
    CUIWindow::FillDebugInfo();

    if (!ImGui::CollapsingHeader(CUIProgressBar::GetDebugType()))
        return;

    ImGui::DragFloat2("Position (current vs destination)", reinterpret_cast<float*>(&m_ProgressPos));
    ImGui::DragFloat("Current length", &m_CurrentLength);

    bool update{};
    update |= ImGui::DragFloat("Min position", &m_MinPos);
    update |= ImGui::DragFloat("Max position", &m_MaxPos);
    update |= ImGui::DragFloat("Inertion", &m_inertion);
    ImGui::Separator();

    constexpr pcstr styles[om_count] =
    {
        "Horizontal (left to right)",
        "Vertical (bottom to top)",
        "Horizontal (right to left)",
        "Vertical (top to bottom)",
        "Horizontal (from center to sides)",
        "Vertical (from center to sides)",
        "Horizontal (from sides to center)",
    };
    update |= xray::imgui::Selector("Mode", m_orient_mode, styles, om_count);

    update |= ImGui::Button("Update");

    bool v = IsShownBackground();
    if (ImGui::Checkbox("Background", &v))
        ShowBackground(v);

    v = m_bUseColor;
    if (ImGui::Checkbox("Color", &v))
    {
        m_bUseColor = v;
        update |= true;
    }

    v = m_bUseMiddleColor;
    if (ImGui::Checkbox("Middle color", &v))
    {
        m_bUseMiddleColor = v;
        update |= true;
    }

    v = m_bUseGradient;
    if (ImGui::Checkbox("Gradient", &v))
    {
        m_bUseGradient = v;
        update |= true;
    }

    ImGui::Separator();

    update |= ImGui::ColorEdit4("Min color", reinterpret_cast<float*>(&m_minColor));
    update |= ImGui::ColorEdit4("Middle color", reinterpret_cast<float*>(&m_middleColor));
    update |= ImGui::ColorEdit4("Max color", reinterpret_cast<float*>(&m_maxColor));

    if (update)
        UpdateProgressBar();
#endif
}
