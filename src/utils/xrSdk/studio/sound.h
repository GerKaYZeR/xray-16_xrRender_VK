#pragma once
// Звуки игры (.ogg) для пробы скриптов: громкость и сторона -- по месту предмета.
#include "common.h"

#include <map>

namespace xrsdk
{
class Sounds
{
public:
    Sounds();
    ~Sounds();
    bool play(u32 id, const std::string& name, const bytes& ogg, float volume, std::string& error);
    void stop(u32 id);
    void place(u32 id, float loud, float pan); // pan: -1 слева, 1 справа
    std::vector<std::string> playing() const;

private:
    struct Voice
    {
        std::string name;
        std::vector<float> mono;
        size_t at = 0;
        float volume = 1, loud = 1, pan = 0;
    };
    static void mix(void* self, unsigned char* out, int size);
    mutable std::mutex lock;
    std::map<u32, Voice> voices;
    u32 device = 0;
};
} // namespace xrsdk
