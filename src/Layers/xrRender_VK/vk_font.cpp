#include "stdafx.h"
#include "vk_render.hpp"
#include "vk_stubs.hpp"
#include "vk_texture.hpp"
#include "xrEngine/GameFont.h"
#include <vector>

extern ENGINE_API Fvector2 g_current_font_scale;

namespace xray::render::RENDER_NAMESPACE
{
void CVulkanFontRender::OnRender(CGameFont& owner)
{
    if (owner.strings.empty())
        return;

    VkDeviceContext& ctx = RImplementation.ctx;

    uint32_t texW = 1, texH = 1;
    VkDescriptorSet set = vk_texture_get(ctx, m_tex.c_str(), &texW, &texH);
    if (set == VK_NULL_HANDLE)
        return;

    // Размер текстуры шрифта нужен, чтобы перевести координаты букв в UV (так делают и другие рендереры).
    if (!(owner.uFlags & CGameFont::fsValid) && texW > 1)
    {
        owner.vTS.set(static_cast<int>(texW), static_cast<int>(texH));
        owner.fTCHeight = owner.fHeight / float(owner.vTS.y);
        owner.uFlags |= CGameFont::fsValid;
    }
    if (!(owner.uFlags & CGameFont::fsValid))
    {
        static bool s_warned = false;
        if (!s_warned)
        {
            Msg("[xRender-VK] font texture '%s' is not available, text is skipped", m_tex.c_str());
            s_warned = true;
        }
        return;
    }

    std::vector<VkUiVertex> tris; // треугольники: по 6 вершин на букву
    tris.reserve(2048);

    auto flush = [&]() {
        if (!tris.empty())
        {
            vk_ui_draw(ctx, tris.data(), static_cast<uint32_t>(tris.size()), set);
            tris.clear();
        }
    };

    // Многобайтовые шрифты (азиатские языки) и вставки клавиш ($$ACTION$$) пока не поддерживаются.
    for (auto& PS : owner.strings)
    {
        const size_t len = xr_strlen(PS.string);
        if (!len)
            continue;

        float X = float(iFloor(PS.x));
        const float Y = float(iFloor(PS.y));
        const float S = PS.height * g_current_font_scale.y;
        const float Y2 = Y + S;

        float fSize = 0;
        if (PS.align)
            fSize = owner.SizeOf_(PS.string);

        switch (PS.align)
        {
        case CGameFont::alCenter: X -= (iFloor(fSize * 0.5f)) * g_current_font_scale.x; break;
        case CGameFont::alRight: X -= iFloor(fSize); break;
        default: break;
        }

        const u32 clr = PS.c;
        u32 clr2 = clr;
        if (owner.uFlags & CGameFont::fsGradient)
        {
            const u32 r = color_get_R(clr) / 2;
            const u32 g = color_get_G(clr) / 2;
            const u32 b = color_get_B(clr) / 2;
            const u32 a = color_get_A(clr);
            clr2 = color_rgba(r, g, b, a);
        }

        for (size_t j = 0; j < len; ++j)
        {
            const Fvector l = owner.GetCharTC(static_cast<u16>(static_cast<u8>(PS.string[j])));
            const float scw = l.z * g_current_font_scale.x;

            if (!fis_zero(l.z))
            {
                const float fTCWidth = l.z / owner.vTS.x;
                const float tu = l.x / owner.vTS.x;
                const float tv = l.y / owner.vTS.y;

                const VkUiVertex bl{X, Y2, 0.f, clr2, tu, tv + owner.fTCHeight};
                const VkUiVertex tl{X, Y, 0.f, clr, tu, tv};
                const VkUiVertex br{X + scw, Y2, 0.f, clr2, tu + fTCWidth, tv + owner.fTCHeight};
                const VkUiVertex tr{X + scw, Y, 0.f, clr, tu + fTCWidth, tv};

                tris.push_back(bl);
                tris.push_back(tl);
                tris.push_back(br);
                tris.push_back(br);
                tris.push_back(tl);
                tris.push_back(tr);
            }
            X += scw * owner.vInterval.x;
        }

        if (tris.size() > 30000)
            flush();
    }
    flush();
}
} // namespace xray::render::RENDER_NAMESPACE
