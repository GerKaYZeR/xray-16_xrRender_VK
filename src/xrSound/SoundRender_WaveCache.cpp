#include "stdafx.h"

#include "SoundRender_WaveCache.h"

#include "xrCore/Threading/TaskManager.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <string>
#include <unordered_map>
#include <sys/stat.h>

namespace WaveCache
{
namespace
{
constexpr u32 MAGIC = 0x31474f57; // "WOG1", при смене WaveHead -- другой
constexpr u32 MAX_COUNT = 65536;
constexpr pcstr FILE_NAME = "cdb_cache" DELIMITER "sound_info.bin";

std::mutex lock;
std::unordered_map<u64, WaveHead> heads;
bool loaded = false;
bool changed = false;
u32 last_add = 0;
std::atomic_bool writing{ false };

u32 now_ms()
{
    using namespace std::chrono;
    return u32(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

std::string file_path()
{
    string_path path;
    FS.update_path(path, "$app_data_root$", FILE_NAME);
    for (char* c = path; *c; ++c)
        if (*c == '\\')
            *c = '/';
#if defined(XR_PLATFORM_ANDROID)
    if (char* slash = strrchr(path, '/'))
    {
        *slash = 0;
        ::mkdir(path, 0770);
        *slash = '/';
    }
#endif
    return path;
}

// Мимо файловой системы движка: запись идёт с рабочего потока, реестр файлов она не трогает.
void load()
{
    loaded = true;
    FILE* file = std::fopen(file_path().c_str(), "rb");
    if (!file)
        return;
    u32 head[3]{};
    xr_vector<WaveHead> list;
    if (std::fread(head, sizeof head, 1, file) == 1 && head[0] == MAGIC && head[2] <= MAX_COUNT)
    {
        list.resize(head[2]);
        const size_t bytes = list.size() * sizeof(WaveHead);
        if (std::fread(list.data(), 1, bytes, file) != bytes || crc32(list.data(), bytes) != head[1])
            list.clear();
    }
    std::fclose(file);
    heads.reserve(list.size());
    for (const WaveHead& item : list)
        heads.emplace(item.key, item);
    Msg("* Звук: сведения о %zu файлах взяты из кэша", heads.size());
}
} // namespace

u64 key_of(pcstr path)
{
    const auto* file = FS.GetFileDesc(path);
    if (!file)
        return 0;
    u64 hash = 14695981039346656037ull;
    const auto mix = [&hash](const void* data, size_t size)
    {
        for (const u8* p = static_cast<const u8*>(data); size--; ++p)
            hash = (hash ^ *p) * 1099511628211ull;
    };
    mix(path, xr_strlen(path));
    mix(&file->crc, sizeof file->crc);
    mix(&file->size_real, sizeof file->size_real);
    mix(&file->modif, sizeof file->modif);
    return hash ? hash : 1;
}

bool find(u64 key, WaveHead& head)
{
    std::lock_guard guard(lock);
    if (!loaded)
        load();
    const auto it = heads.find(key);
    if (it == heads.end())
        return false;
    head = it->second;
    return true;
}

void add(const WaveHead& head)
{
    std::lock_guard guard(lock);
    if (heads.size() >= MAX_COUNT)
        heads.clear();
    heads.insert_or_assign(head.key, head);
    changed = true;
    last_add = now_ms();
}

void flush()
{
    if (writing.load(std::memory_order_acquire))
        return;
    xr_vector<WaveHead> copy;
    {
        std::unique_lock guard(lock, std::try_to_lock);
        if (!guard.owns_lock() || !changed || now_ms() - last_add < 4000)
            return;
        changed = false;
        copy.reserve(heads.size());
        for (const auto& [key, head] : heads)
            copy.push_back(head);
    }
    writing.store(true, std::memory_order_release);
    TaskScheduler->AddTask([list = std::move(copy), path = file_path()]
    {
        const std::string temp = path + ".tmp";
        if (FILE* file = std::fopen(temp.c_str(), "wb"))
        {
            const size_t bytes = list.size() * sizeof(WaveHead);
            const u32 head[3] = { MAGIC, crc32(list.data(), bytes), u32(list.size()) };
            const bool ok = std::fwrite(head, sizeof head, 1, file) == 1 && std::fwrite(list.data(), 1, bytes, file) == bytes;
            if (std::fclose(file) == 0 && ok)
                std::rename(temp.c_str(), path.c_str());
            else
                std::remove(temp.c_str());
        }
        writing.store(false, std::memory_order_release);
    });
}
} // namespace WaveCache
