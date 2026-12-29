#pragma once
#include "xrVideo_Decoder.h"
#include "xrMedia/xrMedia.h"

// Ролик через модуль xrMedia (ffmpeg): всё, чего не берёт видеоблок, -- webm, mkv, avi, bik, ролики внутри архивов.
class CVideoSoftware final : public CVideoDecoder
{
public:
    CVideoSoftware() { m_rewind_waits = false; }
    ~CVideoSoftware() override;

    bool Load(pcstr path, bool yuv_packed);
    static bool ProbeSize(pcstr path, u32& width, u32& height);

private:
    void Worker() override;

    const xr_media_api* m_api{};
    xr_media_video* m_video{};
    IReader* m_file{};
};
