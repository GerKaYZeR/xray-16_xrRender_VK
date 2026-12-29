#include "stdafx.h"
#include "xrVideo_Software.h"
#include "xrCore/MediaModule.h"

namespace
{
xr_media_video* open_video(const xr_media_api* api, pcstr path, int threads, IReader*& file, xr_media_video_info& info)
{
    file = FS.r_open(path);
    if (!file)
        return nullptr;
    const xr_media_io io = XRay::MediaReader(file);
    string256 error{};
    xr_media_video* video = api->video_open(&io, threads, &info, error, sizeof(error));
    if (!video)
    {
        Msg("! Ролик %s: %s", path, error);
        FS.r_close(file);
    }
    return video;
}
} // namespace

CVideoSoftware::~CVideoSoftware()
{
    StopWorker();
    if (m_video)
        m_api->video_close(m_video);
    if (m_file)
        FS.r_close(m_file);
}

bool CVideoSoftware::ProbeSize(pcstr path, u32& width, u32& height)
{
    const xr_media_api* api = XRay::MediaModule();
    if (!api)
        return false;
    IReader* file;
    xr_media_video_info info{};
    xr_media_video* video = open_video(api, path, 1, file, info);
    if (!video)
        return false;
    api->video_close(video);
    FS.r_close(file);
    width = info.width;
    height = info.height;
    return true;
}

bool CVideoSoftware::Load(pcstr path, bool yuv_packed)
{
    m_api = XRay::MediaModule();
    if (!m_api)
        return false;

    // Игре тоже нужны ядра: больше четырёх потоков ролику не отдаём.
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 2, 1, 4);
    xr_media_video_info info{};
    m_video = open_video(m_api, path, threads, m_file, info);
    if (!m_video)
        return false;
    if (!info.duration_ms)
    {
        Msg("! Ролик %s: в файле нет длительности", path);
        return false;
    }

    m_yuv_packed = yuv_packed;
    m_width = info.width;
    m_height = info.height;
    m_duration_ms = info.duration_ms;
    Msg("* Ролик %s: %ux%u, %.1f с, декодер ffmpeg %s, потоков %d", path, m_width, m_height, m_duration_ms / 1000.f, info.codec, threads);
    StartWorker();
    return true;
}

void CVideoSoftware::Worker()
{
    bool ready = false; // раскодирован кадр на frame_ms, ещё не показан
    bool finished = false;
    s64 frame_ms = 0;
    u32 skipped = 0;

    for (;;)
    {
        u32 target;
        bool rewind;
        {
            std::unique_lock guard(m_lock);
            m_wake.wait(guard, [&]
            {
                return m_quit || m_rewind || (ready ? frame_ms <= s64(m_target) : !finished);
            });
            if (m_quit)
                return;
            target = m_target;
            rewind = m_rewind;
            m_rewind = false;
        }

        if (rewind)
        {
            finished = !m_api->video_rewind(m_video);
            ready = false;
            skipped = 0;
            continue;
        }
        if (!ready)
        {
            int64_t time = 0;
            ready = m_api->video_next(m_video, &time);
            finished = !ready;
            frame_ms = time;
            continue;
        }

        // Не успеваем -- перевод в точки пропускаем, но изредка кадр всё же показываем.
        if (s64(target) - frame_ms > 60 && skipped < 5)
        {
            ++skipped;
            ready = false;
            continue;
        }

        u32* pixels;
        u32 generation;
        const int slot = AcquireSlot(pixels, generation);
        if (slot < 0)
        {
            // Все слоты читает видеочип: ждём следующего кадра рендера.
            std::unique_lock guard(m_lock);
            m_wake.wait(guard, [&] { return m_quit || m_rewind || m_target != target; });
            continue;
        }
        const bool written = m_api->video_convert(m_video, m_yuv_packed ? XR_MEDIA_PIXELS_YUV : XR_MEDIA_PIXELS_BGRA, pixels);
        PublishSlot(slot, generation, written);
        ready = false;
        skipped = 0;
    }
}
