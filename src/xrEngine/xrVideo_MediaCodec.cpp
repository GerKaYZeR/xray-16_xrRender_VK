#include "stdafx.h"
#include "xrVideo_MediaCodec.h"

#if defined(XR_PLATFORM_ANDROID)
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <arm_neon.h>
#include <fcntl.h>
#include <unistd.h>

namespace
{
// Форматы выхода декодера (MediaCodecInfo.CodecCapabilities).
constexpr int COLOR_FormatYUV420Planar = 19;
constexpr int COLOR_FormatYUV420PackedPlanar = 20;

int32_t format_int(AMediaFormat* format, pcstr key, int32_t fallback)
{
    int32_t value;
    return AMediaFormat_getInt32(format, key, &value) ? value : fallback;
}

// Строка из 16 точек: яркость -- по точке, цветность -- одна на пару точек.
//
// Если цвет переводит шейдер yuv2rgb, отдаём Y, U, V как есть -- в каналах R, G,
// B, как CTheoraSurface. Иначе переводим сами, по BT.601 в телевизионном
// диапазоне: той же матрицей, что у шейдера, и ролики закодированы под неё.
template <bool packed>
void convert_row(const u8* y, const u8* u, const u8* v, u32 uv_step, u32* dst, u32 width)
{
    u8* out = reinterpret_cast<u8*>(dst);
    u32 x = 0;
    if (uv_step == 2)
    {
        const uint8x8_t alpha = vdup_n_u8(255);
        for (; x + 16 <= width; x += 16, out += 64)
        {
            const uint8x16_t yy = vld1q_u8(y + x);
            // U и V лежат парами: vld2 разводит их по двум регистрам.
            const uint8x8x2_t uv = vld2_u8(u + x);
            if constexpr (packed)
            {
                const uint8x8x2_t uu = vzip_u8(uv.val[0], uv.val[0]);
                const uint8x8x2_t vv = vzip_u8(uv.val[1], uv.val[1]);
                const uint8x8x4_t lo{ { vv.val[0], uu.val[0], vget_low_u8(yy), alpha } };
                const uint8x8x4_t hi{ { vv.val[1], uu.val[1], vget_high_u8(yy), alpha } };
                vst4_u8(out, lo);
                vst4_u8(out + 32, hi);
            }
            else
            {
                const int16x8_t k128 = vdupq_n_s16(128);
                const int16x8_t U = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(uv.val[0])), k128);
                const int16x8_t V = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(uv.val[1])), k128);
                // Коэффициенты -- с шестью двоичными знаками после запятой.
                const int16x8_t rc = vmulq_n_s16(V, 102);
                const int16x8_t gc = vmlaq_n_s16(vmulq_n_s16(U, 25), V, 52);
                const int16x8_t bc = vmulq_n_s16(U, 129);
                const int16x8x2_t r2 = vzipq_s16(rc, rc);
                const int16x8x2_t g2 = vzipq_s16(gc, gc);
                const int16x8x2_t b2 = vzipq_s16(bc, bc);

                const int16x8_t k16 = vdupq_n_s16(16);
                for (int half = 0; half < 2; ++half)
                {
                    const uint8x8_t y8 = half ? vget_high_u8(yy) : vget_low_u8(yy);
                    const int16x8_t Y =
                        vmulq_n_s16(vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(y8)), k16), 75);
                    const uint8x8_t R = vqrshrun_n_s16(vqaddq_s16(Y, r2.val[half]), 6);
                    const uint8x8_t G = vqrshrun_n_s16(vqsubq_s16(Y, g2.val[half]), 6);
                    const uint8x8_t B = vqrshrun_n_s16(vqaddq_s16(Y, b2.val[half]), 6);
                    const uint8x8x4_t px{ { B, G, R, alpha } };
                    vst4_u8(out + half * 32, px);
                }
            }
        }
    }
    for (; x < width; ++x)
    {
        const int Y = y[x];
        const int U = u[(x >> 1) * uv_step];
        const int V = v[(x >> 1) * uv_step];
        if constexpr (packed)
            dst[x] = 0xFF000000u | u32(Y) << 16 | u32(U) << 8 | u32(V);
        else
        {
            const int c = (Y - 16) * 75, d = U - 128, e = V - 128;
            const int R = clampr((c + 102 * e + 32) >> 6, 0, 255);
            const int G = clampr((c - 25 * d - 52 * e + 32) >> 6, 0, 255);
            const int B = clampr((c + 129 * d + 32) >> 6, 0, 255);
            dst[x] = 0xFF000000u | u32(R) << 16 | u32(G) << 8 | u32(B);
        }
    }
}
} // namespace

CVideoMediaCodec::~CVideoMediaCodec() { Stop(); }

bool CVideoMediaCodec::ProbeSize(pcstr path, u32& width, u32& height)
{
    string_path real;
    xr_strcpy(real, path);
    for (char* c = real; *c; ++c)
        if (*c == '\\')
            *c = '/';

    const int fd = open(real, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    const off64_t length = lseek64(fd, 0, SEEK_END);

    bool found = false;
    AMediaExtractor* extractor = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(extractor, fd, 0, length) == AMEDIA_OK)
    {
        const size_t tracks = AMediaExtractor_getTrackCount(extractor);
        for (size_t i = 0; i < tracks && !found; ++i)
        {
            AMediaFormat* track = AMediaExtractor_getTrackFormat(extractor, i);
            const char* type = nullptr;
            if (AMediaFormat_getString(track, AMEDIAFORMAT_KEY_MIME, &type) && type && !strncmp(type, "video/", 6))
            {
                width = u32(format_int(track, AMEDIAFORMAT_KEY_WIDTH, 0));
                height = u32(format_int(track, AMEDIAFORMAT_KEY_HEIGHT, 0));
                found = width && height;
            }
            AMediaFormat_delete(track);
        }
    }
    AMediaExtractor_delete(extractor);
    close(fd);
    return found;
}

bool CVideoMediaCodec::Load(pcstr path, bool yuv_packed)
{
    m_yuv_packed = yuv_packed;

    string_path real;
    xr_strcpy(real, path);
    for (char* c = real; *c; ++c)
        if (*c == '\\')
            *c = '/';

    m_fd = open(real, O_RDONLY | O_CLOEXEC);
    if (m_fd < 0)
    {
        Msg("! Ролик %s: файл не открылся", real);
        return false;
    }
    const off64_t length = lseek64(m_fd, 0, SEEK_END);

    m_extractor = AMediaExtractor_new();
    if (AMediaExtractor_setDataSourceFd(m_extractor, m_fd, 0, length) != AMEDIA_OK)
    {
        Msg("! Ролик %s: контейнер не разобрался", real);
        Stop();
        return false;
    }

    AMediaFormat* format = nullptr;
    xr_string mime;
    const size_t tracks = AMediaExtractor_getTrackCount(m_extractor);
    for (size_t i = 0; i < tracks; ++i)
    {
        AMediaFormat* track = AMediaExtractor_getTrackFormat(m_extractor, i);
        const char* type = nullptr;
        if (AMediaFormat_getString(track, AMEDIAFORMAT_KEY_MIME, &type) && type && !strncmp(type, "video/", 6))
        {
            mime = type;
            format = track;
            AMediaExtractor_selectTrack(m_extractor, i);
            break;
        }
        AMediaFormat_delete(track);
    }
    if (!format)
    {
        Msg("! Ролик %s: нет видеодорожки", real);
        Stop();
        return false;
    }

    m_width = u32(format_int(format, AMEDIAFORMAT_KEY_WIDTH, 0));
    m_height = u32(format_int(format, AMEDIAFORMAT_KEY_HEIGHT, 0));
    int64_t duration_us = 0;
    AMediaFormat_getInt64(format, AMEDIAFORMAT_KEY_DURATION, &duration_us);
    m_duration_ms = u32(duration_us / 1000);
    m_stride = m_width;
    m_slice_height = m_height;

    m_codec = AMediaCodec_createDecoderByType(mime.c_str());
    const bool ok = m_codec && m_width && m_height && m_duration_ms &&
        AMediaCodec_configure(m_codec, format, nullptr, nullptr, 0) == AMEDIA_OK &&
        AMediaCodec_start(m_codec) == AMEDIA_OK;
    AMediaFormat_delete(format);
    if (!ok)
    {
        Msg("! Ролик %s: декодер %s не запустился", real, mime.c_str());
        Stop();
        return false;
    }

    char* name = nullptr;
    if (AMediaCodec_getName(m_codec, &name) == AMEDIA_OK && name)
    {
        Msg("* Ролик %s: %ux%u, %.1f с, декодер %s", real, m_width, m_height, m_duration_ms / 1000.f, name);
        AMediaCodec_releaseName(m_codec, name);
    }

    for (auto& frame : m_own)
    {
        frame.resize(size_t(m_width) * m_height);
        m_slots.push_back({ frame.data() });
    }

    m_worker = std::thread([this]
    {
        xrDebug::OnThreadSpawn();
        Worker();
    });
    return true;
}

void CVideoMediaCodec::Stop()
{
    if (m_worker.joinable())
    {
        {
            std::scoped_lock guard(m_lock);
            m_quit = true;
        }
        m_wake.notify_all();
        m_worker.join();
    }
    if (m_codec)
    {
        AMediaCodec_stop(m_codec);
        AMediaCodec_delete(m_codec);
        m_codec = nullptr;
    }
    if (m_extractor)
    {
        AMediaExtractor_delete(m_extractor);
        m_extractor = nullptr;
    }
    if (m_fd >= 0)
    {
        close(m_fd);
        m_fd = -1;
    }
}

void CVideoMediaCodec::SetTarget(u32 time_ms, u64 frame)
{
    {
        std::scoped_lock guard(m_lock);
        if (m_target == time_ms && m_frame == frame)
            return;
        m_frame = frame;
        m_target = time_ms;
        m_target_changed = true;
    }
    m_wake.notify_all();
}

void CVideoMediaCodec::SetFrameMemory(void* const* slots, u32 count)
{
    std::unique_lock guard(m_lock);
    // Прежнюю память могут освободить сразу после возврата: дождаться конца записи в неё.
    m_wake.wait(guard, [this] { return !m_busy; });
    m_slots.clear();
    for (u32 i = 0; i < count; ++i)
        m_slots.push_back({ static_cast<u32*>(slots[i]) });
    ++m_generation; // кадр, который сейчас переводится в старый слот, не публикуем
    m_shown = -1;
    m_fresh = false;
}

int CVideoMediaCodec::TakeFresh(u64 frame)
{
    std::scoped_lock guard(m_lock);
    if (!m_fresh || m_shown < 0)
        return -1;
    m_fresh = false;
    slot& s = m_slots[m_shown];
    s.taken = true;
    s.taken_frame = frame;
    return m_shown;
}

bool CVideoMediaCodec::HasFresh()
{
    std::scoped_lock guard(m_lock);
    return m_fresh;
}

void CVideoMediaCodec::Rewind()
{
    std::unique_lock guard(m_lock);
    if (!m_worker.joinable())
        return;
    m_rewind = true;
    m_target = 0;
    m_fresh = false;
    m_wake.notify_all();
    m_wake.wait(guard, [this] { return !m_rewind || m_quit; });
}

bool CVideoMediaCodec::FeedInput()
{
    bool fed = false;
    while (!m_input_eos)
    {
        const ssize_t index = AMediaCodec_dequeueInputBuffer(m_codec, 0);
        if (index < 0)
            break;
        size_t capacity = 0;
        u8* buffer = AMediaCodec_getInputBuffer(m_codec, size_t(index), &capacity);
        const ssize_t size = buffer ? AMediaExtractor_readSampleData(m_extractor, buffer, capacity) : -1;
        if (size < 0)
        {
            AMediaCodec_queueInputBuffer(m_codec, size_t(index), 0, 0, 0, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
            m_input_eos = true;
            break;
        }
        const s64 time_us = AMediaExtractor_getSampleTime(m_extractor);
        AMediaCodec_queueInputBuffer(m_codec, size_t(index), 0, size_t(size), u64(time_us), 0);
        AMediaExtractor_advance(m_extractor);
        fed = true;
    }
    return fed;
}

void CVideoMediaCodec::ReadOutputFormat()
{
    AMediaFormat* format = AMediaCodec_getOutputFormat(m_codec);
    if (!format)
        return;
    m_color_format = format_int(format, AMEDIAFORMAT_KEY_COLOR_FORMAT, 0);
    const u32 width = u32(format_int(format, AMEDIAFORMAT_KEY_WIDTH, int32_t(m_width)));
    const u32 height = u32(format_int(format, AMEDIAFORMAT_KEY_HEIGHT, int32_t(m_height)));
    m_stride = u32(format_int(format, AMEDIAFORMAT_KEY_STRIDE, int32_t(width)));
    m_slice_height = u32(format_int(format, "slice-height", int32_t(height)));
    m_crop_left = u32(format_int(format, "crop-left", 0));
    m_crop_top = u32(format_int(format, "crop-top", 0));
    if (m_stride < m_width)
        m_stride = width;
    if (m_slice_height < m_height)
        m_slice_height = height;
    Msg("* Ролик: выход декодера -- формат %d, строка %u, высота плоскости %u, отступ %u,%u", m_color_format,
        m_stride, m_slice_height, m_crop_left, m_crop_top);
    AMediaFormat_delete(format);
}

void CVideoMediaCodec::Convert(const u8* src, size_t size, u32* dst) const
{
    const bool planar = m_color_format == COLOR_FormatYUV420Planar || m_color_format == COLOR_FormatYUV420PackedPlanar;
    const size_t luma = size_t(m_stride) * m_slice_height;
    const size_t chroma_row = planar ? m_stride / 2 : m_stride;
    const size_t chroma_plane = chroma_row * ((m_slice_height + 1) / 2);
    const size_t needed = luma + (planar ? 2 * chroma_plane : chroma_plane);
    // Читаем со сдвига обрезки: последняя строка кончается на crop_top * stride + crop_left + m_width
    // (яркость) и так же в плоскостях цвета. Строка шире буфера -- кадр пропускаем.
    if (m_stride < m_width + m_crop_left || m_slice_height < m_height + m_crop_top)
        return;
    if (size + (m_stride - m_width) < needed)
        return; // выход меньше, чем обещал формат: кадр пропускаем, не читаем чужую память

    const u8* Y = src + size_t(m_crop_top) * m_stride + m_crop_left;
    const u8* U = src + luma + size_t(m_crop_top / 2) * chroma_row + (planar ? m_crop_left / 2 : m_crop_left);
    const u8* V = planar ? U + chroma_plane : U + 1;
    const u32 uv_step = planar ? 1 : 2;

    for (u32 row = 0; row < m_height; ++row)
    {
        const size_t c = size_t(row >> 1) * chroma_row;
        if (m_yuv_packed)
            convert_row<true>(Y + size_t(row) * m_stride, U + c, V + c, uv_step, dst + size_t(row) * m_width, m_width);
        else
            convert_row<false>(Y + size_t(row) * m_stride, U + c, V + c, uv_step, dst + size_t(row) * m_width, m_width);
    }
}

void CVideoMediaCodec::Worker()
{
    for (;;)
    {
        u32 target;
        {
            std::unique_lock guard(m_lock);
            if (m_quit)
                break;
            if (m_rewind)
            {
                if (m_pending >= 0)
                    AMediaCodec_releaseOutputBuffer(m_codec, size_t(m_pending), false);
                m_pending = -1;
                AMediaCodec_flush(m_codec);
                AMediaExtractor_seekTo(m_extractor, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
                m_input_eos = m_output_eos = false;
                m_rewind = false;
                m_wake.notify_all();
                continue;
            }
            target = m_target;
            m_target_changed = false;
        }

        FeedInput();

        // Всё, что уже наступило, вынимаем; показываем только последнее.
        ssize_t best = -1;
        s32 best_offset = 0, best_size = 0;
        bool early = false;
        for (;;)
        {
            if (m_pending < 0)
            {
                if (m_output_eos)
                    break;
                AMediaCodecBufferInfo info{};
                const ssize_t index = AMediaCodec_dequeueOutputBuffer(m_codec, &info, best >= 0 ? 0 : 4000);
                if (index == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED)
                {
                    ReadOutputFormat();
                    continue;
                }
                if (index == AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED)
                    continue;
                if (index < 0)
                    break;
                if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)
                    m_output_eos = true;
                if (info.size <= 0)
                {
                    AMediaCodec_releaseOutputBuffer(m_codec, size_t(index), false);
                    continue;
                }
                m_pending = index;
                m_pending_us = info.presentationTimeUs;
                m_pending_offset = info.offset;
                m_pending_size = info.size;
            }
            if (m_pending_us > s64(target) * 1000)
            {
                early = true;
                break;
            }
            if (best >= 0)
                AMediaCodec_releaseOutputBuffer(m_codec, size_t(best), false);
            best = m_pending;
            best_offset = m_pending_offset;
            best_size = m_pending_size;
            m_pending = -1;
            FeedInput();
        }
        if (best >= 0)
        {
            // Свободный слот: не показанный и не читаемый видеочипом.
            int target_slot = -1;
            u32* pixels = nullptr;
            u32 generation;
            {
                std::scoped_lock guard(m_lock);
                generation = m_generation;
                for (int i = 0; i < int(m_slots.size()); ++i)
                {
                    const slot& s = m_slots[i];
                    if (i != m_shown && (!s.taken || s.taken_frame + SLOT_DELAY <= m_frame))
                    {
                        target_slot = i;
                        pixels = s.pixels;
                        m_busy = true;
                        break;
                    }
                }
            }
            if (!pixels && m_pending >= 0)
            {
                // Слотов нет, а следующий кадр уже ждёт своего времени: этот
                // опоздавший пропускаем.
                AMediaCodec_releaseOutputBuffer(m_codec, size_t(best), false);
            }
            else if (!pixels)
            {
                // Все слоты заняты -- кадр ждёт следующего кадра рендера.
                m_pending = best;
                m_pending_offset = best_offset;
                m_pending_size = best_size;
                m_pending_us = 0;
                early = true;
            }
            else
            {
                size_t capacity = 0;
                const u8* data = AMediaCodec_getOutputBuffer(m_codec, size_t(best), &capacity);
                if (data)
                    Convert(data + best_offset, size_t(best_size), pixels);
                AMediaCodec_releaseOutputBuffer(m_codec, size_t(best), false);
                {
                    std::scoped_lock guard(m_lock);
                    m_busy = false;
                    if (data && generation == m_generation)
                    {
                        m_slots[target_slot].taken = false;
                        m_shown = target_slot;
                        m_fresh = true;
                    }
                }
                m_wake.notify_all();
            }
        }

        std::unique_lock guard(m_lock);
        if (early || (m_output_eos && m_pending < 0))
        {
            m_wake.wait(guard, [this] { return m_quit || m_rewind || m_target_changed; });
        }
    }

    if (m_pending >= 0)
        AMediaCodec_releaseOutputBuffer(m_codec, size_t(m_pending), false);
    m_pending = -1;
}
#endif
