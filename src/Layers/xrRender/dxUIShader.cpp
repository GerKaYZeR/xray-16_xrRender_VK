#include "stdafx.h"
#include "dxUIShader.h"

namespace xray::render::RENDER_NAMESPACE
{
void dxUIShader::Copy(IUIShader& _in) { *this = *((dxUIShader*)&_in); }
void dxUIShader::create(LPCSTR sh, LPCSTR tex)
{
    m_create_sh = sh;
    m_create_tex = tex;
    hShader.create(sh, tex);
}

void dxUIShader::destroy()
{
    m_create_sh = nullptr;
    m_create_tex = nullptr;
    hShader.destroy();
}

bool dxUIShader::inited()
{
    // Пустой шейдер у элемента, которому его создавали, -- не повод оставлять интерфейс без текстур до конца
    // сессии: пробуем создать заново, но не чаще раза в 30 кадров.
    if (!hShader && m_create_sh.size() && Device.dwFrame - m_revive_frame >= 30)
    {
        m_revive_frame = Device.dwFrame;
        hShader.create(m_create_sh.c_str(), m_create_tex.size() ? m_create_tex.c_str() : nullptr);
        static u32 reported = 0;
        if (reported++ < 5)
            Msg("~ UI: пустой шейдер [%s] текстуры [%s] пересоздан: %s", m_create_sh.c_str(), m_create_tex.c_str(),
                hShader ? "да" : "нет");
    }
    return hShader;
}

bool dxUIShader::operator==(const IUIShader& other) const
{
    return hShader == static_cast<const dxUIShader&>(other).hShader;
}

CTexture* dxUIShader::GetBaseTexture() const
{
    if (!hShader)
        return nullptr;

    const SPass& pass = *hShader->E[0]->passes[0];
    if (!pass.T)
        return nullptr;

    const STextureList& textures = *pass.T;
    if (textures.empty())
        return nullptr;

    const R_constant* sbase = pass.constants->get(baseTexture)._get();
    const size_t index = sbase ? size_t(sbase->samp.index) : 0;

    // NOTE: the sampler index comes from the compiled shader and is not
    // guaranteed to fall inside this pass's texture list -- a texture that
    // failed to load leaves the list shorter than the shader expects. Reading
    // past the end yields a garbage pointer that only faults later, deep
    // inside CTexture, which is a needlessly obscure way to learn that a
    // texture is missing.
    if (index >= textures.size())
        return nullptr;

    return textures[index].second._get();
}

xrImTextureData dxUIShader::GetImGuiTextureId()
{
    const auto texture = GetBaseTexture();
    if (!texture)
        return {};

    return
    {
        texture->GetImTextureID(),
        {
            (float)texture->get_Width(),
            (float)texture->get_Height()
        }
    };
}

bool dxUIShader::GetBaseTextureResolution(Fvector2& res)
{
    const auto texture = GetBaseTexture();
    if (!texture)
    {
        res = {};
        return false;
    }

#if defined(XR_PLATFORM_ANDROID)
    // Ленивая загрузка текстур: пока атлас не загружен, его размер равен нулю, а статик интерфейса считает по нему
    // текстурные координаты и запоминает их -- рамка и кнопки окна приветствия в ЧН не рисовались (иногда, зависело от
    // того, успел ли что-то загрузить атлас ui_common раньше). Загружаем текстуру сейчас (25.10).
    if (!texture->flags.bLoaded && !texture->flags.bUser)
        texture->Load();
#endif

    res = { float(texture->get_Width()), float(texture->get_Height()) };
    return true;
}
} // namespace xray::render::RENDER_NAMESPACE
