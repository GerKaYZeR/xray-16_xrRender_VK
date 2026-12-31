#pragma once
// Выборка цветовых текстур сразу в 16 бит (21.12, PLAN 15.2) -- для обеих семей рендера.
//
// Объявления `Texture2D/Texture3D/TextureCube <имя>` (макросы common_samplers.h) и прямые `uniform sampler2D/3D/Cube <имя>`
// получают mediump: результат выборки -- 16 бит, меньше регистров на пиксель. Для 8-битных и сжатых текстур (цвет,
// нормали, маски, карты освещения) это без потерь; RGBA16F-цели (накопитель света) -- тоже 16 бит по сути.
// Полная точность остаётся у текстур с координатами и глубиной: позиции G-буфера, глубина, карты теней
// (имена с position/depth/smap/dmap/shadow), у Texture2DShadow/Texture2DMS и у уже помеченных объявлений.
#include <string>
#include <cctype>

namespace sampler_precision
{
inline bool keep_highp(const std::string& name)
{
    std::string n;
    for (char c : name)
        n += char(std::tolower(static_cast<unsigned char>(c)));
    for (const char* p : { "position", "depth", "smap", "dmap", "shadow", "pos" })
        if (n.find(p) != std::string::npos)
            return true;
    return false;
}

inline std::string relax(const std::string& src, unsigned& count)
{
    struct kind
    {
        const char* macro;
        const char* glsl;
    };
    static const kind kinds[] = {
        { "Texture2D", "sampler2D" }, { "Texture3D", "sampler3D" }, { "TextureCube", "samplerCube" },
    };
    count = 0;
    std::string out;
    out.reserve(src.size() + 512);
    size_t pos = 0;
    while (pos < src.size())
    {
        size_t eol = src.find('\n', pos);
        if (eol == std::string::npos)
            eol = src.size();
        std::string line = src.substr(pos, eol - pos);
        const size_t i = line.find_first_not_of(" \t");
        if (i != std::string::npos)
        {
            // «uniform sampler2D имя» -> рассматриваем как «sampler2D имя»; «Texture2D имя» -> как есть.
            size_t t = i;
            bool uniformKw = false;
            if (line.compare(i, 7, "uniform") == 0 && i + 7 < line.size() && (line[i + 7] == ' ' || line[i + 7] == '\t'))
            {
                uniformKw = true;
                t = line.find_first_not_of(" \t", i + 7);
            }
            for (const kind& k : kinds)
            {
                const std::string word = uniformKw ? k.glsl : k.macro;
                if (t == std::string::npos || line.compare(t, word.size(), word) != 0)
                    continue;
                const size_t after = t + word.size();
                if (after >= line.size() || (line[after] != ' ' && line[after] != '\t'))
                    continue;
                size_t n0 = line.find_first_not_of(" \t", after);
                if (n0 == std::string::npos || !(std::isalpha(static_cast<unsigned char>(line[n0])) || line[n0] == '_'))
                    break;
                size_t n1 = n0;
                while (n1 < line.size() && (std::isalnum(static_cast<unsigned char>(line[n1])) || line[n1] == '_'))
                    ++n1;
                if (keep_highp(line.substr(n0, n1 - n0)))
                    break;
                line = line.substr(0, i) + "uniform mediump " + k.glsl + line.substr(after);
                ++count;
                break;
            }
        }
        out += line;
        if (eol < src.size())
            out += '\n';
        pos = eol + 1;
    }
    return out;
}
} // namespace sampler_precision
