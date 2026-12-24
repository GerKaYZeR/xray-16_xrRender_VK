#pragma once

#include "Common/Common.hpp"
#include "xrCore/xrCore.h"
#include "xrCore/_std_extensions.h"
#include "xrCore/xr_resource.h"

#include "xrCDB/xrCDB.h"

#include "Sound.h"

#if defined(XR_PLATFORM_ANDROID)
// Диагностика звука на Android (строки «Звук:»): без snd_log_all -- не больше 300 строк за запуск (раньше 10 тысяч).
XRSOUND_API extern int psSoundLogAll;
inline bool snd_diag_allowed()
{
    static unsigned n = 0;
    return psSoundLogAll || ++n <= 300;
}
#endif
