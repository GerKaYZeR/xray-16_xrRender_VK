#pragma once
// Выбор папки или файлов внутри окна: одинаково работает на Linux и Windows, без системных диалогов.
#include "common.h"

namespace xrsdk
{
class Picker
{
public:
    using Done = std::function<void(const std::vector<std::string>&)>;
    // good -- какие файлы показывать; пусто -- выбираем папку. Открывается на start, если она есть.
    void ask(const std::string& title, const std::string& start, std::function<bool(const std::string&)> good, Done done);
    void draw(); // каждый кадр на верхнем уровне
    bool opened() const { return active; }

private:
    void go(const fs::path& p);
    struct Item { std::string name; bool folder; u64 size; };
    std::string title, typed, problem;
    std::function<bool(const std::string&)> good;
    Done done;
    fs::path folder;
    std::vector<Item> items;
    std::vector<char> chosen;
    bool active = false, opening = false;
};
std::string home_folder();
} // namespace xrsdk
