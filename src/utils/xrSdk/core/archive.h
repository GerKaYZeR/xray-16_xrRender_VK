#pragma once
// Архивы игры: .db, .db0...dbz, .xdb. Чтение всех трёх частей серии и запись новых.
#include "codec.h"

#include <atomic>
#include <map>
#include <mutex>

namespace xrsdk
{
struct Entry
{
    std::string name; // путь внутри архива, как записан, в cp1251
    u32 real = 0, packed = 0, crc = 0, at = 0;
};

class Archive
{
public:
    static std::shared_ptr<Archive> open(const fs::path& path, std::string& error);
    ~Archive();

    fs::path path;
    u64 size = 0;
    std::vector<Entry> entries;
    std::string root;                          // куда архив подключается: «gamedata\» или «gamedata\levels\zaton\»
    std::map<std::string, std::string> header; // секция [header]; в «Тени Чернобыля» её нет
    codec::Key key = codec::Key::none;
    bool auto_load = true;

    // Можно звать из разных потоков.
    bool read(size_t index, bytes& out) const;
    size_t read_head(size_t index, u8* out, size_t n) const;
    bool read_raw(u64 at, void* out, size_t n) const;

private:
    bool parse_toc(const bytes& toc);
    mutable std::mutex lock;
    FILE* file = nullptr;
};

struct Progress
{
    std::atomic<u64> done{ 0 }, total{ 0 };
    std::atomic<bool> cancel{ false };
    std::function<void(const std::string&)> log; // может позваться из рабочего потока

    void say(const std::string& s) const
    {
        if (log)
            log(s);
    }
};

struct PackItem
{
    std::string name; // путь внутри архива, utf-8
    std::function<bool(bytes&)> load;
    u64 size = 0;
};

struct PackOptions
{
    std::string entry_point = "$fs_root$\\gamedata\\";
    std::string creator;     // кто собрал, попадает в заголовок
    bool compress = true;
    u64 volume = 1900ull << 20; // больше -- следующий том: .db0, .db1...; места в архиве считаются 32-битными числами
};

// Пишет во временный файл и только целый ставит на место. made -- какие тома получились.
bool pack(std::vector<PackItem> items, const fs::path& out, const PackOptions& options, Progress& progress, std::vector<fs::path>& made,
    std::string& error);

struct VerifyResult
{
    u32 good = 0, bad = 0, no_crc = 0;
    std::vector<std::string> broken;
};
bool verify(const Archive& archive, Progress& progress, VerifyResult& result);
} // namespace xrsdk
