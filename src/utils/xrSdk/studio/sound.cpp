#include "sound.h"

#include <SDL.h>
#ifdef XRSDK_OGG
#include <vorbis/vorbisfile.h>
#endif

#include <algorithm>
#include <cmath>

namespace xrsdk
{
constexpr int RATE = 44100;

Sounds::Sounds()
{
    if (SDL_InitSubSystem(SDL_INIT_AUDIO))
        return;
    SDL_AudioSpec want{}, have{};
    want.freq = RATE;
    want.format = AUDIO_F32SYS;
    want.channels = 2;
    want.samples = 1024;
    want.callback = [](void* self, Uint8* out, int size) { mix(self, out, size); };
    want.userdata = this;
    device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (device)
        SDL_PauseAudioDevice(device, 0);
}

Sounds::~Sounds()
{
    if (device)
        SDL_CloseAudioDevice(device);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

void Sounds::mix(void* p, unsigned char* out, int size)
{
    Sounds& s = *static_cast<Sounds*>(p);
    float* to = reinterpret_cast<float*>(out);
    const size_t frames = size_t(size) / 8;
    std::fill(to, to + frames * 2, 0.f);
    std::lock_guard guard(s.lock);
    for (auto i = s.voices.begin(); i != s.voices.end();)
    {
        Voice& v = i->second;
        const float k = v.volume * v.loud, l = k * std::min(1.f, 1 - v.pan), r = k * std::min(1.f, 1 + v.pan);
        for (size_t f = 0; f < frames && v.at < v.mono.size(); ++f, ++v.at)
        {
            to[f * 2] += v.mono[v.at] * l;
            to[f * 2 + 1] += v.mono[v.at] * r;
        }
        i = v.at >= v.mono.size() ? s.voices.erase(i) : std::next(i);
    }
    for (size_t f = 0; f < frames * 2; ++f)
        to[f] = std::clamp(to[f], -1.f, 1.f);
}

bool Sounds::play([[maybe_unused]] u32 id, [[maybe_unused]] const std::string& name, [[maybe_unused]] const bytes& ogg, [[maybe_unused]] float volume, std::string& error)
{
#ifdef XRSDK_OGG
    struct Source { const bytes& data; size_t at = 0; } source{ ogg };
    ov_callbacks calls{};
    calls.read_func = [](void* to, size_t size, size_t n, void* p) -> size_t
    {
        Source& s = *static_cast<Source*>(p);
        const size_t take = std::min(size * n, s.data.size() - s.at);
        std::memcpy(to, s.data.data() + s.at, take);
        s.at += take;
        return size ? take / size : 0;
    };
    OggVorbis_File file;
    if (ov_open_callbacks(&source, &file, nullptr, 0, calls))
    {
        error = "не читается звук " + name;
        return false;
    }
    Voice v;
    v.name = name;
    v.volume = volume;
    std::vector<float> raw;
    int rate = RATE;
    for (;;)
    {
        float** pcm = nullptr;
        int section = 0;
        const long n = ov_read_float(&file, &pcm, 4096, &section);
        if (n == OV_HOLE)
            continue;
        if (n <= 0 || raw.size() > size_t(RATE) * 600)
            break;
        const vorbis_info* info = ov_info(&file, -1);
        rate = int(info->rate);
        for (long i = 0; i < n; ++i)
        {
            float sum = 0;
            for (int c = 0; c < info->channels; ++c)
                sum += pcm[c][i];
            raw.push_back(sum / float(info->channels));
        }
    }
    ov_clear(&file);
    const double step = double(rate) / RATE;
    for (double at = 0; size_t(at) + 1 < raw.size(); at += step)
        v.mono.push_back(raw[size_t(at)] + (raw[size_t(at) + 1] - raw[size_t(at)]) * float(at - std::floor(at)));
    std::lock_guard guard(lock);
    voices[id] = std::move(v);
    return true;
#else
    error = "xrStudio собран без vorbisfile, звуков в просмотре нет";
    return false;
#endif
}

void Sounds::stop(u32 id)
{
    std::lock_guard guard(lock);
    voices.erase(id);
}

void Sounds::place(u32 id, float loud, float pan)
{
    std::lock_guard guard(lock);
    if (const auto v = voices.find(id); v != voices.end())
    {
        v->second.loud = loud;
        v->second.pan = pan;
    }
}

std::vector<std::string> Sounds::playing() const
{
    std::lock_guard guard(lock);
    std::vector<std::string> r;
    for (const auto& [id, v] : voices)
        r.push_back(v.name);
    return r;
}
} // namespace xrsdk
