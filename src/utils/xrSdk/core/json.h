#pragma once
// Небольшой JSON: проект, сцена, разговор с внешними программами. Порядок полей сохраняется.
#include "common.h"

namespace xrsdk
{
class Json
{
public:
    enum class Type { null, boolean, number, string, array, object };

    Json() = default;
    Json(bool v) : kind(Type::boolean), flag(v) {}
    Json(double v) : kind(Type::number), value(v) {}
    Json(int v) : Json(double(v)) {}
    Json(u32 v) : Json(double(v)) {}
    Json(u64 v) : Json(double(v)) {}
    Json(const char* v) : kind(Type::string), text(v) {}
    Json(std::string v) : kind(Type::string), text(std::move(v)) {}
    static Json array() { Json j; j.kind = Type::array; return j; }
    static Json object() { Json j; j.kind = Type::object; return j; }

    Type type() const { return kind; }
    bool is(Type t) const { return kind == t; }
    bool boolean(bool other = false) const { return kind == Type::boolean ? flag : other; }
    double number(double other = 0) const { return kind == Type::number ? value : other; }
    const std::string& string() const { return text; } // не строка -- пусто
    std::string string(const std::string& other) const { return kind == Type::string ? text : other; }

    // Поле объекта: при чтении нет такого -- null, при записи появится.
    const Json& operator[](std::string_view key) const;
    Json& operator[](std::string_view key);
    bool has(std::string_view key) const;
    const std::vector<std::pair<std::string, Json>>& fields() const { return object_items; }

    void push(Json v);
    const std::vector<Json>& items() const { return array_items; }
    size_t size() const { return kind == Type::array ? array_items.size() : object_items.size(); }

    std::string dump(int indent = 0) const;
    static bool parse(std::string_view s, Json& out, std::string& error);

private:
    void write(std::string& o, int indent, int level) const;
    Type kind = Type::null;
    bool flag = false;
    double value = 0;
    std::string text;
    std::vector<Json> array_items;
    std::vector<std::pair<std::string, Json>> object_items;
};
} // namespace xrsdk
