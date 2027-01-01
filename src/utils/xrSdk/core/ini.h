#pragma once
// Файлы .ltx игры: секции, наследование, #include (и по маске). Имена секций и ключей -- строчными, значения -- как в файле (cp1251).
#include "vfs.h"

#include <unordered_map>

namespace xrsdk
{
struct IniSection
{
    std::string name, file;
    int line = 0;
    std::vector<std::string> parents;
    std::vector<std::pair<std::string, std::string>> keys; // только свои, без родительских
};

class Ini
{
public:
    void load(const Vfs& vfs, const std::string& path); // «configs\system.ltx»
    const IniSection* find(std::string_view name) const;
    // Своё значение или унаследованное: последний родитель перекрывает прежних, как в движке.
    const std::string* value(std::string_view section, std::string_view key, int depth = 0) const;
    size_t size() const { return index.size(); }
    const std::vector<IniSection>& all() const { return sections; }

    std::vector<std::string> problems;

private:
    void parse(const Vfs& vfs, const std::string& path, int depth);
    std::vector<IniSection> sections;
    std::unordered_map<std::string, size_t> index;
};
} // namespace xrsdk
