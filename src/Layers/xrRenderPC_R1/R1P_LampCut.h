#pragma once

#include <unordered_map>

namespace xray::render::RENDER_NAMESPACE
{
class light;
class Fvisual;
class CBackend;
class dxRender_Visual;

// Какие треугольники уровня освещает неподвижная лампа -- R1P_LampCut.cpp
class r1p_lamp_cut
{
    struct vertex
    {
        Fvector pos;
        u8 normal[4]; // BGRA
    };
    struct key
    {
        const Fvisual* mesh;
        u32 start, count;
        bool operator==(const key& o) const { return mesh == o.mesh && start == o.start && count == o.count; }
    };
    struct hash
    {
        size_t operator()(const key& k) const { return (size_t(k.mesh) >> 4) * 31 + k.start * 7 + k.count; }
    };
    struct part
    {
        u32 first, count;
        bool whole; // рисовать как обычно
    };
    struct lamp
    {
        Fvector pos{ flt_max, flt_max, flt_max }, dir{};
        float range{}, since{};
        bool spot{};
        u32 frame{};
        std::unordered_map<key, part, hash> parts;
        xr_vector<u16> list;
    };

    xr_vector<xr_vector<vertex>> vertices;
    xr_vector<xr_vector<u16>> indices;
    std::unordered_map<const light*, lamp> lamps;
    lamp* current{};
    u32 frame{}, budget{};

    const part* get(const Fvisual& V, u32 start, u32 count);

public:
    void add_vertices(u32 id, const void* data, u32 count, u32 stride);
    void add_indices(u32 id, const u16* data, u32 count);
    void clear();
    void unload();

    void begin(const light& L); // до отбора объектов лампы
    void end() { current = nullptr; }
    bool unlit(const dxRender_Visual* V); // лампа не достаёт ни до одного треугольника
    bool draw(CBackend& cmd_list, Fvisual& V, u32 start, u32 count); // false -- рисовать целиком
};
} // namespace xray::render::RENDER_NAMESPACE
