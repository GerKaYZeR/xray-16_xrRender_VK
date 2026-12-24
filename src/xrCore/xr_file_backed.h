#pragma once
// Данные, которые после загрузки только читаются (коллизия уровня, узлы ИИ-сетки), держим не в куче, а в
// отображении удалённого временного файла. В память процесса попадают лишь те страницы, к которым игра
// обращается, и система может забрать их без сжатия и подкачки: читаются снова из файла. Содержимое то же.
#include <cstddef>

#if defined(__ANDROID__) || (defined(__APPLE__) && defined(__aarch64__))
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace xr_file_backed
{
#if defined(__ANDROID__) || (defined(__APPLE__) && defined(__aarch64__))
inline bool temp_path(char* out, size_t size)
{
#if defined(__ANDROID__)
    // Внутренняя папка приложения: имя пакета -- из командной строки процесса.
    char name[256]{};
    FILE* f = fopen("/proc/self/cmdline", "rb");
    if (!f)
        return false;
    const size_t got = fread(name, 1, sizeof(name) - 1, f);
    fclose(f);
    if (!got || !name[0])
        return false;
    if (char* colon = strchr(name, ':'))
        *colon = 0;
    const int n = snprintf(out, size, "/data/user/%u/%s/cache/xr_pages_XXXXXX", unsigned(getuid() / 100000), name);
#else
    const char* dir = getenv("TMPDIR");
    if (!dir || !dir[0])
        return false;
    const int n = snprintf(out, size, "%s/xr_pages_XXXXXX", dir);
#endif
    return n > 0 && size_t(n) < size;
}

// Копия данных в отображении файла; nullptr -- не вышло (нет места и т.п.), тогда остаётся куча.
inline void* copy(const void* data, size_t size)
{
    char path[512];
    if (!data || !size || !temp_path(path, sizeof(path)))
        return nullptr;
    const int fd = mkstemp(path);
    if (fd < 0)
        return nullptr;
    unlink(path); // место освободится само вместе с отображением, мусора после вылета не остаётся
    const char* p = static_cast<const char*>(data);
    size_t left = size;
    while (left)
    {
        const ssize_t n = write(fd, p, left);
        if (n <= 0)
        {
            close(fd);
            return nullptr;
        }
        p += n;
        left -= size_t(n);
    }
    fsync(fd); // страницы сразу чистые: системе не придётся писать их, когда понадобится память
    void* mapped = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0);
    close(fd);
    return mapped == MAP_FAILED ? nullptr : mapped;
}

inline void release(void* mapped, size_t size) { munmap(mapped, size); }

// Кусок для собственного распределителя: изменения уходят в файл, поэтому страницы тоже можно отдать системе.
// Место на диске занимается сразу: иначе запись при полной памяти роняла бы игру (SIGBUS).
inline void* segment(size_t size)
{
#if defined(__ANDROID__)
    char path[512];
    if (!temp_path(path, sizeof(path)))
        return nullptr;
    const int fd = mkstemp(path);
    if (fd < 0)
        return nullptr;
    unlink(path);
    if (posix_fallocate(fd, 0, off_t(size)) != 0)
    {
        close(fd);
        return nullptr;
    }
    void* mapped = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    close(fd);
    return mapped == MAP_FAILED ? nullptr : mapped;
#else
    (void)size;
    return nullptr;
#endif
}
#else
inline void* copy(const void*, size_t) { return nullptr; }
inline void release(void*, size_t) {}
inline void* segment(size_t) { return nullptr; }
#endif
} // namespace xr_file_backed
