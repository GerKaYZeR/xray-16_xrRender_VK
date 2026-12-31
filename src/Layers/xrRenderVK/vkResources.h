#pragma once

// Ресурсы Vulkan-рендера по целочисленным именам.
//
// Общий код рендера держит буферы, текстуры и шейдеры как целые числа -- так
// заведено для OpenGL, и Vulkan-рендер собирается с теми же соглашениями. Здесь
// числа превращаются в настоящие ресурсы. Ноль -- «ресурса нет», как имя 0 в GL.
// Имена не переиспользуются: повторное удаление или обращение к удалённому
// ресурсу находит пустую запись, а не чужой ресурс, занявший освободившееся
// число.
//
// Удаление отложено: кадр, отправленный последним, мог ещё не дойти до
// видеочипа, и ресурс живёт, пока не закончатся все кадры, которые могли на
// него сослаться.

#include <atomic>
#include <thread>
#include <time.h>

namespace xray::render::RENDER_NAMESPACE
{
// Лёгкий замок для таблиц, которые читаются на каждой отрисовке: обычный std::mutex (pthread) стоил ~2 % потока кадра
// (замер Poco X4 GT, 600+ отрисовок и по 5-10 поисков имён на каждую), а держат эти замки доли микросекунды.
// Если замок всё-таки занят надолго (другой поток), ожидающий уступает процессор.
class vk_spin_lock
{
public:
    void lock()
    {
        u32 spins = 0;
        while (flag.exchange(true, std::memory_order_acquire))
        {
            while (flag.load(std::memory_order_relaxed))
            {
                // Замок держат доли микросекунды, но владелец может быть вытеснен (слабые телефоны, малые ядра, нагрев): ожидающий
                // тогда крутился бы на ядре вхолостую -- дольше пары десятков кругов уступаем процессор, затем спим.
                ++spins;
                if (spins > 2048)
                {
                    timespec pause{ 0, 50000 };
                    nanosleep(&pause, nullptr);
                }
                else if (spins > 32)
                    std::this_thread::yield();
            }
        }
    }
    void unlock() { flag.store(false, std::memory_order_release); }

private:
    std::atomic<bool> flag{ false };
};

struct vk_sampler_desc;

// --- Буферы вершин и индексов -------------------------------------------------

struct vk_buffer
{
    VkBuffer buffer{};
    vk_allocation memory;
    size_t size{};
    bool index{};
    // Динамический буфер (R_DStreams) при сбросе содержимого получает новый
    // VkBuffer: старый ещё читают отправленные кадры.
    bool dynamic{};
    // Сколько раз буфер открывали на запись: по нему видно, что переведённая копия вершин устарела.
    u32 writes{};
};

GLuint vk_buffer_create(const void* data, size_t size, bool index, bool dynamic);
// Буфер удалён: бэкенд забывает переведённые копии его вершин (vkBackend.cpp, перевод форматов SCALED).
void vk_backend_vertex_source_destroyed(GLuint id);
void vk_buffer_destroy(GLuint id);
void* vk_buffer_map(GLuint id, size_t offset, size_t size, bool flush = false);
// Только чтение: буфер не считается изменённым (копии, переделанные из него для конвейера, остаются годными).
const void* vk_buffer_peek(GLuint id, size_t offset);
void vk_buffer_unmap(GLuint id);
size_t vk_buffer_size(GLuint id);
bool vk_buffer_info(GLuint id, vk_buffer& out);

// --- Буфер-источник для потоковых текстур ------------------------------------

// Отображён постоянно: пишет кто угодно (поток декодера ролика), видеочип
// копирует из него в текстуру. Писать в область можно, только когда кадры,
// скопировавшие её, уже отработали -- за этим следит пишущий.
struct vk_stream_source
{
    VkBuffer buffer{};
    vk_allocation memory;
};
bool vk_stream_source_create(size_t size, vk_stream_source& out);
void vk_stream_source_destroy(vk_stream_source& source);
void vk_texture_copy_from(GLuint id, const vk_stream_source& source, VkDeviceSize offset, u32 width, u32 height);

// --- Текстуры и цели ----------------------------------------------------------

enum vk_texture_kind
{
    vk_texture_sampled,       // данные загружаются, читается шейдерами
    vk_texture_color_target,  // цель цвета
    vk_texture_depth_target,  // цель глубины (и трафарета)
    vk_texture_depth_private, // то же, но шейдеры её не читают: только так Adreno 610 сжимает D24S8 (К93)
};

inline constexpr VkComponentMapping vk_identity_mapping{ VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY,
    VK_COMPONENT_SWIZZLE_IDENTITY, VK_COMPONENT_SWIZZLE_IDENTITY };

// Использование изображений-целей: оно же стоит в описании imageless
// framebuffer запасного пути (vkBackend.cpp), поэтому здесь, в одном месте.
constexpr VkImageUsageFlags vk_color_target_usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
    VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr VkImageUsageFlags vk_depth_target_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
    VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;

constexpr VkImageUsageFlags vk_depth_private_usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

// Для трафарета той же цели: шейдеры его не читают. Без этой оговорки Adreno не сжимает D24S8 (замер 25.12).
constexpr VkImageUsageFlags vk_stencil_target_usage = vk_depth_target_usage & ~VK_IMAGE_USAGE_SAMPLED_BIT;

struct vk_texture
{
    GLenum target{};
    u32 width{};
    u32 height{};
    u32 depth{};
    u32 levels{};
    u32 layers{};
    u32 residentBaseMip{};
    VkFormat format{ VK_FORMAT_UNDEFINED };
    vk_texture_kind kind{ vk_texture_sampled };
    VkImageUsageFlags usage{};
    VkImage image{};
    VkImageView view{};           // для чтения шейдером (у глубины -- только глубина)
    VkImageView attachmentView{}; // для цели глубины с трафаретом: оба аспекта
    vk_allocation memory;
    VkImageLayout layout{ VK_IMAGE_LAYOUT_UNDEFINED };
    shared_str name;
    u32 samples{ 1 }; // MSAA: у GL_TEXTURE_2D_MULTISAMPLE больше одного
        VkComponentMapping mapping{ vk_identity_mapping }; // нужно, чтобы пересоздать представление при смене базового мипа
};

// У GL_TEXTURE_2D_MULTISAMPLE depth -- число сэмплов (у плоской текстуры он
// всё равно не нужен).
GLuint vk_texture_create(GLenum target, u32 width, u32 height, u32 depth, u32 levels, VkFormat format,
    vk_texture_kind kind = vk_texture_sampled, const VkComponentMapping& mapping = vk_identity_mapping);
void vk_texture_set_name(GLuint id, pcstr name);
// Первый мип, который видит шейдер (стриминг: сначала хвост цепочки, потом выше).
void vk_texture_set_base_mip(GLuint id, u32 baseMip);
// Данные уровня; region -- левый верхний угол такого размера (0 -- весь уровень).
void vk_texture_write(GLuint id, u32 layer, u32 level, const void* data, size_t size, u32 regionWidth = 0,
    u32 regionHeight = 0);
// Все уровни записаны: текстура готова для чтения шейдером.
void vk_texture_seal(GLuint id);
// Одним уровнем: write + seal.
void vk_texture_upload(GLuint id, u32 level, const void* data, size_t size);
void vk_texture_destroy(GLuint id);
bool vk_texture_info(GLuint id, vk_texture& out);

// То же, но без имени и прочего, что отрисовке не нужно.
//
// Full texture records carry a shared_str, and copying one costs a pair of
// atomics. A frame asks about a texture some five thousand times, and the frame
// is bound by the processor, so the hot path takes only these fields.
struct vk_texture_brief
{
    VkImage image{};
    VkImageView view{};
    VkImageLayout layout{ VK_IMAGE_LAYOUT_UNDEFINED };
    GLenum target{};
    VkFormat format{ VK_FORMAT_UNDEFINED };
    u32 samples{ 1 };
    vk_texture_kind kind{ vk_texture_sampled };
};
bool vk_texture_brief_info(GLuint id, vk_texture_brief& out);
// Буфер по имени: только сам VkBuffer и указатель на отображённую память.
bool vk_buffer_brief_info(GLuint id, VkBuffer& buffer, void*& mapped);
u64 vk_buffer_table_version(); // растёт при любом изменении таблицы буферов
// Раскладка изображения; запомненная раскладка меняется вместе с ней.
void vk_vertex_samples_images(); // нашёлся вершинный шейдер, читающий картинки
void vk_texture_barrier(VkCommandBuffer cmd, GLuint id, VkImageLayout to);

// Загрузки копятся пачкой и уходят на видеочип здесь -- до начала кадра.
void vk_upload_flush();
void vk_resources_frame_end();
void vk_resources_report();
u64 vk_resources_texture_bytes();
void vk_resources_shutdown();

// Сэмплер по описанию D3D; кэшируются (vkState.cpp).
VkSampler vk_sampler_get(const vk_sampler_desc& desc);
void vk_samplers_shutdown();

// --- Шейдеры ------------------------------------------------------------------

// Отдельная стадия: исходник как его собрал shader_compile. В SPIR-V она
// превращается только в паре с другой стадией -- при сборке программы.
struct vk_shader
{
    GLenum stage{};
    shared_str name;
    xr_string source;
};

enum vk_uniform_kind
{
    vk_uniform_float,
    vk_uniform_int,
    vk_uniform_bool,
    vk_uniform_sampler,
};

// Константа или сэмплер из отражения программы.
struct vk_program_uniform
{
    xr_string name;
    vk_uniform_kind kind{ vk_uniform_float };
    int vectorSize{ 1 };
    int matrixCols{};
    int matrixRows{};
    int offset{ -1 };     // смещение в блоке xr_globals
    int arraySize{ 1 };
    int arrayStride{};
    int binding{ -1 };    // привязка сэмплера в наборе дескрипторов 0
    int samplerDim{};     // 0 -- 2D, 1 -- 3D, 2 -- куб
    bool samplerShadow{}; // сравнивающий сэмплер карты теней
};

// Вход вершинного шейдера из отражения. Формат вершин может его не дать -- в GL
// такой вход читался нулями, в Vulkan под него нужна привязка (vkBackend.cpp).
struct vk_program_input
{
    int location{ -1 };
    int components{ 4 };
};

struct vk_program
{
    shared_str name;
    GLuint ps{};
    GLuint vs{};
    GLuint gs{};
    xr_vector<u32> spirvVertex;
    xr_vector<u32> spirvFragment;
    u32 globalsSize{};     // размер блока xr_globals, общего для обеих стадий
    int globalsBinding{ -1 };
    xr_vector<vk_program_uniform> uniforms;
    xr_vector<vk_program_input> inputs;
};

// Пара «тип, имя», как у GLCompileShader: 's' -- отдельная стадия, 0 -- ошибка.
std::pair<char, GLuint> VKCompileShader(GLenum stage, pcstr* buffer, size_t size, pcstr name);
GLuint vk_shader_add(vk_shader&& shader);
bool vk_shader_get(GLuint id, vk_shader& out);
void vk_shader_destroy(GLuint id);

// Сборка пары стадий в SPIR-V с отражением; 0 -- не собралась.
GLuint vk_program_link(pcstr name, GLuint ps, GLuint vs, GLuint gs);
bool vk_compile_internal(pcstr name, pcstr vertexSource, pcstr fragmentSource, xr_vector<u32>& vertex,
    xr_vector<u32>& fragment);
GLuint vk_program_add(vk_program&& program);
bool vk_program_get(GLuint id, vk_program& out);
// SPIR-V программы -- рядом с игровыми данными, когда конвейер не собрался.
void vk_program_dump(GLuint id);
void vk_program_destroy(GLuint id);

// --- Прочее -------------------------------------------------------------------

struct vk_declaration
{
    xr_vector<VertexElement> elements;
};

struct vk_query
{
};

GLuint vk_decl_create(const VertexElement* elements);
void vk_decl_destroy(GLuint id);

GLuint vk_query_create();
void vk_query_destroy(GLuint id);
} // namespace xray::render::RENDER_NAMESPACE
