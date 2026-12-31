#include "stdafx.h"

#include <future>
#include <mutex>

#include "xrEngine/IGame_Level.h"

namespace xray::render::RENDER_NAMESPACE
{
namespace
{
#if defined(XR_PLATFORM_ANDROID)
// Общие блоки по 16 МБ: по 64 МБ пустые хвосты занимали у игры в уровне около 120 МБ из 730 (замер 4.12).
constexpr VkDeviceSize BLOCK_SIZE = 16 * 1024 * 1024;
#else
constexpr VkDeviceSize BLOCK_SIZE = 64 * 1024 * 1024;
#endif
#if defined(XR_PLATFORM_ANDROID)
// Крупные выделения -- отдельными блоками: выгруженная текстура сразу возвращает память драйверу. В общих блоках по
// 64 МБ свободные куски оставались за игрой, и MIUI считал видеопамять занятой (Poco X4 GT: 2,5 ГБ при 1,9 ГБ в деле).
constexpr VkDeviceSize DEDICATED_THRESHOLD = 4 * 1024 * 1024;
#else
constexpr VkDeviceSize DEDICATED_THRESHOLD = 16 * 1024 * 1024;
#endif

struct memory_range
{
    VkDeviceSize offset;
    VkDeviceSize size;
};

struct memory_block
{
    VkDeviceMemory memory{};
    VkDeviceSize size{};
    VkDeviceSize used{};
    u32 type{};
    void* mapped{};
    bool dedicated{};
    bool cached{}; // освобождённый отдельный блок, оставленный про запас (vk_memory_trim отдаёт его драйверу позже)
    u32 cached_ms{};
    bool linear{ true }; // буферы и изображения -- в разных блоках
    xr_vector<memory_range> free; // по возрастанию смещения, соседние слиты
};

struct memory_state
{
    std::mutex lock;
    xr_vector<memory_block> blocks;
    VkPhysicalDeviceMemoryProperties properties{};
    bool propertiesKnown{};
    u64 reserved{};
    u64 used{};
    u64 cached_bytes{}; // сколько из reserved занято блоками про запас

    // К110: пока грузится уровень, следующий общий блок выделяется в стороне, пока заполняется текущий: драйвер обнуляет
    // страницы 15-40 мс на блок, а блоков за загрузку десятки.
    std::future<VkDeviceMemory> spare;
    u32 spareType{};

    void spare_order(u32 type)
    {
        if (spare.valid() || !g_pGameLevel || g_pGameLevel->bReady)
            return;
        spareType = type;
        spare = std::async(std::launch::async, [device = HW.device, type]
        {
            VkMemoryAllocateInfo info{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
            info.allocationSize = BLOCK_SIZE;
            info.memoryTypeIndex = type;
            VkDeviceMemory memory{};
            return vkAllocateMemory(device, &info, nullptr, &memory) == VK_SUCCESS ? memory : VkDeviceMemory{};
        });
    }

    void spare_drop()
    {
        if (!spare.valid())
            return;
        if (const VkDeviceMemory memory = spare.get(); memory && HW.device)
            vkFreeMemory(HW.device, memory, nullptr);
    }
};

memory_state& state()
{
    static memory_state s;
    return s;
}

VkDeviceSize align_up(VkDeviceSize value, VkDeviceSize alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

inline bool host_usage_dummy(vk_memory_usage usage) { return usage == vk_memory_usage::host; }

int choose_type(memory_state& s, u32 typeBits, vk_memory_usage usage)
{
    if (!s.propertiesKnown)
    {
        vkGetPhysicalDeviceMemoryProperties(HW.gpu, &s.properties);
        s.propertiesKnown = true;
    }

    const bool host = usage == vk_memory_usage::host;
    const VkMemoryPropertyFlags required = host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : 0;
    // HOST_COHERENT -- запись видна видеочипу без vkFlushMappedMemoryRanges.
    const VkMemoryPropertyFlags preferred = host
        ? (VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    const VkMemoryPropertyFlags avoided = VK_MEMORY_PROPERTY_PROTECTED_BIT | VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;

    int best = -1;
    int bestScore = -1000;
    for (u32 i = 0; i < s.properties.memoryTypeCount; ++i)
    {
        if (!(typeBits & (1u << i)))
            continue;
        const VkMemoryPropertyFlags flags = s.properties.memoryTypes[i].propertyFlags;
        if ((flags & required) != required || (flags & avoided))
            continue;

        int score = 0;
        for (u32 bit = 1; bit; bit <<= 1)
        {
            if (preferred & flags & bit)
                score += 2;
        }
        if (!host && (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))
            score -= 1; // изображениям видимость процессору ни к чему
        if (score > bestScore)
        {
            best = int(i);
            bestScore = score;
        }
    }
    return best;
}

bool try_fit(memory_block& block, VkDeviceSize size, VkDeviceSize alignment, VkDeviceSize& offset)
{
    for (size_t i = 0; i < block.free.size(); ++i)
    {
        const memory_range range = block.free[i];
        const VkDeviceSize start = align_up(range.offset, alignment);
        const VkDeviceSize end = start + size;
        if (end > range.offset + range.size)
            continue;

        block.free.erase(block.free.begin() + i);
        if (end < range.offset + range.size)
            block.free.insert(block.free.begin() + i, { end, range.offset + range.size - end });
        if (start > range.offset)
            block.free.insert(block.free.begin() + i, { range.offset, start - range.offset });

        offset = start;
        block.used += size;
        return true;
    }
    return false;
}

void release_range(memory_block& block, VkDeviceSize offset, VkDeviceSize size)
{
    auto it = std::lower_bound(block.free.begin(), block.free.end(), offset,
        [](const memory_range& range, VkDeviceSize value) { return range.offset < value; });
    it = block.free.insert(it, { offset, size });

    if (it + 1 != block.free.end() && it->offset + it->size == (it + 1)->offset)
    {
        it->size += (it + 1)->size;
        block.free.erase(it + 1);
    }
    if (it != block.free.begin() && (it - 1)->offset + (it - 1)->size == it->offset)
    {
        (it - 1)->size += it->size;
        block.free.erase(it);
    }
    block.used -= size;
}

void fill(vk_allocation& out, const memory_block& block, u32 index, VkDeviceSize offset, VkDeviceSize size)
{
    out.memory = block.memory;
    out.offset = offset;
    out.size = size;
    out.block = index;
    out.type = block.type;
    out.mapped = block.mapped ? static_cast<u8*>(block.mapped) + offset : nullptr;
}
} // namespace

static bool memory_allocate_once(const VkMemoryRequirements& requirements, vk_memory_usage usage, vk_allocation& out,
    bool linear, int& failedType)
{
    failedType = -1;
    out = vk_allocation{};
    if (!HW.device)
        return false;

    memory_state& s = state();
    std::scoped_lock guard(s.lock);

    const int type = choose_type(s, requirements.memoryTypeBits, usage);
    if (type < 0)
    {
        Msg("! Vulkan: no memory type for bits 0x%x (%s)", requirements.memoryTypeBits,
            usage == vk_memory_usage::host ? "host" : "device");
        return false;
    }

    const bool host = usage == vk_memory_usage::host;
    const VkDeviceSize alignment = std::max<VkDeviceSize>(requirements.alignment, 1);
    const bool dedicated = requirements.size >= DEDICATED_THRESHOLD;
#if defined(XR_PLATFORM_ANDROID)
    // Освобождённый отдельный блок подходящего размера берём повторно: vkAllocateMemory крупных блоков на Mali стоит 10-25 мс
    // (драйвер обнуляет страницы), и при развороте камеры, когда выгруженное и загружаемое меняются местами, каждая крупная
    // текстура давала кадр-рывок в 100-300 мс (Poco X4 GT, ЧН, 11.11).
    if (dedicated && !host_usage_dummy(usage))
    {
        int best = -1;
        for (u32 i = 0; i < s.blocks.size(); ++i)
        {
            const memory_block& b = s.blocks[i];
            if (!b.memory || !b.cached || b.type != u32(type) || b.linear != linear || b.size < requirements.size ||
                b.size > requirements.size + requirements.size / 4 + (1u << 20))
                continue;
            if (best < 0 || b.size < s.blocks[best].size)
                best = int(i);
        }
        if (best >= 0)
        {
            memory_block& b = s.blocks[best];
            VkDeviceSize offset = 0;
            if (try_fit(b, requirements.size, alignment, offset))
            {
                b.cached = false;
                s.cached_bytes -= b.size;
                fill(out, b, u32(best), offset, requirements.size);
                s.used += requirements.size;
                return true;
            }
        }
    }
#endif

    if (!dedicated)
    {
        for (u32 i = 0; i < s.blocks.size(); ++i)
        {
            memory_block& block = s.blocks[i];
            if (!block.memory || block.dedicated || block.type != u32(type) || block.linear != linear ||
                (host && !block.mapped))
                continue;
            VkDeviceSize offset = 0;
            if (try_fit(block, requirements.size, alignment, offset))
            {
                fill(out, block, i, offset, requirements.size);
                s.used += requirements.size;
                return true;
            }
        }
    }

    memory_block block;
    VkMemoryAllocateInfo info{ VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
    info.allocationSize = dedicated ? requirements.size : BLOCK_SIZE;
    info.memoryTypeIndex = u32(type);
    const u64 alloc_t0 = CPU::QPC();
    const bool general = !dedicated && !host;
    if (general && s.spare.valid() && s.spareType == u32(type))
        block.memory = s.spare.get();
    const VkResult alloc_res = block.memory ? VK_SUCCESS : vkAllocateMemory(HW.device, &info, nullptr, &block.memory);
    if (general && alloc_res == VK_SUCCESS)
        s.spare_order(u32(type));
    {
        const u64 us = (CPU::QPC() - alloc_t0) * 1000000ull / CPU::qpc_freq;
        if (us > 3000)
            Msg("* Vulkan: блок памяти %u МБ (%s) выделен за %u мс", u32(info.allocationSize >> 20), dedicated ? "отдельный" : "общий", u32(us / 1000));
    }
    if (alloc_res != VK_SUCCESS)
    {
        static u32 reported = 0;
        if (reported++ < 16)
            Msg("! Vulkan: vkAllocateMemory(%u MB, type %d) failed, in use %u MB of %u MB reserved",
                u32(info.allocationSize >> 20), type, u32(s.used >> 20), u32(s.reserved >> 20));
        failedType = type;
        return false;
    }
    if (host && vkMapMemory(HW.device, block.memory, 0, VK_WHOLE_SIZE, 0, &block.mapped) != VK_SUCCESS)
    {
        Msg("! Vulkan: vkMapMemory failed for type %d", type);
        vkFreeMemory(HW.device, block.memory, nullptr);
        return false;
    }
    block.size = info.allocationSize;
    block.type = u32(type);
    block.dedicated = dedicated;
    block.linear = linear;
    block.free.push_back({ 0, block.size });
    s.reserved += block.size;

    u32 index = u32(s.blocks.size());
    for (u32 i = 0; i < s.blocks.size(); ++i)
    {
        if (!s.blocks[i].memory)
        {
            index = i;
            break;
        }
    }
    if (index == s.blocks.size())
        s.blocks.push_back(std::move(block));
    else
        s.blocks[index] = std::move(block);

    memory_block& target = s.blocks[index];
    VkDeviceSize offset = 0;
    const bool fitted = try_fit(target, requirements.size, alignment, offset);
    R_ASSERT2(fitted, "Vulkan: a fresh memory block cannot hold the allocation it was made for");
    fill(out, target, index, offset, requirements.size);
    s.used += requirements.size;
    return true;
}

bool vk_memory_allocate(const VkMemoryRequirements& requirements, vk_memory_usage usage, vk_allocation& out,
    bool linear)
{
    // Куча выбранного типа может кончиться раньше остальных (видимая процессору память видеочипа невелика: 256 МБ BAR
    // на настольных картах, окно эмулятора) -- тогда берём следующий подходящий тип, а не роняем игру на пустом буфере.
    VkMemoryRequirements req = requirements;
    for (;;)
    {
        int failedType = -1;
        if (memory_allocate_once(req, usage, out, linear, failedType))
            return true;
        if (failedType < 0 || usage != vk_memory_usage::host)
            return false;
        req.memoryTypeBits &= ~(1u << failedType);
        if (!req.memoryTypeBits)
            return false;
    }
}

void vk_memory_free(vk_allocation& allocation)
{
    if (!allocation.memory)
        return;

    memory_state& s = state();
    std::scoped_lock guard(s.lock);

    if (allocation.block < s.blocks.size())
    {
        memory_block& block = s.blocks[allocation.block];
        if (block.memory == allocation.memory)
        {
            release_range(block, allocation.offset, allocation.size);
            s.used -= allocation.size;

#if defined(XR_PLATFORM_ANDROID)
            // Опустевший общий блок видеочипа (не отображённый в память процесса) возвращается драйверу, если таких
            // блоков набралось больше одного: иначе выгруженные текстуры по-прежнему числились за игрой, и MIUI
            // закрывал её за превышение видеопамяти (24.10). Один пустой блок остаётся про запас.
            if (!block.dedicated && !block.mapped && block.used == 0 && HW.device)
            {
                u32 empty = 0;
                for (const memory_block& other : s.blocks)
                    if (other.memory && !other.dedicated && !other.mapped && other.used == 0 && other.type == block.type &&
                        other.linear == block.linear)
                        ++empty;
                if (empty > 1)
                {
                    vkFreeMemory(HW.device, block.memory, nullptr);
                    s.reserved -= block.size;
                    block = memory_block{};
                }
            }
#endif
            if (block.dedicated && HW.device)
            {
#if defined(XR_PLATFORM_ANDROID)
                // Про запас (не больше 128 МБ): следующая крупная текстура такого же размера не станет ждать vkAllocateMemory.
                // Через 3 с без пользы блок уходит драйверу (vk_memory_trim), так что система видит прежнюю видеопамять.
                if (!block.mapped && s.cached_bytes + block.size <= (128ull << 20))
                {
                    block.cached = true;
                    block.cached_ms = Device.dwTimeContinual;
                    s.cached_bytes += block.size;
                    allocation = vk_allocation{};
                    return;
                }
#endif
                if (block.mapped)
                    vkUnmapMemory(HW.device, block.memory);
                vkFreeMemory(HW.device, block.memory, nullptr);
                s.reserved -= block.size;
                block = memory_block{};
            }
        }
    }
    allocation = vk_allocation{};
}

void vk_memory_trim(u32 now_ms, bool all)
{
    memory_state& s = state();
    std::scoped_lock guard(s.lock);
    if (g_pGameLevel && g_pGameLevel->bReady)
        s.spare_drop();
    if (!s.cached_bytes || !HW.device)
        return;
    for (memory_block& b : s.blocks)
    {
        if (!b.memory || !b.cached)
            continue;
        if (!all && now_ms - b.cached_ms < 3000)
            continue;
        vkFreeMemory(HW.device, b.memory, nullptr);
        s.reserved -= b.size;
        s.cached_bytes -= b.size;
        b = memory_block{};
    }
}

void vk_memory_stats(u64& reserved, u64& used)
{
    memory_state& s = state();
    std::scoped_lock guard(s.lock);
    reserved = s.reserved - std::min(s.reserved, s.cached_bytes);
    used = s.used;
}

void vk_memory_shutdown()
{
    memory_state& s = state();
    std::scoped_lock guard(s.lock);
    s.spare_drop();
    if (HW.device)
    {
        for (memory_block& block : s.blocks)
        {
            if (!block.memory)
                continue;
            if (block.mapped)
                vkUnmapMemory(HW.device, block.memory);
            vkFreeMemory(HW.device, block.memory, nullptr);
        }
    }
    s.blocks.clear();
    s.reserved = 0;
    s.used = 0;
    s.cached_bytes = 0;
}
} // namespace xray::render::RENDER_NAMESPACE
