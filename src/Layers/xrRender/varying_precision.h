#pragma once
// Половинная точность выходов вершинного шейдера (21.12, PLAN 15.1) -- для обеих семей рендера.
//
// На тайловом видеочипе (Adreno) выходы вершинного шейдера при разбиении кадра на плитки пишутся в память и читаются
// обратно при закраске; mediump -- вдвое меньше этих данных и меньше работы интерполятора. Трогаются только выходы,
// которые по семантике -- цвет и туман: `layout(location = COLORn|FOG) out ...` в вершинной стадии и такие же `in`
// в пиксельной. Текстурные координаты (TEXCOORDn), позиции, нормали -- полная точность. Входы вершинного шейдера
// с COLOR0 (цвет вершины из буфера) -- не трогаются. Точности выхода и входа совпадать не обязаны (GLSL ES 3.x).
#include <string>
#include <cstring>

namespace varying_precision
{
inline std::string relax(const std::string& src, char stage, unsigned& count)
{
    count = 0;
    const char* const wanted = stage == 'v' ? "out" : stage == 'p' ? "in" : nullptr;
    if (!wanted)
        return src;
    std::string out;
    out.reserve(src.size() + 256);
    size_t pos = 0;
    while (pos < src.size())
    {
        size_t eol = src.find('\n', pos);
        if (eol == std::string::npos)
            eol = src.size();
        std::string line = src.substr(pos, eol - pos);
        // layout ( location = COLOR0 ) out <тип> ...
        size_t i = line.find_first_not_of(" \t");
        if (i != std::string::npos && line.compare(i, 6, "layout") == 0)
        {
            const size_t open = line.find('(', i);
            const size_t close = open == std::string::npos ? open : line.find(')', open);
            if (close != std::string::npos)
            {
                std::string inner;
                for (size_t k = open + 1; k < close; ++k)
                    if (line[k] != ' ' && line[k] != '\t')
                        inner += line[k];
                const bool colorOrFog = inner == "location=FOG" ||
                    (inner.size() == 15 && inner.compare(0, 14, "location=COLOR") == 0 && inner[14] >= '0' && inner[14] <= '9');
                size_t q = line.find_first_not_of(" \t", close + 1);
                const size_t wlen = std::strlen(wanted);
                if (colorOrFog && q != std::string::npos && line.compare(q, wlen, wanted) == 0 &&
                    q + wlen < line.size() && (line[q + wlen] == ' ' || line[q + wlen] == '\t'))
                {
                    const size_t t = line.find_first_not_of(" \t", q + wlen);
                    const bool qualified = t != std::string::npos &&
                        (line.compare(t, 7, "mediump") == 0 || line.compare(t, 5, "highp") == 0 || line.compare(t, 4, "lowp") == 0);
                    if (!qualified)
                    {
                        line.insert(q + wlen, " mediump");
                        ++count;
                    }
                }
            }
        }
        out += line;
        if (eol < src.size())
            out += '\n';
        pos = eol + 1;
    }
    return out;
}
} // namespace varying_precision
