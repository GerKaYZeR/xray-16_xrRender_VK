#pragma once
// Скрипты предметов: один файл .script на предмет, функции near, use, hit... Общая часть -- одна и та же в игре и в просмотре.
#include "project.h"

namespace xrsdk
{
std::string script_template(const std::string& title); // заготовка для нового предмета, utf-8

// Разобрать текст, не выполняя. Без Lua в сборке -- всегда true.
bool check_script(const std::string& text, int& line, std::string& error);

// Lua-часть, которой всё равно, где она работает: события, таймеры, методы self. Ждёт таблицу host.
extern const char* const script_core;

// Положить в мод sdk_object.script и крючок в bind_physic_object.script, чтобы игра узнала о скриптах предметов.
bool connect_scripts(const Vfs& vfs, const Project& p, std::string& error);
// Проект мог быть сделан прежней студией: перед сборкой её sdk_object.script меняется на нынешний.
bool refresh_scripts(const Project& p, std::string& error);

// Строка «script = ...» из секции [sdk] в custom_data; пусто -- скрипта нет.
std::string script_of(const std::string& custom_data);
std::string with_script(const std::string& custom_data, const std::string& script); // пустое имя -- убрать

// Функции, которые игра зовёт сама, и команды предмета: для подсказок и кнопок вставки.
struct ScriptHint
{
    const char *name, *about, *text;
};
extern const std::vector<ScriptHint> script_events, script_commands;
} // namespace xrsdk
