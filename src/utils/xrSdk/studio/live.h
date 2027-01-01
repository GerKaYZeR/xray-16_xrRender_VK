#pragma once
// Проба скриптов прямо в просмотре: те же события и команды, что в игре, вместо физики -- простой прыжок и падение.
#include "hands.h"

struct lua_State;

namespace xrsdk
{
class Sounds;

class Live
{
public:
    Live(App& a, HandsWorld& w, std::function<float(const float* o, const float* d, u32 skip)> ray);
    ~Live(); // всё возвращается, как было
    void update(float dt, const float* actor, const float* right);
    void use(u32 id);
    void hit(u32 id);
    void abandon() { items.clear(); lost = true; } // мира больше нет, возвращать нечего
    size_t count() const { return items.size(); }
    std::string line; // надпись на экране
    float line_left = 0;
    int failed = 0; // сколько скриптов не завелось или сломалось
    std::vector<std::string> playing() const; // что сейчас звучит

private:
    struct Item
    {
        u32 id = 0;
        int ref = 0;
        float speed[3]{}, foot = 0;
        bool moving = false, gone = false, has_use = false;
        std::string tip;
    };
    friend struct LiveHost;
    Item* find(u32 id);
    void call(Item& i, const char* what, float value, bool with_value);
    bool protect(int args, int results, const std::string& where);

    App& app;
    HandsWorld& world;
    std::function<float(const float*, const float*, u32)> ray;
    lua_State* lua = nullptr;
    std::vector<Item> items;
    std::unique_ptr<Sounds> sounds;
    std::vector<Node> before;
    float actor[3]{}, clock = 0;
    bool lost = false;

public:
    std::string tip(u32 id); // подсказка «использовать»; пусто -- нечего
};
} // namespace xrsdk
