// Android: имена файлов -- UTF-8, а внутри движка кириллица -- windows-1251
// (имя сохранения «гроза» из поля ввода, имя устройства в префиксе сохранений).
// Байты cp1251 не UTF-8, и файловая система отвечала EPERM: сохранения не писались
// (3.10, S26: «Samsung S26 Ultra Дмитрия - quicksave»). Здесь, на границе с системой
// (ключи компоновщика --wrap), пути из движка переводятся cp1251 -> UTF-8, а имена из
// readdir -- UTF-8 -> cp1251, чтобы в списках сохранений кириллица читалась.
#include <errno.h>
#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

extern "C" {
FILE* __real_fopen(const char*, const char*);
int __real_open(const char*, int, ...);
int __real_openat(int, const char*, int, ...);
int __real_stat(const char*, struct stat*);
int __real_access(const char*, int);
int __real_rename(const char*, const char*);
int __real_unlink(const char*);
int __real_mkdir(const char*, mode_t);
int __real_rmdir(const char*);
int __real_utimensat(int, const char*, const struct timespec[2], int);
DIR* __real_opendir(const char*);
struct dirent* __real_readdir(DIR*);
}

namespace
{
// windows-1251, байты 0x80..0xBF -> Юникод (0 -- не определён). Раньше были только русские буквы: «і», «ї», «є», «ґ» (имя устройства,
// 18.11: «Разбiращкэ») превращались в «_» и сохранение не находилось.
const unsigned short kCp1251High[64] = {0x0402,0x0403,0x201A,0x0453,0x201E,0x2026,0x2020,0x2021,0x20AC,0x2030,0x0409,0x2039,0x040A,0x040C,0x040B,0x040F,0x0452,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,0x0000,0x2122,0x0459,0x203A,0x045A,0x045C,0x045B,0x045F,0x00A0,0x040E,0x045E,0x0408,0x00A4,0x0490,0x00A6,0x00A7,0x0401,0x00A9,0x0404,0x00AB,0x00AC,0x00AD,0x00AE,0x0407,0x00B0,0x00B1,0x0406,0x0456,0x0491,0x00B5,0x00B6,0x00B7,0x0451,0x2116,0x0454,0x00BB,0x0458,0x0405,0x0455,0x0457};

bool needs_conv(const char* s, bool* valid_utf8)
{
    bool high = false;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(s);
    bool valid = true;
    while (*p)
    {
        if (*p < 0x80) { ++p; continue; }
        high = true;
        int len = (*p & 0xE0) == 0xC0 ? 2 : (*p & 0xF0) == 0xE0 ? 3 : (*p & 0xF8) == 0xF0 ? 4 : 0;
        if (!len) { valid = false; ++p; continue; }
        int i = 1;
        for (; i < len && (p[i] & 0xC0) == 0x80; ++i) {}
        if (i != len) { valid = false; ++p; continue; }
        p += len;
    }
    *valid_utf8 = valid;
    return high;
}

// cp1251 -> UTF-8 для пути. По частям между «/»: часть, уже верная в UTF-8, остаётся как есть -- from_fs не трогает имена, которых
// в cp1251 не записать. Буфер на поток, четыре гнезда на вызов.
const char* to_fs(const char* path, int slot = 0)
{
    if (!path)
        return path;
    bool valid;
    if (!needs_conv(path, &valid) || valid)
        return path;
    static thread_local char buf[2][4096 * 2];
    char* o = buf[slot & 1];
    size_t n = 0;
    bool keep = false, start = true;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(path); *p && n + 4 < sizeof buf[0]; ++p)
    {
        if (start)
        {
            char part[NAME_MAX * 2];
            size_t len = 0;
            while (p[len] && p[len] != '/' && len + 1 < sizeof part) { part[len] = char(p[len]); ++len; }
            part[len] = 0;
            needs_conv(part, &keep);
        }
        start = *p == '/';
        if (keep) { o[n++] = char(*p); continue; }
        unsigned cp;
        if (*p < 0x80) cp = *p;
        else if (*p >= 0xC0) cp = 0x410 + (*p - 0xC0);
        else cp = kCp1251High[*p - 0x80] ? kCp1251High[*p - 0x80] : 0x5F;
        if (cp < 0x80) o[n++] = char(cp);
        else if (cp < 0x800) { o[n++] = char(0xC0 | (cp >> 6)); o[n++] = char(0x80 | (cp & 0x3F)); }
        else { o[n++] = char(0xE0 | (cp >> 12)); o[n++] = char(0x80 | ((cp >> 6) & 0x3F)); o[n++] = char(0x80 | (cp & 0x3F)); }
    }
    o[n] = 0;
    return o;
}

// UTF-8 -> cp1251 на месте (результат не длиннее исходного). Имя, в котором есть символ не из cp1251 («ö», «⧸», иероглифы), остаётся
// в UTF-8: с «_» вместо такого символа файл уже не открыть.
void from_fs(char* s)
{
    bool valid;
    if (!needs_conv(s, &valid) || !valid)
        return;
    char out[NAME_MAX * 2];
    size_t n = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p;)
    {
        if (n + 1 >= sizeof out)
            return;
        if (*p < 0x80) { out[n++] = char(*p++); continue; }
        unsigned cp; int len;
        if ((*p & 0xE0) == 0xC0) { cp = *p & 0x1F; len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = *p & 0x0F; len = 3; }
        else { cp = *p & 0x07; len = 4; }
        for (int i = 1; i < len; ++i) cp = (cp << 6) | (p[i] & 0x3F);
        p += len;
        if (cp >= 0x410 && cp <= 0x44F)
        {
            out[n++] = char(0xC0 + (cp - 0x410));
            continue;
        }
        unsigned i = 0;
        while (i < 64 && kCp1251High[i] != cp) ++i;
        if (i == 64)
            return;
        out[n++] = char(0x80 + i);
    }
    out[n] = 0;
    strcpy(s, out);
}
} // namespace

extern "C" {
FILE* __wrap_fopen(const char* p, const char* m) { return __real_fopen(to_fs(p), m); }
int __wrap_open(const char* p, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) { va_list a; va_start(a, flags); mode = va_arg(a, mode_t); va_end(a); }
    const char* c = to_fs(p);
    const int fd = __real_open(c, flags, mode);
    // Имя на диске с байтами не UTF-8 (мод, распакованный как есть): перевод в UTF-8 его не находит -- пробуем как есть
    if (fd < 0 && errno == ENOENT && c != p && !(flags & O_CREAT))
        return __real_open(p, flags, mode);
    return fd;
}
// open(path, flags) без режима FORTIFY превращает в __open_2 -- его --wrap=open не перехватывал, и файлы с русскими именами
// (мод: «item_с4.thm», 18.11) не открывались через CFileReader
int __wrap___open_2(const char* p, int flags) { return __wrap_open(p, flags); }
int __wrap_openat(int d, const char* p, int flags, ...)
{
    mode_t mode = 0;
    if ((flags & O_CREAT) || (flags & O_TMPFILE) == O_TMPFILE) { va_list a; va_start(a, flags); mode = va_arg(a, mode_t); va_end(a); }
    return __real_openat(d, to_fs(p), flags, mode);
}
int __wrap_stat(const char* p, struct stat* s) { return __real_stat(to_fs(p), s); }
int __wrap_access(const char* p, int m) { return __real_access(to_fs(p), m); }
int __wrap_rename(const char* a, const char* b) { return __real_rename(to_fs(a, 0), to_fs(b, 1)); }
int __wrap_unlink(const char* p) { return __real_unlink(to_fs(p)); }
int __wrap_mkdir(const char* p, mode_t m) { return __real_mkdir(to_fs(p), m); }
int __wrap_rmdir(const char* p) { return __real_rmdir(to_fs(p)); }
int __wrap_utimensat(int d, const char* p, const struct timespec t[2], int f) { return __real_utimensat(d, to_fs(p), t, f); }
DIR* __wrap_opendir(const char* p) { return __real_opendir(to_fs(p)); }
struct dirent* __wrap_readdir(DIR* d)
{
    dirent* e = __real_readdir(d);
    if (e)
        from_fs(e->d_name);
    return e;
}
}
