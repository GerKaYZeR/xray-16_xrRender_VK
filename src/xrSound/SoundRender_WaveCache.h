#pragma once

#include "SoundRender_Source.h"

// К113. Сведения о звуках: частота, каналы, длина, громкость и дальность. Раньше ради них открывался и разбирался каждый файл
// .ogg: у первого НПС группировки это сотни файлов озвучки, 170-490 мс. Теперь один раз, дальше -- из файла кэша. Запись
// относится к тому же содержимому: в ключе путь, контрольная сумма, размер и время файла.
struct WaveHead
{
    u64 key;
    u64 samples;
    u32 rate;
    u32 channels;
    SoundSourceInfo info;
};

namespace WaveCache
{
u64 key_of(pcstr path); // 0 -- файла нет
bool find(u64 key, WaveHead& head);
void add(const WaveHead& head);
void flush(); // раз в кадр: пишет файл, когда новых звуков не было несколько секунд
}
