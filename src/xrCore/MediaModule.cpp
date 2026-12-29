#include "stdafx.h"
#include "MediaModule.h"
#include "ModuleLookup.hpp"

namespace XRay
{
const xr_media_api* MediaModule()
{
    static const xr_media_api* const api = []() -> const xr_media_api*
    {
        // Не выгружается: звуки закрываются и на самом выходе из игры.
        static ModuleHandle module("libxrMedia", true);
        if (!module.IsLoaded())
        {
            Msg("~ Модуля xrMedia нет: играются только ogg, ogm и аппаратные ролики");
            return nullptr;
        }
        const auto get_api = reinterpret_cast<xr_media_get_api_fn>(module.GetProcAddress("xr_media_get_api"));
        const xr_media_api* found = get_api ? get_api(XR_MEDIA_API_VERSION) : nullptr;
        if (found)
            Msg("* xrMedia: %s", found->description);
        else
            Msg("! xrMedia: библиотека другой версии, не используется");
        return found;
    }();
    return api;
}

xr_media_io MediaReader(IReader* file)
{
    xr_media_io io{};
    io.user = file;
    io.size = file->length();
    io.read = [](void* user, void* dest, int32_t size) -> int32_t
    {
        auto* reader = static_cast<IReader*>(user);
        const auto left = s64(reader->length()) - s64(reader->tell());
        const s32 count = s32(std::min<s64>(size, left));
        if (count <= 0)
            return 0;
        reader->r(dest, count);
        return count;
    };
    io.tell = [](void* user) -> int64_t { return static_cast<IReader*>(user)->tell(); };
    io.seek = [](void* user, int64_t position) { static_cast<IReader*>(user)->seek(int(position)); };
    return io;
}
} // namespace XRay
