#include "stdafx.h"

#include "Layers/xrRender/BufferUtils.h"
#include "vkTextureUtils.h"
#include "vkGpuDebug.h"

#include <atomic>
#include <mutex>

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
// Имя ресурса: в младших 20 битах -- номер ячейки, выше -- поколение ячейки. Освобождённые ячейки
// идут в оборот (иначе таблица росла бы с каждой загрузкой уровня и каждым vid_restart), а устаревшее
// имя, чьё поколение уже сменилось, ничего не значит -- как и раньше, когда имена не повторялись.
template <typename T>
class vk_handle_table
{
    static constexpr u32 INDEX_BITS = 20;
    static constexpr GLuint INDEX_MASK = (GLuint(1) << INDEX_BITS) - 1;
    static constexpr u32 GENERATION_MASK = (1u << (32 - INDEX_BITS)) - 1;

public:
    vk_handle_table()
    {
        // Ячейка 0 занята навсегда: имя 0 значит «ресурса нет».
        items.emplace_back();
        alive.push_back(false);
        generation.push_back(0);
    }

    GLuint add(T&& item)
    {
        std::scoped_lock guard(lock);
        mutations.fetch_add(1, std::memory_order_release);
        GLuint index;
        if (!free_list.empty())
        {
            index = free_list.back();
            free_list.pop_back();
            items[index] = std::move(item);
            alive[index] = true;
        }
        else
        {
            index = GLuint(items.size());
            R_ASSERT2(index <= INDEX_MASK, "Vulkan: handle table is full");
            items.emplace_back(std::move(item));
            alive.push_back(true);
            generation.push_back(0);
        }
        return (GLuint(generation[index]) << INDEX_BITS) | index;
    }

    bool remove(GLuint id)
    {
        T unused;
        return take(id, unused);
    }

    // Забрать запись: имя больше ничего не значит, ресурс -- на удаление.
    bool take(GLuint id, T& out)
    {
        std::scoped_lock guard(lock);
        mutations.fetch_add(1, std::memory_order_release);
        const GLuint index = valid(id);
        if (!index)
            return false;
        out = std::move(items[index]);
        items[index] = T{};
        alive[index] = false;
        generation[index] = (generation[index] + 1) & GENERATION_MASK;
        free_list.push_back(index);
        return true;
    }

    template <typename F>
    auto with(GLuint id, F&& callback) -> decltype(callback(static_cast<T*>(nullptr)))
    {
        std::scoped_lock guard(lock);
        // Обработчик может менять запись (буфер потока получает новый VkBuffer под прежним именем):
        // любое обращение через with считается изменением таблицы.
        mutations.fetch_add(1, std::memory_order_release);
        const GLuint index = valid(id);
        T* item = index ? &items[index] : nullptr;
        return callback(item);
    }

    // Только чтение: запись не меняется, счётчик изменений не растёт.
    template <typename F>
    auto peek(GLuint id, F&& callback) -> decltype(callback(static_cast<const T*>(nullptr)))
    {
        std::scoped_lock guard(lock);
        const GLuint index = valid(id);
        const T* item = index ? &items[index] : nullptr;
        return callback(item);
    }

    // Растёт при каждом изменении таблицы (add, take, with, for_each_alive). Пока не изменился, найденное
    // по имени остаётся верным -- отрисовка держит по нему памятку и не ходит в таблицу под замком.
    u64 version() const { return mutations.load(std::memory_order_acquire); }

    // Сколько имён занято сейчас и сколько ячеек выделено (диагностика утечек имён, 6.11: «handle table is full»).
    size_t live_count()
    {
        std::scoped_lock guard(lock);
        return items.size() - free_list.size() - 1;
    }
    size_t slot_count()
    {
        std::scoped_lock guard(lock);
        return items.size();
    }

    template <typename F>
    void for_each_alive(F&& callback)
    {
        std::scoped_lock guard(lock);
        mutations.fetch_add(1, std::memory_order_release);
        for (size_t i = 0; i < items.size(); ++i)
        {
            if (alive[i])
                callback(items[i]);
        }
    }

private:
    // Номер ячейки, если имя живое и поколение совпало; иначе 0.
    GLuint valid(GLuint id) const
    {
        const GLuint index = id & INDEX_MASK;
        if (!index || index >= items.size() || !alive[index])
            return 0;
        return generation[index] == (id >> INDEX_BITS) ? index : 0;
    }

    vk_spin_lock lock;
    std::atomic<u64> mutations{ 1 };
    xr_vector<T> items;
    xr_vector<bool> alive;
    xr_vector<u32> generation;
    xr_vector<GLuint> free_list;
};

vk_handle_table<vk_buffer>& buffers()
{
    static vk_handle_table<vk_buffer> table;
    return table;
}

vk_handle_table<vk_texture>& textures()
{
    static vk_handle_table<vk_texture> table;
    return table;
}

vk_handle_table<vk_shader>& shaders()
{
    static vk_handle_table<vk_shader> table;
    return table;
}

vk_handle_table<vk_program>& programs()
{
    static vk_handle_table<vk_program> table;
    return table;
}

vk_handle_table<vk_declaration>& declarations()
{
    static vk_handle_table<vk_declaration> table;
    return table;
}

vk_handle_table<vk_query>& queries()
{
    static vk_handle_table<vk_query> table;
    return table;
}

template <typename T>
bool copy_out(vk_handle_table<T>& table, GLuint id, T& out)
{
    return table.peek(id, [&](const T* item)
    {
        if (!item)
            return false;
        out = *item;
        return true;
    });
}

std::atomic<u64> buffer_bytes{ 0 };
std::atomic<u32> buffer_count{ 0 };
std::atomic<u32> stream_rotations{ 0 };
std::atomic<u64> texture_bytes{ 0 };
std::atomic<u32> texture_count{ 0 };
std::atomic<u64> uploaded_bytes{ 0 };

// --- Отложенное удаление ------------------------------------------------------

struct vk_garbage
{
    u64 frame{};
    VkBuffer buffer{};
    VkImage image{};
    VkImageView view{};
    VkImageView attachmentView{};
    VkFramebuffer framebuffer{}; // запасной путь без imageless: буфер, ссылавшийся на удалённое изображение
    vk_allocation memory;
};

std::mutex garbage_lock;
xr_vector<vk_garbage> garbage;
u64 current_frame = 0;

constexpr u64 GARBAGE_DELAY = CHW::FRAMES_IN_FLIGHT + 1;

void destroy_now(vk_garbage& item)
{
    GPUDBG(gpudbg::destroyed(item.view, item.buffer);)
    if (HW.device)
    {
        if (item.framebuffer)
            vkDestroyFramebuffer(HW.device, item.framebuffer, nullptr);
        if (item.attachmentView)
            vkDestroyImageView(HW.device, item.attachmentView, nullptr);
        if (item.view)
            vkDestroyImageView(HW.device, item.view, nullptr);
        if (item.image)
            vkDestroyImage(HW.device, item.image, nullptr);
        if (item.buffer)
            vkDestroyBuffer(HW.device, item.buffer, nullptr);
    }
    vk_memory_free(item.memory);
    item = vk_garbage{};
}

// Отработавшие динамические буферы -- в оборот, а не на удаление.
//
// Сброс потока (R_DStreams) случается по десятку раз за кадр, и каждый раз
// прежнему буферу нужна замена: его ещё читают кадры, отправленные на видеочип.
// Создавать её заново -- это vkCreateBuffer, выделение памяти и удаление на
// каждый сброс. Буфер, отработавший столько кадров, сколько их бывает в полёте,
// уже никому не нужен и берётся отсюда.
struct vk_spare_buffer
{
    vk_buffer buffer;
    u64 frame{};
};

std::mutex spare_lock;
xr_vector<vk_spare_buffer> spare_buffers;
u32 spare_reused = 0;

bool take_spare(size_t size, bool index, vk_buffer& out)
{
    std::scoped_lock guard(spare_lock);
    for (size_t i = 0; i < spare_buffers.size(); ++i)
    {
        vk_spare_buffer& spare = spare_buffers[i];
        if (spare.buffer.size != size || spare.buffer.index != index)
            continue;
        if (spare.frame + GARBAGE_DELAY > current_frame)
            continue;
        out = spare.buffer;
        spare_buffers[i] = std::move(spare_buffers.back());
        spare_buffers.pop_back();
        ++spare_reused;
        return true;
    }
    return false;
}

void give_spare(const vk_buffer& buffer)
{
    std::scoped_lock guard(spare_lock);
    spare_buffers.push_back({ buffer, current_frame });
}

void defer_destroy(vk_garbage&& item)
{
    GPUDBG(gpudbg::retired(item.view, item.buffer);)
    std::scoped_lock guard(garbage_lock);
    item.frame = current_frame;
    garbage.push_back(std::move(item));
}

// --- Загрузка текстур ---------------------------------------------------------

constexpr VkDeviceSize STAGING_BLOCK = 32 * 1024 * 1024;
constexpr VkDeviceSize BATCH_LIMIT = 96 * 1024 * 1024;

struct vk_staging
{
    VkBuffer buffer{};
    vk_allocation memory;
    VkDeviceSize used{};
    VkDeviceSize size{};
};

// Загрузка текстур не ждёт видеочип.
//
// Waiting for the copies to finish cost five milliseconds of every frame on a
// level, because textures stream in all the time. There is nothing to wait for:
// submissions to one queue run in order, so copies sent before the frame's own
// commands are done by the time the frame reads those textures. What the wait
// really bought was knowing when the staging buffers are free -- and that is
// what the deferred deletion list is for. Several batches are kept in flight so
// a new one does not have to wait for the previous either.
constexpr u32 UPLOAD_BATCHES = 3;

struct vk_upload_batch
{
    VkCommandBuffer cmd{};
    VkFence fence{};
    bool submitted{};
};

struct vk_uploader
{
    std::mutex lock;
    VkCommandPool pool{};
    vk_upload_batch batches[UPLOAD_BATCHES];
    u32 current{};
    VkCommandBuffer cmd{}; // буфер текущей пачки
    bool recording{};
    xr_vector<vk_staging> stagings;
    // Промежуточные буферы отправленных пачек: свободны, когда видеочип закончил копии этой пачки (её ограждение).
    xr_vector<vk_staging> held[UPLOAD_BATCHES];
    // Свободные блоки для повторного использования: выделение 32 МБ видимой памяти стоит миллисекунды (ioctl
    // драйвера и отображение), а раньше блок выделялся заново в каждом кадре, где была хоть одна загрузка.
    xr_vector<vk_staging> spare;
    VkDeviceSize batchBytes{};
};

constexpr size_t MAX_SPARE_STAGINGS = 2;

vk_uploader& uploader()
{
    static vk_uploader state;
    return state;
}

// Копии пачки закончены: её блоки идут в запас (если он не полон и блок обычного размера), иначе -- на удаление.
void uploader_release_held(vk_uploader& u, u32 batchIndex)
{
    for (vk_staging& staging : u.held[batchIndex])
    {
        if (staging.size == STAGING_BLOCK && u.spare.size() < MAX_SPARE_STAGINGS)
        {
            staging.used = 0;
            u.spare.push_back(std::move(staging));
        }
        else
        {
            vk_garbage item;
            item.buffer = staging.buffer;
            item.memory = staging.memory;
            defer_destroy(std::move(item));
        }
    }
    u.held[batchIndex].clear();
}

bool uploader_begin(vk_uploader& u)
{
    if (u.recording)
        return true;
    if (!HW.device)
        return false;

    if (!u.pool)
    {
        VkCommandPoolCreateInfo poolInfo{ VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO };
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = HW.queueFamily;
        if (vkCreateCommandPool(HW.device, &poolInfo, nullptr, &u.pool) != VK_SUCCESS)
            return false;

        for (vk_upload_batch& batch : u.batches)
        {
            VkCommandBufferAllocateInfo allocInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
            allocInfo.commandPool = u.pool;
            allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            vkAllocateCommandBuffers(HW.device, &allocInfo, &batch.cmd);

            VkFenceCreateInfo fenceInfo{ VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
            vkCreateFence(HW.device, &fenceInfo, nullptr, &batch.fence);
        }
    }

    // Следующая пачка по кругу; ждём только если она ещё в работе -- то есть
    // если за три кадра видеочип не справился с загрузками.
    u.current = (u.current + 1) % UPLOAD_BATCHES;
    vk_upload_batch& batch = u.batches[u.current];
    if (batch.submitted)
    {
        vk_wait_fence(batch.fence, "загрузка текстур");
        batch.submitted = false;
    }
    uploader_release_held(u, u.current);
    u.cmd = batch.cmd;

    vkResetCommandBuffer(u.cmd, 0);
    VkCommandBufferBeginInfo beginInfo{ VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(u.cmd, &beginInfo);
    GPUDBG(gpudbg::upload_begin(u.cmd);)
    u.recording = true;
    return true;
}

void uploader_flush_locked(vk_uploader& u)
{
    if (!u.recording)
        return;

    GPUDBG(gpudbg::upload_end(u.cmd);)
    vkEndCommandBuffer(u.cmd);
    vk_upload_batch& batch = u.batches[u.current];

    VkSubmitInfo submitInfo{ VK_STRUCTURE_TYPE_SUBMIT_INFO };
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &u.cmd;
    vkResetFences(HW.device, 1, &batch.fence);
    VkResult uploadSubmit;
    {
        std::scoped_lock queue(HW.queueLock);
        uploadSubmit = vkQueueSubmit(HW.queue, 1, &submitInfo, batch.fence);
    }
    if (uploadSubmit == VK_SUCCESS)
        batch.submitted = true;
    else
        Log("! Vulkan: texture upload submit failed");

    // Промежуточные буферы нужны, пока идут копии из них: держим их до ограждения этой пачки и потом
    // используем снова (uploader_release_held). Не отправилось -- копий нет, блоки можно сразу в запас.
    for (vk_staging& staging : u.stagings)
        u.held[u.current].push_back(std::move(staging));
    u.stagings.clear();
    if (!batch.submitted)
        uploader_release_held(u, u.current);
    u.batchBytes = 0;
    u.recording = false;
}

// Место в промежуточном буфере. Само копирование делается уже без замка: это
// мегабайты на текстуру, и поток вывода кадра стоял на этом замке до шести
// миллисекунд, пока загрузчик переносил данные.
struct vk_staging_slot
{
    VkBuffer buffer{};
    VkDeviceSize offset{};
    void* mapped{};
};

// Место в промежуточном буфере под данные, которые положит вызывающий.
bool uploader_reserve(vk_uploader& u, VkDeviceSize size, vk_staging_slot& out)
{
    vk_staging* target = nullptr;
    for (vk_staging& staging : u.stagings)
    {
        if (staging.size - staging.used >= size)
        {
            target = &staging;
            break;
        }
    }

    if (!target && u.spare.empty())
    {
        // Пачки, которые видеочип уже закончил, отдают блоки, не дожидаясь своей очереди.
        for (u32 i = 0; i < UPLOAD_BATCHES; ++i)
        {
            vk_upload_batch& other = u.batches[i];
            if (i != u.current && other.submitted && !u.held[i].empty() &&
                vkGetFenceStatus(HW.device, other.fence) == VK_SUCCESS)
            {
                other.submitted = false;
                uploader_release_held(u, i);
            }
        }
    }
    if (!target)
    {
        for (size_t i = 0; i < u.spare.size(); ++i)
        {
            if (u.spare[i].size >= size)
            {
                u.stagings.push_back(std::move(u.spare[i]));
                u.spare.erase(u.spare.begin() + i);
                target = &u.stagings.back();
                break;
            }
        }
    }

    if (!target)
    {
        vk_staging staging;
        staging.size = std::max(STAGING_BLOCK, size);

        VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
        info.size = staging.size;
        info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(HW.device, &info, nullptr, &staging.buffer) != VK_SUCCESS)
            return false;

        VkMemoryRequirements requirements;
        vkGetBufferMemoryRequirements(HW.device, staging.buffer, &requirements);
        if (!vk_memory_allocate(requirements, vk_memory_usage::host, staging.memory))
        {
            vkDestroyBuffer(HW.device, staging.buffer, nullptr);
            return false;
        }
        vkBindBufferMemory(HW.device, staging.buffer, staging.memory.memory, staging.memory.offset);
        u.stagings.push_back(std::move(staging));
        target = &u.stagings.back();
    }

    if (!target->memory.mapped)
        return false;

    out.buffer = target->buffer;
    out.offset = target->used;
    out.mapped = static_cast<u8*>(target->memory.mapped) + target->used;
    target->used = (target->used + size + 15) & ~VkDeviceSize(15);
    return true;
}


VkImageAspectFlags aspect_of(VkFormat format)
{
    if (vk_format_has_depth(format))
        return VK_IMAGE_ASPECT_DEPTH_BIT | (vk_format_has_stencil(format) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

VkAccessFlags access_of(VkImageLayout layout)
{
    switch (layout)
    {
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL: return VK_ACCESS_TRANSFER_WRITE_BIT;
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_ACCESS_TRANSFER_READ_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL: return VK_ACCESS_SHADER_READ_BIT;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL:
        return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    default: return 0;
    }
}

VkImageView create_texture_view(const vk_texture& texture, u32 baseMip, const VkComponentMapping& mapping)
{
    const bool cube = texture.target == GL_TEXTURE_CUBE_MAP;
    const bool volume = texture.target == GL_TEXTURE_3D;
    const VkImageAspectFlags aspects = aspect_of(texture.format);

    VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
    viewInfo.image = texture.image;
    viewInfo.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = texture.format;
    viewInfo.components = mapping;
    viewInfo.subresourceRange = {
        (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT) : aspects,
        baseMip,
        texture.levels - baseMip,
        0,
        texture.layers
    };

    VkImageViewASTCDecodeModeEXT astcDecode{ VK_STRUCTURE_TYPE_IMAGE_VIEW_ASTC_DECODE_MODE_EXT };
    astcDecode.decodeMode = VK_FORMAT_R8G8B8A8_UNORM;
    if (HW.hasAstcDecodeMode && g_vk_astc == 1 && texture.format == VK_FORMAT_ASTC_4x4_UNORM_BLOCK)
        viewInfo.pNext = &astcDecode;

    VkImageView view = VK_NULL_HANDLE;
    vkCreateImageView(HW.device, &viewInfo, nullptr, &view);
    GPUDBG(gpudbg::view_born(view);)
    return view;
}

// Вершинный шейдер, который читает картинки, есть только в чужих наборах шейдеров: до первого такого барьеры целей
// ждут одну закраску, и сборка вершин следующего прохода не стоит за закраской предыдущего.
std::atomic<bool> vertex_samples{ false };

VkPipelineStageFlags stage_of(VkImageLayout layout, bool target)
{
    if (!g_vk_barrier_exact)
        return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    switch (layout)
    {
    case VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:
    case VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL: return VK_PIPELINE_STAGE_TRANSFER_BIT;
    case VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
        return target && !vertex_samples.load(std::memory_order_relaxed)
            ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            : VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    case VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL: return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    case VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:
        return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    default: return VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    }
}

void transition(VkCommandBuffer cmd, const vk_texture& texture, VkImageLayout from, VkImageLayout to)
{
    VkImageMemoryBarrier barrier{ VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
    barrier.oldLayout = from;
    barrier.newLayout = to;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = texture.image;
    barrier.subresourceRange = { aspect_of(texture.format), 0, texture.levels, 0, texture.layers };
    barrier.srcAccessMask = access_of(from);
    barrier.dstAccessMask = access_of(to);
    const auto attachment = [](VkImageLayout layout)
    { return layout == VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL || layout == VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL; };
    const bool target = attachment(from) || attachment(to);
    vkCmdPipelineBarrier(cmd, stage_of(from, target), stage_of(to, target), 0, 0, nullptr,
        0, nullptr, 1, &barrier);
}

bool create_buffer(size_t size, bool index, vk_buffer& out)
{
    R_ASSERT2(HW.device, "Vulkan: a buffer is requested before the device exists");

    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = std::max<size_t>(size, 1);
    info.usage = (index ? VK_BUFFER_USAGE_INDEX_BUFFER_BIT : VK_BUFFER_USAGE_VERTEX_BUFFER_BIT) |
        VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(HW.device, &info, nullptr, &out.buffer) != VK_SUCCESS)
        return false;

    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(HW.device, out.buffer, &requirements);
    // Память общая: буфер пишется напрямую, без промежуточного копирования.
    if (!vk_memory_allocate(requirements, vk_memory_usage::host, out.memory))
    {
        vkDestroyBuffer(HW.device, out.buffer, nullptr);
        out.buffer = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(HW.device, out.buffer, out.memory.memory, out.memory.offset);
    out.size = size;
    out.index = index;
    return true;
}
} // namespace

// --- Буферы -------------------------------------------------------------------

GLuint vk_buffer_create(const void* data, size_t size, bool index, bool dynamic)
{
    vk_buffer buffer;
    if (!create_buffer(size, index, buffer))
    {
        Msg("! Vulkan: could not create a %s buffer of %u bytes", index ? "index" : "vertex", u32(size));
        return 0;
    }
    buffer.dynamic = dynamic;
    if (data && size)
        std::memcpy(buffer.memory.mapped, data, size);

    buffer_bytes += buffer.memory.size;
    ++buffer_count;
    return buffers().add(std::move(buffer));
}

void vk_buffer_destroy(GLuint id)
{
    vk_buffer buffer;
    if (!buffers().take(id, buffer))
        return;

    buffer_bytes -= buffer.memory.size;
    --buffer_count;

    vk_garbage item;
    item.buffer = buffer.buffer;
    item.memory = buffer.memory;
    defer_destroy(std::move(item));

    if (!buffer.index)
        vk_backend_vertex_source_destroyed(id);
}

const void* vk_buffer_peek(GLuint id, size_t offset)
{
    return buffers().with(id, [&](vk_buffer* buffer) -> const void*
    {
        R_ASSERT2(buffer && buffer->memory.mapped && offset <= buffer->size, "Vulkan: reading a buffer that cannot be read");
        return static_cast<const u8*>(buffer->memory.mapped) + offset;
    });
}

void* vk_buffer_map(GLuint id, size_t offset, size_t size, bool flush)
{
    return buffers().with(id, [&](vk_buffer* buffer) -> void*
    {
        R_ASSERT2(buffer, "Vulkan: mapping a buffer that does not exist");
        R_ASSERT2(offset + size <= buffer->size, "Vulkan: mapping past the end of a buffer");
        ++buffer->writes;

        if (flush && buffer->dynamic)
        {
            // Как GL_MAP_INVALIDATE_BUFFER_BIT у GL-рендера: прежнее содержимое
            // выбрасывается, но кадры, уже отправленные на видеочип, его ещё
            // читают. Поэтому -- новый буфер, старый уходит на отложенное удаление.
            vk_buffer fresh;
            if (take_spare(buffer->size, buffer->index, fresh) || create_buffer(buffer->size, buffer->index, fresh))
            {
                fresh.dynamic = true;
                give_spare(*buffer);
                *buffer = fresh;
                ++stream_rotations;
            }
        }

        R_ASSERT2(buffer->memory.mapped, "Vulkan: buffer memory is not mapped");
        return static_cast<u8*>(buffer->memory.mapped) + offset;
    });
}

void vk_buffer_unmap(GLuint /*id*/)
{
    // Память отображена постоянно и согласована (HOST_COHERENT): сбрасывать нечего.
}

size_t vk_buffer_size(GLuint id)
{
    return buffers().with(id, [](vk_buffer* buffer) -> size_t
    {
        return buffer ? buffer->size : 0;
    });
}

bool vk_buffer_info(GLuint id, vk_buffer& out)
{
    return copy_out(buffers(), id, out);
}

// --- Текстуры -----------------------------------------------------------------

GLuint vk_texture_create(GLenum target, u32 width, u32 height, u32 depth, u32 levels, VkFormat format,
    vk_texture_kind kind, const VkComponentMapping& mapping)
{
    if (!HW.device)
        return 0;

    vk_texture texture;
    texture.target = target;
    texture.width = std::max(width, 1u);
    texture.height = std::max(height, 1u);
    texture.depth = std::max(depth, 1u);
    texture.levels = std::max(levels, 1u);
    texture.format = format == VK_FORMAT_UNDEFINED ? VK_FORMAT_R8G8B8A8_UNORM : format;
    texture.kind = kind;

    const bool cube = target == GL_TEXTURE_CUBE_MAP;
    const bool volume = target == GL_TEXTURE_3D;
    texture.layers = cube ? 6 : 1;
    if (target == GL_TEXTURE_2D_MULTISAMPLE)
    {
        // MSAA: depth -- число сэмплов (см. vkResources.h).
        texture.samples = std::clamp(depth, 1u, std::max(HW.MaxMsaaSamples(), 1u)); // не больше, чем умеет устройство
        texture.depth = 1;
        texture.levels = 1;
    }

    VkImageCreateInfo info{ VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
    info.flags = cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    info.imageType = volume ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = texture.format;
    info.extent = { texture.width, texture.height, volume ? texture.depth : 1 };
    info.mipLevels = texture.levels;
    info.arrayLayers = texture.layers;
    info.samples = VkSampleCountFlagBits(texture.samples);
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageStencilUsageCreateInfo stencilUsage{ VK_STRUCTURE_TYPE_IMAGE_STENCIL_USAGE_CREATE_INFO };
    stencilUsage.stencilUsage = vk_stencil_target_usage;
    if (kind == vk_texture_depth_target && HW.hasStencilUsage && vk_format_has_stencil(texture.format))
        info.pNext = &stencilUsage;
    switch (kind)
    {
    case vk_texture_color_target:
        info.usage = vk_color_target_usage;
        break;
    case vk_texture_depth_target:
        info.usage = vk_depth_target_usage;
        break;
    case vk_texture_depth_private:
        info.usage = vk_depth_private_usage;
        break;
    default:
        info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        break;
    }

    texture.usage = info.usage;
    if (vkCreateImage(HW.device, &info, nullptr, &texture.image) != VK_SUCCESS)
    {
        Msg("! Vulkan: vkCreateImage %ux%ux%u, %u levels, format %d failed", texture.width, texture.height,
            texture.depth, texture.levels, int(texture.format));
        return 0;
    }

    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(HW.device, texture.image, &requirements);
    if (!vk_memory_allocate(requirements, vk_memory_usage::device, texture.memory, false))
    {
        vkDestroyImage(HW.device, texture.image, nullptr);
        return 0;
    }
    vkBindImageMemory(HW.device, texture.image, texture.memory.memory, texture.memory.offset);
    
    texture.mapping = mapping;

    texture.view = create_texture_view(texture, 0, mapping);

    // Представление цели глубины с трафаретом: оба аспекта, без подмены каналов.
    const VkImageAspectFlags aspects = aspect_of(texture.format);
    if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT)
    {
        VkImageViewCreateInfo viewInfo{ VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        viewInfo.image = texture.image;
        viewInfo.viewType = cube ? VK_IMAGE_VIEW_TYPE_CUBE : volume ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = texture.format;
        viewInfo.components = vk_identity_mapping;
        viewInfo.subresourceRange = { aspects, 0, texture.levels, 0, texture.layers };
        vkCreateImageView(HW.device, &viewInfo, nullptr, &texture.attachmentView);
    }

    texture_bytes += texture.memory.size;
    ++texture_count;
    return textures().add(std::move(texture));
}

void vk_texture_set_name(GLuint id, pcstr name)
{
    textures().with(id, [&](vk_texture* texture)
    {
        if (texture)
            texture->name = name;
    });
}

void vk_backend_forget_view(VkImageView view);

void vk_texture_set_base_mip(GLuint id, u32 baseMip)
{
    VkImageView oldView = VK_NULL_HANDLE;
    bool changed = false;

    textures().with(id, [&](vk_texture* texture)
    {
        if (!texture || !texture->image || baseMip >= texture->levels || baseMip == texture->residentBaseMip)
            return;

        VkImageView newView = create_texture_view(*texture, baseMip, texture->mapping);
        if (!newView)
            return;

        oldView = texture->view;
        texture->view = newView;
        texture->residentBaseMip = baseMip;
        changed = true;
    });

    if (!changed)
        return;

    GPUDBG(gpudbg::event("первый уровень", id, baseMip);)
    // Наборы дескрипторов держат старое представление: кэш сбросить.
    vk_backend_invalidate_sets();
    if (oldView)
    {
        if (!HW.imagelessFramebuffer)
            vk_backend_forget_view(oldView);
        vk_garbage item;
        item.view = oldView;
        defer_destroy(std::move(item)); // уйдёт, когда закончатся кадры, которые могли его занять
    }
}

void vk_texture_write(GLuint id, u32 layer, u32 level, const void* data, size_t size, u32 regionWidth,
    u32 regionHeight)
{
    if (!data || !size || !HW.device)
        return;

    GPUDBG(gpudbg::event("загрузка уровня", id, level, u32(size));)
    extern std::atomic<u32> g_vk_uploads;
    extern std::atomic<u64> g_vk_upload_bytes, g_vk_upload_ticks;
    const u64 uploadStarted = CPU::QPC();
    struct upload_timer
    {
        u64 started;
        ~upload_timer() { g_vk_upload_ticks += CPU::QPC() - started; }
    } uploadTimer{ uploadStarted };
    ++g_vk_uploads;
    g_vk_upload_bytes += size;

    vk_uploader& u = uploader();

    // Место под данные -- под замком, сам перенос -- без него.
    //
    // Копирование текстуры -- это мегабайты, и пока оно шло под общим замком,
    // поток кадра простаивал на нём в конце каждого кадра: до шести
    // миллисекунд, больше, чем стоят все отрисовки. Промежуточный буфер может
    // уйти на отложенное удаление, пока мы пишем в него, но живёт он ещё
    // несколько кадров -- дольше, чем нужно, чтобы записать команду копирования.
    vk_staging_slot slot;
    {
        std::scoped_lock guard(u.lock);
        if (!uploader_begin(u) || !uploader_reserve(u, size, slot))
        {
            Msg("! Vulkan: no staging memory for %u bytes", u32(size));
            return;
        }
    }

    std::memcpy(slot.mapped, data, size);

    std::scoped_lock guard(u.lock);
    textures().with(id, [&](vk_texture* texture)
    {
        if (!texture || !texture->image || !uploader_begin(u))
            return;

        if (texture->layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
        {
            transition(u.cmd, *texture, texture->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            texture->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        }

        u32 width = std::max(texture->width >> level, 1u);
        u32 height = std::max(texture->height >> level, 1u);
        const u32 depth = texture->target == GL_TEXTURE_3D ? std::max(texture->depth >> level, 1u) : 1u;
        if (regionWidth && regionHeight)
        {
            width = std::min(width, regionWidth);
            height = std::min(height, regionHeight);
        }

        VkBufferImageCopy copy{};
        copy.bufferOffset = slot.offset;
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, level, layer, 1 };
        copy.imageExtent = { width, height, depth };
        vkCmdCopyBufferToImage(u.cmd, slot.buffer, texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        u.batchBytes += size;
        uploaded_bytes += size;
    });

    if (u.batchBytes >= BATCH_LIMIT)
        uploader_flush_locked(u);
}

bool vk_stream_source_create(size_t size, vk_stream_source& out)
{
    if (!HW.device)
        return false;
    VkBufferCreateInfo info{ VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
    info.size = size;
    info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(HW.device, &info, nullptr, &out.buffer) != VK_SUCCESS)
        return false;
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(HW.device, out.buffer, &requirements);
    if (!vk_memory_allocate(requirements, vk_memory_usage::host, out.memory) || !out.memory.mapped)
    {
        vkDestroyBuffer(HW.device, out.buffer, nullptr);
        out = vk_stream_source{};
        return false;
    }
    vkBindBufferMemory(HW.device, out.buffer, out.memory.memory, out.memory.offset);
    return true;
}

void vk_stream_source_destroy(vk_stream_source& source)
{
    if (!source.buffer)
        return;
    vk_garbage item;
    item.buffer = source.buffer;
    item.memory = source.memory;
    defer_destroy(std::move(item));
    source = vk_stream_source{};
}

void vk_texture_copy_from(GLuint id, const vk_stream_source& source, VkDeviceSize offset, u32 width, u32 height)
{
    if (!HW.device || !source.buffer)
        return;
    vk_uploader& u = uploader();
    std::scoped_lock guard(u.lock);
    textures().with(id, [&](vk_texture* texture)
    {
        if (!texture || !texture->image || !uploader_begin(u))
            return;
        if (texture->layout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
        {
            transition(u.cmd, *texture, texture->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            texture->layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        }
        VkBufferImageCopy copy{};
        copy.bufferOffset = offset;
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
        copy.imageExtent = { std::min(width, texture->width), std::min(height, texture->height), 1 };
        vkCmdCopyBufferToImage(u.cmd, source.buffer, texture->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    });
}

void vk_texture_seal(GLuint id)
{
    if (!HW.device)
        return;

    vk_uploader& u = uploader();
    std::scoped_lock guard(u.lock);

    textures().with(id, [&](vk_texture* texture)
    {
        if (!texture || !texture->image || texture->layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            return;
        if (!uploader_begin(u))
            return;
        transition(u.cmd, *texture, texture->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        texture->layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    });
}

void vk_texture_upload(GLuint id, u32 level, const void* data, size_t size)
{
    vk_texture_write(id, 0, level, data, size);
    vk_texture_seal(id);
}

void vk_backend_forget_view(VkImageView view);

void vk_defer_destroy_framebuffer(VkFramebuffer framebuffer)
{
    vk_garbage item;
    item.framebuffer = framebuffer;
    defer_destroy(std::move(item));
}

void vk_texture_destroy(GLuint id)
{
    vk_texture texture;
    // Наборы дескрипторов держат представление этой текстуры, а не её имя.
    vk_backend_invalidate_sets();

    if (!textures().take(id, texture))
        return;

    texture_bytes -= texture.memory.size;
    --texture_count;
    // Кадровые буферы без imageless ссылаются на представления -- они уходят вместе с изображением.
    if (!HW.imagelessFramebuffer)
    {
        vk_backend_forget_view(texture.view);
        vk_backend_forget_view(texture.attachmentView);
    }

    vk_garbage item;
    item.image = texture.image;
    item.view = texture.view;
    item.attachmentView = texture.attachmentView;
    item.memory = texture.memory;
    defer_destroy(std::move(item));
}

bool vk_texture_info(GLuint id, vk_texture& out)
{
    return copy_out(textures(), id, out);
}

bool vk_texture_brief_info(GLuint id, vk_texture_brief& out)
{
    return textures().with(id, [&](vk_texture* texture)
    {
        if (!texture)
            return false;
        out.image = texture->image;
        out.view = texture->view;
        out.layout = texture->layout;
        out.target = texture->target;
        out.format = texture->format;
        out.samples = texture->samples;
        out.kind = texture->kind;
        return true;
    });
}

u64 vk_buffer_table_version() { return buffers().version(); }

bool vk_buffer_brief_info(GLuint id, VkBuffer& buffer, void*& mapped)
{
    return buffers().peek(id, [&](const vk_buffer* item)
    {
        if (!item)
            return false;
        buffer = item->buffer;
        mapped = item->memory.mapped;
        return true;
    });
}

void vk_vertex_samples_images()
{
    if (!vertex_samples.exchange(true))
        Msg("* Vulkan: вершинный шейдер читает картинки -- барьеры ждут и вершины");
}

void vk_texture_barrier(VkCommandBuffer cmd, GLuint id, VkImageLayout to)
{
    textures().with(id, [&](vk_texture* texture)
    {
        if (!texture || !texture->image || texture->layout == to)
            return;
        transition(cmd, *texture, texture->layout, to);
        texture->layout = to;
    });
}

void vk_upload_flush()
{
    if (!HW.device)
        return;
    vk_uploader& u = uploader();
    std::scoped_lock guard(u.lock);
    uploader_flush_locked(u);
}

// Раз в ~5 минут (18000 кадров) -- сколько имён Vulkan занято по таблицам. Растущие без остановки числа -- утечка
// (таблица на 2^20 имён: через 10-15 минут «handle table is full»). Видно в журнале и без отладчика.
static void vk_resources_log_counts()
{
    static u32 frames = 0;
    if (++frames % 18000 != 1)
        return;
    Msg("* Vulkan: занято имён (ячеек выделено) -- буферы %zu (%zu), текстуры %zu (%zu), шейдеры %zu (%zu), программы %zu (%zu), "
        "описания %zu (%zu), запросы %zu (%zu)",
        buffers().live_count(), buffers().slot_count(), textures().live_count(), textures().slot_count(),
        shaders().live_count(), shaders().slot_count(), programs().live_count(), programs().slot_count(),
        declarations().live_count(), declarations().slot_count(), queries().live_count(), queries().slot_count());
}

void vk_resources_frame_end()
{
    vk_resources_log_counts();
    std::scoped_lock guard(garbage_lock);
    ++current_frame;
    const auto end = std::remove_if(garbage.begin(), garbage.end(), [](vk_garbage& item)
    {
        if (item.frame + GARBAGE_DELAY > current_frame)
            return false;
        destroy_now(item);
        return true;
    });
    garbage.erase(end, garbage.end());
}

u64 vk_resources_texture_bytes() { return texture_bytes.load(); }

void vk_resources_report()
{
    u64 reserved = 0, used = 0;
    vk_memory_stats(reserved, used);
    size_t pending = 0;
    {
        std::scoped_lock guard(garbage_lock);
        pending = garbage.size();
    }
    size_t spare = 0;
    {
        std::scoped_lock guard(spare_lock);
        spare = spare_buffers.size();
    }
    Msg("* Vulkan: memory %u of %u MB | buffers %u, %u MB, ротаций %u (из оборота %u, в обороте %u) | "
        "textures %u, %u MB, uploaded %u MB | pending deletions %u",
        u32(used >> 20), u32(reserved >> 20), buffer_count.load(), u32(buffer_bytes.load() >> 20),
        stream_rotations.load(), spare_reused, u32(spare), texture_count.load(),
        u32(texture_bytes.load() >> 20), u32(uploaded_bytes.load() >> 20), u32(pending));
}

void vk_resources_shutdown()
{
    if (!HW.device)
        return;

    {
        std::scoped_lock guard(spare_lock);
        for (vk_spare_buffer& spare : spare_buffers)
        {
            vkDestroyBuffer(HW.device, spare.buffer.buffer, nullptr);
            vk_memory_free(spare.buffer.memory);
        }
        spare_buffers.clear();
    }

    vk_upload_flush();
    {
        vk_uploader& u = uploader();
        std::scoped_lock guard(u.lock);
        for (vk_upload_batch& batch : u.batches)
        {
            if (batch.submitted)
                vk_wait_fence(batch.fence, "загрузка текстур (выход)");
            if (batch.fence)
                vkDestroyFence(HW.device, batch.fence, nullptr);
        }
        // Копии закончены (ограждения дождались выше): блоки запаса и пачек уходят вместе с устройством.
        const auto destroy_staging = [](vk_staging& staging)
        {
            vkDestroyBuffer(HW.device, staging.buffer, nullptr);
            vk_memory_free(staging.memory);
        };
        for (vk_staging& staging : u.spare)
            destroy_staging(staging);
        u.spare.clear();
        for (auto& held : u.held)
        {
            for (vk_staging& staging : held)
                destroy_staging(staging);
            held.clear();
        }
        if (u.pool)
            vkDestroyCommandPool(HW.device, u.pool, nullptr);
        for (vk_upload_batch& batch : u.batches)
            batch = vk_upload_batch{};
        u.pool = VK_NULL_HANDLE;
        u.cmd = VK_NULL_HANDLE;
    }

    // Что движок не удалил сам, удаляется здесь, до устройства.
    buffers().for_each_alive([](vk_buffer& buffer)
    {
        vk_garbage item;
        item.buffer = buffer.buffer;
        item.memory = buffer.memory;
        destroy_now(item);
        buffer = vk_buffer{};
    });
    textures().for_each_alive([](vk_texture& texture)
    {
        vk_garbage item;
        item.image = texture.image;
        item.view = texture.view;
        item.attachmentView = texture.attachmentView;
        item.memory = texture.memory;
        destroy_now(item);
        const GLenum target = texture.target;
        texture = vk_texture{};
        texture.target = target;
    });
    {
        std::scoped_lock guard(garbage_lock);
        for (vk_garbage& item : garbage)
            destroy_now(item);
        garbage.clear();
    }

    vk_samplers_shutdown();
    vk_memory_shutdown();
}

// --- Шейдеры и программы ------------------------------------------------------

GLuint vk_shader_add(vk_shader&& shader)
{
    return shaders().add(std::move(shader));
}

bool vk_shader_get(GLuint id, vk_shader& out)
{
    return copy_out(shaders(), id, out);
}

void vk_shader_destroy(GLuint id)
{
    shaders().remove(id);
}

GLuint vk_program_add(vk_program&& program)
{
    return programs().add(std::move(program));
}

bool vk_program_get(GLuint id, vk_program& out)
{
    return copy_out(programs(), id, out);
}

void vk_program_destroy(GLuint id)
{
    // Модули, раскладки и конвейеры, собранные по этой программе, уходят вместе
    // с ней -- но не раньше, чем закончатся кадры, которые могли их занять.
    vk_backend_forget_program(id);
    vk_backend_invalidate_sets();
    programs().remove(id);
}

// --- Объявления вершин и запросы ----------------------------------------------

GLuint vk_decl_create(const VertexElement* elements)
{
    vk_declaration declaration;
    if (elements)
    {
        const u32 count = GetDeclLength(elements) + 1; // с завершающим элементом
        declaration.elements.assign(elements, elements + count);
    }
    return declarations().add(std::move(declaration));
}

void vk_decl_destroy(GLuint id)
{
    declarations().remove(id);
}

GLuint vk_query_create()
{
    return queries().add(vk_query{});
}

void vk_query_destroy(GLuint id)
{
    queries().remove(id);
}
} // namespace xray::render::RENDER_NAMESPACE
