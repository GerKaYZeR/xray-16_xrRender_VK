#pragma once
// Чужие звуки, ролики, картинки и модели через ffmpeg и Blender: на выходе то, что играет движок на любой платформе.
// Обе программы запускаются отдельно. Ищутся в XRSDK_FFMPEG и XRSDK_BLENDER, в папке tools рядом с SDK и в PATH.
#include "common.h"

#include <atomic>

namespace xrsdk
{
enum class ImportKind { none, picture, model, sound, video, copy };
ImportKind import_kind(std::string_view file_name);
const char* import_formats(); // что можно ввезти, одной строкой для сообщений

enum class Channels { automatic, mono, stereo }; // моно слышно из точки мира, стерео -- отовсюду

struct SoundOptions
{
    Channels channels = Channels::automatic; // короче 20 секунд -- моно, длиннее -- как было
    float distance = 50;                     // на сколько метров слышно
};

// Любой звук или звуковая дорожка ролика -> OGG Vorbis с меткой движка.
bool make_sound(const fs::path& source, const SoundOptions& o, bytes& ogg, std::string& error, const std::atomic<bool>* cancel);
// Метка движка в первом комментарии OGG: расстояния и громкость. Есть своя -- файл не меняется.
bool tag_sound(bytes& ogg, float distance);

struct Movie
{
    bytes mp4;    // H.264: телефон разбирает его видеоблоком
    bytes ogm;    // Theora: играет любая сборка движка, и без ffmpeg
    bytes poster; // PNG, стоп-кадр
    bytes sound;  // OGG, пусто -- ролик немой
};
bool make_movie(const fs::path& source, const SoundOptions& o, Movie& out, std::string& error, const std::atomic<bool>* cancel);

// Картинка любого вида -> PNG.
bool make_png(const fs::path& source, bytes& png, std::string& error, const std::atomic<bool>* cancel = nullptr);
bool make_png(const bytes& file, bytes& png, std::string& error);

// Модель -> folder/model.obj с картинками рядом, без окна Blender. Скрипты внутри чужого .blend не выполняются.
bool make_obj(const fs::path& source, const fs::path& folder, std::string& error, const std::atomic<bool>* cancel);

// Папка на один перевод: своя, закрытая от других, убирается сама.
struct TempFolder
{
    fs::path folder;
    TempFolder();
    ~TempFolder();
    TempFolder(const TempFolder&) = delete;
    TempFolder& operator=(const TempFolder&) = delete;
};
} // namespace xrsdk
