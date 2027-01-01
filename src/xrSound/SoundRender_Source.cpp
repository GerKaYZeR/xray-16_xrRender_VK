#include "stdafx.h"

#include "SoundRender_Core.h"
#include "SoundRender_Source.h"
#include "SoundRender_Stream.h"
#include "SoundRender_WaveCache.h"
#include "xrCore/MediaModule.h"

CSoundRender_Source::~CSoundRender_Source() { unload(); }

void CSoundRender_Source::decompress(void* dest, u32 byte_offset, u32 size, CSoundRender_Stream* stream) const
{
    ZoneScoped;

    const u32 frames = size / m_data_info.blockAlign;
    u32 done = 0;
    if (stream)
    {
        const u64 offset = byte_offset / m_data_info.blockAlign;
        if (stream->tell() != offset)
            stream->seek(offset);
        done = stream->read(dest, frames);
    }
    // Файл короче, чем обещал заголовок, -- дальше тишина, а не остатки прошлого блока.
    if (done < frames)
        std::memset(static_cast<u8*>(dest) + size_t(done) * m_data_info.blockAlign, 0, size_t(frames - done) * m_data_info.blockAlign);
}

CSoundRender_Stream* CSoundRender_Source::open() const { return CSoundRender_Stream::open(pname.c_str(), m_data_info.format); }

void CSoundRender_Source::close(CSoundRender_Stream*& stream) const { xr_delete(stream); }

bool CSoundRender_Source::LoadWave(pcstr pName)
{
    ZoneScoped;

    pname = pName;

    WaveHead head{};
    head.key = WaveCache::key_of(pname.c_str());
    if (head.key && WaveCache::find(head.key, head))
    {
        apply(head);
        return true;
    }

    const SoundFormat format = SoundRender->supports_float_pcm ? SoundFormat::Float32 : SoundFormat::PCM;
    CSoundRender_Stream* stream = CSoundRender_Stream::open(pName, format);

    // verify
    if (!stream || !stream->channels || !stream->samples_per_sec || stream->frames_total <= 0)
    {
        Msg("! Звук не разобран: %s", pName);
        xr_delete(stream);
        return false;
    }

    head.rate = stream->samples_per_sec;
    head.channels = stream->channels;

    head.samples = u64(stream->frames_total);

    m_info = {};

    if (!stream->read_info(m_info, pName))
    {
#ifndef MASTER_GOLD
        Log("! Missing ogg-comment, file: ", pName);
#endif
    }
    xr_delete(stream);

    R_ASSERT3_CURE(m_info.maxAIDist >= 0.1f && m_info.maxDist >= 0.1f, "Invalid max distance.", pName,
    {
        return false;
    });

    head.info = m_info;
    apply(head);
    if (head.key)
        WaveCache::add(head);
    return true;
}

void CSoundRender_Source::apply(const WaveHead& head)
{
    m_data_info = {};
    m_data_info.samplesPerSec = head.rate;
    m_data_info.channels = u16(head.channels);
    m_data_info.format = SoundRender->supports_float_pcm ? SoundFormat::Float32 : SoundFormat::PCM;
    m_data_info.bitsPerSample = m_data_info.format == SoundFormat::Float32 ? 32 : 16;
    m_data_info.blockAlign = m_data_info.bitsPerSample / 8 * m_data_info.channels;
    m_data_info.avgBytesPerSec = m_data_info.samplesPerSec * m_data_info.blockAlign;
    m_data_info.bytesPerBuffer = sdef_target_block * m_data_info.avgBytesPerSec / 1000;

    dwBytesTotal = u32(head.samples * m_data_info.blockAlign);
    fTimeTotal = dwBytesTotal / float(m_data_info.avgBytesPerSec);
    m_info = head.info;
}

// ogg -- первым: у звуков самих игр других вариантов нет, и лишних проверок для них не будет.
static constexpr pcstr sound_extensions[] = { ".ogg", ".opus", ".mp3", ".flac", ".m4a", ".wav" };
static constexpr pcstr movie_extensions[] = { ".mp4", ".webm", ".mkv", ".m4v", ".mov", ".avi", ".mpg", ".wmv", ".ogv" };

void sound_name_strip(pstr name)
{
    pstr ext = strext(name);
    if (!ext)
        return;
    for (pcstr known : sound_extensions)
        if (0 == xr_stricmp(ext, known))
            *ext = 0;
}

// Есть ли в папке хоть один файл с этим именем, всё равно с каким расширением.
static bool any_extension(pcstr folder, pcstr name)
{
    bool found = false;
    FS.files_starting(folder, name, [&found](pcstr tail)
    {
        found = *tail == '.';
        return !found && *tail < '.'; // имена идут по порядку: дальше точки искать нечего
    });
    return found;
}

xr_vector<u32> sound_file_numbers(pcstr name, u32 max_count)
{
    // Озвучка сталкера спрашивает по 64 номера на каждую из сотен фраз, и почти ни одного из них нет. Проверка
    // каждого номера со всеми расширениями останавливала игру на секунды, здесь -- один проход по именам.
    xr_vector<u32> numbers;
    const auto collect = [&](pcstr tail)
    {
        u32 number = 0;
        pcstr digit = tail;
        for (; *digit >= '0' && *digit <= '9' && number < max_count; ++digit)
            number = number * 10 + u32(*digit - '0');
        const bool same = digit != tail && *digit == '.' && (*tail != '0' || digit == tail + 1); // «01» -- не номер 1
        if (same && number < max_count)
            numbers.push_back(number);
        return true;
    };
    FS.files_starting("$level$", name, collect);
    FS.files_starting("$game_sounds$", name, collect);
    if (XRay::MediaModule())
        FS.files_starting("$game_textures$", name, collect);
    std::sort(numbers.begin(), numbers.end());
    numbers.erase(std::unique(numbers.begin(), numbers.end()), numbers.end());
    numbers.erase(std::remove_if(numbers.begin(), numbers.end(), [name](u32 number)
    {
        string_path path, file;
        xr_sprintf(file, "%s%u", name, number);
        return !sound_file_find(path, file);
    }), numbers.end());
    return numbers;
}

bool sound_file_find(string_path& path, pcstr name)
{
    string_path file;
    const bool in_level = any_extension("$level$", name);
    const bool in_sounds = any_extension("$game_sounds$", name);
    if (in_level || in_sounds)
    {
        for (pcstr ext : sound_extensions)
        {
            strconcat(file, name, ext);
            if ((in_level && FS.exist(path, "$level$", file)) || (in_sounds && FS.exist(path, "$game_sounds$", file)))
                return true;
        }
    }
    // Своего файла у звука нет -- дорожка ролика с тем же именем.
    if (XRay::MediaModule() && any_extension("$game_textures$", name))
    {
        for (pcstr ext : movie_extensions)
        {
            strconcat(file, name, ext);
            if (FS.exist(path, "$game_textures$", file))
                return true;
        }
    }
    FS.update_path(path, "$game_sounds$", name);
    xr_strcat(path, ".ogg"); // для сообщения «нет файла»
    return false;
}

bool CSoundRender_Source::load(pcstr name)
{
    string_path fn, N;
    xr_strcpy(N, name);
#ifdef XR_PLATFORM_WINDOWS
    xr_strlwr(N);
#endif

    sound_name_strip(N);

    fname = N;

    const bool found = sound_file_find(fn, N);

#ifndef MASTER_GOLD
    if (!found)
    {
        Msg("~ %s: Can't find sound '%s'", __FUNCTION__, name);
#   ifdef _EDITOR
        FS.update_path(fn, "$game_sounds$", "$no_sound.ogg");
#   endif
    }
#endif

    if (FS.exist(fn))
    {
        if (LoadWave(fn))
            return true;
    }

    return false;
}

void CSoundRender_Source::unload()
{
    fTimeTotal = 0.0f;
    dwBytesTotal = 0;
}
