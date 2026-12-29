#pragma once
// Асинхронная подготовка текстур (5.11, фризы на Poco): тяжёлая часть загрузки -- чтение файла из архива, разбор DDS,
// распаковка BC / конвертация в ASTC -- не трогает Vulkan и идёт на рабочих потоках; в потоке кадра остаётся только
// создание изображения и запись готовых байтов (vk_texture_finalize).
#include "vkTextureUtils.h"

#include <memory>

namespace xray::render::RENDER_NAMESPACE
{
struct vk_tex_prepared
{
    string_path fn{};
    GLenum target{};
    vk_texture_format format{};
    u32 w{ 1 }, h{ 1 }, d{ 1 }, levels{ 1 }, layers_faces{ 1 };
    bool white{}; // формата нет у чипа: белый квадрат 1x1
    bool preview_made{}; // уровни выше 128 пикселей не грузились (режим предпросмотра)
    bool cube{};
    size_t img_size{};
    xr_vector<xr_vector<u8>> data; // [слой/грань * levels + уровень]
    size_t bytes() const
    {
        size_t n = 0;
        for (const auto& v : data)
            n += v.size();
        return n;
    }
};

// Потокобезопасна (не вызывает Vulkan). nullptr -- файла нет или он не разбирается.
std::shared_ptr<vk_tex_prepared> vk_texture_prepare(LPCSTR name, bool preview);
// Поток кадра (или поток с Vulkan): создание и запись.
GLuint vk_texture_finalize(vk_tex_prepared& p, u32& msize, GLenum& desc);

enum class vk_prefetch_state
{
    none, // не заказывалась
    pending, // готовится
    ready, // готова, можно брать
    failed // не получилась: грузить обычным путём
};
// false -- не поставлена в очередь (занято много памяти или выключено)
bool vk_texture_prefetch(LPCSTR name, bool preview);
vk_prefetch_state vk_texture_prefetch_state(LPCSTR name, bool preview);
std::shared_ptr<vk_tex_prepared> vk_texture_prefetch_take(LPCSTR name, bool preview);
// Ждёт, пока рабочий поток закончит заказанную текстуру (загрузка уровня: заставки нет, спешить некуда).
void vk_texture_prefetch_wait(LPCSTR name);
// true -- грузить в потоке кадра без заглушки (эффекты, оружие, интерфейс, небо)
bool vk_texture_load_now(LPCSTR name);
// Текстуры оружия (wpn\...) нельзя показывать заглушкой, но готовить их на рабочем потоке можно заранее, при появлении модели:
// у модов они большие (2048, 50-80 мс распаковки в потоке кадра на каждое первое показание, Бар в «Пути во мгле», 13.11).
bool vk_texture_prefetch_early(LPCSTR name);
extern bool g_vk_tex_async;

// Уменьшенные копии текстур (мип-уровни до 64 пикселей) в оперативной памяти: вместо серой заглушки, пока полная текстура
// готовится на рабочем потоке (11.11). Копии берутся из уже распакованных уровней (ничего лишнего не декодируется);
// видеопамять они занимают только пока рисуются.
bool vk_texture_lite_has(LPCSTR name);
std::shared_ptr<vk_tex_prepared> vk_texture_lite_get(LPCSTR name);
// Заказать копию текстуры, которую ещё не видели (фоновый поток с самым низким приоритетом, не больше 2 заданий сразу).
// false -- сейчас занято, повторить позже; true -- заказана или копия уже есть / не нужна.
bool vk_texture_lite_warm(LPCSTR name);
void vk_texture_lite_reset();
u32 vk_texture_lite_kb();
u32 vk_texture_lite_count();
} // namespace xray::render::RENDER_NAMESPACE
