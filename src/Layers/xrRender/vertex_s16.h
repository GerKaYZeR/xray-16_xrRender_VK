#pragma once
// Компактные 16-битные вершины без перевода во float (21.12, PLAN 16.1) -- для обеих семей рендера.
//
// Форматы вершин SHORT2/SHORT4 (UV статики, позиции и UV скина, UV травы) в DX9 читались как целые числа во float
// (в Vulkan -- R16G16(B16A16)_SSCALED). Старые драйверы Adreno (Vulkan 1.1) SSCALED для вершин не поддерживают, и
// вершины переводились во float при загрузке -- вдвое толще. Взамен бэкенд отдаёт те же данные форматом SNORM
// (поддерживается везде), а шейдер умножает вход на 32767. На каких входах это нужно, бэкенд сообщает константой
// специализации xr_s16_mask (бит на место входа); по умолчанию 0 -- множитель 1.0, драйвер сворачивает его при
// сборке конвейера, лишней работы нет.
//
// Здесь: каждый вход вершинного шейдера `layout(location = X) in <float-тип> name;` переименовывается в name_xr_s16,
// а следом идёт `#define name XR_S16(name_xr_s16, X)` (выбор по константе -- при маске 0 остаётся сам вход; при 1 -- round(v*32767), точное целое). Целочисленные входы не трогаются.
#include <string>

namespace vertex_s16
{
constexpr unsigned constant_id = 200;
// 22.12, PLAN 4.11: поворот итогового прохода прямо в экран -- 0 нет, 1 -- 90° (x <-> y), 2 -- 270° (x <-> -y).
// Обёртку main с поворотом добавляет vkShaders.cpp (там же, где перевод глубины для чипов без depth_clip_control).
constexpr unsigned rotate_constant_id = 201;

inline bool is_float_type(const std::string& t)
{
    return t == "float" || t == "float2" || t == "float3" || t == "float4" || t == "vec2" || t == "vec3" ||
        t == "vec4" || t == "half" || t == "half2" || t == "half3" || t == "half4";
}

inline std::string apply(const std::string& src, unsigned& count)
{
    count = 0;
    std::string out;
    out.reserve(src.size() + 1024);
    size_t pos = 0;
    while (pos < src.size())
    {
        size_t eol = src.find('\n', pos);
        if (eol == std::string::npos)
            eol = src.size();
        std::string line = src.substr(pos, eol - pos);
        std::string extra;
        size_t i = line.find_first_not_of(" \t");
        if (i != std::string::npos && line.compare(i, 6, "layout") == 0)
        {
            const size_t open = line.find('(', i);
            const size_t close = open == std::string::npos ? open : line.find(')', open);
            std::string inner;
            if (close != std::string::npos)
                for (size_t k = open + 1; k < close; ++k)
                    if (line[k] != ' ' && line[k] != '\t')
                        inner += line[k];
            if (close != std::string::npos && inner.compare(0, 9, "location=") == 0 && inner.find(',') == std::string::npos)
            {
                // ) in [точность] <тип> <имя> ;
                auto word = [&](size_t& p) {
                    p = line.find_first_not_of(" \t", p);
                    if (p == std::string::npos)
                        return std::string();
                    size_t e = p;
                    while (e < line.size() && (isalnum((unsigned char)line[e]) || line[e] == '_'))
                        ++e;
                    std::string w = line.substr(p, e - p);
                    p = e;
                    return w;
                };
                size_t p = close + 1;
                if (word(p) == "in")
                {
                    size_t typeAt = p;
                    std::string type = word(typeAt);
                    if (type == "highp" || type == "mediump" || type == "lowp")
                        type = word(typeAt);
                    size_t nameAt = typeAt;
                    const std::string name = word(nameAt);
                    size_t semi = line.find_first_not_of(" \t", nameAt);
                    if (is_float_type(type) && !name.empty() && semi != std::string::npos && line[semi] == ';')
                    {
                        line.insert(nameAt, "_xr_s16");
                        extra = "#define " + name + " XR_S16(" + name + "_xr_s16, " + inner.substr(9) + ")\n";
                        ++count;
                    }
                }
            }
        }
        out += line;
        out += '\n';
        out += extra;
        pos = eol + 1;
    }
    if (!count)
        return out;
    // Заголовок -- в самом начале, сразу после #version: вход может стоять внутри #if (варианты SKIN_n), и заголовок
    // рядом с ним пропал бы в неактивной ветке. Исходные данные -- целые числа, поэтому round(): значение восстанавливается
    // точно (индексы костей в tc.zw берутся через int(), без округления 4.9999 стало бы 4).
    const std::string header = "layout(constant_id = " + std::to_string(constant_id) +
        ") const uint xr_s16_mask = 0u;\n"
        "#define XR_S16(v, l) ((((xr_s16_mask >> uint(l)) & 1u) != 0u) ? round((v) * 32767.0) : (v))\n";
    size_t at = 0;
    const size_t ver = out.find("#version");
    if (ver != std::string::npos && out.find_first_not_of(" \t\r\n") == ver)
    {
        const size_t e = out.find('\n', ver);
        at = e == std::string::npos ? out.size() : e + 1;
    }
    out.insert(at, header);
    return out;
}
} // namespace vertex_s16
