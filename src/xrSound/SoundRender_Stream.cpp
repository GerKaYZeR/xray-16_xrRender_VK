#include "stdafx.h"

#include "SoundRender_Core.h"
#include "SoundRender_Stream.h"
#include "xrCore/MediaModule.h"

#include <vorbis/vorbisfile.h>

namespace
{
bool ov_can_continue_read(long res)
{
    switch (res)
    {
    case 0:
        return false;
    // info
    case OV_HOLE:
        Msg("Vorbisfile encoutered missing or corrupt data in the bitstream. Recovery is normally automatic and this "
            "return code is for informational purposes only.");
        return true;
    case OV_EBADLINK:
        Msg("The given link exists in the Vorbis data stream, but is not decipherable due to garbage or corruption.");
        return true;
    // error
    case OV_FALSE: Msg("Not true, or no data available"); return false;
    case OV_EREAD: Msg("Read error while fetching compressed data for decode"); return false;
    case OV_EFAULT: Msg("Internal inconsistency in decode state. Continuing is likely not possible."); return false;
    case OV_EIMPL: Msg("Feature not implemented"); return false;
    case OV_EINVAL:
        Msg("Either an invalid argument, or incompletely initialized argument passed to libvorbisfile call");
        return false;
    case OV_ENOTVORBIS: Msg("The given file/data was not recognized as Ogg Vorbis data."); return false;
    case OV_EBADHEADER:
        Msg("The file/data is apparently an Ogg Vorbis stream, but contains a corrupted or undecipherable header.");
        return false;
    case OV_EVERSION: Msg("The bitstream format revision of the given stream is not supported."); return false;
    case OV_ENOSEEK: Msg("The given stream is not seekable"); return false;
    }
    return false;
}

constexpr ov_callbacks g_ov_callbacks =
{
    // read
    [](void* ptr, size_t size, size_t nmemb, void* datasource) -> size_t
    {
        auto* file = static_cast<IReader*>(datasource);
        const size_t exist_block = _max(0ul, iFloor(file->elapsed() / (float)size));
        const size_t read_block = std::min(exist_block, nmemb);
        file->r(ptr, read_block * size);
        return read_block;
    },
    // seek
    [](void* datasource, ogg_int64_t offset, int whence) -> int
    {
        //SEEK_SET 0 File beginning
        //SEEK_CUR 1 Current file pointer position
        //SEEK_END 2 End-of-file
        switch (whence)
        {
        case SEEK_SET: ((IReader*)datasource)->seek((int)offset); break;
        case SEEK_CUR: ((IReader*)datasource)->advance((int)offset); break;
        case SEEK_END: ((IReader*)datasource)->seek((int)offset + ((IReader*)datasource)->length()); break;
        }
        return 0;
    },
    // close
    [](void* datasource) -> int
    {
        auto* file = static_cast<IReader*>(datasource);
        FS.r_close(file);
        return 0;
    },
    // tell
    [](void* datasource) -> long
    {
        const auto file = static_cast<IReader*>(datasource);
        return static_cast<long>(file->tell());
    },
};

class CVorbisStream final : public CSoundRender_Stream
{
    mutable OggVorbis_File m_file{};
    SoundFormat m_format;

public:
    explicit CVorbisStream(SoundFormat format) : m_format(format) {}
    ~CVorbisStream() override { ov_clear(&m_file); } // закрывает и файл

    // false -- не vorbis; файл остаётся открытым.
    bool open(IReader* file)
    {
        if (ov_open_callbacks(file, &m_file, nullptr, 0, g_ov_callbacks) < 0)
            return false;
        const vorbis_info* info = ov_info(&m_file, -1);
        samples_per_sec = u32(info->rate);
        channels = u16(info->channels);
        frames_total = u64(std::max<s64>(ov_pcm_total(&m_file, -1), 0));
        return true;
    }

    bool read_info(SoundSourceInfo& info, pcstr name) const override
    {
        const vorbis_comment* ovm = ov_comment(&m_file, -1);
        if (ovm->comments)
        {
            IReader F(ovm->user_comments[0], ovm->comment_lengths[0]);
            const u32 vers = F.r_u32();
            if (vers == 0x0001)
            {
                info.minDist = F.r_float();
                info.maxDist = F.r_float();
                info.baseVolume = 1.f;
                info.gameType = F.r_u32();
                info.maxAIDist = info.maxDist;
            }
            else if (vers == 0x0002)
            {
                info.minDist = F.r_float();
                info.maxDist = F.r_float();
                info.baseVolume = F.r_float();
                info.gameType = F.r_u32();
                info.maxAIDist = info.maxDist;
            }
            else if (vers == OGG_COMMENT_VERSION)
            {
                info.minDist = F.r_float();
                info.maxDist = F.r_float();
                info.baseVolume = F.r_float();
                info.gameType = F.r_u32();
                info.maxAIDist = F.r_float();
            }
            else
            {
#ifndef MASTER_GOLD
                Log("! Invalid ogg-comment version, file: ", name);
#endif
            }
        }
        else
        {
#ifndef MASTER_GOLD
            Log("! Missing ogg-comment, file: ", name);
#endif
        }
        return ovm->comments != 0;
    }

    u64 tell() const override { return u64(ov_pcm_tell(&m_file)); }
    void seek(u64 frame) override { ov_pcm_seek(&m_file, ogg_int64_t(frame)); }

    u32 read(void* dest, u32 frames) override
    {
        return m_format == SoundFormat::Float32 ? read_float(static_cast<float*>(dest), frames) :
                                                  read_pcm(static_cast<char*>(dest), frames);
    }

private:
    u32 read_pcm(char* dest, u32 frames)
    {
        const u32 frame_bytes = channels * sizeof(s16);
        const u32 size = frames * frame_bytes;
        u32 total = 0;
        while (total < size)
        {
            const auto ret = ov_read(&m_file, dest + total, int(size - total), 0, 2, 1, nullptr);
            if (ret > 0)
                total += u32(ret);
            else if (!ov_can_continue_read(ret))
                break;
        }
        return total / frame_bytes;
    }

    u32 read_float(float* dest, u32 frames)
    {
        u32 left = frames;
        while (left)
        {
            float** pcm;
            const long samples = ov_read_float(&m_file, &pcm, int(left), nullptr);
            if (samples <= 0)
            {
                if (!ov_can_continue_read(samples))
                    break;
                continue;
            }
            for (long j = 0; j < samples; j++)
                for (long i = 0; i < channels; i++)
                    *dest++ = clampr(pcm[i][j], -1.0f, 1.0f);
            left -= u32(samples);
        }
        return frames - left;
    }
};

class CMediaStream final : public CSoundRender_Stream
{
    const xr_media_api& m_api;
    IReader* m_reader{};
    xr_media_audio* m_audio{};

public:
    explicit CMediaStream(const xr_media_api& api) : m_api(api) {}
    ~CMediaStream() override
    {
        if (m_audio)
            m_api.audio_close(m_audio);
        if (m_reader)
            FS.r_close(m_reader);
    }

    // false -- не разобрался; файл остаётся открытым.
    bool open(IReader* file, SoundFormat format, pcstr name)
    {
        const xr_media_io io = XRay::MediaReader(file);
        xr_media_audio_info info{};
        string256 error{};
        m_audio = m_api.audio_open(&io, format == SoundFormat::Float32, &info, error, sizeof(error));
        if (!m_audio)
        {
            Msg("! Звук %s: %s", name, error);
            return false;
        }
        m_reader = file;
        samples_per_sec = info.sample_rate;
        channels = u16(info.channels);
        frames_total = info.frames;
        return true;
    }

    bool read_info(SoundSourceInfo& info, pcstr /*name*/) const override
    {
        bool found = false;
        const auto number = [&](pcstr key, float& value)
        {
            if (pcstr text = m_api.audio_tag(m_audio, key))
            {
                value = float(atof(text));
                found = true;
            }
        };
        number("xray_min_dist", info.minDist);
        number("xray_max_dist", info.maxDist);
        number("xray_volume", info.baseVolume);
        info.maxAIDist = info.maxDist;
        number("xray_max_ai_dist", info.maxAIDist);
        if (pcstr text = m_api.audio_tag(m_audio, "xray_game_type"))
        {
            info.gameType = u32(strtoul(text, nullptr, 0));
            found = true;
        }
        return found;
    }

    u64 tell() const override { return m_api.audio_tell(m_audio); }
    void seek(u64 frame) override { m_api.audio_seek(m_audio, frame); }
    u32 read(void* dest, u32 frames) override { return m_api.audio_read(m_audio, dest, frames); }
};
} // namespace

CSoundRender_Stream* CSoundRender_Stream::open(pcstr path, SoundFormat format)
{
    IReader* file = FS.r_open(path);
    if (!file || !file->length())
    {
        // Не вылет: в папки мода игрок кладёт свою музыку, и среди неё бывают пустые и недоступные файлы.
        Msg("! Звук не открывается: %s", path);
        if (file)
            FS.r_close(file);
        return nullptr;
    }

    // Смотрим на содержимое, а не на имя: скрипты игр проверяют, есть ли звук, именно по «.ogg», и под таким
    // именем мод может положить любой формат.
    auto* vorbis = xr_new<CVorbisStream>(format);
    if (vorbis->open(file))
        return vorbis;
    xr_delete(vorbis);

    if (const xr_media_api* api = XRay::MediaModule())
    {
        file->seek(0);
        auto* media = xr_new<CMediaStream>(*api);
        if (media->open(file, format, path))
            return media;
        xr_delete(media);
    }
    FS.r_close(file);
    return nullptr;
}
