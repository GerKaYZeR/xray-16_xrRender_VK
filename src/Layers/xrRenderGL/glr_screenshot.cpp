#include "stdafx.h"

//#include "xr_effgamma.h"
#include "xrCore/Media/Image.hpp"
#include "xrEngine/xrImage_Resampler.h"
#include "glr_screenshot.h"

#include <gli/gli.hpp>

namespace xray::render::RENDER_NAMESPACE
{
using namespace XRay::Media;

#define GAMESAVE_SIZE 128

#define SM_FOR_SEND_WIDTH 640
#define SM_FOR_SEND_HEIGHT 480

// Имя файла и признак заказа. Снимок для сохранения делается на кадр позже,
// чем его просят, поэтому имя приходится подержать.
static string_path s_gamesave_name{};
static bool s_gamesave_pending = false;

// XXX: Provide full implementation
void CRender::Screenshot(ScreenshotMode mode /*= SM_NORMAL*/, pcstr name /*= nullptr*/)
{
    switch (mode)
    {
    case SM_NORMAL:
    {
        pcstr extension = "jpg";

        string64 time;
        string_path buf;
        xr_sprintf(buf, sizeof(buf), "ss_%s_%s_(%s).%s", Core.UserName, timestamp(time),
            g_pGameLevel ? g_pGameLevel->name().c_str() : "mainmenu", extension);

        IWriter* fs = FS.w_open("$screenshots$", buf);
        R_ASSERT(fs);

        xr_vector<u8> pixels;
        pixels.resize(Device.dwWidth * Device.dwHeight * 3);

        glReadPixels(0, 0, Device.dwWidth, Device.dwHeight, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());

        Image img{ Device.dwWidth, Device.dwHeight, pixels.data(), ImageDataFormat::RGB8 };
        if (!img.SaveJPEG(*fs, 100, true))
            Log("! Failed to make a screenshot.");

        FS.w_close(fs);
        break;
    }

    case SM_FOR_GAMESAVE:
        // Снимаем не здесь, а в конце кадра, см. ScreenshotCaptureGameSave().
        xr_strcpy(s_gamesave_name, name ? name : "");
        s_gamesave_pending = s_gamesave_name[0] != 0;
        break;

    default:
        VERIFY(!"CRender::Screenshot. This screenshot type is not supported for OGL.");
    }
}
void ScreenshotCaptureGameSave()
{
    if (!s_gamesave_pending)
        return;
    s_gamesave_pending = false;

    const u32 w = Device.dwWidth;
    const u32 h = Device.dwHeight;
    if (!w || !h)
        return;

    // Читаем весь кадр и уменьшаем его качественным фильтром. Уменьшать
    // средствами видеочипа было бы дешевле, но двадцатикратное сжатие одним
    // билинейным проходом даёт кашу вместо картинки, а снимок делается раз в
    // сохранение -- лишние сто миллисекунд тут не видны.
    xr_vector<u32> full(size_t(w) * size_t(h));
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, full.data());

    xr_vector<u32> small(size_t(GAMESAVE_SIZE) * size_t(GAMESAVE_SIZE));
    imf_Process(small.data(), GAMESAVE_SIZE, GAMESAVE_SIZE, full.data(), w, h, imf_lanczos3);

    // OpenGL отдаёт строки снизу вверх, DDS хранит сверху вниз. И альфа: в
    // цели кадра она произвольная, а картинку предпросмотра рисуют
    // непрозрачной.
    gli::texture2d texture(gli::FORMAT_RGBA8_UNORM_PACK8,
        gli::texture2d::extent_type(GAMESAVE_SIZE, GAMESAVE_SIZE), 1);
    u32* dst = static_cast<u32*>(texture.data());
    for (u32 y = 0; y < GAMESAVE_SIZE; ++y)
    {
        const u32* src = &small[size_t(GAMESAVE_SIZE - 1 - y) * GAMESAVE_SIZE];
        u32* row = dst + size_t(y) * GAMESAVE_SIZE;
        for (u32 x = 0; x < GAMESAVE_SIZE; ++x)
            row[x] = src[x] | 0xff000000;
    }

    std::vector<char> memory;
    if (!gli::save_dds(texture, memory) || memory.empty())
    {
        Log("! Не удалось собрать снимок для сохранения");
        return;
    }

    if (IWriter* fs = FS.w_open(s_gamesave_name))
    {
        fs->w(memory.data(), u32(memory.size()));
        FS.w_close(fs);
    }
    else
        Msg("! Не удалось записать снимок сохранения: %s", s_gamesave_name);
}
} // namespace xray::render::RENDER_NAMESPACE
