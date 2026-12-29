#pragma once

#include "xrMedia/xrMedia.h"

class IReader;

namespace XRay
{
// Модуль libxrMedia (ffmpeg): видео и звук, которых движок сам не разбирает. Загружается при первом обращении.
// nullptr -- модуля в поставке нет, это не ошибка.
XRCORE_API const xr_media_api* MediaModule();

// Файл движка -- глазами модуля. Файл закрывает тот, кто его открыл, и после закрытия ролика или звука.
XRCORE_API xr_media_io MediaReader(IReader* file);
} // namespace XRay
