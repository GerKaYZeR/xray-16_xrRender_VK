#pragma once
// Общие мелочи ядра SDK: байты, строки, кодировка игры (cp1251), чтение и запись файлов.
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xrsdk
{
namespace fs = std::filesystem;
using u8 = std::uint8_t;
using u16 = std::uint16_t;
using s16 = std::int16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;
using bytes = std::vector<u8>;

std::string lower(std::string_view s); // только латиница: имена в архивах игры латинские
std::string game_path(std::string_view s); // «Textures/Act\X.dds» -> «textures\act\x.dds»
std::string trim(std::string_view s);
bool ends_with(std::string_view s, std::string_view tail);
std::string file_ext(std::string_view name); // «.dds», строчными; нет расширения -- пусто
std::string file_name(std::string_view name); // последняя часть пути, разделитель любой
std::string format(const char* text, ...);
std::string human_size(u64 size);

std::string cp1251_to_utf8(std::string_view s);
std::string utf8_to_cp1251(std::string_view s); // чего нет в cp1251 -- «?»
std::string path_utf8(const fs::path& p);
fs::path utf8_path(std::string_view s);

bool read_file(const fs::path& path, bytes& out);
// Сначала во временный файл рядом, потом переименование: обрыв записи не портит прежний файл.
bool write_file(const fs::path& path, const void* data, size_t size, std::string& error);
inline bool write_file(const fs::path& path, const bytes& data, std::string& error) { return write_file(path, data.data(), data.size(), error); }

u32 crc32(const void* data, size_t size);

// Чтение двоичных данных с проверкой границ: за концом -- нули и ok == false.
struct Reader
{
    const u8* data = nullptr;
    size_t size = 0, pos = 0;
    bool ok = true;

    Reader() = default;
    Reader(const void* d, size_t n) : data(static_cast<const u8*>(d)), size(n) {}
    explicit Reader(const bytes& b) : Reader(b.data(), b.size()) {}

    size_t left() const { return size - pos; }
    bool eof() const { return pos >= size; }
    const u8* skip(size_t n)
    {
        if (n > left())
        {
            ok = false;
            pos = size;
            return nullptr;
        }
        const u8* p = data + pos;
        pos += n;
        return p;
    }
    template <typename T>
    T get()
    {
        T v{};
        if (const u8* p = skip(sizeof(T)))
            std::memcpy(&v, p, sizeof(T));
        return v;
    }
    std::string text() // до нуля
    {
        std::string s;
        while (pos < size && data[pos])
            s += char(data[pos++]);
        if (pos < size)
            ++pos;
        else
            ok = false;
        return s;
    }
    // Блок «номер, длина, тело» из файлов движка; сжатые (старший бит номера) сюда не попадают.
    bool chunk(u32 id, Reader& out) const;
    bool next_chunk(u32& id, Reader& out);
};
} // namespace xrsdk
