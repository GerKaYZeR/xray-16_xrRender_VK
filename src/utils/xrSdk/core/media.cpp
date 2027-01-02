#include "media.h"
#include "builtin.h"
#include "process.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <map>
#include <random>
#if defined(_WIN32)
#define NOMINMAX
#include <windows.h>
#endif

namespace xrsdk
{
ImportKind import_kind(std::string_view name)
{
    static const std::map<std::string, ImportKind> kinds = []
    {
        std::map<std::string, ImportKind> m;
        for (const char* e : { ".png", ".tga", ".jpg", ".jpeg", ".jfif", ".bmp", ".webp", ".tif", ".tiff", ".psd", ".exr", ".hdr", ".avif", ".jp2", ".ppm", ".pcx" })
            m[e] = ImportKind::picture;
        for (const char* e : { ".obj", ".glb", ".gltf", ".fbx", ".blend", ".stl", ".ply", ".dae", ".usd", ".usda", ".usdc", ".usdz", ".abc" })
            m[e] = ImportKind::model;
        for (const char* e : { ".ogg", ".mp3", ".wav", ".flac", ".m4a", ".aac", ".opus", ".wma", ".aif", ".aiff", ".ac3", ".mka", ".amr" })
            m[e] = ImportKind::sound;
        for (const char* e : { ".mp4", ".webm", ".mkv", ".mov", ".avi", ".m4v", ".mpg", ".mpeg", ".wmv", ".flv", ".ogv", ".ogm", ".bik", ".3gp", ".ts", ".gif" })
            m[e] = ImportKind::video;
        for (const char* e : { ".dds", ".ogf", ".ltx", ".xml", ".script" })
            m[e] = ImportKind::copy;
        return m;
    }();
    const auto k = kinds.find(file_ext(name));
    return k == kinds.end() ? ImportKind::none : k->second;
}

const char* import_formats()
{
    return "картинки PNG, JPEG, TGA, BMP, WebP, TIFF, PSD, EXR; модели GLB, glTF, FBX, BLEND, OBJ, STL, PLY; "
           "звук MP3, WAV, OGG, FLAC, M4A, OPUS; видео MP4, WebM, MKV, MOV, AVI, GIF; файлы движка DDS, OGF, LTX, XML, SCRIPT";
}

namespace
{
fs::path own_folder()
{
    std::error_code ec;
#if defined(_WIN32)
    wchar_t name[32768];
    const DWORD n = GetModuleFileNameW(nullptr, name, DWORD(std::size(name)));
    return fs::path(std::wstring(name, n)).parent_path();
#else
    return fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

std::string tool(const char* name, const char* variable)
{
    if (const char* set = std::getenv(variable); set && *set)
        return set;
    std::error_code ec;
    for (const char* tail : { "", ".exe" })
        if (const fs::path p = own_folder() / "tools" / (std::string(name) + tail); fs::is_regular_file(p, ec))
            return path_utf8(p);
    return name;
}

std::string utf8_cut(std::string s) // не длиннее трёхсот и не посреди буквы
{
    if (s.size() > 300)
    {
        size_t n = 300;
        while (n && (u8(s[n]) & 0xC0) == 0x80)
            --n;
        s = s.substr(0, n) + "...";
    }
    return s;
}

// ffmpeg, наоборот, называет причину первой.
std::string first_line(const std::string& s)
{
    const std::string t = trim(s);
    return utf8_cut(t.substr(0, t.find('\n')));
}

// Для человека -- строка с причиной, а не вся простыня: у Python это последняя «ТакаяError: ...», у остальных -- последняя.
std::string reason(const std::string& s)
{
    std::string line, python;
    for (size_t a = 0; a < s.size();)
    {
        const size_t b = std::min(s.find('\n', a), s.size());
        if (const std::string t = trim(s.substr(a, b - a)); !t.empty())
        {
            line = t;
            if (const size_t e = t.find("Error: "); e != std::string::npos && e && isalpha(u8(t[e - 1])) && t.find(' ') > e)
                python = t.find("Python:") == std::string::npos ? t.substr(e + 7) : python;
        }
        a = b + 1;
    }
    return utf8_cut(python.empty() ? line : python);
}

// «file:» -- чтобы имя с двоеточием не стало адресом; из сети и чужих протоколов ничего не берём.
std::string input(const fs::path& p) { return "file:" + path_utf8(fs::absolute(p)); }

bool ffmpeg(const fs::path& source, const std::vector<std::string>& options, const fs::path& to, bytes& out, std::string& error, const std::atomic<bool>* cancel)
{
    std::vector<std::string> args{ tool("ffmpeg", "XRSDK_FFMPEG"), "-nostdin", "-hide_banner", "-v", "error", "-y", "-protocol_whitelist", "file", "-i", input(source) };
    args.insert(args.end(), options.begin(), options.end());
    args.push_back(input(to));
    const RunResult r = run(args, cancel);
    if (cancel && *cancel)
        error = "отменено";
    else if (!r.started)
        error = "нужна программа ffmpeg: поставьте её или положите в папку tools рядом с SDK";
    else if (r.code || !read_file(to, out) || out.empty())
        error = "ffmpeg не разобрал файл: " + first_line(r.output);
    else
        return true;
    return false;
}

struct Streams
{
    bool video = false, audio = false;
    double seconds = 0;
};
bool probe(const fs::path& source, Streams& s, std::string& error)
{
    const RunResult r = run({ tool("ffprobe", "XRSDK_FFPROBE"), "-hide_banner", "-v", "error", "-protocol_whitelist", "file", "-show_entries",
        "stream=codec_type:stream_disposition=attached_pic:format=duration", "-of", "compact", input(source) });
    if (!r.started)
    {
        error = "нужны программы ffmpeg и ffprobe: поставьте их или положите в папку tools рядом с SDK";
        return false;
    }
    for (size_t a = 0; a < r.output.size();)
    {
        const size_t b = std::min(r.output.find('\n', a), r.output.size());
        const std::string line = r.output.substr(a, b - a);
        s.audio = s.audio || line.find("codec_type=audio") != std::string::npos;
        // Обложка альбома -- тоже «видео», но не ролик.
        s.video = s.video || (line.find("codec_type=video") != std::string::npos && line.find("attached_pic=1") == std::string::npos);
        if (const size_t d = line.find("duration="); d != std::string::npos)
            s.seconds = std::atof(line.c_str() + d + 9);
        a = b + 1;
    }
    if (r.code || (!s.video && !s.audio))
        error = r.code ? "не открывается: " + reason(r.output) : "в файле нет ни звука, ни видео";
    return error.empty();
}

bool sound(const fs::path& source, const Streams& s, const SoundOptions& o, bytes& ogg, std::string& error, const std::atomic<bool>* cancel)
{
    TempFolder temp;
    std::vector<std::string> options{ "-map", "0:a:0", "-vn", "-map_metadata", "-1", "-c:a", "libvorbis", "-q:a", "5", "-ar", "44100" };
    const bool mono = o.channels == Channels::mono || (o.channels == Channels::automatic && s.seconds > 0 && s.seconds < 20);
    options.insert(options.end(), { "-af", mono ? "aformat=channel_layouts=mono" : o.channels == Channels::stereo ? "aformat=channel_layouts=stereo"
                                                                                                               : "aformat=channel_layouts=mono|stereo" });
    options.insert(options.end(), { "-f", "ogg" });
    if (!ffmpeg(source, options, temp.folder / "sound.ogg", ogg, error, cancel))
        return false;
    tag_sound(ogg, o.distance);
    return true;
}

u32 ogg_crc(const u8* p, size_t n)
{
    u32 crc = 0;
    for (size_t i = 0; i < n; ++i)
    {
        crc ^= u32(p[i]) << 24;
        for (int k = 0; k < 8; ++k)
            crc = crc & 0x80000000u ? (crc << 1) ^ 0x04C11DB7u : crc << 1;
    }
    return crc;
}

struct Page
{
    size_t at = 0, head = 0, size = 0; // место в файле, заголовок с таблицей, всё вместе
};
bool page_at(const bytes& f, size_t at, Page& p)
{
    if (at + 27 > f.size() || std::memcmp(&f[at], "OggS", 4))
        return false;
    p.at = at;
    p.head = 27 + f[at + 26];
    if (at + p.head > f.size())
        return false;
    p.size = p.head;
    for (size_t i = 27; i < p.head; ++i)
        p.size += f[at + i];
    return at + p.size <= f.size();
}

void put32(bytes& b, u32 v)
{
    for (int i = 0; i < 4; ++i)
        b.push_back(u8(v >> (i * 8)));
}
u32 get32(const bytes& b, size_t at) { return at + 4 <= b.size() ? b[at] | b[at + 1] << 8 | b[at + 2] << 16 | u32(b[at + 3]) << 24 : 0; }

void seal(u8* page, size_t size, u32 number)
{
    for (int i = 0; i < 4; ++i)
        page[18 + i] = u8(number >> (i * 8)), page[22 + i] = 0;
    const u32 crc = ogg_crc(page, size);
    for (int i = 0; i < 4; ++i)
        page[22 + i] = u8(crc >> (i * 8));
}
} // namespace

bool tag_sound(bytes& ogg, float distance)
{
    // Заголовок Vorbis -- три пакета: первый на своей странице, второй (комментарии) и третий -- на следующих.
    Page page;
    if (!page_at(ogg, 0, page) || page.size < page.head + 7 || std::memcmp(&ogg[page.head], "\1vorbis", 7))
        return false;
    const u32 serial = get32(ogg, 14);
    const size_t first = page.size;
    std::vector<bytes> packets(1);
    size_t rest = first;
    while (packets.size() < 3)
    {
        if (!page_at(ogg, rest, page) || get32(ogg, rest + 14) != serial)
            return false; // несколько дорожек вперемешку: не трогаем
        size_t at = rest + page.head;
        for (size_t i = 27; i < page.head; ++i)
        {
            const u8 n = ogg[rest + i];
            if (packets.size() == 3)
                return false; // после заголовка на той же странице уже звук -- так не положено
            packets.back().insert(packets.back().end(), ogg.begin() + at, ogg.begin() + at + n);
            at += n;
            if (n < 255)
                packets.emplace_back();
        }
        rest += page.size;
    }
    bytes& comment = packets[0];
    if (comment.size() < 15 || std::memcmp(comment.data(), "\3vorbis", 7))
        return false;
    const size_t vendor = get32(comment, 7), list = 11 + vendor;
    if (vendor > comment.size() || list + 4 > comment.size())
        return false;
    if (get32(comment, list) && get32(comment, list + 4) >= 24)
        if (const u32 version = get32(comment, list + 8); version >= 1 && version <= 3)
            return true;
    bytes tagged(comment.begin(), comment.begin() + list);
    put32(tagged, 1);
    put32(tagged, 24);
    const auto real = [&](float v)
    {
        u32 u;
        std::memcpy(&u, &v, 4);
        put32(tagged, u);
    };
    put32(tagged, 3); // версия метки
    real(std::max(distance / 25, 0.5f)); // до этого расстояния -- в полную силу
    real(distance);
    real(1);
    put32(tagged, 0);
    real(distance); // докуда слышат сталкеры
    tagged.push_back(1);

    bytes out(ogg.begin(), ogg.begin() + first);
    bytes lacing, body;
    std::vector<bool> ends; // пакет кончается на этом куске
    for (const bytes* p : { &tagged, &packets[1] })
    {
        for (size_t i = 0; i < p->size() / 255; ++i)
            lacing.push_back(255), ends.push_back(false);
        lacing.push_back(u8(p->size() % 255)), ends.push_back(true);
        body.insert(body.end(), p->begin(), p->end());
    }
    u32 number = 1;
    for (size_t i = 0, at = 0; i < lacing.size();)
    {
        const size_t n = std::min<size_t>(255, lacing.size() - i), begin = out.size();
        bool end = false;
        size_t size = 0;
        for (size_t k = 0; k < n; ++k)
            size += lacing[i + k], end = end || ends[i + k];
        out.insert(out.end(), { 'O', 'g', 'g', 'S', 0, u8(i && !ends[i - 1] ? 1 : 0) });
        out.insert(out.end(), 8, end ? 0 : 0xFF);
        put32(out, serial);
        out.insert(out.end(), 8, 0);
        out.push_back(u8(n));
        out.insert(out.end(), lacing.begin() + i, lacing.begin() + i + n);
        out.insert(out.end(), body.begin() + at, body.begin() + at + size);
        seal(&out[begin], out.size() - begin, number++);
        i += n, at += size;
    }
    for (; rest < ogg.size(); rest += page.size)
    {
        if (!page_at(ogg, rest, page) || get32(ogg, rest + 14) != serial)
            return false;
        const size_t begin = out.size();
        out.insert(out.end(), ogg.begin() + rest, ogg.begin() + rest + page.size);
        seal(&out[begin], page.size, number++);
    }
    ogg = std::move(out);
    return true;
}

bool make_sound(const fs::path& source, const SoundOptions& o, bytes& ogg, std::string& error, const std::atomic<bool>* cancel)
{
    Streams s;
    if (!probe(source, s, error))
        return false;
    if (!s.audio)
    {
        error = "в файле нет звука";
        return false;
    }
    return sound(source, s, o, ogg, error, cancel);
}

bool make_movie(const fs::path& source, const SoundOptions& o, Movie& out, std::string& error, const std::atomic<bool>* cancel)
{
    Streams s;
    if (!probe(source, s, error))
        return false;
    if (s.audio && !sound(source, s, o, out.sound, error, cancel))
        return false;
    if (!s.video)
        return true; // mp4 с одной музыкой
    // Стороны -- степени двойки: в таких текстурах движок хранит Theora, иначе по краям были бы поля. Пропорции на предмете
    // задаёт его развёртка, а не картинка.
    const auto power = [](const char* side) { return format("min(2048,max(16,pow(2,round(log(%s)/log(2)))))", side); };
    const std::string scale = "scale=w='" + power("iw") + "':h='" + power("ih") + "':flags=lanczos,setsar=1";
    TempFolder temp;
    return ffmpeg(source, { "-map", "0:V:0", "-map", "0:a:0?", "-map_metadata", "-1", "-vf", scale + ",format=yuv420p", "-c:v", "libx264", "-preset", "medium", "-crf", "20",
                              "-c:a", "aac", "-b:a", "160k", "-ac", "2", "-movflags", "+faststart" },
               temp.folder / "movie.mp4", out.mp4, error, cancel) &&
        ffmpeg(source, { "-map", "0:V:0", "-an", "-map_metadata", "-1", "-vf", scale + ",format=yuv420p", "-c:v", "libtheora", "-q:v", "8", "-g", "64", "-f", "ogg" },
            temp.folder / "movie.ogm", out.ogm, error, cancel) &&
        ffmpeg(source, { "-map", "0:V:0", "-vf", "thumbnail=50," + scale, "-frames:v", "1", "-pix_fmt", "rgba", "-update", "1" }, temp.folder / "poster.png", out.poster, error, cancel);
}

bool make_png(const fs::path& source, bytes& png, std::string& error, const std::atomic<bool>* cancel)
{
    TempFolder temp;
    return ffmpeg(source, { "-map", "0:v:0", "-frames:v", "1", "-pix_fmt", "rgba", "-update", "1" }, temp.folder / "picture.png", png, error, cancel);
}

bool make_png(const bytes& file, bytes& png, std::string& error)
{
    TempFolder temp;
    const fs::path p = temp.folder / "picture"; // вид ffmpeg узнаёт по содержимому
    return write_file(p, file, error) && make_png(p, png, error);
}

TempFolder::TempFolder()
{
    std::random_device random;
    std::error_code ec;
    for (int i = 0; i < 16 && folder.empty(); ++i)
        if (const fs::path p = fs::temp_directory_path(ec) / format("xrsdk-%08x%08x", u32(random()), u32(random())); fs::create_directory(p, ec))
        {
            folder = p;
            fs::permissions(p, fs::perms::owner_all, ec);
        }
}

TempFolder::~TempFolder()
{
    std::error_code ec;
    if (!folder.empty())
        fs::remove_all(folder, ec);
}

bool make_obj(const fs::path& source, const fs::path& folder, std::string& error, const std::atomic<bool>* cancel)
{
    const fs::path script = folder / "to_obj.py";
    if (!write_file(script, builtin("to_obj.py"), error))
        return false;
    const RunResult r = run({ tool("blender", "XRSDK_BLENDER"), "--background", "--factory-startup", "--disable-autoexec", "--python-exit-code", "4", "--python", path_utf8(script),
                                "--", path_utf8(fs::absolute(source)), path_utf8(folder) },
        cancel);
    std::error_code ec;
    if (cancel && *cancel)
        error = "отменено";
    else if (!r.started)
        error = "для таких моделей нужен Blender: поставьте его (blender.org) или сохраните модель в GLB";
    else if (const size_t own = r.output.find("XRSDK: "); own != std::string::npos)
        error = r.output.substr(own + 7, r.output.find('\n', own) - own - 7);
    else if (r.code || !fs::exists(folder / "model.obj", ec))
        error = "Blender не открыл модель: " + reason(r.output);
    else
        return true;
    return false;
}
} // namespace xrsdk
