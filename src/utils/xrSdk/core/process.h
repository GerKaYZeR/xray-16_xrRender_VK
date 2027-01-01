#pragma once
// Запуск внешних программ (adb, ffmpeg, игра) без командной оболочки: имена с пробелами и кавычками безопасны.
#include "common.h"

#include <atomic>

namespace xrsdk
{
struct RunResult
{
    bool started = false;
    int code = -1;
    std::string output; // стандартный вывод и ошибки вместе
};
RunResult run(const std::vector<std::string>& args, const std::atomic<bool>* cancel = nullptr);

// Не ждать: вылет запущенной программы нас не касается.
bool start_detached(const std::vector<std::string>& args, const fs::path& folder, std::string& error);

struct Phone
{
    std::string id, model;
    bool ready = false; // false -- подключён, но отладка не разрешена
};
// adb ищется в PATH и в $ANDROID_HOME/platform-tools.
bool phones(std::vector<Phone>& out, std::string& error);
bool push_to_phone(const std::string& id, const fs::path& file, const std::string& folder, std::string& error, const std::atomic<bool>* cancel = nullptr);
std::string phone_folder(int game); // папка части на телефоне, номер -- как в Game
} // namespace xrsdk
