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
    // Точки в мировых координатах (pttLIT) и линии пока не рисуем.
    if (m_pointType != pttTL || m_verts.empty())
    {
        m_verts.clear();
        return;
    }

    VkDeviceContext& ctx = RImplementation.ctx;
    VkDescriptorSet set = m_currentSet ? m_currentSet : vk_texture_get(ctx, nullptr);

    if (m_primType == ptTriList)
    {
        vk_ui_draw(ctx, m_verts.data(), static_cast<uint32_t>(m_verts.size() / 3 * 3), set);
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
        vk_ui_draw(ctx, m_list.data(), static_cast<uint32_t>(m_list.size()), set);
    }

    m_verts.clear();
}
} // namespace xray::render::RENDER_NAMESPACE
