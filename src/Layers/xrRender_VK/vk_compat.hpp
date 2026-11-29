#pragma once

namespace xray::render::RENDER_NAMESPACE
{
// Регистрирует консольные переменные, которые игра ищет по имени
// и которые у GL/R4 регистрирует xrRender_initconsole().
void vk_compat_register_console();
} // namespace xray::render::RENDER_NAMESPACE
