#pragma once

#include "SoundRender_Source.h"

// Открытый на чтение звуковой файл: ogg vorbis -- libvorbisfile, остальное -- модуль xrMedia.
class CSoundRender_Stream
{
public:
    virtual ~CSoundRender_Stream() = default;

    // nullptr -- файл не звуковой или разобрать его нечем.
    static CSoundRender_Stream* open(pcstr path, SoundFormat format);

    // Настройки слышимости из самого файла. false -- их там нет.
    virtual bool read_info(SoundSourceInfo& info, pcstr name) const = 0;

    // Место и количество -- в отсчётах одного канала.
    [[nodiscard]] virtual u64 tell() const = 0;
    virtual void seek(u64 frame) = 0;
    virtual u32 read(void* dest, u32 frames) = 0; // меньше, чем просили, -- конец

    u32 samples_per_sec{};
    u16 channels{};
    u64 frames_total{};
};
