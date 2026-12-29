#include "xrMedia.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>

#include <stdio.h>
#include <string.h>

enum { IO_BUFFER = 32 * 1024 };

// --- Общее: файл движка, контейнер, декодер ---------------------------------------------------

typedef struct source
{
    xr_media_io io;
    AVIOContext* avio;
    AVFormatContext* format;
    AVCodecContext* codec;
    AVStream* stream;
    AVPacket* packet;
    AVFrame* frame;
    int flushing; // пакеты кончились, декодер досылает хвост
} source;

static int io_read(void* opaque, uint8_t* dest, int size)
{
    const source* s = opaque;
    const int32_t got = s->io.read(s->io.user, dest, size);
    return got > 0 ? got : AVERROR_EOF;
}

static int64_t io_seek(void* opaque, int64_t offset, int whence)
{
    const source* s = opaque;
    switch (whence & ~AVSEEK_FORCE)
    {
    case AVSEEK_SIZE: return s->io.size;
    case SEEK_SET: break;
    case SEEK_CUR: offset += s->io.tell(s->io.user); break;
    case SEEK_END: offset += s->io.size; break;
    default: return AVERROR(EINVAL);
    }
    if (offset < 0 || offset > s->io.size)
        return AVERROR(EINVAL);
    s->io.seek(s->io.user, offset);
    return offset;
}

static void source_close(source* s)
{
    av_frame_free(&s->frame);
    av_packet_free(&s->packet);
    avcodec_free_context(&s->codec);
    avformat_close_input(&s->format);
    if (s->avio)
        av_freep(&s->avio->buffer);
    avio_context_free(&s->avio);
}

static int source_open(source* s, const xr_media_io* io, enum AVMediaType type, int threads)
{
    s->io = *io;
    s->packet = av_packet_alloc();
    s->frame = av_frame_alloc();
    s->format = avformat_alloc_context();
    uint8_t* buffer = av_malloc(IO_BUFFER);
    if (buffer)
        s->avio = avio_alloc_context(buffer, IO_BUFFER, 0, s, io_read, NULL, io_seek);
    if (!s->avio)
        av_free(buffer);
    if (!s->packet || !s->frame || !s->format || !s->avio)
        return AVERROR(ENOMEM);

    s->format->pb = s->avio;
    s->format->flags |= AVFMT_FLAG_CUSTOM_IO;
    int result = avformat_open_input(&s->format, NULL, NULL, NULL);
    if (result < 0)
        return result;
    result = avformat_find_stream_info(s->format, NULL);
    if (result < 0)
        return result;

    const AVCodec* decoder = NULL;
    result = av_find_best_stream(s->format, type, -1, -1, &decoder, 0);
    if (result < 0)
        return result;
    s->stream = s->format->streams[result];
    for (unsigned i = 0; i < s->format->nb_streams; ++i)
        if (s->format->streams[i] != s->stream)
            s->format->streams[i]->discard = AVDISCARD_ALL;

    s->codec = avcodec_alloc_context3(decoder);
    if (!s->codec)
        return AVERROR(ENOMEM);
    result = avcodec_parameters_to_context(s->codec, s->stream->codecpar);
    if (result < 0)
        return result;
    s->codec->pkt_timebase = s->stream->time_base;
    s->codec->thread_count = threads;
    return avcodec_open2(s->codec, decoder, NULL);
}

// Следующий раскодированный кадр в s->frame. 0 -- есть, иначе ошибка или AVERROR_EOF.
static int source_next(source* s)
{
    for (;;)
    {
        const int result = avcodec_receive_frame(s->codec, s->frame);
        if (result != AVERROR(EAGAIN))
            return result;
        if (s->flushing)
            return AVERROR_EOF;

        const int read = av_read_frame(s->format, s->packet);
        if (read < 0)
        {
            s->flushing = 1;
            avcodec_send_packet(s->codec, NULL);
            continue;
        }
        // Битый пакет пропускаем: лучше щелчок, чем оборванный звук.
        if (s->packet->stream_index == s->stream->index)
            avcodec_send_packet(s->codec, s->packet);
        av_packet_unref(s->packet);
    }
}

static int source_seek(source* s, int64_t timestamp)
{
    int result = av_seek_frame(s->format, s->stream->index, timestamp, AVSEEK_FLAG_BACKWARD);
    if (result < 0)
        result = avformat_seek_file(s->format, s->stream->index, INT64_MIN, timestamp, INT64_MAX, AVSEEK_FLAG_ANY);
    if (result < 0)
        return result;
    avcodec_flush_buffers(s->codec);
    s->flushing = 0;
    return 0;
}

static int64_t stream_start(const source* s)
{
    return s->stream->start_time != AV_NOPTS_VALUE ? s->stream->start_time : 0;
}

// В самое начало -- открыть заново: перемотка контейнера попадает туда не всегда (MPEG-PS -- на 0,4 с дальше),
// а декодер после неё не повторяет обрезку «разгона» (AAC, Opus), и петля звука щёлкает.
static int source_restart(source* s)
{
    const xr_media_io io = s->io;
    const enum AVMediaType type = s->codec->codec_type;
    const int threads = s->codec->thread_count;
    source_close(s);
    memset(s, 0, sizeof(*s));
    io.seek(io.user, 0);
    return source_open(s, &io, type, threads);
}

static void report(char* error, uint32_t size, int code)
{
    if (error && size)
        av_strerror(code, error, size);
}

// --- Звук -------------------------------------------------------------------------------------

struct xr_media_audio
{
    source src;
    SwrContext* swr;
    AVChannelLayout layout_in;
    int rate_in, format_in;

    int channels, frame_bytes;
    enum AVSampleFormat format_out;

    uint8_t* ready; // раскодировано, но ещё не отдано
    int ready_capacity, ready_frames, ready_used;
    uint64_t position;
};

static void audio_close(xr_media_audio* a)
{
    if (!a)
        return;
    av_freep(&a->ready);
    swr_free(&a->swr);
    av_channel_layout_uninit(&a->layout_in);
    source_close(&a->src);
    av_free(a);
}

// Пересчёт в нужный вид отсчётов. Заводится по самому кадру: заголовок файла врёт о раскладке чаще, чем кажется.
static int audio_prepare(xr_media_audio* a, const AVFrame* f)
{
    if (a->swr && a->rate_in == f->sample_rate && a->format_in == f->format && !av_channel_layout_compare(&a->layout_in, &f->ch_layout))
        return 0;

    swr_free(&a->swr);
    av_channel_layout_uninit(&a->layout_in);
    int result = av_channel_layout_copy(&a->layout_in, &f->ch_layout);
    if (result < 0)
        return result;
    a->rate_in = f->sample_rate;
    a->format_in = f->format;

    AVChannelLayout in, out;
    if (f->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(&in, f->ch_layout.nb_channels);
    else if ((result = av_channel_layout_copy(&in, &f->ch_layout)) < 0)
        return result;
    av_channel_layout_default(&out, a->channels);
    result = swr_alloc_set_opts2(&a->swr, &out, a->format_out, a->src.codec->sample_rate, &in, f->format, f->sample_rate, 0, NULL);
    av_channel_layout_uninit(&in);
    av_channel_layout_uninit(&out);
    return result < 0 ? result : swr_init(a->swr);
}

// Следующая порция в a->ready.
static int audio_fill(xr_media_audio* a)
{
    a->ready_frames = a->ready_used = 0;
    int result = source_next(&a->src);
    if (result < 0)
        return result;
    const AVFrame* f = a->src.frame;
    result = audio_prepare(a, f);
    if (result < 0)
        return result;

    const int room = swr_get_out_samples(a->swr, f->nb_samples);
    if (room > a->ready_capacity)
    {
        av_freep(&a->ready);
        a->ready_capacity = 0;
        a->ready = av_malloc_array(room, a->frame_bytes);
        if (!a->ready)
            return AVERROR(ENOMEM);
        a->ready_capacity = room;
    }
    result = swr_convert(a->swr, &a->ready, a->ready_capacity, (const uint8_t**)f->extended_data, f->nb_samples);
    if (result < 0)
        return result;
    a->ready_frames = result;
    return 0;
}

static xr_media_audio* audio_open(const xr_media_io* io, int float_samples, xr_media_audio_info* info, char* error, uint32_t error_size)
{
    xr_media_audio* a = av_mallocz(sizeof(*a));
    if (!a)
        return NULL;
    int result = source_open(&a->src, io, AVMEDIA_TYPE_AUDIO, 1);
    if (result >= 0 && (a->src.codec->sample_rate <= 0 || a->src.codec->ch_layout.nb_channels <= 0))
        result = AVERROR_INVALIDDATA;
    if (result < 0)
    {
        report(error, error_size, result);
        audio_close(a);
        return NULL;
    }

    const AVCodecContext* codec = a->src.codec;
    a->channels = codec->ch_layout.nb_channels > 1 ? 2 : 1;
    a->format_out = float_samples ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
    a->frame_bytes = a->channels * av_get_bytes_per_sample(a->format_out);

    const AVRational per_sample = { 1, codec->sample_rate };
    int64_t frames = 0;
    if (a->src.stream->duration > 0)
        frames = av_rescale_q(a->src.stream->duration, a->src.stream->time_base, per_sample);
    else if (a->src.format->duration > 0)
        frames = av_rescale_q(a->src.format->duration, AV_TIME_BASE_Q, per_sample);

    info->sample_rate = codec->sample_rate;
    info->channels = a->channels;
    info->frames = frames;
    return a;
}

static const char* audio_tag(xr_media_audio* a, const char* key)
{
    const AVDictionaryEntry* entry = av_dict_get(a->src.format->metadata, key, NULL, 0);
    if (!entry)
        entry = av_dict_get(a->src.stream->metadata, key, NULL, 0); // у ogg метки -- на дорожке
    return entry ? entry->value : NULL;
}

static uint64_t audio_tell(const xr_media_audio* a) { return a->position; }

static uint32_t audio_read(xr_media_audio* a, void* dest, uint32_t frames)
{
    uint8_t* out = dest;
    uint32_t done = 0;
    while (done < frames && a->src.codec)
    {
        if (a->ready_used == a->ready_frames)
        {
            if (audio_fill(a) < 0)
                break;
            continue;
        }
        uint32_t count = a->ready_frames - a->ready_used;
        if (count > frames - done)
            count = frames - done;
        if (out)
            memcpy(out + (size_t)done * a->frame_bytes, a->ready + (size_t)a->ready_used * a->frame_bytes, (size_t)count * a->frame_bytes);
        a->ready_used += count;
        done += count;
    }
    a->position += done;
    return done;
}

static int audio_seek(xr_media_audio* a, uint64_t frame)
{
    if (!a->src.codec)
        return 0; // прошлое переоткрытие не удалось
    if (frame == a->position)
        return 1;

    // ADPCM в wav: время пакетов ffmpeg считает по округлённому битрейту и ошибается на четверть. Разбор почти
    // бесплатный, поэтому доходим до места от начала.
    const enum AVCodecID id = a->src.codec->codec_id;
    if (!frame || id == AV_CODEC_ID_ADPCM_MS || id == AV_CODEC_ID_ADPCM_IMA_WAV)
    {
        if (!frame || frame < a->position)
        {
            a->position = 0;
            a->ready_frames = a->ready_used = 0;
            if (source_restart(&a->src) < 0 || (a->swr && swr_init(a->swr) < 0))
                return 0;
        }
        audio_read(a, NULL, (uint32_t)(frame - a->position));
        return a->position == frame;
    }

    const AVRational per_sample = { 1, a->src.codec->sample_rate };
    const AVRational base = a->src.stream->time_base;
    const int64_t start = stream_start(&a->src);

    // С запасом назад: opus и mp3 после перемотки несколько кадров «разгоняются».
    int64_t from = (int64_t)frame - a->src.codec->sample_rate / 10;
    if (from < 0)
        from = 0;
    if (source_seek(&a->src, start + av_rescale_q(from, per_sample, base)) < 0)
        return 0;
    if (a->swr)
        swr_init(a->swr);
    a->ready_frames = a->ready_used = 0;

    // Куда попали на самом деле, говорит первый кадр.
    if (audio_fill(a) < 0)
        return 0;
    const int64_t pts = a->src.frame->best_effort_timestamp;
    int64_t at = pts != AV_NOPTS_VALUE ? av_rescale_q(pts - start, base, per_sample) : from;
    if (at < 0)
        at = 0;
    a->position = at;
    if (a->position < frame)
        audio_read(a, NULL, (uint32_t)(frame - a->position));
    else
        a->position = frame; // перелёт на долю секунды: слышно не будет, а счёт места должен сойтись
    return a->position == frame;
}

// --- Видео ------------------------------------------------------------------------------------

struct xr_media_video
{
    source src;
    struct SwsContext* sws;
    uint8_t* planes; // яркость и цвет 4:2:0 для XR_MEDIA_PIXELS_YUV
    int sws_pixels, sws_format, sws_width, sws_height;
    int width, height;
    int has_frame;
    int64_t last_ms;
};

static void video_close(xr_media_video* v)
{
    if (!v)
        return;
    sws_freeContext(v->sws);
    av_freep(&v->planes);
    source_close(&v->src);
    av_free(v);
}

static xr_media_video* video_open(const xr_media_io* io, int threads, xr_media_video_info* info, char* error, uint32_t error_size)
{
    xr_media_video* v = av_mallocz(sizeof(*v));
    if (!v)
        return NULL;
    int result = source_open(&v->src, io, AVMEDIA_TYPE_VIDEO, threads);
    if (result >= 0 && (v->src.codec->width <= 0 || v->src.codec->height <= 0))
        result = AVERROR_INVALIDDATA;
    if (result < 0)
    {
        report(error, error_size, result);
        video_close(v);
        return NULL;
    }

    const source* s = &v->src;
    v->width = s->codec->width;
    v->height = s->codec->height;
    v->last_ms = -1;

    const AVRational ms = { 1, 1000 };
    int64_t duration = 0;
    if (s->stream->duration > 0)
        duration = av_rescale_q(s->stream->duration, s->stream->time_base, ms);
    else if (s->format->duration > 0)
        duration = av_rescale_q(s->format->duration, AV_TIME_BASE_Q, ms);

    info->width = v->width;
    info->height = v->height;
    info->duration_ms = (uint32_t)duration;
    info->codec = avcodec_get_name(s->codec->codec_id);
    return v;
}

static int video_next(xr_media_video* v, int64_t* time_ms)
{
    v->has_frame = 0;
    if (!v->src.codec || source_next(&v->src) < 0)
        return 0;
    const int64_t pts = v->src.frame->best_effort_timestamp;
    const AVRational ms = { 1, 1000 };
    if (pts != AV_NOPTS_VALUE)
        v->last_ms = av_rescale_q(pts - stream_start(&v->src), v->src.stream->time_base, ms);
    else
    {
        // Времени у кадра нет: считаем по частоте кадров.
        const AVRational rate = v->src.stream->avg_frame_rate;
        v->last_ms = v->last_ms < 0 ? 0 : v->last_ms + (rate.num > 0 && rate.den > 0 ? 1000 * (int64_t)rate.den / rate.num : 40);
    }
    if (v->last_ms < 0)
        v->last_ms = 0;
    *time_ms = v->last_ms;
    v->has_frame = 1;
    return 1;
}

static int video_convert(xr_media_video* v, int pixels, void* dest)
{
    if (!v->has_frame)
        return 0;
    const AVFrame* f = v->src.frame;
    const int yuv = pixels == XR_MEDIA_PIXELS_YUV;

    if (!v->sws || v->sws_pixels != pixels || v->sws_format != f->format || v->sws_width != f->width || v->sws_height != f->height)
    {
        sws_freeContext(v->sws);
        v->sws = sws_getContext(f->width, f->height, f->format, v->width, v->height, yuv ? AV_PIX_FMT_YUV420P : AV_PIX_FMT_BGRA,
            SWS_BILINEAR | SWS_ACCURATE_RND, NULL, NULL, NULL);
        if (!v->sws)
            return 0;
        v->sws_pixels = pixels;
        v->sws_format = f->format;
        v->sws_width = f->width;
        v->sws_height = f->height;

        // Матрица -- из ролика, а если он молчит, BT.601: под неё сделаны и ролики игры, и шейдер.
        const int* from = sws_getCoefficients(f->colorspace == AVCOL_SPC_UNSPECIFIED ? SWS_CS_ITU601 : f->colorspace);
        const int full = f->color_range == AVCOL_RANGE_JPEG;
        sws_setColorspaceDetails(v->sws, from, full, sws_getCoefficients(SWS_CS_ITU601), !yuv, 0, 1 << 16, 1 << 16);
    }

    if (!yuv)
    {
        uint8_t* const planes[4] = { dest };
        const int strides[4] = { v->width * 4 };
        return sws_scale(v->sws, (const uint8_t* const*)f->data, f->linesize, 0, f->height, planes, strides) > 0;
    }

    const int chroma_w = (v->width + 1) / 2, chroma_h = (v->height + 1) / 2;
    const int stride_y = FFALIGN(v->width, 64), stride_c = FFALIGN(chroma_w, 64);
    if (!v->planes)
        v->planes = av_malloc((size_t)stride_y * v->height + 2 * (size_t)stride_c * chroma_h + 64);
    if (!v->planes)
        return 0;
    uint8_t* const y = v->planes;
    uint8_t* const cb = y + (size_t)stride_y * v->height;
    uint8_t* const cr = cb + (size_t)stride_c * chroma_h;
    uint8_t* const planes[4] = { y, cb, cr };
    const int strides[4] = { stride_y, stride_c, stride_c };
    if (sws_scale(v->sws, (const uint8_t* const*)f->data, f->linesize, 0, f->height, planes, strides) <= 0)
        return 0;

    for (int row = 0; row < v->height; ++row)
    {
        const uint8_t* line_y = y + (size_t)row * stride_y;
        const uint8_t* line_u = cb + (size_t)(row / 2) * stride_c;
        const uint8_t* line_v = cr + (size_t)(row / 2) * stride_c;
        uint32_t* out = (uint32_t*)dest + (size_t)row * v->width;
        for (int x = 0; x < v->width; ++x)
            out[x] = 0xFF000000u | (uint32_t)line_y[x] << 16 | (uint32_t)line_u[x / 2] << 8 | line_v[x / 2];
    }
    return 1;
}

static int video_rewind(xr_media_video* v)
{
    v->has_frame = 0;
    v->last_ms = -1;
    return v->src.codec && source_restart(&v->src) >= 0;
}

// --- Вход -------------------------------------------------------------------------------------

__attribute__((visibility("default"))) const xr_media_api* xr_media_get_api(uint32_t version)
{
    static const xr_media_api api = {
        XR_MEDIA_API_VERSION, "FFmpeg " LIBAVCODEC_IDENT ", " LIBAVFORMAT_IDENT " (LGPL 2.1+)",
        audio_open, audio_tag, audio_tell, audio_seek, audio_read, audio_close,
        video_open, video_next, video_convert, video_rewind, video_close,
    };
    if (version != XR_MEDIA_API_VERSION)
        return NULL;
    av_log_set_level(AV_LOG_QUIET); // журнал движка ведёт сам движок
    return &api;
}
