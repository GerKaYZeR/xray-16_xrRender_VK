#include "stdafx.h"
#include "vk_render.hpp"
#include "vk_stubs.hpp"
#include "vk_texture.hpp"

namespace xray::render::RENDER_NAMESPACE
{
void CVulkanUIRender::SetShader(IUIShader& shader)
{
    // Единственная реализация IUIShader у нас - CVulkanUIShader.
    auto& vkShader = static_cast<CVulkanUIShader&>(shader);
    m_currentSet = vk_texture_get(RImplementation.ctx, vkShader.TextureName());
}

void CVulkanUIRender::StartPrimitive(u32 iMaxVerts, ePrimitiveType primType, ePointType pointType)
{
    m_verts.clear();
    m_verts.reserve(iMaxVerts);
    m_primType = primType;
    m_pointType = pointType;
}

void CVulkanUIRender::PushPoint(float x, float y, float z, u32 C, float u, float v)
{
    m_verts.push_back({x, y, z, C, u, v});
}

void CVulkanUIRender::FlushPrimitive()
{
    // ДИАГНОСТИКА: считаем, что происходит с вызовами интерфейса, и печатаем раз в 1000 вызовов.
    static u32 s_total = 0, s_drawn = 0, s_skipPoint = 0, s_skipType = 0, s_drawFail = 0;
    if (++s_total % 1000 == 0)
    {
        Msg("[xRender-VK] UI stats: flushes=%u drawn=%u skipped(not TL or empty)=%u skipped(prim type)=%u "
            "draw failed=%u",
            s_total, s_drawn, s_skipPoint, s_skipType, s_drawFail);
    }

    // Точки в мировых координатах (pttLIT) и линии пока не рисуем.
    if (m_pointType != pttTL || m_verts.empty())
    {
        ++s_skipPoint;
        m_verts.clear();
        return;
    }

    VkDeviceContext& ctx = RImplementation.ctx;
    VkDescriptorSet set = m_currentSet ? m_currentSet : vk_texture_get(ctx, nullptr);

    if (m_primType == ptTriList)
    {
        if (vk_ui_draw(ctx, m_verts.data(), static_cast<uint32_t>(m_verts.size() / 3 * 3), set))
            ++s_drawn;
        else
            ++s_drawFail;
    }
    else if (m_primType == ptTriStrip)
    {
        // Превращаем полосу треугольников в обычный список.
        m_list.clear();
        for (size_t i = 2; i < m_verts.size(); ++i)
        {
            if (i & 1)
            {
                m_list.push_back(m_verts[i - 1]);
                m_list.push_back(m_verts[i - 2]);
            }
            else
            {
                m_list.push_back(m_verts[i - 2]);
                m_list.push_back(m_verts[i - 1]);
            }
            m_list.push_back(m_verts[i]);
        }
        if (vk_ui_draw(ctx, m_list.data(), static_cast<uint32_t>(m_list.size()), set))
            ++s_drawn;
        else
            ++s_drawFail;
    }
    else
    {
        ++s_skipType;
    }

    m_verts.clear();
}

// Интерфейс задаёт прямоугольники в пикселях текстуры и делит их на этот размер,
// чтобы получить координаты текстуры (UV). С размером 1x1 UV выходили далеко за 0..1.
bool CVulkanUIShader::GetBaseTextureResolution(Fvector2& res)
{
    uint32_t w = 1, h = 1;
    VkDescriptorSet set = vk_texture_get(RImplementation.ctx, m_tex.c_str(), &w, &h);
    if (set == VK_NULL_HANDLE)
        return false; // рендерер ещё не готов
    res.set(static_cast<float>(w), static_cast<float>(h));
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
