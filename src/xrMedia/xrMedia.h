#pragma once
//
// xrMedia -- отдельная библиотека разбора видео и звука на ffmpeg (LGPL).
//
// Граница с движком -- чистый C без типов ffmpeg и без типов движка: библиотеку можно заменить, не пересобирая
// игру (этого требует LGPL), выбросить (движок останется при ogg, ogm и аппаратном mp4) или взять в другую программу.
//
// Один открытый файл -- один поток вызовов. Разные файлы независимы и могут читаться из разных потоков.
//
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define XR_MEDIA_API_VERSION 1

// Откуда читать. Модуль сам файлов не открывает: у движка они лежат и в архивах.
typedef struct xr_media_io
{
    void* user;
    int32_t (*read)(void* user, void* dest, int32_t size); // прочитано байт, 0 -- конец
    int64_t (*tell)(void* user);
    void (*seek)(void* user, int64_t position);
    int64_t size;
} xr_media_io;

typedef struct xr_media_audio xr_media_audio;
typedef struct xr_media_video xr_media_video;

typedef struct xr_media_audio_info
{
    uint32_t sample_rate;
    uint32_t channels; // 1 или 2: многоканальный звук сводится в стерео
    uint64_t frames; // длина в отсчётах одного канала; у файлов без точного заголовка -- оценка
} xr_media_audio_info;

typedef struct xr_media_video_info
{
    uint32_t width, height;
    uint32_t duration_ms;
    const char* codec; // живёт, пока открыт ролик
} xr_media_video_info;

enum
{
    XR_MEDIA_PIXELS_BGRA = 0, // байты B, G, R, A
    XR_MEDIA_PIXELS_YUV = 1, // байты V, U, Y, 255 -- для шейдера yuv2rgb (BT.601, телевизионный диапазон)
};

typedef struct xr_media_api
{
    uint32_t version; // XR_MEDIA_API_VERSION
    const char* description;

    // error -- сюда кладётся текст ошибки, если вернулся NULL.
    // float_samples: 1 -- float, 0 -- int16; каналы вперемежку.
    xr_media_audio* (*audio_open)(const xr_media_io* io, int float_samples, xr_media_audio_info* info, char* error, uint32_t error_size);
    // Значение метки файла (ID3, Vorbis comment, ...) или NULL. Строка живёт до следующего audio_seek.
    const char* (*audio_tag)(xr_media_audio* audio, const char* key);
    uint64_t (*audio_tell)(const xr_media_audio* audio);
    int (*audio_seek)(xr_media_audio* audio, uint64_t frame); // 0 -- точно до отсчёта; в середину -- у WMA и Opus погрешность до 0,1 с
    uint32_t (*audio_read)(xr_media_audio* audio, void* dest, uint32_t frames); // меньше, чем просили, -- конец
    void (*audio_close)(xr_media_audio* audio);

    // threads: 0 -- по числу ядер.
    xr_media_video* (*video_open)(const xr_media_io* io, int threads, xr_media_video_info* info, char* error, uint32_t error_size);
    // Следующий кадр: 1 -- есть, его время в time_ms; 0 -- ролик кончился.
    int (*video_next)(xr_media_video* video, int64_t* time_ms);
    // Последний кадр из video_next -- в точки: width*height по 4 байта, строки без зазоров.
    int (*video_convert)(xr_media_video* video, int pixels, void* dest);
    int (*video_rewind)(xr_media_video* video);
    void (*video_close)(xr_media_video* video);
} xr_media_api;

// Единственная функция библиотеки. NULL -- такую версию интерфейса библиотека не знает.
typedef const xr_media_api* (*xr_media_get_api_fn)(uint32_t version);

#ifdef __cplusplus
}
#endif
