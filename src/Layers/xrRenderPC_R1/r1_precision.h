#pragma once
// Половинная точность в пиксельных шейдерах R1 (21.12, PLAN 4.9) -- по разметке авторов игры.
//
// Шейдеры r1 писались под HLSL, где тип half (16 бит) ставился там, где точности хватает: цвет, свет, туман. В GLSL порта
// half -- макрос float (shared/common.h), и весь пиксельный шейдер считался в 32 битах. Adreno и большинство мобильных
// чипов считают mediump вдвое быстрее и держат вдвое больше значений в регистрах.
//
// Что меняется: локальные переменные тел функций, объявленные типом half/half2/half3/half4, получают mediump; с 23.12 -- ещё
// цветовые поля структур (c0, c1, color) и результат _main и p_hemi: раньше цвет на границах переводился туда и обратно.
// Не трогаются (остаются highp): float-типы, прочие поля структур (текстурные координаты, позиции), параметры функций,
// остальные возвращаемые значения, глобальные и uniform-объявления (точность uniform обязана совпадать у стадий),
// конструкторы half3(...), строки препроцессора, а также локальные с именами текстурных координат, позиций, расстояний
// и глубины -- на них половинной точности не хватает (координата 0..1 в half -- шаг 1/2048, для карт 4096 -- полтекселя).
#include <string>
#include <cstring>
#include <cctype>

namespace r1_precision
{
inline bool ident_start(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
inline bool ident_char(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

inline bool keep_highp_name(const std::string& name)
{
    std::string n;
    for (char c : name)
        n += char(std::tolower(static_cast<unsigned char>(c)));
    static const char* const parts[] = { "tc", "uv", "pos", "coord", "dist", "depth", "proj", "view", "world", "screen" };
    for (const char* p : parts)
        if (n.find(p) != std::string::npos)
            return true;
    return n == "p" || n == "pe" || n == "pw" || n == "z" || n == "w";
}

// Поля структур -- только цвет (COLORn): c, c0, c1, color, gray. Координаты и всё остальное остаются в полной точности.
inline bool color_field(const std::string& n)
{
    return n == "color" || n == "gray" || n == "c" || (n.size() == 2 && n[0] == 'c' && n[1] >= '0' && n[1] <= '9');
}

// Функции, которые возвращают цвет: без этого результат в 16 бит на выходе расширялся до 32 и тут же сжимался обратно.
inline bool color_function(const std::string& n) { return n == "_main" || n == "p_hemi"; }

// Тип half* -> его GLSL-имя (vec3 и т. д.); пусто -- не тип half.
inline const char* half_type(const std::string& t)
{
    if (t == "half") return "float";
    if (t == "half2") return "vec2";
    if (t == "half3") return "vec3";
    if (t == "half4") return "vec4";
    if (t == "half3x3") return "mat3";
    if (t == "half4x4") return "mat4";
    if (t == "half3x4") return "mat4x3";
    return nullptr;
}

// Возвращает текст с mediump у локальных half-переменных; count -- сколько объявлений изменено.
inline std::string relax(const std::string& src, unsigned& count)
{
    count = 0;
    std::string out;
    out.reserve(src.size() + 1024);

    // Стек блоков: 'f' -- тело функции (и вложенные блоки в нём), 's' -- структура, 'o' -- прочее (uniform-блок, инициализатор).
    std::string blocks;
    bool lineStart = true;
    std::string prevIdent;   // последний идентификатор/ключевое слово на верхнем уровне
    char prevSig = 0;        // последний значимый символ (не пробел, не комментарий)
    bool pendingStruct = false;

    const size_t n = src.size();
    size_t i = 0;
    const auto inFunction = [&] { return blocks.find('f') != std::string::npos && blocks.find('s') == std::string::npos; };
    while (i < n)
    {
        const char c = src[i];
        // Строка препроцессора -- целиком, с переносами через '\'.
        if (lineStart && c == '#')
        {
            while (i < n && src[i] != '\n')
            {
                if (src[i] == '\\' && i + 1 < n && src[i + 1] == '\n')
                {
                    out += src[i++];
                }
                out += src[i++];
            }
            continue;
        }
        if (c == '\n')
        {
            lineStart = true;
            out += c;
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r')
        {
            out += c;
            ++i;
            continue;
        }
        lineStart = false;
        // Комментарии.
        if (c == '/' && i + 1 < n && src[i + 1] == '/')
        {
            while (i < n && src[i] != '\n')
                out += src[i++];
            continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*')
        {
            const size_t end = src.find("*/", i + 2);
            const size_t stop = end == std::string::npos ? n : end + 2;
            out.append(src, i, stop - i);
            i = stop;
            continue;
        }
        if (ident_start(c))
        {
            size_t j = i;
            while (j < n && ident_char(src[j]))
                ++j;
            const std::string word = src.substr(i, j - i);
            const char* glsl = half_type(word);
            const bool inStruct = !blocks.empty() && blocks.back() == 's';
            if (glsl && (inFunction() || inStruct || blocks.empty()))
            {
                // Объявление: за типом (через пробелы) идёт имя. Конструктор half3(...) -- скобка сразу.
                size_t k = j;
                while (k < n && (src[k] == ' ' || src[k] == '\t'))
                    ++k;
                if (k < n && ident_start(src[k]))
                {
                    size_t e = k;
                    while (e < n && ident_char(src[e]))
                        ++e;
                    const std::string name = src.substr(k, e - k);
                    const bool take = inStruct ? color_field(name) : blocks.empty() ? color_function(name) : !keep_highp_name(name);
                    if (take)
                    {
                        out += "mediump ";
                        ++count;
                    }
                }
            }
            if (word == "struct")
                pendingStruct = true;
            out += word;
            prevIdent = word;
            prevSig = 'a';
            i = j;
            continue;
        }
        if (c == '{')
        {
            char kind = 'o';
            if (pendingStruct)
                kind = 's';
            else if (!blocks.empty())
                kind = blocks.back() == 'f' ? 'f' : blocks.back();
            else if (prevSig == ')')
                kind = 'f';
            blocks += kind;
            pendingStruct = false;
        }
        else if (c == '}')
        {
            if (!blocks.empty())
                blocks.pop_back();
        }
        else if (c == ';' && blocks.empty())
            pendingStruct = false;
        out += c;
        prevSig = c;
        ++i;
    }
    return out;
}
} // namespace r1_precision
